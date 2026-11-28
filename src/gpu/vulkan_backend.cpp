#include "gpu/vulkan_backend.hpp"
#include "compiled_shaders.hpp"

#include <chrono>
#include <cmath>
#include <cstring>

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

class OunceVkComputeBackend final : public IGpuComputeBackend {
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

        if (const auto err = ensure_buffers(buf_size)) {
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

        // Upload input bytes via staging -> buf_a outside timed window
        if (const auto err = upload_input(input_bytes, buf_size)) {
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
        const std::uint32_t wg = params.workgroup_size_x == 0U ? 64U : params.workgroup_size_x;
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

        const VkResult wait_rc = wait_fence_bounded(params.fence_timeout_ns, cancel_flag);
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

        std::uint64_t duration_ns = (t_fence > t_submit) ? (t_fence - t_submit) : 1ULL;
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

    GpuDispatchResult handle_vk_failure(VkResult rc,
                                        const char* context,
                                        const std::string& timing_method) {
        if (rc == VK_ERROR_DEVICE_LOST) {
            device_lost_.store(true, std::memory_order_release);
        }
        return GpuDispatchResult{
            false,
            static_cast<std::int32_t>(rc),
            rc == VK_ERROR_DEVICE_LOST,
            rc == VK_TIMEOUT,
            false,
            timing_method,
            0ULL,
            VulkanErrorRecord{
                "vulkan",
                static_cast<std::int32_t>(rc),
                format_vk_result(static_cast<std::int32_t>(rc)),
                std::string(context) + " failed",
                context,
            },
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
        if (!caps_.selected_compute_queue_family.has_value()) {
            return make_err(VK_ERROR_INITIALIZATION_FAILED, "queueFamily", "No compute queue family available");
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
            return make_err(rc, "vkCreateInstance", "Failed to create offscreen compute VkInstance");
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
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = *caps_.selected_compute_queue_family;
        qci.queueCount = 1U;
        qci.pQueuePriorities = &queue_prio;

        VkPhysicalDevice16BitStorageFeatures f16_store{};
        f16_store.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        VkPhysicalDeviceShaderFloat16Int8Features f16_arith{};
        f16_arith.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES;

        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1U;
        dci.pQueueCreateInfos = &qci;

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
            return make_err(rc, "vkCreateDevice", "Failed to create Vulkan logical compute device");
        }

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
        const VkResult wrc = wait_fence_bounded(500'000'000ULL, no_cancel);
        if (wrc != VK_SUCCESS) {
            return make_err(wrc, "vkWaitForFences", "Copy fence wait failed");
        }
        return std::nullopt;
    }

    std::optional<VulkanErrorRecord> upload_input(const std::vector<std::uint8_t>& input_bytes,
                                                  VkDeviceSize size) {
        void* mapped = nullptr;
        VkResult rc = vkMapMemory(device_, staging_mem_, 0ULL, size, 0U, &mapped);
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
        VkResult rc = vkMapMemory(device_, staging_mem_, 0ULL, size, 0U, &mapped);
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

    VkResult wait_fence_bounded(std::uint64_t timeout_ns, const std::atomic<bool>& cancel_flag) {
        constexpr std::uint64_t kStepNs = 50'000'000ULL;  // 50 ms polling step for responsive cancel
        const std::uint64_t deadline = monotonic_now_ns() + timeout_ns;
        while (true) {
            const VkResult rc = vkWaitForFences(device_, 1U, &fence_, VK_TRUE, kStepNs);
            if (rc != VK_TIMEOUT) {
                return rc;
            }
            if (cancel_flag.load(std::memory_order_acquire) || monotonic_now_ns() >= deadline) {
                return VK_TIMEOUT;
            }
        }
    }

    void cleanup() {
        if (device_ != VK_NULL_HANDLE) {
            if (!device_lost_.load(std::memory_order_acquire)) {
                vkDeviceWaitIdle(device_);
            }
            release_buffers();
            if (pipe_fp32_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, pipe_fp32_, nullptr); pipe_fp32_ = VK_NULL_HANDLE; }
            if (mod_fp32_ != VK_NULL_HANDLE) { vkDestroyShaderModule(device_, mod_fp32_, nullptr); mod_fp32_ = VK_NULL_HANDLE; }
            if (pipe_fp16_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, pipe_fp16_, nullptr); pipe_fp16_ = VK_NULL_HANDLE; }
            if (mod_fp16_ != VK_NULL_HANDLE) { vkDestroyShaderModule(device_, mod_fp16_, nullptr); mod_fp16_ = VK_NULL_HANDLE; }
            if (pipe_bw_ != VK_NULL_HANDLE) { vkDestroyPipeline(device_, pipe_bw_, nullptr); pipe_bw_ = VK_NULL_HANDLE; }
            if (mod_bw_ != VK_NULL_HANDLE) { vkDestroyShaderModule(device_, mod_bw_, nullptr); mod_bw_ = VK_NULL_HANDLE; }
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

class UnavailableGpuBackend final : public IGpuComputeBackend {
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
                "Vulkan compute backend unavailable on host build (no CPU fallback)",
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

private:
    VulkanCapabilityReport caps_;
    VulkanErrorRecord err_{};
};

#endif

}  // namespace

std::shared_ptr<IGpuComputeBackend> create_default_gpu_backend(const VulkanCapabilityReport& caps) {
#if defined(KAIBENCH_TARGET_NS2)
    return std::make_shared<OunceVkComputeBackend>(caps);
#else
    return std::make_shared<UnavailableGpuBackend>(caps);
#endif
}

std::shared_ptr<IGpuComputeBackend> probe_and_create_default_gpu_backend(
    VulkanCapabilityReport& out_caps) {
    out_caps = probe_default_vulkan_capabilities();
    return create_default_gpu_backend(out_caps);
}

}  // namespace kaibench::gpu
