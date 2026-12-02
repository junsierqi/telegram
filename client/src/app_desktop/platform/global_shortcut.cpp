#include "app_desktop/platform/global_shortcut.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <system_error>
#include <utility>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {

using Key = std::uint32_t;
using Keys = std::vector<Key>;
constexpr Key mouse_base = 0x10000;
constexpr Key extended_key = 0x100000;
constexpr std::size_t shortcut_limit = 4;

bool mouse_key(Key key) {
    return key >= mouse_base + 2 && key <= mouse_base + 27;
}

bool valid_key(Key key) {
    const auto code = key & 0xff;
    return mouse_key(key) || ((key & ~(extended_key | 0xffu)) == 0 && code >= 8 && code <= 254);
}

QByteArray serialize_keys(const Keys& keys) {
    if (keys.empty()) {
        return {};
    }
    QJsonArray values;
    for (const auto key : keys) {
        values.append(static_cast<int>(key));
    }
    return QJsonDocument(QJsonObject{{"version", 1}, {"platform", "windows"}, {"keys", values}})
        .toJson(QJsonDocument::Compact);
}

bool deserialize_keys(const QByteArray& serialized, Keys& keys) {
    keys.clear();
    if (serialized.isEmpty()) {
        return true;
    }
    if (serialized.size() > 512) {
        return false;
    }
    const auto document = QJsonDocument::fromJson(serialized);
    const auto object = document.object();
    if (!document.isObject() || object.value("version") != QJsonValue(1) ||
        object.value("platform") != QJsonValue("windows") || !object.value("keys").isArray()) {
        return false;
    }
    const auto values = object.value("keys").toArray();
    if (values.isEmpty() || values.size() > static_cast<qsizetype>(shortcut_limit)) {
        return false;
    }
    std::set<Key> unique;
    for (const auto value : values) {
        const double number = value.toDouble(-1);
        if (!value.isDouble() || !std::isfinite(number) || number < 0 || number > extended_key + 254 ||
            std::floor(number) != number || !valid_key(static_cast<Key>(number)) ||
            !unique.insert(static_cast<Key>(number)).second) {
            return false;
        }
        keys.push_back(static_cast<Key>(number));
    }
    return true;
}

QString key_text(Key key) {
    if (mouse_key(key)) {
        return QStringLiteral("Mouse %1").arg(key - mouse_base);
    }
    const auto code = key & 0xff;
#ifdef Q_OS_WIN
    const auto scan = MapVirtualKeyW(code, MAPVK_VK_TO_VSC_EX);
    const auto parameter = static_cast<LONG>((scan & 0xff) << 16) | ((key & extended_key) ? (1L << 24) : 0);
    wchar_t name[128]{};
    const int length = GetKeyNameTextW(parameter, name, 128);
    if (length > 0) {
        return QString::fromWCharArray(name, length);
    }
#endif
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) {
        return QString(QChar(static_cast<ushort>(code)));
    }
    if (code >= 0x70 && code <= 0x87) {
        return QStringLiteral("F%1").arg(code - 0x6f);
    }
    switch (code) {
    case 0x20:
        return QStringLiteral("Space");
    case 0x10:
    case 0xa0:
    case 0xa1:
        return QStringLiteral("Shift");
    case 0x11:
    case 0xa2:
    case 0xa3:
        return QStringLiteral("Ctrl");
    case 0x12:
    case 0xa4:
    case 0xa5:
        return QStringLiteral("Alt");
    case 0x5b:
    case 0x5c:
        return QStringLiteral("Win");
    default:
        return QStringLiteral("Key %1").arg(key);
    }
}

QString keys_text(const Keys& keys) {
    QStringList names;
    for (const auto key : keys) {
        names.push_back(key_text(key));
    }
    return names.join(QStringLiteral(" + "));
}

#ifdef Q_OS_WIN
class ShortcutHooks final {
public:
    using Callback = std::function<void(Key, bool)>;

