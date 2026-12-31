#include "app_desktop/tests/proxy_runtime_smoke.h"

#include "app_desktop/proxy/connection_policy.h"
#include "chat/chat_store.h"
#include "transport/control_plane_client.h"

#include <QAbstractButton>
#include <QAbstractAnimation>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QTextEdit>
#include <QThread>

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait(const std::function<bool()>& condition, int timeout_ms = 15000) {
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeout_ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return condition();
}

QDialog* page(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == name && widget->isVisible()) {
            return dynamic_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}

QAbstractButton* button(QWidget* parent, const QString& text) {
    for (auto* candidate : parent->findChildren<QAbstractButton*>()) {
        if (candidate->text() == text) {
            return candidate;
        }
    }
    return nullptr;
}

QLineEdit* field(QWidget* parent, const QString& placeholder) {
    for (auto* candidate : parent->findChildren<QLineEdit*>()) {
        if (candidate->placeholderText() == placeholder || candidate->accessibleName() == placeholder) {
            return candidate;
        }
    }
    return nullptr;
}

void capture(const ProxyRuntimeSmokeActions& actions, QWidget* widget, const QString& name) {
    require(widget && widget->isVisible(), "Proxy capture has no visible actual page");
    const QPointer<QWidget> captured(widget);
    const auto running = [captured] {
        require(captured && captured->isVisible(), "Proxy page closed while waiting for a stable capture");
        for (const auto* animation : captured->findChildren<QAbstractAnimation*>()) {
            if (animation->state() == QAbstractAnimation::Running && animation->loopCount() != -1) {
                return true;
            }
        }
        return false;
    };
    require(wait([&] { return !running(); }, 2000), "Proxy page animation did not settle before capture");
    QApplication::processEvents();
    require(captured && captured->isVisible(), "Proxy page closed before its stable capture");
    require(captured->grab().save(QDir(actions.evidence).filePath(name + ".png")), "Proxy page capture failed");
}

void edit(const ProxyRuntimeSmokeActions& actions, const QString& type, unsigned short port) {
    actions.open_editor();
    QPointer<QDialog> editor(page("proxyEditModal"));
    require(editor, "Actual proxy editor did not open");
    require(wait([&] { return editor && !editor->property("proxyCredentialLoading").toBool(); }),
        "Actual proxy credential loading did not finish");
    auto* choice = button(editor, type == "http" ? "HTTP" : "SOCKS5");
    require(choice, "Actual proxy editor type is missing");
    choice->click();
    auto* host = field(editor, "Hostname");
    auto* number = field(editor, "Port");
    auto* password = field(editor, "Password");
    auto* username = editor->findChild<QTextEdit*>("proxyInput");
    require(host && number && password && username, "Actual proxy editor fields are missing");
    host->setText("127.0.0.1");
    number->setText(QString::number(port));
    username->setPlainText("owned-user");
    password->setText("owned-password");
    auto* save = button(editor, "Save");
    require(save && save->isEnabled(), "Actual proxy Save is unavailable");
    save->click();
    require(wait([&] { return !editor || !editor->isVisible(); }), "Actual protected proxy Save did not complete");
}

void select_mode(const ProxyRuntimeSmokeActions& actions, const QString& mode) {
    actions.open_settings();
    auto* settings = page("proxySettingsModal");
    require(settings, "Actual proxy settings did not open");
    auto* selected = button(settings, mode);
    require(selected, "Actual proxy mode is missing");
    selected->click();
}

bool connected(const ProxyRuntimeSmokeActions& actions, unsigned short port, bool via_proxy) {
    const auto provider = actions.provider();
    const auto route = proxy::desktop_proxy_route(provider);
    return provider && provider->is_connected() && route && route->via_proxy == via_proxy
        && (!via_proxy || route->port == port) && provider->user_id() == "u_alice";
}

} // namespace

