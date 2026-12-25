#include "app_desktop/tests/windows_native_diagnostics.h"

#if defined(_WIN32) && defined(_MSC_VER) && defined(_M_X64)
#include <Windows.h>
#include <Psapi.h>
#include <objbase.h>

namespace telegram_like::client::app_desktop {
namespace {
constexpr unsigned max_frames = 32;
constexpr LONG max_exception_events = 64;
volatile LONG reporting_exception = 0;
volatile LONG exception_events = 0;
thread_local bool reading_diagnostic_frame = false;

// Fault reporting uses fixed buffers and raw writes, without Qt, heap or stream locks.
struct Line {
    char bytes[1024]{};
    DWORD size = 0;

    void text(const char* value) noexcept {
        while (*value && size + 1 < sizeof(bytes)) {
            const auto character = static_cast<unsigned char>(*value++);
            bytes[size++] = character >= 32 && character < 127 ? char(character) : '?';
        }
    }

    void hex(ULONG64 value) noexcept {
        text("0x");
        bool started = false;
        for (int shift = 60; shift >= 0; shift -= 4) {
            const auto digit = unsigned((value >> shift) & 15);
            if (digit || started || shift == 0) {
                started = true;
                const char character[]{"0123456789ABCDEF"[digit], '\0'};
                text(character);
            }
        }
    }

    void write() noexcept {
        bytes[size++] = '\n';
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), bytes, size, &written, nullptr);
    }
};

void unavailable(const char* operation, DWORD error) noexcept {
    Line line;
    line.text("[windows-native] unavailable=");
    line.text(operation);
    line.text(" error=");
    line.hex(error);
    line.write();
}

void frame_line(const char* reason, unsigned index, DWORD thread_id, ULONG64 pc) noexcept {
    Line line;
    line.text("[windows-native] stack-frame reason=");
    line.text(reason);
    line.text(" thread=");
    line.hex(thread_id);
    line.text(" index=");
    line.hex(index);
    line.text(" pc=");
    line.hex(pc);
    MEMORY_BASIC_INFORMATION memory{};
    if (VirtualQuery(reinterpret_cast<const void*>(pc), &memory, sizeof(memory))) {
        const auto base = reinterpret_cast<ULONG64>(memory.AllocationBase);
        line.text(" module-base=");
        line.hex(base);
        line.text(" rva=");
        line.hex(pc - base);
        char module[MAX_PATH]{};
        // Query the mapping rather than acquiring the loader's module-list lock.
        const auto length = K32GetMappedFileNameA(GetCurrentProcess(),
            reinterpret_cast<void*>(pc), module, MAX_PATH);
        if (length && length < MAX_PATH) {
            const char* name = module;
            for (const char* cursor = module; *cursor; ++cursor) {
                if (*cursor == '\\' || *cursor == '/') {
                    name = cursor + 1;
                }
            }
            line.text(" module=");
            line.text(name);
        }
    }
    line.write();
}

// A stale/unreadable diagnostic frame ends the sample. This guard never encloses
// product execution and never changes the original exception's dispatch.
bool unwind_frame(CONTEXT* context) noexcept {
    __try {
        const auto previous_pc = context->Rip;
        const auto previous_sp = context->Rsp;
        DWORD64 image_base = 0;
        const auto function = RtlLookupFunctionEntry(context->Rip, &image_base, nullptr);
        if (function) {
            void* handler_data = nullptr;
            DWORD64 establisher_frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, context->Rip, function, context,
                &handler_data, &establisher_frame, nullptr);
        } else {
            DWORD64 return_address = 0;
            SIZE_T read = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(context->Rsp),
                    &return_address, sizeof(return_address), &read) || read != sizeof(return_address)) {
                return false;
            }
            context->Rip = return_address;
            context->Rsp += sizeof(return_address);
        }
        return context->Rip && (context->Rip != previous_pc || context->Rsp != previous_sp);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void stack_sample(const char* reason, DWORD thread_id, CONTEXT context) noexcept {
    for (unsigned index = 0; index < max_frames && context.Rip; ++index) {
        frame_line(reason, index, thread_id, context.Rip);
        reading_diagnostic_frame = true;
        const auto unwound = unwind_frame(&context);
        reading_diagnostic_frame = false;
        if (!unwound) {
            break;
        }
    }
}