    ShortcutHooks() {
        std::promise<bool> ready;
        auto result = ready.get_future();
        thread_ = std::thread([this, ready = std::move(ready)]() mutable {
            current_ = this;
            thread_id_ = GetCurrentThreadId();
            MSG message{};
            PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
            const auto module = GetModuleHandleW(nullptr);
            const auto keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_event, module, 0);
            const auto mouse = SetWindowsHookExW(WH_MOUSE_LL, mouse_event, module, 0);
            ready.set_value(keyboard && mouse);
            if (keyboard && mouse) {
                while (GetMessageW(&message, nullptr, 0, 0) > 0) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
            }
            if (keyboard) {
                UnhookWindowsHookEx(keyboard);
            }
            if (mouse) {
                UnhookWindowsHookEx(mouse);
            }
            current_ = nullptr;
        });
        started_ = result.get();
    }

    ~ShortcutHooks() {
        if (thread_.joinable()) {
            PostThreadMessageW(thread_id_, WM_QUIT, 0, 0);
            thread_.join();
        }
    }

    bool started() const {
        return started_;
    }

    std::uint64_t subscribe(Keys keys, bool recording, Callback callback) {
        const std::lock_guard lock(mutex_);
        const auto id = ++next_id_;
        observers_.emplace(id, Observer{std::move(keys), recording, std::move(callback)});
        return id;
    }

    void unsubscribe(std::uint64_t id) {
        const std::lock_guard lock(mutex_);
        observers_.erase(id);
    }

    void reconcile(const Keys& keys, const std::set<Key>& held) {
        const std::lock_guard lock(mutex_);
        for (const auto key : keys) {
            if (held.contains(key)) {
                down_.insert(key);
            } else {
                down_.erase(key);
            }
        }
    }

    std::set<Key> down(const Keys& keys) {
        const std::lock_guard lock(mutex_);
        std::set<Key> result;
        for (const auto key : keys) {
            if (down_.contains(key)) {
                result.insert(key);
            }
        }
        return result;
    }

private:
    struct Observer {
        Keys keys;
        bool recording;
        Callback callback;
    };

    void process(Key key, bool down) {
        std::vector<Callback> callbacks;
        {
            const std::lock_guard lock(mutex_);
            if (down) {
                down_.insert(key);
            } else {
                down_.erase(key);
            }
            for (const auto& [id, observer] : observers_) {
                if (observer.recording ||
                    std::find(observer.keys.begin(), observer.keys.end(), key) != observer.keys.end()) {
                    callbacks.push_back(observer.callback);
                }
            }
        }
        for (const auto& callback : callbacks) {
            callback(key, down);
        }
    }

    static LRESULT CALLBACK keyboard_event(int code, WPARAM message, LPARAM data) {
        if (code == HC_ACTION && current_) {
            const auto* event = reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
            if (valid_key(event->vkCode)) {
                const auto key = event->vkCode | ((event->flags & LLKHF_EXTENDED) ? extended_key : 0);
                current_->process(key, message == WM_KEYDOWN || message == WM_SYSKEYDOWN);
            }
        }
        return CallNextHookEx(nullptr, code, message, data);
    }

    static LRESULT CALLBACK mouse_event(int code, WPARAM message, LPARAM data) {
        if (code == HC_ACTION && current_) {
            Key key = 0;
            bool down = false;
            switch (message) {
            case WM_RBUTTONDOWN:
            case WM_RBUTTONUP:
                key = mouse_base + 2;
                down = message == WM_RBUTTONDOWN;
                break;
            case WM_MBUTTONDOWN:
            case WM_MBUTTONUP:
                key = mouse_base + 3;
                down = message == WM_MBUTTONDOWN;
                break;
            case WM_XBUTTONDOWN:
            case WM_XBUTTONUP: {
                const auto* event = reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
                const auto button = HIWORD(event->mouseData);
                if (button >= 1 && button <= 24) {
                    key = mouse_base + 3 + button;
                    down = message == WM_XBUTTONDOWN;
                }
                break;
            }
            default:
                break;
            }
            if (key) {
                current_->process(key, down);
            }
        }
        return CallNextHookEx(nullptr, code, message, data);
    }

    static thread_local ShortcutHooks* current_;
    std::thread thread_;
    DWORD thread_id_ = 0;
    bool started_ = false;
    std::mutex mutex_;
    std::set<Key> down_;
    std::map<std::uint64_t, Observer> observers_;
    std::uint64_t next_id_ = 0;
};

thread_local ShortcutHooks* ShortcutHooks::current_ = nullptr;

std::shared_ptr<ShortcutHooks> shared_hooks() {
    static std::mutex mutex;
    static std::weak_ptr<ShortcutHooks> shared;
    const std::lock_guard lock(mutex);
    auto hooks = shared.lock();
    if (!hooks) {
        try {
            hooks = std::make_shared<ShortcutHooks>();
        } catch (const std::system_error&) {
            return nullptr;
        }
        if (hooks->started()) {
            shared = hooks;
        }
    }
    return hooks->started() ? hooks : nullptr;
}
#endif

} // namespace

struct NativeGlobalShortcut::State {
    explicit State(NativeGlobalShortcut* owner, bool synthetic) : owner(owner), synthetic(synthetic) {
    }

