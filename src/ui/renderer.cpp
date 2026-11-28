#include "ui/renderer.hpp"
#include "ui/font.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace kaibench::ui {

namespace {

constexpr std::size_t kMaxVisibleInfoRows = 8U;
constexpr std::size_t kMaxVisibleCpuRows = 6U;
constexpr std::size_t kMaxVisibleMemoryRows = 4U;
constexpr std::size_t kMaxVisibleHistoryRows = 6U;
constexpr std::size_t kMaxVisibleCompareRows = 7U;
constexpr std::int32_t kContentX = 175;
constexpr std::int32_t kContentW = 443;

std::string format_memory_pair(const platform::ProbeValue<std::uint64_t>& used,
                               const platform::ProbeValue<std::uint64_t>& total) {
    if (used.ok() && total.ok()) {
        return platform::format_bytes_mib(*used.value) + " / " +
               platform::format_bytes_mib(*total.value);
    }
    if (total.ok()) {
        return "used " + platform::format_probe_result(used) + " / " +
               platform::format_bytes_mib(*total.value);
    }
    return platform::format_probe_result(total);
}

std::string format_vulkan_summary(const platform::SystemProbeSnapshot& snap) {
    if (!snap.vulkan_available) {
        return "Unavailable (VkResult=" + std::to_string(snap.vk_init_result) + ")";
    }
    std::string s = snap.vk_device_name.empty() ? "OunceVK active" : snap.vk_device_name;
    char ver[32];
    std::snprintf(ver,
                  sizeof(ver),
                  " (VK %u.%u.%u, %u dev)",
                  (snap.vk_api_version >> 22U) & 0x7FU,
                  (snap.vk_api_version >> 12U) & 0x3FFU,
                  snap.vk_api_version & 0xFFFU,
                  snap.vk_device_count);
    s += ver;
    return s;
}

using platform::format_double_2;

std::string format_double_1(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return std::string(buf);
}

bool is_active_runner_state(bench::RunnerState st) noexcept {
    return st == bench::RunnerState::Preflight || st == bench::RunnerState::Warmup ||
           st == bench::RunnerState::Measure || st == bench::RunnerState::Validate ||
           st == bench::RunnerState::Persist;
}

struct OverviewCardDisplay {
    std::string main_text{};
    std::string sub_text{};
    bool measured{false};
};

OverviewCardDisplay derive_cpu_card(const bench::BenchmarkReport* report, bool multi_core) {
    if (report == nullptr) {
        return OverviewCardDisplay{"\xE2\x80\x94", "Not tested", false};
    }

    std::size_t completed_count = 0U;
    std::size_t skipped_mem_count = 0U;
    std::size_t unsupported_count = 0U;
    std::size_t matching_total = 0U;
    for (const auto& r : report->results) {
        if (r.suite != "cpu") {
            continue;
        }
        const bool is_mc = (r.thread_count > 1U) || (r.workload_mode == "max_permitted_cores");
        if (is_mc != multi_core) {
            continue;
        }
        ++matching_total;
        if (r.status == bench::SubtestStatus::Completed && r.metrics.median_value.has_value()) {
            ++completed_count;
        } else if (r.status == bench::SubtestStatus::SkippedInsufficientMemory) {
            ++skipped_mem_count;
        } else if (r.status == bench::SubtestStatus::Unsupported) {
            ++unsupported_count;
        }
    }

    if (completed_count == 0U) {
        if (report->status == bench::RunStatus::Cancelled) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Cancelled", false};
        }
        if (skipped_mem_count > 0U && skipped_mem_count == matching_total) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Skipped (Low Mem)", false};
        }
        if (unsupported_count > 0U && unsupported_count == matching_total) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Unavailable", false};
        }
        if (matching_total > 0U) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Unavailable / Failed", false};
        }
        return OverviewCardDisplay{"\xE2\x80\x94", "Not tested", false};
    }

    const bool full = (report->status != bench::RunStatus::Cancelled) &&
                      (completed_count == matching_total);
    return OverviewCardDisplay{
        full ? "Measured" : "Partial",
        "Score pending \xC2\xB7 CPU",
        true,
    };
}

OverviewCardDisplay derive_gpu_card(const bench::BenchmarkReport* report,
                                    const platform::SystemProbeSnapshot& snap) {
    if (report == nullptr) {
        return OverviewCardDisplay{
            "\xE2\x80\x94",
            snap.vulkan_available ? "Not tested" : "Unavailable",
            false,
        };
    }

    std::size_t completed_count = 0U;
    std::size_t skipped_mem_count = 0U;
    std::size_t unsupported_count = 0U;
    std::size_t matching_total = 0U;
    std::string gfx_res;
    for (const auto& r : report->results) {
        if (r.suite != "gpu") {
            continue;
        }
        ++matching_total;
        if (r.status == bench::SubtestStatus::Completed && r.metrics.median_value.has_value()) {
            ++completed_count;
            if (gfx_res.empty() && r.resolution.has_value()) {
                gfx_res = *r.resolution;
            }
        } else if (r.status == bench::SubtestStatus::SkippedInsufficientMemory) {
            ++skipped_mem_count;
        } else if (r.status == bench::SubtestStatus::Unsupported) {
            ++unsupported_count;
        }
    }

    if (matching_total == 0U) {
        return OverviewCardDisplay{
            "\xE2\x80\x94",
            snap.vulkan_available ? "Not tested" : "Unavailable",
            false,
        };
    }
    if (completed_count == 0U) {
        if (report->status == bench::RunStatus::Cancelled) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Cancelled", false};
        }
        if (skipped_mem_count > 0U && skipped_mem_count == matching_total) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Skipped (Low Mem)", false};
        }
        if (unsupported_count > 0U) {
            return OverviewCardDisplay{"\xE2\x80\x94", "Unavailable", false};
        }
        return OverviewCardDisplay{"\xE2\x80\x94", "Unavailable / Failed", false};
    }

    const bool full = (report->status != bench::RunStatus::Cancelled) &&
                      (completed_count == matching_total);
    std::string sub = "Score pending \xC2\xB7 ";
    if (gfx_res == "1920x1080") {
        sub += "1080p";
    } else if (gfx_res == "1280x720") {
        sub += "720p";
    } else {
        sub += "GPU";
    }
    return OverviewCardDisplay{
        full ? "Measured" : "Partial",
        sub,
        true,
    };
}

template <typename Snap>
concept HasDisplayScaling = requires(const Snap& s) {
    s.display_scaling.display_width_px;
    s.display_scaling.display_height_px;
    s.display_scaling.framebuffer_width_px;
    s.display_scaling.framebuffer_height_px;
    s.display_scaling.display_resolution_available;
    s.display_scaling.mode;
};

template <typename Prog>
concept HasPersistFailure = requires(const Prog& p) {
    p.persist_failed;
    p.persist_error_reason;
};

template <typename Snap>
std::string format_display_scaling_row(const Canvas& canvas,
                                       const Snap& snap,
                                       bool& out_is_ok,
                                       bool& out_is_warn) {
    out_is_ok = false;
    out_is_warn = false;
    if constexpr (HasDisplayScaling<Snap>) {
        const auto& ds = snap.display_scaling;
        if (ds.framebuffer_width_px > 0U && ds.framebuffer_height_px > 0U) {
            if (ds.display_resolution_available &&
                ds.framebuffer_width_px == 1280U && ds.framebuffer_height_px == 720U &&
                ds.display_width_px == 1920U && ds.display_height_px == 1080U) {
                out_is_warn = true;
                return "720p upscaled (1280x720 FB -> 1920x1080 Disp)";
            }
            if (ds.display_resolution_available &&
                ds.framebuffer_width_px == 1920U && ds.framebuffer_height_px == 1080U &&
                ds.display_width_px == 1920U && ds.display_height_px == 1080U) {
                out_is_ok = true;
                return "Native 1080p (3x) \xC2\xB7 1920x1080 FB / 1920x1080 Disp";
            }
            if (ds.display_resolution_available &&
                ds.framebuffer_width_px == 1280U && ds.framebuffer_height_px == 720U &&
                ds.display_width_px == 1280U && ds.display_height_px == 720U) {
                out_is_ok = true;
                return "Native 720p (2x) \xC2\xB7 1280x720 FB / 1280x720 Disp";
            }
        }
    }
    const auto kind = canvas.scaling_kind();
    if (kind == FramebufferScalingKind::Upscaled720pTo1080p) {
        out_is_warn = true;
    } else if (kind == FramebufferScalingKind::Native1080p ||
               (kind == FramebufferScalingKind::Native720p && canvas.display_width_px() > 0)) {
        out_is_ok = true;
    }
    return canvas.scaling_label();
}

template <typename Snap>
std::string overview_scaling_suffix(const Canvas& canvas,
                                    const Snap& snap) {
    if constexpr (HasDisplayScaling<Snap>) {
        const auto& ds = snap.display_scaling;
        if (ds.display_resolution_available) {
            if (ds.framebuffer_width_px == 1280U && ds.framebuffer_height_px == 720U &&
                ds.display_width_px == 1920U && ds.display_height_px == 1080U) {
                return " \xC2\xB7 720p upscaled";
            }
            if (ds.framebuffer_width_px == 1920U && ds.framebuffer_height_px == 1080U &&
                ds.display_width_px == 1920U && ds.display_height_px == 1080U) {
                return " \xC2\xB7 Native 1080p";
            }
            return {};
        }
    }
    const auto kind = canvas.scaling_kind();
    if (kind == FramebufferScalingKind::Upscaled720pTo1080p) {
        return " \xC2\xB7 720p upscaled";
    }
    if (kind == FramebufferScalingKind::Native1080p) {
        return " \xC2\xB7 Native 1080p";
    }
    return {};
}

