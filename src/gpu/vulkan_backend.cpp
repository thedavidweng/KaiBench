#include "gpu/vulkan_backend.hpp"
#include "bench/gpu_workloads.hpp"
#include "compiled_shaders.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

#if defined(KAIBENCH_TARGET_NS2)
#include <switch.h>
#include <vulkan/vulkan.h>
#endif

namespace kaibench::gpu {

namespace {

#if defined(KAIBENCH_TARGET_NS2)

std::uint64_t monotonic_now_ns() noexcept {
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

class OunceVkComputeBackend final : public IGpuBackend {
public:
    explicit OunceVkComputeBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {
        if (!caps_.available) {
            if (caps_.fatal_error.has_value()) {
                init_error_ = *caps_.fatal_error;
            } else {
                init_error_ = VulkanErrorRecord{
                    "vulkan",
                    caps_.init_result != 0 ? caps_.init_result : -3,
                    format_vk_result(caps_.init_result != 0 ? caps_.init_result : -3),
                    "Vulkan context unavailable (no CPU fallback)",
                    "OunceVkComputeBackend",
                };
            }
        }
    }

    ~OunceVkComputeBackend() override { cleanup(); }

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
            return GpuDispatchResult{
                false,
                caps_.init_result != 0 ? caps_.init_result : -3,
                false,
                false,
                true,
                "wall_clock_fence",
                0ULL,
                init_error_,
            };
        }

        if (device_lost_.load(std::memory_order_acquire)) {
            return make_device_lost_result("Previous Vulkan device loss");
        }

        if (params.kernel == GpuKernelKind::Fp16Fma &&
            !(caps_.features.shader_float16 && caps_.features.storage_buffer_16bit_access)) {
            return GpuDispatchResult{
                false,
                static_cast<std::int32_t>(VK_ERROR_FEATURE_NOT_PRESENT),
                false,
                false,
                true,
                fallback_method,
                0ULL,
                VulkanErrorRecord{
                    "vulkan",
                    static_cast<std::int32_t>(VK_ERROR_FEATURE_NOT_PRESENT),
                    format_vk_result(static_cast<std::int32_t>(VK_ERROR_FEATURE_NOT_PRESENT)),
                    "Requires shaderFloat16 and storageBuffer16BitAccess",
                    params.test_id,
                },
            };
        }

        if (!caps_.selected_compute_queue_family) {
            auto result = handle_vk_failure(VK_ERROR_FEATURE_NOT_PRESENT, "No compute queue family", fallback_method);
            result.unsupported = true;
            return result;
        }
        if (params.workgroup_size_x != 64U) {
            return handle_vk_failure(VK_ERROR_INITIALIZATION_FAILED, "Unsupported workgroup size", fallback_method);
        }
        if (const VkResult pending = poll_pending_submission(); pending != VK_SUCCESS) {
            return handle_vk_failure(pending, "Previous Vulkan submission", fallback_method);
        }

        if (const auto err = ensure_initialized()) {
            return GpuDispatchResult{
                false,
                err->vk_result,
                err->vk_result == static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
                false,
                false,
                fallback_method,
                0ULL,
                err,
            };
        }

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (const auto err = ensure_pipeline(params, pipeline)) {
            return GpuDispatchResult{
                false,
                err->vk_result,
                err->vk_result == static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
                false,
                false,
                fallback_method,
                0ULL,
                err,
            };
        }

        const VkDeviceSize buf_size = static_cast<VkDeviceSize>(input_bytes.size());
        if (buf_size == 0ULL) {
            return GpuDispatchResult{
                false,
                static_cast<std::int32_t>(VK_ERROR_INITIALIZATION_FAILED),
                false,
                false,
                false,
                fallback_method,
                0ULL,
                VulkanErrorRecord{"vulkan", -3, format_vk_result(-3), "Empty input buffer", params.test_id},
            };
        }

        const std::uint64_t required_bytes =
            (params.required_bytes > 0ULL) ? params.required_bytes : static_cast<std::uint64_t>(buf_size) * 3ULL;
        std::uint64_t avail_bytes = 0ULL;
        if (!check_vulkan_device_memory_budget(caps_, required_bytes, avail_bytes)) {
            return make_compute_oom_result(
                VK_ERROR_OUT_OF_DEVICE_MEMORY,
                "memoryBudget",
                "Compute workload exceeds Vulkan device heap budget",
                required_bytes,
                avail_bytes,
                fallback_method);
        }

        if (const auto err = ensure_buffers(buf_size)) {
            return make_compute_err_result(*err, fallback_method, required_bytes);
        }

        // Upload input bytes via staging -> buf_a outside timed window
        if (const auto err = upload_input(input_bytes, buf_size)) {
            return make_compute_err_result(*err, fallback_method, required_bytes);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return GpuDispatchResult{
                false,
                0,
                false,
                false,
                false,
                fallback_method,
                0ULL,
                std::nullopt,
            };
        }

        // Record timed compute command buffer
        vkResetCommandBuffer(cmd_buf_, 0U);
        VkCommandBufferBeginInfo begin_info{};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult rc = vkBeginCommandBuffer(cmd_buf_, &begin_info);
        if (rc != VK_SUCCESS) {
            return handle_vk_failure(rc, "vkBeginCommandBuffer", fallback_method);
        }

        const bool use_ts = (caps_.timestamps_supported && query_pool_ != VK_NULL_HANDLE);
        if (use_ts) {
            vkCmdResetQueryPool(cmd_buf_, query_pool_, 0U, 2U);
            vkCmdWriteTimestamp(cmd_buf_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, query_pool_, 0U);
        }

        const std::uint32_t passes = (params.passes == 0U) ? 1U : params.passes;
        const std::uint32_t wg = params.workgroup_size_x;
        const std::uint32_t groups_x = (params.element_count + wg - 1U) / wg;

        vkCmdBindPipeline(cmd_buf_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        for (std::uint32_t p = 0U; p < passes; ++p) {
            VkDescriptorSet dset = ((p % 2U) == 0U) ? desc_set_ab_ : desc_set_ba_;
            vkCmdBindDescriptorSets(
                cmd_buf_, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_layout_, 0U, 1U, &dset, 0U, nullptr);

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
            vkCmdPushConstants(
                cmd_buf_, pipeline_layout_, VK_SHADER_STAGE_COMPUTE_BIT, 0U, sizeof(PushConstants), &pc);
            vkCmdDispatch(cmd_buf_, groups_x, 1U, 1U);

            if (p + 1U < passes) {
                VkMemoryBarrier barrier{};
                barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
                barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(cmd_buf_,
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

        VkMemoryBarrier end_barrier{};
        end_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        end_barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        end_barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cmd_buf_,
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
            vkCmdWriteTimestamp(cmd_buf_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, query_pool_, 1U);
        }

        rc = vkEndCommandBuffer(cmd_buf_);
        if (rc != VK_SUCCESS) {
            return handle_vk_failure(rc, "vkEndCommandBuffer", fallback_method);
        }

        rc = vkResetFences(device_, 1U, &fence_);
        if (rc != VK_SUCCESS) {
            return handle_vk_failure(rc, "vkResetFences", fallback_method);
        }

        VkSubmitInfo submit_info{};
        submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit_info.commandBufferCount = 1U;
        submit_info.pCommandBuffers = &cmd_buf_;

        const std::uint64_t t_submit = monotonic_now_ns();
        rc = vkQueueSubmit(queue_, 1U, &submit_info, fence_);
        if (rc != VK_SUCCESS) {
            return handle_vk_failure(rc, "vkQueueSubmit", fallback_method);
        }

        pending_fence_ = fence_;
        const VkResult wait_rc = wait_fence_bounded(std::min<std::uint64_t>(params.fence_timeout_ns, 500'000'000ULL), cancel_flag);
        const std::uint64_t t_fence = monotonic_now_ns();
        if (wait_rc == VK_TIMEOUT) {
            return GpuDispatchResult{
                false,
                static_cast<std::int32_t>(VK_TIMEOUT),
                false,
                true,
                false,
                fallback_method,
                0ULL,
                VulkanErrorRecord{
                    "vulkan",
                    static_cast<std::int32_t>(VK_TIMEOUT),
                    format_vk_result(static_cast<std::int32_t>(VK_TIMEOUT)),
                    "GPU fence wait exceeded bounded timeout",
                    params.test_id,
                },
            };
        }
        if (wait_rc != VK_SUCCESS) {
            return handle_vk_failure(wait_rc, "vkWaitForFences", fallback_method);
        }

        std::uint64_t duration_ns = (t_fence > t_submit) ? (t_fence - t_submit) : 0ULL;
        std::string used_method = "wall_clock_fence";

        if (use_ts) {
            std::uint64_t timestamps[2] = {0ULL, 0ULL};
            const VkResult qrc = vkGetQueryPoolResults(
                device_,
                query_pool_,
                0U,
                2U,
                sizeof(timestamps),
                timestamps,
                sizeof(std::uint64_t),
                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
            if (qrc == VK_ERROR_DEVICE_LOST) {
                return handle_vk_failure(qrc, "vkGetQueryPoolResults", "vk_timestamp");
            }
            if (qrc == VK_SUCCESS && timestamps[1] > timestamps[0]) {
                const double delta_ticks = static_cast<double>(timestamps[1] - timestamps[0]);
                const double ns = delta_ticks * static_cast<double>(caps_.timestamp_period_ns);
                if (std::isfinite(ns) && ns >= 1.0) {
                    duration_ns = static_cast<std::uint64_t>(std::llround(ns));
                    used_method = "vk_timestamp";
                }
            }
        }

        // Read back output outside timed window
        VkBuffer final_buf = ((passes % 2U) == 1U) ? buf_b_ : buf_a_;
        if (const auto err = download_output(final_buf, output_bytes, buf_size)) {
            return GpuDispatchResult{
                false,
                err->vk_result,
                err->vk_result == static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
                false,
                false,
                used_method,
                0ULL,
                err,
            };
        }

        return GpuDispatchResult{
            true,
            static_cast<std::int32_t>(VK_SUCCESS),
            false,
            false,
            false,
            used_method,
            duration_ns,
            std::nullopt,
        };
    }

    GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                       std::vector<std::uint8_t>& out_rgba_bytes,
                                       const std::atomic<bool>& cancel_flag) override {
        out_rgba_bytes.clear();
        const std::string fallback_method =
            caps_.graphics_timestamps_supported ? "vk_timestamp" : "wall_clock_fence";

        auto make_gfx_err = [&](VkResult rc, const char* ctx, const std::string& reason,
                                bool unsupported = false, bool oom = false) {
            if (rc == VK_ERROR_DEVICE_LOST) {
                device_lost_.store(true, std::memory_order_release);
            }
            GpuGraphicsResult r{};
            r.ok = false;
            r.vk_result = static_cast<std::int32_t>(rc);
            r.device_lost = (rc == VK_ERROR_DEVICE_LOST);
            r.timed_out = (rc == VK_TIMEOUT);
            r.unsupported = unsupported;
            r.insufficient_memory = oom || is_vulkan_oom_result(r.vk_result);
            r.required_bytes = params.required_bytes;
            r.timing_method = fallback_method;
            r.color_format = "R8G8B8A8_UNORM";
            r.depth_format = depth_format_name();
            r.error = VulkanErrorRecord{
                "vulkan",
                static_cast<std::int32_t>(rc),
                format_vk_result(static_cast<std::int32_t>(rc)),
                reason,
                ctx,
            };
            return r;
        };

        if (!caps_.available) {
            GpuGraphicsResult r{};
            r.ok = false;
            r.vk_result = caps_.init_result != 0 ? caps_.init_result : -3;
            r.unsupported = true;
            r.timing_method = "wall_clock_fence";
            r.error = init_error_;
            return r;
        }

        if (device_lost_.load(std::memory_order_acquire)) {
            return make_gfx_err(VK_ERROR_DEVICE_LOST, "vkDevice", "Previous Vulkan device loss");
        }

        if (const VkResult pending = poll_pending_submission(); pending != VK_SUCCESS) {
            return make_gfx_err(pending, "vkGetFenceStatus", "Previous Vulkan submission is pending or failed");
        }
        if (!caps_.selected_graphics_queue_family.has_value()) {
            return make_gfx_err(
                VK_ERROR_INITIALIZATION_FAILED,
                "queueFamily",
                "No Vulkan graphics queue family available",
                true);
        }

        // Preflight check against VK_EXT_memory_budget device-local heap budget when reported
        std::uint64_t avail_bytes = 0ULL;
        if (!check_vulkan_device_memory_budget(caps_, params.required_bytes, avail_bytes)) {
            GpuGraphicsResult r = make_gfx_err(
                VK_ERROR_OUT_OF_DEVICE_MEMORY,
                "memoryBudget",
                "Fixed offscreen render target exceeds Vulkan device heap budget",
                false,
                true);
            r.available_bytes = avail_bytes;
            return r;
        }

        if (params.width == 0U || params.height == 0U) {
            return make_gfx_err(VK_ERROR_INITIALIZATION_FAILED, "renderTarget", "Zero render target dimensions");
        }

        if (const auto err = ensure_initialized()) {
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason);
        }

        if (const auto err = ensure_graphics_initialized()) {
            release_graphics_init();
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason);
        }

        if (const auto err = ensure_render_targets(params.width, params.height)) {
            const bool oom = (err->vk_result == static_cast<std::int32_t>(VK_ERROR_OUT_OF_DEVICE_MEMORY) ||
                              err->vk_result == static_cast<std::int32_t>(VK_ERROR_OUT_OF_HOST_MEMORY));
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason, false, oom);
        }

        if (const auto err = ensure_graphics_assets()) {
            const bool oom = (err->vk_result == static_cast<std::int32_t>(VK_ERROR_OUT_OF_DEVICE_MEMORY) ||
                              err->vk_result == static_cast<std::int32_t>(VK_ERROR_OUT_OF_HOST_MEMORY));
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason, false, oom);
        }

