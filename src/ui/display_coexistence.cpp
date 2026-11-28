#include "ui/display_coexistence.hpp"

namespace kaibench::ui {

CoexistenceStatus CoexistenceCoordinator::acquire_ui_framebuffer() {
    if (layer_owner_ == LayerOwner::VulkanSwapchain) {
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
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::begin_vulkan_offscreen(std::int32_t vk_result) {
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    if (layer_owner_ == LayerOwner::VulkanSwapchain) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (vk_result != 0) {
        vulkan_state_ = VulkanContextState::Unavailable;
        last_vk_error_ = vk_result;
        return CoexistenceStatus::VulkanUnavailable;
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
        vulkan_state_ != VulkanContextState::ActiveSwapchain) {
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

}  // namespace kaibench::ui
