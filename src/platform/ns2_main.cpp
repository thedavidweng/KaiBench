#include "bench/runner.hpp"
#include "platform/system_probes.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/display_coexistence.hpp"
#include "ui/renderer.hpp"

#include <switch.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kFbWidth = 1280;
constexpr std::uint32_t kFbHeight = 720;
constexpr std::uint32_t kProbeRefreshIntervalFrames = 60U;

struct VulkanSpikeProbe {
    VkInstance instance{VK_NULL_HANDLE};
    VkResult init_result{VK_ERROR_INITIALIZATION_FAILED};
    std::uint32_t device_count{0};
    VkPhysicalDeviceProperties primary_props{};
    bool has_device_props{false};
};

VulkanSpikeProbe run_offscreen_ouncevk_probe(kaibench::ui::CoexistenceCoordinator& coord) {
    VulkanSpikeProbe probe{};

    VkApplicationInfo app_info{};
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = "KaiBench";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName = "KaiBenchEngine";
    app_info.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo create_info{};
    create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create_info.pApplicationInfo = &app_info;

    // P0 coexistence contract: offscreen-only VkInstance without VK_NN_vi_surface.
    probe.init_result = vkCreateInstance(&create_info, nullptr, &probe.instance);
    coord.begin_vulkan_offscreen(static_cast<std::int32_t>(probe.init_result));

    if (probe.init_result == VK_SUCCESS && probe.instance != VK_NULL_HANDLE) {
        if (vkEnumeratePhysicalDevices(probe.instance, &probe.device_count, nullptr) == VK_SUCCESS &&
            probe.device_count > 0) {
            std::vector<VkPhysicalDevice> devices(probe.device_count);
            if (vkEnumeratePhysicalDevices(probe.instance, &probe.device_count, devices.data()) == VK_SUCCESS &&
                !devices.empty()) {
                vkGetPhysicalDeviceProperties(devices[0], &probe.primary_props);
                probe.has_device_props = true;
            }
        }
    }
    return probe;
}

std::uint32_t map_hid_buttons_to_nav(std::uint64_t hid_buttons,
                                     const HidAnalogStickState& left_stick,
                                     std::uint32_t& prev_stick_mask) {
    using namespace kaibench::ui::NavButton;
    std::uint32_t nav = 0U;
    if ((hid_buttons & HidNpadButton_Up) != 0ULL) {
        nav |= Up;
    }
    if ((hid_buttons & HidNpadButton_Down) != 0ULL) {
        nav |= Down;
    }
    if ((hid_buttons & HidNpadButton_Left) != 0ULL) {
        nav |= Left;
    }
    if ((hid_buttons & HidNpadButton_Right) != 0ULL) {
        nav |= Right;
    }
    if ((hid_buttons & HidNpadButton_A) != 0ULL) {
        nav |= A;
    }
    if ((hid_buttons & HidNpadButton_B) != 0ULL) {
        nav |= B;
    }
    if ((hid_buttons & HidNpadButton_Plus) != 0ULL) {
        nav |= Plus;
    }

    const std::uint32_t stick_mask =
        kaibench::ui::translate_left_stick(left_stick.x, left_stick.y);
    nav |= (stick_mask & ~prev_stick_mask);
    prev_stick_mask = stick_mask;
    return nav;
}