        VkPipeline pipeline = VK_NULL_HANDLE;
        if (const auto err = ensure_graphics_pipeline(params, pipeline)) {
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason);
        }

        if (cancel_flag.load(std::memory_order_acquire)) {
            return make_gfx_err(VK_TIMEOUT, "cancel", "Cancelled before graphics frame submission");
        }

        const std::uint32_t frames = (params.frames_per_slice == 0U) ? 1U : params.frames_per_slice;
        const bool use_ts = params.kind != GpuGraphicsWorkloadKind::DrawSubmission &&
                            caps_.graphics_timestamps_supported && gfx_query_pool_ != VK_NULL_HANDLE;

        GpuGraphicsResult result{};
        result.color_format = "R8G8B8A8_UNORM";
        result.depth_format = (params.kind == GpuGraphicsWorkloadKind::DrawSubmission) ? "NONE" : depth_format_name();
        result.timing_method = use_ts ? "vk_timestamp" : "wall_clock_fence";
        result.frame_gpu_ns.reserve(frames);
        result.frame_cpu_submit_ns.reserve(frames);

        std::vector<std::uint64_t> wall_frame_ns;
        wall_frame_ns.reserve(frames);
        const auto deadline = monotonic_now_ns() + std::min<std::uint64_t>(params.fence_timeout_ns, 500'000'000ULL);
        for (std::uint32_t frame_idx = 0U; frame_idx < frames; ++frame_idx) {
            if (cancel_flag.load(std::memory_order_acquire)) {
                return make_gfx_err(VK_TIMEOUT, "cancel", "Cancelled during graphics slice");
            }

            const std::uint64_t t_cpu0 = monotonic_now_ns();
            if (t_cpu0 >= deadline) {
                return make_gfx_err(VK_TIMEOUT, "graphics slice", "Graphics slice exceeded its deadline");
            }
            vkResetCommandBuffer(gfx_cmd_buf_, 0U);
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            VkResult rc = vkBeginCommandBuffer(gfx_cmd_buf_, &bi);
            if (rc != VK_SUCCESS) {
                return make_gfx_err(rc, "vkBeginCommandBuffer", "Failed to begin graphics command buffer");
            }

            if (use_ts) {
                vkCmdResetQueryPool(gfx_cmd_buf_, gfx_query_pool_, 0U, 2U);
                vkCmdWriteTimestamp(gfx_cmd_buf_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, gfx_query_pool_, 0U);
            }

            VkClearValue clears[2]{};
            clears[0].color = {{16.0f / 255.0f, 17.0f / 255.0f, 20.0f / 255.0f, 1.0f}};
            clears[1].depthStencil = {1.0f, 0U};

            VkRenderPassBeginInfo rpbi{};
            rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rpbi.renderPass = gfx_render_pass_;
            rpbi.framebuffer = gfx_fb_;
            rpbi.renderArea.offset = {0, 0};
            rpbi.renderArea.extent = {params.width, params.height};
            rpbi.clearValueCount = 2U;
            rpbi.pClearValues = clears;

            vkCmdBeginRenderPass(gfx_cmd_buf_, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

            VkViewport vp{};
            vp.x = 0.0f;
            vp.y = 0.0f;
            vp.width = static_cast<float>(params.width);
            vp.height = static_cast<float>(params.height);
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            vkCmdSetViewport(gfx_cmd_buf_, 0U, 1U, &vp);

            VkRect2D scissor{{0, 0}, {params.width, params.height}};
            vkCmdSetScissor(gfx_cmd_buf_, 0U, 1U, &scissor);

            vkCmdBindPipeline(gfx_cmd_buf_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            record_graphics_draws(gfx_cmd_buf_, params, frame_idx);

            vkCmdEndRenderPass(gfx_cmd_buf_);

            if (use_ts) {
                vkCmdWriteTimestamp(gfx_cmd_buf_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gfx_query_pool_, 1U);
            }

            rc = vkEndCommandBuffer(gfx_cmd_buf_);
            if (rc != VK_SUCCESS) {
                return make_gfx_err(rc, "vkEndCommandBuffer", "Failed to end graphics command buffer");
            }

            rc = vkResetFences(device_, 1U, &gfx_fence_);
            if (rc != VK_SUCCESS) {
                return make_gfx_err(rc, "vkResetFences", "Failed to reset graphics fence");
            }

            VkSubmitInfo si{};
            si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            si.commandBufferCount = 1U;
            si.pCommandBuffers = &gfx_cmd_buf_;

            const std::uint64_t t_submit = monotonic_now_ns();
            rc = vkQueueSubmit(gfx_queue_, 1U, &si, gfx_fence_);
            const std::uint64_t t_cpu1 = monotonic_now_ns();
            if (rc != VK_SUCCESS) {
                return make_gfx_err(rc, "vkQueueSubmit", "Graphics vkQueueSubmit failed");
            }
            pending_fence_ = gfx_fence_;

            const std::uint64_t cpu_submit_ns = (t_cpu1 > t_cpu0) ? (t_cpu1 - t_cpu0) : 0ULL;

            const VkResult wait_rc = wait_fence_handle(gfx_fence_, t_cpu1 < deadline ? deadline - t_cpu1 : 0ULL, cancel_flag);
            const std::uint64_t t_fence = monotonic_now_ns();
            if (wait_rc == VK_TIMEOUT || (wait_rc == VK_SUCCESS && t_fence > deadline)) {
                return make_gfx_err(VK_TIMEOUT, "vkWaitForFences", "Graphics fence wait timed out or cancelled");
            }
            if (wait_rc != VK_SUCCESS) {
                return make_gfx_err(wait_rc, "vkWaitForFences", "Graphics fence wait failed");
            }

            std::uint64_t gpu_ns = (t_fence > t_submit) ? (t_fence - t_submit) : 0ULL;
            wall_frame_ns.push_back(gpu_ns);
            std::string frame_method = "wall_clock_fence";
            if (use_ts) {
                std::uint64_t ts[2] = {0ULL, 0ULL};
                const VkResult qrc = vkGetQueryPoolResults(
                    device_,
                    gfx_query_pool_,
                    0U,
                    2U,
                    sizeof(ts),
                    ts,
                    sizeof(std::uint64_t),
                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
                if (qrc == VK_ERROR_DEVICE_LOST) {
                    return make_gfx_err(qrc, "vkGetQueryPoolResults", "Device lost reading graphics timestamps");
                }
                if (qrc == VK_SUCCESS && ts[1] > ts[0]) {
                    const double ns = static_cast<double>(ts[1] - ts[0]) *
                                      static_cast<double>(caps_.timestamp_period_ns);
                    if (std::isfinite(ns) && ns >= 1.0) {
                        gpu_ns = static_cast<std::uint64_t>(std::llround(ns));
                        frame_method = "vk_timestamp";
                    }
                }
            }

            result.timing_method = merge_gpu_timing_methods(result.timing_method, frame_method);
            result.frame_gpu_ns.push_back(gpu_ns);
            result.frame_cpu_submit_ns.push_back(cpu_submit_ns);
            result.total_cpu_submit_ns += cpu_submit_ns;
        }

        if (result.timing_method == "wall_clock_fence") {
            result.frame_gpu_ns = std::move(wall_frame_ns);
        }
        for (const auto duration : result.frame_gpu_ns) result.total_gpu_ns += duration;

        // Read back offscreen color image outside timed window
        if (const auto err = download_color_image(params.width, params.height, out_rgba_bytes)) {
            return make_gfx_err(static_cast<VkResult>(err->vk_result), err->context.c_str(), err->reason);
        }

        result.ok = true;
        result.vk_result = static_cast<std::int32_t>(VK_SUCCESS);
        return result;
    }

private:
    VulkanCapabilityReport caps_;
    std::optional<VulkanErrorRecord> init_error_{};
    std::atomic<bool> device_lost_{false};

    bool initialized_{false};
    VkInstance instance_{VK_NULL_HANDLE};
    VkPhysicalDevice phys_device_{VK_NULL_HANDLE};
    VkDevice device_{VK_NULL_HANDLE};
    VkQueue queue_{VK_NULL_HANDLE};
    VkCommandPool cmd_pool_{VK_NULL_HANDLE};
    VkCommandBuffer cmd_buf_{VK_NULL_HANDLE};
    VkFence fence_{VK_NULL_HANDLE};
    VkFence pending_fence_{VK_NULL_HANDLE};
    VkBuffer deferred_staging_{VK_NULL_HANDLE};
    VkDeviceMemory deferred_staging_memory_{VK_NULL_HANDLE};
    bool release_assets_when_idle_{false};
    VkQueryPool query_pool_{VK_NULL_HANDLE};

    VkDescriptorSetLayout desc_layout_{VK_NULL_HANDLE};
    VkPipelineLayout pipeline_layout_{VK_NULL_HANDLE};
    VkDescriptorPool desc_pool_{VK_NULL_HANDLE};
    VkDescriptorSet desc_set_ab_{VK_NULL_HANDLE};
    VkDescriptorSet desc_set_ba_{VK_NULL_HANDLE};

    VkShaderModule mod_fp32_{VK_NULL_HANDLE};
    VkPipeline pipe_fp32_{VK_NULL_HANDLE};
    VkShaderModule mod_fp16_{VK_NULL_HANDLE};
    VkPipeline pipe_fp16_{VK_NULL_HANDLE};
    VkShaderModule mod_bw_{VK_NULL_HANDLE};
    VkPipeline pipe_bw_{VK_NULL_HANDLE};

    VkDeviceSize buffer_capacity_{0ULL};
    VkBuffer buf_a_{VK_NULL_HANDLE};
    VkDeviceMemory mem_a_{VK_NULL_HANDLE};
    VkBuffer buf_b_{VK_NULL_HANDLE};
    VkDeviceMemory mem_b_{VK_NULL_HANDLE};
    VkBuffer staging_buf_{VK_NULL_HANDLE};
    VkDeviceMemory staging_mem_{VK_NULL_HANDLE};

    // Graphics resources (strictly offscreen; never touches Vi2Layer or swapchain)
    bool gfx_initialized_{false};
    bool gfx_assets_ready_{false};
    VkQueue gfx_queue_{VK_NULL_HANDLE};
    VkCommandPool gfx_cmd_pool_{VK_NULL_HANDLE};
    VkCommandBuffer gfx_cmd_buf_{VK_NULL_HANDLE};
    VkFence gfx_fence_{VK_NULL_HANDLE};
    VkQueryPool gfx_query_pool_{VK_NULL_HANDLE};
    VkFormat depth_format_{VK_FORMAT_D32_SFLOAT};

    std::uint32_t rt_width_{0U};
    std::uint32_t rt_height_{0U};
    VkImage color_image_{VK_NULL_HANDLE};
    VkDeviceMemory color_mem_{VK_NULL_HANDLE};
    VkImageView color_view_{VK_NULL_HANDLE};
    VkImage depth_image_{VK_NULL_HANDLE};
    VkDeviceMemory depth_mem_{VK_NULL_HANDLE};
    VkImageView depth_view_{VK_NULL_HANDLE};
    VkBuffer gfx_staging_buf_{VK_NULL_HANDLE};
    VkDeviceMemory gfx_staging_mem_{VK_NULL_HANDLE};
    VkRenderPass gfx_render_pass_{VK_NULL_HANDLE};
    VkFramebuffer gfx_fb_{VK_NULL_HANDLE};

    VkDescriptorSetLayout gfx_tex_desc_layout_{VK_NULL_HANDLE};
    VkDescriptorPool gfx_tex_desc_pool_{VK_NULL_HANDLE};
    VkDescriptorSet gfx_tex_desc_set_{VK_NULL_HANDLE};
    VkPipelineLayout gfx_pipe_layout_plain_{VK_NULL_HANDLE};
    VkPipelineLayout gfx_pipe_layout_tex_{VK_NULL_HANDLE};

    VkImage tex_image_{VK_NULL_HANDLE};
    VkDeviceMemory tex_mem_{VK_NULL_HANDLE};
    VkImageView tex_view_{VK_NULL_HANDLE};
    VkSampler tex_sampler_{VK_NULL_HANDLE};

    VkBuffer grid_vbo_{VK_NULL_HANDLE};
    VkDeviceMemory grid_vbo_mem_{VK_NULL_HANDLE};
    VkBuffer grid_ibo_{VK_NULL_HANDLE};
    VkDeviceMemory grid_ibo_mem_{VK_NULL_HANDLE};
    std::uint32_t grid_index_count_{0U};

    VkBuffer quad_vbo_{VK_NULL_HANDLE};
    VkDeviceMemory quad_vbo_mem_{VK_NULL_HANDLE};
    VkBuffer quad_ibo_{VK_NULL_HANDLE};
    VkDeviceMemory quad_ibo_mem_{VK_NULL_HANDLE};
    std::uint32_t quad_index_count_{0U};

    VkBuffer sphere_vbo_{VK_NULL_HANDLE};
    VkDeviceMemory sphere_vbo_mem_{VK_NULL_HANDLE};
    VkBuffer sphere_ibo_{VK_NULL_HANDLE};
    VkDeviceMemory sphere_ibo_mem_{VK_NULL_HANDLE};
    std::uint32_t sphere_index_count_{0U};

    VkShaderModule mod_geom_v_{VK_NULL_HANDLE}, mod_geom_f_{VK_NULL_HANDLE};
    VkPipeline pipe_geom_{VK_NULL_HANDLE};
    VkShaderModule mod_quad_v_{VK_NULL_HANDLE};
    VkShaderModule mod_fill_f_{VK_NULL_HANDLE};
    VkPipeline pipe_fill_{VK_NULL_HANDLE};
    VkShaderModule mod_tex_f_{VK_NULL_HANDLE};
    VkPipeline pipe_tex_{VK_NULL_HANDLE};
    VkShaderModule mod_pbr_v_{VK_NULL_HANDLE}, mod_pbr_f_{VK_NULL_HANDLE};
    VkPipeline pipe_pbr_{VK_NULL_HANDLE};
    VkShaderModule mod_draw_v_{VK_NULL_HANDLE}, mod_draw_f_{VK_NULL_HANDLE};
    VkPipeline pipe_draw_{VK_NULL_HANDLE};

    const char* depth_format_name() const noexcept {
        switch (depth_format_) {
            case VK_FORMAT_D32_SFLOAT: return "D32_SFLOAT";
            case VK_FORMAT_D24_UNORM_S8_UINT: return "D24_UNORM_S8_UINT";
            case VK_FORMAT_D16_UNORM: return "D16_UNORM";
            default: return "D32_SFLOAT";
        }
    }

    GpuDispatchResult make_device_lost_result(const std::string& reason) const {
        return GpuDispatchResult{
            false,
            static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
            true,
            false,
            false,
            caps_.timestamps_supported ? "vk_timestamp" : "wall_clock_fence",
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
                format_vk_result(static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST)),
                reason,
                "vkDevice",
            },
        };
    }

