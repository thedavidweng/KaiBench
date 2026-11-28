#include "ui/renderer.hpp"
#include "ui/font.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>

namespace kaibench::ui {

namespace {

constexpr std::size_t kMaxVisibleInfoRows = 8U;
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
    const std::int32_t hr_w = measure_text_width(header_right, 10, false);
    draw_text(canvas, 618 - hr_w, 19, header_right, 10, kTextSecondary, false);

    // Sidebar navigation
    for (std::size_t i = 0; i < kSidebarItemCount; ++i) {
        const auto page = static_cast<PageId>(i);
        const std::int32_t row_y = 60 + static_cast<std::int32_t>(i) * 28;
        const bool is_active = (state.active_page == page);
        const bool is_focused =
            (state.focus_zone == FocusZone::Sidebar && state.focused_nav_index == i);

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
    const std::int32_t hints_w = measure_text_width(hints, 10, false);
    draw_text(canvas, 618 - hints_w, 336, hints, 10, kFooterHint, false);
}

void draw_info_rows(Canvas& canvas,
                    std::int32_t start_y,
                    const std::vector<InfoRow>& rows,
                    std::size_t scroll_offset,
                    std::size_t max_visible) {
    using namespace palette;

    const std::size_t count = std::min(max_visible, rows.size() - scroll_offset);
    for (std::size_t i = 0; i < count; ++i) {
        const InfoRow& row = rows[scroll_offset + i];
        const std::int32_t y = start_y + static_cast<std::int32_t>(i) * 24;
        canvas.fill_logical_rounded_rect(kContentX, y, kContentW, 21, 4, kCardBg);
        canvas.draw_logical_rounded_border(kContentX, y, kContentW, 21, 4, kCardBorder);
        draw_text_clipped(canvas, kContentX + 10, y + 6, 138, row.label, 9, kTextSecondary, false);

        const Color val_color = row.is_warning
                                    ? kContextDotWarn
                                    : (row.is_ok ? kContextDotGreen : kTextPrimary);
        draw_text_clipped(canvas, kContentX + 154, y + 6, 279, row.value, 9, val_color, false);
    }
}

void draw_overview_page(Canvas& canvas,
                        AppState& state,
                        const platform::SystemProbeSnapshot& snap) {
    using namespace palette;
    state.max_content_scroll = 0U;

    draw_text(canvas, kContentX, 64, "System overview", 18, kTextPrimary, true);

    const std::string mode_str =
        snap.operation_mode.ok()
            ? platform::operation_mode_label(*snap.operation_mode.value)
            : "Mode unavailable";
    const std::string subtitle = std::string("Nintendo Switch 2 \xC2\xB7 ") + mode_str;
    draw_text(canvas, kContentX, 89, subtitle, 10, kTextSecondary, false);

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
    constexpr std::array<const char*, 3> kCardTitles = {
        "Single-Core",
        "Multi-Core",
        "GPU Vulkan",
    };
    for (std::size_t i = 0; i < kCardTitles.size(); ++i) {
        const std::int32_t card_x = kContentX + static_cast<std::int32_t>(i) * 151;
        canvas.fill_logical_rounded_rect(card_x, 158, 141, 76, 6, kCardBg);
        canvas.draw_logical_rounded_border(card_x, 158, 141, 76, 6, kCardBorder);
        draw_text(canvas, card_x + 12, 168, kCardTitles[i], 10, kTextSecondary, false);
        draw_text(canvas, card_x + 12, 187, "\xE2\x80\x94", 24, kTextPrimary, true);
        draw_text(canvas, card_x + 12, 214, "Not tested", 9, kTextMuted, false);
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
        draw_text(canvas,
                  kContentX,
                  297,
                  "Standard profile \xC2\xB7 CPU / GPU / Memory",
                  10,
                  kTextTertiary,
                  false);
    }
}

void draw_system_info_page(Canvas& canvas,
                           AppState& state,
                           const platform::SystemProbeSnapshot& snap) {
    using namespace palette;

    const std::vector<InfoRow> rows = build_system_info_rows(snap);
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

}  // namespace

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

void render_app_frame(Canvas& canvas,
                      AppState& state,
                      const platform::SystemProbeSnapshot& snap) {
    draw_shell(canvas, state, snap);

    switch (state.active_page) {
        case PageId::Overview:
            draw_overview_page(canvas, state, snap);
            break;
        case PageId::Cpu: {
            std::vector<InfoRow> rows = {
                {"Single-Core", "\xE2\x80\x94 (Not tested)", false, false},
                {"Multi-Core", "\xE2\x80\x94 (Not tested)", false, false},
                {"Core Mask",
                 snap.allowed_core_mask.ok()
                     ? platform::format_hex64(*snap.allowed_core_mask.value) + " (" +
                           std::to_string(platform::popcount64(*snap.allowed_core_mask.value)) +
                           " cores)"
                     : platform::format_probe_result(snap.allowed_core_mask),
                 !snap.allowed_core_mask.ok(),
                 false},
                {"Observed CPU",
                 snap.observed_processor_id.ok()
                     ? std::to_string(*snap.observed_processor_id.value)
                     : platform::format_probe_result(snap.observed_processor_id),
                 !snap.observed_processor_id.ok(),
                 false},
            };
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "CPU Benchmark",
                                            "Single-core & multi-core compute suite",
                                            rows,
                                            "Status: Not tested (CPU suite lands in P0-03)");
            break;
        }
        case PageId::Gpu: {
            std::vector<InfoRow> rows = {
                {"GPU Vulkan", "\xE2\x80\x94 (Not tested)", false, false},
                {"OunceVK Probe", format_vulkan_summary(snap), !snap.vulkan_available, snap.vulkan_available},
                {"GPU Clock",
                 snap.gpu_clock_hz.ok() ? platform::format_hz_mhz(*snap.gpu_clock_hz.value)
                                        : platform::format_probe_result(snap.gpu_clock_hz),
                 !snap.gpu_clock_hz.ok(),
                 false},
            };
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "GPU Vulkan",
                                            "Offscreen Vulkan compute & graphics suite",
                                            rows,
                                            "Status: Not tested (GPU suite lands in P0-05/P0-06)");
            break;
        }
        case PageId::Memory: {
            std::vector<InfoRow> rows = {
                {"Bandwidth / Latency", "\xE2\x80\x94 (Not tested)", false, false},
                {"Process Memory",
                 format_memory_pair(snap.used_memory_bytes, snap.total_memory_bytes),
                 !snap.total_memory_bytes.ok(),
                 false},
                {"NRO Heap Override",
                 snap.heap_override_size_bytes.ok()
                     ? platform::format_bytes_mib(*snap.heap_override_size_bytes.value)
                     : platform::format_probe_result(snap.heap_override_size_bytes),
                 !snap.heap_override_size_bytes.ok(),
                 false},
            };
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "Memory Benchmark",
                                            "Sequential bandwidth & dependent pointer-chase latency",
                                            rows,
                                            "Status: Not tested (Memory suite lands in P0-04)");
            break;
        }
        case PageId::Storage: {
            std::vector<InfoRow> rows = {
                {"Sequential R/W", "\xE2\x80\x94 (Not implemented in P0)", false, false},
                {"Random 4 KiB IOPS", "\xE2\x80\x94 (Not implemented in P0)", false, false},
            };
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
            std::vector<InfoRow> rows = {
                {"Sustained Load", "\xE2\x80\x94 (Not implemented in P0)", false, false},
                {"SoC Temp",
                 snap.soc_temp_mc.ok() ? platform::format_temp_mc(*snap.soc_temp_mc.value)
                                       : platform::format_probe_result(snap.soc_temp_mc),
                 !snap.soc_temp_mc.ok(),
                 false},
            };
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "Stress Test",
                                            "Opt-in bounded thermal & sustained load suite",
                                            rows,
                                            "Status: Planned for P1 (unavailable in P0)");
            break;
        }
        case PageId::History: {
            std::vector<InfoRow> rows = {
                {"Saved Runs", "0 local reports in sdmc:/config/KaiBench/", false, false},
                {"A/B Comparison", "\xE2\x80\x94 (No runs recorded yet)", false, false},
            };
            draw_subsystem_placeholder_page(canvas,
                                            state,
                                            snap,
                                            "History",
                                            "Local JSON benchmark history & context comparison",
                                            rows,
                                            "Status: No saved runs yet (persistence lands in P0-07)");
            break;
        }
        case PageId::SystemInfo:
            draw_system_info_page(canvas, state, snap);
            break;
    }
}

}  // namespace kaibench::ui