void verify_proxy_runtime(const ProxyRuntimeSmokeActions& actions) {
    bool valid = false;
    const auto number = qEnvironmentVariable("TELEGRAM_PROXY_FIXTURE_PORT").toUInt(&valid);
    const auto type = qEnvironmentVariable("TELEGRAM_PROXY_FIXTURE_TYPE");
    require(valid && number > 0 && number <= 65535 && (type == "socks5" || type == "http"),
        "Explicit owned proxy fixture is missing");
    const auto port = static_cast<unsigned short>(number);
    const auto phase = qEnvironmentVariable("TELEGRAM_PROXY_FIXTURE_PHASE");
    const auto provider = actions.provider();
    require(provider && provider->profile_get().ok, "Actual desktop did not authenticate against Python");
    const auto session = provider->session_id();
    auto draft = actions.composer_text();
    if (phase == "prepare") {
        edit(actions, type, port);
        select_mode(actions, "Use custom proxy");
        require(wait([&] { return connected(actions, port, true); }), "Actual proxy selection did not reconnect");
        require(actions.composer_text() == draft, "First custom reconnect lost the visible composer draft");
        actions.open_settings();
        auto* settings = page("proxySettingsModal");
        require(wait([&] {
            const auto* status = settings ? settings->findChild<QLabel*>("proxyEmpty") : nullptr;
            return status && status->text().contains("Connected");
        }), "Actual route status did not report the proxy connection");
        capture(actions, settings, "proxy-custom-connected");
        settings->close();
        bool valid_unavailable = false;
        const auto unavailable_port = qEnvironmentVariable("TELEGRAM_PROXY_FIXTURE_UNAVAILABLE_PORT").toUInt(&valid_unavailable);
        require(valid_unavailable && unavailable_port > 0 && unavailable_port <= 65535,
            "Explicit owned unavailable proxy fixture is missing");
        edit(actions, type, static_cast<unsigned short>(unavailable_port));
        require(wait([&] {
            const auto* toast = actions.window->findChild<QLabel*>("nativeToast");
            return toast && toast->isVisible() && toast->text().contains("Could not connect using the selected proxy");
        }), "Failed custom proxy did not display an actionable error in the actual window");
        require(!actions.provider()->is_connected() && !proxy::desktop_proxy_route(actions.provider()),
            "Unavailable custom proxy silently fell back to another route");
        capture(actions, actions.window, "proxy-unavailable-visible-error");
        edit(actions, type, port);
        require(wait([&] { return connected(actions, port, true); })
            && actions.provider()->session_id() == session && actions.composer_text() == draft,
            "Proxy failure recovery lost the existing session or visible draft");
        const auto* old_error = actions.window->findChild<QLabel*>("nativeToast");
        require(!old_error || !old_error->isVisible() || !old_error->property("proxyConnectionError").toBool(),
            "A stale proxy error stayed visible after route recovery");
        select_mode(actions, "Disable proxy");
        require(wait([&] { return connected(actions, port, false); }), "Explicit direct reset did not reconnect");
        require(actions.composer_text() == draft, "Direct reconnect lost the visible composer draft");
        actions.open_settings();
        settings = page("proxySettingsModal");
        capture(actions, settings, "proxy-direct-connected");
        settings->close();
        select_mode(actions, "Use custom proxy");
        require(wait([&] { return connected(actions, port, true); }), "Custom proxy did not restore after direct reset");
        if (auto* current = page("proxySettingsModal")) {
            current->close();
        }
        actions.provider()->disconnect();
        draft = "Owned offline proxy draft";
        actions.set_composer_text(draft);
        require(!actions.provider()->is_connected(), "Owned offline draft fixture did not disconnect");
        edit(actions, type, port);
        require(wait([&] { return connected(actions, port, true); }) && actions.composer_text() == draft,
            "Offline dirty draft did not survive actual proxy recovery");
        require(wait([&] {
            const auto cloud = actions.provider()->list_drafts();
            return cloud.ok && std::any_of(cloud.drafts.begin(), cloud.drafts.end(), [&](const auto& value) {
                return value.conversation_id == "conv_alice_bob" && value.text == draft.toStdString();
            });
        }), "Recovered offline draft did not reach durable Python storage");
        if (auto* current = page("proxySettingsModal")) {
            current->close();
        }
    } else {
        require(phase == "cold" || phase == "cleanup", "Unknown explicit proxy fixture phase");
        require(connected(actions, port, true), "Cold desktop startup ignored protected proxy configuration");
        actions.open_editor();
        auto* editor = page("proxyEditModal");
        auto* password = editor ? field(editor, "Password") : nullptr;
        require(password && wait([&] { return password->text() == "owned-password"; }),
            "Cold editor did not restore the protected device credential");
        require(password->echoMode() == QLineEdit::Password, "Restored credential was displayed as plain text");
        capture(actions, editor, "proxy-cold-protected-editor");
        editor->close();
        if (phase == "cleanup") {
            actions.open_settings();
            QPointer<QDialog> settings(page("proxySettingsModal"));
            auto* remove = settings ? button(settings, "Delete proxy") : nullptr;
            require(remove && remove->isVisible(), "Actual proxy Delete is unavailable");
            remove->click();
            require(wait([&] {
                const QSettings saved;
                return !saved.contains("proxy/host") && !saved.contains("proxy/protected_credential")
                    && saved.value("proxy/mode").toString() == "system"
                    && (!settings || !settings->isVisible() || !settings->property("proxySaveWorking").toBool());
            }), "Actual proxy deletion did not finish its owned credential/configuration and UI callback");
            require(wait([&] {
                const auto provider = actions.provider();
                const auto route = proxy::desktop_proxy_route(provider);
                return provider && provider->is_connected() && route && route->mode == "system"
                    && provider->profile_get().ok;
            }), "System route did not recover after owned proxy deletion");
            if (!settings || !settings->isVisible()) {
                actions.open_settings();
                settings = page("proxySettingsModal");
            }
            auto* system = settings ? button(settings, "Use system proxy settings") : nullptr;
            auto* deleted = settings ? button(settings, "Delete proxy") : nullptr;
            require(settings && system && system->isChecked() && deleted && !deleted->isVisible(),
                "Deleted proxy UI did not restore its empty system mode");
            capture(actions, settings, "proxy-deleted");
            settings->close();
        }
    }
    if (phase != "cleanup") {
        const auto current = actions.provider();
        require(current && current->session_id() == session && current->profile_get().ok,
            "Proxy transition changed or lost the authorized session");
        require(actions.composer_text() == draft, "Proxy transition lost the visible composer draft");
        // A separate owned observer verifies server persistence and incoming UI
        // pushes. Production desktop connections still use the selected proxy.
        transport::ControlPlaneClient observer;
        require(observer.connect(actions.host, actions.port)
            && observer.login("bob", "bob_pw", "owned-desktop-proxy-observer").ok,
            "Owned observer could not authenticate against the actual service");
        const auto denied = observer.revoke_device("owned-desktop-proxy");
        require(!denied.ok && denied.error_code == "unknown_requester_device" && current->profile_get().ok,
            "Foreign device denial failed or changed the active desktop authority");
        const auto outgoing = "Owned proxy UI send " + phase.toStdString();
        actions.set_composer_text(QString::fromStdString(outgoing));
        actions.send_message();
        require(wait([&] {
            const auto cloud = observer.conversation_sync();
            if (!cloud.ok) {
                return false;
            }
            for (const auto& peer : cloud.conversations) {
                if (peer.conversation_id == "conv_alice_bob" && std::any_of(peer.messages.begin(), peer.messages.end(),
                        [&](const auto& value) { return value.text == outgoing; })) {
                    return true;
                }
            }
            return false;
        }), "Actual Send button did not persist the outgoing message through the proxy");
        std::string content(65536, '\0');
        for (std::size_t index = 0; index < content.size(); ++index) {
            content[index] = static_cast<char>(index % 251);
        }
        const auto attachment = current->send_attachment("conv_alice_bob", "Owned desktop proxy bytes",
            "owned-desktop-proxy.bin", "application/octet-stream", content);
        require(attachment.ok && !attachment.attachment_id.empty(), "Desktop proxy attachment upload failed");
        const auto fetched = observer.fetch_attachment(attachment.attachment_id);
        require(fetched.ok && fetched.content == content, "Owned observer did not retrieve exact durable attachment bytes");
        const auto incoming = "Owned proxy UI push " + phase.toStdString();
        require(observer.send_message("conv_alice_bob", incoming).ok, "Owned observer message send failed");
        require(wait([&] {
            for (const auto& peer : actions.store().conversation_view()) {
                if (peer.conversation_id == "conv_alice_bob" && std::any_of(peer.messages.begin(), peer.messages.end(),
                        [&](const auto& value) { return value.text == incoming; })) {
                    return true;
                }
            }
            return false;
        }), "Reconnected desktop did not apply the actual incoming push");
        capture(actions, actions.window, "proxy-live-messages-and-attachment");
        observer.disconnect();
    }
    std::cout << "[ok ] actual desktop proxy UI, Python authority and protected device phase "
        << phase.toStdString() << std::endl;
}
} // namespace telegram_like::client::app_desktop