struct FooterToken {
    bool is_badge{false};
    std::string text{};
};

std::vector<FooterToken> parse_footer_tokens(const std::string& hints) {
    std::vector<FooterToken> tokens;
    std::size_t i = 0;
    std::string text_buf;
    auto flush_text = [&]() {
        if (!text_buf.empty()) {
            tokens.push_back(FooterToken{false, text_buf});
            text_buf.clear();
        }
    };
    while (i < hints.size()) {
        if (i + 2U < hints.size() && hints[i] == '(' && hints[i + 2U] == ')') {
            const char key = hints[i + 1U];
            if (key == 'A' || key == 'B' || key == 'X' || key == 'Y' || key == '+') {
                flush_text();
                tokens.push_back(FooterToken{true, std::string(1, key)});
                i += 3U;
                continue;
            }
        }
        text_buf.push_back(hints[i]);
        ++i;
    }
    flush_text();
    return tokens;
}

void draw_footer_hints(Canvas& canvas, const std::string& hints, Color color) {
    const auto tokens = parse_footer_tokens(hints);
    constexpr std::int32_t kBadgeDiameter = 11;
    constexpr std::int32_t kBadgeGap = 2;

    std::int32_t total_w = 0;
    for (const auto& tok : tokens) {
        if (tok.is_badge) {
            total_w += kBadgeDiameter + kBadgeGap;
        } else {
            total_w += measure_text_width(canvas, tok.text, 10, false);
        }
    }

    std::int32_t x = std::max<std::int32_t>(160, 618 - total_w);
    for (const auto& tok : tokens) {
        if (tok.is_badge) {
            const std::int32_t cx = x + 5;
            const std::int32_t cy = 341;
            canvas.draw_logical_circle(cx, cy, 5, color);
            draw_text_centered(canvas, x, 337, kBadgeDiameter, tok.text, 8, color, false);
            x += kBadgeDiameter + kBadgeGap;
        } else {
            draw_text(canvas, x, 336, tok.text, 10, color, false);
            x += measure_text_width(canvas, tok.text, 10, false);
        }
    }
}

void draw_shell(Canvas& canvas,
                const AppState& state,
                const platform::SystemProbeSnapshot& snap) {
    using namespace palette;

    canvas.clear(kCanvasBg);

    // Header bar (48 logical units)
    canvas.fill_logical_rect(0, 0, 640, 48, kHeaderBg);
    canvas.fill_logical_rect(0, 48, 640, 1, kDivider);
    draw_text(canvas, 22, 15, "KaiBench", 19, kTextPrimary, true);

    const std::string header_right =
        std::string("v0.1 \xC2\xB7 ") +
        (snap.launch_context.kind == platform::LaunchContextKind::Ns1Compat ? "Switch 2 (Compat)"
                                                                           : "Switch 2");
    draw_text_right(canvas, 618, 19, header_right, 10, kTextSecondary, false);

    // Sidebar navigation
    for (std::size_t i = 0; i < kSidebarItemCount; ++i) {
        const auto page = static_cast<PageId>(i);
        const std::int32_t row_y = 60 + static_cast<std::int32_t>(i) * 28;
        const bool is_active = (state.active_page == page);
        const bool is_focused =
            (!state.benchmark_running && state.focus_zone == FocusZone::Sidebar &&
             state.focused_nav_index == i);

        if (is_active) {
            canvas.fill_logical_rounded_rect(15, row_y, 129, 27, 5, kNavSelected);
        }
        if (is_focused) {
            canvas.draw_logical_rounded_border(15, row_y, 129, 27, 5, kNavFocusBorder);
        }
        draw_text(canvas,
                  28,
                  row_y + 8,
                  page_label(page),
                  11,
                  is_active ? kTextPrimary : kTextSecondary,
                  is_active);
    }

    // Sidebar vertical divider
    canvas.fill_logical_rect(157, 61, 1, 256, kDivider);

    // Footer
    canvas.fill_logical_rect(0, 323, 640, 1, kDivider);
    draw_text(canvas, 23, 336, "Local results only", 10, kTextSecondary, false);

    const std::string hints = footer_hints(state);
    draw_footer_hints(canvas, hints, kFooterHint);
}

void draw_info_rows(Canvas& canvas,
                    std::int32_t start_y,
                    const std::vector<InfoRow>& rows,
                    std::size_t scroll_offset,
                    std::size_t max_visible) {
    using namespace palette;

    if (scroll_offset >= rows.size()) {
        return;
    }
    const std::size_t count = std::min(max_visible, rows.size() - scroll_offset);
    for (std::size_t i = 0; i < count; ++i) {
        const InfoRow& row = rows[scroll_offset + i];
        const std::int32_t y = start_y + static_cast<std::int32_t>(i) * 24;
        canvas.fill_logical_rounded_rect(kContentX, y, kContentW, 21, 4, kCardBg);
        canvas.draw_logical_rounded_border(kContentX, y, kContentW, 21, 4, kCardBorder);
        draw_text_clipped(canvas, kContentX + 10, y + 6, 148, row.label, 9, kTextSecondary, false);

        const Color val_color = row.is_warning
                                    ? kContextDotWarn
                                    : (row.is_ok ? kContextDotGreen : kTextPrimary);
        draw_text_clipped(canvas, kContentX + 164, y + 6, 269, row.value, 9, val_color, false);
    }
}

void draw_progress_view(Canvas& canvas,
                        AppState& state,
                        const bench::RunnerProgress& prog) {
    using namespace palette;
    state.max_content_scroll = 0U;

    const char* progress_heading = "Running CPU Benchmark";
    if (state.active_run_suite == "memory") {
        progress_heading = "Running Memory Benchmark";
    } else if (state.active_run_suite == "gpu") {
        progress_heading = "Running GPU Benchmark";
    } else if (state.active_run_suite == "full") {
        progress_heading = "Running Full Benchmark";
    }
    draw_text(canvas, kContentX, 64, progress_heading, 18, kTextPrimary, true);
    const std::string subtitle =
        std::string(prog.profile == bench::RunProfile::Quick ? "Quick profile" : "Standard profile") +
        " \xC2\xB7 Redraw & telemetry frozen during timed slices";
    draw_text_clipped(canvas, kContentX, 89, kContentW, subtitle, 10, kTextSecondary, false);

    // Phase & active workload strip
    canvas.fill_logical_rounded_rect(kContentX, 112, kContentW, 34, 5, kContextStrip);
    const Color dot = prog.cancel_requested ? kContextDotWarn : kContextDotGreen;
    canvas.fill_logical_circle(188, 129, 4, dot);
    const std::string phase_line =
        std::string(bench::runner_state_label(prog.state)) + ": " +
        (prog.current_test_name.empty() ? prog.status_detail : prog.current_test_name);
    draw_text_clipped(canvas, 201, 124, kContentW - 36, phase_line, 11, kContextText, false);

    // Restrained progress card
    canvas.fill_logical_rounded_rect(kContentX, 158, kContentW, 76, 6, kCardBg);
    canvas.draw_logical_rounded_border(kContentX, 158, kContentW, 76, 6, kCardBorder);

    const std::uint32_t pct =
        (prog.total_steps > 0U)
            ? std::min<std::uint32_t>(100U, (prog.completed_steps * 100U) / prog.total_steps)
            : 0U;

    char step_buf[96];
    std::snprintf(step_buf,
                  sizeof(step_buf),
                  "Step %u / %u (%u%%)  \xC2\xB7  %s",
                  prog.completed_steps,
                  prog.total_steps,
                  pct,
                  prog.status_detail.c_str());
    draw_text_clipped(canvas, kContentX + 12, 170, kContentW - 24, step_buf, 10, kTextSecondary, false);

    // Progress bar track + fill
    constexpr std::int32_t kBarX = kContentX + 12;
    constexpr std::int32_t kBarW = kContentW - 24;
    constexpr std::int32_t kBarY = 194;
    constexpr std::int32_t kBarH = 12;
    canvas.fill_logical_rounded_rect(kBarX, kBarY, kBarW, kBarH, 4, kContextStrip);
    const std::int32_t fill_w =
        static_cast<std::int32_t>((static_cast<std::int64_t>(kBarW) * pct) / 100);
    if (fill_w > 0) {
        canvas.fill_logical_rounded_rect(
            kBarX, kBarY, std::max<std::int32_t>(6, fill_w), kBarH, 4, dot);
    }

    draw_text_clipped(canvas,
                      kContentX + 12,
                      214,
                      kContentW - 24,
                      prog.cancel_requested
                          ? "Cancel requested \xE2\x80\x94 finishing current slice and saving partial JSON..."
                          : "Bounded slices (<= 500 ms) for responsive cancellation",
                      9,
                      kTextMuted,
                      false);

    // Restrained Cancel CTA
    canvas.draw_logical_rounded_border(
        kContentX - 2, 244, kContentW + 4, 43, 7, kCtaFocusOutline);
    canvas.fill_logical_rounded_rect(kContentX, 246, kContentW, 39, 6, kCardBg);
    draw_text_centered(canvas,
                       kContentX,
                       259,
                       kContentW,
                       prog.cancel_requested ? "Cancelling..." : "(B) Cancel Benchmark",
                       13,
                       prog.cancel_requested ? kContextDotWarn : kTextPrimary,
                       true);
}

