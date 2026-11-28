#include "bench/gpu_workloads.hpp"
#include "bench/memory_workloads.hpp"
#include "bench/runner.hpp"
#include "gpu/vulkan_backend.hpp"
#include "gpu/vulkan_probe.hpp"
#include "platform/system_probes.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/display_coexistence.hpp"
#include "ui/font.hpp"
#include "ui/renderer.hpp"

#include <switch.h>

#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kDefaultFbWidth = 1280U;
constexpr std::uint32_t kDefaultFbHeight = 720U;
constexpr std::uint32_t kNative1080Width = 1920U;
constexpr std::uint32_t kNative1080Height = 1080U;
constexpr std::uint32_t kProbeRefreshIntervalFrames = 60U;

kaibench::platform::DisplayScalingInfo query_display_scaling(std::uint32_t fb_w,
                                                             std::uint32_t fb_h) {
    kaibench::platform::DisplayScalingInfo info{};
    info.framebuffer_width_px = fb_w;
    info.framebuffer_height_px = fb_h;
    s32 dw = 0;
    s32 dh = 0;
    const Result rc = appletGetDefaultDisplayResolution(&dw, &dh);
    if (R_SUCCEEDED(rc) && dw > 0 && dh > 0) {
        info.display_resolution_available = true;
        info.display_width_px = static_cast<std::uint32_t>(dw);
        info.display_height_px = static_cast<std::uint32_t>(dh);
        info.source = "appletGetDefaultDisplayResolution";
        if (fb_w == kNative1080Width && fb_h == kNative1080Height &&
            info.display_width_px == kNative1080Width &&
            info.display_height_px == kNative1080Height) {
            info.mode = kaibench::platform::DisplayScalingMode::Native1080p;
        } else if (fb_w == kDefaultFbWidth && fb_h == kDefaultFbHeight &&
                   info.display_width_px == kDefaultFbWidth &&
                   info.display_height_px == kDefaultFbHeight) {
            info.mode = kaibench::platform::DisplayScalingMode::Native720p;
        } else if (fb_w == kDefaultFbWidth && fb_h == kDefaultFbHeight &&
                   info.display_width_px == kNative1080Width &&
                   info.display_height_px == kNative1080Height) {
            info.mode = kaibench::platform::DisplayScalingMode::Upscaled720pTo1080p;
        } else {
            info.mode = kaibench::platform::DisplayScalingMode::Custom;
        }
    } else {
        info.display_resolution_available = false;
        info.mode = kaibench::platform::DisplayScalingMode::Unknown;
        info.source = "appletGetDefaultDisplayResolution";
    }
    return info;
}

void choose_framebuffer_dimensions(std::uint32_t& out_w, std::uint32_t& out_h) {
    s32 dw = 0;
    s32 dh = 0;
    if (R_SUCCEEDED(appletGetDefaultDisplayResolution(&dw, &dh)) &&
        dw == static_cast<s32>(kNative1080Width) &&
        dh == static_cast<s32>(kNative1080Height)) {
        out_w = kNative1080Width;
        out_h = kNative1080Height;
        return;
    }
    out_w = kDefaultFbWidth;
    out_h = kDefaultFbHeight;
}

kaibench::platform::SystemProbeSnapshot poll_mode_state_fast() {
    kaibench::platform::SystemProbeSnapshot snap{};
    const AppletOperationMode op = appletGetOperationMode();
    if (op == AppletOperationMode_Handheld) {
        snap.operation_mode = kaibench::platform::ProbeValue<kaibench::platform::OperationMode>::ok(
            kaibench::platform::OperationMode::Handheld, "appletGetOperationMode");
    } else if (op == AppletOperationMode_Console) {
        snap.operation_mode = kaibench::platform::ProbeValue<kaibench::platform::OperationMode>::ok(
            kaibench::platform::OperationMode::Docked, "appletGetOperationMode");
    }
    if (R_SUCCEEDED(apmInitialize())) {
        ApmPerformanceMode pm = ApmPerformanceMode_Invalid;
        if (R_SUCCEEDED(apmGetPerformanceMode(&pm))) {
            if (pm == ApmPerformanceMode_Normal) {
                snap.performance_mode = kaibench::platform::ProbeValue<kaibench::platform::PerformanceMode>::ok(
                    kaibench::platform::PerformanceMode::Normal, "apmGetPerformanceMode");
            } else if (pm == ApmPerformanceMode_Boost) {
                snap.performance_mode = kaibench::platform::ProbeValue<kaibench::platform::PerformanceMode>::ok(
                    kaibench::platform::PerformanceMode::Boost, "apmGetPerformanceMode");
            }
            u32 cfg = 0;
            if (R_SUCCEEDED(apmGetPerformanceConfiguration(pm, &cfg))) {
                snap.performance_config = kaibench::platform::ProbeValue<std::uint32_t>::ok(
                    static_cast<std::uint32_t>(cfg), "apmGetPerformanceConfiguration");
            }
        }
        apmExit();
    }
    return snap;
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
    if ((hid_buttons & HidNpadButton_X) != 0ULL) {
        nav |= X;
    }
    if ((hid_buttons & HidNpadButton_Y) != 0ULL) {
        nav |= Y;
    }

    const std::uint32_t stick_mask =
        kaibench::ui::translate_left_stick(left_stick.x, left_stick.y);
    nav |= (stick_mask & ~prev_stick_mask);
    prev_stick_mask = stick_mask;
    return nav;
}

