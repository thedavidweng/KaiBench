#include "test_runner.hpp"
#include "platform/system_probes.hpp"
#include "ui/app_state.hpp"
#include "ui/canvas.hpp"
#include "ui/renderer.hpp"

#include <cstdlib>
#include <fstream>
#include <vector>

namespace {

using kaibench::platform::LaunchContextKind;
using kaibench::platform::OperationMode;
using kaibench::platform::PerformanceMode;
using kaibench::platform::ProbeStatus;
using kaibench::platform::ProbeValue;
using kaibench::platform::SystemProbeSnapshot;
using kaibench::platform::classify_launch_context;
using kaibench::ui::AppState;
using kaibench::ui::Canvas;
using kaibench::ui::PageId;
using kaibench::ui::build_system_info_rows;
using kaibench::ui::render_app_frame;

namespace pal = kaibench::ui::palette;

SystemProbeSnapshot make_overview_fixture(bool known_ns2) {
    SystemProbeSnapshot snap{};
    if (known_ns2) {
        snap.program_id = ProbeValue<std::uint64_t>::ok(0x0400000000010000ULL, "svcGetInfo");
        snap.hos_version_raw = (20U << 16U);
        snap.hos_is_kaihen = true;
        snap.total_memory_bytes = ProbeValue<std::uint64_t>::ok(4ULL * 1024ULL * 1024ULL * 1024ULL, "svcGetInfo");
        snap.used_memory_bytes = ProbeValue<std::uint64_t>::ok(256ULL * 1024ULL * 1024ULL, "svcGetInfo");
        snap.allowed_core_mask = ProbeValue<std::uint64_t>::ok(0x3FULL, "svcGetInfo");
        snap.observed_processor_id = ProbeValue<std::uint32_t>::ok(0U, "svcGetCurrentProcessorNumber");
        snap.operation_mode = ProbeValue<OperationMode>::ok(OperationMode::Handheld, "appletGetOperationMode");
        snap.performance_mode = ProbeValue<PerformanceMode>::ok(PerformanceMode::Normal, "apmGetPerformanceMode");
        snap.vulkan_available = true;
        snap.vk_device_name = "Switch 2 OunceVK";
        snap.vk_api_version = (1U << 22U) | (3U << 12U);
        snap.vk_device_count = 1U;
    } else {
        snap.program_id = ProbeValue<std::uint64_t>::failed(
            ProbeStatus::Failed, 0xF001U, "svcGetInfo", "ProgramId denied");
        snap.soc_temp_mc = ProbeValue<std::int32_t>::failed(
            ProbeStatus::Unsupported, 0x4A01U, "tsSessionGetTemperature", "Unsupported");
        snap.vulkan_available = false;
        snap.vk_init_result = -3;
    }
    snap.launch_context = classify_launch_context(snap);
    return snap;
}

bool rect_contains_color(const std::vector<std::uint32_t>& pixels,
                         int width,
                         int x0,
                         int y0,
                         int x1,
                         int y1,
                         std::uint32_t abgr) {
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            if (pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                       static_cast<std::size_t>(x)] == abgr) {
                return true;
            }
        }
    }
    return false;
}