    ~State() {
        disconnect_hooks();
    }

    void disconnect_hooks() {
#ifdef Q_OS_WIN
        if (hooks && subscription) {
            hooks->unsubscribe(subscription);
        }
        subscription = 0;
        hooks.reset();
#endif
    }

    bool configure() {
        configured = false;
        ++generation;
#ifdef Q_OS_WIN
        if (hooks && subscription) {
            hooks->unsubscribe(subscription);
            subscription = 0;
        }
        if (!synthetic && (enabled || recording)) {
            if (!hooks) {
                hooks = shared_hooks();
            }
            if (!hooks || !QCoreApplication::instance()) {
                hooks.reset();
                return false;
            }
            const QPointer guard(owner);
            const auto revision = generation;
            subscription = hooks->subscribe(keys, recording, [guard, revision](Key key, bool down) {
                QMetaObject::invokeMethod(
                    QCoreApplication::instance(),
                    [guard, revision, key, down] {
                        if (guard && guard->state_->generation == revision) {
                            guard->state_->process(key, down);
                        }
                    },
                    Qt::QueuedConnection);
            });
        } else if (!synthetic) {
            hooks.reset();
        }
#endif
        down.clear();
        if (synthetic) {
            for (const auto key : keys) {
                if (preview_down.contains(key)) {
                    down.insert(key);
                }
            }
        }
#ifdef Q_OS_WIN
        else if (hooks) {
            down = hooks->down(keys);
        }
#endif
        armed = down.empty();
#ifdef Q_OS_WIN
        configured = true;
#else
        configured = synthetic || !(enabled || recording);
#endif
        return configured;
    }

    void release_pressed() {
        const bool notify = std::exchange(pressed, false);
        press_age.invalidate();
        const auto callback = owner->pressed_changed;
        if (notify && callback) {
            callback(false);
        }
    }

    void finish_recording() {
        const auto result = serialize_keys(recorded);
        const auto callback = owner->recording_finished;
        recording = false;
        recorded.clear();
        released.clear();
        configure();
        const QPointer guard(owner);
        const auto changed = owner->recording_changed;
        if (changed) {
            changed(false);
        }
        if (guard && callback) {
            callback(result);
        }
    }

    void process(Key key, bool pressed_key) {
        if (pressed_key) {
            down.insert(key);
        } else {
            down.erase(key);
        }
        if (recording) {
            if (pressed_key) {
                recorded.erase(std::remove_if(recorded.begin(), recorded.end(),
                                              [&](Key recorded_key) {
                                                  return released.contains(recorded_key);
                                              }),
                               recorded.end());
                released.clear();
                if (std::find(recorded.begin(), recorded.end(), key) == recorded.end()) {
                    recorded.push_back(key);
                }
                if (recorded.size() == shortcut_limit) {
                    finish_recording();
                    return;
                }
                const auto callback = owner->recording_progress;
                const auto text = keys_text(recorded);
                if (callback) {
                    callback(text);
                }
            } else if (std::find(recorded.begin(), recorded.end(), key) != recorded.end()) {
                released.insert(key);
                if (released.size() == recorded.size()) {
                    finish_recording();
                }
            }
            return;
        }
        // Coalesce delayed watcher events against current held keys. A press
        // queued while the UI was busy must not open an already released chord.
        if (synthetic) {
            down.clear();
            for (const auto wanted : keys) {
                if (preview_down.contains(wanted)) {
                    down.insert(wanted);
                }
            }
        }
#ifdef Q_OS_WIN
        else if (hooks) {
            down = hooks->down(keys);
        }
#endif
        if (!armed) {
            armed = down.empty();
            return;
        }
        const bool next = enabled && !keys.empty() && std::all_of(keys.begin(), keys.end(), [&](Key wanted) {
                              return down.contains(wanted);
                          });
        if (next != pressed) {
            pressed = next;
            if (next) {
                press_age.start();
            } else {
                press_age.invalidate();
            }
            const auto callback = owner->pressed_changed;
            if (callback) {
                callback(next);
            }
        }
    }

    NativeGlobalShortcut* owner;
    bool synthetic = false;
    bool enabled = false;
    bool configured = true;
    bool recording = false;
    bool pressed = false;
    bool armed = true;
    std::uint64_t generation = 0;
    QElapsedTimer press_age;
    Keys keys;
    Keys recorded;
    std::set<Key> released;
    std::set<Key> down;
    std::set<Key> preview_down;
#ifdef Q_OS_WIN
    std::shared_ptr<ShortcutHooks> hooks;
    std::uint64_t subscription = 0;
#endif
};