kaibench::platform::SystemProbeSnapshot refresh_probes(
    const kaibench::gpu::VulkanCapabilityReport& gpu_caps,
    std::uint32_t fb_w,
    std::uint32_t fb_h) {
    auto snap = kaibench::platform::collect_system_probes(
        gpu_caps.available,
        gpu_caps.init_result,
        gpu_caps.device_count,
        gpu_caps.device_api_version,
        gpu_caps.driver_version,
        gpu_caps.device_name);
    snap.gpu_capabilities = gpu_caps;
    snap.display_scaling = query_display_scaling(fb_w, fb_h);
    return snap;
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

    // Probe Vulkan capabilities before opening Framebuffer so temporary probe teardown
    // never leaves Vi2Layer/GSV1 in a dirty state before GPU benchmarks open VkDevice.
    kaibench::gpu::VulkanCapabilityReport gpu_caps{};
    auto gpu_backend = kaibench::gpu::probe_and_create_default_gpu_backend(gpu_caps);

    kaibench::ui::CoexistenceCoordinator coord;
    NWindow* win = nwindowGetDefault();

    std::uint32_t fb_width = kDefaultFbWidth;
    std::uint32_t fb_height = kDefaultFbHeight;
    choose_framebuffer_dimensions(fb_width, fb_height);

    Framebuffer fb{};
    bool fb_open = false;
    auto open_ui_framebuffer = [&](std::uint32_t w, std::uint32_t h) -> bool {
        if (win == nullptr) {
            return false;
        }
        if (R_SUCCEEDED(framebufferCreate(&fb, win, w, h, PIXEL_FORMAT_RGBA_8888, 2)) &&
            R_SUCCEEDED(framebufferMakeLinear(&fb))) {
            if (coord.acquire_ui_framebuffer() == kaibench::ui::CoexistenceStatus::Ok) {
                fb_width = w;
                fb_height = h;
                return true;
            }
            framebufferClose(&fb);
        }
        return false;
    };

    fb_open = open_ui_framebuffer(fb_width, fb_height);
    if (!fb_open && (fb_width != kDefaultFbWidth || fb_height != kDefaultFbHeight)) {
        fb_open = open_ui_framebuffer(kDefaultFbWidth, kDefaultFbHeight);
    }
    if (!fb_open) {
        return 1;
    }

    (void)kaibench::ui::init_platform_fonts();

    Event res_change_event{};
    const bool has_res_change_event =
        R_SUCCEEDED(appletGetDefaultDisplayResolutionChangeEvent(&res_change_event));

    coord.begin_vulkan_offscreen(gpu_caps.init_result);
    kaibench::platform::SystemProbeSnapshot probes = refresh_probes(gpu_caps, fb_width, fb_height);
    kaibench::ui::AppState app_state{};

    const std::string report_dir = kaibench::report::default_report_directory();
    auto reload_history = [&](std::vector<kaibench::report::SavedReportEntry>& out_entries) {
        out_entries = kaibench::report::list_saved_reports(report_dir).entries;
        std::vector<std::string> ids;
        ids.reserve(out_entries.size());
        for (const auto& e : out_entries) {
            ids.push_back(e.report.run_id);
        }
        app_state.set_history_run_ids(std::move(ids));
    };

    std::vector<kaibench::report::SavedReportEntry> history_entries;
    reload_history(history_entries);

    kaibench::bench::BenchmarkRunner runner;
    std::shared_ptr<const kaibench::bench::BenchmarkReport> last_report;
    kaibench::ui::RecentSuiteReports recent;
    if (!history_entries.empty()) {
        last_report = std::make_shared<const kaibench::bench::BenchmarkReport>(history_entries.front().report);
    }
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
            probes = refresh_probes(gpu_caps, fb_width, fb_height);

            kaibench::bench::PlatformHooks hooks = kaibench::bench::default_platform_hooks();
            hooks.refresh_probes = [&gpu_caps, &fb_width, &fb_height]() {
                return refresh_probes(gpu_caps, fb_width, fb_height);
            };
            hooks.poll_mode_state = []() { return poll_mode_state_fast(); };
            hooks.gpu_backend = gpu_backend;
            hooks.persist_report = [report_dir](const std::string& dir,
                                                const kaibench::bench::BenchmarkReport& rep) {
                const std::string target_dir = dir.empty() ? report_dir : dir;
                const auto wr = kaibench::report::write_report_atomic(target_dir, rep);
                return kaibench::bench::PersistReportResult{wr.ok, wr.final_path, wr.error};
            };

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

        if (app_state.pending_clear_history && !runner.is_running()) {
            app_state.pending_clear_history = false;
            const auto cleared = kaibench::report::clear_app_owned_reports(report_dir);
            reload_history(history_entries);
            last_report.reset();
            recent = {};
            if (cleared.ok) {
                app_state.cta_notice =
                    "Cleared " + std::to_string(cleared.removed_count) + " KaiBench reports";
            } else {
                app_state.cta_notice = "Clear history completed with errors";
            }
        }

        const bool is_running_now = runner.is_running();
        if (was_running && !is_running_now) {
            runner.wait();
            last_report = std::make_shared<const kaibench::bench::BenchmarkReport>(runner.latest_report());
            recent.remember(last_report);
            was_running = false;
            app_state.benchmark_running = false;
            probes = refresh_probes(gpu_caps, fb_width, fb_height);
            reload_history(history_entries);
            const auto prog_done = runner.snapshot_progress();
            if (prog_done.persist_failed) {
                const std::string err_msg = prog_done.persist_error_reason.empty()
                                                ? "Unknown save error"
                                                : prog_done.persist_error_reason;
                if (last_report->status == kaibench::bench::RunStatus::Cancelled) {
                    app_state.cta_notice = "Cancelled (report save failed: " + err_msg + ")";
                } else {
                    app_state.cta_notice = "Save failed: " + err_msg;
                }
            } else if (last_report->status == kaibench::bench::RunStatus::Cancelled) {
                app_state.cta_notice = prog_done.last_report_path.empty() ? "Cancelled" : "Cancelled (partial report saved)";
            } else if (!prog_done.last_report_path.empty()) {
                app_state.cta_notice = "Saved: " + prog_done.last_report_path;
            } else {
                app_state.cta_notice = "Benchmark finished";
            }
        }

        if (app_state.should_exit && !is_running_now) {
            break;
        }

        if (!is_running_now && has_res_change_event && R_SUCCEEDED(eventWait(&res_change_event, 0))) {
            std::uint32_t new_w = kDefaultFbWidth;
            std::uint32_t new_h = kDefaultFbHeight;
            choose_framebuffer_dimensions(new_w, new_h);
            if ((new_w != fb_width || new_h != fb_height) && fb_open) {
                framebufferClose(&fb);
                coord.release_ui_framebuffer();
                fb_open = open_ui_framebuffer(new_w, new_h);
                if (!fb_open && (new_w != kDefaultFbWidth || new_h != kDefaultFbHeight)) {
                    fb_open = open_ui_framebuffer(kDefaultFbWidth, kDefaultFbHeight);
                }
            }
            probes = refresh_probes(gpu_caps, fb_width, fb_height);
        }

        if (!is_running_now) {
            ++frame_counter;
            if ((frame_counter % kProbeRefreshIntervalFrames) == 0U) {
                probes = refresh_probes(gpu_caps, fb_width, fb_height);
            }
        }

        kaibench::bench::RunnerProgress prog{};
        bool should_present = false;
        auto presentation = runner.try_lock_presentation();
        if (presentation && fb_open && coord.can_present_ui()) {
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
            if (fb_ptr != nullptr && stride_bytes >= fb_width * sizeof(std::uint32_t)) {
                const auto stride_pixels =
                    static_cast<std::int32_t>(stride_bytes / sizeof(std::uint32_t));
                kaibench::ui::Canvas canvas(static_cast<std::uint32_t*>(fb_ptr),
                                            static_cast<std::int32_t>(fb_width),
                                            static_cast<std::int32_t>(fb_height),
                                            stride_pixels);
                if (probes.display_scaling.display_resolution_available) {
                    canvas.set_display_dimensions_px(
                        static_cast<std::int32_t>(probes.display_scaling.display_width_px),
                        static_cast<std::int32_t>(probes.display_scaling.display_height_px));
                }
                kaibench::ui::render_app_frame(
                    canvas,
                    app_state,
                    probes,
                    is_running_now ? &prog : nullptr,
                    last_report.get(),
                    &history_entries,
                    &recent);
            }
            framebufferEnd(&fb);
        } else if (is_running_now) {
            if (presentation) presentation.unlock();
            // Yield 10 ms instead of spinning at 100% CPU while VSync presentation is paused.
            svcSleepThread(10'000'000ULL);
        }
    }

    runner.request_cancel();
    runner.wait();

    if (has_res_change_event) {
        eventClose(&res_change_event);
    }
    kaibench::ui::shutdown_platform_fonts();

    gpu_backend.reset();
    if (gpu_caps.available) {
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
