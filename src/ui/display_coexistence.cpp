#include "ui/display_coexistence.hpp"

namespace kaibench::ui {

CoexistenceStatus CoexistenceCoordinator::acquire_ui_framebuffer() {
    if (layer_owner_ == LayerOwner::VulkanSwapchain ||
        vulkan_state_ == VulkanContextState::ActiveOffscreen) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (layer_owner_ == LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    layer_owner_ = LayerOwner::UiFramebuffer;
    vi2_layer_opened_ = true;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_ui_framebuffer() {
    if (layer_owner_ != LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    layer_owner_ = LayerOwner::None;
    needs_vi2_layer_release_ = vi2_layer_opened_;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::begin_vulkan_offscreen(std::int32_t vk_result) {
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    if (vk_result != 0) {
        vulkan_state_ = VulkanContextState::Unavailable;
        last_vk_error_ = vk_result;
        return CoexistenceStatus::VulkanUnavailable;
    }
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    last_vk_error_ = 0;
    vulkan_state_ = VulkanContextState::ActiveOffscreen;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::shutdown_vulkan() {
    if (layer_owner_ == LayerOwner::VulkanSwapchain) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (vulkan_state_ != VulkanContextState::ActiveOffscreen &&
        vulkan_state_ != VulkanContextState::ActiveSwapchain &&
        vulkan_state_ != VulkanContextState::Unavailable) {
        return CoexistenceStatus::InvalidTransition;
    }
    vulkan_state_ = VulkanContextState::Uninitialized;
    if (vi2_layer_opened_) {
        needs_vi2_layer_release_ = true;
    }
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::acquire_vulkan_swapchain() {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    layer_owner_ = LayerOwner::VulkanSwapchain;
    vi2_layer_opened_ = true;
    vulkan_state_ = VulkanContextState::ActiveSwapchain;
    last_vk_error_ = 0;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_vulkan_swapchain() {
    if (layer_owner_ != LayerOwner::VulkanSwapchain) {
        return CoexistenceStatus::InvalidTransition;
    }
    layer_owner_ = LayerOwner::None;
    vulkan_state_ = VulkanContextState::ActiveOffscreen;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_vi2_layer() {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    vi2_layer_opened_ = false;
    needs_vi2_layer_release_ = false;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::suspend_ui_for_gpu(
    const std::function<bool()>& close_framebuffer,
    const std::function<bool()>& release_layer,
    const std::function<std::int32_t()>& initialize_gpu) {
    if (layer_owner_ != LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    if (!close_framebuffer()) return CoexistenceStatus::PlatformError;
    release_ui_framebuffer();
    if (!release_layer()) return CoexistenceStatus::PlatformError;
    release_vi2_layer();
    return begin_vulkan_offscreen(initialize_gpu());
}

CoexistenceStatus CoexistenceCoordinator::resume_ui_after_gpu(
    const std::function<void()>& destroy_gpu,
    const std::function<bool()>& release_layer,
    const std::function<bool()>& open_framebuffer) {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::InvalidTransition;
    }
    destroy_gpu();
    if (vulkan_state_ != VulkanContextState::Uninitialized) shutdown_vulkan();
    if (!release_layer()) return CoexistenceStatus::PlatformError;
    release_vi2_layer();
    if (!open_framebuffer()) return CoexistenceStatus::PlatformError;
    return acquire_ui_framebuffer();
}

}  // namespace kaibench::ui
