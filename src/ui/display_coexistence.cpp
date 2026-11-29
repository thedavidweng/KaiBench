#include "ui/display_coexistence.hpp"

#include <chrono>
#include <utility>

namespace kaibench::ui {

CoexistenceStatus CoexistenceCoordinator::acquire_ui_framebuffer() {
    if (layer_owner_ == LayerOwner::VulkanSwapchain ||
        vulkan_state_ == VulkanContextState::ActiveOffscreen) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (layer_owner_ == LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    layer_owner_ = LayerOwner::UiFramebuffer;
    vi2_layer_opened_ = true;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_ui_framebuffer() {
    if (layer_owner_ != LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    layer_owner_ = LayerOwner::None;
    needs_vi2_layer_release_ = vi2_layer_opened_;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::begin_vulkan_offscreen(std::int32_t vk_result) {
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    if (vk_result != 0) {
        vulkan_state_ = VulkanContextState::Unavailable;
        last_vk_error_ = vk_result;
        return CoexistenceStatus::VulkanUnavailable;
    }
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    last_vk_error_ = 0;
    vulkan_state_ = VulkanContextState::ActiveOffscreen;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::shutdown_vulkan() {
    if (layer_owner_ == LayerOwner::VulkanSwapchain) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (vulkan_state_ != VulkanContextState::ActiveOffscreen &&
        vulkan_state_ != VulkanContextState::ActiveSwapchain &&
        vulkan_state_ != VulkanContextState::Unavailable) {
        return CoexistenceStatus::InvalidTransition;
    }
    vulkan_state_ = VulkanContextState::Uninitialized;
    if (vi2_layer_opened_) {
        needs_vi2_layer_release_ = true;
    }
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::acquire_vulkan_swapchain() {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    if (needs_vi2_layer_release_) {
        return CoexistenceStatus::RequiresVi2LayerRelease;
    }
    layer_owner_ = LayerOwner::VulkanSwapchain;
    vi2_layer_opened_ = true;
    vulkan_state_ = VulkanContextState::ActiveSwapchain;
    last_vk_error_ = 0;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_vulkan_swapchain() {
    if (layer_owner_ != LayerOwner::VulkanSwapchain) {
        return CoexistenceStatus::InvalidTransition;
    }
    layer_owner_ = LayerOwner::None;
    vulkan_state_ = VulkanContextState::ActiveOffscreen;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::release_vi2_layer() {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::ProducerConflict;
    }
    vi2_layer_opened_ = false;
    needs_vi2_layer_release_ = false;
    return CoexistenceStatus::Ok;
}

CoexistenceStatus CoexistenceCoordinator::suspend_ui_for_gpu(
    const std::function<bool()>& close_framebuffer,
    const std::function<bool()>& release_layer,
    const std::function<std::int32_t()>& initialize_gpu) {
    if (layer_owner_ != LayerOwner::UiFramebuffer) {
        return CoexistenceStatus::InvalidTransition;
    }
    if (!close_framebuffer()) return CoexistenceStatus::PlatformError;
    release_ui_framebuffer();
    if (!release_layer()) return CoexistenceStatus::PlatformError;
    release_vi2_layer();
    return begin_vulkan_offscreen(initialize_gpu());
}

CoexistenceStatus CoexistenceCoordinator::resume_ui_after_gpu(
    const std::function<void()>& destroy_gpu,
    const std::function<bool()>& release_layer,
    const std::function<bool()>& open_framebuffer) {
    if (layer_owner_ != LayerOwner::None) {
        return CoexistenceStatus::InvalidTransition;
    }
    destroy_gpu();
    if (vulkan_state_ != VulkanContextState::Uninitialized) shutdown_vulkan();
    if (!release_layer()) return CoexistenceStatus::PlatformError;
    release_vi2_layer();
    if (!open_framebuffer()) return CoexistenceStatus::PlatformError;
    return acquire_ui_framebuffer();
}

namespace {

std::uint64_t default_monotonic_ns() noexcept {
    const auto tp = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(tp).count());
}

}  // namespace

GpuHandoffController::GpuHandoffController(std::uint64_t countdown_ns, ClockFn clock_fn)
    : countdown_ns_(countdown_ns),
      clock_fn_(clock_fn ? std::move(clock_fn) : ClockFn(default_monotonic_ns)) {}

void GpuHandoffController::reset() {
    std::lock_guard<std::mutex> lk(mtx_);
    phase_ = Phase::Idle;
    countdown_start_ns_ = 0ULL;
    backend_.reset();
    cv_.notify_all();
}

void GpuHandoffController::abort() {
    std::lock_guard<std::mutex> lk(mtx_);
    phase_ = Phase::Aborted;
    backend_.reset();
    cv_.notify_all();
}

std::shared_ptr<gpu::IGpuBackend> GpuHandoffController::wait_for_gpu_phase(
    const std::atomic<bool>& cancel_flag) {
    if (cancel_flag.load(std::memory_order_acquire)) {
        return nullptr;
    }

    std::unique_lock<std::mutex> lk(mtx_);
    if (phase_ == Phase::Aborted) {
        return nullptr;
    }
    backend_.reset();
    phase_ = Phase::PendingStart;
    countdown_start_ns_ = 0ULL;

    while (phase_ == Phase::PendingStart || phase_ == Phase::CountingDown ||
           phase_ == Phase::Suspending) {
        if (phase_ != Phase::Suspending && cancel_flag.load(std::memory_order_acquire)) {
            phase_ = Phase::Cancelled;
            backend_.reset();
            return nullptr;
        }
        cv_.wait_for(lk, std::chrono::milliseconds(10));
    }

    if (phase_ == Phase::Completed && !cancel_flag.load(std::memory_order_acquire)) {
        return std::move(backend_);
    }
    backend_.reset();
    return nullptr;
}

GpuHandoffAction GpuHandoffController::step_main_thread(AppState& state,
                                                        bench::BenchmarkRunner& runner,
                                                        const SuspendFn& suspend_and_init) {
    std::unique_lock<std::mutex> lk(mtx_);

    if (phase_ != Phase::PendingStart && phase_ != Phase::CountingDown) {
        if (state.gpu_handoff_notice.has_value()) {
            state.gpu_handoff_notice.reset();
            state.pending_gpu_handoff_start_now = false;
        }
        return GpuHandoffAction::Idle;
    }

    if (state.pending_cancel_request || runner.snapshot_progress().cancel_requested) {
        state.pending_cancel_request = false;
        state.pending_gpu_handoff_start_now = false;
        state.gpu_handoff_notice.reset();
        runner.request_cancel();
        backend_.reset();
        phase_ = Phase::Cancelled;
        cv_.notify_all();
        return GpuHandoffAction::Cancelled;
    }

    const std::uint64_t now = clock_fn_();
    if (phase_ == Phase::PendingStart) {
        countdown_start_ns_ = now;
        phase_ = Phase::CountingDown;
        state.pending_gpu_handoff_start_now = false;
        if (countdown_ns_ > 0ULL) {
            state.gpu_handoff_notice =
                GpuHandoffNotice{static_cast<double>(countdown_ns_) / 1e9};
            return GpuHandoffAction::Countdown;
        }
    }

    const std::uint64_t elapsed_ns =
        (now >= countdown_start_ns_) ? (now - countdown_start_ns_) : 0ULL;
    if (!state.pending_gpu_handoff_start_now && elapsed_ns < countdown_ns_) {
        const std::uint64_t rem_ns = countdown_ns_ - elapsed_ns;
        state.gpu_handoff_notice = GpuHandoffNotice{static_cast<double>(rem_ns) / 1e9};
        return GpuHandoffAction::Countdown;
    }

    state.pending_gpu_handoff_start_now = false;
    state.gpu_handoff_notice.reset();
    phase_ = Phase::Suspending;
    lk.unlock();

    std::shared_ptr<gpu::IGpuBackend> created_backend;
    const bool ok = suspend_and_init ? suspend_and_init(created_backend) : false;

    lk.lock();
    if (ok && created_backend != nullptr) {
        backend_ = std::move(created_backend);
        phase_ = Phase::Completed;
        cv_.notify_all();
        return GpuHandoffAction::HandedOff;
    }

    backend_.reset();
    phase_ = Phase::Failed;
    cv_.notify_all();
    return GpuHandoffAction::Failed;
}

bool GpuHandoffController::is_waiting_in_countdown() const noexcept {
    std::lock_guard<std::mutex> lk(mtx_);
    return phase_ == Phase::PendingStart || phase_ == Phase::CountingDown;
}

}  // namespace kaibench::ui
