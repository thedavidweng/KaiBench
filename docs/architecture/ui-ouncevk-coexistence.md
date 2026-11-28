# UI Renderer + OunceVK Coexistence Spike (KB-001)

## Decision

KaiBench selects **native `libounce` linear `Framebuffer` (`PIXEL_FORMAT_RGBA_8888`)** over an internal 640×360-logical software RGBA8888 canvas (`kaibench::ui::Canvas`, scaled cleanly to `1280×720` or native `1920×1080` via `appletGetDefaultDisplayResolution`), using `switch-freetype` + `pl:u` system shared fonts (with built-in `7×10` bitmap fallback when unavailable) and paired with **`OunceVK` (`-lvulkan` → `libouncevk.a`)** for Vulkan capability probes and offscreen GPU benchmarks.

## Evidence from `ounce-devkit:latest` Inspection

1. **SDL2 (`libSDL2.a` in `/opt/devkitpro/portlibs/switch/lib/`) has no non-EGL Switch framebuffer backend:**
   - Symbol inspection of `SDL_switchvideo.o` shows no `CreateWindowFramebuffer` / `UpdateWindowFramebuffer` entrypoints.
   - `SDL_switchvideo.o` unconditionally depends on `SDL_EGL_CreateSurface` / `SWITCH_GLES_*` (`libEGL.a` → `libouncevk-gl.a`, 44 MB static archive with Zink OpenGL ES over OunceVK).
   - `SDL_switchvideo.o` also imports Switch 1 assumptions (`psmInitialize`, `appletGetOperationMode`) rather than `libounce`'s Switch 2 mode sizing (`nwindowSetModeDimensions`).

2. **Why EGL/Zink UI is unsuitable for KaiBench P0:**
   - **NS1 compatibility resilience (`SPEC.md` Launch-Context Contract):** If `OunceVK` / GPU services fail to initialize in an `ns1_compat` launch context, an EGL/Zink-backed UI fails to open a window at all. With a linear `Framebuffer`, the dashboard remains fully functional to display `Launch context`, `System Info`, raw `VkResult` diagnostics, and CPU/Memory benchmarks.
   - **Zero UI GPU contention:** A software `Framebuffer` avoids running an active Zink Vulkan instance/queue for UI rendering while timing Vulkan compute or graphics workloads.

3. **`Vi2Layer` & `GSV1` Coexistence Protocol (`libounce/include/switch/display/native_window.h` & `framebuffer.h`):**
   - **Single-producer rule:** Only one producer presents to `nwindowGetDefault()`'s `Vi2Layer` at a time (`Framebuffer` or a `VkSwapchainKHR`).
   - **P0 Offscreen Vulkan (`KB-007`, `KB-008`, `KB-009`):** `OunceVK` creates `VkInstance`/`VkDevice` and renders to offscreen `VkImage`/`VkBuffer` targets without creating a `VK_NN_vi_surface` `VkSurfaceKHR` or `VkSwapchainKHR`. Therefore `OunceVK` never claims `Vi2Layer` presentation while `Framebuffer` stays open.
   - **P1 Onscreen Swapchain Handoff (`KB-021`, US-21):** Before creating a `VK_NN_vi_surface` swapchain, the UI closes `Framebuffer` (`framebufferClose`), unregistering the layer image and waiting for release. Before resuming `Framebuffer` after swapchain teardown, the swapchain/surface must be destroyed; if the Vulkan driver was shut down, `nwindowReleaseVi2Layer(nwindowGetDefault())` must be called first so the `GSV1` root closes cleanly before reopening GPU access.
   - **Exit hooks:** `libounce`'s `__appExit` weak-calls both `__nx_win_exit` and `__nx_gpu_exit` (exported by `libouncevk.a`).

## Verification Status

- **Host unit tests (`tests/coexistence_tests.cpp`, `tests/canvas_tests.cpp`):** Enforces `CoexistenceCoordinator` single-producer exclusivity, offscreen Vulkan coexistence, `VkResult != 0` UI survival, and `GSV1`/`Vi2Layer` release ordering.
- **NRO cross-build (`KaiBench.nro` via `ounce-devkit:latest`):** Verified `src/platform/ns2_main.cpp` compiles and links `framebufferCreate`, `framebufferBegin`, `framebufferEnd`, `framebufferClose`, `nwindowGetDefault`, `nwindowReleaseVi2Layer`, `vkCreateInstance`, `vkEnumeratePhysicalDevices`, and `vkDestroyInstance` into a single `KaiBench.nro` with zero symbol collisions.
- **Hardware execution:** Pending real Switch 2 hardware testing (not yet run on console).