const bench::BenchmarkReport* report_for_suite(
    std::string_view suite, const bench::BenchmarkReport* latest, const bench::BenchmarkReport* recent,
    const std::vector<report::SavedReportEntry>* history) {
    const auto applies = [&](const bench::BenchmarkReport& report) {
        return report.suite == suite || report.suite == "full" ||
               std::any_of(report.results.begin(), report.results.end(),
                           [&](const bench::WorkloadResult& row) { return row.suite == suite; });
    };
    if (latest && applies(*latest)) return latest;
    if (recent) return recent;
    if (history) {
        for (const auto& entry : *history) {
            if (applies(entry.report)) return &entry.report;
        }
    }
    return nullptr;
}

void draw_overview_page(Canvas& canvas,
                        AppState& state,
                        const platform::SystemProbeSnapshot& snap,
                        const bench::BenchmarkReport* latest_report,
                        const bench::BenchmarkReport* cpu_report,
                        const bench::BenchmarkReport* gpu_report) {
    using namespace palette;
    state.max_content_scroll = 0U;

    draw_text(canvas, kContentX, 64, "System overview", 18, kTextPrimary, true);

    const std::string mode_str =
        snap.operation_mode.ok()
            ? platform::operation_mode_label(*snap.operation_mode.value)
            : "Mode unavailable";
    const std::string subtitle =
        std::string("Nintendo Switch 2 \xC2\xB7 ") + mode_str + overview_scaling_suffix(canvas, snap);
    draw_text_clipped(canvas, kContentX, 89, kContentW, subtitle, 10, kTextSecondary, false);

    // Launch-context strip
    canvas.fill_logical_rounded_rect(kContentX, 112, kContentW, 34, 5, kContextStrip);
    if (state.focus_zone == FocusZone::Content &&
        state.overview_focus == OverviewFocusItem::ContextStrip) {
        canvas.draw_logical_rounded_border(kContentX, 112, kContentW, 34, 5, kNavFocusBorder);
    }
    const bool known_context =
        (snap.launch_context.kind != platform::LaunchContextKind::Unknown);
    const Color dot_color = known_context ? kContextDotGreen : kContextDotWarn;
    canvas.fill_logical_circle(188, 129, 4, dot_color);
    draw_text_clipped(canvas,
                      201,
                      124,
                      kContentW - 36,
                      platform::launch_context_label(snap.launch_context.kind),
                      11,
                      kContextText,
                      false);

    // Three summary cards (Single-Core, Multi-Core, GPU Vulkan)
    const std::array<const char*, 3> kCardTitles = {
        "Single-Core",
        "Multi-Core",
        "GPU Vulkan",
    };
    const std::array<OverviewCardDisplay, 3> cards = {
        derive_cpu_card(cpu_report, /*multi_core=*/false),
        derive_cpu_card(cpu_report, /*multi_core=*/true),
        derive_gpu_card(gpu_report, snap),
    };
    for (std::size_t i = 0; i < kCardTitles.size(); ++i) {
        const std::int32_t card_x = kContentX + static_cast<std::int32_t>(i) * 151;
        canvas.fill_logical_rounded_rect(card_x, 158, 141, 76, 6, kCardBg);
        canvas.draw_logical_rounded_border(card_x, 158, 141, 76, 6, kCardBorder);
        draw_text(canvas, card_x + 12, 168, kCardTitles[i], 10, kTextSecondary, false);
        if (cards[i].measured) {
            draw_text_clipped(
                canvas, card_x + 12, 190, 118, cards[i].main_text, 15, kContextDotGreen, true);
        } else {
            draw_text(canvas, card_x + 12, 187, cards[i].main_text, 24, kTextPrimary, true);
        }
        draw_text_clipped(canvas, card_x + 12, 214, 118, cards[i].sub_text, 9, kTextMuted, false);
    }

    // Primary Run Full Benchmark CTA
    if (state.focus_zone == FocusZone::Content &&
        state.overview_focus == OverviewFocusItem::BenchmarkCta) {
        canvas.draw_logical_rounded_border(
            kContentX - 2, 244, kContentW + 4, 43, 7, kCtaFocusOutline);
    }
    canvas.fill_logical_rounded_rect(kContentX, 246, kContentW, 39, 6, kCtaBg);
    draw_text_centered(canvas, kContentX, 259, kContentW, "Run Full Benchmark", 13, kCtaText, true);

    if (!state.cta_notice.empty()) {
        draw_text_clipped(
            canvas, kContentX, 297, kContentW, state.cta_notice, 10, kContextDotWarn, false);
    } else {
        std::string prof_line =
            std::string(state.overview_profile == bench::RunProfile::Quick ? "Quick profile"
                                                                         : "Standard profile") +
            " \xC2\xB7 CPU / GPU / Memory \xC2\xB7 (X) Switch";
        if (latest_report != nullptr) {
            prof_line += " \xC2\xB7 Last: ";
            prof_line += bench::run_status_id(latest_report->status);
        }
        draw_text_clipped(canvas, kContentX, 297, kContentW, prof_line, 10, kTextTertiary, false);
    }
}

void draw_suite_profile_buttons(Canvas& canvas, bool quick_focused, bool std_focused) {
    using namespace palette;

    canvas.fill_logical_rounded_rect(175, 112, 216, 34, 5, quick_focused ? kCtaBg : kContextStrip);
    canvas.draw_logical_rounded_border(
        175, 112, 216, 34, 5, quick_focused ? kCtaFocusOutline : kCardBorder);
    draw_text_centered(canvas,
                       175,
                       123,
                       216,
                       "Run Quick (1w / 3s)",
                       11,
                       quick_focused ? kCtaText : kTextPrimary,
                       true);

    canvas.fill_logical_rounded_rect(401, 112, 217, 34, 5, std_focused ? kCtaBg : kContextStrip);
    canvas.draw_logical_rounded_border(
        401, 112, 217, 34, 5, std_focused ? kCtaFocusOutline : kCardBorder);
    draw_text_centered(canvas,
                       401,
                       123,
                       217,
                       "Run Standard (2w / 5s)",
                       11,
                       std_focused ? kCtaText : kTextPrimary,
                       true);
}

std::string format_short_ws_label(std::uint64_t bytes) {
    char buf[16];
    if (bytes >= 1024ULL * 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%lluM",
                      static_cast<unsigned long long>(bytes / (1024ULL * 1024ULL)));
    } else if (bytes >= 1024ULL) {
        std::snprintf(buf, sizeof(buf), "%lluK",
                      static_cast<unsigned long long>(bytes / 1024ULL));
    } else {
        std::snprintf(buf, sizeof(buf), "%lluB", static_cast<unsigned long long>(bytes));
    }
    return std::string(buf);
}

