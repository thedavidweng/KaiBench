#pragma once

#include <cstdint>
#include <functional>

namespace kaibench::ui {

/// Producer currently presenting images to the default NWindow's Vi2Layer.
enum class LayerOwner {
    None,
    UiFramebuffer,
    VulkanSwapchain,
};

/// Lifecycle state of the OunceVK context inside the process.
enum class VulkanContextState {
    Uninitialized,
    ActiveOffscreen,
    ActiveSwapchain,
    Unavailable,
};

/// Outcome of a display/Vulkan coexistence state transition.
enum class CoexistenceStatus {
    Ok,
    ProducerConflict,
    VulkanUnavailable,
    RequiresVi2LayerRelease,
    InvalidTransition,
    PlatformError,
};

/**
 * Coordinates exclusive framebuffer/OunceVK ownership of the GSV GPU session.
 * Even offscreen Vulkan needs the GPU worker used by libounce's framebuffer.
 * Close the framebuffer and release its VI2 layer before opening Vulkan;
 * destroy Vulkan before reopening the framebuffer.
 */
class CoexistenceCoordinator {
public:
    CoexistenceStatus acquire_ui_framebuffer();
    CoexistenceStatus release_ui_framebuffer();

    CoexistenceStatus begin_vulkan_offscreen(std::int32_t vk_result);
    CoexistenceStatus shutdown_vulkan();

    CoexistenceStatus acquire_vulkan_swapchain();
    CoexistenceStatus release_vulkan_swapchain();

    CoexistenceStatus release_vi2_layer();

    CoexistenceStatus suspend_ui_for_gpu(const std::function<bool()>& close_framebuffer,
                                         const std::function<bool()>& release_layer,
                                         const std::function<std::int32_t()>& initialize_gpu);
    CoexistenceStatus resume_ui_after_gpu(const std::function<void()>& destroy_gpu,
                                          const std::function<bool()>& release_layer,
                                          const std::function<bool()>& open_framebuffer);

    [[nodiscard]] LayerOwner layer_owner() const noexcept { return layer_owner_; }
    [[nodiscard]] VulkanContextState vulkan_state() const noexcept { return vulkan_state_; }
    [[nodiscard]] std::int32_t last_vk_error() const noexcept { return last_vk_error_; }
    [[nodiscard]] bool vi2_layer_opened() const noexcept { return vi2_layer_opened_; }
    [[nodiscard]] bool needs_vi2_layer_release_before_gpu_reopen() const noexcept {
        return needs_vi2_layer_release_;
    }
    [[nodiscard]] bool can_present_ui() const noexcept {
        return layer_owner_ == LayerOwner::UiFramebuffer;
    }

private:
    LayerOwner layer_owner_{LayerOwner::None};
    VulkanContextState vulkan_state_{VulkanContextState::Uninitialized};
    std::int32_t last_vk_error_{0};
    bool vi2_layer_opened_{false};
    bool needs_vi2_layer_release_{false};
};

}  // namespace kaibench::ui
