#include "test_runner.hpp"
#include "ui/display_coexistence.hpp"

#include <string>
#include <vector>

namespace {

using kaibench::ui::CoexistenceCoordinator;
using kaibench::ui::CoexistenceStatus;
using kaibench::ui::LayerOwner;
using kaibench::ui::VulkanContextState;

KB_TEST(offscreen_vulkan_cannot_open_while_framebuffer_holds_gpu_session) {
    CoexistenceCoordinator coord;

    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::None);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::Uninitialized);
    KB_EXPECT_FALSE(coord.can_present_ui());

    // UI acquires the Vi2Layer via libounce linear Framebuffer.
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
    KB_EXPECT_TRUE(coord.can_present_ui());

    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(/*vk_result=*/0), CoexistenceStatus::ProducerConflict);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::Uninitialized);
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
    KB_EXPECT_EQ(coord.release_vi2_layer(), CoexistenceStatus::Ok);

    KB_EXPECT_EQ(coord.acquire_vulkan_swapchain(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::VulkanSwapchain);
    KB_EXPECT_EQ(coord.vulkan_state(), VulkanContextState::ActiveSwapchain);

    // UI cannot re-acquire Framebuffer while swapchain still owns Vi2Layer.
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::ProducerConflict);

    // Retire the GPU session and its layer before reopening the framebuffer.
    KB_EXPECT_EQ(coord.release_vulkan_swapchain(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.shutdown_vulkan(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.release_vi2_layer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.layer_owner(), LayerOwner::UiFramebuffer);
}

KB_TEST(platform_handoff_releases_framebuffer_root_before_gpu_and_restores_after_each_run) {
    CoexistenceCoordinator coord;
    bool framebuffer_open = true;
    bool root_open = true;
    bool gpu_open = false;
    std::vector<std::string> events;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);

    for (int run = 0; run < 2; ++run) {
        events.clear();
        KB_EXPECT_EQ(coord.suspend_ui_for_gpu(
            [&]() {
                KB_EXPECT_FALSE(gpu_open);
                framebuffer_open = false;
                events.push_back("close_framebuffer");
                return true;
            },
            [&]() {
                KB_EXPECT_FALSE(framebuffer_open);
                root_open = false;
                events.push_back("release_layer");
                return true;
            },
            [&]() -> std::int32_t {
                KB_EXPECT_FALSE(framebuffer_open);
                KB_EXPECT_FALSE(root_open);
                gpu_open = true;
                events.push_back("initialize_gpu");
                return 0;
            }), CoexistenceStatus::Ok);
        KB_EXPECT_FALSE(coord.can_present_ui());

        KB_EXPECT_EQ(coord.resume_ui_after_gpu(
            [&]() {
                gpu_open = false;
                events.push_back("destroy_gpu");
            },
            [&]() {
                KB_EXPECT_FALSE(gpu_open);
                events.push_back("release_layer");
                return true;
            },
            [&]() {
                KB_EXPECT_FALSE(gpu_open);
                framebuffer_open = true;
                root_open = true;
                events.push_back("open_framebuffer");
                return true;
            }), CoexistenceStatus::Ok);
        KB_EXPECT_TRUE(coord.can_present_ui());
        const std::vector<std::string> expected{
            "close_framebuffer", "release_layer", "initialize_gpu",
            "destroy_gpu", "release_layer", "open_framebuffer"};
        KB_EXPECT_EQ(events, expected);
    }
}

KB_TEST(failed_gpu_initialization_restores_ui_and_keeps_error_visible) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.suspend_ui_for_gpu(
        []() { return true; }, []() { return true; }, []() { return -3; }),
        CoexistenceStatus::VulkanUnavailable);
    bool destroyed = false;
    KB_EXPECT_EQ(coord.resume_ui_after_gpu(
        [&]() { destroyed = true; },
        []() { return true; },
        [&]() { return destroyed; }), CoexistenceStatus::Ok);
    KB_EXPECT_TRUE(coord.can_present_ui());
    KB_EXPECT_EQ(coord.last_vk_error(), -3);
}

KB_TEST(failed_framebuffer_release_never_initializes_gpu) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    bool initialized = false;
    KB_EXPECT_EQ(coord.suspend_ui_for_gpu(
        []() { return true; },
        []() { return false; },
        [&]() { initialized = true; return 0; }), CoexistenceStatus::PlatformError);
    KB_EXPECT_FALSE(initialized);
    KB_EXPECT_FALSE(coord.can_present_ui());
}

KB_TEST(gsv_root_reopen_guard_tracks_vi2_layer_release_after_vulkan_shutdown) {
    CoexistenceCoordinator coord;
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.release_ui_framebuffer(), CoexistenceStatus::Ok);
    KB_EXPECT_TRUE(coord.needs_vi2_layer_release_before_gpu_reopen());
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(0), CoexistenceStatus::RequiresVi2LayerRelease);

    KB_EXPECT_EQ(coord.release_vi2_layer(), CoexistenceStatus::Ok);
    KB_EXPECT_FALSE(coord.needs_vi2_layer_release_before_gpu_reopen());
    KB_EXPECT_EQ(coord.begin_vulkan_offscreen(0), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::ProducerConflict);
    KB_EXPECT_EQ(coord.shutdown_vulkan(), CoexistenceStatus::Ok);
    KB_EXPECT_EQ(coord.acquire_ui_framebuffer(), CoexistenceStatus::Ok);
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