NativeGlobalShortcut::NativeGlobalShortcut(bool synthetic, QObject* parent)
    : QObject(parent), state_(std::make_unique<State>(this, synthetic)) {
}

NativeGlobalShortcut::~NativeGlobalShortcut() = default;

bool NativeGlobalShortcut::available() const {
#ifdef Q_OS_WIN
    return true;
#else
    return state_->synthetic;
#endif
}

bool NativeGlobalShortcut::set_enabled(bool enabled) {
    if (state_->enabled == enabled && state_->configured) {
        return true;
    }
    state_->enabled = enabled;
    const bool ready = state_->configure();
    if (!ready) {
        state_->enabled = false;
        state_->configure();
    }
    state_->release_pressed();
    return ready;
}

bool NativeGlobalShortcut::set_shortcut(const QByteArray& serialized) {
    Keys keys;
    if (!deserialize_keys(serialized, keys)) {
        return false;
    }
    if (keys == state_->keys && state_->configured) {
        return true;
    }
    state_->keys = std::move(keys);
    const bool ready = state_->configure();
    state_->release_pressed();
    return ready;
}

QByteArray NativeGlobalShortcut::shortcut() const {
    return serialize_keys(state_->keys);
}

QString NativeGlobalShortcut::shortcut_text() const {
    return keys_text(state_->keys);
}

bool NativeGlobalShortcut::begin_recording() {
    if (!available()) {
        return false;
    }
    state_->recording = true;
    state_->recorded.clear();
    state_->released.clear();
    const bool ready = state_->configure();
    if (!ready) {
        state_->recording = false;
        state_->configure();
    }
    const QPointer guard(this);
    const auto changed = recording_changed;
    state_->release_pressed();
    if (guard && ready && changed) {
        changed(true);
    }
    return ready;
}

void NativeGlobalShortcut::cancel_recording() {
    if (!state_->recording) {
        return;
    }
    const bool was_recording = state_->recording;
    const auto changed = recording_changed;
    state_->recording = false;
    state_->recorded.clear();
    state_->released.clear();
    state_->configure();
    if (was_recording && changed) {
        changed(false);
    }
}

bool NativeGlobalShortcut::recording() const {
    return state_->recording;
}

void NativeGlobalShortcut::poll_release() {
#ifdef Q_OS_WIN
    auto& state = *state_;
    if (state.synthetic || !state.pressed || state.recording || !state.press_age.isValid() ||
        state.press_age.elapsed() < 250) {
        return;
    }
    // The OS updates asynchronous key state after the low-level callback.
    // This delayed check only closes a stale press; hook events still open it.
    std::set<Key> held;
    for (const auto key : state.keys) {
        int virtual_key = static_cast<int>(key & 0xff);
        if (mouse_key(key)) {
            switch (key - mouse_base) {
            case 2:
                virtual_key = VK_RBUTTON;
                break;
            case 3:
                virtual_key = VK_MBUTTON;
                break;
            case 4:
                virtual_key = VK_XBUTTON1;
                break;
            case 5:
                virtual_key = VK_XBUTTON2;
                break;
            default:
                if (state.down.contains(key)) {
                    held.insert(key);
                }
                continue;
            }
        }
        const bool pressed = (GetAsyncKeyState(virtual_key) & 0x8000) != 0;
        // Mouse button swapping affects logical messages, while this API reads
        // physical buttons. The fallback must only release a definite key-up.
        const bool swapped_primary = key == mouse_base + 2 && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        if (pressed || swapped_primary) {
            held.insert(key);
        }
    }
    if (held.size() == state.keys.size()) {
        return;
    }
    if (state.hooks) {
        state.hooks->reconcile(state.keys, held);
    }
    state.down = std::move(held);
    state.armed = true;
    state.release_pressed();
#endif
}

bool NativeGlobalShortcut::feed_preview_key(std::uint32_t key, bool down, bool queued) {
    if (!state_->synthetic || !valid_key(key)) {
        return false;
    }
    if (down) {
        state_->preview_down.insert(key);
    } else {
        state_->preview_down.erase(key);
    }
    if (queued) {
        const QPointer guard(this);
        const auto generation = state_->generation;
        QMetaObject::invokeMethod(
            this,
            [guard, generation, key, down] {
                if (guard && guard->state_->generation == generation) {
                    guard->state_->process(key, down);
                }
            },
            Qt::QueuedConnection);
    } else {
        state_->process(key, down);
    }
    return true;
}

} // namespace telegram_like::client::app_desktop
