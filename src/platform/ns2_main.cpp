#include "bench/gpu_workloads.hpp"
#include "bench/memory_workloads.hpp"
#include "bench/runner.hpp"
#include "gpu/vulkan_backend.hpp"
#include "gpu/vulkan_probe.hpp"
#include "i18n/strings.hpp"
#include "platform/system_probes.hpp"
#include "report/report_store.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/display_coexistence.hpp"
#include "ui/font.hpp"
#include "ui/renderer.hpp"

#include <switch.h>

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr std::uint32_t kFbWidth = 1280;
constexpr std::uint32_t kFbHeight = 720;
constexpr std::uint32_t kProbeRefreshIntervalFrames = 60U;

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
    const kaibench::gpu::VulkanCapabilityReport& gpu_caps) {
    auto snap = kaibench::platform::collect_system_probes(
        gpu_caps.available,
        gpu_caps.init_result,
        gpu_caps.device_count,
        gpu_caps.device_api_version,
        gpu_caps.driver_version,
        gpu_caps.device_name);
    snap.gpu_capabilities = gpu_caps;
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

    const std::string report_dir = kaibench::report::default_report_directory();
    std::string lifecycle_log;
    auto record_stage = [&](const char* stage, std::int64_t result) {
        lifecycle_log += std::string(stage) + ": " + std::to_string(result) + "\n";
        if (!kaibench::report::write_diagnostic_file_overwrite(report_dir + "/lifecycle.log",
                                                               lifecycle_log)) {
            std::fprintf(stderr, "KaiBench cannot commit lifecycle log\n");
        }
    };
    record_stage("startup", 0);

    // Read-only: the UI follows the console language and never writes system settings. An
    // unreadable language leaves the UI in English.
    Result language_rc = setInitialize();
    if (R_SUCCEEDED(language_rc)) {
        u64 language_code = 0;
        language_rc = setGetLanguageCode(&language_code);
        if (R_SUCCEEDED(language_rc)) {
            kaibench::i18n::set_language(kaibench::i18n::language_from_code(language_code));
        }
        setExit();
    }
    record_stage("language_detect", language_rc);

    try {
        kaibench::ui::init_fonts();
    } catch (const std::exception& error) {
        record_stage((std::string("fonts_failed: ") + error.what()).c_str(), -1);
        return 1;
    }
    record_stage("fonts_loaded", 0);

    // The temporary probe retires its GSV session before the framebuffer opens.
    auto gpu_caps = kaibench::gpu::probe_default_vulkan_capabilities();
    record_stage("capability_probe", gpu_caps.init_result);
    std::shared_ptr<kaibench::gpu::IGpuBackend> gpu_backend;

    kaibench::ui::CoexistenceCoordinator coord;
    kaibench::ui::GpuHandoffController gpu_handoff(
        kaibench::ui::GpuHandoffController::kDefaultCountdownNs,
        kaibench::bench::default_platform_hooks().now_ns);
    NWindow* win = nwindowGetDefault();

    Framebuffer fb{};
    bool fb_open = false;
    auto open_framebuffer = [&]() {
        if (win == nullptr) return false;
        record_stage("framebuffer_create_begin", 0);
        Result rc = framebufferCreate(&fb, win, kFbWidth, kFbHeight, PIXEL_FORMAT_RGBA_8888, 2);
        record_stage("framebuffer_create", rc);
        if (R_SUCCEEDED(rc)) {
            rc = framebufferMakeLinear(&fb);
            record_stage("framebuffer_linear", rc);
        }
        if (R_FAILED(rc)) {
            framebufferClose(&fb);
            return false;
        }
        fb_open = true;
        return true;
    };
    auto release_layer = [&]() {
        const Result rc = nwindowReleaseVi2Layer(win);
        record_stage("release_vi2_layer", rc);
        return R_SUCCEEDED(rc);
    };
    bool gpu_session_active = false;
    auto restore_ui = [&]() {
        const auto status = coord.resume_ui_after_gpu(
            [&]() {
                gpu_handoff.reset();
                gpu_backend.reset();
                record_stage("vulkan_destroyed", 0);
            },
            release_layer,
            open_framebuffer);
        gpu_session_active = false;
        record_stage("ui_restored", static_cast<std::int32_t>(status));
        return status == kaibench::ui::CoexistenceStatus::Ok;
    };
    auto suspend_for_gpu_phase = [&](std::shared_ptr<kaibench::gpu::IGpuBackend>& out_backend) {
        const auto status = coord.suspend_ui_for_gpu(
            [&]() {
                framebufferClose(&fb);
                fb_open = false;
                record_stage("framebuffer_closed", 0);
                return true;
            },
            release_layer,
            [&]() {
                record_stage("vulkan_initialize_begin", 0);
                gpu_backend = kaibench::gpu::probe_and_create_default_gpu_backend(gpu_caps);
                record_stage("vulkan_initialized", gpu_caps.init_result);
                return gpu_caps.init_result;
            });
        if (status == kaibench::ui::CoexistenceStatus::Ok ||
            status == kaibench::ui::CoexistenceStatus::VulkanUnavailable) {
            gpu_session_active = true;
            out_backend = gpu_backend;
            return true;
        }
        record_stage("gpu_handoff_failed", static_cast<std::int32_t>(status));
        return false;
    };
    if (!open_framebuffer() ||
        coord.acquire_ui_framebuffer() != kaibench::ui::CoexistenceStatus::Ok) {
        return 1;
    }

    record_stage("ui_ready", 0);
    kaibench::platform::SystemProbeSnapshot probes = refresh_probes(gpu_caps);
    kaibench::ui::AppState app_state{};
    app_state.thermal_sensor_available = kaibench::bench::is_thermal_sensor_valid(probes);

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
        app_state.thermal_sensor_available = kaibench::bench::is_thermal_sensor_valid(probes);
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

        const auto handoff_act =
            gpu_handoff.step_main_thread(app_state, runner, suspend_for_gpu_phase);
        if (handoff_act == kaibench::ui::GpuHandoffAction::Failed) {
            if (!fb_open && !restore_ui()) break;
            app_state.cta_notice =
                kaibench::i18n::tr(kaibench::i18n::Str::NoticeGpuHandoffFailed);
        }

        if (app_state.pending_cancel_request) {
            app_state.pending_cancel_request = false;
            runner.request_cancel();
        }

        if (app_state.pending_run_request.has_value() && !runner.is_running()) {
            const auto profile = *app_state.pending_run_request;
            app_state.pending_run_request.reset();
            const std::string suite =
                app_state.pending_run_suite.empty() ? "cpu" : app_state.pending_run_suite;
            gpu_handoff.reset();
            app_state.gpu_handoff_notice.reset();
            app_state.pending_gpu_handoff_start_now = false;
            probes = refresh_probes(gpu_caps);

            kaibench::bench::PlatformHooks hooks = kaibench::bench::default_platform_hooks();
            hooks.refresh_probes = [&gpu_caps]() { return refresh_probes(gpu_caps); };
            hooks.prepare_gpu_phase = [&gpu_handoff](const std::atomic<bool>& cancel_flag) {
                return gpu_handoff.wait_for_gpu_phase(cancel_flag);
            };
            hooks.persist_report = [report_dir](const std::string& dir,
                                                const kaibench::bench::BenchmarkReport& rep) {
                const std::string target_dir = dir.empty() ? report_dir : dir;
                const auto wr = kaibench::report::write_report_atomic(target_dir, rep);
                return kaibench::bench::PersistReportResult{wr.ok, wr.final_path, wr.error};
            };

            kaibench::bench::RunConfig cfg{};
            cfg.profile = profile;
            cfg.suite = suite;
            app_state.active_run_suite = cfg.suite;
            cfg.report_dir = kaibench::report::default_report_directory();
            cfg.persist_to_disk = true;

            record_stage("benchmark_start", 0);
            if (runner.start(cfg, probes, std::move(hooks))) {
                app_state.benchmark_running = true;
                was_running = true;
                last_rendered_step = 0xFFFFFFFFU;
                last_rendered_cancel = false;
            } else {
                record_stage("benchmark_start_failed", 0);
                if (gpu_session_active && !restore_ui()) break;
                app_state.cta_notice = kaibench::i18n::tr(kaibench::i18n::Str::NoticeStartFailed);
            }
        }

        if (app_state.pending_clear_history && !runner.is_running()) {
            app_state.pending_clear_history = false;
            const auto cleared = kaibench::report::clear_app_owned_reports(report_dir);
            reload_history(history_entries);
            last_report.reset();
            recent = {};
            if (cleared.ok) {
                app_state.cta_notice = kaibench::i18n::tr_fmt(
                    kaibench::i18n::Str::NoticeCleared, {std::to_string(cleared.removed_count)});
            } else {
                app_state.cta_notice = kaibench::i18n::tr(kaibench::i18n::Str::NoticeClearErrors);
            }
        }

        const bool is_running_now = runner.is_running();
        if (was_running && !is_running_now) {
            runner.wait();
            last_report = std::make_shared<const kaibench::bench::BenchmarkReport>(runner.latest_report());
            record_stage("benchmark_finished", static_cast<std::int32_t>(last_report->status));
            if (gpu_session_active && !restore_ui()) break;
            recent.remember(last_report);
            was_running = false;
            app_state.benchmark_running = false;
            probes = refresh_probes(gpu_caps);
            reload_history(history_entries);
            const auto prog_done = runner.snapshot_progress();
            if (last_report->status == kaibench::bench::RunStatus::Cancelled) {
                app_state.cta_notice = kaibench::i18n::tr(prog_done.last_report_path.empty()
                                                              ? kaibench::i18n::Str::StateCancelled
                                                              : kaibench::i18n::Str::NoticeCancelledPartial);
            } else if (!prog_done.last_report_path.empty()) {
                app_state.cta_notice =
                    kaibench::i18n::tr_fmt(kaibench::i18n::Str::NoticeSaved, {prog_done.last_report_path});
            } else {
                app_state.cta_notice = kaibench::i18n::tr(kaibench::i18n::Str::NoticeFinished);
            }
        }

        if (app_state.should_exit && !is_running_now) {
            break;
        }

        if (!is_running_now) {
            ++frame_counter;
            if ((frame_counter % kProbeRefreshIntervalFrames) == 0U) {
                probes = refresh_probes(gpu_caps);
            }
        }

        kaibench::bench::RunnerProgress prog{};
        bool should_present = false;
        auto presentation = runner.try_lock_presentation();
        if (presentation && fb_open && coord.can_present_ui()) {
            if (!is_running_now || app_state.gpu_handoff_notice.has_value()) {
                prog = runner.snapshot_progress();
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
    gpu_handoff.abort();
    runner.wait();

    gpu_handoff.reset();
    gpu_backend.reset();
    if (gpu_session_active) {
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

    record_stage("exit", 0);
    return 0;
}