void draw_memory_latency_chart(Canvas& canvas, const bench::BenchmarkReport* latest_report) {
    using namespace palette;

    constexpr std::int32_t kChartX = kContentX;
    constexpr std::int32_t kChartY = 152;
    constexpr std::int32_t kChartW = kContentW;
    constexpr std::int32_t kChartH = 64;
    constexpr std::int32_t kBaselineY = 200;
    constexpr std::int32_t kMaxBarH = 24;

    canvas.fill_logical_rounded_rect(kChartX, kChartY, kChartW, kChartH, 5, kCardBg);
    canvas.draw_logical_rounded_border(kChartX, kChartY, kChartW, kChartH, 5, kCardBorder);
    draw_text(canvas, kChartX + 10, kChartY + 6, "Working-Set Latency (ns)", 9, kTextSecondary, false);

    std::vector<const bench::WorkloadResult*> pts;
    if (latest_report != nullptr) {
        for (const auto& r : latest_report->results) {
            if (r.suite == "memory" && r.memory_meta.has_value() &&
                r.memory_meta->access_pattern == "dependent_random_chase") {
                pts.push_back(&r);
            }
        }
    }

    if (pts.empty()) {
        draw_text_centered(canvas,
                           kChartX + 10,
                           kChartY + 30,
                           kChartW - 20,
                           "Not tested \xE2\x80\x94 Run Quick or Standard to plot L1/L2/DRAM curve",
                           9,
                           kTextMuted,
                           false);
        return;
    }

    if (!latest_report->inferences.empty()) {
        draw_text_clipped(canvas,
                          kChartX + 148,
                          kChartY + 6,
                          kChartW - 158,
                          latest_report->inferences[0].summary,
                          8,
                          kContextDotGreen,
                          false);
    }

    double max_lat = 1.0;
    for (const auto* r : pts) {
        if (r->status == bench::SubtestStatus::Completed && r->metrics.median_value.has_value()) {
            max_lat = std::max(max_lat, *r->metrics.median_value);
        }
    }
    const double denom = std::log1p(max_lat);

    canvas.fill_logical_rect(kChartX + 10, kBaselineY, kChartW - 20, 1, kDivider);

    const std::int32_t plot_x0 = kChartX + 12;
    const std::int32_t plot_w = kChartW - 24;
    const std::int32_t n = static_cast<std::int32_t>(pts.size());
    const std::int32_t slot_w = std::max<std::int32_t>(1, plot_w / n);
    const std::int32_t bar_w = std::clamp(slot_w - 6, 6, 30);

    for (std::int32_t i = 0; i < n; ++i) {
        const auto* r = pts[static_cast<std::size_t>(i)];
        const std::int32_t slot_x = plot_x0 + i * slot_w;
        const std::int32_t bar_x = slot_x + (slot_w - bar_w) / 2;
        const std::string ws_lbl = format_short_ws_label(r->memory_meta->working_set_bytes);
        draw_text_centered(canvas, slot_x, kBaselineY + 3, slot_w, ws_lbl, 8, kTextMuted, false);

        if (r->status == bench::SubtestStatus::Completed && r->metrics.median_value.has_value()) {
            const double v = std::max(0.0, *r->metrics.median_value);
            const double ratio = (denom > 0.0) ? (std::log1p(v) / denom) : 0.0;
            const std::int32_t bar_h =
                std::clamp(static_cast<std::int32_t>(std::lround(ratio * kMaxBarH)), 3, kMaxBarH);
            canvas.fill_logical_rounded_rect(
                bar_x, kBaselineY - bar_h, bar_w, bar_h, 2, kContextDotGreen);
            if (slot_w >= 26) {
                char val_buf[16];
                if (v >= 10.0) {
                    std::snprintf(val_buf, sizeof(val_buf), "%.0f", v);
                } else {
                    std::snprintf(val_buf, sizeof(val_buf), "%.1f", v);
                }
                draw_text_centered(
                    canvas, slot_x, kBaselineY - bar_h - 9, slot_w, val_buf, 8, kTextPrimary, false);
            }
        } else if (r->status == bench::SubtestStatus::SkippedInsufficientMemory) {
            canvas.fill_logical_rounded_rect(bar_x, kBaselineY - 5, bar_w, 5, 1, kContextDotWarn);
            if (slot_w >= 26) {
                draw_text_centered(
                    canvas, slot_x, kBaselineY - 14, slot_w, "SKIP", 7, kContextDotWarn, false);
            }
        } else {
            canvas.fill_logical_rounded_rect(bar_x, kBaselineY - 3, bar_w, 3, 1, kTextMuted);
        }
    }
}

void draw_cpu_page(Canvas& canvas,
                   AppState& state,
                   const platform::SystemProbeSnapshot& snap,
                   const bench::BenchmarkReport* latest_report) {
    using namespace palette;

    const std::vector<InfoRow> rows = build_cpu_result_rows(snap, latest_report);
    state.max_content_scroll =
        rows.size() > kMaxVisibleCpuRows ? (rows.size() - kMaxVisibleCpuRows) : 0U;
    state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

    draw_text(canvas, kContentX, 64, "CPU Benchmark", 18, kTextPrimary, true);
    draw_text_clipped(canvas,
                      kContentX,
                      89,
                      kContentW,
                      "Single-core pinned & multi-core scaling · Canonical units",
                      10,
                      kTextSecondary,
                      false);

    const bool quick_focused =
        (state.focus_zone == FocusZone::Content && state.cpu_focus == CpuFocusItem::RunQuick);
    const bool std_focused =
        (state.focus_zone == FocusZone::Content && state.cpu_focus == CpuFocusItem::RunStandard);
    draw_suite_profile_buttons(canvas, quick_focused, std_focused);

    draw_info_rows(canvas, 158, rows, state.content_scroll, kMaxVisibleCpuRows);
}

void draw_memory_page(Canvas& canvas,
                      AppState& state,
                      const platform::SystemProbeSnapshot& snap,
                      const bench::BenchmarkReport* latest_report) {
    using namespace palette;

    const std::vector<InfoRow> rows = build_memory_result_rows(snap, latest_report);
    state.max_content_scroll =
        rows.size() > kMaxVisibleMemoryRows ? (rows.size() - kMaxVisibleMemoryRows) : 0U;
    state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

    draw_text(canvas, kContentX, 64, "Memory Benchmark", 18, kTextPrimary, true);
    draw_text_clipped(canvas,
                      kContentX,
                      89,
                      kContentW,
                      "Sequential bandwidth & pointer-chase latency \xC2\xB7 Preflight guarded",
                      10,
                      kTextSecondary,
                      false);

    const bool quick_focused =
        (state.focus_zone == FocusZone::Content && state.memory_focus == MemoryFocusItem::RunQuick);
    const bool std_focused =
        (state.focus_zone == FocusZone::Content && state.memory_focus == MemoryFocusItem::RunStandard);
    draw_suite_profile_buttons(canvas, quick_focused, std_focused);

    draw_memory_latency_chart(canvas, latest_report);
    draw_info_rows(canvas, 222, rows, state.content_scroll, kMaxVisibleMemoryRows);
}

void draw_gpu_page(Canvas& canvas,
                   AppState& state,
                   const platform::SystemProbeSnapshot& snap,
                   const bench::BenchmarkReport* latest_report) {
    using namespace palette;

    const std::vector<InfoRow> rows = build_gpu_result_rows(snap, latest_report);
    state.max_content_scroll =
        rows.size() > kMaxVisibleCpuRows ? (rows.size() - kMaxVisibleCpuRows) : 0U;
    state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

    draw_text(canvas, kContentX, 64, "GPU Vulkan", 18, kTextPrimary, true);
    std::string timing_badge = "[unavailable]";
    if (snap.vulkan_available) {
        if (snap.gpu_capabilities.has_value()) {
            timing_badge = "[" + snap.gpu_capabilities->recommended_timing_method + "]";
        } else {
            timing_badge = "[wall_clock_fence]";
        }
    }
    const std::string subtitle =
        "Offscreen graphics & compute \xC2\xB7 Compute timing: " + timing_badge;
    draw_text_clipped(canvas, kContentX, 89, kContentW, subtitle, 10, kTextSecondary, false);

    const bool quick_focused =
        (state.focus_zone == FocusZone::Content && state.gpu_focus == GpuFocusItem::RunQuick);
    const bool std_focused =
        (state.focus_zone == FocusZone::Content && state.gpu_focus == GpuFocusItem::RunStandard);
    draw_suite_profile_buttons(canvas, quick_focused, std_focused);

    draw_info_rows(canvas, 158, rows, state.content_scroll, kMaxVisibleCpuRows);
}

void draw_system_info_page(Canvas& canvas,
                           AppState& state,
                           const platform::SystemProbeSnapshot& snap) {
    using namespace palette;

    std::vector<InfoRow> rows = build_system_info_rows(snap);
    bool disp_ok = false;
    bool disp_warn = false;
    const std::string disp_str = format_display_scaling_row(canvas, snap, disp_ok, disp_warn);
    const auto font_st = font_backend_status();
    std::string font_str = font_st.backend_name;
    if (!font_st.shared_font_loaded && font_st.pl_init_result != 0U) {
        font_str += " (pl:u " + platform::format_hex32(font_st.pl_init_result) + ")";
    }

    const std::size_t insert_pos = std::min<std::size_t>(4U, rows.size());
    rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(insert_pos),
                InfoRow{"Font Renderer", font_str, false, font_st.freetype_active});
    rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(insert_pos),
                InfoRow{"Display / Scaling", disp_str, disp_warn, disp_ok});

    state.max_content_scroll =
        rows.size() > kMaxVisibleInfoRows ? (rows.size() - kMaxVisibleInfoRows) : 0U;
    state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

    draw_text(canvas, kContentX, 64, "System Info", 18, kTextPrimary, true);
    const std::size_t first_row = rows.empty() ? 0U : (state.content_scroll + 1U);
    const std::size_t last_row =
        std::min(rows.size(), state.content_scroll + kMaxVisibleInfoRows);
    char sub[96];
    std::snprintf(sub,
                  sizeof(sub),
                  "Read-only probes \xC2\xB7 Rows %zu-%zu of %zu",
                  first_row,
                  last_row,
                  rows.size());
    draw_text(canvas, kContentX, 89, sub, 10, kTextSecondary, false);

    draw_info_rows(canvas, 110, rows, state.content_scroll, kMaxVisibleInfoRows);
}

void draw_subsystem_placeholder_page(Canvas& canvas,
                                     AppState& state,
                                     const platform::SystemProbeSnapshot& snap,
                                     const char* heading,
                                     const char* subtitle,
                                     const std::vector<InfoRow>& rows,
                                     const char* status_note) {
    using namespace palette;
    state.max_content_scroll = 0U;
    (void)snap;

    draw_text(canvas, kContentX, 64, heading, 18, kTextPrimary, true);
    draw_text_clipped(canvas, kContentX, 89, kContentW, subtitle, 10, kTextSecondary, false);

    canvas.fill_logical_rounded_rect(kContentX, 112, kContentW, 34, 5, kContextStrip);
    canvas.fill_logical_circle(188, 129, 4, kContextDotWarn);
    draw_text_clipped(canvas, 201, 124, kContentW - 36, status_note, 10, kContextText, false);

    draw_info_rows(canvas, 158, rows, 0U, 6U);
}

