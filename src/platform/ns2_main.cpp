#include "ui/canvas.hpp"
#include "ui/display_coexistence.hpp"

#include <switch.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

constexpr std::uint32_t kFbWidth = 1280;
constexpr std::uint32_t kFbHeight = 720;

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

    // P0 coexistence contract: create an offscreen-only VkInstance without
    // VK_NN_vi_surface or swapchain presentation while Framebuffer owns Vi2Layer.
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

void draw_phase0_spike_frame(kaibench::ui::Canvas& canvas,
                             const kaibench::ui::CoexistenceCoordinator& coord) {
    using namespace kaibench::ui::palette;

    canvas.clear(kCanvasBg);

    // Header (48 logical units high)
    canvas.fill_logical_rect(0, 0, 640, 48, kHeaderBg);
    canvas.fill_logical_rect(0, 48, 640, 1, kDivider);

    // Sidebar selection + vertical divider
    canvas.fill_logical_rect(15, 60, 129, 27, kNavSelected);
    canvas.fill_logical_rect(157, 61, 1, 256, kDivider);

    // Launch-context strip + status dot (green when OunceVK offscreen initialized, amber otherwise)
    canvas.fill_logical_rect(175, 112, 443, 34, kContextStrip);
    const kaibench::ui::Color dot_color =
        (coord.vulkan_state() == kaibench::ui::VulkanContextState::ActiveOffscreen)
            ? kContextDotGreen
            : kContextDotWarn;
    canvas.fill_logical_rect(184, 125, 8, 8, dot_color);

    // Three summary cards (141 x 76, 10-unit gaps)
    for (std::int32_t i = 0; i < 3; ++i) {
        const std::int32_t x = 175 + i * 151;
        canvas.fill_logical_rect(x, 158, 141, 76, kCardBg);
        canvas.draw_logical_border(x, 158, 141, 76, kCardBorder);
    }

    // Primary CTA bar
    canvas.fill_logical_rect(175, 246, 443, 39, kCtaBg);

    // Footer divider
    canvas.fill_logical_rect(0, 323, 640, 1, kDivider);
}

}  // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad{};
    padInitializeDefault(&pad);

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

    while (appletMainLoop()) {
        padUpdate(&pad);
        const std::uint64_t k_down = padGetButtonsDown(&pad);
        if ((k_down & HidNpadButton_Plus) != 0ULL) {
            break;
        }

        if (fb_open && coord.can_present_ui()) {
            u32 stride_bytes = 0;
            void* fb_ptr = framebufferBegin(&fb, &stride_bytes);
            if (fb_ptr != nullptr && stride_bytes >= kFbWidth * sizeof(std::uint32_t)) {
                const auto stride_pixels = static_cast<std::int32_t>(stride_bytes / sizeof(std::uint32_t));
                kaibench::ui::Canvas canvas(static_cast<std::uint32_t*>(fb_ptr),
                                            static_cast<std::int32_t>(kFbWidth),
                                            static_cast<std::int32_t>(kFbHeight),
                                            stride_pixels);
                draw_phase0_spike_frame(canvas, coord);
            }
            framebufferEnd(&fb);
        }
    }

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
