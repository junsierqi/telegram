#include "app_desktop/tests/text_outbox_smoke.h"

#include "app_desktop/desktop_local_passcode.h"
#include "app_desktop/accounts/account_cache.h"
#include "chat/chat_store.h"

#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QSettings>
#include <QThread>
#include <QWidget>
#include <optional>
#include <sstream>
#include <stdexcept>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto peer_id = "conv_alice_bob";
const std::string owned_text = "Owned reliable send: "
                               "\xe4\xb8\xad\xe6\x96\x87"
                               " "
                               "\xf0\x9f\x99\x82";

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Explicit fault fixture: deny replacement of this owned existing cache only.
class CacheWriteBlocker final {
public:
    CacheWriteBlocker(const QDir& folder, const QString& path) {
        const auto relative = folder.relativeFilePath(QFileInfo(path).canonicalFilePath());
        require(!QDir::isAbsolutePath(relative) && relative != ".." && !relative.startsWith("../"),
                "Cache fault target escaped the owned test directory");
#ifdef Q_OS_WIN
        handle_ = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, 0, nullptr);
        require(handle_ != INVALID_HANDLE_VALUE, "Owned cache write-blocking fixture failed");
#else
        Q_UNUSED(path);
        throw std::runtime_error("Owned cache write-blocking fixture requires Windows");
#endif
    }
    ~CacheWriteBlocker() {
#ifdef Q_OS_WIN
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
#endif
    }
    CacheWriteBlocker(const CacheWriteBlocker&) = delete;
    CacheWriteBlocker& operator=(const CacheWriteBlocker&) = delete;

private:
#ifdef Q_OS_WIN
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#endif
};

bool wait_for(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 30000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return predicate();
}

std::optional<chat::Message> pending(const chat::ChatStore& store) {
    for (const auto& peer : store.conversation_view()) {
        for (const auto& message : peer.messages) {
            if (peer.conversation_id == peer_id && message.text == owned_text && !message.deleted &&
                !message.send_request_id.empty()) {
                return message;
            }
        }
    }
    return {};
}

std::optional<chat::PendingTextSend> original_intent(
        const chat::ChatStore& store, const std::string& local, bool media) {
    if (!media) {
        return store.pending_text_send(peer_id, local);
    }
    const auto intent = store.pending_attachment_send(peer_id, local);
    if (!intent) {
        return {};
    }
    return chat::PendingTextSend{intent->local_message_id, intent->conversation_id, intent->sender_user_id,
        intent->request_id, intent->text, intent->options, intent->formatting};
}

void verify_saved_body(const TextOutboxSmokeActions& actions, const chat::ChatStore& store,
        const std::string& local) {
    const auto intent = store.pending_attachment_send(peer_id, local);
    require(intent.has_value(), "Original typed media intent missing");
    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
    const auto body = read_prepared_attachment_body(actions.cache_path(), store.account_scope(), *intent, key);
    clear_local_passcode_key(key);
    require(body && *body == "Owned media draft policy bytes", "Original sealed upload body changed or disappeared");
}

void require_no_prepared_bodies(const TextOutboxSmokeActions& actions) {
    QDirIterator bodies(actions.cache_path() + ".pending-media", {"send-*.bin"},
        QDir::Files, QDirIterator::Subdirectories);
    require(!bodies.hasNext(), "Retired local operation retained its prepared body");
}

void write_json(const QDir& folder, const QString& name, const QJsonObject& value) {
    QFile file(folder.filePath(name));
    const auto bytes = QJsonDocument(value).toJson();
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "Outbox observation write failed");
}

chat::ChatStore protected_snapshot(const TextOutboxSmokeActions& actions, const QDir& folder, const QString& phase) {
    QFile cache(actions.cache_path());
    require(cache.open(QIODevice::ReadOnly), "Actual protected outbox cache missing");
    const auto bytes = cache.readAll();
    auto key = restore_local_cache_key(QSettings().value("security/localCacheKeyRecord").toByteArray());
    require(key.size() == 32, "Actual account cache key unavailable");
    auto plaintext = open_local_cache(bytes, key);
    clear_local_passcode_key(key);
    require(plaintext.has_value() && !bytes.contains(QByteArray::fromStdString(owned_text)),
            "Outbox was not saved through production protected storage");
    chat::ChatStore store;
    store.set_account_scope(actions.store().account_scope());
    store.set_current_user(actions.store().current_user_id());
    std::istringstream input(plaintext->toStdString());
    clear_local_passcode_key(*plaintext);
    require(store.load_from_stream(input), "Protected outbox model could not be decoded");
    QFile evidence(folder.filePath("text-outbox-cache-" + phase + ".protected"));
    require(evidence.open(QIODevice::WriteOnly) && evidence.write(bytes) == bytes.size(),
            "Protected outbox evidence failed");
    return store;
}
} // namespace