const report::SavedReportEntry* find_saved_entry(
    const std::vector<report::SavedReportEntry>& entries,
    const std::string& run_id) {
    if (run_id.empty()) {
        return nullptr;
    }
    for (const auto& e : entries) {
        if (e.report.run_id == run_id) {
            return &e;
        }
    }
    return nullptr;
}

void draw_history_page(Canvas& canvas,
                       AppState& state,
                       const std::vector<report::SavedReportEntry>* history_entries) {
    using namespace palette;

    std::vector<report::SavedReportEntry> empty_entries;
    const auto& entries = (history_entries != nullptr) ? *history_entries : empty_entries;

    if (state.history_view_mode == HistoryViewMode::Compare) {
        const auto* ent_a = find_saved_entry(entries, state.selected_run_a_id);
        const auto* ent_b = find_saved_entry(entries, state.selected_run_b_id);
        if (ent_a != nullptr && ent_b != nullptr) {
            const report::ReportComparison cmp =
                report::compare_reports(ent_a->report, ent_b->report);
            const std::vector<InfoRow> rows = build_comparison_rows(cmp);
            state.max_content_scroll =
                rows.size() > kMaxVisibleCompareRows ? (rows.size() - kMaxVisibleCompareRows) : 0U;
            state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

            draw_text(canvas, kContentX, 64, "Run Comparison (A vs B)", 18, kTextPrimary, true);
            canvas.fill_logical_rounded_rect(528, 62, 90, 22, 4, kContextStrip);
            canvas.draw_logical_rounded_border(528, 62, 90, 22, 4, kCardBorder);
            draw_text_centered(canvas, 528, 68, 90, "Back (B)", 10, kTextPrimary, true);

            std::string sub = cmp.context.classification_label + " \xC2\xB7 " +
                              std::to_string(cmp.comparable_count) + " comparable, " +
                              std::to_string(cmp.incomparable_count + cmp.missing_count) +
                              " incomparable";
            draw_text_clipped(canvas, kContentX, 89, kContentW, sub, 10, kTextSecondary, false);

            canvas.fill_logical_rounded_rect(kContentX, 112, kContentW, 34, 5, kContextStrip);
            const bool warn_dot =
                cmp.context.has_partial_or_cancelled_run ||
                cmp.context.experiment_class == report::ComparisonExperimentClass::UncontrolledDifferences ||
                cmp.context.experiment_class ==
                    report::ComparisonExperimentClass::CrossContextWithUncontrolledDiffs;
            canvas.fill_logical_circle(
                188, 129, 4, warn_dot ? kContextDotWarn : kContextDotGreen);
            const std::string banner =
                "A: " + ent_a->report.run_id + " (" +
                platform::launch_context_short_id(ent_a->report.probes.launch_context.kind) +
                ") vs B: " + ent_b->report.run_id + " (" +
                platform::launch_context_short_id(ent_b->report.probes.launch_context.kind) + ")";
            draw_text_clipped(
                canvas, 201, 124, kContentW - 36, banner, 10, kContextText, false);

            draw_info_rows(canvas, 154, rows, state.content_scroll, kMaxVisibleCompareRows);
            return;
        }
    }

    // HistoryViewMode::List
    const std::vector<InfoRow> rows =
        build_history_list_rows(entries, state.selected_run_a_id, state.selected_run_b_id);
    state.max_content_scroll =
        rows.size() > kMaxVisibleHistoryRows ? (rows.size() - kMaxVisibleHistoryRows) : 0U;
    state.content_scroll = std::min(state.content_scroll, state.max_content_scroll);

    draw_text(canvas, kContentX, 64, "History", 18, kTextPrimary, true);
    const std::string sub =
        std::to_string(entries.size()) + " saved JSON v1 report" +
        (entries.size() == 1U ? "" : "s") +
        " \xC2\xB7 Select Run A & Run B to compare";
    draw_text_clipped(canvas, kContentX, 89, kContentW, sub, 10, kTextSecondary, false);

    if (state.confirm_clear_history) {
        canvas.fill_logical_rounded_rect(175, 112, 216, 34, 5, kCtaBg);
        canvas.draw_logical_rounded_border(175, 112, 216, 34, 5, kCtaFocusOutline);
        draw_text_centered(
            canvas, 175, 123, 216, "Confirm Clear (A)", 11, kCtaText, true);

        canvas.fill_logical_rounded_rect(401, 112, 217, 34, 5, kContextStrip);
        canvas.draw_logical_rounded_border(401, 112, 217, 34, 5, kCardBorder);
        draw_text_centered(canvas, 401, 123, 217, "Cancel (B)", 11, kTextPrimary, true);

        canvas.fill_logical_rounded_rect(kContentX, 152, kContentW, 20, 4, kCardBg);
        draw_text_clipped(
            canvas,
            kContentX + 8,
            157,
            kContentW - 16,
            "Delete ONLY app-owned KaiBench JSON reports? Unrelated files stay untouched.",
            9,
            kContextDotWarn,
            false);
    } else {
        const bool cmp_focused =
            (state.focus_zone == FocusZone::Content &&
             state.history_focus == HistoryFocusItem::CompareBtn);
        const bool clr_focused =
            (state.focus_zone == FocusZone::Content &&
             state.history_focus == HistoryFocusItem::ClearBtn);
        const bool cmp_ready = !state.selected_run_a_id.empty() &&
                               !state.selected_run_b_id.empty() &&
                               state.selected_run_a_id != state.selected_run_b_id;

        canvas.fill_logical_rounded_rect(
            175, 112, 216, 34, 5, cmp_focused ? kCtaBg : kContextStrip);
        canvas.draw_logical_rounded_border(
            175, 112, 216, 34, 5, cmp_focused ? kCtaFocusOutline : kCardBorder);
        draw_text_centered(
            canvas,
            175,
            123,
            216,
            "Compare A vs B",
            11,
            cmp_focused ? kCtaText : (cmp_ready ? kContextDotGreen : kTextMuted),
            true);

        canvas.fill_logical_rounded_rect(
            401, 112, 217, 34, 5, clr_focused ? kCtaBg : kContextStrip);
        canvas.draw_logical_rounded_border(
            401, 112, 217, 34, 5, clr_focused ? kCtaFocusOutline : kCardBorder);
        draw_text_centered(
            canvas,
            401,
            123,
            217,
            "Clear History",
            11,
            clr_focused ? kCtaText : kTextPrimary,
            true);

        canvas.fill_logical_rounded_rect(kContentX, 152, kContentW, 20, 4, kCardBg);
        const std::string sel_line =
            state.cta_notice.empty()
                ? ("A: " + (state.selected_run_a_id.empty() ? "-" : state.selected_run_a_id) +
                   "   |   B: " + (state.selected_run_b_id.empty() ? "-" : state.selected_run_b_id))
                : state.cta_notice;
        draw_text_clipped(
            canvas,
            kContentX + 8,
            157,
            kContentW - 16,
            sel_line,
            9,
            state.cta_notice.empty() ? kTextSecondary : kContextDotWarn,
            false);
    }

    if (rows.empty()) {
        canvas.fill_logical_rounded_rect(kContentX, 178, kContentW, 42, 5, kCardBg);
        canvas.draw_logical_rounded_border(kContentX, 178, kContentW, 42, 5, kCardBorder);
        draw_text_centered(
            canvas,
            kContentX + 10,
            193,
            kContentW - 20,
            "No saved JSON v1 runs in " + report::default_report_directory(),
            10,
            kTextMuted,
            false);
        return;
    }

    const std::size_t count =
        std::min(kMaxVisibleHistoryRows, rows.size() - state.content_scroll);
    for (std::size_t i = 0U; i < count; ++i) {
        const std::size_t idx = state.content_scroll + i;
        const InfoRow& row = rows[idx];
        const std::int32_t y = 178 + static_cast<std::int32_t>(i) * 24;
        const bool is_cursor =
            (state.focus_zone == FocusZone::Content &&
             state.history_focus == HistoryFocusItem::RunsList &&
             state.history_cursor == idx);
        canvas.fill_logical_rounded_rect(kContentX, y, kContentW, 21, 4, kCardBg);
        canvas.draw_logical_rounded_border(
            kContentX, y, kContentW, 21, 4, is_cursor ? kNavFocusBorder : kCardBorder);
        draw_text_clipped(
            canvas, kContentX + 10, y + 6, 176, row.label, 9,
            is_cursor ? kTextPrimary : kTextSecondary, is_cursor);
        const Color val_color =
            row.is_warning ? kContextDotWarn : (row.is_ok ? kContextDotGreen : kTextPrimary);
        draw_text_clipped(canvas, kContentX + 190, y + 6, 243, row.value, 9, val_color, false);
    }
}

}  // namespace