    std::optional<std::uint64_t> reported_device_local_available() const noexcept {
        const bool reported = std::any_of(caps_.memory_heaps.begin(), caps_.memory_heaps.end(),
            [](const auto& heap) { return heap.is_device_local && heap.budget_bytes.has_value(); });
        if (reported) {
            std::uint64_t available = 0;
            (void)check_vulkan_device_memory_budget(caps_, 1, available);
            return available;
        }
        return std::nullopt;
    }

    GpuDispatchResult make_compute_oom_result(VkResult rc,
                                              const char* context,
                                              const std::string& reason,
                                              std::uint64_t required_bytes,
                                              std::optional<std::uint64_t> avail_bytes,
                                              const std::string& timing_method) const {
        return GpuDispatchResult{
            false,
            static_cast<std::int32_t>(rc),
            false,
            false,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                static_cast<std::int32_t>(rc),
                format_vk_result(static_cast<std::int32_t>(rc)),
                reason,
                context,
            },
            true,
            required_bytes,
            avail_bytes,
        };
    }

    GpuDispatchResult make_compute_err_result(const VulkanErrorRecord& err,
                                              const std::string& timing_method,
                                              std::uint64_t required_bytes) const {
        const bool oom = is_vulkan_oom_result(err.vk_result);
        return GpuDispatchResult{
            false,
            err.vk_result,
            err.vk_result == static_cast<std::int32_t>(VK_ERROR_DEVICE_LOST),
            false,
            false,
            timing_method,
            0ULL,
            err,
            oom,
            oom ? required_bytes : 0ULL,
            oom ? reported_device_local_available() : std::nullopt,
        };
    }

    GpuDispatchResult handle_vk_failure(VkResult rc,
                                        const char* context,
                                        const std::string& timing_method) {
        if (rc == VK_ERROR_DEVICE_LOST) {
            device_lost_.store(true, std::memory_order_release);
        }
        const std::int32_t code = static_cast<std::int32_t>(rc);
        const bool oom = is_vulkan_oom_result(code);
        return GpuDispatchResult{
            false,
            code,
            rc == VK_ERROR_DEVICE_LOST,
            rc == VK_TIMEOUT,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                code,
                format_vk_result(code),
                std::string(context) + " failed",
                context,
            },
            oom,
            0ULL,
            oom ? reported_device_local_available() : std::nullopt,
        };
    }

    std::optional<VulkanErrorRecord> make_err(VkResult rc, const char* ctx, const std::string& reason) {
        if (rc == VK_ERROR_DEVICE_LOST) {
            device_lost_.store(true, std::memory_order_release);
        }
        return VulkanErrorRecord{
            "vulkan",
            static_cast<std::int32_t>(rc),
            format_vk_result(static_cast<std::int32_t>(rc)),
            reason,
            ctx,
        };
    }

    std::uint32_t find_memory_type(std::uint32_t type_filter,
                                   VkMemoryPropertyFlags preferred,
                                   VkMemoryPropertyFlags required) const {
        VkPhysicalDeviceMemoryProperties mem_props{};
        vkGetPhysicalDeviceMemoryProperties(phys_device_, &mem_props);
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

    std::optional<VulkanErrorRecord> ensure_initialized() {
        if (initialized_) {
            return std::nullopt;
        }
        if (!caps_.selected_compute_queue_family.has_value() &&
            !caps_.selected_graphics_queue_family.has_value()) {
            return make_err(VK_ERROR_INITIALIZATION_FAILED, "queueFamily", "No compute or graphics queue family available");
        }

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
        VkResult rc = vkCreateInstance(&ici, nullptr, &instance_);
        if (rc == VK_ERROR_INCOMPATIBLE_DRIVER && req_ver > VK_API_VERSION_1_0) {
            app_info.apiVersion = VK_API_VERSION_1_0;
            rc = vkCreateInstance(&ici, nullptr, &instance_);
        }
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateInstance", "Failed to create offscreen VkInstance");
        }

        std::uint32_t dev_count = 0U;
        rc = vkEnumeratePhysicalDevices(instance_, &dev_count, nullptr);
        if (rc != VK_SUCCESS || dev_count == 0U) {
            cleanup();
            return make_err(rc != VK_SUCCESS ? rc : VK_ERROR_INITIALIZATION_FAILED,
                            "vkEnumeratePhysicalDevices",
                            "No physical devices available");
        }
        std::vector<VkPhysicalDevice> devs(dev_count);
        rc = vkEnumeratePhysicalDevices(instance_, &dev_count, devs.data());
        if (rc != VK_SUCCESS && rc != VK_INCOMPLETE) {
            cleanup();
            return make_err(rc, "vkEnumeratePhysicalDevices", "Failed to enumerate physical devices");
        }
        phys_device_ = devs[0];

        const float queue_prio = 1.0f;
        std::vector<VkDeviceQueueCreateInfo> qcis;
        auto push_queue_ci = [&](std::uint32_t qf) {
            for (const auto& existing : qcis) {
                if (existing.queueFamilyIndex == qf) {
                    return;
                }
            }
            VkDeviceQueueCreateInfo qci{};
            qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
            qci.queueFamilyIndex = qf;
            qci.queueCount = 1U;
            qci.pQueuePriorities = &queue_prio;
            qcis.push_back(qci);
        };
        if (caps_.selected_compute_queue_family.has_value()) {
            push_queue_ci(*caps_.selected_compute_queue_family);
        }
        if (caps_.selected_graphics_queue_family.has_value()) {
            push_queue_ci(*caps_.selected_graphics_queue_family);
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
        if (caps_.features.shader_float16 && caps_.features.storage_buffer_16bit_access) {
            f16_store.storageBuffer16BitAccess = VK_TRUE;
            f16_arith.shaderFloat16 = VK_TRUE;
            f16_store.pNext = &f16_arith;
            dci.pNext = &f16_store;
            if (caps_.device_api_version < VK_API_VERSION_1_2) {
                dev_exts.push_back(VK_KHR_16BIT_STORAGE_EXTENSION_NAME);
                dev_exts.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
            }
        }
        dci.enabledExtensionCount = static_cast<std::uint32_t>(dev_exts.size());
        dci.ppEnabledExtensionNames = dev_exts.empty() ? nullptr : dev_exts.data();

        rc = vkCreateDevice(phys_device_, &dci, nullptr, &device_);
        if (rc != VK_SUCCESS) {
            cleanup();
            return make_err(rc, "vkCreateDevice", "Failed to create Vulkan logical device");
        }

        if (caps_.selected_graphics_queue_family.has_value()) {
            vkGetDeviceQueue(device_, *caps_.selected_graphics_queue_family, 0U, &gfx_queue_);
        }

        if (caps_.selected_compute_queue_family.has_value()) {
            vkGetDeviceQueue(device_, *caps_.selected_compute_queue_family, 0U, &queue_);

            VkCommandPoolCreateInfo cpci{};
            cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
            cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            cpci.queueFamilyIndex = *caps_.selected_compute_queue_family;
            rc = vkCreateCommandPool(device_, &cpci, nullptr, &cmd_pool_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkCreateCommandPool", "Failed to create command pool");
            }

            VkCommandBufferAllocateInfo cbai{};
            cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            cbai.commandPool = cmd_pool_;
            cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            cbai.commandBufferCount = 1U;
            rc = vkAllocateCommandBuffers(device_, &cbai, &cmd_buf_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkAllocateCommandBuffers", "Failed to allocate command buffer");
            }

            VkFenceCreateInfo fci{};
            fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            rc = vkCreateFence(device_, &fci, nullptr, &fence_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkCreateFence", "Failed to create fence");
            }

            if (caps_.timestamps_supported) {
                VkQueryPoolCreateInfo qpci{};
                qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
                qpci.queryCount = 2U;
                rc = vkCreateQueryPool(device_, &qpci, nullptr, &query_pool_);
                if (rc != VK_SUCCESS) {
                    query_pool_ = VK_NULL_HANDLE;
                    caps_.timestamps_supported = false;
                    caps_.recommended_timing_method = "wall_clock_fence";
                }
            }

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
            rc = vkCreateDescriptorSetLayout(device_, &dslci, nullptr, &desc_layout_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkCreateDescriptorSetLayout", "Failed to create descriptor set layout");
            }

            VkPushConstantRange pcr{};
            pcr.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            pcr.offset = 0U;
            pcr.size = sizeof(PushConstants);

            VkPipelineLayoutCreateInfo plci{};
            plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            plci.setLayoutCount = 1U;
            plci.pSetLayouts = &desc_layout_;
            plci.pushConstantRangeCount = 1U;
            plci.pPushConstantRanges = &pcr;
            rc = vkCreatePipelineLayout(device_, &plci, nullptr, &pipeline_layout_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkCreatePipelineLayout", "Failed to create pipeline layout");
            }

            VkDescriptorPoolSize pool_size{};
            pool_size.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            pool_size.descriptorCount = 4U;

            VkDescriptorPoolCreateInfo dpci{};
            dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            dpci.maxSets = 2U;
            dpci.poolSizeCount = 1U;
            dpci.pPoolSizes = &pool_size;
            rc = vkCreateDescriptorPool(device_, &dpci, nullptr, &desc_pool_);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkCreateDescriptorPool", "Failed to create descriptor pool");
            }

            VkDescriptorSetLayout layouts[2] = {desc_layout_, desc_layout_};
            VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
            VkDescriptorSetAllocateInfo dsai{};
            dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            dsai.descriptorPool = desc_pool_;
            dsai.descriptorSetCount = 2U;
            dsai.pSetLayouts = layouts;
            rc = vkAllocateDescriptorSets(device_, &dsai, sets);
            if (rc != VK_SUCCESS) {
                cleanup();
                return make_err(rc, "vkAllocateDescriptorSets", "Failed to allocate descriptor sets");
            }
            desc_set_ab_ = sets[0];
            desc_set_ba_ = sets[1];
        }

        initialized_ = true;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> ensure_pipeline(const GpuDispatchParams& params,
                                                     VkPipeline& out_pipeline) {
        VkShaderModule* mod_ptr = nullptr;
        VkPipeline* pipe_ptr = nullptr;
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
        if (*pipe_ptr != VK_NULL_HANDLE) {
            out_pipeline = *pipe_ptr;
            return std::nullopt;
        }
        if (params.spirv_words == nullptr || params.spirv_word_count == 0U) {
            return make_err(VK_ERROR_INITIALIZATION_FAILED, "shaderModule", "Missing SPIR-V binary");
        }

        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = params.spirv_word_count * sizeof(std::uint32_t);
        smci.pCode = params.spirv_words;
        VkResult rc = vkCreateShaderModule(device_, &smci, nullptr, mod_ptr);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateShaderModule", "Failed to create SPIR-V shader module");
        }

        VkComputePipelineCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = *mod_ptr;
        cpci.stage.pName = "main";
        cpci.layout = pipeline_layout_;

        rc = vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1U, &cpci, nullptr, pipe_ptr);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateComputePipelines", "Failed to create compute pipeline");
        }
        out_pipeline = *pipe_ptr;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> create_buffer(VkDeviceSize size,
                                                   VkBufferUsageFlags usage,
                                                   VkMemoryPropertyFlags preferred,
                                                   VkMemoryPropertyFlags required,
                                                   VkBuffer& out_buf,
                                                   VkDeviceMemory& out_mem) {
        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = size;
        bci.usage = usage;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VkResult rc = vkCreateBuffer(device_, &bci, nullptr, &out_buf);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateBuffer", "Failed to create Vulkan buffer");
        }

        VkMemoryRequirements reqs{};
        vkGetBufferMemoryRequirements(device_, out_buf, &reqs);
        const std::uint32_t type_idx = find_memory_type(reqs.memoryTypeBits, preferred, required);
        if (type_idx == UINT32_MAX) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_buf = VK_NULL_HANDLE;
            return make_err(VK_ERROR_OUT_OF_DEVICE_MEMORY, "vkAllocateMemory", "No compatible memory type");
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = type_idx;
        rc = vkAllocateMemory(device_, &mai, nullptr, &out_mem);
        if (rc != VK_SUCCESS) {
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_buf = VK_NULL_HANDLE;
            return make_err(rc, "vkAllocateMemory", "Failed to allocate Vulkan buffer memory");
        }

        rc = vkBindBufferMemory(device_, out_buf, out_mem, 0ULL);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(device_, out_mem, nullptr);
            vkDestroyBuffer(device_, out_buf, nullptr);
            out_mem = VK_NULL_HANDLE;
            out_buf = VK_NULL_HANDLE;
            return make_err(rc, "vkBindBufferMemory", "Failed to bind buffer memory");
        }
        return std::nullopt;
    }

    void release_buffers() {
        if (device_ == VK_NULL_HANDLE) {
            return;
        }
        if (buf_a_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, buf_a_, nullptr); buf_a_ = VK_NULL_HANDLE; }
        if (mem_a_ != VK_NULL_HANDLE) { vkFreeMemory(device_, mem_a_, nullptr); mem_a_ = VK_NULL_HANDLE; }
        if (buf_b_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, buf_b_, nullptr); buf_b_ = VK_NULL_HANDLE; }
        if (mem_b_ != VK_NULL_HANDLE) { vkFreeMemory(device_, mem_b_, nullptr); mem_b_ = VK_NULL_HANDLE; }
        if (staging_buf_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, staging_buf_, nullptr); staging_buf_ = VK_NULL_HANDLE; }
        if (staging_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, staging_mem_, nullptr); staging_mem_ = VK_NULL_HANDLE; }
        buffer_capacity_ = 0ULL;
    }

    std::optional<VulkanErrorRecord> ensure_buffers(VkDeviceSize size) {
        if (buffer_capacity_ >= size && buf_a_ != VK_NULL_HANDLE && buf_b_ != VK_NULL_HANDLE &&
            staging_buf_ != VK_NULL_HANDLE) {
            update_descriptor_sets(size);
            return std::nullopt;
        }
        release_buffers();

        const VkBufferUsageFlags dev_usage =
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        const VkBufferUsageFlags stage_usage =
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;

        if (auto err = create_buffer(size, dev_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0U, buf_a_, mem_a_)) {
            release_buffers();
            return err;
        }
        if (auto err = create_buffer(size, dev_usage, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0U, buf_b_, mem_b_)) {
            release_buffers();
            return err;
        }
        if (auto err = create_buffer(size,
                                     stage_usage,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                     staging_buf_,
                                     staging_mem_)) {
            release_buffers();
            return err;
        }
        buffer_capacity_ = size;
        update_descriptor_sets(size);
        return std::nullopt;
    }

    void update_descriptor_sets(VkDeviceSize size) {
        VkDescriptorBufferInfo info_a{buf_a_, 0ULL, size};
        VkDescriptorBufferInfo info_b{buf_b_, 0ULL, size};
        VkWriteDescriptorSet writes[4]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = desc_set_ab_;
        writes[0].dstBinding = 0U;
        writes[0].descriptorCount = 1U;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[0].pBufferInfo = &info_a;

        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = desc_set_ab_;
        writes[1].dstBinding = 1U;
        writes[1].descriptorCount = 1U;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &info_b;

        writes[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet = desc_set_ba_;
        writes[2].dstBinding = 0U;
        writes[2].descriptorCount = 1U;
        writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[2].pBufferInfo = &info_b;

        writes[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet = desc_set_ba_;
        writes[3].dstBinding = 1U;
        writes[3].descriptorCount = 1U;
        writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[3].pBufferInfo = &info_a;

        vkUpdateDescriptorSets(device_, 4U, writes, 0U, nullptr);
    }

    static void make_copy_visible_to_host(VkCommandBuffer command_buffer) {
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
                                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0U, 1U, &barrier, 0U, nullptr, 0U, nullptr);
    }

    std::optional<VulkanErrorRecord> copy_buffer_sync(VkBuffer src, VkBuffer dst, VkDeviceSize size) {
        vkResetCommandBuffer(cmd_buf_, 0U);
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult rc = vkBeginCommandBuffer(cmd_buf_, &bi);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkBeginCommandBuffer", "Copy command begin failed");
        }
        VkBufferCopy region{0ULL, 0ULL, size};
        vkCmdCopyBuffer(cmd_buf_, src, dst, 1U, &region);
        if (dst == staging_buf_) make_copy_visible_to_host(cmd_buf_);
        rc = vkEndCommandBuffer(cmd_buf_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkEndCommandBuffer", "Copy command end failed");
        }
        rc = vkResetFences(device_, 1U, &fence_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkResetFences", "Copy fence reset failed");
        }
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1U;
        si.pCommandBuffers = &cmd_buf_;
        rc = vkQueueSubmit(queue_, 1U, &si, fence_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkQueueSubmit", "Copy queue submit failed");
        }
        const std::atomic<bool> no_cancel{false};
        pending_fence_ = fence_;
        const VkResult wrc = wait_fence_bounded(500'000'000ULL, no_cancel);
        if (wrc != VK_SUCCESS) {
            return make_err(wrc, "vkWaitForFences", "Copy fence wait failed");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> upload_input(const std::vector<std::uint8_t>& input_bytes,
                                                  VkDeviceSize size) {
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(device_, staging_mem_, 0ULL, VK_WHOLE_SIZE, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            return make_err(rc, "vkMapMemory", "Failed to map staging buffer for upload");
        }
        std::memcpy(mapped, input_bytes.data(), static_cast<std::size_t>(size));
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, staging_mem_, 0ULL, VK_WHOLE_SIZE};
        vkFlushMappedMemoryRanges(device_, 1U, &range);
        vkUnmapMemory(device_, staging_mem_);
        return copy_buffer_sync(staging_buf_, buf_a_, size);
    }

    std::optional<VulkanErrorRecord> download_output(VkBuffer src_buf,
                                                     std::vector<std::uint8_t>& output_bytes,
                                                     VkDeviceSize size) {
        if (auto err = copy_buffer_sync(src_buf, staging_buf_, size)) {
            return err;
        }
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(device_, staging_mem_, 0ULL, VK_WHOLE_SIZE, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            return make_err(rc, "vkMapMemory", "Failed to map staging buffer for readback");
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, staging_mem_, 0ULL, VK_WHOLE_SIZE};
        vkInvalidateMappedMemoryRanges(device_, 1U, &range);
        output_bytes.resize(static_cast<std::size_t>(size));
        std::memcpy(output_bytes.data(), mapped, static_cast<std::size_t>(size));
        vkUnmapMemory(device_, staging_mem_);
        return std::nullopt;
    }

    void free_deferred_staging() {
        if (deferred_staging_ != VK_NULL_HANDLE) {
            vkDestroyBuffer(device_, deferred_staging_, nullptr);
            vkFreeMemory(device_, deferred_staging_memory_, nullptr);
            deferred_staging_ = VK_NULL_HANDLE;
            deferred_staging_memory_ = VK_NULL_HANDLE;
        }
    }

    void release_upload_staging(VkBuffer buffer, VkDeviceMemory memory) {
        if (pending_fence_ != VK_NULL_HANDLE) {
            deferred_staging_ = buffer;
            deferred_staging_memory_ = memory;
        } else {
            vkDestroyBuffer(device_, buffer, nullptr);
            vkFreeMemory(device_, memory, nullptr);
        }
    }

    VkResult poll_pending_submission() {
        if (pending_fence_ == VK_NULL_HANDLE) return VK_SUCCESS;
        const VkResult status = vkGetFenceStatus(device_, pending_fence_);
        if (status == VK_SUCCESS || status == VK_ERROR_DEVICE_LOST) {
            pending_fence_ = VK_NULL_HANDLE;
            free_deferred_staging();
            if (release_assets_when_idle_) release_graphics_assets();
        }
        return status == VK_NOT_READY ? VK_TIMEOUT : status;
    }

    VkResult wait_fence_handle(VkFence target_fence,
                               std::uint64_t timeout_ns,
                               const std::atomic<bool>& cancel_flag) {
        constexpr std::uint64_t kStepNs = 50'000'000ULL;
        const std::uint64_t start = monotonic_now_ns();
        while (true) {
            const auto elapsed = monotonic_now_ns() - start;
            const auto remaining = elapsed < timeout_ns ? timeout_ns - elapsed : 0ULL;
            const auto wait_ns = cancel_flag.load(std::memory_order_acquire)
                                     ? 0ULL : std::min<std::uint64_t>(remaining, kStepNs);
            const VkResult rc = vkWaitForFences(device_, 1U, &target_fence, VK_TRUE, wait_ns);
            if (rc != VK_TIMEOUT) {
                if (rc == VK_SUCCESS || rc == VK_ERROR_DEVICE_LOST) pending_fence_ = VK_NULL_HANDLE;
                return rc;
            }
            if (wait_ns == 0ULL) return VK_TIMEOUT;
        }
    }

    VkResult wait_fence_bounded(std::uint64_t timeout_ns, const std::atomic<bool>& cancel_flag) {
        return wait_fence_handle(fence_, timeout_ns, cancel_flag);
    }

    std::optional<VulkanErrorRecord> ensure_graphics_initialized() {
        if (gfx_initialized_) {
            return std::nullopt;
        }
        if (!caps_.selected_graphics_queue_family.has_value()) {
            return make_err(VK_ERROR_INITIALIZATION_FAILED, "queueFamily", "No graphics queue family");
        }

        const VkFormat candidates[3] = {
            VK_FORMAT_D32_SFLOAT,
            VK_FORMAT_D24_UNORM_S8_UINT,
            VK_FORMAT_D16_UNORM,
        };
        depth_format_ = VK_FORMAT_D16_UNORM;
        for (VkFormat fmt : candidates) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(phys_device_, fmt, &fp);
            if ((fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0U) {
                depth_format_ = fmt;
                break;
            }
        }

        VkCommandPoolCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = *caps_.selected_graphics_queue_family;
        VkResult rc = vkCreateCommandPool(device_, &cpci, nullptr, &gfx_cmd_pool_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateCommandPool", "Failed to create graphics command pool");
        }

        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = gfx_cmd_pool_;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1U;
        rc = vkAllocateCommandBuffers(device_, &cbai, &gfx_cmd_buf_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkAllocateCommandBuffers", "Failed to allocate graphics command buffer");
        }

        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        rc = vkCreateFence(device_, &fci, nullptr, &gfx_fence_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateFence", "Failed to create graphics fence");
        }

        if (caps_.graphics_timestamps_supported) {
            VkQueryPoolCreateInfo qpci{};
            qpci.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            qpci.queryType = VK_QUERY_TYPE_TIMESTAMP;
            qpci.queryCount = 2U;
            rc = vkCreateQueryPool(device_, &qpci, nullptr, &gfx_query_pool_);
            if (rc != VK_SUCCESS) {
                gfx_query_pool_ = VK_NULL_HANDLE;
                caps_.graphics_timestamps_supported = false;
                caps_.graphics_recommended_timing_method = "wall_clock_fence";
            }
        }

        VkDescriptorSetLayoutBinding tex_binding{};
        tex_binding.binding = 0U;
        tex_binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        tex_binding.descriptorCount = 1U;
        tex_binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = 1U;
        dslci.pBindings = &tex_binding;
        rc = vkCreateDescriptorSetLayout(device_, &dslci, nullptr, &gfx_tex_desc_layout_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateDescriptorSetLayout", "Failed to create texture descriptor layout");
        }

        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pcr.offset = 0U;
        pcr.size = sizeof(PushConstants);

        VkPipelineLayoutCreateInfo plci_plain{};
        plci_plain.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci_plain.pushConstantRangeCount = 1U;
        plci_plain.pPushConstantRanges = &pcr;
        rc = vkCreatePipelineLayout(device_, &plci_plain, nullptr, &gfx_pipe_layout_plain_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreatePipelineLayout", "Failed to create plain graphics pipeline layout");
        }

        VkPipelineLayoutCreateInfo plci_tex{};
        plci_tex.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci_tex.setLayoutCount = 1U;
        plci_tex.pSetLayouts = &gfx_tex_desc_layout_;
        plci_tex.pushConstantRangeCount = 1U;
        plci_tex.pPushConstantRanges = &pcr;
        rc = vkCreatePipelineLayout(device_, &plci_tex, nullptr, &gfx_pipe_layout_tex_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreatePipelineLayout", "Failed to create textured pipeline layout");
        }

        VkDescriptorPoolSize dps{};
        dps.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        dps.descriptorCount = 1U;
        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets = 1U;
        dpci.poolSizeCount = 1U;
        dpci.pPoolSizes = &dps;
        rc = vkCreateDescriptorPool(device_, &dpci, nullptr, &gfx_tex_desc_pool_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateDescriptorPool", "Failed to create texture descriptor pool");
        }

        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool = gfx_tex_desc_pool_;
        dsai.descriptorSetCount = 1U;
        dsai.pSetLayouts = &gfx_tex_desc_layout_;
        rc = vkAllocateDescriptorSets(device_, &dsai, &gfx_tex_desc_set_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkAllocateDescriptorSets", "Failed to allocate texture descriptor set");
        }

        gfx_initialized_ = true;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> create_image_2d(std::uint32_t width,
                                                     std::uint32_t height,
                                                     VkFormat format,
                                                     VkImageUsageFlags usage,
                                                     VkImageAspectFlags aspect,
                                                     VkImage& out_img,
                                                     VkDeviceMemory& out_mem,
                                                     VkImageView& out_view) {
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

        VkResult rc = vkCreateImage(device_, &ici, nullptr, &out_img);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateImage", "Failed to create offscreen VkImage");
        }

        VkMemoryRequirements reqs{};
        vkGetImageMemoryRequirements(device_, out_img, &reqs);
        const std::uint32_t type_idx =
            find_memory_type(reqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0U);
        if (type_idx == UINT32_MAX) {
            vkDestroyImage(device_, out_img, nullptr);
            out_img = VK_NULL_HANDLE;
            return make_err(VK_ERROR_OUT_OF_DEVICE_MEMORY, "vkAllocateMemory", "No memory type for image");
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = reqs.size;
        mai.memoryTypeIndex = type_idx;
        rc = vkAllocateMemory(device_, &mai, nullptr, &out_mem);
        if (rc != VK_SUCCESS) {
            vkDestroyImage(device_, out_img, nullptr);
            out_img = VK_NULL_HANDLE;
            return make_err(rc, "vkAllocateMemory", "Failed to allocate offscreen image memory");
        }

        rc = vkBindImageMemory(device_, out_img, out_mem, 0ULL);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(device_, out_mem, nullptr);
            vkDestroyImage(device_, out_img, nullptr);
            out_mem = VK_NULL_HANDLE;
            out_img = VK_NULL_HANDLE;
            return make_err(rc, "vkBindImageMemory", "Failed to bind offscreen image memory");
        }

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = out_img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = format;
        ivci.subresourceRange = {aspect, 0U, 1U, 0U, 1U};
        rc = vkCreateImageView(device_, &ivci, nullptr, &out_view);
        if (rc != VK_SUCCESS) {
            vkFreeMemory(device_, out_mem, nullptr);
            vkDestroyImage(device_, out_img, nullptr);
            out_mem = VK_NULL_HANDLE;
            out_img = VK_NULL_HANDLE;
            return make_err(rc, "vkCreateImageView", "Failed to create offscreen image view");
        }
        return std::nullopt;
    }

    void release_render_targets() {
        if (device_ == VK_NULL_HANDLE) {
            return;
        }
        if (!device_lost_.load(std::memory_order_acquire) && gfx_queue_ != VK_NULL_HANDLE) {
            vkQueueWaitIdle(gfx_queue_);
        }
        if (gfx_fb_ != VK_NULL_HANDLE) { vkDestroyFramebuffer(device_, gfx_fb_, nullptr); gfx_fb_ = VK_NULL_HANDLE; }
        if (gfx_render_pass_ != VK_NULL_HANDLE) { vkDestroyRenderPass(device_, gfx_render_pass_, nullptr); gfx_render_pass_ = VK_NULL_HANDLE; }
        if (color_view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, color_view_, nullptr); color_view_ = VK_NULL_HANDLE; }
        if (color_image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, color_image_, nullptr); color_image_ = VK_NULL_HANDLE; }
        if (color_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, color_mem_, nullptr); color_mem_ = VK_NULL_HANDLE; }
        if (depth_view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, depth_view_, nullptr); depth_view_ = VK_NULL_HANDLE; }
        if (depth_image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, depth_image_, nullptr); depth_image_ = VK_NULL_HANDLE; }
        if (depth_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, depth_mem_, nullptr); depth_mem_ = VK_NULL_HANDLE; }
        if (gfx_staging_buf_ != VK_NULL_HANDLE) { vkDestroyBuffer(device_, gfx_staging_buf_, nullptr); gfx_staging_buf_ = VK_NULL_HANDLE; }
        if (gfx_staging_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, gfx_staging_mem_, nullptr); gfx_staging_mem_ = VK_NULL_HANDLE; }
        rt_width_ = 0U;
        rt_height_ = 0U;
    }

    std::optional<VulkanErrorRecord> ensure_render_targets(std::uint32_t width, std::uint32_t height) {
        if (rt_width_ == width && rt_height_ == height && gfx_fb_ != VK_NULL_HANDLE) {
            return std::nullopt;
        }
        release_render_targets();

        if (auto err = create_image_2d(
                width,
                height,
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                color_image_,
                color_mem_,
                color_view_)) {
            release_render_targets();
            return err;
        }

        if (auto err = create_image_2d(
                width,
                height,
                depth_format_,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                VK_IMAGE_ASPECT_DEPTH_BIT,
                depth_image_,
                depth_mem_,
                depth_view_)) {
            release_render_targets();
            return err;
        }

        const VkDeviceSize readback_bytes =
            static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4ULL;
        if (auto err = create_buffer(readback_bytes,
                                     VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                     gfx_staging_buf_,
                                     gfx_staging_mem_)) {
            release_render_targets();
            return err;
        }

        VkAttachmentDescription attachments[2]{};
        attachments[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        attachments[1].format = depth_format_;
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
        VkResult rc = vkCreateRenderPass(device_, &rpci, nullptr, &gfx_render_pass_);
        if (rc != VK_SUCCESS) {
            release_render_targets();
            return make_err(rc, "vkCreateRenderPass", "Failed to create offscreen render pass");
        }

        VkImageView fb_views[2] = {color_view_, depth_view_};
        VkFramebufferCreateInfo fbci{};
        fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbci.renderPass = gfx_render_pass_;
        fbci.attachmentCount = 2U;
        fbci.pAttachments = fb_views;
        fbci.width = width;
        fbci.height = height;
        fbci.layers = 1U;
        rc = vkCreateFramebuffer(device_, &fbci, nullptr, &gfx_fb_);
        if (rc != VK_SUCCESS) {
            release_render_targets();
            return make_err(rc, "vkCreateFramebuffer", "Failed to create offscreen framebuffer");
        }

        rt_width_ = width;
        rt_height_ = height;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> submit_gfx_oneshot_copy(
        const std::function<void(VkCommandBuffer)>& recorder) {
        vkResetCommandBuffer(gfx_cmd_buf_, 0U);
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VkResult rc = vkBeginCommandBuffer(gfx_cmd_buf_, &bi);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkBeginCommandBuffer", "Graphics oneshot begin failed");
        }
        recorder(gfx_cmd_buf_);
        rc = vkEndCommandBuffer(gfx_cmd_buf_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkEndCommandBuffer", "Graphics oneshot end failed");
        }
        rc = vkResetFences(device_, 1U, &gfx_fence_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkResetFences", "Graphics oneshot fence reset failed");
        }
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1U;
        si.pCommandBuffers = &gfx_cmd_buf_;
        rc = vkQueueSubmit(gfx_queue_, 1U, &si, gfx_fence_);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkQueueSubmit", "Graphics oneshot submit failed");
        }
        const std::atomic<bool> no_cancel{false};
        pending_fence_ = gfx_fence_;
        const VkResult wrc = wait_fence_handle(gfx_fence_, 500'000'000ULL, no_cancel);
        if (wrc != VK_SUCCESS) {
            return make_err(wrc, "vkWaitForFences", "Graphics oneshot fence wait failed");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> upload_device_buffer(const void* data,
                                                          VkDeviceSize size,
                                                          VkBufferUsageFlags usage,
                                                          VkBuffer& out_buf,
                                                          VkDeviceMemory& out_mem) {
        VkBuffer stg = VK_NULL_HANDLE;
        VkDeviceMemory stg_mem = VK_NULL_HANDLE;
        if (auto err = create_buffer(size,
                                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                     stg,
                                     stg_mem)) {
            return err;
        }
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(device_, stg_mem, 0ULL, size, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            vkDestroyBuffer(device_, stg, nullptr);
            vkFreeMemory(device_, stg_mem, nullptr);
            return make_err(rc, "vkMapMemory", "Failed to map geometry staging buffer");
        }
        std::memcpy(mapped, data, static_cast<std::size_t>(size));
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, stg_mem, 0ULL, VK_WHOLE_SIZE};
        vkFlushMappedMemoryRanges(device_, 1U, &range);
        vkUnmapMemory(device_, stg_mem);

        if (auto err = create_buffer(size,
                                     usage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                     0U,
                                     out_buf,
                                     out_mem)) {
            vkDestroyBuffer(device_, stg, nullptr);
            vkFreeMemory(device_, stg_mem, nullptr);
            return err;
        }

        const auto copy_err = submit_gfx_oneshot_copy([&](VkCommandBuffer cb) {
            VkBufferCopy region{0ULL, 0ULL, size};
            vkCmdCopyBuffer(cb, stg, out_buf, 1U, &region);
        });
        release_upload_staging(stg, stg_mem);
        return copy_err;
    }

    void release_graphics_assets() {
        if (pending_fence_ != VK_NULL_HANDLE) {
            release_assets_when_idle_ = true;
            return;
        }
        release_assets_when_idle_ = false;
        if (device_ == VK_NULL_HANDLE) {
            return;
        }
        auto destroy_bm = [&](VkBuffer& b, VkDeviceMemory& m) {
            if (b != VK_NULL_HANDLE) { vkDestroyBuffer(device_, b, nullptr); b = VK_NULL_HANDLE; }
            if (m != VK_NULL_HANDLE) { vkFreeMemory(device_, m, nullptr); m = VK_NULL_HANDLE; }
        };
        destroy_bm(grid_vbo_, grid_vbo_mem_);
        destroy_bm(grid_ibo_, grid_ibo_mem_);
        destroy_bm(quad_vbo_, quad_vbo_mem_);
        destroy_bm(quad_ibo_, quad_ibo_mem_);
        destroy_bm(sphere_vbo_, sphere_vbo_mem_);
        destroy_bm(sphere_ibo_, sphere_ibo_mem_);
        if (tex_sampler_ != VK_NULL_HANDLE) { vkDestroySampler(device_, tex_sampler_, nullptr); tex_sampler_ = VK_NULL_HANDLE; }
        if (tex_view_ != VK_NULL_HANDLE) { vkDestroyImageView(device_, tex_view_, nullptr); tex_view_ = VK_NULL_HANDLE; }
        if (tex_image_ != VK_NULL_HANDLE) { vkDestroyImage(device_, tex_image_, nullptr); tex_image_ = VK_NULL_HANDLE; }
        if (tex_mem_ != VK_NULL_HANDLE) { vkFreeMemory(device_, tex_mem_, nullptr); tex_mem_ = VK_NULL_HANDLE; }
        gfx_assets_ready_ = false;
    }

    std::optional<VulkanErrorRecord> ensure_graphics_assets() {
        if (gfx_assets_ready_) {
            return std::nullopt;
        }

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
            if (auto err = upload_device_buffer(verts.data(),
                                                verts.size() * sizeof(GfxVertex),
                                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                grid_vbo_,
                                                grid_vbo_mem_)) {
                release_graphics_assets();
                return err;
            }
            if (auto err = upload_device_buffer(idxs.data(),
                                                idxs.size() * sizeof(std::uint32_t),
                                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                grid_ibo_,
                                                grid_ibo_mem_)) {
                release_graphics_assets();
                return err;
            }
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
            if (auto err = upload_device_buffer(verts, sizeof(verts), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                quad_vbo_, quad_vbo_mem_)) {
                release_graphics_assets();
                return err;
            }
            if (auto err = upload_device_buffer(idxs, sizeof(idxs), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                quad_ibo_, quad_ibo_mem_)) {
                release_graphics_assets();
                return err;
            }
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
            if (auto err = upload_device_buffer(verts.data(),
                                                verts.size() * sizeof(GfxVertex),
                                                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                                sphere_vbo_,
                                                sphere_vbo_mem_)) {
                release_graphics_assets();
                return err;
            }
            if (auto err = upload_device_buffer(idxs.data(),
                                                idxs.size() * sizeof(std::uint32_t),
                                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                                                sphere_ibo_,
                                                sphere_ibo_mem_)) {
                release_graphics_assets();
                return err;
            }
        }

        // 4. Deterministic 256x256 RGBA8 calibration texture + linear sampler
        {
            const std::vector<std::uint8_t> tex_bytes =
                kaibench::bench::build_reference_calibration_texture_256();
            if (auto err = create_image_2d(
                    256U,
                    256U,
                    VK_FORMAT_R8G8B8A8_UNORM,
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT,
                    tex_image_,
                    tex_mem_,
                    tex_view_)) {
                release_graphics_assets();
                return err;
            }

            VkBuffer stg = VK_NULL_HANDLE;
            VkDeviceMemory stg_mem = VK_NULL_HANDLE;
            if (auto err = create_buffer(tex_bytes.size(),
                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                         VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                         stg,
                                         stg_mem)) {
                release_graphics_assets();
                return err;
            }
            void* mapped = nullptr;
            VkResult rc = vkMapMemory(device_, stg_mem, 0ULL, tex_bytes.size(), 0U, &mapped);
            if (rc != VK_SUCCESS || mapped == nullptr) {
                vkDestroyBuffer(device_, stg, nullptr);
                vkFreeMemory(device_, stg_mem, nullptr);
                release_graphics_assets();
                return make_err(rc, "vkMapMemory", "Failed to map texture staging buffer");
            }
            std::memcpy(mapped, tex_bytes.data(), tex_bytes.size());
            VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, stg_mem, 0ULL, VK_WHOLE_SIZE};
            vkFlushMappedMemoryRanges(device_, 1U, &range);
            vkUnmapMemory(device_, stg_mem);

            const auto up_err = submit_gfx_oneshot_copy([&](VkCommandBuffer cb) {
                VkImageMemoryBarrier to_dst{};
                to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_dst.image = tex_image_;
                to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
                to_dst.srcAccessMask = 0U;
                to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT, 0U,
                                     0U, nullptr, 0U, nullptr, 1U, &to_dst);

                VkBufferImageCopy bic{};
                bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
                bic.imageExtent = {256U, 256U, 1U};
                vkCmdCopyBufferToImage(cb, stg, tex_image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &bic);

                VkImageMemoryBarrier to_srv{};
                to_srv.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                to_srv.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                to_srv.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                to_srv.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_srv.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                to_srv.image = tex_image_;
                to_srv.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
                to_srv.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                to_srv.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0U,
                                     0U, nullptr, 0U, nullptr, 1U, &to_srv);
            });
            release_upload_staging(stg, stg_mem);
            if (up_err) {
                release_graphics_assets();
                return up_err;
            }

            VkSamplerCreateInfo sci{};
            sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sci.magFilter = VK_FILTER_LINEAR;
            sci.minFilter = VK_FILTER_LINEAR;
            sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
            sci.maxLod = 0.0f;
            rc = vkCreateSampler(device_, &sci, nullptr, &tex_sampler_);
            if (rc != VK_SUCCESS) {
                release_graphics_assets();
                return make_err(rc, "vkCreateSampler", "Failed to create calibration texture sampler");
            }

            VkDescriptorImageInfo dii{};
            dii.sampler = tex_sampler_;
            dii.imageView = tex_view_;
            dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet wds{};
            wds.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            wds.dstSet = gfx_tex_desc_set_;
            wds.dstBinding = 0U;
            wds.descriptorCount = 1U;
            wds.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            wds.pImageInfo = &dii;
            vkUpdateDescriptorSets(device_, 1U, &wds, 0U, nullptr);
        }

        gfx_assets_ready_ = true;
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> create_shader_mod(const std::uint32_t* words,
                                                       std::size_t word_count,
                                                       VkShaderModule& out_mod) {
        if (out_mod != VK_NULL_HANDLE) {
            return std::nullopt;
        }
        if (words == nullptr || word_count == 0U) {
            return make_err(VK_ERROR_INITIALIZATION_FAILED, "shaderModule", "Missing graphics SPIR-V binary");
        }
        VkShaderModuleCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smci.codeSize = word_count * sizeof(std::uint32_t);
        smci.pCode = words;
        const VkResult rc = vkCreateShaderModule(device_, &smci, nullptr, &out_mod);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateShaderModule", "Failed to create graphics shader module");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> build_graphics_pipeline(VkShaderModule vert_mod,
                                                             VkShaderModule frag_mod,
                                                             VkPipelineLayout layout,
                                                             bool use_vertex_input,
                                                             bool depth_test,
                                                             VkCompareOp depth_op,
                                                             VkPipeline& out_pipe) {
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vert_mod;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = frag_mod;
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
        gpci.layout = layout;
        gpci.renderPass = gfx_render_pass_;
        gpci.subpass = 0U;

        const VkResult rc =
            vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1U, &gpci, nullptr, &out_pipe);
        if (rc != VK_SUCCESS) {
            return make_err(rc, "vkCreateGraphicsPipelines", "Failed to create graphics pipeline");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> ensure_graphics_pipeline(const GpuGraphicsParams& params,
                                                              VkPipeline& out_pipe) {
        switch (params.kind) {
            case GpuGraphicsWorkloadKind::GeometryThroughput:
                if (pipe_geom_ != VK_NULL_HANDLE) { out_pipe = pipe_geom_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_geom_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_geom_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_geom_v_, mod_geom_f_, gfx_pipe_layout_plain_,
                                                     true, true, VK_COMPARE_OP_LESS, pipe_geom_)) return e;
                out_pipe = pipe_geom_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::FillRate:
                if (pipe_fill_ != VK_NULL_HANDLE) { out_pipe = pipe_fill_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_quad_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_fill_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_quad_v_, mod_fill_f_, gfx_pipe_layout_plain_,
                                                     true, true, VK_COMPARE_OP_LESS_OR_EQUAL, pipe_fill_)) return e;
                out_pipe = pipe_fill_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::TextureSampling:
                if (pipe_tex_ != VK_NULL_HANDLE) { out_pipe = pipe_tex_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_quad_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_tex_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_quad_v_, mod_tex_f_, gfx_pipe_layout_tex_,
                                                     true, true, VK_COMPARE_OP_LESS_OR_EQUAL, pipe_tex_)) return e;
                out_pipe = pipe_tex_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::TechnicalPbr:
                if (pipe_pbr_ != VK_NULL_HANDLE) { out_pipe = pipe_pbr_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_pbr_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_pbr_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_pbr_v_, mod_pbr_f_, gfx_pipe_layout_plain_,
                                                     true, true, VK_COMPARE_OP_LESS, pipe_pbr_)) return e;
                out_pipe = pipe_pbr_;
                return std::nullopt;
            case GpuGraphicsWorkloadKind::DrawSubmission:
                if (pipe_draw_ != VK_NULL_HANDLE) { out_pipe = pipe_draw_; return std::nullopt; }
                if (auto e = create_shader_mod(params.vert_spirv_words, params.vert_spirv_word_count, mod_draw_v_)) return e;
                if (auto e = create_shader_mod(params.frag_spirv_words, params.frag_spirv_word_count, mod_draw_f_)) return e;
                if (auto e = build_graphics_pipeline(mod_draw_v_, mod_draw_f_, gfx_pipe_layout_plain_,
                                                     false, false, VK_COMPARE_OP_ALWAYS, pipe_draw_)) return e;
                out_pipe = pipe_draw_;
                return std::nullopt;
        }
        return make_err(VK_ERROR_INITIALIZATION_FAILED, "pipeline", "Unknown graphics workload kind");
    }

    void record_graphics_draws(VkCommandBuffer cb,
                               const GpuGraphicsParams& params,
                               std::uint32_t frame_idx) {
        const VkDeviceSize zero_off = 0ULL;
        const VkShaderStageFlags pc_stages =
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        switch (params.kind) {
            case GpuGraphicsWorkloadKind::GeometryThroughput: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &grid_vbo_, &zero_off);
                vkCmdBindIndexBuffer(cb, grid_ibo_, 0ULL, VK_INDEX_TYPE_UINT32);
                PushConstants pc{params.batch_count, frame_idx, 0.85f, 0.70f};
                vkCmdPushConstants(cb, gfx_pipe_layout_plain_, pc_stages, 0U, sizeof(pc), &pc);
                vkCmdDrawIndexed(cb, grid_index_count_, params.batch_count, 0U, 0, 0U);
                break;
            }
            case GpuGraphicsWorkloadKind::FillRate: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &quad_vbo_, &zero_off);
                vkCmdBindIndexBuffer(cb, quad_ibo_, 0ULL, VK_INDEX_TYPE_UINT32);
                const std::uint32_t layers = (params.batch_count == 0U) ? 1U : params.batch_count;
                for (std::uint32_t k = 0U; k < layers; ++k) {
                    const float z = 0.90f - 0.80f * (static_cast<float>(k) / static_cast<float>(layers));
                    PushConstants pc{k, layers, z, 0.0f};
                    vkCmdPushConstants(cb, gfx_pipe_layout_plain_, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDrawIndexed(cb, quad_index_count_, 1U, 0U, 0, 0U);
                }
                break;
            }
            case GpuGraphicsWorkloadKind::TextureSampling: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &quad_vbo_, &zero_off);
                vkCmdBindIndexBuffer(cb, quad_ibo_, 0ULL, VK_INDEX_TYPE_UINT32);
                vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                        gfx_pipe_layout_tex_, 0U, 1U, &gfx_tex_desc_set_, 0U, nullptr);
                const std::uint32_t layers = (params.batch_count == 0U) ? 1U : params.batch_count;
                for (std::uint32_t k = 0U; k < layers; ++k) {
                    const float z = 0.90f - 0.80f * (static_cast<float>(k) / static_cast<float>(layers));
                    PushConstants pc{k, layers, z, 1.0f / 256.0f};
                    vkCmdPushConstants(cb, gfx_pipe_layout_tex_, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDrawIndexed(cb, quad_index_count_, 1U, 0U, 0, 0U);
                }
                break;
            }
            case GpuGraphicsWorkloadKind::TechnicalPbr: {
                vkCmdBindVertexBuffers(cb, 0U, 1U, &sphere_vbo_, &zero_off);
                vkCmdBindIndexBuffer(cb, sphere_ibo_, 0ULL, VK_INDEX_TYPE_UINT32);
                const float cols = (params.batch_count <= 4U) ? 2.0f : 4.0f;
                PushConstants pc{params.batch_count, frame_idx, cols, 2.0f};
                vkCmdPushConstants(cb, gfx_pipe_layout_plain_, pc_stages, 0U, sizeof(pc), &pc);
                vkCmdDrawIndexed(cb, sphere_index_count_, params.batch_count, 0U, 0, 0U);
                break;
            }
            case GpuGraphicsWorkloadKind::DrawSubmission: {
                const std::uint32_t draws = (params.batch_count == 0U) ? 1U : params.batch_count;
                const float cols = (draws <= 1000U) ? 40.0f : 50.0f;
                const float rows = (draws <= 1000U) ? 25.0f : 40.0f;
                for (std::uint32_t d = 0U; d < draws; ++d) {
                    PushConstants pc{d, draws, cols, rows};
                    vkCmdPushConstants(cb, gfx_pipe_layout_plain_, pc_stages, 0U, sizeof(pc), &pc);
                    vkCmdDraw(cb, 6U, 1U, 0U, 0U);
                }
                break;
            }
        }
    }

    std::optional<VulkanErrorRecord> download_color_image(std::uint32_t width,
                                                          std::uint32_t height,
                                                          std::vector<std::uint8_t>& out_rgba) {
        if (auto err = submit_gfx_oneshot_copy([&](VkCommandBuffer cb) {
                VkBufferImageCopy bic{};
                bic.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
                bic.imageExtent = {width, height, 1U};
                vkCmdCopyImageToBuffer(
                    cb, color_image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, gfx_staging_buf_, 1U, &bic);
                make_copy_visible_to_host(cb);
            })) {
            return err;
        }

        const VkDeviceSize bytes =
            static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4ULL;
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(device_, gfx_staging_mem_, 0ULL, VK_WHOLE_SIZE, 0U, &mapped);
        if (rc != VK_SUCCESS || mapped == nullptr) {
            return make_err(rc, "vkMapMemory", "Failed to map offscreen color readback buffer");
        }
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, gfx_staging_mem_, 0ULL, VK_WHOLE_SIZE};
        vkInvalidateMappedMemoryRanges(device_, 1U, &range);
        out_rgba.resize(static_cast<std::size_t>(bytes));
        std::memcpy(out_rgba.data(), mapped, static_cast<std::size_t>(bytes));
        vkUnmapMemory(device_, gfx_staging_mem_);
        return std::nullopt;
    }

    void release_graphics_init() {
        if (gfx_tex_desc_pool_ != VK_NULL_HANDLE) { vkDestroyDescriptorPool(device_, gfx_tex_desc_pool_, nullptr); gfx_tex_desc_pool_ = VK_NULL_HANDLE; }
        if (gfx_pipe_layout_tex_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, gfx_pipe_layout_tex_, nullptr); gfx_pipe_layout_tex_ = VK_NULL_HANDLE; }
        if (gfx_pipe_layout_plain_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, gfx_pipe_layout_plain_, nullptr); gfx_pipe_layout_plain_ = VK_NULL_HANDLE; }
        if (gfx_tex_desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, gfx_tex_desc_layout_, nullptr); gfx_tex_desc_layout_ = VK_NULL_HANDLE; }
        if (gfx_query_pool_ != VK_NULL_HANDLE) { vkDestroyQueryPool(device_, gfx_query_pool_, nullptr); gfx_query_pool_ = VK_NULL_HANDLE; }
        if (gfx_fence_ != VK_NULL_HANDLE) { vkDestroyFence(device_, gfx_fence_, nullptr); gfx_fence_ = VK_NULL_HANDLE; }
        if (gfx_cmd_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, gfx_cmd_pool_, nullptr); gfx_cmd_pool_ = VK_NULL_HANDLE; }
        gfx_tex_desc_set_ = VK_NULL_HANDLE;
        gfx_cmd_buf_ = VK_NULL_HANDLE;
        gfx_initialized_ = false;
    }

    void cleanup() {
        if (device_ != VK_NULL_HANDLE) {
            if (!device_lost_.load(std::memory_order_acquire)) {
                vkDeviceWaitIdle(device_);
            }
            pending_fence_ = VK_NULL_HANDLE;
            free_deferred_staging();
            release_render_targets();
            release_graphics_assets();
            auto destroy_pipe = [&](VkPipeline& p) {
                if (p != VK_NULL_HANDLE) { vkDestroyPipeline(device_, p, nullptr); p = VK_NULL_HANDLE; }
            };
            auto destroy_mod = [&](VkShaderModule& m) {
                if (m != VK_NULL_HANDLE) { vkDestroyShaderModule(device_, m, nullptr); m = VK_NULL_HANDLE; }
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
            gfx_queue_ = VK_NULL_HANDLE;

            release_buffers();
            destroy_pipe(pipe_fp32_);
            destroy_mod(mod_fp32_);
            destroy_pipe(pipe_fp16_);
            destroy_mod(mod_fp16_);
            destroy_pipe(pipe_bw_);
            destroy_mod(mod_bw_);
            if (desc_pool_ != VK_NULL_HANDLE) { vkDestroyDescriptorPool(device_, desc_pool_, nullptr); desc_pool_ = VK_NULL_HANDLE; }
            if (pipeline_layout_ != VK_NULL_HANDLE) { vkDestroyPipelineLayout(device_, pipeline_layout_, nullptr); pipeline_layout_ = VK_NULL_HANDLE; }
            if (desc_layout_ != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(device_, desc_layout_, nullptr); desc_layout_ = VK_NULL_HANDLE; }
            if (query_pool_ != VK_NULL_HANDLE) { vkDestroyQueryPool(device_, query_pool_, nullptr); query_pool_ = VK_NULL_HANDLE; }
            if (fence_ != VK_NULL_HANDLE) { vkDestroyFence(device_, fence_, nullptr); fence_ = VK_NULL_HANDLE; }
            if (cmd_pool_ != VK_NULL_HANDLE) { vkDestroyCommandPool(device_, cmd_pool_, nullptr); cmd_pool_ = VK_NULL_HANDLE; }
            vkDestroyDevice(device_, nullptr);
            device_ = VK_NULL_HANDLE;
            queue_ = VK_NULL_HANDLE;
            cmd_buf_ = VK_NULL_HANDLE;
        }
        if (instance_ != VK_NULL_HANDLE) {
            vkDestroyInstance(instance_, nullptr);
            instance_ = VK_NULL_HANDLE;
        }
        phys_device_ = VK_NULL_HANDLE;
        initialized_ = false;
    }
};