void verify_text_outbox(const TextOutboxSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile file(folder.filePath("text-outbox-input.json"));
    require(file.open(QIODevice::ReadOnly), "Outbox phase input missing");
    const auto config = QJsonDocument::fromJson(file.readAll()).object();
    const auto phase = config.value("phase").toString();
    const bool scheduled = config.value("scheduled").toBool();
    const bool media = config.value("media").toBool();
    const auto send = media ? actions.send_media : actions.send;
    const auto scenario = config.value("case").toString("ack-loss");
    if (phase == "first") {
        actions.primary_sign_in();
    } else {
        require(phase == "restore", "Unknown native outbox phase");
        actions.restore();
    }
    require(wait_for([&] { return actions.logged_in() && actions.store().current_user_id() == "u_alice"; }),
            "Actual authenticated outbox account unavailable");
    if (media) {
        require(wait_for(actions.media_ready), "Actual media capability/cache binding unavailable");
    }
    if (phase == "first") {
        if (scenario == "cache-save-failure") {
            const auto original = protected_snapshot(actions, folder, "before-fault");
            require(!pending(original), "Unexpected original owned outbox fixture");
            QFile before_file(actions.cache_path());
            require(before_file.open(QIODevice::ReadOnly), "Original owned cache unavailable");
            const auto before = before_file.readAll();
            before_file.close();
            {
                CacheWriteBlocker blocked(folder, actions.cache_path());
                send(false);
            }
            const auto message = pending(actions.store());
            require(media ? (!message && actions.media_sheet_kept() && actions.composer_text().toStdString() == owned_text)
                          : (message && message->delivery_state == "failed" && message->delivery_error == "cache_save_failed" &&
                        actions.composer_text().toStdString() == owned_text),
                    "Failed durable write transmitted or cleared the actual composer");
            if (media) {
                require_no_prepared_bodies(actions);
            }
            QFile after_file(actions.cache_path());
            require(after_file.open(QIODevice::ReadOnly) && after_file.readAll() == before,
                    "Cache write failure replaced existing protected bytes");
            // The verification reader must not extend the Windows replacement fault.
            after_file.close();
            write_json(folder, "text-outbox-first.json",
                       {
                           {"request_id", media ? QString{} : QString::fromStdString(message->send_request_id)},
                           {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                           {"actual_send_control", true},
                           {"cache_save_failed", true},
                           {"composer_kept", true},
                           {"existing_protected_cache_kept", true},
                       });
            auto* feedback = actions.host->findChild<QLabel*>("nativeToast");
            require(wait_for([&] {
                        const auto* opacity =
                            feedback ? qobject_cast<QGraphicsOpacityEffect*>(feedback->graphicsEffect()) : nullptr;
                        return feedback && feedback->isVisible() && (!opacity || opacity->opacity() >= 0.95) &&
                               feedback->text() == (media
                                   ? "Could not save this attachment. Check local storage and try again. Your files have been kept."
                                   : "Could not save this message. Your draft has been kept.");
                    }),
                    "Actual durable-write error feedback missing");
            require((media ? feedback->window() : actions.host)->grab().save(folder.filePath("text-outbox-cache-error.png")),
                    "Actual cache error frame failed");
            return;
        }
        if (scenario == "offline" || scenario == "remove-outbox") {
            actions.disconnect_provider();
        }
        send(scheduled);
        require(wait_for([&] {
                    const auto message = pending(actions.store());
                    return message && message->delivery_state == "failed";
                }),
                "Actual send did not reach uncertain failed outbox state");
        const auto message = *pending(actions.store());
        const auto intent = original_intent(actions.store(), message.message_id, media);
        require(intent && (intent->options.scheduled_at_ms > 0) == scheduled, "Actual composer lost scheduled intent");
        const auto disk = protected_snapshot(actions, folder, phase);
        const auto persisted = original_intent(disk, message.message_id, media);
        require(persisted && persisted->request_id == intent->request_id && persisted->text == intent->text &&
                    persisted->options == intent->options,
                "Protected disk cache changed the original operation");
        if (media) {
            verify_saved_body(actions, disk, message.message_id);
        }
        write_json(folder, "text-outbox-first.json",
                   {
                       {"request_id", QString::fromStdString(intent->request_id)},
                       {"local_message_id", QString::fromStdString(intent->local_message_id)},
                       {"scheduled_at_ms", static_cast<double>(intent->options.scheduled_at_ms)},
                       {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                       {"actual_send_control", true},
                       {"protected_cache_verified", true},
                   });
    } else {
        require(wait_for([&] { return pending(actions.store()).has_value(); }), "Restart lost original pending intent");
        const auto message = *pending(actions.store());
        QFile original_file(folder.filePath("text-outbox-first.json"));
        require(original_file.open(QIODevice::ReadOnly), "Original native observation missing");
        const auto original = QJsonDocument::fromJson(original_file.readAll()).object();
        require(QString::fromStdString(message.send_request_id) == original.value("request_id").toString() &&
                    QString::fromStdString(message.message_id) == original.value("local_message_id").toString() &&
                    static_cast<double>(message.scheduled_at_ms) == original.value("scheduled_at_ms").toDouble(),
                "Actual executable restart changed operation identity or schedule");
        require(message.delivery_state == "failed", "Interrupted operation was not explicitly retryable");
        if (media && scenario != "corrupt-body") {
            verify_saved_body(actions, actions.store(), message.message_id);
        }
        auto* menu = actions.open_menu(message.message_id);
        require(menu, "Actual outbox menu unavailable");
        qApp->processEvents();
        if (media && scenario == "remove-outbox") {
            auto* remove = menu->findChild<QAction*>("removeTextOutboxAction");
            require(remove && remove->isEnabled(), "Actual local outbox removal unavailable");
            remove->trigger();
            menu->close();
            require(!pending(actions.store()), "Removed local operation remained retryable");
            const auto disk = protected_snapshot(actions, folder, phase);
            require(!pending(disk), "Local removal was not saved durably");
            require_no_prepared_bodies(actions);
            write_json(folder, "text-outbox-restore.json", {
                {"request_id", original.value("request_id")},
                {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                {"local_operation_removed", true},
            });
            menu->deleteLater();
            return;
        }
        auto* retry = menu->findChild<QAction*>(media ? "retryAttachmentSendAction" : "retryTextSendAction");
        require(retry && retry->text() == "Retry" && retry->isEnabled(), "Actual stable text Retry action missing");
        require(menu->findChild<QAction*>("removeTextOutboxAction"), "Explicit local outbox removal missing");
        require(menu->grab().save(folder.filePath("text-outbox-retry-menu.png")), "Actual retry menu capture failed");
        retry->trigger();
        retry->trigger(); // A second click while pending must not issue another RPC.
        menu->close();
        if (media && scenario == "corrupt-body") {
            require(wait_for([&] {
                const auto failed = pending(actions.store());
                return failed && failed->delivery_state == "failed"
                    && failed->delivery_error.starts_with("prepared_body_unavailable");
            }), "Corrupt protected media reached upload or lost its retry identity");
            const auto disk = protected_snapshot(actions, folder, phase);
            const auto retained = disk.pending_attachment_send(peer_id, message.message_id);
            require(retained && retained->request_id == message.send_request_id,
                "Corrupt-body refusal lost the original durable retry intent");
            write_json(folder, "text-outbox-restore.json", {
                {"request_id", original.value("request_id")},
                {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                {"body_read_refused", true}, {"actual_retry_action", true},
            });
            require(actions.host->grab().save(folder.filePath("text-outbox-corrupt-body.png")),
                "Corrupt-body failure frame missing");
            menu->deleteLater();
            return;
        }
        require(wait_for([&] { return !pending(actions.store()); }), "Native retry did not resolve original operation");
        std::string server_id;
        int count = 0;
        for (const auto& peer : actions.store().conversation_view()) {
            for (const auto& value : peer.messages) {
                if (peer.conversation_id == peer_id && value.text == owned_text && !value.deleted &&
                    !value.message_id.starts_with("local_")) {
                    ++count;
                    server_id = value.message_id;
                }
            }
        }
        require(count == 1, "Actual retry left duplicate local/server message rows");
        const auto disk = protected_snapshot(actions, folder, phase);
        require(!pending(disk), "Resolved outbox was not durable");
        if (media) {
            require_no_prepared_bodies(actions);
        }
        write_json(folder, "text-outbox-restore.json",
                   {
                       {"request_id", original.value("request_id")},
                       {"message_id", QString::fromStdString(server_id)},
                       {"client_pid", static_cast<double>(QCoreApplication::applicationPid())},
                       {"actual_retry_action", true},
                       {"double_click_attempted", true},
                       {"one_local_message", true},
                       {"protected_cache_verified", true},
                   });
        menu->deleteLater();
    }
    require(wait_for([&] {
        auto* toast = actions.host->findChild<QLabel*>("nativeToast");
        return !toast || !toast->isVisible() || toast->text() != "Switching accounts...";
    }), "Account restoration feedback did not settle before capture");
    require(actions.host->grab().save(folder.filePath("text-outbox-" + phase + ".png")),
            "Actual outbox page capture failed");
}
} // namespace telegram_like::client::app_desktop
