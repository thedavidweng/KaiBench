#include "gpu/vulkan_backend.hpp"
#include "bench/gpu_workloads.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

#if defined(KAIBENCH_TARGET_NS2)
#include <switch.h>
#include <vulkan/vulkan.h>
#endif

namespace kaibench::gpu {

namespace {

constexpr std::int32_t kVkSuccess = 0;
constexpr std::int32_t kVkNotReady = 1;
constexpr std::int32_t kVkTimeout = 2;
constexpr std::int32_t kVkErrorOutOfDeviceMemory = -2;
constexpr std::int32_t kVkErrorInitializationFailed = -3;
constexpr std::int32_t kVkErrorDeviceLost = -4;
constexpr std::int32_t kVkErrorFeatureNotPresent = -8;
constexpr std::int32_t kVkErrorIncompatibleDriver = -9;

struct PushConstants {
    std::uint32_t u0{0};
    std::uint32_t u1{0};
    float f0{0.0f};
    float f1{0.0f};
};

struct GfxVertex {
    float px, py, pz;
    float nx, ny, nz;
    float u, v;
};

struct DeferredStagingBuffer {
    VkHandle buffer{kNullVkHandle};
    VkHandle memory{kNullVkHandle};
    std::uint64_t bytes{0ULL};
};

const char* depth_format_name(VulkanDepthFormat fmt) noexcept {
    switch (fmt) {
        case VulkanDepthFormat::D32Sfloat:
            return "D32_SFLOAT";
        case VulkanDepthFormat::D24UnormS8Uint:
            return "D24_UNORM_S8_UINT";
        case VulkanDepthFormat::D16Unorm:
            return "D16_UNORM";
    }
    return "D32_SFLOAT";
}

class VulkanGpuBackend final : public IGpuBackend {
public:
    VulkanGpuBackend(VulkanCapabilityReport caps, std::shared_ptr<IVulkanDeviceOps> ops)
        : caps_(std::move(caps)), ops_(std::move(ops)) {
        if (!caps_.available) {
            if (caps_.fatal_error.has_value()) {
                init_error_ = *caps_.fatal_error;
            } else {
                const std::int32_t rc =
                    (caps_.init_result != 0) ? caps_.init_result : kVkErrorInitializationFailed;
                init_error_ = VulkanErrorRecord{
                    "vulkan",
                    rc,
                    format_vk_result(rc),
                    "Vulkan context unavailable (no CPU fallback)",
                    "VulkanGpuBackend",
                };
            }
        } else if (!ops_) {
            caps_.available = false;
            caps_.init_result = kVkErrorIncompatibleDriver;
            init_error_ = VulkanErrorRecord{
                "vulkan",
                kVkErrorIncompatibleDriver,
                format_vk_result(kVkErrorIncompatibleDriver),
                "Vulkan device operations unavailable (no CPU fallback)",
                "VulkanGpuBackend",
            };
        }
    }

    ~VulkanGpuBackend() override { cleanup(); }

    void initialize() {
        if (!caps_.available || initialized_) {
            return;
        }
        if (const auto err = ensure_initialized()) {
            cleanup();
            init_error_ = *err;
            caps_.available = false;
            caps_.init_result = err->vk_result;
            caps_.fatal_error = *err;
        }
    }

    const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
    bool is_device_lost() const noexcept override { return device_lost_.load(std::memory_order_acquire); }