kaibench::platform::SystemProbeSnapshot refresh_probes(const VulkanSpikeProbe& vk_probe) {
    const std::string dev_name =
        vk_probe.has_device_props ? std::string(vk_probe.primary_props.deviceName) : std::string{};
    return kaibench::platform::collect_system_probes(
        vk_probe.init_result == VK_SUCCESS,
        static_cast<std::int32_t>(vk_probe.init_result),
        vk_probe.device_count,
        vk_probe.has_device_props ? vk_probe.primary_props.apiVersion : 0U,
        vk_probe.has_device_props ? vk_probe.primary_props.driverVersion : 0U,
        dev_name);
}

}  // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);
    PadRepeater dpad_repeater{};
    padRepeaterInitialize(&dpad_repeater, 15, 4);

    const bool logical_touch_range =
        R_SUCCEEDED(hidSetTouchScreenOutputRanges(kaibench::ui::Canvas::kLogicalWidth,
                                                  kaibench::ui::Canvas::kLogicalHeight));
    hidInitializeTouchScreen();

    kaibench::ui::CoexistenceCoordinator coord;
    NWindow* win = nwindowGetDefault();

    Framebuffer fb{};
    bool fb_open = false;
    if (win != nullptr &&
        R_SUCCEEDED(framebufferCreate(&fb, win, kFbWidth, kFbHeight, PIXEL_FORMAT_RGBA_8888, 2)) &&
        R_SUCCEEDED(framebufferMakeLinear(&fb))) {
        fb_open = (coord.acquire_ui_framebuffer() == kaibench::ui::CoexistenceStatus::Ok);
    }

    VulkanSpikeProbe vk_probe = run_offscreen_ouncevk_probe(coord);
    kaibench::platform::SystemProbeSnapshot probes = refresh_probes(vk_probe);
    kaibench::ui::AppState app_state{};

    kaibench::bench::BenchmarkRunner runner;
    std::optional<kaibench::bench::BenchmarkReport> last_report;
    bool was_running = false;
    std::uint32_t last_rendered_step = 0xFFFFFFFFU;
    bool last_rendered_cancel = false;

    std::uint32_t prev_stick_mask = 0U;
    std::uint32_t frame_counter = 0U;

    while (appletMainLoop()) {
        padUpdate(&pad);
        const std::uint64_t k_cur = padGetButtons(&pad);
        const std::uint64_t k_down = padGetButtonsDown(&pad);

        constexpr std::uint64_t kDpadMask =
            HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_Left | HidNpadButton_Right;
        padRepeaterUpdate(&dpad_repeater, k_cur & kDpadMask);
        const std::uint64_t k_effective = k_down | padRepeaterGetButtons(&dpad_repeater);

        const HidAnalogStickState left_stick = padGetStickPos(&pad, 0);
        const std::uint32_t nav_buttons =
            map_hid_buttons_to_nav(k_effective, left_stick, prev_stick_mask);
        if (nav_buttons != 0U) {
            app_state.apply_buttons(nav_buttons);
        }

        HidTouchScreenState touch_state{};
        if (hidGetTouchScreenStates(&touch_state, 1) > 0 && touch_state.count > 0) {
            const std::int32_t raw_x = static_cast<std::int32_t>(touch_state.touches[0].x);
            const std::int32_t raw_y = static_cast<std::int32_t>(touch_state.touches[0].y);
            const std::int32_t lx = logical_touch_range ? raw_x : (raw_x / 2);
            const std::int32_t ly = logical_touch_range ? raw_y : (raw_y / 2);
            app_state.apply_touch(kaibench::ui::TouchInput{true, lx, ly});
        } else {
            app_state.apply_touch(kaibench::ui::TouchInput{false, 0, 0});
        }

        if (app_state.pending_cancel_request) {
            app_state.pending_cancel_request = false;
            runner.request_cancel();
        }

        if (app_state.pending_run_request.has_value() && !runner.is_running()) {
            const auto profile = *app_state.pending_run_request;
            app_state.pending_run_request.reset();
            probes = refresh_probes(vk_probe);

            kaibench::bench::PlatformHooks hooks = kaibench::bench::default_platform_hooks();
            hooks.refresh_probes = [&vk_probe]() { return refresh_probes(vk_probe); };
            kaibench::bench::RunConfig cfg{};
            cfg.profile = profile;
            cfg.suite = app_state.pending_run_suite.empty() ? "cpu" : app_state.pending_run_suite;
            app_state.active_run_suite = cfg.suite;
            cfg.report_dir = kaibench::report::default_report_directory();
            cfg.persist_to_disk = true;

            if (runner.start(cfg, probes, std::move(hooks))) {
                app_state.benchmark_running = true;
                was_running = true;
                last_rendered_step = 0xFFFFFFFFU;
                last_rendered_cancel = false;
            }
        }

        const bool is_running_now = runner.is_running();
        if (was_running && !is_running_now) {
            runner.wait();
            last_report = runner.latest_report();
            was_running = false;
            app_state.benchmark_running = false;
            probes = refresh_probes(vk_probe);
            const auto prog_done = runner.snapshot_progress();
            if (last_report->status == kaibench::bench::RunStatus::Cancelled) {
                app_state.cta_notice = "Cancelled (partial report saved)";
            } else if (!prog_done.last_report_path.empty()) {
                app_state.cta_notice = "Saved: " + prog_done.last_report_path;
            } else {
                app_state.cta_notice = "Benchmark finished";
            }
        }

        if (app_state.should_exit && !is_running_now) {
            break;
        }

        const bool freeze_for_timing = is_running_now && runner.in_timed_slice();

        if (!is_running_now) {
            ++frame_counter;
            if ((frame_counter % kProbeRefreshIntervalFrames) == 0U) {
                probes = refresh_probes(vk_probe);
            }
        }

        kaibench::bench::RunnerProgress prog{};
        bool should_present = false;
        if (fb_open && coord.can_present_ui() && !freeze_for_timing) {
            if (!is_running_now) {
                should_present = true;
            } else {
                prog = runner.snapshot_progress();
                if (prog.completed_steps != last_rendered_step ||
                    prog.cancel_requested != last_rendered_cancel) {
                    last_rendered_step = prog.completed_steps;
                    last_rendered_cancel = prog.cancel_requested;
                    should_present = true;
                }
            }
        }

        if (should_present) {
            u32 stride_bytes = 0;
            void* fb_ptr = framebufferBegin(&fb, &stride_bytes);
            if (fb_ptr != nullptr && stride_bytes >= kFbWidth * sizeof(std::uint32_t)) {
                const auto stride_pixels =
                    static_cast<std::int32_t>(stride_bytes / sizeof(std::uint32_t));
                kaibench::ui::Canvas canvas(static_cast<std::uint32_t*>(fb_ptr),
                                            static_cast<std::int32_t>(kFbWidth),
                                            static_cast<std::int32_t>(kFbHeight),
                                            stride_pixels);
                kaibench::ui::render_app_frame(
                    canvas,
                    app_state,
                    probes,
                    is_running_now ? &prog : nullptr,
                    last_report.has_value() ? &(*last_report) : nullptr);
            }
            framebufferEnd(&fb);
        } else if (is_running_now) {
            // Yield 10 ms instead of spinning at 100% CPU while VSync presentation is paused.
            svcSleepThread(10'000'000ULL);
        }
    }

    runner.request_cancel();
    runner.wait();

    if (vk_probe.instance != VK_NULL_HANDLE) {
        vkDestroyInstance(vk_probe.instance, nullptr);
        vk_probe.instance = VK_NULL_HANDLE;
        coord.shutdown_vulkan();
    }

    if (fb_open) {
        framebufferClose(&fb);
        coord.release_ui_framebuffer();
    }

    if (win != nullptr && coord.needs_vi2_layer_release_before_gpu_reopen()) {
        nwindowReleaseVi2Layer(win);
        coord.release_vi2_layer();
    }

    return 0;
}