LONG CALLBACK observe_exception(EXCEPTION_POINTERS* exception) noexcept {
    if (reading_diagnostic_frame || !exception || !exception->ExceptionRecord || !exception->ContextRecord
        || exception->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION
        || InterlockedCompareExchange(&reporting_exception, 1, 0) != 0) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (InterlockedIncrement(&exception_events) <= max_exception_events) {
        Line line;
        line.text("[windows-native] first-chance-access-violation code=");
        line.hex(exception->ExceptionRecord->ExceptionCode);
        line.text(" thread=");
        line.hex(GetCurrentThreadId());
        line.text(" exception-pc=");
        line.hex(reinterpret_cast<ULONG_PTR>(exception->ExceptionRecord->ExceptionAddress));
        line.text(" parameters=");
        line.hex(exception->ExceptionRecord->NumberParameters);
        if (exception->ExceptionRecord->NumberParameters >= 2) {
            line.text(" access=");
            line.hex(exception->ExceptionRecord->ExceptionInformation[0]);
            line.text(" address=");
            line.hex(exception->ExceptionRecord->ExceptionInformation[1]);
        }
        line.text(" dispatch=continue-search");
        line.write();
        stack_sample("first-chance-av", GetCurrentThreadId(), *exception->ContextRecord);
    }
    InterlockedExchange(&reporting_exception, 0);
    return EXCEPTION_CONTINUE_SEARCH;
}

void install_process_handler() noexcept {
    // The callback has no object captures and its code lives in the EXE. Keep it
    // until process exit so late Qt/DLL teardown is covered after local RAII ends.
    static const auto handler = AddVectoredExceptionHandler(1, observe_exception);
    if (!handler) {
        unavailable("exception-handler", GetLastError());
    }
}

WindowsNativeAudioControl selected_audio_control() noexcept {
    wchar_t value[32]{};
    const auto length = GetEnvironmentVariableW(L"TELEGRAM_NATIVE_AUDIO_LIFETIME_CONTROL", value, 32);
    if (!length) {
        return WindowsNativeAudioControl::Baseline;
    }
    if (length >= 32) {
        return WindowsNativeAudioControl::Invalid;
    }
    const std::wstring_view selection(value, length);
    if (selection == L"baseline") {
        return WindowsNativeAudioControl::Baseline;
    }
    if (selection == L"main-apartment") {
        return WindowsNativeAudioControl::MainApartment;
    }
    if (selection == L"main-provider") {
        return WindowsNativeAudioControl::MainProvider;
    }
    return WindowsNativeAudioControl::Invalid;
}

__declspec(noinline) void raise_control_exception(ULONG_PTR access = 0, DWORD parameters = 2) {
    const ULONG_PTR information[]{access, 0};
    RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, parameters, information);
}

void handled_control_exception(ULONG_PTR access = 0, DWORD parameters = 2) {
    __try {
        raise_control_exception(access, parameters);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // The outer application handler, not the diagnostic callback, handles it.
    }
}
} // namespace

struct WindowsNativeDiagnostics::State {
    HANDLE ready = nullptr;
    HANDLE main_thread = nullptr;
    HANDLE worker = nullptr;
    DWORD main_thread_id = GetCurrentThreadId();
    DWORD startup_wait_ms = 30000;
    WindowsNativeAudioControl audio_control = WindowsNativeAudioControl::Baseline;
    bool apartment_initialized = false;
    unsigned reported_phases = 0;

    explicit State(std::uint32_t wait_ms) noexcept : startup_wait_ms(wait_ms) {
        audio_control = selected_audio_control();
        if (audio_control == WindowsNativeAudioControl::Invalid) {
            unavailable("audio-control-selection", ERROR_INVALID_PARAMETER);
            return;
        }
        if (audio_control == WindowsNativeAudioControl::MainApartment) {
            const auto result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            if (FAILED(result)) {
                unavailable("audio-control-apartment", static_cast<DWORD>(result));
                audio_control = WindowsNativeAudioControl::Invalid;
                return;
            }
            apartment_initialized = true;
        }
        main_thread = OpenThread(THREAD_GET_CONTEXT | THREAD_SUSPEND_RESUME | THREAD_QUERY_INFORMATION,
            FALSE, main_thread_id);
        ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!main_thread || !ready) {
            unavailable("startup-handles", GetLastError());
            return;
        }
        worker = CreateThread(nullptr, 0, monitor_startup, this, 0, nullptr);
        if (!worker) {
            unavailable("startup-worker", GetLastError());
        }
    }

    ~State() {
        if (ready) {
            SetEvent(ready);
        }
        if (worker) {
            WaitForSingleObject(worker, INFINITE);
            CloseHandle(worker);
        }
        if (main_thread) {
            CloseHandle(main_thread);
        }
        if (ready) {
            CloseHandle(ready);
        }
        if (apartment_initialized) {
            CoUninitialize();
        }
    }

    static DWORD WINAPI monitor_startup(void* value) noexcept {
        const auto state = static_cast<State*>(value);
        if (WaitForSingleObject(state->ready, state->startup_wait_ms) != WAIT_TIMEOUT) {
            return 0;
        }
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (SuspendThread(state->main_thread) == DWORD(-1)) {
            unavailable("suspend-owned-main", GetLastError());
            return 0;
        }
        const auto captured = GetThreadContext(state->main_thread, &context);
        const auto capture_error = captured ? ERROR_SUCCESS : GetLastError();
        // No output, module lookup or unwind while the owner is suspended.
        const auto resumed = ResumeThread(state->main_thread);
        if (resumed == DWORD(-1)) {
            unavailable("resume-owned-main", GetLastError());
            return 0;
        }
        if (!captured) {
            unavailable("owned-main-context", capture_error);
            return 0;
        }
        Line line;
        line.text("[windows-native] startup-stall-sample owned-main-resumed=1 wait-ms=");
        line.hex(state->startup_wait_ms);
        line.write();
        stack_sample("startup-stall", state->main_thread_id, context);
        return 0;
    }
};

