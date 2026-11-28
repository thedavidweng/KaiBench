#include "test_runner.hpp"
#include "ui/display_coexistence.hpp"

namespace {

using kaibench::ui::CoexistenceCoordinator;
using kaibench::ui::CoexistenceStatus;
using kaibench::ui::LayerOwner;
using kaibench::ui::VulkanContextState;

KB_TEST(ui_framebuffer_and_offscreen_vulkan_coexist_on_single_vi2_layer) {
    CoexistenceCoordinator coord;

    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::None);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::Uninitialized);
    KB_EXPECT_FALSE(coord.can_present_ui());

    // UI acquires the Vi2Layer via libounce linear Framebuffer.
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
    KB_EXPECT_TRUE(coord.can_present_ui());

    // Offscreen Vulkan (OunceVK) initializes without touching Vi2Layer.
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(/*vk_result=*/0), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::ActiveOffscreen);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
    KB_EXPECT_TRUE(coord.can_present_ui());
    KB_EXPECT_EQ(coord.last_vk_error(), 0);
}

KB_TEST(failed_vulkan_init_keeps_ui_framebuffer_alive_and_records_vk_result) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);

    // Simulate NS1 compat or missing GPU service where vkCreateInstance fails (e.g. VK_ERROR_INITIALIZATION_FAILED = -3).
    constexpr int32_t kVkErrorInitializationFailed = -3;
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(kVkErrorInitializationFailed),
                 CoexistenceStatus::VulkanUnavailable);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::Unavailable);
    KB_EXPECT_EQ(coord.last_vk_error(), kVkErrorInitializationFailed);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
    KB_EXPECT_TRUE(coord.can_present_ui());
}

KB_TEST(onscreen_swapchain_requires_releasing_ui_framebuffer_first) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);

    // P1 onscreen Vulkan swapchain must not steal Vi2Layer while UI Framebuffer owns it.
    KB_EXPECT_EQ(coord.acquire_vulkan_swapchain(), CoexistenceStatus::ProducerConflict);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);

    // Release UI Framebuffer first, then acquire Vulkan swapchain.
    KB_EXPECT_EQ(coord.release_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::None);
    KB_EXPECT_FALSE(coord.can_present_ui());

    KB_EXPECT_EQ(coord.acquire_vulkan_swapchain(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::VulkanSwapchain);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::ActiveSwapchain);

    // UI cannot re-acquire Framebuffer while swapchain still owns Vi2Layer.
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::ProducerConflict);

    // Release swapchain, then UI resumes Framebuffer cleanly.
    KB_EXPECT_EQ(coord.release_vulkan_swapchain(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
}

KB_TEST(gsv_root_reopen_guard_tracks_vi2_layer_release_after_vulkan_shutdown) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(0), CoexistenceStatus::Ok);

    // Shutting down Vulkan while Vi2Layer remains open requires releasing Vi2Layer before reopening GPU
    // (per libounce native_window.h GSV1 root lifecycle note).
    KB_EXPECT_EQ(coord.shutdown_vulkan(), CoexistenceStatus::Ok);
    KB_EXPECT_TRUE(coord.needs_vi2_layer_release_before_gpu_reopen());
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(0), CoexistenceStatus::RequiresVi2LayerRelease);

    // Cannot release Vi2Layer while Framebuffer is still open.
    KB_EXPECT_EQ(coord.release_vi2_layer(), CoexistenceStatus::ProducerConflict);

    KB_EXPECT_EQ(coord.release_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.release_vi2_layer(), CoexistenceStatus::Ok);
    KB_EXPECT_FALSE(coord.needs_vi2_layer_release_before_gpu_reopen());

    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(0), CoexistenceStatus::Ok);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