std::vector<InfoRow> build_cpu_result_rows(const platform::SystemProbeSnapshot& snap,
                                           const bench::BenchmarkReport* report) {
    std::vector<InfoRow> rows;

    if (report == nullptr) {
        rows.push_back(InfoRow{"Status", "Not tested (Select Quick or Standard)", false, false});
        rows.push_back(InfoRow{
            "Core Mask",
            snap.allowed_core_mask.ok()
                ? platform::format_hex64(*snap.allowed_core_mask.value) + " (" +
                      std::to_string(platform::popcount64(*snap.allowed_core_mask.value)) +
                      " cores)"
                : platform::format_probe_result(snap.allowed_core_mask),
            !snap.allowed_core_mask.ok(),
            false});
        rows.push_back(InfoRow{
            "Observed CPU",
            snap.observed_processor_id.ok()
                ? std::to_string(*snap.observed_processor_id.value)
                : platform::format_probe_result(snap.observed_processor_id),
            !snap.observed_processor_id.ok(),
            false});
        rows.push_back(InfoRow{"Workloads", "Int, FP32, FP64, NEON, SHA-256, Zstd, Matmul, MT", false, false});
        return rows;
    }

    rows.push_back(InfoRow{
        "Last Run",
        std::string(bench::run_profile_id(report->profile)) + " / " +
            bench::run_status_id(report->status) + " (" + report->run_id + ")",
        report->status != bench::RunStatus::Completed,
        report->status == bench::RunStatus::Completed,
    });

    for (const auto& r : report->results) {
        if (r.suite != "cpu") {
            continue;
        }
        if (r.status == bench::SubtestStatus::Completed && r.metrics.median_value.has_value()) {
            std::string val = format_double_2(*r.metrics.median_value) + " " + r.metrics.unit;
            if (r.metrics.cv_percent.has_value()) {
                val += " (CV " + format_double_1(*r.metrics.cv_percent) + "%)";
            }
            if (r.scaling_ratio.has_value() && r.thread_count > 1U) {
                val += " · " + format_double_1(*r.scaling_ratio) + "x";
            }
            if (r.affinity.migrated) {
                val += " [migrated]";
            }
            rows.push_back(InfoRow{r.display_name, val, r.affinity.migrated, !r.affinity.migrated});
        } else if (r.status == bench::SubtestStatus::SkippedInsufficientMemory) {
            std::string val = "SKIPPED_INSUFFICIENT_MEMORY (req " +
                              platform::format_bytes_mib(r.required_bytes);
            if (r.available_bytes.has_value()) {
                val += " / avail " + platform::format_bytes_mib(*r.available_bytes);
            }
            val += ")";
            rows.push_back(InfoRow{r.display_name, val, true, false});
        } else if (r.status == bench::SubtestStatus::Cancelled) {
            rows.push_back(InfoRow{r.display_name, "CANCELLED", true, false});
        } else {
            std::string val = std::string(bench::subtest_status_id(r.status));
            if (r.error.has_value() && !r.error->reason.empty()) {
                val += ": " + r.error->reason;
            }
            rows.push_back(InfoRow{r.display_name, val, true, false});
        }
    }

    return rows;
}

std::vector<InfoRow> build_memory_result_rows(const platform::SystemProbeSnapshot& snap,
                                              const bench::BenchmarkReport* report) {
    std::vector<InfoRow> rows;

    bool has_memory_results = false;
    if (report != nullptr) {
        for (const auto& r : report->results) {
            if (r.suite == "memory") {
                has_memory_results = true;
                break;
            }
        }
    }

    if (!has_memory_results) {
        rows.push_back(InfoRow{"Status", "Not tested (Select Quick or Standard)", false, false});
        rows.push_back(InfoRow{
            "Process Memory",
            format_memory_pair(snap.used_memory_bytes, snap.total_memory_bytes),
            !snap.total_memory_bytes.ok(),
            false});
        rows.push_back(InfoRow{
            "NRO Heap Override",
            snap.heap_override_size_bytes.ok()
                ? platform::format_bytes_mib(*snap.heap_override_size_bytes.value)
                : platform::format_probe_result(snap.heap_override_size_bytes),
            !snap.heap_override_size_bytes.ok(),
            false});
        const auto avail = bench::compute_available_memory_bytes(snap);
        rows.push_back(InfoRow{
            "Available Before Reserve",
            avail.has_value() ? platform::format_bytes_mib(*avail) + " (32 MiB reserve)"
                              : "Unavailable (no memory probe)",
            !avail.has_value(),
            false});
        rows.push_back(InfoRow{
            "Workloads", "Seq Read/Write/Copy (32 MiB) + 16K..64M chase", false, false});
        return rows;
    }

    rows.push_back(InfoRow{
        "Last Run",
        std::string(bench::run_profile_id(report->profile)) + " / " +
            bench::run_status_id(report->status) + " (" + report->run_id + ")",
        report->status != bench::RunStatus::Completed,
        report->status == bench::RunStatus::Completed,
    });

    for (const auto& r : report->results) {
        if (r.suite != "memory") {
            continue;
        }
        if (r.status == bench::SubtestStatus::Completed && r.metrics.median_value.has_value()) {
            std::string val = format_double_2(*r.metrics.median_value) + " " + r.metrics.unit;
            if (r.memory_meta.has_value()) {
                if (r.metrics.unit == "MiB/s" && r.memory_meta->bus_traffic_bytes_per_sample > 0ULL) {
                    const std::uint64_t pay_mib =
                        r.memory_meta->payload_bytes_per_sample / (1024ULL * 1024ULL);
                    const std::uint64_t bus_mib =
                        r.memory_meta->bus_traffic_bytes_per_sample / (1024ULL * 1024ULL);
                    val += " (payload " + std::to_string(pay_mib) + " MiB, bus " +
                           std::to_string(bus_mib) + " MiB)";
                } else if (r.metrics.unit == "ns" && r.memory_meta->control_loop_ns.has_value()) {
                    val += " (ctrl -" + std::to_string(*r.memory_meta->control_loop_ns) + " ns)";
                }
            }
            if (r.metrics.cv_percent.has_value()) {
                val += " CV " + format_double_1(*r.metrics.cv_percent) + "%";
            }
            rows.push_back(InfoRow{r.display_name, val, false, true});
        } else if (r.status == bench::SubtestStatus::SkippedInsufficientMemory) {
            std::string val = "SKIPPED_INSUFFICIENT_MEMORY (req " +
                              platform::format_bytes_mib(r.required_bytes);
            if (r.available_bytes.has_value()) {
                val += " / avail " + platform::format_bytes_mib(*r.available_bytes);
            }
            val += ")";
            rows.push_back(InfoRow{r.display_name, val, true, false});
        } else if (r.status == bench::SubtestStatus::Cancelled) {
            rows.push_back(InfoRow{r.display_name, "CANCELLED", true, false});
        } else {
            std::string val = std::string(bench::subtest_status_id(r.status));
            if (r.error.has_value() && !r.error->reason.empty()) {
                val += ": " + r.error->reason;
            }
            rows.push_back(InfoRow{r.display_name, val, true, false});
        }
    }

    for (std::size_t i = 0; i < report->inferences.size(); ++i) {
        rows.push_back(InfoRow{
            "Cache Inference [" + std::to_string(i + 1U) + "]",
            report->inferences[i].summary,
            false,
            true,
        });
    }

    return rows;
}