WindowsNativeDiagnostics::WindowsNativeDiagnostics(bool enabled, std::uint32_t startup_wait_ms) noexcept {
    if (enabled) {
        install_process_handler();
        try {
            state_ = std::make_unique<State>(startup_wait_ms);
        } catch (...) {
            unavailable("startup-state-allocation", ERROR_NOT_ENOUGH_MEMORY);
        }
    }
}

WindowsNativeDiagnostics::~WindowsNativeDiagnostics() = default;

void WindowsNativeDiagnostics::application_ready() noexcept {
    if (state_ && state_->ready) {
        SetEvent(state_->ready);
    }
}

WindowsNativeAudioControl WindowsNativeDiagnostics::audio_lifetime_control() const noexcept {
    return state_ ? state_->audio_control : WindowsNativeAudioControl::Baseline;
}

void WindowsNativeDiagnostics::observe_application_phase(WindowsNativeApplicationPhase phase) noexcept {
    if (!state_) {
        return;
    }
    const char* name = nullptr;
    switch (phase) {
    case WindowsNativeApplicationPhase::Constructed:
        name = "application-constructed";
        break;
    case WindowsNativeApplicationPhase::Ready:
        name = "application-ready";
        break;
    case WindowsNativeApplicationPhase::AboutToQuit:
        name = "application-about-to-quit";
        break;
    case WindowsNativeApplicationPhase::ObjectDestroyed:
        name = "application-object-destroyed";
        break;
    default:
        return;
    }
    const auto mask = 1u << static_cast<unsigned>(phase);
    if (state_->reported_phases & mask) {
        return;
    }
    state_->reported_phases |= mask;
    // Ordinary application callbacks only. Never query COM in observe_exception.
    APTTYPE type = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
    const auto result = CoGetApartmentType(&type, &qualifier);
    Line line;
    line.text("[windows-native] application-phase=");
    line.text(name);
    line.text(" thread=");
    line.hex(GetCurrentThreadId());
    line.text(" owner-thread=");
    line.hex(state_->main_thread_id);
    line.text(" com-result=");
    line.hex(static_cast<DWORD>(result));
    line.text(" apartment=");
    line.hex(static_cast<DWORD>(type));
    line.text(" qualifier=");
    line.hex(static_cast<DWORD>(qualifier));
    line.text(" audio-control=");
    switch (state_->audio_control) {
    case WindowsNativeAudioControl::MainApartment:
        line.text("main-apartment");
        break;
    case WindowsNativeAudioControl::MainProvider:
        line.text("main-provider");
        break;
    default:
        line.text("baseline");
        break;
    }
    line.write();
}

int run_windows_native_diagnostics_control(std::string_view mode) {
    if (mode != "normal" && mode != "disabled" && mode != "handled-av"
        && mode != "handled-write-av" && mode != "handled-execute-av" && mode != "handled-short-av"
        && mode != "unhandled-av" && mode != "disabled-av" && mode != "startup-stall") {
        return 2;
    }
    const bool enabled = mode != "disabled" && mode != "disabled-av";
    // Fault fixtures must not open a desktop error-reporting dialog.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    WindowsNativeDiagnostics diagnostics(enabled, mode == "startup-stall" ? 50 : 30000);
    if (mode == "startup-stall") {
        Sleep(250);
    }
    diagnostics.application_ready();
    if (mode == "handled-av") {
        handled_control_exception();
    } else if (mode == "handled-write-av") {
        handled_control_exception(1);
    } else if (mode == "handled-execute-av") {
        handled_control_exception(8);
    } else if (mode == "handled-short-av") {
        handled_control_exception(0, 0);
    } else if (mode == "unhandled-av" || mode == "disabled-av") {
        raise_control_exception();
        return 91;
    }
    return 0;
}

} // namespace telegram_like::client::app_desktop

#else
namespace telegram_like::client::app_desktop {
struct WindowsNativeDiagnostics::State {};
WindowsNativeDiagnostics::WindowsNativeDiagnostics(bool, std::uint32_t) noexcept {}
WindowsNativeDiagnostics::~WindowsNativeDiagnostics() = default;
void WindowsNativeDiagnostics::application_ready() noexcept {}
void WindowsNativeDiagnostics::observe_application_phase(WindowsNativeApplicationPhase) noexcept {}
WindowsNativeAudioControl WindowsNativeDiagnostics::audio_lifetime_control() const noexcept {
    return WindowsNativeAudioControl::Baseline;
}
int run_windows_native_diagnostics_control(std::string_view) { return 2; }
} // namespace telegram_like::client::app_desktop
#endif