    GpuDispatchResult dispatch_compute(const GpuDispatchParams& params,
                                       const std::vector<std::uint8_t>& input_bytes,
                                       std::vector<std::uint8_t>& output_bytes,
                                       const std::atomic<bool>& cancel_flag) override {
        const std::string fallback_method =
            caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence";

        if (!caps_.available) {
            return make_unavailable_dispatch(fallback_method);
        }
        if (device_lost_.load(std::memory_order_acquire)) {
            return make_device_lost_dispatch("Previous Vulkan device loss");
        }

        if (params.kernel == GpuKernelKind::Fp16Fma &&
            !(caps_.features.shader_float16 && caps_.features.storage_buffer_16bit_access)) {
            return make_unsupported_dispatch(
                kVkErrorFeatureNotPresent,
                "Requires shaderFloat16 and storageBuffer16BitAccess",
                params.test_id,
                fallback_method);
        }

        if (!caps_.selected_compute_queue_family.has_value()) {
            return make_unsupported_dispatch(
                kVkErrorFeatureNotPresent, "No compute queue family", params.test_id, fallback_method);
        }
        if (params.workgroup_size_x != 64U) {
            return handle_vk_failure(
                kVkErrorInitializationFailed, "workgroupSize", "Unsupported workgroup size", fallback_method);
        }

        if (const std::int32_t pending = poll_pending_submissions(); pending != kVkSuccess) {
            return handle_vk_failure(
                pending, "vkGetFenceStatus", "Previous Vulkan submission is still pending or failed", fallback_method);
        }

        const std::uint64_t buf_size = static_cast<std::uint64_t>(input_bytes.size());
        if (buf_size == 0ULL) {
            return handle_vk_failure(
                kVkErrorInitializationFailed, params.test_id.c_str(), "Empty input buffer", fallback_method);
        }

        const std::uint64_t required_bytes =
            (params.required_bytes > 0ULL) ? params.required_bytes : buf_size * 3ULL;

        if (!initialized_) {
            std::uint64_t avail_bytes = 0ULL;
            if (!check_vulkan_device_memory_budget(caps_, required_bytes, avail_bytes)) {
                return make_compute_oom_result(
                    kVkErrorOutOfDeviceMemory,
                    "memoryBudget",
                    "Compute workload exceeds Vulkan device heap budget",
                    required_bytes,
                    avail_bytes,
                    fallback_method);
            }
        }

        if (const auto err = ensure_initialized()) {
            return make_compute_err_result(*err, fallback_method, required_bytes);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return make_cancelled_dispatch(params.test_id, fallback_method);
        }

        VkHandle pipeline = kNullVkHandle;
        if (const auto err = ensure_pipeline(params, pipeline)) {
            return make_compute_err_result(*err, fallback_method, required_bytes);
        }

        if (buffer_capacity_ < buf_size || buf_a_ == kNullVkHandle || buf_b_ == kNullVkHandle ||
            staging_buf_ == kNullVkHandle) {
            std::uint64_t avail_bytes = 0ULL;
            if (!check_live_memory_budget(required_bytes,
                                          compute_device_bytes_ + compute_host_bytes_,
                                          /*can_evict_compute=*/false,
                                          /*can_evict_gfx=*/true,
                                          avail_bytes)) {
                return make_compute_oom_result(
                    kVkErrorOutOfDeviceMemory,
                    "memoryBudget",
                    "Compute workload exceeds Vulkan device heap budget",
                    required_bytes,
                    avail_bytes,
                    fallback_method);
            }
            if (auto err = ensure_buffers(buf_size)) {
                if (is_vulkan_oom_result(err->vk_result) && !gfx_pending_ &&
                    (rt_width_ > 0U || gfx_assets_ready_)) {
                    release_render_targets();
                    release_graphics_assets();
                    err = ensure_buffers(buf_size);
                }
                if (err) {
                    return make_compute_err_result(*err, fallback_method, required_bytes);
                }
            }
        } else {
            ops_->update_compute_descriptor_sets(
                device_, desc_set_ab_, desc_set_ba_, buf_a_, buf_b_, buf_size);
        }

        if (const auto err = upload_input(input_bytes, buf_size)) {
            return make_compute_err_result(*err, fallback_method, required_bytes);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return make_cancelled_dispatch(params.test_id, fallback_method);
        }

        const bool use_ts = (caps_.timestamps_supported && query_pool_ != kNullVkHandle);
        std::int32_t rc = ops_->record_compute_dispatch(
            cmd_buf_, query_pool_, use_ts, pipeline, pipeline_layout_, desc_set_ab_, desc_set_ba_, params);
        if (rc != kVkSuccess) {
            return handle_vk_failure(rc, "recordComputeCommandBuffer", "Failed to record compute commands", fallback_method);
        }

        rc = ops_->reset_fence(device_, fence_);
        if (rc != kVkSuccess) {
            return handle_vk_failure(rc, "vkResetFences", "Failed to reset compute fence", fallback_method);
        }

        const std::uint64_t t_submit = ops_->monotonic_now_ns();
        rc = ops_->queue_submit(queue_, cmd_buf_, fence_);
        if (rc != kVkSuccess) {
            return handle_vk_failure(rc, "vkQueueSubmit", "Compute vkQueueSubmit failed", fallback_method);
        }

        compute_pending_ = true;
        bool was_cancelled = false;
        const std::uint64_t bounded_timeout_ns =
            std::min<std::uint64_t>(params.fence_timeout_ns, 500'000'000ULL);
        const std::int32_t wait_rc =
            wait_fence_handle(fence_, compute_pending_, bounded_timeout_ns, cancel_flag, was_cancelled);
        const std::uint64_t t_fence = ops_->monotonic_now_ns();

        if (wait_rc == kVkTimeout) {
            if (was_cancelled) {
                return make_cancelled_dispatch(params.test_id, fallback_method);
            }
            return GpuDispatchResult{
                false,
                kVkTimeout,
                false,
                true,
                false,
                fallback_method,
                0ULL,
                VulkanErrorRecord{
                    "vulkan",
                    kVkTimeout,
                    format_vk_result(kVkTimeout),
                    "GPU fence wait exceeded bounded timeout",
                    params.test_id,
                },
                false,
                0ULL,
                std::nullopt,
                false,
                total_device_allocated_bytes(),
                total_host_visible_allocated_bytes(),
            };
        }
        if (wait_rc != kVkSuccess) {
            return handle_vk_failure(wait_rc, "vkWaitForFences", "Compute fence wait failed", fallback_method);
        }

        std::uint64_t duration_ns = (t_fence > t_submit) ? (t_fence - t_submit) : 0ULL;
        std::string used_method = "wall_clock_fence";

        if (use_ts) {
            std::uint64_t ts_start = 0ULL;
            std::uint64_t ts_end = 0ULL;
            const std::int32_t qrc =
                ops_->get_timestamp_query_results(device_, query_pool_, ts_start, ts_end);
            if (qrc == kVkErrorDeviceLost) {
                return handle_vk_failure(qrc, "vkGetQueryPoolResults", "Device lost reading compute timestamps", "vk_timestamp");
            }
            if (qrc == kVkSuccess) {
                const auto ts_ns = compute_vulkan_timestamp_delta_ns(
                    ts_start, ts_end, caps_.timestamp_valid_bits, caps_.timestamp_period_ns);
                if (ts_ns.has_value()) {
                    duration_ns = *ts_ns;
                    used_method = "vk_timestamp";
                }
            }
        }

        const std::uint32_t passes = (params.passes == 0U) ? 1U : params.passes;
        const VkHandle final_buf = ((passes % 2U) == 1U) ? buf_b_ : buf_a_;
        if (const auto err = download_output(final_buf, output_bytes, buf_size)) {
            return make_compute_err_result(*err, used_method, required_bytes);
        }

        return GpuDispatchResult{
            true,
            kVkSuccess,
            false,
            false,
            false,
            used_method,
            duration_ns,
            std::nullopt,
            false,
            0ULL,
            std::nullopt,
            false,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                       std::vector<std::uint8_t>& out_rgba_bytes,
                                       const std::atomic<bool>& cancel_flag) override {
        out_rgba_bytes.clear();
        const bool is_draw_sub = (params.kind == GpuGraphicsWorkloadKind::DrawSubmission);
        const std::string default_method =
            is_draw_sub ? "cpu_submission"
                        : (caps_.graphics_timestamps_supported ? "vk_timestamp" : "wall_clock_fence");

        auto make_gfx_err = [&](std::int32_t rc,
                                const char* ctx,
                                const std::string& reason,
                                bool unsupported = false,
                                bool oom = false,
                                bool cancelled = false) {
            if (rc == kVkErrorDeviceLost) {
                device_lost_.store(true, std::memory_order_release);
            }
            GpuGraphicsResult r{};
            r.ok = false;
            r.vk_result = rc;
            r.device_lost = (rc == kVkErrorDeviceLost);
            r.timed_out = (!cancelled && rc == kVkTimeout);
            r.cancelled = cancelled;
            r.unsupported = unsupported;
            r.insufficient_memory = oom || is_vulkan_oom_result(rc);
            r.required_bytes = params.required_bytes;
            r.timing_method = default_method;
            r.color_format = "R8G8B8A8_UNORM";
            r.depth_format = is_draw_sub ? "NONE" : depth_format_name(depth_format_);
            r.sample_count_msaa = 1U;
            r.device_allocated_bytes = total_device_allocated_bytes();
            r.host_visible_allocated_bytes = total_host_visible_allocated_bytes();
            r.error = VulkanErrorRecord{
                "vulkan",
                rc,
                format_vk_result(rc),
                reason,
                ctx != nullptr ? ctx : "",
            };
            return r;
        };

        if (!caps_.available) {
            GpuGraphicsResult r{};
            r.ok = false;
            r.vk_result = (caps_.init_result != 0) ? caps_.init_result : kVkErrorInitializationFailed;
            r.unsupported = true;
            r.timing_method = is_draw_sub ? "cpu_submission" : "wall_clock_fence";
            r.depth_format = is_draw_sub ? "NONE" : depth_format_name(depth_format_);
            r.error = init_error_;
            return r;
        }

        if (device_lost_.load(std::memory_order_acquire)) {
            return make_gfx_err(kVkErrorDeviceLost, "vkDevice", "Previous Vulkan device loss");
        }

        if (const std::int32_t pending = poll_pending_submissions(); pending != kVkSuccess) {
            return make_gfx_err(
                pending, "vkGetFenceStatus", "Previous Vulkan submission is still pending or failed");
        }

        if (!caps_.selected_graphics_queue_family.has_value()) {
            return make_gfx_err(
                kVkErrorInitializationFailed,
                "queueFamily",
                "No Vulkan graphics queue family available",
                true);
        }

        if (params.width == 0U || params.height == 0U) {
            return make_gfx_err(kVkErrorInitializationFailed, "renderTarget", "Zero render target dimensions");
        }

        if (!initialized_) {
            std::uint64_t avail_bytes = 0ULL;
            if (!check_vulkan_device_memory_budget(caps_, params.required_bytes, avail_bytes)) {
                auto r = make_gfx_err(
                    kVkErrorOutOfDeviceMemory,
                    "memoryBudget",
                    "Fixed offscreen render target exceeds Vulkan device heap budget",
                    false,
                    true);
                r.available_bytes = avail_bytes;
                return r;
            }
        }

        if (const auto err = ensure_initialized()) {
            return make_gfx_err(err->vk_result, err->context.c_str(), err->reason);
        }

        if (const auto err = ensure_graphics_initialized()) {
            release_graphics_init();
            return make_gfx_err(err->vk_result, err->context.c_str(), err->reason);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return make_gfx_err(
                kVkTimeout, "cancel", "Cancelled before graphics target setup", false, false, true);
        }

        if (rt_width_ != params.width || rt_height_ != params.height || gfx_fb_ == kNullVkHandle) {
            std::uint64_t avail_bytes = 0ULL;
            if (!check_live_memory_budget(params.required_bytes,
                                          gfx_rt_device_bytes_ + gfx_rt_host_bytes_,
                                          /*can_evict_compute=*/true,
                                          /*can_evict_gfx=*/false,
                                          avail_bytes)) {
                auto r = make_gfx_err(
                    kVkErrorOutOfDeviceMemory,
                    "memoryBudget",
                    "Fixed offscreen render target exceeds Vulkan device heap budget",
                    false,
                    true);
                r.available_bytes = avail_bytes;
                return r;
            }
            if (auto err = ensure_render_targets(params.width, params.height)) {
                if (is_vulkan_oom_result(err->vk_result) && !compute_pending_ &&
                    buffer_capacity_ > 0ULL) {
                    release_buffers();
                    err = ensure_render_targets(params.width, params.height);
                }
                if (err) {
                    auto r = make_gfx_err(
                        err->vk_result,
                        err->context.c_str(),
                        err->reason,
                        false,
                        is_vulkan_oom_result(err->vk_result));
                    if (r.insufficient_memory) {
                        r.available_bytes = reported_device_local_available();
                    }
                    return r;
                }
            }
        }

        if (auto err = ensure_graphics_assets()) {
            if (is_vulkan_oom_result(err->vk_result) && !compute_pending_ &&
                buffer_capacity_ > 0ULL) {
                release_buffers();
                err = ensure_graphics_assets();
            }
            if (err) {
                auto r = make_gfx_err(
                    err->vk_result,
                    err->context.c_str(),
                    err->reason,
                    false,
                    is_vulkan_oom_result(err->vk_result));
                if (r.insufficient_memory) {
                    r.available_bytes = reported_device_local_available();
                }
                return r;
            }
        }

        VkHandle pipeline = kNullVkHandle;
        if (const auto err = ensure_graphics_pipeline(params, pipeline)) {
            return make_gfx_err(err->vk_result, err->context.c_str(), err->reason);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return make_gfx_err(
                kVkTimeout, "cancel", "Cancelled before graphics frame submission", false, false, true);
        }

        const std::uint32_t frames = (params.frames_per_slice == 0U) ? 1U : params.frames_per_slice;
        const bool use_ts =
            !is_draw_sub && caps_.graphics_timestamps_supported && gfx_query_pool_ != kNullVkHandle;

        GpuGraphicsResult result{};
        result.color_format = "R8G8B8A8_UNORM";
        result.depth_format = is_draw_sub ? "NONE" : depth_format_name(depth_format_);
        result.sample_count_msaa = 1U;
        result.timing_method = is_draw_sub ? "cpu_submission" : (use_ts ? "vk_timestamp" : "wall_clock_fence");
        result.frame_gpu_ns.reserve(frames);
        result.frame_cpu_submit_ns.reserve(frames);
        result.frame_cpu_record_ns.reserve(frames);
        result.frame_cpu_queue_submit_ns.reserve(frames);

        std::vector<std::uint64_t> wall_frame_ns;
        wall_frame_ns.reserve(frames);
        const std::uint64_t per_submit_timeout_ns =
            std::min<std::uint64_t>(params.fence_timeout_ns, 500'000'000ULL);

        VkHandle vbo = kNullVkHandle;
        VkHandle ibo = kNullVkHandle;
        std::uint32_t index_count = 0U;
        switch (params.kind) {
            case GpuGraphicsWorkloadKind::GeometryThroughput:
                vbo = grid_vbo_;
                ibo = grid_ibo_;
                index_count = grid_index_count_;
                break;
            case GpuGraphicsWorkloadKind::FillRate:
            case GpuGraphicsWorkloadKind::TextureSampling:
                vbo = quad_vbo_;
                ibo = quad_ibo_;
                index_count = quad_index_count_;
                break;
            case GpuGraphicsWorkloadKind::TechnicalPbr:
                vbo = sphere_vbo_;
                ibo = sphere_ibo_;
                index_count = sphere_index_count_;
                break;
            case GpuGraphicsWorkloadKind::DrawSubmission:
                break;
        }

        for (std::uint32_t frame_idx = 0U; frame_idx < frames; ++frame_idx) {
            if (cancel_flag.load(std::memory_order_acquire)) {
                return make_gfx_err(
                    kVkTimeout, "cancel", "Cancelled during graphics slice", false, false, true);
            }

            const std::uint64_t t_cpu0 = ops_->monotonic_now_ns();
            std::int32_t rc = ops_->record_graphics_frame(
                gfx_cmd_buf_,
                gfx_query_pool_,
                use_ts,
                gfx_render_pass_,
                gfx_fb_,
                pipeline,
                gfx_pipe_layout_plain_,
                gfx_pipe_layout_tex_,
                gfx_tex_desc_set_,
                vbo,
                ibo,
                index_count,
                params,
                frame_idx);
            if (rc != kVkSuccess) {
                return make_gfx_err(rc, "recordGraphicsFrame", "Failed to record graphics frame commands");
            }

            rc = ops_->reset_fence(device_, gfx_fence_);
            if (rc != kVkSuccess) {
                return make_gfx_err(rc, "vkResetFences", "Failed to reset graphics fence");
            }

            const std::uint64_t t_submit = ops_->monotonic_now_ns();
            rc = ops_->queue_submit(gfx_queue_, gfx_cmd_buf_, gfx_fence_);
            const std::uint64_t t_cpu1 = ops_->monotonic_now_ns();
            if (rc != kVkSuccess) {
                return make_gfx_err(rc, "vkQueueSubmit", "Graphics vkQueueSubmit failed");
            }
            gfx_pending_ = true;

            const std::uint64_t cpu_record_ns = (t_submit > t_cpu0) ? (t_submit - t_cpu0) : 0ULL;
            const std::uint64_t cpu_queue_submit_ns = (t_cpu1 > t_submit) ? (t_cpu1 - t_submit) : 0ULL;
            const std::uint64_t cpu_submit_ns = (t_cpu1 > t_cpu0) ? (t_cpu1 - t_cpu0) : 0ULL;

            bool was_cancelled = false;
            const std::int32_t wait_rc = wait_fence_handle(
                gfx_fence_, gfx_pending_, per_submit_timeout_ns, cancel_flag, was_cancelled);
            const std::uint64_t t_fence = ops_->monotonic_now_ns();
            if (wait_rc == kVkTimeout) {
                if (was_cancelled) {
                    return make_gfx_err(
                        kVkTimeout,
                        "cancel",
                        "Graphics slice cancelled during fence wait",
                        false,
                        false,
                        true);
                }
                return make_gfx_err(kVkTimeout, "vkWaitForFences", "Graphics fence wait timed out");
            }
            if (wait_rc != kVkSuccess) {
                return make_gfx_err(wait_rc, "vkWaitForFences", "Graphics fence wait failed");
            }

            std::uint64_t gpu_ns = (t_fence > t_submit) ? (t_fence - t_submit) : 0ULL;
            wall_frame_ns.push_back(gpu_ns);
            std::string frame_method = "wall_clock_fence";
            if (use_ts) {
                std::uint64_t ts_start = 0ULL;
                std::uint64_t ts_end = 0ULL;
                const std::int32_t qrc =
                    ops_->get_timestamp_query_results(device_, gfx_query_pool_, ts_start, ts_end);
                if (qrc == kVkErrorDeviceLost) {
                    return make_gfx_err(
                        qrc, "vkGetQueryPoolResults", "Device lost reading graphics timestamps");
                }
                if (qrc == kVkSuccess) {
                    const auto ts_ns = compute_vulkan_timestamp_delta_ns(
                        ts_start, ts_end, caps_.graphics_timestamp_valid_bits, caps_.timestamp_period_ns);
                    if (ts_ns.has_value()) {
                        gpu_ns = *ts_ns;
                        frame_method = "vk_timestamp";
                    }
                }
            }

            if (!is_draw_sub) {
                result.timing_method = merge_gpu_timing_methods(result.timing_method, frame_method);
            }
            result.frame_gpu_ns.push_back(gpu_ns);
            result.frame_cpu_submit_ns.push_back(cpu_submit_ns);
            result.frame_cpu_record_ns.push_back(cpu_record_ns);
            result.frame_cpu_queue_submit_ns.push_back(cpu_queue_submit_ns);
            result.total_cpu_submit_ns += cpu_submit_ns;
            result.total_cpu_record_ns += cpu_record_ns;
            result.total_cpu_queue_submit_ns += cpu_queue_submit_ns;
        }

        if (!is_draw_sub && result.timing_method == "wall_clock_fence") {
            result.frame_gpu_ns = std::move(wall_frame_ns);
        }
        for (const auto duration : result.frame_gpu_ns) {
            result.total_gpu_ns += duration;
        }

        if (const auto err = download_color_image(params.width, params.height, out_rgba_bytes)) {
            return make_gfx_err(err->vk_result, err->context.c_str(), err->reason);
        }

        result.ok = true;
        result.vk_result = kVkSuccess;
        result.device_allocated_bytes = total_device_allocated_bytes();
        result.host_visible_allocated_bytes = total_host_visible_allocated_bytes();
        return result;
    }

private:
    VulkanCapabilityReport caps_;
    std::shared_ptr<IVulkanDeviceOps> ops_;
    std::optional<VulkanErrorRecord> init_error_{};
    std::atomic<bool> device_lost_{false};

    bool initialized_{false};
    VkHandle instance_{kNullVkHandle};
    VkHandle phys_device_{kNullVkHandle};
    VkHandle device_{kNullVkHandle};
    VkHandle queue_{kNullVkHandle};
    VkHandle cmd_pool_{kNullVkHandle};
    VkHandle cmd_buf_{kNullVkHandle};
    VkHandle fence_{kNullVkHandle};
    bool compute_pending_{false};
    bool release_compute_buffers_when_idle_{false};
    std::vector<DeferredStagingBuffer> deferred_compute_staging_{};
    VkHandle query_pool_{kNullVkHandle};

    VkHandle desc_layout_{kNullVkHandle};
    VkHandle pipeline_layout_{kNullVkHandle};
    VkHandle desc_pool_{kNullVkHandle};
    VkHandle desc_set_ab_{kNullVkHandle};
    VkHandle desc_set_ba_{kNullVkHandle};

    VkHandle mod_fp32_{kNullVkHandle};
    VkHandle pipe_fp32_{kNullVkHandle};
    VkHandle mod_fp16_{kNullVkHandle};
    VkHandle pipe_fp16_{kNullVkHandle};
    VkHandle mod_bw_{kNullVkHandle};
    VkHandle pipe_bw_{kNullVkHandle};

    std::uint64_t buffer_capacity_{0ULL};
    VkHandle buf_a_{kNullVkHandle};
    VkHandle mem_a_{kNullVkHandle};
    VkHandle buf_b_{kNullVkHandle};
    VkHandle mem_b_{kNullVkHandle};
    VkHandle staging_buf_{kNullVkHandle};
    VkHandle staging_mem_{kNullVkHandle};
    std::uint64_t compute_device_bytes_{0ULL};
    std::uint64_t compute_host_bytes_{0ULL};

    bool gfx_initialized_{false};
    bool gfx_assets_ready_{false};
    bool gfx_pending_{false};
    bool release_gfx_assets_when_idle_{false};
    bool release_gfx_targets_when_idle_{false};
    std::vector<DeferredStagingBuffer> deferred_gfx_staging_{};
    VkHandle gfx_queue_{kNullVkHandle};
    VkHandle gfx_cmd_pool_{kNullVkHandle};
    VkHandle gfx_cmd_buf_{kNullVkHandle};
    VkHandle gfx_fence_{kNullVkHandle};
    VkHandle gfx_query_pool_{kNullVkHandle};
    VulkanDepthFormat depth_format_{VulkanDepthFormat::D32Sfloat};

    std::uint32_t rt_width_{0U};
    std::uint32_t rt_height_{0U};
    VkHandle color_image_{kNullVkHandle};
    VkHandle color_mem_{kNullVkHandle};
    VkHandle color_view_{kNullVkHandle};
    VkHandle depth_image_{kNullVkHandle};
    VkHandle depth_mem_{kNullVkHandle};
    VkHandle depth_view_{kNullVkHandle};
    VkHandle gfx_staging_buf_{kNullVkHandle};
    VkHandle gfx_staging_mem_{kNullVkHandle};
    VkHandle gfx_render_pass_{kNullVkHandle};
    VkHandle gfx_fb_{kNullVkHandle};
    std::uint64_t gfx_rt_device_bytes_{0ULL};
    std::uint64_t gfx_rt_host_bytes_{0ULL};

    VkHandle gfx_tex_desc_layout_{kNullVkHandle};
    VkHandle gfx_tex_desc_pool_{kNullVkHandle};
    VkHandle gfx_tex_desc_set_{kNullVkHandle};
    VkHandle gfx_pipe_layout_plain_{kNullVkHandle};
    VkHandle gfx_pipe_layout_tex_{kNullVkHandle};

    VkHandle tex_image_{kNullVkHandle};
    VkHandle tex_mem_{kNullVkHandle};
    VkHandle tex_view_{kNullVkHandle};
    VkHandle tex_sampler_{kNullVkHandle};

    VkHandle grid_vbo_{kNullVkHandle};
    VkHandle grid_vbo_mem_{kNullVkHandle};
    VkHandle grid_ibo_{kNullVkHandle};
    VkHandle grid_ibo_mem_{kNullVkHandle};
    std::uint32_t grid_index_count_{0U};

    VkHandle quad_vbo_{kNullVkHandle};
    VkHandle quad_vbo_mem_{kNullVkHandle};
    VkHandle quad_ibo_{kNullVkHandle};
    VkHandle quad_ibo_mem_{kNullVkHandle};
    std::uint32_t quad_index_count_{0U};

    VkHandle sphere_vbo_{kNullVkHandle};
    VkHandle sphere_vbo_mem_{kNullVkHandle};
    VkHandle sphere_ibo_{kNullVkHandle};
    VkHandle sphere_ibo_mem_{kNullVkHandle};
    std::uint32_t sphere_index_count_{0U};
    std::uint64_t gfx_assets_device_bytes_{0ULL};

    VkHandle mod_geom_v_{kNullVkHandle}, mod_geom_f_{kNullVkHandle};
    VkHandle pipe_geom_{kNullVkHandle};
    VkHandle mod_quad_v_{kNullVkHandle};
    VkHandle mod_fill_f_{kNullVkHandle};
    VkHandle pipe_fill_{kNullVkHandle};
    VkHandle mod_tex_f_{kNullVkHandle};
    VkHandle pipe_tex_{kNullVkHandle};
    VkHandle mod_pbr_v_{kNullVkHandle}, mod_pbr_f_{kNullVkHandle};
    VkHandle pipe_pbr_{kNullVkHandle};
    VkHandle mod_draw_v_{kNullVkHandle}, mod_draw_f_{kNullVkHandle};
    VkHandle pipe_draw_{kNullVkHandle};

    std::uint64_t total_device_allocated_bytes() const noexcept {
        return compute_device_bytes_ + gfx_rt_device_bytes_ + gfx_assets_device_bytes_;
    }

    std::uint64_t total_host_visible_allocated_bytes() const noexcept {
        std::uint64_t total = compute_host_bytes_ + gfx_rt_host_bytes_;
        for (const auto& d : deferred_compute_staging_) {
            total += d.bytes;
        }
        for (const auto& d : deferred_gfx_staging_) {
            total += d.bytes;
        }
        return total;
    }

    std::optional<std::uint64_t> reported_device_local_available() const noexcept {
        const bool reported = std::any_of(
            caps_.memory_heaps.begin(),
            caps_.memory_heaps.end(),
            [](const auto& heap) { return heap.is_device_local && heap.budget_bytes.has_value(); });
        if (reported) {
            std::uint64_t available = 0ULL;
            (void)check_vulkan_device_memory_budget(caps_, 1ULL, available);
            return available;
        }
        return std::nullopt;
    }

    std::optional<std::uint64_t> query_live_device_local_available() const {
        if (phys_device_ != kNullVkHandle && caps_.memory_budget_ext_supported && ops_) {
            std::vector<VulkanMemoryHeapInfo> live_heaps;
            if (ops_->query_device_memory_budget(phys_device_, true, live_heaps) == kVkSuccess &&
                !live_heaps.empty()) {
                VulkanCapabilityReport tmp = caps_;
                tmp.memory_heaps = std::move(live_heaps);
                std::uint64_t avail = 0ULL;
                (void)check_vulkan_device_memory_budget(tmp, 1ULL, avail);
                const bool has_budget = std::any_of(
                    tmp.memory_heaps.begin(),
                    tmp.memory_heaps.end(),
                    [](const auto& h) { return h.is_device_local && h.budget_bytes.has_value(); });
                if (has_budget) {
                    return avail;
                }
            }
        }
        return reported_device_local_available();
    }

    bool check_live_memory_budget(std::uint64_t required_bytes,
                                  std::uint64_t reusable_bytes,
                                  bool can_evict_compute,
                                  bool can_evict_gfx,
                                  std::uint64_t& out_available_bytes) {
        out_available_bytes = 0ULL;
        if (required_bytes == 0ULL) {
            return true;
        }
        auto avail_opt = query_live_device_local_available();
        if (!avail_opt.has_value()) {
            return true;
        }
        out_available_bytes = *avail_opt;
        constexpr auto kMaxU64 = std::numeric_limits<std::uint64_t>::max();
        const std::uint64_t effective =
            (reusable_bytes > kMaxU64 - out_available_bytes)
                ? kMaxU64
                : (out_available_bytes + reusable_bytes);
        if (effective >= required_bytes) {
            return true;
        }
        if (can_evict_gfx && !gfx_pending_ && (rt_width_ > 0U || gfx_assets_ready_)) {
            release_render_targets();
            release_graphics_assets();
            avail_opt = query_live_device_local_available();
            if (!avail_opt.has_value()) {
                return true;
            }
            out_available_bytes = *avail_opt;
            const std::uint64_t effective2 =
                (reusable_bytes > kMaxU64 - out_available_bytes)
                    ? kMaxU64
                    : (out_available_bytes + reusable_bytes);
            if (effective2 >= required_bytes) {
                return true;
            }
        }
        if (can_evict_compute && !compute_pending_ && buffer_capacity_ > 0ULL) {
            release_buffers();
            avail_opt = query_live_device_local_available();
            if (!avail_opt.has_value()) {
                return true;
            }
            out_available_bytes = *avail_opt;
            const std::uint64_t effective2 =
                (reusable_bytes > kMaxU64 - out_available_bytes)
                    ? kMaxU64
                    : (out_available_bytes + reusable_bytes);
            if (effective2 >= required_bytes) {
                return true;
            }
        }
        return false;
    }

    GpuDispatchResult make_unavailable_dispatch(const std::string& timing_method) const {
        return GpuDispatchResult{
            false,
            (caps_.init_result != 0) ? caps_.init_result : kVkErrorInitializationFailed,
            false,
            false,
            true,
            timing_method,
            0ULL,
            init_error_,
        };
    }

    GpuDispatchResult make_device_lost_dispatch(const std::string& reason) const {
        return GpuDispatchResult{
            false,
            kVkErrorDeviceLost,
            true,
            false,
            false,
            caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                kVkErrorDeviceLost,
                format_vk_result(kVkErrorDeviceLost),
                reason,
                "vkDevice",
            },
            false,
            0ULL,
            std::nullopt,
            false,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    GpuDispatchResult make_unsupported_dispatch(std::int32_t rc,
                                                const std::string& reason,
                                                const std::string& context,
                                                const std::string& timing_method) const {
        return GpuDispatchResult{
            false,
            rc,
            false,
            false,
            true,
            timing_method,
            0ULL,
            VulkanErrorRecord{"vulkan", rc, format_vk_result(rc), reason, context},
        };
    }

    GpuDispatchResult make_cancelled_dispatch(const std::string& context,
                                              const std::string& timing_method) const {
        return GpuDispatchResult{
            false,
            kVkTimeout,
            false,
            false,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                kVkTimeout,
                format_vk_result(kVkTimeout),
                "Cancelled during compute execution",
                context,
            },
            false,
            0ULL,
            std::nullopt,
            true,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    GpuDispatchResult make_compute_oom_result(std::int32_t rc,
                                              const char* context,
                                              const std::string& reason,
                                              std::uint64_t required_bytes,
                                              std::optional<std::uint64_t> avail_bytes,
                                              const std::string& timing_method) const {
        return GpuDispatchResult{
            false,
            rc,
            false,
            false,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                rc,
                format_vk_result(rc),
                reason,
                context,
            },
            true,
            required_bytes,
            avail_bytes,
            false,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    GpuDispatchResult make_compute_err_result(const VulkanErrorRecord& err,
                                              const std::string& timing_method,
                                              std::uint64_t required_bytes) const {
        const bool oom = is_vulkan_oom_result(err.vk_result);
        return GpuDispatchResult{
            false,
            err.vk_result,
            err.vk_result == kVkErrorDeviceLost,
            err.vk_result == kVkTimeout,
            false,
            timing_method,
            0ULL,
            err,
            oom,
            oom ? required_bytes : 0ULL,
            oom ? reported_device_local_available() : std::nullopt,
            false,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    GpuDispatchResult handle_vk_failure(std::int32_t rc,
                                        const char* context,
                                        const std::string& reason,
                                        const std::string& timing_method) {
        if (rc == kVkErrorDeviceLost) {
            device_lost_.store(true, std::memory_order_release);
        }
        const bool oom = is_vulkan_oom_result(rc);
        return GpuDispatchResult{
            false,
            rc,
            rc == kVkErrorDeviceLost,
            rc == kVkTimeout,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                rc,
                format_vk_result(rc),
                reason,
                context != nullptr ? context : "",
            },
            oom,
            0ULL,
            oom ? reported_device_local_available() : std::nullopt,
            false,
            total_device_allocated_bytes(),
            total_host_visible_allocated_bytes(),
        };
    }

    std::optional<VulkanErrorRecord> make_err(std::int32_t rc,
                                              const char* ctx,
                                              const std::string& reason) {
        if (rc == kVkErrorDeviceLost) {
            device_lost_.store(true, std::memory_order_release);
        }
        return VulkanErrorRecord{
            "vulkan",
            rc,
            format_vk_result(rc),
            reason,
            ctx != nullptr ? ctx : "",
        };
    }

    void drain_deferred_staging(std::vector<DeferredStagingBuffer>& list) {
        if (device_ == kNullVkHandle || !ops_) {
            list.clear();
            return;
        }
        for (const auto& entry : list) {
            if (entry.buffer != kNullVkHandle) {
                ops_->destroy_buffer(device_, entry.buffer);
            }
            if (entry.memory != kNullVkHandle) {
                ops_->free_memory(device_, entry.memory);
            }
        }
        list.clear();
    }

    void release_upload_staging(VkHandle buffer,
                                VkHandle memory,
                                std::uint64_t bytes,
                                bool is_gfx) {
        if (buffer == kNullVkHandle && memory == kNullVkHandle) {
            return;
        }
        const bool pending = is_gfx ? gfx_pending_ : compute_pending_;
        if (pending) {
            auto& vec = is_gfx ? deferred_gfx_staging_ : deferred_compute_staging_;
            vec.push_back(DeferredStagingBuffer{buffer, memory, bytes});
        } else {
            if (buffer != kNullVkHandle) {
                ops_->destroy_buffer(device_, buffer);
            }
            if (memory != kNullVkHandle) {
                ops_->free_memory(device_, memory);
            }
        }
    }

    std::int32_t poll_pending_submissions() {
        if (device_ == kNullVkHandle) {
            return kVkSuccess;
        }
        if (compute_pending_) {
            const std::int32_t st = ops_->get_fence_status(device_, fence_);
            if (st == kVkSuccess || st == kVkErrorDeviceLost) {
                if (st == kVkErrorDeviceLost) {
                    device_lost_.store(true, std::memory_order_release);
                }
                compute_pending_ = false;
                drain_deferred_staging(deferred_compute_staging_);
                if (release_compute_buffers_when_idle_) {
                    release_buffers();
                }
                if (st == kVkErrorDeviceLost) {
                    return kVkErrorDeviceLost;
                }
            } else if (st == kVkNotReady) {
                return kVkTimeout;
            } else {
                return st;
            }
        }

        if (gfx_pending_) {
            const std::int32_t st = ops_->get_fence_status(device_, gfx_fence_);
            if (st == kVkSuccess || st == kVkErrorDeviceLost) {
                if (st == kVkErrorDeviceLost) {
                    device_lost_.store(true, std::memory_order_release);
                }
                gfx_pending_ = false;
                drain_deferred_staging(deferred_gfx_staging_);
                if (release_gfx_targets_when_idle_) {
                    release_render_targets();
                }
                if (release_gfx_assets_when_idle_) {
                    release_graphics_assets();
                }
                if (st == kVkErrorDeviceLost) {
                    return kVkErrorDeviceLost;
                }
            } else if (st == kVkNotReady) {
                return kVkTimeout;
            } else {
                return st;
            }
        }

        return kVkSuccess;
    }

    std::int32_t wait_fence_handle(VkHandle target_fence,
                                   bool& pending_flag,
                                   std::uint64_t timeout_ns,
                                   const std::atomic<bool>& cancel_flag,
                                   bool& out_cancelled) {
        out_cancelled = false;
        constexpr std::uint64_t kStepNs = 50'000'000ULL;
        const std::uint64_t start = ops_->monotonic_now_ns();
        while (true) {
            if (cancel_flag.load(std::memory_order_acquire)) {
                const std::int32_t rc = ops_->wait_for_fence(device_, target_fence, 0ULL);
                if (rc == kVkSuccess || rc == kVkErrorDeviceLost) {
                    pending_flag = false;
                    if (rc == kVkErrorDeviceLost) {
                        device_lost_.store(true, std::memory_order_release);
                    }
                    return rc;
                }
                out_cancelled = true;
                return kVkTimeout;
            }

            const std::uint64_t now = ops_->monotonic_now_ns();
            const std::uint64_t elapsed = (now > start) ? (now - start) : 0ULL;
            const std::uint64_t remaining = (elapsed < timeout_ns) ? (timeout_ns - elapsed) : 0ULL;
            const std::uint64_t wait_ns = std::min<std::uint64_t>(remaining, kStepNs);
            const std::int32_t rc = ops_->wait_for_fence(device_, target_fence, wait_ns);
            if (rc != kVkTimeout) {
                if (rc == kVkSuccess || rc == kVkErrorDeviceLost) {
                    pending_flag = false;
                    if (rc == kVkErrorDeviceLost) {
                        device_lost_.store(true, std::memory_order_release);
                    }
                }
                return rc;
            }
            if (remaining <= wait_ns || wait_ns == 0ULL) {
                return kVkTimeout;
            }
        }
    }

    std::optional<VulkanErrorRecord> ensure_initialized() {
        if (initialized_) {
            return std::nullopt;
        }
        if (!caps_.selected_compute_queue_family.has_value() &&
            !caps_.selected_graphics_queue_family.has_value()) {
            return make_err(
                kVkErrorInitializationFailed,
                "queueFamily",
                "No compute or graphics queue family available");
        }

        std::uint32_t inst_ver = 0U;
        std::int32_t rc = ops_->create_instance(inst_ver, instance_);
        if (rc != kVkSuccess) {
            cleanup();
            return make_err(rc, "vkCreateInstance", "Failed to create offscreen VkInstance");
        }

        rc = ops_->enumerate_first_physical_device(instance_, phys_device_);
        if (rc != kVkSuccess || phys_device_ == kNullVkHandle) {
            cleanup();
            return make_err(
                (rc != kVkSuccess) ? rc : kVkErrorInitializationFailed,
                "vkEnumeratePhysicalDevices",
                "No physical devices available");
        }

        std::vector<std::uint32_t> q_families;
        if (caps_.selected_compute_queue_family.has_value()) {
            q_families.push_back(*caps_.selected_compute_queue_family);
        }
        if (caps_.selected_graphics_queue_family.has_value()) {
            const std::uint32_t gqf = *caps_.selected_graphics_queue_family;
            if (std::find(q_families.begin(), q_families.end(), gqf) == q_families.end()) {
                q_families.push_back(gqf);
            }
        }

        const bool enable_fp16 =
            caps_.features.shader_float16 && caps_.features.storage_buffer_16bit_access;
        rc = ops_->create_device(
            phys_device_, q_families, enable_fp16, caps_.device_api_version, device_);
        if (rc != kVkSuccess) {
            cleanup();
            return make_err(rc, "vkCreateDevice", "Failed to create Vulkan logical device");
        }

        if (caps_.selected_graphics_queue_family.has_value()) {
            ops_->get_device_queue(device_, *caps_.selected_graphics_queue_family, gfx_queue_);
        }

        if (caps_.selected_compute_queue_family.has_value()) {
            ops_->get_device_queue(device_, *caps_.selected_compute_queue_family, queue_);

            rc = ops_->create_command_pool(device_, *caps_.selected_compute_queue_family, cmd_pool_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkCreateCommandPool", "Failed to create command pool");
            }

            rc = ops_->allocate_command_buffer(device_, cmd_pool_, cmd_buf_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkAllocateCommandBuffers", "Failed to allocate command buffer");
            }

            rc = ops_->create_fence(device_, fence_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkCreateFence", "Failed to create fence");
            }

            if (caps_.timestamps_supported) {
                rc = ops_->create_timestamp_query_pool(device_, 2U, query_pool_);
                if (rc != kVkSuccess) {
                    query_pool_ = kNullVkHandle;
                    caps_.timestamps_supported = false;
                    caps_.recommended_timing_method = "wall_clock_fence";
                }
            }

            rc = ops_->create_compute_descriptor_set_layout(device_, desc_layout_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkCreateDescriptorSetLayout", "Failed to create descriptor set layout");
            }

            rc = ops_->create_compute_pipeline_layout(
                device_, desc_layout_, sizeof(PushConstants), pipeline_layout_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkCreatePipelineLayout", "Failed to create pipeline layout");
            }

            rc = ops_->create_compute_descriptor_pool_and_sets(
                device_, desc_layout_, desc_pool_, desc_set_ab_, desc_set_ba_);
            if (rc != kVkSuccess) {
                cleanup();
                return make_err(rc, "vkAllocateDescriptorSets", "Failed to allocate compute descriptor sets");
            }
        }

        initialized_ = true;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> ensure_pipeline(const GpuDispatchParams& params,
                                                     VkHandle& out_pipeline) {
        VkHandle* mod_ptr = nullptr;
        VkHandle* pipe_ptr = nullptr;
        switch (params.kernel) {
            case GpuKernelKind::Fp32Fma:
                mod_ptr = &mod_fp32_;
                pipe_ptr = &pipe_fp32_;
                break;
            case GpuKernelKind::Fp16Fma:
                mod_ptr = &mod_fp16_;
                pipe_ptr = &pipe_fp16_;
                break;
            case GpuKernelKind::BufferBandwidth:
                mod_ptr = &mod_bw_;
                pipe_ptr = &pipe_bw_;
                break;
        }
        if (*pipe_ptr != kNullVkHandle) {
            out_pipeline = *pipe_ptr;
            return std::nullopt;
        }
        if (*mod_ptr == kNullVkHandle) {
            if (params.spirv_words == nullptr || params.spirv_word_count == 0U) {
                return make_err(kVkErrorInitializationFailed, "shaderModule", "Missing SPIR-V binary");
            }
            const std::int32_t rc = ops_->create_shader_module(
                device_, params.spirv_words, params.spirv_word_count, *mod_ptr);
            if (rc != kVkSuccess) {
                *mod_ptr = kNullVkHandle;
                return make_err(rc, "vkCreateShaderModule", "Failed to create SPIR-V shader module");
            }
        }

        const std::int32_t rc =
            ops_->create_compute_pipeline(device_, pipeline_layout_, *mod_ptr, *pipe_ptr);
        if (rc != kVkSuccess) {
            *pipe_ptr = kNullVkHandle;
            return make_err(rc, "vkCreateComputePipelines", "Failed to create compute pipeline");
        }
        out_pipeline = *pipe_ptr;
        return std::nullopt;
    }

    void release_buffers() {
        if (compute_pending_) {
            release_compute_buffers_when_idle_ = true;
            return;
        }
        release_compute_buffers_when_idle_ = false;
        if (device_ == kNullVkHandle) {
            return;
        }
        if (buf_a_ != kNullVkHandle) { ops_->destroy_buffer(device_, buf_a_); buf_a_ = kNullVkHandle; }
        if (mem_a_ != kNullVkHandle) { ops_->free_memory(device_, mem_a_); mem_a_ = kNullVkHandle; }
        if (buf_b_ != kNullVkHandle) { ops_->destroy_buffer(device_, buf_b_); buf_b_ = kNullVkHandle; }
        if (mem_b_ != kNullVkHandle) { ops_->free_memory(device_, mem_b_); mem_b_ = kNullVkHandle; }
        if (staging_buf_ != kNullVkHandle) { ops_->destroy_buffer(device_, staging_buf_); staging_buf_ = kNullVkHandle; }
        if (staging_mem_ != kNullVkHandle) { ops_->free_memory(device_, staging_mem_); staging_mem_ = kNullVkHandle; }
        buffer_capacity_ = 0ULL;
        compute_device_bytes_ = 0ULL;
        compute_host_bytes_ = 0ULL;
    }

    std::optional<VulkanErrorRecord> ensure_buffers(std::uint64_t size) {
        if (buffer_capacity_ >= size && buf_a_ != kNullVkHandle && buf_b_ != kNullVkHandle &&
            staging_buf_ != kNullVkHandle) {
            ops_->update_compute_descriptor_sets(
                device_, desc_set_ab_, desc_set_ba_, buf_a_, buf_b_, size);
            return std::nullopt;
        }
        release_buffers();

        std::uint64_t alloc_a = 0ULL;
        std::uint64_t alloc_b = 0ULL;
        std::uint64_t alloc_stg = 0ULL;
        std::string failed_op;

        std::int32_t rc = ops_->create_allocated_buffer(
            device_, phys_device_, size, VulkanBufferKind::DeviceStorage, buf_a_, mem_a_, alloc_a, failed_op);
        if (rc != kVkSuccess) {
            release_buffers();
            return make_err(rc, failed_op.c_str(), "Failed to allocate compute buffer A");
        }
        rc = ops_->create_allocated_buffer(
            device_, phys_device_, size, VulkanBufferKind::DeviceStorage, buf_b_, mem_b_, alloc_b, failed_op);
        if (rc != kVkSuccess) {
            release_buffers();
            return make_err(rc, failed_op.c_str(), "Failed to allocate compute buffer B");
        }
        rc = ops_->create_allocated_buffer(
            device_, phys_device_, size, VulkanBufferKind::ComputeStaging, staging_buf_, staging_mem_, alloc_stg, failed_op);
        if (rc != kVkSuccess) {
            release_buffers();
            return make_err(rc, failed_op.c_str(), "Failed to allocate compute staging buffer");
        }
        buffer_capacity_ = size;
        compute_device_bytes_ = alloc_a + alloc_b;
        compute_host_bytes_ = alloc_stg;
        ops_->update_compute_descriptor_sets(
            device_, desc_set_ab_, desc_set_ba_, buf_a_, buf_b_, size);
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> copy_buffer_sync(VkHandle src, VkHandle dst, std::uint64_t size) {
        std::int32_t rc = ops_->record_buffer_copy(cmd_buf_, src, dst, size, dst == staging_buf_);
        if (rc != kVkSuccess) {
            return make_err(rc, "recordBufferCopy", "Buffer copy command recording failed");
        }
        rc = ops_->reset_fence(device_, fence_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkResetFences", "Copy fence reset failed");
        }
        rc = ops_->queue_submit(queue_, cmd_buf_, fence_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkQueueSubmit", "Copy queue submit failed");
        }
        compute_pending_ = true;
        const std::atomic<bool> no_cancel{false};
        bool cancelled = false;
        const std::int32_t wrc =
            wait_fence_handle(fence_, compute_pending_, 500'000'000ULL, no_cancel, cancelled);
        if (wrc != kVkSuccess) {
            return make_err(wrc, "vkWaitForFences", "Copy fence wait failed");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> upload_input(const std::vector<std::uint8_t>& input_bytes,
                                                  std::uint64_t size) {
        const std::int32_t rc =
            ops_->write_mapped_memory(device_, staging_mem_, input_bytes.data(), static_cast<std::size_t>(size));
        if (rc != kVkSuccess) {
            return make_err(rc, "vkMapMemory", "Failed to write compute staging buffer");
        }
        return copy_buffer_sync(staging_buf_, buf_a_, size);
    }

    std::optional<VulkanErrorRecord> download_output(VkHandle src_buf,
                                                     std::vector<std::uint8_t>& output_bytes,
                                                     std::uint64_t size) {
        if (auto err = copy_buffer_sync(src_buf, staging_buf_, size)) {
            return err;
        }
        output_bytes.resize(static_cast<std::size_t>(size));
        const std::int32_t rc =
            ops_->read_mapped_memory(device_, staging_mem_, output_bytes.data(), static_cast<std::size_t>(size));
        if (rc != kVkSuccess) {
            output_bytes.clear();
            return make_err(rc, "vkMapMemory", "Failed to read compute staging buffer");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> ensure_graphics_initialized() {
        if (gfx_initialized_) {
            return std::nullopt;
        }
        if (!caps_.selected_graphics_queue_family.has_value()) {
            return make_err(kVkErrorInitializationFailed, "queueFamily", "No graphics queue family");
        }

        depth_format_ = ops_->select_depth_format(phys_device_);

        std::int32_t rc =
            ops_->create_command_pool(device_, *caps_.selected_graphics_queue_family, gfx_cmd_pool_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreateCommandPool", "Failed to create graphics command pool");
        }

        rc = ops_->allocate_command_buffer(device_, gfx_cmd_pool_, gfx_cmd_buf_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkAllocateCommandBuffers", "Failed to allocate graphics command buffer");
        }

        rc = ops_->create_fence(device_, gfx_fence_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreateFence", "Failed to create graphics fence");
        }

        if (caps_.graphics_timestamps_supported) {
            rc = ops_->create_timestamp_query_pool(device_, 2U, gfx_query_pool_);
            if (rc != kVkSuccess) {
                gfx_query_pool_ = kNullVkHandle;
                caps_.graphics_timestamps_supported = false;
                caps_.graphics_recommended_timing_method = "wall_clock_fence";
            }
        }

        rc = ops_->create_texture_descriptor_set_layout(device_, gfx_tex_desc_layout_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreateDescriptorSetLayout", "Failed to create texture descriptor layout");
        }

        rc = ops_->create_graphics_pipeline_layout(
            device_, kNullVkHandle, sizeof(PushConstants), gfx_pipe_layout_plain_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreatePipelineLayout", "Failed to create plain graphics pipeline layout");
        }

        rc = ops_->create_graphics_pipeline_layout(
            device_, gfx_tex_desc_layout_, sizeof(PushConstants), gfx_pipe_layout_tex_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreatePipelineLayout", "Failed to create textured pipeline layout");
        }

        rc = ops_->create_texture_descriptor_pool_and_set(
            device_, gfx_tex_desc_layout_, gfx_tex_desc_pool_, gfx_tex_desc_set_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkAllocateDescriptorSets", "Failed to allocate texture descriptor set");
        }

        rc = ops_->create_render_pass(device_, depth_format_, gfx_render_pass_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkCreateRenderPass", "Failed to create offscreen render pass");
        }

        gfx_initialized_ = true;
        return std::nullopt;
    }

    void release_render_targets() {
        if (gfx_pending_) {
            release_gfx_targets_when_idle_ = true;
            return;
        }
        release_gfx_targets_when_idle_ = false;
        if (device_ == kNullVkHandle) {
            return;
        }
        if (!device_lost_.load(std::memory_order_acquire) && gfx_queue_ != kNullVkHandle) {
            const std::int32_t idle_rc = ops_->queue_wait_idle(gfx_queue_);
            if (idle_rc == kVkErrorDeviceLost) {
                device_lost_.store(true, std::memory_order_release);
            }
        }
        if (gfx_fb_ != kNullVkHandle) { ops_->destroy_framebuffer(device_, gfx_fb_); gfx_fb_ = kNullVkHandle; }
        if (color_view_ != kNullVkHandle) { ops_->destroy_image_view(device_, color_view_); color_view_ = kNullVkHandle; }
        if (color_image_ != kNullVkHandle) { ops_->destroy_image(device_, color_image_); color_image_ = kNullVkHandle; }
        if (color_mem_ != kNullVkHandle) { ops_->free_memory(device_, color_mem_); color_mem_ = kNullVkHandle; }
        if (depth_view_ != kNullVkHandle) { ops_->destroy_image_view(device_, depth_view_); depth_view_ = kNullVkHandle; }
        if (depth_image_ != kNullVkHandle) { ops_->destroy_image(device_, depth_image_); depth_image_ = kNullVkHandle; }
        if (depth_mem_ != kNullVkHandle) { ops_->free_memory(device_, depth_mem_); depth_mem_ = kNullVkHandle; }
        if (gfx_staging_buf_ != kNullVkHandle) { ops_->destroy_buffer(device_, gfx_staging_buf_); gfx_staging_buf_ = kNullVkHandle; }
        if (gfx_staging_mem_ != kNullVkHandle) { ops_->free_memory(device_, gfx_staging_mem_); gfx_staging_mem_ = kNullVkHandle; }
        rt_width_ = 0U;
        rt_height_ = 0U;
        gfx_rt_device_bytes_ = 0ULL;
        gfx_rt_host_bytes_ = 0ULL;
    }

    std::optional<VulkanErrorRecord> ensure_render_targets(std::uint32_t width, std::uint32_t height) {
        if (rt_width_ == width && rt_height_ == height && gfx_fb_ != kNullVkHandle) {
            return std::nullopt;
        }
        release_render_targets();

        std::uint64_t color_alloc = 0ULL;
        std::uint64_t depth_alloc = 0ULL;
        std::uint64_t stg_alloc = 0ULL;
        std::string failed_op;

        std::int32_t rc = ops_->create_allocated_image_2d(
            device_,
            phys_device_,
            width,
            height,
            VulkanImageKind::ColorTarget,
            depth_format_,
            color_image_,
            color_mem_,
            color_view_,
            color_alloc,
            failed_op);
        if (rc != kVkSuccess) {
            release_render_targets();
            return make_err(rc, failed_op.c_str(), "Failed to create offscreen color target");
        }

        rc = ops_->create_allocated_image_2d(
            device_,
            phys_device_,
            width,
            height,
            VulkanImageKind::DepthTarget,
            depth_format_,
            depth_image_,
            depth_mem_,
            depth_view_,
            depth_alloc,
            failed_op);
        if (rc != kVkSuccess) {
            release_render_targets();
            return make_err(rc, failed_op.c_str(), "Failed to create offscreen depth target");
        }

        const std::uint64_t readback_bytes =
            static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * 4ULL;
        rc = ops_->create_allocated_buffer(
            device_,
            phys_device_,
            readback_bytes,
            VulkanBufferKind::ReadbackStaging,
            gfx_staging_buf_,
            gfx_staging_mem_,
            stg_alloc,
            failed_op);
        if (rc != kVkSuccess) {
            release_render_targets();
            return make_err(rc, failed_op.c_str(), "Failed to allocate readback staging buffer");
        }

        rc = ops_->create_framebuffer(
            device_, gfx_render_pass_, color_view_, depth_view_, width, height, gfx_fb_);
        if (rc != kVkSuccess) {
            release_render_targets();
            return make_err(rc, "vkCreateFramebuffer", "Failed to create offscreen framebuffer");
        }

        rt_width_ = width;
        rt_height_ = height;
        gfx_rt_device_bytes_ = color_alloc + depth_alloc;
        gfx_rt_host_bytes_ = stg_alloc;
        return std::nullopt;
    }

    template <typename RecordFn>
    std::optional<VulkanErrorRecord> submit_gfx_oneshot_copy(RecordFn&& recorder) {
        std::int32_t rc = recorder(gfx_cmd_buf_);
        if (rc != kVkSuccess) {
            return make_err(rc, "recordGraphicsCopy", "Graphics oneshot copy recording failed");
        }
        rc = ops_->reset_fence(device_, gfx_fence_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkResetFences", "Graphics oneshot fence reset failed");
        }
        rc = ops_->queue_submit(gfx_queue_, gfx_cmd_buf_, gfx_fence_);
        if (rc != kVkSuccess) {
            return make_err(rc, "vkQueueSubmit", "Graphics oneshot submit failed");
        }
        gfx_pending_ = true;
        const std::atomic<bool> no_cancel{false};
        bool cancelled = false;
        const std::int32_t wrc =
            wait_fence_handle(gfx_fence_, gfx_pending_, 500'000'000ULL, no_cancel, cancelled);
        if (wrc != kVkSuccess) {
            return make_err(wrc, "vkWaitForFences", "Graphics oneshot fence wait failed");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> upload_device_buffer(const void* data,
                                                          std::uint64_t size,
                                                          VulkanBufferKind usage_kind,
                                                          VkHandle& out_buf,
                                                          VkHandle& out_mem,
                                                          std::uint64_t& out_alloc_bytes) {
        VkHandle stg = kNullVkHandle;
        VkHandle stg_mem = kNullVkHandle;
        std::uint64_t stg_alloc = 0ULL;
        std::string failed_op;

        std::int32_t rc = ops_->create_allocated_buffer(
            device_, phys_device_, size, VulkanBufferKind::UploadStaging, stg, stg_mem, stg_alloc, failed_op);
        if (rc != kVkSuccess) {
            return make_err(rc, failed_op.c_str(), "Failed to allocate geometry upload staging buffer");
        }

        rc = ops_->write_mapped_memory(device_, stg_mem, data, static_cast<std::size_t>(size));
        if (rc != kVkSuccess) {
            ops_->destroy_buffer(device_, stg);
            ops_->free_memory(device_, stg_mem);
            return make_err(rc, "vkMapMemory", "Failed to write geometry staging buffer");
        }

        rc = ops_->create_allocated_buffer(
            device_, phys_device_, size, usage_kind, out_buf, out_mem, out_alloc_bytes, failed_op);
        if (rc != kVkSuccess) {
            ops_->destroy_buffer(device_, stg);
            ops_->free_memory(device_, stg_mem);
            return make_err(rc, failed_op.c_str(), "Failed to allocate device geometry buffer");
        }

        const auto copy_err = submit_gfx_oneshot_copy([&](VkHandle cb) {
            return ops_->record_buffer_copy(cb, stg, out_buf, size, false);
        });
        release_upload_staging(stg, stg_mem, stg_alloc, /*is_gfx=*/true);
        return copy_err;
    }

    void release_graphics_assets() {
        if (gfx_pending_) {
            release_gfx_assets_when_idle_ = true;
            return;
        }
        release_gfx_assets_when_idle_ = false;
        if (device_ == kNullVkHandle) {
            return;
        }
        auto destroy_bm = [&](VkHandle& b, VkHandle& m) {
            if (b != kNullVkHandle) { ops_->destroy_buffer(device_, b); b = kNullVkHandle; }
            if (m != kNullVkHandle) { ops_->free_memory(device_, m); m = kNullVkHandle; }
        };
        destroy_bm(grid_vbo_, grid_vbo_mem_);
        destroy_bm(grid_ibo_, grid_ibo_mem_);
        destroy_bm(quad_vbo_, quad_vbo_mem_);
        destroy_bm(quad_ibo_, quad_ibo_mem_);
        destroy_bm(sphere_vbo_, sphere_vbo_mem_);
        destroy_bm(sphere_ibo_, sphere_ibo_mem_);
        grid_index_count_ = 0U;
        quad_index_count_ = 0U;
        sphere_index_count_ = 0U;
        if (tex_sampler_ != kNullVkHandle) { ops_->destroy_sampler(device_, tex_sampler_); tex_sampler_ = kNullVkHandle; }
        if (tex_view_ != kNullVkHandle) { ops_->destroy_image_view(device_, tex_view_); tex_view_ = kNullVkHandle; }
        if (tex_image_ != kNullVkHandle) { ops_->destroy_image(device_, tex_image_); tex_image_ = kNullVkHandle; }
        if (tex_mem_ != kNullVkHandle) { ops_->free_memory(device_, tex_mem_); tex_mem_ = kNullVkHandle; }
        gfx_assets_ready_ = false;
        gfx_assets_device_bytes_ = 0ULL;
    }

    std::optional<VulkanErrorRecord> ensure_graphics_assets() {
        if (gfx_assets_ready_) {
            return std::nullopt;
        }

        std::uint64_t total_asset_bytes = 0ULL;

        // 1. 32x32 triangle grid mesh (2048 triangles)
        {
            constexpr std::uint32_t kN = 32U;
            std::vector<GfxVertex> verts;
            std::vector<std::uint32_t> idxs;
            verts.reserve((kN + 1U) * (kN + 1U));
            idxs.reserve(kN * kN * 6U);
            for (std::uint32_t y = 0U; y <= kN; ++y) {
                const float v = static_cast<float>(y) / static_cast<float>(kN);
                const float ny = v * 2.0f - 1.0f;
                for (std::uint32_t x = 0U; x <= kN; ++x) {
                    const float u = static_cast<float>(x) / static_cast<float>(kN);
                    const float nx = u * 2.0f - 1.0f;
                    verts.push_back(GfxVertex{nx, ny, 0.0f, 0.0f, 0.0f, 1.0f, u, v});
                }
            }
            for (std::uint32_t y = 0U; y < kN; ++y) {
                for (std::uint32_t x = 0U; x < kN; ++x) {
                    const std::uint32_t i0 = y * (kN + 1U) + x;
                    const std::uint32_t i1 = i0 + 1U;
                    const std::uint32_t i2 = i0 + (kN + 1U);
                    const std::uint32_t i3 = i2 + 1U;
                    idxs.push_back(i0);
                    idxs.push_back(i1);
                    idxs.push_back(i3);
                    idxs.push_back(i0);
                    idxs.push_back(i3);
                    idxs.push_back(i2);
                }
            }
            grid_index_count_ = static_cast<std::uint32_t>(idxs.size());
            std::uint64_t alloc_v = 0ULL;
            std::uint64_t alloc_i = 0ULL;
            if (auto err = upload_device_buffer(verts.data(),
                                                verts.size() * sizeof(GfxVertex),
                                                VulkanBufferKind::VertexBuffer,
                                                grid_vbo_,
                                                grid_vbo_mem_,
                                                alloc_v)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_v;
            if (auto err = upload_device_buffer(idxs.data(),
                                                idxs.size() * sizeof(std::uint32_t),
                                                VulkanBufferKind::IndexBuffer,
                                                grid_ibo_,
                                                grid_ibo_mem_,
                                                alloc_i)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_i;
        }

        // 2. Fullscreen quad
        {
            const GfxVertex verts[4] = {
                {-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f},
                { 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f},
                { 1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f},
                {-1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f},
            };
            const std::uint32_t idxs[6] = {0U, 1U, 2U, 0U, 2U, 3U};
            quad_index_count_ = 6U;
            std::uint64_t alloc_v = 0ULL;
            std::uint64_t alloc_i = 0ULL;
            if (auto err = upload_device_buffer(verts, sizeof(verts), VulkanBufferKind::VertexBuffer,
                                                quad_vbo_, quad_vbo_mem_, alloc_v)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_v;
            if (auto err = upload_device_buffer(idxs, sizeof(idxs), VulkanBufferKind::IndexBuffer,
                                                quad_ibo_, quad_ibo_mem_, alloc_i)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_i;
        }

        // 3. Technical UV-sphere mesh (64x32 = 4096 triangles)
        {
            constexpr std::uint32_t kLon = 64U;
            constexpr std::uint32_t kLat = 32U;
            constexpr float kPi = 3.14159265358979f;
            std::vector<GfxVertex> verts;
            std::vector<std::uint32_t> idxs;
            verts.reserve((kLon + 1U) * (kLat + 1U));
            idxs.reserve(kLon * kLat * 6U);
            for (std::uint32_t la = 0U; la <= kLat; ++la) {
                const float v = static_cast<float>(la) / static_cast<float>(kLat);
                const float theta = v * kPi;
                const float st = std::sin(theta);
                const float ct = std::cos(theta);
                for (std::uint32_t lo = 0U; lo <= kLon; ++lo) {
                    const float u = static_cast<float>(lo) / static_cast<float>(kLon);
                    const float phi = u * 2.0f * kPi;
                    const float x = st * std::cos(phi);
                    const float y = st * std::sin(phi);
                    const float z = ct;
                    verts.push_back(GfxVertex{x, y, z, x, y, z, u, v});
                }
            }
            for (std::uint32_t la = 0U; la < kLat; ++la) {
                for (std::uint32_t lo = 0U; lo < kLon; ++lo) {
                    const std::uint32_t i0 = la * (kLon + 1U) + lo;
                    const std::uint32_t i1 = i0 + 1U;
                    const std::uint32_t i2 = i0 + (kLon + 1U);
                    const std::uint32_t i3 = i2 + 1U;
                    idxs.push_back(i0);
                    idxs.push_back(i1);
                    idxs.push_back(i3);
                    idxs.push_back(i0);
                    idxs.push_back(i3);
                    idxs.push_back(i2);
                }
            }
            sphere_index_count_ = static_cast<std::uint32_t>(idxs.size());
            std::uint64_t alloc_v = 0ULL;
            std::uint64_t alloc_i = 0ULL;
            if (auto err = upload_device_buffer(verts.data(),
                                                verts.size() * sizeof(GfxVertex),
                                                VulkanBufferKind::VertexBuffer,
                                                sphere_vbo_,
                                                sphere_vbo_mem_,
                                                alloc_v)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_v;
            if (auto err = upload_device_buffer(idxs.data(),
                                                idxs.size() * sizeof(std::uint32_t),
                                                VulkanBufferKind::IndexBuffer,
                                                sphere_ibo_,
                                                sphere_ibo_mem_,
                                                alloc_i)) {
                release_graphics_assets();
                return err;
            }
            total_asset_bytes += alloc_i;
        }

        // 4. Deterministic 256x256 RGBA8 calibration texture + linear sampler
        {
            const std::vector<std::uint8_t> tex_bytes =
                kaibench::bench::build_reference_calibration_texture_256();
            std::uint64_t tex_alloc = 0ULL;
            std::string failed_op;
            std::int32_t rc = ops_->create_allocated_image_2d(
                device_,
                phys_device_,
                256U,
                256U,
                VulkanImageKind::SampledTexture,
                depth_format_,
                tex_image_,
                tex_mem_,
                tex_view_,
                tex_alloc,
                failed_op);
            if (rc != kVkSuccess) {
                release_graphics_assets();
                return make_err(rc, failed_op.c_str(), "Failed to create calibration texture image");
            }
            total_asset_bytes += tex_alloc;

            VkHandle stg = kNullVkHandle;
            VkHandle stg_mem = kNullVkHandle;
            std::uint64_t stg_alloc = 0ULL;
            rc = ops_->create_allocated_buffer(
                device_,
                phys_device_,
                tex_bytes.size(),
                VulkanBufferKind::UploadStaging,
                stg,
                stg_mem,
                stg_alloc,
                failed_op);
            if (rc != kVkSuccess) {
                release_graphics_assets();
                return make_err(rc, failed_op.c_str(), "Failed to allocate texture staging buffer");
            }
            rc = ops_->write_mapped_memory(device_, stg_mem, tex_bytes.data(), tex_bytes.size());
            if (rc != kVkSuccess) {
                ops_->destroy_buffer(device_, stg);
                ops_->free_memory(device_, stg_mem);
                release_graphics_assets();
                return make_err(rc, "vkMapMemory", "Failed to write texture staging buffer");
            }

            const auto up_err = submit_gfx_oneshot_copy([&](VkHandle cb) {
                return ops_->record_texture_upload(cb, stg, tex_image_, 256U, 256U);
            });
            release_upload_staging(stg, stg_mem, stg_alloc, /*is_gfx=*/true);
            if (up_err) {
                release_graphics_assets();
                return up_err;
            }

            rc = ops_->create_sampler(device_, tex_sampler_);
            if (rc != kVkSuccess) {
                release_graphics_assets();
                return make_err(rc, "vkCreateSampler", "Failed to create calibration texture sampler");
            }

            ops_->update_texture_descriptor_set(device_, gfx_tex_desc_set_, tex_sampler_, tex_view_);
        }

        gfx_assets_device_bytes_ = total_asset_bytes;
        gfx_assets_ready_ = true;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> create_shader_mod(const std::uint32_t* words,
                                                       std::size_t word_count,
                                                       VkHandle& out_mod) {
        if (out_mod != kNullVkHandle) {
            return std::nullopt;
        }
        if (words == nullptr || word_count == 0U) {
            return make_err(kVkErrorInitializationFailed, "shaderModule", "Missing graphics SPIR-V binary");
        }
        const std::int32_t rc = ops_->create_shader_module(device_, words, word_count, out_mod);
        if (rc != kVkSuccess) {
            out_mod = kNullVkHandle;
            return make_err(rc, "vkCreateShaderModule", "Failed to create graphics shader module");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> build_graphics_pipeline(VkHandle vert_mod,
                                                             VkHandle frag_mod,
                                                             VkHandle layout,
                                                             GpuGraphicsWorkloadKind kind,
                                                             VkHandle& out_pipe) {
        const std::int32_t rc = ops_->create_graphics_pipeline(
            device_, vert_mod, frag_mod, layout, gfx_render_pass_, kind, out_pipe);
        if (rc != kVkSuccess) {
            out_pipe = kNullVkHandle;
            return make_err(rc, "vkCreateGraphicsPipelines", "Failed to create graphics pipeline");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> ensure_graphics_pipeline(const GpuGraphicsParams& params,
                                                              VkHandle& out_pipe) {
        switch (params.kind) {
            case GpuGraphicsWorkloadKind::GeometryThroughput:
                if (pipe_geom_ != kNullVkHandle) { out_pipe = pipe_geom_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_geom_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_geom_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_geom_v_, mod_geom_f_, gfx_pipe_layout_plain_, params.kind, pipe_geom_)) return e;
                out_pipe = pipe_geom_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::FillRate:
                if (pipe_fill_ != kNullVkHandle) { out_pipe = pipe_fill_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_quad_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_fill_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_quad_v_, mod_fill_f_, gfx_pipe_layout_plain_, params.kind, pipe_fill_)) return e;
                out_pipe = pipe_fill_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::TextureSampling:
                if (pipe_tex_ != kNullVkHandle) { out_pipe = pipe_tex_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_quad_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_tex_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_quad_v_, mod_tex_f_, gfx_pipe_layout_tex_, params.kind, pipe_tex_)) return e;
                out_pipe = pipe_tex_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::TechnicalPbr:
                if (pipe_pbr_ != kNullVkHandle) { out_pipe = pipe_pbr_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_pbr_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_pbr_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_pbr_v_, mod_pbr_f_, gfx_pipe_layout_plain_, params.kind, pipe_pbr_)) return e;
                out_pipe = pipe_pbr_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::DrawSubmission:
                if (pipe_draw_ != kNullVkHandle) { out_pipe = pipe_draw_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_draw_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_draw_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_draw_v_, mod_draw_f_, gfx_pipe_layout_plain_, params.kind, pipe_draw_)) return e;
                out_pipe = pipe_draw_;
                return std::nullopt;
        }
        return make_err(kVkErrorInitializationFailed, "pipeline", "Unknown graphics workload kind");
    }

    std::optional<VulkanErrorRecord> download_color_image(std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::vector<std::uint8_t>& out_rgba) {
        if (auto err = submit_gfx_oneshot_copy([&](VkHandle cb) {
                return ops_->record_color_readback(cb, color_image_, gfx_staging_buf_, width, height);
            })) {
            return err;
        }

        const std::size_t bytes =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U;
        out_rgba.resize(bytes);
        const std::int32_t rc =
            ops_->read_mapped_memory(device_, gfx_staging_mem_, out_rgba.data(), bytes);
        if (rc != kVkSuccess) {
            out_rgba.clear();
            return make_err(rc, "vkMapMemory", "Failed to read offscreen color readback buffer");
        }
        return std::nullopt;
    }

    void release_graphics_init() {
        if (device_ == kNullVkHandle || !ops_) {
            return;
        }
        if (gfx_render_pass_ != kNullVkHandle) { ops_->destroy_render_pass(device_, gfx_render_pass_); gfx_render_pass_ = kNullVkHandle; }
        if (gfx_tex_desc_pool_ != kNullVkHandle) { ops_->destroy_descriptor_pool(device_, gfx_tex_desc_pool_); gfx_tex_desc_pool_ = kNullVkHandle; }
        if (gfx_pipe_layout_tex_ != kNullVkHandle) { ops_->destroy_pipeline_layout(device_, gfx_pipe_layout_tex_); gfx_pipe_layout_tex_ = kNullVkHandle; }
        if (gfx_pipe_layout_plain_ != kNullVkHandle) { ops_->destroy_pipeline_layout(device_, gfx_pipe_layout_plain_); gfx_pipe_layout_plain_ = kNullVkHandle; }
        if (gfx_tex_desc_layout_ != kNullVkHandle) { ops_->destroy_descriptor_set_layout(device_, gfx_tex_desc_layout_); gfx_tex_desc_layout_ = kNullVkHandle; }
        if (gfx_query_pool_ != kNullVkHandle) { ops_->destroy_query_pool(device_, gfx_query_pool_); gfx_query_pool_ = kNullVkHandle; }
        if (gfx_fence_ != kNullVkHandle) { ops_->destroy_fence(device_, gfx_fence_); gfx_fence_ = kNullVkHandle; }
        if (gfx_cmd_pool_ != kNullVkHandle) { ops_->destroy_command_pool(device_, gfx_cmd_pool_); gfx_cmd_pool_ = kNullVkHandle; }
        gfx_tex_desc_set_ = kNullVkHandle;
        gfx_cmd_buf_ = kNullVkHandle;
        gfx_initialized_ = false;
    }

    void cleanup() {
        if (!ops_) {
            return;
        }
        if (device_ != kNullVkHandle) {
            if (!device_lost_.load(std::memory_order_acquire)) {
                const std::int32_t idle_rc = ops_->device_wait_idle(device_);
                if (idle_rc == kVkErrorDeviceLost) {
                    device_lost_.store(true, std::memory_order_release);
                }
            }
            compute_pending_ = false;
            gfx_pending_ = false;
            release_compute_buffers_when_idle_ = false;
            release_gfx_assets_when_idle_ = false;
            release_gfx_targets_when_idle_ = false;
            drain_deferred_staging(deferred_compute_staging_);
            drain_deferred_staging(deferred_gfx_staging_);

            release_render_targets();
            release_graphics_assets();

            auto destroy_pipe = [&](VkHandle& p) {
                if (p != kNullVkHandle) { ops_->destroy_pipeline(device_, p); p = kNullVkHandle; }
            };
            auto destroy_mod = [&](VkHandle& m) {
                if (m != kNullVkHandle) { ops_->destroy_shader_module(device_, m); m = kNullVkHandle; }
            };
            destroy_pipe(pipe_geom_);
            destroy_pipe(pipe_fill_);
            destroy_pipe(pipe_tex_);
            destroy_pipe(pipe_pbr_);
            destroy_pipe(pipe_draw_);
            destroy_mod(mod_geom_v_);
            destroy_mod(mod_geom_f_);
            destroy_mod(mod_quad_v_);
            destroy_mod(mod_fill_f_);
            destroy_mod(mod_tex_f_);
            destroy_mod(mod_pbr_v_);
            destroy_mod(mod_pbr_f_);
            destroy_mod(mod_draw_v_);
            destroy_mod(mod_draw_f_);
            release_graphics_init();
            gfx_queue_ = kNullVkHandle;

            release_buffers();
            destroy_pipe(pipe_fp32_);
            destroy_mod(mod_fp32_);
            destroy_pipe(pipe_fp16_);
            destroy_mod(mod_fp16_);
            destroy_pipe(pipe_bw_);
            destroy_mod(mod_bw_);
            if (desc_pool_ != kNullVkHandle) { ops_->destroy_descriptor_pool(device_, desc_pool_); desc_pool_ = kNullVkHandle; }
            if (pipeline_layout_ != kNullVkHandle) { ops_->destroy_pipeline_layout(device_, pipeline_layout_); pipeline_layout_ = kNullVkHandle; }
            if (desc_layout_ != kNullVkHandle) { ops_->destroy_descriptor_set_layout(device_, desc_layout_); desc_layout_ = kNullVkHandle; }
            if (query_pool_ != kNullVkHandle) { ops_->destroy_query_pool(device_, query_pool_); query_pool_ = kNullVkHandle; }
            if (fence_ != kNullVkHandle) { ops_->destroy_fence(device_, fence_); fence_ = kNullVkHandle; }
            if (cmd_pool_ != kNullVkHandle) { ops_->destroy_command_pool(device_, cmd_pool_); cmd_pool_ = kNullVkHandle; }
            ops_->destroy_device(device_);
            device_ = kNullVkHandle;
            queue_ = kNullVkHandle;
            cmd_buf_ = kNullVkHandle;
            desc_set_ab_ = kNullVkHandle;
            desc_set_ba_ = kNullVkHandle;
        }
        if (instance_ != kNullVkHandle) {
            ops_->destroy_instance(instance_);
            instance_ = kNullVkHandle;
        }
        phys_device_ = kNullVkHandle;
        initialized_ = false;
    }
};

#if defined(KAIBENCH_TARGET_NS2)

template <typename HandleT>
VkHandle to_handle(HandleT h) noexcept {
    static_assert(sizeof(HandleT) <= sizeof(VkHandle));
    VkHandle out = 0ULL;
    std::memcpy(&out, &h, sizeof(HandleT));
    return out;
}

template <typename HandleT>
HandleT from_handle(VkHandle h) noexcept {
    static_assert(sizeof(HandleT) <= sizeof(VkHandle));
    HandleT out{};
    std::memcpy(&out, &h, sizeof(HandleT));
    return out;
}

VkFormat to_vk_depth_format(VulkanDepthFormat fmt) noexcept {
    switch (fmt) {
        case VulkanDepthFormat::D32Sfloat:
            return VK_FORMAT_D32_SFLOAT;
        case VulkanDepthFormat::D24UnormS8Uint:
            return VK_FORMAT_D24_UNORM_S8_UINT;
        case VulkanDepthFormat::D16Unorm:
            return VK_FORMAT_D16_UNORM;
    }
    return VK_FORMAT_D32_SFLOAT;
}

std::uint32_t find_vk_memory_type(VkPhysicalDevice phys,
                                  std::uint32_t type_filter,
                                  VkMemoryPropertyFlags preferred,
                                  VkMemoryPropertyFlags required) {
    VkPhysicalDeviceMemoryProperties mem_props{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
    for (std::uint32_t i = 0U; i < mem_props.memoryTypeCount; ++i) {
        if ((type_filter & (1U << i)) != 0U &&
            (mem_props.memoryTypes[i].propertyFlags & preferred) == preferred) {
            return i;
        }
    }
    for (std::uint32_t i = 0U; i < mem_props.memoryTypeCount; ++i) {
        if ((type_filter & (1U << i)) != 0U &&
            (mem_props.memoryTypes[i].propertyFlags & required) == required) {
            return i;
        }
    }
    return UINT32_MAX;
}

void make_copy_visible_to_host(VkCommandBuffer cb) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                            nullptr,
                            VK_ACCESS_TRANSFER_WRITE_BIT,
                            VK_ACCESS_HOST_READ_BIT};
    vkCmdPipelineBarrier(cb,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT,
                         0U,
                         1U,
                         &barrier,
                         0U,
                         nullptr,
                         0U,
                         nullptr);
}

class OunceVkDeviceOps final : public IVulkanDeviceOps {
public:
    std::uint64_t monotonic_now_ns() noexcept override {
        const std::uint64_t freq = static_cast<std::uint64_t>(armGetSystemTickFreq());
        const std::uint64_t ticks = static_cast<std::uint64_t>(armGetSystemTick());
        if (freq != 0ULL) {
            const std::uint64_t secs = ticks / freq;
            const std::uint64_t rem = ticks % freq;
            return secs * 1000000000ULL + (rem * 1000000000ULL) / freq;
        }
        const auto tp = std::chrono::steady_clock::now().time_since_epoch();
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(tp).count());
    }

    std::int32_t create_instance(std::uint32_t& out_api_version, VkHandle& out_instance) override {
        out_instance = kNullVkHandle;
        std::uint32_t supported_ver = VK_API_VERSION_1_0;
        if (vkEnumerateInstanceVersion(&supported_ver) != VK_SUCCESS) {
            supported_ver = VK_API_VERSION_1_0;
        }
        const std::uint32_t req_ver =
            (supported_ver >= VK_API_VERSION_1_3) ? VK_API_VERSION_1_3 : supported_ver;

        VkApplicationInfo app_info{};
        app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app_info.pApplicationName = "KaiBench";
        app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
        app_info.pEngineName = "KaiBenchEngine";
        app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);
        app_info.apiVersion = req_ver;

        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app_info;
        VkInstance inst = VK_NULL_HANDLE;
        VkResult rc = vkCreateInstance(&ici, nullptr, &inst);
        if (rc == VK_ERROR_INCOMPATIBLE_DRIVER && req_ver > VK_API_VERSION_1_0) {
            app_info.apiVersion = VK_API_VERSION_1_0;
            rc = vkCreateInstance(&ici, nullptr, &inst);
        }
        if (rc == VK_SUCCESS) {
            instance_api_version_ = app_info.apiVersion;
            out_api_version = app_info.apiVersion;
            out_instance = to_handle(inst);
        }
        return static_cast<std::int32_t>(rc);
    }

    void destroy_instance(VkHandle instance) override {
        if (instance != kNullVkHandle) {
            vkDestroyInstance(from_handle<VkInstance>(instance), nullptr);
        }
    }

    std::int32_t enumerate_first_physical_device(VkHandle instance, VkHandle& out_phys_device) override {
        out_phys_device = kNullVkHandle;
        VkInstance inst = from_handle<VkInstance>(instance);
        std::uint32_t dev_count = 0U;
        VkResult rc = vkEnumeratePhysicalDevices(inst, &dev_count, nullptr);
        if (rc != VK_SUCCESS || dev_count == 0U) {
            return static_cast<std::int32_t>(rc != VK_SUCCESS ? rc : VK_ERROR_INITIALIZATION_FAILED);
        }
        std::vector<VkPhysicalDevice> devs(dev_count);
        rc = vkEnumeratePhysicalDevices(inst, &dev_count, devs.data());
        if (rc != VK_SUCCESS && rc != VK_INCOMPLETE) {
            return static_cast<std::int32_t>(rc);
        }
        if (dev_count == 0U) {
            return static_cast<std::int32_t>(VK_ERROR_INITIALIZATION_FAILED);
        }
        out_phys_device = to_handle(devs[0]);
        return static_cast<std::int32_t>(VK_SUCCESS);
    }

    std::int32_t create_device(VkHandle phys_device,
                               const std::vector<std::uint32_t>& queue_families,
                               bool enable_fp16,
                               std::uint32_t device_api_version,
                               VkHandle& out_device) override {
        out_device = kNullVkHandle;
        const float queue_prio = 1.0f;
        std::vector<VkDeviceQueueCreateInfo> qcis;
        qcis.reserve(queue_families.size());
        for (const std::uint32_t qf : queue_families) {
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = qf;
            qci.queueCount = 1U;
            qci.pQueuePriorities = &queue_prio;
            qcis.push_back(qci);
        }

        VkPhysicalDevice16BitStorageFeatures f16_store{};
        f16_store.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        VkPhysicalDeviceShaderFloat16Int8Features f16_arith{};
        f16_arith.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;

        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = static_cast<std::uint32_t>(qcis.size());
        dci.pQueueCreateInfos = qcis.data();

        std::vector<const char*> dev_exts;
        if (enable_fp16) {
            f16_store.storageBuffer16BitAccess = VK_TRUE;
            f16_arith.shaderFloat16 = VK_TRUE;
            f16_store.pNext = &f16_arith;
            dci.pNext = &f16_store;
            if (device_api_version < VK_API_VERSION_1_2) {
                dev_exts.push_back(VK_KHR_16BIT_STORAGE_EXTENSION_NAME);
                dev_exts.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
            }
        }
        dci.enabledExtensionCount = static_cast<std::uint32_t>(dev_exts.size());
        dci.ppEnabledExtensionNames = dev_exts.empty() ? nullptr : dev_exts.data();

        VkDevice dev = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreateDevice(from_handle<VkPhysicalDevice>(phys_device), &dci, nullptr, &dev);
        if (rc == VK_SUCCESS) {
            out_device = to_handle(dev);
        }
        return static_cast<std::int32_t>(rc);
    }

    void destroy_device(VkHandle device) override {
        if (device != kNullVkHandle) {
            vkDestroyDevice(from_handle<VkDevice>(device), nullptr);
        }
    }

    void get_device_queue(VkHandle device, std::uint32_t queue_family_index, VkHandle& out_queue) override {
        VkQueue q = VK_NULL_HANDLE;
        vkGetDeviceQueue(from_handle<VkDevice>(device), queue_family_index, 0U, &q);
        out_queue = to_handle(q);
    }

    std::int32_t device_wait_idle(VkHandle device) override {
        return static_cast<std::int32_t>(vkDeviceWaitIdle(from_handle<VkDevice>(device)));
    }

    std::int32_t queue_wait_idle(VkHandle queue) override {
        return static_cast<std::int32_t>(vkQueueWaitIdle(from_handle<VkQueue>(queue)));
    }

    std::int32_t query_device_memory_budget(VkHandle phys_device,
                                            bool budget_ext_supported,
                                            std::vector<VulkanMemoryHeapInfo>& out_heaps) override {
        out_heaps.clear();
        VkPhysicalDevice phys = from_handle<VkPhysicalDevice>(phys_device);
        VkPhysicalDeviceMemoryProperties mem_props{};
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget_props{};
        budget_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
        bool got_budget = false;
        if (budget_ext_supported && instance_api_version_ >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceMemoryProperties2 props2{};
            props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
            props2.pNext = &budget_props;
            vkGetPhysicalDeviceMemoryProperties2(phys, &props2);
            mem_props = props2.memoryProperties;
            got_budget = true;
        } else {
            vkGetPhysicalDeviceMemoryProperties(phys, &mem_props);
        }
        out_heaps.reserve(mem_props.memoryHeapCount);
        for (std::uint32_t i = 0U; i < mem_props.memoryHeapCount; ++i) {
            VulkanMemoryHeapInfo hi{};
            hi.heap_index = i;
            hi.flags = static_cast<std::uint32_t>(mem_props.memoryHeaps[i].flags);
            hi.is_device_local =
                (mem_props.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U;
            hi.capacity_bytes = static_cast<std::uint64_t>(mem_props.memoryHeaps[i].size);
            if (got_budget) {
                hi.budget_bytes = static_cast<std::uint64_t>(budget_props.heapBudget[i]);
                hi.usage_bytes = static_cast<std::uint64_t>(budget_props.heapUsage[i]);
            }
            out_heaps.push_back(hi);
        }
        return kVkSuccess;
    }

    VulkanDepthFormat select_depth_format(VkHandle phys_device) override {
        VkPhysicalDevice phys = from_handle<VkPhysicalDevice>(phys_device);
        const struct {
            VkFormat vk;
            VulkanDepthFormat fmt;
        } candidates[3] = {
            {VK_FORMAT_D32_SFLOAT, VulkanDepthFormat::D32Sfloat},
            {VK_FORMAT_D24_UNORM_S8_UINT, VulkanDepthFormat::D24UnormS8Uint},
            {VK_FORMAT_D16_UNORM, VulkanDepthFormat::D16Unorm},
        };
        for (const auto& c : candidates) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(phys, c.vk, &fp);
            if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0U) {
                return c.fmt;
            }
        }
        return VulkanDepthFormat::D16Unorm;
    }

    std::int32_t create_command_pool(VkHandle device,
                                     std::uint32_t queue_family_index,
                                     VkHandle& out_pool) override {
        VkCommandPoolCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = queue_family_index;
        VkCommandPool pool = VK_NULL_HANDLE;
        const VkResult rc = vkCreateCommandPool(from_handle<VkDevice>(device), &cpci, nullptr, &pool);
        if (rc == VK_SUCCESS) out_pool = to_handle(pool);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_command_pool(VkHandle device, VkHandle pool) override {
        if (pool != kNullVkHandle) {
            vkDestroyCommandPool(from_handle<VkDevice>(device), from_handle<VkCommandPool>(pool), nullptr);
        }
    }

    std::int32_t allocate_command_buffer(VkHandle device, VkHandle pool, VkHandle& out_cmd) override {
        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = from_handle<VkCommandPool>(pool);
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1U;
        VkCommandBuffer cb = VK_NULL_HANDLE;
        const VkResult rc = vkAllocateCommandBuffers(from_handle<VkDevice>(device), &cbai, &cb);
        if (rc == VK_SUCCESS) out_cmd = to_handle(cb);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t reset_command_buffer(VkHandle cmd) override {
        return static_cast<std::int32_t>(vkResetCommandBuffer(from_handle<VkCommandBuffer>(cmd), 0U));
    }

    std::int32_t create_fence(VkHandle device, VkHandle& out_fence) override {
        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        VkFence f = VK_NULL_HANDLE;
        const VkResult rc = vkCreateFence(from_handle<VkDevice>(device), &fci, nullptr, &f);
        if (rc == VK_SUCCESS) out_fence = to_handle(f);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_fence(VkHandle device, VkHandle fence) override {
        if (fence != kNullVkHandle) {
            vkDestroyFence(from_handle<VkDevice>(device), from_handle<VkFence>(fence), nullptr);
        }
    }

    std::int32_t reset_fence(VkHandle device, VkHandle fence) override {
        VkFence f = from_handle<VkFence>(fence);
        return static_cast<std::int32_t>(vkResetFences(from_handle<VkDevice>(device), 1U, &f));
    }

    std::int32_t get_fence_status(VkHandle device, VkHandle fence) override {
        return static_cast<std::int32_t>(
            vkGetFenceStatus(from_handle<VkDevice>(device), from_handle<VkFence>(fence)));
    }

    std::int32_t wait_for_fence(VkHandle device, VkHandle fence, std::uint64_t timeout_ns) override {
        VkFence f = from_handle<VkFence>(fence);
        return static_cast<std::int32_t>(
            vkWaitForFences(from_handle<VkDevice>(device), 1U, &f, VK_TRUE, timeout_ns));
    }

    std::int32_t create_timestamp_query_pool(VkHandle device,
                                             std::uint32_t query_count,
                                             VkHandle& out_pool) override {
        VkQueryPoolCreateInfo qpci{};
        qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qpci.queryCount = query_count;
        VkQueryPool qp = VK_NULL_HANDLE;
        const VkResult rc = vkCreateQueryPool(from_handle<VkDevice>(device), &qpci, nullptr, &qp);
        if (rc == VK_SUCCESS) out_pool = to_handle(qp);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_query_pool(VkHandle device, VkHandle pool) override {
        if (pool != kNullVkHandle) {
            vkDestroyQueryPool(from_handle<VkDevice>(device), from_handle<VkQueryPool>(pool), nullptr);
        }
    }

    std::int32_t get_timestamp_query_results(VkHandle device,
                                             VkHandle pool,
                                             std::uint64_t& out_start,
                                             std::uint64_t& out_end) override {
        std::uint64_t ts[2] = {0ULL, 0ULL};
        const VkResult rc = vkGetQueryPoolResults(
            from_handle<VkDevice>(device),
            from_handle<VkQueryPool>(pool),
            0U,
            2U,
            sizeof(ts),
            ts,
            sizeof(std::uint64_t),
            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
        out_start = ts[0];
        out_end = ts[1];
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t create_allocated_buffer(VkHandle device,
                                         VkHandle phys_device,
                                         std::uint64_t size,
                                         VulkanBufferKind kind,
                                         VkHandle& out_buf,
                                         VkHandle& out_mem,
                                         std::uint64_t& out_alloc_size,
                                         std::string& out_failed_op) override {
        out_buf = kNullVkHandle;
        out_mem = kNullVkHandle;
        out_alloc_size = 0ULL;

        VkBufferUsageFlags usage = 0U;
        VkMemoryPropertyFlags preferred = 0U;
        VkMemoryPropertyFlags required = 0U;
        switch (kind) {
            case VulkanBufferKind::DeviceStorage:
                usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                required = 0U;
                break;
            case VulkanBufferKind::ComputeStaging:
                usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                preferred = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
                break;
            case VulkanBufferKind::UploadStaging:
                usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
                preferred = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
                break;
            case VulkanBufferKind::VertexBuffer:
                usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                required = 0U;
                break;
            case VulkanBufferKind::IndexBuffer:
                usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                preferred = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
                required = 0U;
                break;
            case VulkanBufferKind::ReadbackStaging:
                usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
                preferred = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
                required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
                break;
        }

        VkDevice dev = from_handle<VkDevice>(device);
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = static_cast<VkDeviceSize>(size);
        bci.usage = usage;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VkBuffer buf = VK_NULL_HANDLE;
        VkResult rc = vkCreateBuffer(dev, &bci, nullptr, &buf);
        if (rc != VK_SUCCESS) {
            out_failed_op = "vkCreateBuffer";
            return static_cast<std::int32_t>(rc);
        }

        VkMemoryRequirements reqs{};
        vkGetBufferMemoryRequirements(dev, buf, &reqs);
        const std::uint32_t type_idx = find_vk_memory_type(
            from_handle<VkPhysicalDevice>(phys_device), reqs.memoryTypeBits, preferred, required);
        if (type_idx == UINT32_MAX) {
            vkDestroyBuffer(dev, buf, nullptr);
            out_failed_op = "vkAllocateMemory";
            return static_cast<std::int32_t>(VK_ERROR_OUT_OF_DEVICE_MEMORY);
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = type_idx;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        rc = vkAllocateMemory(dev, &mai, nullptr, &mem);
        if (rc != VK_SUCCESS) {
            vkDestroyBuffer(dev, buf, nullptr);
            out_failed_op = "vkAllocateMemory";
            return static_cast<std::int32_t>(rc);
        }

        rc = vkBindBufferMemory(dev, buf, mem, 0ULL);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(dev, mem, nullptr);
            vkDestroyBuffer(dev, buf, nullptr);
            out_failed_op = "vkBindBufferMemory";
            return static_cast<std::int32_t>(rc);
        }

        out_buf = to_handle(buf);
        out_mem = to_handle(mem);
        out_alloc_size = static_cast<std::uint64_t>(reqs.size);
        return kVkSuccess;
    }

    void destroy_buffer(VkHandle device, VkHandle buf) override {
        if (buf != kNullVkHandle) {
            vkDestroyBuffer(from_handle<VkDevice>(device), from_handle<VkBuffer>(buf), nullptr);
        }
    }

    void free_memory(VkHandle device, VkHandle mem) override {
        if (mem != kNullVkHandle) {
            vkFreeMemory(from_handle<VkDevice>(device), from_handle<VkDeviceMemory>(mem), nullptr);
        }
    }

    std::int32_t write_mapped_memory(VkHandle device,
                                     VkHandle mem,
                                     const void* data,
                                     std::size_t size) override {
        VkDevice dev = from_handle<VkDevice>(device);
        VkDeviceMemory dm = from_handle<VkDeviceMemory>(mem);
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(dev, dm, 0ULL, VK_WHOLE_SIZE, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            return static_cast<std::int32_t>(rc != VK_SUCCESS ? rc : VK_ERROR_MEMORY_MAP_FAILED);
        }
        std::memcpy(mapped, data, size);
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, dm, 0ULL, VK_WHOLE_SIZE};
        rc = vkFlushMappedMemoryRanges(dev, 1U, &range);
        vkUnmapMemory(dev, dm);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t read_mapped_memory(VkHandle device,
                                    VkHandle mem,
                                    void* out_data,
                                    std::size_t size) override {
        VkDevice dev = from_handle<VkDevice>(device);
        VkDeviceMemory dm = from_handle<VkDeviceMemory>(mem);
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(dev, dm, 0ULL, VK_WHOLE_SIZE, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            return static_cast<std::int32_t>(rc != VK_SUCCESS ? rc : VK_ERROR_MEMORY_MAP_FAILED);
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, dm, 0ULL, VK_WHOLE_SIZE};
        rc = vkInvalidateMappedMemoryRanges(dev, 1U, &range);
        if (rc == VK_SUCCESS) {
            std::memcpy(out_data, mapped, size);
        }
        vkUnmapMemory(dev, dm);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t create_compute_descriptor_set_layout(VkHandle device, VkHandle& out_layout) override {
        VkDescriptorSetLayoutBinding bindings[2]{};
        bindings[0].binding = 0U;
        bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[0].descriptorCount = 1U;
        bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        bindings[1].binding = 1U;
        bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].descriptorCount = 1U;
        bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = 2U;
        dslci.pBindings = bindings;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreateDescriptorSetLayout(from_handle<VkDevice>(device), &dslci, nullptr, &layout);
        if (rc == VK_SUCCESS) out_layout = to_handle(layout);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_descriptor_set_layout(VkHandle device, VkHandle layout) override {
        if (layout != kNullVkHandle) {
            vkDestroyDescriptorSetLayout(
                from_handle<VkDevice>(device), from_handle<VkDescriptorSetLayout>(layout), nullptr);
        }
    }

    std::int32_t create_compute_pipeline_layout(VkHandle device,
                                                VkHandle desc_layout,
                                                std::uint32_t push_constant_size,
                                                VkHandle& out_layout) override {
        VkDescriptorSetLayout dsl = from_handle<VkDescriptorSetLayout>(desc_layout);
        VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0U, push_constant_size};
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount = 1U;
        plci.pSetLayouts = &dsl;
        plci.pushConstantRangeCount = 1U;
        plci.pPushConstantRanges = &pcr;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreatePipelineLayout(from_handle<VkDevice>(device), &plci, nullptr, &layout);
        if (rc == VK_SUCCESS) out_layout = to_handle(layout);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_pipeline_layout(VkHandle device, VkHandle layout) override {
        if (layout != kNullVkHandle) {
            vkDestroyPipelineLayout(
                from_handle<VkDevice>(device), from_handle<VkPipelineLayout>(layout), nullptr);
        }
    }

    std::int32_t create_compute_descriptor_pool_and_sets(VkHandle device,
                                                         VkHandle desc_layout,
                                                         VkHandle& out_pool,
                                                         VkHandle& out_set_ab,
                                                         VkHandle& out_set_ba) override {
        VkDevice dev = from_handle<VkDevice>(device);
        VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4U};
        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets = 2U;
        dpci.poolSizeCount = 1U;
        dpci.pPoolSizes = &pool_size;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkResult rc = vkCreateDescriptorPool(dev, &dpci, nullptr, &pool);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkDescriptorSetLayout dsl = from_handle<VkDescriptorSetLayout>(desc_layout);
        VkDescriptorSetLayout layouts[2] = {dsl, dsl};
        VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 2U;
        dsai.pSetLayouts = layouts;
        rc = vkAllocateDescriptorSets(dev, &dsai, sets);
        if (rc != VK_SUCCESS) {
            vkDestroyDescriptorPool(dev, pool, nullptr);
            return static_cast<std::int32_t>(rc);
        }
        out_pool = to_handle(pool);
        out_set_ab = to_handle(sets[0]);
        out_set_ba = to_handle(sets[1]);
        return kVkSuccess;
    }

    void destroy_descriptor_pool(VkHandle device, VkHandle pool) override {
        if (pool != kNullVkHandle) {
            vkDestroyDescriptorPool(
                from_handle<VkDevice>(device), from_handle<VkDescriptorPool>(pool), nullptr);
        }
    }

    void update_compute_descriptor_sets(VkHandle device,
                                        VkHandle set_ab,
                                        VkHandle set_ba,
                                        VkHandle buf_a,
                                        VkHandle buf_b,
                                        std::uint64_t size) override {
        VkDescriptorBufferInfo info_a{from_handle<VkBuffer>(buf_a), 0ULL, static_cast<VkDeviceSize>(size)};
        VkDescriptorBufferInfo info_b{from_handle<VkBuffer>(buf_b), 0ULL, static_cast<VkDeviceSize>(size)};
        VkWriteDescriptorSet writes[4]{};
        writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, from_handle<VkDescriptorSet>(set_ab),
                     0U, 0U, 1U, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info_a, nullptr};
        writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, from_handle<VkDescriptorSet>(set_ab),
                     1U, 0U, 1U, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info_b, nullptr};
        writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, from_handle<VkDescriptorSet>(set_ba),
                     0U, 0U, 1U, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info_b, nullptr};
        writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, from_handle<VkDescriptorSet>(set_ba),
                     1U, 0U, 1U, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &info_a, nullptr};
        vkUpdateDescriptorSets(from_handle<VkDevice>(device), 4U, writes, 0U, nullptr);
    }

    std::int32_t create_shader_module(VkHandle device,
                                      const std::uint32_t* words,
                                      std::size_t word_count,
                                      VkHandle& out_mod) override {
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = word_count * sizeof(std::uint32_t);
        smci.pCode = words;
        VkShaderModule mod = VK_NULL_HANDLE;
        const VkResult rc = vkCreateShaderModule(from_handle<VkDevice>(device), &smci, nullptr, &mod);
        if (rc == VK_SUCCESS) out_mod = to_handle(mod);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_shader_module(VkHandle device, VkHandle mod) override {
        if (mod != kNullVkHandle) {
            vkDestroyShaderModule(
                from_handle<VkDevice>(device), from_handle<VkShaderModule>(mod), nullptr);
        }
    }

    std::int32_t create_compute_pipeline(VkHandle device,
                                         VkHandle layout,
                                         VkHandle mod,
                                         VkHandle& out_pipe) override {
        VkComputePipelineCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = from_handle<VkShaderModule>(mod);
        cpci.stage.pName = "main";
        cpci.layout = from_handle<VkPipelineLayout>(layout);
        VkPipeline pipe = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreateComputePipelines(from_handle<VkDevice>(device), VK_NULL_HANDLE, 1U, &cpci, nullptr, &pipe);
        if (rc == VK_SUCCESS) out_pipe = to_handle(pipe);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_pipeline(VkHandle device, VkHandle pipe) override {
        if (pipe != kNullVkHandle) {
            vkDestroyPipeline(from_handle<VkDevice>(device), from_handle<VkPipeline>(pipe), nullptr);
        }
    }

    std::int32_t record_buffer_copy(VkHandle cmd_buf,
                                    VkHandle src,
                                    VkHandle dst,
                                    std::uint64_t size,
                                    bool make_host_visible) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkResult rc = vkResetCommandBuffer(cb, 0U);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = vkBeginCommandBuffer(cb, &bi);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkBufferCopy region{0ULL, 0ULL, static_cast<VkDeviceSize>(size)};
        vkCmdCopyBuffer(cb, from_handle<VkBuffer>(src), from_handle<VkBuffer>(dst), 1U, &region);
        if (make_host_visible) {
            make_copy_visible_to_host(cb);
        }
        return static_cast<std::int32_t>(vkEndCommandBuffer(cb));
    }

    std::int32_t record_compute_dispatch(VkHandle cmd_buf,
                                         VkHandle query_pool,
                                         bool use_ts,
                                         VkHandle pipeline,
                                         VkHandle pipeline_layout,
                                         VkHandle desc_set_ab,
                                         VkHandle desc_set_ba,
                                         const GpuDispatchParams& params) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkResult rc = vkResetCommandBuffer(cb, 0U);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = vkBeginCommandBuffer(cb, &bi);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkQueryPool qp = from_handle<VkQueryPool>(query_pool);
        if (use_ts) {
            vkCmdResetQueryPool(cb, qp, 0U, 2U);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0U);
        }

        const std::uint32_t passes = (params.passes == 0U) ? 1U : params.passes;
        const std::uint32_t wg = params.workgroup_size_x;
        const std::uint32_t groups_x = (params.element_count + wg - 1U) / wg;
        VkPipelineLayout pl = from_handle<VkPipelineLayout>(pipeline_layout);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, from_handle<VkPipeline>(pipeline));
        for (std::uint32_t p = 0U; p < passes; ++p) {
            VkDescriptorSet dset = ((p % 2U) == 0U)
                                       ? from_handle<VkDescriptorSet>(desc_set_ab)
                                       : from_handle<VkDescriptorSet>(desc_set_ba);
            vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0U, 1U, &dset, 0U, nullptr);

            PushConstants pc{};
            pc.u0 = params.element_count;
            if (params.kernel == GpuKernelKind::BufferBandwidth) {
                pc.u1 = p;
                pc.f0 = params.bias;
                pc.f1 = 0.0f;
            } else {
                pc.u1 = params.iterations;
                pc.f0 = params.scale;
                pc.f1 = params.bias;
            }
            vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(PushConstants), &pc);
            vkCmdDispatch(cb, groups_x, 1U, 1U);

            if (p + 1U < passes) {
                VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                        nullptr,
                                        VK_ACCESS_SHADER_WRITE_BIT,
                                        VK_ACCESS_SHADER_READ_BIT};
                vkCmdPipelineBarrier(cb,
                                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     0U,
                                     1U,
                                     &barrier,
                                     0U,
                                     nullptr,
                                     0U,
                                     nullptr);
            }
        }

        VkMemoryBarrier end_barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                    nullptr,
                                    VK_ACCESS_SHADER_WRITE_BIT,
                                    VK_ACCESS_TRANSFER_READ_BIT};
        vkCmdPipelineBarrier(cb,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0U,
                             1U,
                             &end_barrier,
                             0U,
                             nullptr,
                             0U,
                             nullptr);

        if (use_ts) {
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1U);
        }
        return static_cast<std::int32_t>(vkEndCommandBuffer(cb));
    }

    std::int32_t queue_submit(VkHandle queue, VkHandle cmd_buf, VkHandle fence) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1U;
        si.pCommandBuffers = &cb;
        return static_cast<std::int32_t>(
            vkQueueSubmit(from_handle<VkQueue>(queue), 1U, &si, from_handle<VkFence>(fence)));
    }

    std::int32_t create_texture_descriptor_set_layout(VkHandle device, VkHandle& out_layout) override {
        VkDescriptorSetLayoutBinding tex_binding{};
        tex_binding.binding = 0U;
        tex_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        tex_binding.descriptorCount = 1U;
        tex_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = 1U;
        dslci.pBindings = &tex_binding;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreateDescriptorSetLayout(from_handle<VkDevice>(device), &dslci, nullptr, &layout);
        if (rc == VK_SUCCESS) out_layout = to_handle(layout);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t create_graphics_pipeline_layout(VkHandle device,
                                                 VkHandle optional_desc_layout,
                                                 std::uint32_t push_constant_size,
                                                 VkHandle& out_layout) override {
        VkPushConstantRange pcr{
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0U, push_constant_size};
        VkDescriptorSetLayout dsl = from_handle<VkDescriptorSetLayout>(optional_desc_layout);
        VkPipelineLayoutCreateInfo plci{};
        plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        if (optional_desc_layout != kNullVkHandle) {
            plci.setLayoutCount = 1U;
            plci.pSetLayouts = &dsl;
        }
        plci.pushConstantRangeCount = 1U;
        plci.pPushConstantRanges = &pcr;
        VkPipelineLayout layout = VK_NULL_HANDLE;
        const VkResult rc =
            vkCreatePipelineLayout(from_handle<VkDevice>(device), &plci, nullptr, &layout);
        if (rc == VK_SUCCESS) out_layout = to_handle(layout);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t create_texture_descriptor_pool_and_set(VkHandle device,
                                                        VkHandle desc_layout,
                                                        VkHandle& out_pool,
                                                        VkHandle& out_set) override {
        VkDevice dev = from_handle<VkDevice>(device);
        VkDescriptorPoolSize dps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1U};
        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets = 1U;
        dpci.poolSizeCount = 1U;
        dpci.pPoolSizes = &dps;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        VkResult rc = vkCreateDescriptorPool(dev, &dpci, nullptr, &pool);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkDescriptorSetLayout dsl = from_handle<VkDescriptorSetLayout>(desc_layout);
        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = pool;
        dsai.descriptorSetCount = 1U;
        dsai.pSetLayouts = &dsl;
        VkDescriptorSet set = VK_NULL_HANDLE;
        rc = vkAllocateDescriptorSets(dev, &dsai, &set);
        if (rc != VK_SUCCESS) {
            vkDestroyDescriptorPool(dev, pool, nullptr);
            return static_cast<std::int32_t>(rc);
        }
        out_pool = to_handle(pool);
        out_set = to_handle(set);
        return kVkSuccess;
    }

    std::int32_t create_render_pass(VkHandle device,
                                    VulkanDepthFormat depth_format,
                                    VkHandle& out_render_pass) override {
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        attachments[1].format = to_vk_depth_format(depth_format);
        attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference color_ref{0U, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depth_ref{1U, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1U;
        subpass.pColorAttachments = &color_ref;
        subpass.pDepthStencilAttachment = &depth_ref;

        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0U;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 2U;
        rpci.pAttachments = attachments;
        rpci.subpassCount = 1U;
        rpci.pSubpasses = &subpass;
        rpci.dependencyCount = 1U;
        rpci.pDependencies = &dep;
        VkRenderPass rp = VK_NULL_HANDLE;
        const VkResult rc = vkCreateRenderPass(from_handle<VkDevice>(device), &rpci, nullptr, &rp);
        if (rc == VK_SUCCESS) out_render_pass = to_handle(rp);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_render_pass(VkHandle device, VkHandle render_pass) override {
        if (render_pass != kNullVkHandle) {
            vkDestroyRenderPass(
                from_handle<VkDevice>(device), from_handle<VkRenderPass>(render_pass), nullptr);
        }
    }

    std::int32_t create_allocated_image_2d(VkHandle device,
                                           VkHandle phys_device,
                                           std::uint32_t width,
                                           std::uint32_t height,
                                           VulkanImageKind kind,
                                           VulkanDepthFormat depth_format,
                                           VkHandle& out_img,
                                           VkHandle& out_mem,
                                           VkHandle& out_view,
                                           std::uint64_t& out_alloc_size,
                                           std::string& out_failed_op) override {
        out_img = kNullVkHandle;
        out_mem = kNullVkHandle;
        out_view = kNullVkHandle;
        out_alloc_size = 0ULL;

        VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        VkImageUsageFlags usage = 0U;
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        switch (kind) {
            case VulkanImageKind::ColorTarget:
                format = VK_FORMAT_R8G8B8A8_UNORM;
                usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                break;
            case VulkanImageKind::DepthTarget:
                format = to_vk_depth_format(depth_format);
                usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
                aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
                break;
            case VulkanImageKind::SampledTexture:
                format = VK_FORMAT_R8G8B8A8_UNORM;
                usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
                aspect = VK_IMAGE_ASPECT_COLOR_BIT;
                break;
        }

        VkDevice dev = from_handle<VkDevice>(device);
        VkImageCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = format;
        ici.extent = {width, height, 1U};
        ici.mipLevels = 1U;
        ici.arrayLayers = 1U;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = usage;
        ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

        VkImage img = VK_NULL_HANDLE;
        VkResult rc = vkCreateImage(dev, &ici, nullptr, &img);
        if (rc != VK_SUCCESS) {
            out_failed_op = "vkCreateImage";
            return static_cast<std::int32_t>(rc);
        }

        VkMemoryRequirements reqs{};
        vkGetImageMemoryRequirements(dev, img, &reqs);
        const std::uint32_t type_idx = find_vk_memory_type(
            from_handle<VkPhysicalDevice>(phys_device),
            reqs.memoryTypeBits,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
            0U);
        if (type_idx == UINT32_MAX) {
            vkDestroyImage(dev, img, nullptr);
            out_failed_op = "vkAllocateMemory";
            return static_cast<std::int32_t>(VK_ERROR_OUT_OF_DEVICE_MEMORY);
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = type_idx;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        rc = vkAllocateMemory(dev, &mai, nullptr, &mem);
        if (rc != VK_SUCCESS) {
            vkDestroyImage(dev, img, nullptr);
            out_failed_op = "vkAllocateMemory";
            return static_cast<std::int32_t>(rc);
        }

        rc = vkBindImageMemory(dev, img, mem, 0ULL);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(dev, mem, nullptr);
            vkDestroyImage(dev, img, nullptr);
            out_failed_op = "vkBindImageMemory";
            return static_cast<std::int32_t>(rc);
        }

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = format;
        ivci.subresourceRange = {aspect, 0U, 1U, 0U, 1U};
        VkImageView view = VK_NULL_HANDLE;
        rc = vkCreateImageView(dev, &ivci, nullptr, &view);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(dev, mem, nullptr);
            vkDestroyImage(dev, img, nullptr);
            out_failed_op = "vkCreateImageView";
            return static_cast<std::int32_t>(rc);
        }

        out_img = to_handle(img);
        out_mem = to_handle(mem);
        out_view = to_handle(view);
        out_alloc_size = static_cast<std::uint64_t>(reqs.size);
        return kVkSuccess;
    }

    void destroy_image_view(VkHandle device, VkHandle view) override {
        if (view != kNullVkHandle) {
            vkDestroyImageView(from_handle<VkDevice>(device), from_handle<VkImageView>(view), nullptr);
        }
    }

    void destroy_image(VkHandle device, VkHandle img) override {
        if (img != kNullVkHandle) {
            vkDestroyImage(from_handle<VkDevice>(device), from_handle<VkImage>(img), nullptr);
        }
    }

    std::int32_t create_framebuffer(VkHandle device,
                                    VkHandle render_pass,
                                    VkHandle color_view,
                                    VkHandle depth_view,
                                    std::uint32_t width,
                                    std::uint32_t height,
                                    VkHandle& out_fb) override {
        VkImageView views[2] = {
            from_handle<VkImageView>(color_view),
            from_handle<VkImageView>(depth_view),
        };
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = from_handle<VkRenderPass>(render_pass);
        fbci.attachmentCount = 2U;
        fbci.pAttachments = views;
        fbci.width = width;
        fbci.height = height;
        fbci.layers = 1U;
        VkFramebuffer fb = VK_NULL_HANDLE;
        const VkResult rc = vkCreateFramebuffer(from_handle<VkDevice>(device), &fbci, nullptr, &fb);
        if (rc == VK_SUCCESS) out_fb = to_handle(fb);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_framebuffer(VkHandle device, VkHandle fb) override {
        if (fb != kNullVkHandle) {
            vkDestroyFramebuffer(
                from_handle<VkDevice>(device), from_handle<VkFramebuffer>(fb), nullptr);
        }
    }

    std::int32_t create_sampler(VkHandle device, VkHandle& out_sampler) override {
        VkSamplerCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.maxLod = 0.0f;
        VkSampler sampler = VK_NULL_HANDLE;
        const VkResult rc = vkCreateSampler(from_handle<VkDevice>(device), &sci, nullptr, &sampler);
        if (rc == VK_SUCCESS) out_sampler = to_handle(sampler);
        return static_cast<std::int32_t>(rc);
    }

    void destroy_sampler(VkHandle device, VkHandle sampler) override {
        if (sampler != kNullVkHandle) {
            vkDestroySampler(from_handle<VkDevice>(device), from_handle<VkSampler>(sampler), nullptr);
        }
    }

    void update_texture_descriptor_set(VkHandle device,
                                       VkHandle desc_set,
                                       VkHandle sampler,
                                       VkHandle image_view) override {
        VkDescriptorImageInfo dii{
            from_handle<VkSampler>(sampler),
            from_handle<VkImageView>(image_view),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        };
        VkWriteDescriptorSet wds{};
        wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wds.dstSet = from_handle<VkDescriptorSet>(desc_set);
        wds.dstBinding = 0U;
        wds.descriptorCount = 1U;
        wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        wds.pImageInfo = &dii;
        vkUpdateDescriptorSets(from_handle<VkDevice>(device), 1U, &wds, 0U, nullptr);
    }

    std::int32_t record_texture_upload(VkHandle cmd_buf,
                                       VkHandle staging_buf,
                                       VkHandle tex_image,
                                       std::uint32_t width,
                                       std::uint32_t height) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkResult rc = vkResetCommandBuffer(cb, 0U);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = vkBeginCommandBuffer(cb, &bi);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkImage img = from_handle<VkImage>(tex_image);
        VkImageMemoryBarrier to_dst{};
        to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image = img;
        to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        to_dst.srcAccessMask = 0U;
        to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0U,
                             0U, nullptr, 0U, nullptr, 1U, &to_dst);

        VkBufferImageCopy bic{};
        bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
        bic.imageExtent = {width, height, 1U};
        vkCmdCopyBufferToImage(
            cb, from_handle<VkBuffer>(staging_buf), img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &bic);

        VkImageMemoryBarrier to_srv{};
        to_srv.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_srv.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_srv.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_srv.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_srv.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_srv.image = img;
        to_srv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
        to_srv.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_srv.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0U,
                             0U, nullptr, 0U, nullptr, 1U, &to_srv);

        return static_cast<std::int32_t>(vkEndCommandBuffer(cb));
    }

    std::int32_t record_color_readback(VkHandle cmd_buf,
                                       VkHandle color_image,
                                       VkHandle staging_buf,
                                       std::uint32_t width,
                                       std::uint32_t height) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkResult rc = vkResetCommandBuffer(cb, 0U);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = vkBeginCommandBuffer(cb, &bi);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkBufferImageCopy bic{};
        bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
        bic.imageExtent = {width, height, 1U};
        vkCmdCopyImageToBuffer(cb,
                               from_handle<VkImage>(color_image),
                               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               from_handle<VkBuffer>(staging_buf),
                               1U,
                               &bic);
        make_copy_visible_to_host(cb);
        return static_cast<std::int32_t>(vkEndCommandBuffer(cb));
    }

    std::int32_t create_graphics_pipeline(VkHandle device,
                                          VkHandle vert_mod,
                                          VkHandle frag_mod,
                                          VkHandle layout,
                                          VkHandle render_pass,
                                          GpuGraphicsWorkloadKind kind,
                                          VkHandle& out_pipe) override {
        const bool use_vertex_input = (kind != GpuGraphicsWorkloadKind::DrawSubmission);
        const bool depth_test = (kind != GpuGraphicsWorkloadKind::DrawSubmission);
        const VkCompareOp depth_op =
            (kind == GpuGraphicsWorkloadKind::FillRate || kind == GpuGraphicsWorkloadKind::TextureSampling)
                ? VK_COMPARE_OP_LESS_OR_EQUAL
                : (kind == GpuGraphicsWorkloadKind::DrawSubmission ? VK_COMPARE_OP_ALWAYS
                                                                   : VK_COMPARE_OP_LESS);

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = from_handle<VkShaderModule>(vert_mod);
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = from_handle<VkShaderModule>(frag_mod);
        stages[1].pName = "main";

        VkVertexInputBindingDescription bind_desc{0U, sizeof(GfxVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        VkVertexInputAttributeDescription attr_descs[3]{};
        attr_descs[0] = {0U, 0U, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GfxVertex, px)};
        attr_descs[1] = {1U, 0U, VK_FORMAT_R32G32B32_SFLOAT, offsetof(GfxVertex, nx)};
        attr_descs[2] = {2U, 0U, VK_FORMAT_R32G32_SFLOAT, offsetof(GfxVertex, u)};

        VkPipelineVertexInputStateCreateInfo vis{};
        vis.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        if (use_vertex_input) {
            vis.vertexBindingDescriptionCount = 1U;
            vis.pVertexBindingDescriptions = &bind_desc;
            vis.vertexAttributeDescriptionCount = 3U;
            vis.pVertexAttributeDescriptions = attr_descs;
        }

        VkPipelineInputAssemblyStateCreateInfo ias{};
        ias.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ias.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo vps{};
        vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vps.viewportCount = 1U;
        vps.scissorCount = 1U;

        VkPipelineRasterizationStateCreateInfo rs{};
        rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rs.polygonMode = VK_POLYGON_MODE_FILL;
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rs.lineWidth = 1.0f;

        VkPipelineMultisampleStateCreateInfo ms{};
        ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo dss{};
        dss.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        dss.depthTestEnable = depth_test ? VK_TRUE : VK_FALSE;
        dss.depthWriteEnable = depth_test ? VK_TRUE : VK_FALSE;
        dss.depthCompareOp = depth_op;

        VkPipelineColorBlendAttachmentState cba{};
        cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo cbs{};
        cbs.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cbs.attachmentCount = 1U;
        cbs.pAttachments = &cba;

        const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dys{};
        dys.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dys.dynamicStateCount = 2U;
        dys.pDynamicStates = dyn_states;

        VkGraphicsPipelineCreateInfo gpci{};
        gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gpci.stageCount = 2U;
        gpci.pStages = stages;
        gpci.pVertexInputState = &vis;
        gpci.pInputAssemblyState = &ias;
        gpci.pViewportState = &vps;
        gpci.pRasterizationState = &rs;
        gpci.pMultisampleState = &ms;
        gpci.pDepthStencilState = &dss;
        gpci.pColorBlendState = &cbs;
        gpci.pDynamicState = &dys;
        gpci.layout = from_handle<VkPipelineLayout>(layout);
        gpci.renderPass = from_handle<VkRenderPass>(render_pass);
        gpci.subpass = 0U;

        VkPipeline pipe = VK_NULL_HANDLE;
        const VkResult rc = vkCreateGraphicsPipelines(
            from_handle<VkDevice>(device), VK_NULL_HANDLE, 1U, &gpci, nullptr, &pipe);
        if (rc == VK_SUCCESS) out_pipe = to_handle(pipe);
        return static_cast<std::int32_t>(rc);
    }

    std::int32_t record_graphics_frame(VkHandle cmd_buf,
                                       VkHandle query_pool,
                                       bool use_ts,
                                       VkHandle render_pass,
                                       VkHandle framebuffer,
                                       VkHandle pipeline,
                                       VkHandle pipe_layout_plain,
                                       VkHandle pipe_layout_tex,
                                       VkHandle tex_desc_set,
                                       VkHandle vbo,
                                       VkHandle ibo,
                                       std::uint32_t index_count,
                                       const GpuGraphicsParams& params,
                                       std::uint32_t frame_idx) override {
        VkCommandBuffer cb = from_handle<VkCommandBuffer>(cmd_buf);
        VkResult rc = vkResetCommandBuffer(cb, 0U);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        rc = vkBeginCommandBuffer(cb, &bi);
        if (rc != VK_SUCCESS) return static_cast<std::int32_t>(rc);

        VkQueryPool qp = from_handle<VkQueryPool>(query_pool);
        if (use_ts) {
            vkCmdResetQueryPool(cb, qp, 0U, 2U);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0U);
        }

        VkClearValue clears[2]{};
        clears[0].color = {{16.0f / 255.0f, 17.0f / 255.0f, 20.0f / 255.0f, 1.0f}};
        clears[1].depthStencil = {1.0f, 0U};

        VkRenderPassBeginInfo rpbi{};
        rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass = from_handle<VkRenderPass>(render_pass);
        rpbi.framebuffer = from_handle<VkFramebuffer>(framebuffer);
        rpbi.renderArea.offset = {0, 0};
        rpbi.renderArea.extent = {params.width, params.height};
        rpbi.clearValueCount = 2U;
        rpbi.pClearValues = clears;

        vkCmdBeginRenderPass(cb, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport vp{0.0f, 0.0f, static_cast<float>(params.width), static_cast<float>(params.height), 0.0f, 1.0f};
        vkCmdSetViewport(cb, 0U, 1U, &vp);
        VkRect2D scissor{{0, 0}, {params.width, params.height}};
        vkCmdSetScissor(cb, 0U, 1U, &scissor);

        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, from_handle<VkPipeline>(pipeline));

        const VkDeviceSize zero_off = 0ULL;
        const VkShaderStageFlags pc_stages =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        VkPipelineLayout plain_pl = from_handle<VkPipelineLayout>(pipe_layout_plain);
        VkPipelineLayout tex_pl = from_handle<VkPipelineLayout>(pipe_layout_tex);
        VkBuffer vb = from_handle<VkBuffer>(vbo);
        VkBuffer ib = from_handle<VkBuffer>(ibo);

        switch (params.kind) {
            case GpuGraphicsWorkloadKind::GeometryThroughput: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &vb, &zero_off);
                vkCmdBindIndexBuffer(cb, ib, 0ULL, VK_INDEX_TYPE_UINT32);
                PushConstants pc{params.batch_count, frame_idx, 0.85f, 0.70f};
                vkCmdPushConstants(cb, plain_pl, pc_stages, 0U, sizeof(pc), &pc);
                vkCmdDrawIndexed(cb, index_count, params.batch_count, 0U, 0, 0U);
                break;
            }
            case GpuGraphicsWorkloadKind::FillRate: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &vb, &zero_off);
                vkCmdBindIndexBuffer(cb, ib, 0ULL, VK_INDEX_TYPE_UINT32);
                const std::uint32_t layers = (params.batch_count == 0U) ? 1U : params.batch_count;
                for (std::uint32_t k = 0U; k < layers; ++k) {
                    const float z = 0.90f - 0.80f * (static_cast<float>(k) / static_cast<float>(layers));
                    PushConstants pc{k, layers, z, 0.0f};
                    vkCmdPushConstants(cb, plain_pl, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDrawIndexed(cb, index_count, 1U, 0U, 0, 0U);
                }
                break;
            }
            case GpuGraphicsWorkloadKind::TextureSampling: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &vb, &zero_off);
                vkCmdBindIndexBuffer(cb, ib, 0ULL, VK_INDEX_TYPE_UINT32);
                VkDescriptorSet ds = from_handle<VkDescriptorSet>(tex_desc_set);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, tex_pl, 0U, 1U, &ds, 0U, nullptr);
                const std::uint32_t layers = (params.batch_count == 0U) ? 1U : params.batch_count;
                for (std::uint32_t k = 0U; k < layers; ++k) {
                    const float z = 0.90f - 0.80f * (static_cast<float>(k) / static_cast<float>(layers));
                    PushConstants pc{k, layers, z, 1.0f / 256.0f};
                    vkCmdPushConstants(cb, tex_pl, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDrawIndexed(cb, index_count, 1U, 0U, 0, 0U);
                }
                break;
            }
            case GpuGraphicsWorkloadKind::TechnicalPbr: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &vb, &zero_off);
                vkCmdBindIndexBuffer(cb, ib, 0ULL, VK_INDEX_TYPE_UINT32);
                const float cols = (params.batch_count <= 4U) ? 2.0f : 4.0f;
                PushConstants pc{params.batch_count, frame_idx, cols, 2.0f};
                vkCmdPushConstants(cb, plain_pl, pc_stages, 0U, sizeof(pc), &pc);
                vkCmdDrawIndexed(cb, index_count, params.batch_count, 0U, 0, 0U);
                break;
            }
            case GpuGraphicsWorkloadKind::DrawSubmission: {
                const std::uint32_t draws = (params.batch_count == 0U) ? 1U : params.batch_count;
                const float cols = (draws <= 1000U) ? 40.0f : 50.0f;
                const float rows = (draws <= 1000U) ? 25.0f : 40.0f;
                for (std::uint32_t d = 0U; d < draws; ++d) {
                    PushConstants pc{d, draws, cols, rows};
                    vkCmdPushConstants(cb, plain_pl, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDraw(cb, 6U, 1U, 0U, 0U);
                }
                break;
            }
        }

        vkCmdEndRenderPass(cb);

        if (use_ts) {
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, qp, 1U);
        }
        return static_cast<std::int32_t>(vkEndCommandBuffer(cb));
    }

private:
    std::uint32_t instance_api_version_{0U};
};

#endif

}  // namespace

bool check_vulkan_device_memory_budget(const VulkanCapabilityReport& caps,
                                       std::uint64_t required_bytes,
                                       std::uint64_t& out_available_bytes) noexcept {
    out_available_bytes = 0ULL;
    if (required_bytes == 0ULL) {
        return true;
    }
    bool has_budget = false;
    constexpr auto max_bytes = std::numeric_limits<std::uint64_t>::max();
    for (const auto& h : caps.memory_heaps) {
        if (h.is_device_local && h.budget_bytes.has_value()) {
            has_budget = true;
            const std::uint64_t used = h.usage_bytes.value_or(0ULL);
            const std::uint64_t avail = (*h.budget_bytes > used) ? (*h.budget_bytes - used) : 0ULL;
            out_available_bytes += std::min(avail, max_bytes - out_available_bytes);
        }
    }
    return !has_budget || out_available_bytes >= required_bytes;
}

bool is_vulkan_oom_result(std::int32_t vk_result) noexcept {
    // VK_ERROR_OUT_OF_HOST_MEMORY (-1), VK_ERROR_OUT_OF_DEVICE_MEMORY (-2)
    return vk_result == -1 || vk_result == -2;
}

std::string merge_gpu_timing_methods(const std::string& current_method,
                                     const std::string& next_method) {
    if (current_method == "wall_clock_fence" || next_method == "wall_clock_fence") {
        return "wall_clock_fence";
    }
    return next_method.empty() ? current_method : next_method;
}

std::shared_ptr<IGpuBackend> create_vulkan_backend_with_ops(const VulkanCapabilityReport& caps,
                                                            std::shared_ptr<IVulkanDeviceOps> ops) {
    return std::make_shared<VulkanGpuBackend>(caps, std::move(ops));
}

std::shared_ptr<IGpuBackend> create_default_gpu_backend(const VulkanCapabilityReport& caps) {
#if defined(KAIBENCH_TARGET_NS2)
    auto backend = std::make_shared<VulkanGpuBackend>(caps, std::make_shared<OunceVkDeviceOps>());
    backend->initialize();
    return backend;
#else
    return std::make_shared<VulkanGpuBackend>(caps, nullptr);
#endif
}

std::shared_ptr<IGpuBackend> probe_and_create_default_gpu_backend(
    VulkanCapabilityReport& out_caps) {
    out_caps = probe_default_vulkan_capabilities();
    auto backend = create_default_gpu_backend(out_caps);
    out_caps = backend->capabilities();
    return backend;
}

}  // namespace kaibench::gpu