std::vector<InfoRow> build_gpu_result_rows(const platform::SystemProbeSnapshot& snap,
                                           const bench::BenchmarkReport* report) {
    std::vector<InfoRow> rows;

    if (snap.gpu_capabilities.has_value()) {
        const auto& caps = *snap.gpu_capabilities;
        if (!caps.available) {
            std::string msg = "Unavailable (" + gpu::format_vk_result(caps.init_result) + ") \xE2\x80\x94 no CPU fallback";
            if (caps.fatal_error.has_value() && !caps.fatal_error->reason.empty()) {
                msg += " (" + caps.fatal_error->reason + ")";
            }
            rows.push_back(InfoRow{"Vulkan Status", msg, true, false});
            rows.push_back(InfoRow{"Compute Timing", "[unavailable] (no Vulkan device)", true, false});
        } else {
            std::string dev = caps.device_name.empty() ? "OunceVK Device" : caps.device_name;
            dev += " (" + std::string(gpu::vulkan_device_type_label(caps.device_type)) +
                   ", VK " + gpu::format_vk_api_version(caps.device_api_version) + ")";
            rows.push_back(InfoRow{"Vulkan Device", dev, false, true});

            std::string drv = caps.driver_name.empty() ? "Driver" : caps.driver_name;
            if (!caps.driver_info.empty()) {
                drv += " " + caps.driver_info;
            }
            if (!caps.conformance_version.empty()) {
                drv += " (conf " + caps.conformance_version + ")";
            }
            rows.push_back(InfoRow{"Driver", drv, false, false});

            if (caps.timestamps_supported) {
                char ts_buf[96];
                std::snprintf(ts_buf,
                              sizeof(ts_buf),
                              "[vk_timestamp] validBits=%u period=%.2f ns",
                              caps.timestamp_valid_bits,
                              static_cast<double>(caps.timestamp_period_ns));
                rows.push_back(InfoRow{"Compute Timing", ts_buf, false, true});
            } else {
                rows.push_back(InfoRow{
                    "Compute Timing",
                    "[wall_clock_fence] (timestamps unavailable \xE2\x80\x94 separate group)",
                    true,
                    false,
                });
            }

            rows.push_back(InfoRow{"Graphics Timing", caps.graphics_recommended_timing_method, false, false});
            for (const auto& h : caps.memory_heaps) {
                std::string lbl = "Heap " + std::to_string(h.heap_index) +
                                  (h.is_device_local ? " (DevLocal)" : " (Host)");
                std::string val = "Cap " + platform::format_bytes_mib(h.capacity_bytes);
                if (h.budget_bytes.has_value()) {
                    val += " | Budget " + platform::format_bytes_mib(*h.budget_bytes);
                } else {
                    val += " | Budget N/A";
                }
                if (h.usage_bytes.has_value()) {
                    val += " | Used " + platform::format_bytes_mib(*h.usage_bytes);
                }
                if (caps.is_unified_memory && h.is_device_local) {
                    val += " [Unified]";
                }
                rows.push_back(InfoRow{lbl, val, false, false});
            }

            const bool fp16_ok =
                caps.features.shader_float16 && caps.features.storage_buffer_16bit_access;
            rows.push_back(InfoRow{
                "FP16 Compute",
                fp16_ok ? "Enabled (shaderFloat16 + 16bitStorage)"
                        : "Gated/Unsupported (requires shaderFloat16)",
                !fp16_ok,
                fp16_ok,
            });

            const bool rt_ok = caps.ray_tracing.ray_tracing_pipeline_supported ||
                               caps.ray_tracing.ray_query_supported;
            rows.push_back(InfoRow{
                "Ray Tracing Probe",
                rt_ok ? "Supported (probe-only)" : "Not supported (probe-only)",
                false,
                rt_ok,
            });

            for (const auto& se : caps.sub_errors) {
                rows.push_back(InfoRow{
                    "Vk Probe Error",
                    se.context + ": " + se.code + " (" + se.reason + ")",
                    true,
                    false,
                });
            }
        }
    } else {
        rows.push_back(InfoRow{
            "Vulkan Status",
            format_vulkan_summary(snap),
            !snap.vulkan_available,
            snap.vulkan_available,
        });
        rows.push_back(InfoRow{
            "Compute Timing",
            snap.vulkan_available ? "[wall_clock_fence]" : "[unavailable]",
            true,
            false,
        });
    }

    rows.push_back(InfoRow{
        "GPU Clock (clkrst)",
        snap.gpu_clock_hz.ok() ? platform::format_hz_mhz(*snap.gpu_clock_hz.value)
                               : platform::format_probe_result(snap.gpu_clock_hz),
        !snap.gpu_clock_hz.ok(),
        false,
    });

    bool has_gpu_results = false;
    if (report != nullptr) {
        for (const auto& r : report->results) {
            if (r.suite == "gpu") {
                has_gpu_results = true;
                break;
            }
        }
    }

    if (!has_gpu_results) {
        rows.push_back(InfoRow{
            "Benchmarks",
            "Not tested (Select Quick or Standard)",
            false,
            false,
        });
        return rows;
    }

    rows.push_back(InfoRow{
        "Last GPU Run",
        std::string(bench::run_profile_id(report->profile)) + " / " +
            bench::run_status_id(report->status) + " (" + report->run_id + ")",
        report->status != bench::RunStatus::Completed,
        report->status == bench::RunStatus::Completed,
    });

    for (const auto& r : report->results) {
        if (r.suite != "gpu") {
            continue;
        }
        if (r.status == bench::SubtestStatus::Completed && r.metrics.median_value.has_value()) {
            std::string val = format_double_2(*r.metrics.median_value) + " " + r.metrics.unit +
                              " [" + r.timing_method + "]";
            if (r.metrics.cv_percent.has_value()) {
                val += " CV " + format_double_1(*r.metrics.cv_percent) + "%";
            }
            if (r.resolution.has_value()) {
                val += " (" + *r.resolution;
                if (r.graphics_meta.has_value() && r.graphics_meta->completed_frames > 0ULL) {
                    val += ", " + std::to_string(r.graphics_meta->completed_frames) + "f";
                }
                val += ")";
            }
            rows.push_back(InfoRow{r.display_name, val, false, true});

            if (r.graphics_meta.has_value()) {
                const auto& gm = *r.graphics_meta;
                std::string t_val;
                if (gm.median_frame_ns.has_value()) {
                    t_val += "med " + format_double_2(static_cast<double>(*gm.median_frame_ns) / 1e6) + "ms";
                }
                if (gm.p95_frame_ns.has_value()) {
                    t_val += " p95 " + format_double_2(static_cast<double>(*gm.p95_frame_ns) / 1e6) + "ms";
                }
                if (gm.p99_frame_ns.has_value()) {
                    t_val += " p99 " + format_double_2(static_cast<double>(*gm.p99_frame_ns) / 1e6) + "ms";
                }
                if (gm.cpu_submit_median_ns.has_value()) {
                    t_val += " | CPU " +
                             format_double_2(static_cast<double>(*gm.cpu_submit_median_ns) / 1e6) + "ms";
                }
                if (!t_val.empty()) {
                    rows.push_back(InfoRow{r.display_name + " Timing", t_val, false, false});
                }

                std::string meta_val = "v" + r.workload_version + " | " +
                                       r.resolution.value_or("none") + " | " + r.precision + " | " +
                                       r.backend + " | " + r.timing_method + " | " +
                                       r.dataset_digest;
                rows.push_back(InfoRow{r.display_name + " Meta", meta_val, false, false});
            }
        } else if (r.status == bench::SubtestStatus::SkippedInsufficientMemory) {
            std::string val = "SKIPPED_INSUFFICIENT_MEMORY (req " +
                              platform::format_bytes_mib(r.required_bytes);
            if (r.available_bytes.has_value()) {
                val += " / avail " + platform::format_bytes_mib(*r.available_bytes);
            }
            val += ")";
            rows.push_back(InfoRow{r.display_name, val, true, false});
        } else if (r.status == bench::SubtestStatus::Cancelled) {
            rows.push_back(InfoRow{r.display_name, "CANCELLED", true, false});
        } else {
            std::string val = std::string(bench::subtest_status_id(r.status));
            if (r.error.has_value()) {
                if (!r.error->code.empty()) {
                    val += " (" + r.error->code + ")";
                }
                if (!r.error->reason.empty()) {
                    val += ": " + r.error->reason;
                }
            }
            rows.push_back(InfoRow{r.display_name, val, true, false});
        }
    }

    return rows;
}

std::vector<InfoRow> build_system_info_rows(const platform::SystemProbeSnapshot& snap) {
    std::vector<InfoRow> rows;
    rows.reserve(20U);

    rows.push_back(InfoRow{
        "Launch Context",
        std::string(platform::launch_context_short_id(snap.launch_context.kind)) + " (" +
            platform::launch_context_label(snap.launch_context.kind) + ")",
        snap.launch_context.kind == platform::LaunchContextKind::Unknown,
        snap.launch_context.kind != platform::LaunchContextKind::Unknown,
    });

    rows.push_back(InfoRow{
        "Program ID",
        snap.program_id.ok() ? platform::format_hex64(*snap.program_id.value)
                             : platform::format_probe_result(snap.program_id),
        !snap.program_id.ok(),
        false,
    });

    std::string hos_str =
        snap.hos_version_raw != 0U ? platform::format_hos_version(snap.hos_version_raw)
                                   : "Unavailable";
    if (snap.firmware_version.ok()) {
        hos_str += " (" + *snap.firmware_version.value + ")";
    }
    hos_str += snap.hos_is_kaihen ? " [kaiHEN]" : "";
    rows.push_back(InfoRow{"HOS / Firmware", hos_str, snap.hos_version_raw == 0U, false});

    std::string mode_str =
        snap.operation_mode.ok() ? platform::operation_mode_label(*snap.operation_mode.value)
                                 : platform::format_probe_result(snap.operation_mode);
    mode_str += " / ";
    mode_str += snap.performance_mode.ok()
                    ? platform::performance_mode_label(*snap.performance_mode.value)
                    : platform::format_probe_result(snap.performance_mode);
    rows.push_back(InfoRow{"Power / Mode",
                           mode_str,
                           !snap.operation_mode.ok() || !snap.performance_mode.ok(),
                           false});

    rows.push_back(InfoRow{
        "Process Memory",
        format_memory_pair(snap.used_memory_bytes, snap.total_memory_bytes),
        !snap.total_memory_bytes.ok() || !snap.used_memory_bytes.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "Non-System Mem",
        format_memory_pair(snap.used_non_system_memory_bytes, snap.total_non_system_memory_bytes),
        !snap.total_non_system_memory_bytes.ok(),
        false,
    });

    std::string heap_str = snap.heap_override_size_bytes.ok()
                               ? platform::format_bytes_mib(*snap.heap_override_size_bytes.value)
                               : platform::format_probe_result(snap.heap_override_size_bytes);
    if (snap.allocator_total_bytes.ok() && snap.allocator_free_bytes.ok()) {
        const std::uint64_t used_est =
            *snap.allocator_total_bytes.value > *snap.allocator_free_bytes.value
                ? (*snap.allocator_total_bytes.value - *snap.allocator_free_bytes.value)
                : 0ULL;
        heap_str += " | alloc " + platform::format_bytes_mib(used_est) + " / " +
                    platform::format_bytes_mib(*snap.allocator_total_bytes.value);
    } else if (!snap.allocator_total_bytes.ok()) {
        heap_str += " | alloc " + platform::format_probe_result(snap.allocator_total_bytes);
    }
    rows.push_back(InfoRow{
        "NRO Heap / Alloc",
        heap_str,
        !snap.heap_override_size_bytes.ok() && !snap.allocator_total_bytes.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "Address Space",
        snap.address_space_size_bytes.ok()
            ? platform::format_bytes_mib(*snap.address_space_size_bytes.value)
            : platform::format_probe_result(snap.address_space_size_bytes),
        !snap.address_space_size_bytes.ok(),
        false,
    });

    std::string mask_str =
        snap.allowed_core_mask.ok()
            ? (platform::format_hex64(*snap.allowed_core_mask.value) + " (" +
               std::to_string(platform::popcount64(*snap.allowed_core_mask.value)) + " cores)")
            : platform::format_probe_result(snap.allowed_core_mask);
    if (snap.observed_processor_id.ok()) {
        mask_str += " | cpu=" + std::to_string(*snap.observed_processor_id.value);
    } else {
        mask_str += " | cpu=" + platform::format_probe_result(snap.observed_processor_id);
    }
    rows.push_back(InfoRow{
        "Core Mask / CPU",
        mask_str,
        !snap.allowed_core_mask.ok() || !snap.observed_processor_id.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "Tick Frequency",
        snap.tick_freq_hz.ok() ? platform::format_hz_mhz(*snap.tick_freq_hz.value)
                               : platform::format_probe_result(snap.tick_freq_hz),
        !snap.tick_freq_hz.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "CPU Clock (clkrst)",
        snap.cpu_clock_hz.ok() ? platform::format_hz_mhz(*snap.cpu_clock_hz.value)
                               : platform::format_probe_result(snap.cpu_clock_hz),
        !snap.cpu_clock_hz.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "GPU Clock (clkrst)",
        snap.gpu_clock_hz.ok() ? platform::format_hz_mhz(*snap.gpu_clock_hz.value)
                               : platform::format_probe_result(snap.gpu_clock_hz),
        !snap.gpu_clock_hz.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "EMC Clock (clkrst)",
        snap.emc_clock_hz.ok() ? platform::format_hz_mhz(*snap.emc_clock_hz.value)
                               : platform::format_probe_result(snap.emc_clock_hz),
        !snap.emc_clock_hz.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "SoC / PCB Temp",
        (snap.soc_temp_mc.ok() ? platform::format_temp_mc(*snap.soc_temp_mc.value)
                               : platform::format_probe_result(snap.soc_temp_mc)) +
            " / " +
            (snap.pcb_temp_mc.ok() ? platform::format_temp_mc(*snap.pcb_temp_mc.value)
                                   : platform::format_probe_result(snap.pcb_temp_mc)),
        !snap.soc_temp_mc.ok() && !snap.pcb_temp_mc.ok(),
        false,
    });

    rows.push_back(InfoRow{
        "Vulkan (OunceVK)",
        format_vulkan_summary(snap),
        !snap.vulkan_available,
        snap.vulkan_available,
    });

    for (std::size_t i = 0; i < snap.launch_context.evidence.size(); ++i) {
        rows.push_back(InfoRow{
            "Evidence [" + std::to_string(i + 1U) + "]",
            snap.launch_context.evidence[i],
            snap.launch_context.evidence[i].rfind("conflict:", 0) == 0,
            false,
        });
    }

    return rows;
}

