#include "app_desktop/platform/global_shortcut.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>

#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using telegram_like::client::app_desktop::NativeGlobalShortcut;

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

QByteArray chord(std::initializer_list<int> keys) {
    QJsonArray values;
    for (const auto key : keys) {
        values.append(key);
    }
    return QJsonDocument(QJsonObject{{"version", 1}, {"platform", "windows"}, {"keys", values}})
        .toJson(QJsonDocument::Compact);
}
} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    try {
        if (argc > 1 && std::string_view(argv[1]) == "--platform-smoke") {
            for (int cycle = 0; cycle < 3; ++cycle) {
                NativeGlobalShortcut first, second;
                require(first.available() && first.set_enabled(true) && second.set_enabled(true),
                        "The native hook worker could not initialize");
                require(!first.feed_preview_key('A', true), "Production monitoring accepted synthetic input");
                require(first.set_enabled(false) && second.set_enabled(false),
                        "The shared native hook worker could not stop");
            }
            std::cout << "[ok] native hook worker initialization, sharing and shutdown without input injection\n";
            return 0;
        }
        NativeGlobalShortcut shortcut(true);
        std::vector<bool> transitions;
        shortcut.pressed_changed = [&](bool pressed) {
            transitions.push_back(pressed);
        };
        require(shortcut.available() && shortcut.set_shortcut(chord({0xa2, 0x20})) && shortcut.set_enabled(true),
                "The synthetic shortcut could not start");
        require(!shortcut.shortcut_text().isEmpty(), "The chosen shortcut has no display name");
        shortcut.feed_preview_key(0xa2, true);
        require(transitions.empty(), "An incomplete shortcut activated");
        shortcut.feed_preview_key(0x20, true);
        shortcut.feed_preview_key('X', true);
        shortcut.feed_preview_key('X', false);
        require(transitions == std::vector<bool>{true}, "An unrelated key altered the held shortcut");
        shortcut.cancel_recording();
        require(transitions == std::vector<bool>{true}, "Closing an idle recording page changed a held shortcut");
        shortcut.feed_preview_key(0x20, false);
        require(transitions == std::vector<bool>({true, false}), "Releasing a required key did not deactivate");
        shortcut.feed_preview_key(0xa2, false);
        const auto saved = shortcut.shortcut();
        require(!shortcut.set_shortcut("invalid") && shortcut.shortcut() == saved,
                "Malformed shortcut data replaced a working shortcut");
        require(!shortcut.set_shortcut(chord({0x20, 0x20})) && !shortcut.set_shortcut(chord({1})),
                "Duplicate or unsupported keys were accepted");
        QByteArray recorded;
        shortcut.recording_finished = [&](QByteArray value) {
            recorded = std::move(value);
        };
        require(shortcut.begin_recording(), "Recording could not start");
        shortcut.feed_preview_key(0xa2, true);
        shortcut.feed_preview_key('A', true);
        shortcut.feed_preview_key('A', false);
        shortcut.feed_preview_key('B', true);
        shortcut.feed_preview_key('B', false);
        require(recorded.isEmpty(), "Recording ended before all held keys were released");
        shortcut.feed_preview_key(0xa2, false);
        require(!shortcut.recording() && recorded == chord({0xa2, 'B'}),
                "Recording did not replace the released portion of a held combination");
        require(shortcut.shortcut() == saved, "Recording saved a preference without its caller's acknowledgment");
        require(shortcut.set_shortcut(recorded), "The recorded shortcut could not apply");
        require(shortcut.begin_recording(), "Mouse shortcut recording could not start");
        shortcut.feed_preview_key(0x10004, true);
        shortcut.feed_preview_key(0x10004, false);
        require(recorded == chord({0x10004}), "The native mouse shortcut could not record");
        require(shortcut.begin_recording(), "The recording limit check could not start");
        for (int key : {'A', 'B', 'C', 'D'}) {
            shortcut.feed_preview_key(key, true);
        }
        require(!shortcut.recording() && recorded == chord({'A', 'B', 'C', 'D'}),
                "Recording did not stop at the source's four-key limit");
        for (int key : {'A', 'B', 'C', 'D'}) {
            shortcut.feed_preview_key(key, false);
        }
        require(shortcut.set_shortcut(chord({'Z'})), "The queued-input fixture could not configure");
        const auto before_queued = transitions.size();
        shortcut.feed_preview_key('Z', true, true);
        shortcut.feed_preview_key('Z', false, true);
        QCoreApplication::processEvents();
        require(transitions.size() == before_queued, "A delayed, already released press opened the shortcut");
        require(shortcut.set_shortcut(chord({0x10000d})), "The extended Enter shortcut was rejected");
        const auto before_extended = transitions.size();
        shortcut.feed_preview_key(0x0d, true);
        require(transitions.size() == before_extended, "Ordinary Enter activated the numeric-keypad shortcut");
        shortcut.feed_preview_key(0x10000d, true);
        require(transitions.size() == before_extended + 1 && transitions.back(),
                "The chosen extended Enter did not activate");
        shortcut.feed_preview_key(0x10000d, false);
        shortcut.feed_preview_key(0x0d, false);
        auto* disposable = new NativeGlobalShortcut(true);
        const QPointer guard(disposable);
        disposable->set_shortcut(chord({'Q'}));
        disposable->set_enabled(true);
        disposable->pressed_changed = [disposable](bool) {
            delete disposable;
        };
        disposable->feed_preview_key('Q', true);
        require(!guard, "A pressed callback could not destroy its monitor safely");
        std::cout
            << "[ok] native shortcut combinations, recording, mouse buttons, validation and callback destruction\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