KB_TEST(renders_1280x720_overview_matching_approved_layout_and_palette) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    const SystemProbeSnapshot snap = make_overview_fixture(/*known_ns2=*/true);

    render_app_frame(canvas, state, snap);

    // Header (0..96px) uses #191b20 and divider at y=96 uses #303239
    KB_EXPECT_EQ(pixels[10 * kW + 10], pal::kHeaderBg.to_abgr8888());
    KB_EXPECT_EQ(pixels[96 * kW + 640], pal::kDivider.to_abgr8888());

    // Selected Overview nav pill (logical x=15..144, y=60..87 -> physical x=30..288, y=120..174)
    KB_EXPECT_EQ(pixels[140 * kW + 40], pal::kNavSelected.to_abgr8888());

    // Green context dot at logical (188, 129) -> physical (376, 258)
    KB_EXPECT_EQ(pixels[258 * kW + 376], pal::kContextDotGreen.to_abgr8888());

    // Three summary cards (y=158..234 -> py=316..468) with #1d2026 bg and primary text "—"
    for (int i = 0; i < 3; ++i) {
        const int px_card = (175 + i * 151) * 2;
        KB_EXPECT_EQ(pixels[340 * kW + px_card + 10], pal::kCardBg.to_abgr8888());
        KB_EXPECT_TRUE(rect_contains_color(
            pixels, kW, px_card + 20, 360, px_card + 100, 420, pal::kTextPrimary.to_abgr8888()));
    }

    // Light CTA (logical y=246..285 -> py=492..570)
    KB_EXPECT_EQ(pixels[530 * kW + 400], pal::kCtaBg.to_abgr8888());
    // Footer divider at logical y=323 -> py=646
    KB_EXPECT_EQ(pixels[646 * kW + 100], pal::kDivider.to_abgr8888());

    // Optional visual inspection dump when KAIBENCH_DUMP_OVERVIEW_PPM is set
    if (const char* dump_path = std::getenv("KAIBENCH_DUMP_OVERVIEW_PPM")) {
        std::ofstream ofs(dump_path, std::ios::binary);
        if (!ofs) throw std::runtime_error("Cannot open screenshot " + std::string(dump_path));
        ofs << "P6\n" << kW << " " << kH << "\n255\n";
        for (const std::uint32_t abgr : pixels) {
            const char rgb[3] = {
                static_cast<char>(abgr & 0xFFU),
                static_cast<char>((abgr >> 8U) & 0xFFU),
                static_cast<char>((abgr >> 16U) & 0xFFU),
            };
            ofs.write(rgb, 3);
        }
        ofs.close();
        if (!ofs) throw std::runtime_error("Cannot write screenshot " + std::string(dump_path));
    }
}

KB_TEST(unknown_launch_context_renders_warning_dot_and_system_info_rows_preserve_errors) {
    constexpr int kW = 1280;
    constexpr int kH = 720;
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
    Canvas canvas(pixels.data(), kW, kH, kW);
    AppState state;
    const SystemProbeSnapshot snap = make_overview_fixture(/*known_ns2=*/false);
    KB_EXPECT_EQ(snap.launch_context.kind, LaunchContextKind::Unknown);

    render_app_frame(canvas, state, snap);
    KB_EXPECT_EQ(pixels[258 * kW + 376], pal::kContextDotWarn.to_abgr8888());

    // Switch to System Info and verify error rows and scroll bounds
    state.active_page = PageId::SystemInfo;
    render_app_frame(canvas, state, snap);
    KB_EXPECT_TRUE(state.max_content_scroll > 0U);

    const auto rows = build_system_info_rows(snap);
    bool saw_program_id_rc = false;
    for (const auto& r : rows) {
        if (r.label == "Program ID" && r.value.find("0x0000F001") != std::string::npos) {
            saw_program_id_rc = true;
        }
    }
    KB_EXPECT_TRUE(saw_program_id_rc);
}

KB_TEST(overview_and_system_info_distinguish_720p_upscaled_and_1080p_native) {
    const SystemProbeSnapshot snap = make_overview_fixture(/*known_ns2=*/true);

    {
        constexpr int kW = 1280, kH = 720;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
        Canvas canvas(pixels.data(), kW, kH, kW);
        canvas.set_display_dimensions_px(1920, 1080);
        AppState state;
        state.active_page = PageId::Overview;
        render_app_frame(canvas, state, snap);
        KB_EXPECT_EQ(pixels[258 * kW + 376], pal::kContextDotGreen.to_abgr8888());

        state.active_page = PageId::SystemInfo;
        render_app_frame(canvas, state, snap);
        KB_EXPECT_TRUE(state.max_content_scroll > 0U);
    }

    {
        constexpr int kW = 1920, kH = 1080;
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(kW * kH), 0U);
        Canvas canvas(pixels.data(), kW, kH, kW);
        canvas.set_display_dimensions_px(1920, 1080);
        AppState state;
        state.active_page = PageId::Overview;
        render_app_frame(canvas, state, snap);
        KB_EXPECT_EQ(pixels[387 * kW + 564], pal::kContextDotGreen.to_abgr8888());
    }
}

}  // namespace

int main() {
    return kaibench::test::run_all();
}