std::vector<InfoRow> build_history_list_rows(
    const std::vector<report::SavedReportEntry>& entries,
    const std::string& selected_a_id,
    const std::string& selected_b_id) {
    std::vector<InfoRow> rows;
    rows.reserve(entries.size());
    for (const auto& ent : entries) {
        const auto& rep = ent.report;
        std::string badge;
        if (rep.run_id == selected_a_id) {
            badge += "[A] ";
        } else if (rep.run_id == selected_b_id) {
            badge += "[B] ";
        }
        const std::string label = badge + ent.display_datetime;
        const std::string val =
            std::string(bench::run_profile_id(rep.profile)) + " \xC2\xB7 " +
            platform::launch_context_short_id(rep.probes.launch_context.kind) + " \xC2\xB7 " +
            platform::operation_mode_label(rep.environment.operation_mode) + " \xC2\xB7 " +
            bench::run_status_id(rep.status);
        const bool is_ok = (rep.status == bench::RunStatus::Completed);
        const bool is_warn = (rep.status != bench::RunStatus::Completed);
        rows.push_back(InfoRow{label, val, is_warn, is_ok});
    }
    return rows;
}

std::vector<InfoRow> build_comparison_rows(const report::ReportComparison& cmp) {
    std::vector<InfoRow> rows;
    if (cmp.context.has_partial_or_cancelled_run && !cmp.context.partial_notice.empty()) {
        rows.push_back(InfoRow{"Run Completeness", cmp.context.partial_notice, true, false});
    }
    rows.push_back(InfoRow{"Cause Attribution", cmp.context.attribution_note, false, false});
    for (const auto& env : cmp.context.env_items) {
        rows.push_back(InfoRow{
            env.label,
            env.value_a + "  vs  " + env.value_b,
            env.uncontrolled_diff,
            env.intentional_axis && !env.uncontrolled_diff,
        });
    }
    for (const auto& item : cmp.items) {
        const bool comparable = (item.status == report::ComparisonStatus::Comparable);
        const auto summary_split = comparable ? item.summary_line.rfind(" | ") : std::string::npos;
        if (summary_split == std::string::npos) {
            rows.push_back(InfoRow{item.display_name, item.summary_line, !comparable, comparable});
        } else {
            rows.push_back(InfoRow{item.display_name, item.summary_line.substr(0, summary_split), false, true});
            rows.push_back(InfoRow{"Ratio / Direction", item.summary_line.substr(summary_split + 3U), false, true});
        }
    }
    return rows;
}

std::vector<InfoRow> build_storage_placeholder_rows() {
    return {
        {"Sequential R/W", "\xE2\x80\x94 (Not implemented in P0)", false, false},
        {"Random 4 KiB IOPS", "\xE2\x80\x94 (Not implemented in P0)", false, false},
        {"Target Scope (P1)", "App-owned temp file only; explicit write opt-in", false, false},
        {"Cache Semantics", "Uncached vs buffered I/O labeled; zero NAND/save writes", false, false},
    };
}

std::vector<InfoRow> build_stress_test_placeholder_rows(
    const platform::SystemProbeSnapshot& snap) {
    return {
        {"Sustained Load", "\xE2\x80\x94 (Not implemented in P0)", false, false},
        {"SoC Temp",
         snap.soc_temp_mc.ok() ? platform::format_temp_mc(*snap.soc_temp_mc.value)
                               : platform::format_probe_result(snap.soc_temp_mc),
         !snap.soc_temp_mc.ok(),
         false},
        {"PCB Temp",
         snap.pcb_temp_mc.ok() ? platform::format_temp_mc(*snap.pcb_temp_mc.value)
                               : platform::format_probe_result(snap.pcb_temp_mc),
         !snap.pcb_temp_mc.ok(),
         false},
        {"Safety Policy (P1)", "5/10/20m presets; disabled without validated sensors", false, false},
        {"System Limits", "No clock/fan/thermal overrides or unattended loops", false, false},
    };
}

void RecentSuiteReports::remember(const std::shared_ptr<const bench::BenchmarkReport>& report) {
    if (report->suite == "full" || report->suite == "cpu") cpu = report;
    if (report->suite == "full" || report->suite == "gpu") gpu = report;
    if (report->suite == "full" || report->suite == "memory") memory = report;
}

void render_app_frame(Canvas& canvas,
                      AppState& state,
                      const platform::SystemProbeSnapshot& snap,
                      const bench::RunnerProgress* progress,
                      const bench::BenchmarkReport* latest_report,
                      const std::vector<report::SavedReportEntry>* history_entries,
                      const RecentSuiteReports* recent) {
    draw_shell(canvas, state, snap);

    if (progress != nullptr && is_active_runner_state(progress->state)) {
        draw_progress_view(canvas, state, *progress);
        return;
    }

    switch (state.active_page) {
        case PageId::Overview:
            draw_overview_page(
                canvas, state, snap, latest_report,
                report_for_suite("cpu", latest_report, recent ? recent->cpu.get() : nullptr, history_entries),
                report_for_suite("gpu", latest_report, recent ? recent->gpu.get() : nullptr, history_entries));
            break;
        case PageId::Cpu:
            draw_cpu_page(canvas, state, snap, report_for_suite("cpu", latest_report, recent ? recent->cpu.get() : nullptr, history_entries));
            break;
        case PageId::Gpu:
            draw_gpu_page(canvas, state, snap, report_for_suite("gpu", latest_report, recent ? recent->gpu.get() : nullptr, history_entries));
            break;
        case PageId::Memory:
            draw_memory_page(canvas, state, snap, report_for_suite("memory", latest_report, recent ? recent->memory.get() : nullptr, history_entries));
            break;
        case PageId::Storage: {
            const auto rows = build_storage_placeholder_rows();
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "Storage",
                                            "Non-destructive app-owned SD card benchmark",
                                            rows,
                                            "Status: Planned for P1 (unavailable in P0)");
            break;
        }
        case PageId::StressTest: {
            const auto rows = build_stress_test_placeholder_rows(snap);
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "Stress Test",
                                            "Opt-in bounded thermal & sustained load suite",
                                            rows,
                                            "Status: Planned for P1 (unavailable in P0)");
            break;
        }
        case PageId::History:
            draw_history_page(canvas, state, history_entries);
            break;
        case PageId::SystemInfo:
            draw_system_info_page(canvas, state, snap);
            break;
    }
}

}  // namespace kaibench::ui