#else

class UnavailableGpuBackend final : public IGpuBackend {
public:
    explicit UnavailableGpuBackend(VulkanCapabilityReport caps) : caps_(std::move(caps)) {
        if (caps_.fatal_error.has_value()) {
            err_ = *caps_.fatal_error;
        } else {
            const std::int32_t rc = caps_.init_result != 0 ? caps_.init_result : -9;
            err_ = VulkanErrorRecord{
                "vulkan",
                rc,
                format_vk_result(rc),
                "Vulkan backend unavailable on host build (no CPU fallback)",
                "create_default_gpu_backend",
            };
        }
    }

    const VulkanCapabilityReport& capabilities() const noexcept override { return caps_; }
    bool is_device_lost() const noexcept override { return false; }

    GpuDispatchResult dispatch_compute(const GpuDispatchParams&,
                                       const std::vector<std::uint8_t>&,
                                       std::vector<std::uint8_t>&,
                                       const std::atomic<bool>&) override {
        return GpuDispatchResult{
            false,
            err_.vk_result,
            false,
            false,
            true,
            "wall_clock_fence",
            0ULL,
            err_,
        };
    }

    GpuGraphicsResult execute_graphics(const GpuGraphicsParams& params,
                                       std::vector<std::uint8_t>& out_rgba_bytes,
                                       const std::atomic<bool>&) override {
        out_rgba_bytes.clear();
        return GpuGraphicsResult{
            false,
            err_.vk_result,
            false,
            false,
            true,
            false,
            params.required_bytes,
            std::nullopt,
            "wall_clock_fence",
            "R8G8B8A8_UNORM",
            "D32_SFLOAT",
            {},
            {},
            0ULL,
            0ULL,
            err_,
        };
    }

private:
    VulkanCapabilityReport caps_;
    VulkanErrorRecord err_{};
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

std::shared_ptr<IGpuBackend> create_default_gpu_backend(const VulkanCapabilityReport& caps) {
#if defined(KAIBENCH_TARGET_NS2)
    auto backend = std::make_shared<OunceVkComputeBackend>(caps);
    backend->initialize();
    return backend;
#else
    return std::make_shared<UnavailableGpuBackend>(caps);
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
