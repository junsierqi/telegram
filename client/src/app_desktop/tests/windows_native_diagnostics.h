#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace telegram_like::client::app_desktop {

enum class WindowsNativeAudioControl { Baseline, MainApartment, MainProvider, Invalid };
enum class WindowsNativeApplicationPhase { Constructed, Ready, AboutToQuit, ObjectDestroyed };

// Only explicit native test entry points enable this own-process diagnostic.
class WindowsNativeDiagnostics final {
public:
    explicit WindowsNativeDiagnostics(bool enabled, std::uint32_t startup_wait_ms = 30000) noexcept;
    ~WindowsNativeDiagnostics();

    WindowsNativeDiagnostics(const WindowsNativeDiagnostics&) = delete;
    WindowsNativeDiagnostics& operator=(const WindowsNativeDiagnostics&) = delete;

    void application_ready() noexcept;
    void observe_application_phase(WindowsNativeApplicationPhase phase) noexcept;
    [[nodiscard]] WindowsNativeAudioControl audio_lifetime_control() const noexcept;

private:
    struct State;
    std::unique_ptr<State> state_;
};

[[nodiscard]] int run_windows_native_diagnostics_control(std::string_view mode);

} // namespace telegram_like::client::app_desktop
