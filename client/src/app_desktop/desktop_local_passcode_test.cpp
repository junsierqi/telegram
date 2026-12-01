#include "desktop_local_passcode.h"

#include <QCoreApplication>
#include <QString>

#include <iostream>
#include <stdexcept>

namespace desktop = telegram_like::client::app_desktop;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const auto require = [](bool value, const char* error) {
        if (!value) throw std::runtime_error(error);
    };
    try {
        if (!desktop::local_passcode_supported()) return 0;
        const auto passcode = QString::fromUtf8("fixture local passcode 密码");
        const auto wrong = QStringLiteral("fixture wrong passcode");
        require(!desktop::create_local_passcode(QString()), "empty passcode was accepted");
        auto first = desktop::create_local_passcode(passcode);
        auto second = desktop::create_local_passcode(passcode);
        require(first && second && first->record != second->record && first->key != second->key,
                "passcode setup did not choose independent salts");
        require(!first->record.contains(passcode.toUtf8()) && desktop::unlock_local_passcode(first->record, wrong).isEmpty(),
                "the persisted passcode record exposed or accepted the wrong passcode");
        auto key = desktop::unlock_local_passcode(first->record, passcode);
        require(!key.isEmpty() && key == first->key, "the recorded passcode could not unlock");
        const QByteArray message("private desktop cache fixture");
        auto ciphertext = desktop::protect_local_cache(message, key);
        require(!ciphertext.isEmpty() && !ciphertext.contains(message)
                && desktop::open_local_cache(ciphertext, key) == message,
                "the protected cache could not be reopened");
        require(!desktop::open_local_cache(ciphertext, second->key)
                && !desktop::open_local_cache(message, key),
                "a cache could be opened under another passcode or without protection");
        auto rotated = desktop::create_local_passcode(wrong, key);
        require(rotated && rotated->key == key && desktop::unlock_local_passcode(rotated->record, passcode).isEmpty(),
                "rotation lost the active cache key or retained the old passcode");
        auto reopened = desktop::unlock_local_passcode(rotated->record, wrong);
        require(desktop::open_local_cache(ciphertext, reopened) == message,
                "the previous cache could not be reopened after changing the passcode");
        const auto device_record = desktop::protect_local_cache_key(reopened);
        auto device_key = desktop::restore_local_cache_key(device_record);
        require(!device_record.isEmpty() && desktop::open_local_cache(ciphertext, device_key) == message,
                "turning off the passcode made the device lose its protected cache");
        require(desktop::unlock_local_passcode(device_record, wrong).isEmpty()
                && desktop::restore_local_cache_key(rotated->record).isEmpty(),
                "a passcode record was accepted as a password-free cache record");
        desktop::clear_local_passcode_key(device_key);
        desktop::clear_local_passcode_key(reopened);
        desktop::clear_local_passcode_key(rotated->key);
        ciphertext.data()[ciphertext.size() / 2] ^= 1;
        require(!desktop::open_local_cache(ciphertext, key), "tampered cache bytes passed verification");
        desktop::clear_local_passcode_key(key);
        desktop::clear_local_passcode_key(first->key);
        desktop::clear_local_passcode_key(second->key);
        require(key.isEmpty(), "clearing a passcode key retained the active key");
        std::cout << "[ok] device passcode random salts, wrong credentials, cache integrity and encryption\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[fail] " << error.what() << '\n';
        return 1;
    }
}
