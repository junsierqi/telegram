#include "app_desktop/tests/channel_creation_smoke.h"

#include "app_desktop/design_tokens.h"

#include <QApplication>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <QClipboard>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QStringList>
#include <QTextEdit>

#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void settle(int duration = 25) {
    QElapsedTimer timer;
    timer.start();
    do {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
    } while (timer.elapsed() < duration);
}

bool wait(const std::function<bool()>& predicate) {
    QElapsedTimer timer;
    timer.start();
    while (!predicate() && timer.elapsed() < 8000) {
        settle(5);
    }
    return predicate();
}

QDialog* visible_dialog(const QString& name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (auto* dialog = qobject_cast<QDialog*>(widget);
            dialog && dialog->objectName() == name && dialog->isVisible()) {
            return dialog;
        }
    }
    return nullptr;
}

QPushButton* button(QDialog* dialog, const QString& name) {
    auto* result = dialog->findChild<QPushButton*>(name);
    require(result, "Actual channel action missing");
    return result;
}
} // namespace

QString complete_channel_creation(QDialog* creation, const QString& title,
    const QString& description, const QString& username, const QImage& photo) {
    require(creation, "Actual channel first step did not open");
    auto* name = creation->findChild<QTextEdit*>("telegramCreateInput");
    auto* about = creation->findChild<QTextEdit*>("telegramCreateDescription");
    auto* avatar = creation->findChild<QLabel*>("createAvatarCircle");
    require(name && about && avatar, "Actual channel first step missed its fields");
    name->setPlainText(title);
    about->setPlainText(description);
    avatar->setProperty("selectedAvatarImage", photo);
    button(creation, "channelCreateAction")->click();
    require(wait([] { return visible_dialog("channelTypeModal") != nullptr; }),
        "Actual channel creation did not reach setup");
    QPointer<QDialog> setup(visible_dialog("channelTypeModal"));
    const auto identifier = setup->property("projectCreatedChannelId").toString();
    require(!identifier.isEmpty(), "Actual channel setup has no created identity");
    auto* handle = setup->findChild<QLineEdit*>("channelPublicLink");
    auto* private_type = setup->findChild<QRadioButton*>("channelPrivateType");
    require(handle && private_type, "Actual channel second step missed its controls");
    if (username.isEmpty()) {
        private_type->click();
    } else {
        handle->setText(username);
    }
    button(setup, "channelSetupSave")->click();
    require(wait([] { return visible_dialog("channelMembersModal") != nullptr; }),
        "Actual channel settings did not reach member selection");
    QPointer<QDialog> members(visible_dialog("channelMembersModal"));
    require(members->property("projectCreatedChannelId").toString() == identifier,
        "Actual channel wizard changed identity after saving");
    button(members, "channelMembersSkip")->click();
    require(!members || !members->isVisible(), "Actual channel member Skip did not complete");
    return identifier;
}

void verify_channel_creation(const ChannelCreationSmokeActions& actions) {
    const QDir folder(actions.evidence);
    QFile input(folder.filePath("channel-creation-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned channel input missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto theme = parameters.value("theme").toString();
    const int scale = parameters.value("scale").toInt();
    require(QStringList{"light", "dark"}.contains(theme) && (scale == 1 || scale == 2),
        "Owned channel theme/scale parameters missing");
    require(design::is_dark_theme() == (theme == "dark"), "Actual channel theme differs from request");
    require(actions.host, "Actual channel owner is missing");
    qreal native_scale = 1.;
#ifdef Q_OS_WIN
    if (QApplication::platformName() == "windows") {
        using WindowDpi = UINT (WINAPI *)(HWND);
        const auto get_dpi = reinterpret_cast<WindowDpi>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        require(get_dpi, "Native channel DPI query is unavailable");
        const auto dpi = get_dpi(reinterpret_cast<HWND>(actions.host->winId()));
        require(dpi > 0, "Native channel DPI query failed");
        native_scale = qreal(dpi) / 96.;
    }
#endif
    std::cerr << "[owned-channel-dpi] requested=" << scale
        << " native_base=" << native_scale
        << " actual=" << actions.host->devicePixelRatioF()
        << " expected=" << qreal(scale) * native_scale << std::endl;
    require(qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(scale) * native_scale),
        "Actual channel device scale differs from request");
    require(QStringList{"private", "public", "skip", "create-failure", "member-failure", "late-member", "close", "retired", "join"}.contains(scenario),
        "Unknown owned channel creation case");
    const auto signal = [&](const QString& name, const QByteArray& content = "ready") {
        QFile file(folder.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write(content) == content.size(),
            "Owned channel signal could not be written");
    };
    if (scenario == "join") {
        const auto link = parameters.value("link").toString();
        QPointer<QDialog> page(actions.open_invitation(link));
        require(page, "Actual invitation join form did not open");
        auto* input = page->findChild<QLineEdit*>("projectInviteCodeInput");
        auto* status = page->findChild<QLabel*>("projectInviteRedeemStatus");
        auto* join = button(page, "projectInviteJoin");
        require(input && status && input->text() == link, "Actual copied link was not presented");
        input->setText("telegram-like://join/invalid");
        join->click();
        require(status->text().contains("valid invitation") && page->isVisible() && join->isEnabled(),
            "Invalid own-service invite did not remain retryable");
        input->setText(link);
        join->click();
        require(wait([&] { return !page || !page->isVisible(); }), "Actual copied link did not join");
        require(actions.selected_conversation() == parameters.value("conversation_id").toString(),
            "Actual copied link selected a different channel");
        const int count = parameters.value("expected_count").toInt();
        require(count == 4, "Owned post-join count fixture differs from its actual members");
        require(wait([&] { return actions.member_count_matches(count, "4 subscribers"); }),
            "Actual joined channel header/profile count did not match");
        signal("channel-count-proof.json", QJsonDocument(QJsonObject{
            {"count", count}, {"subtitle", "4 subscribers"}, {"theme", theme}, {"scale", scale},
            {"selected_identity_matches", true}, {"header_and_profile_match", true},
        }).toJson());
        std::cout << "[ok] actual copied invitation joined through native input\n";
        return;
    }
    QPointer<QDialog> draft(actions.open_creation());
    require(draft, "Actual channel creation did not open");
    auto* name = draft->findChild<QTextEdit*>("telegramCreateInput");
    require(name, "Actual channel title input missing");
    name->setPlainText("Owned creation " + scenario);
    auto* create = button(draft, "channelCreateAction");
    create->click();
    if (scenario == "close" || scenario == "retired") {
        require(wait([&] { return QFile::exists(folder.filePath("create-held")); }),
            "Actual create did not reach owned hold");
        if (scenario == "retired") {
            actions.retire_context();
        }
        draft->reject();
        signal("create-release");
        require(wait([&] { return QFile::exists(folder.filePath("create-released")); }),
            "Actual create hold did not complete");
        settle(250);
        require(!visible_dialog("channelTypeModal") && !visible_dialog("channelMembersModal"),
            "Closed or retired creator opened a stale continuation");
        std::cout << "[ok] channel creation retired continuation guarded\n";
        return;
    }
    if (scenario == "create-failure") {
        require(wait([&] {
            auto* status = draft->findChild<QLabel*>("pageSubtitle");
            return status && status->isVisible() && status->text().contains("Could not");
        }), "Actual create failure was not presented");
        require(name->toPlainText() == "Owned creation " + scenario && create->isEnabled(),
            "Failed create lost its draft or retry");
        create->click();
    }
    require(wait([&] { return visible_dialog("channelTypeModal") != nullptr; }),
        "Actual channel setup did not open");
    QPointer<QDialog> setup(visible_dialog("channelTypeModal"));
    const auto identifier = setup->property("projectCreatedChannelId").toString();
    require(!identifier.isEmpty(), "Channel setup opened before actual channel creation");
    signal("setup-identity", identifier.toUtf8());
    auto* private_type = setup->findChild<QRadioButton*>("channelPrivateType");
    auto* username = setup->findChild<QLineEdit*>("channelPublicLink");
    auto* status = setup->findChild<QLabel*>("channelLinkStatus");
    require(private_type && username && status, "Actual setup controls missing");
    QString copied_primary;
    if (scenario == "public") {
        require(wait([&] {
            auto* invite = button(setup, "channelInviteLink");
            return invite->isEnabled() && !invite->property("projectPrimaryInviteId").toString().isEmpty();
        }), "Public setup did not automatically prepare its primary invitation");
        require(username->accessibleName().contains("telegram-like://channel/"),
            "Project channel setup advertised an official provider address");
        username->setText("creation_taken");
        button(setup, "channelSetupSave")->click();
        require(wait([&] { return !status->text().isEmpty() && button(setup, "channelSetupSave")->isEnabled(); }),
            "Actual public conflict did not retain a retryable setup");
        require(setup->property("projectCreatedChannelId").toString() == identifier,
            "Public conflict changed the created channel identity");
        require(status->isVisible(), "Public conflict feedback was hidden");
        require(setup->grab().save(folder.filePath("channel-setup-conflict.png")), "Public conflict capture failed");
        username->setText("creation_public");
        require(setup->grab().save(folder.filePath("channel-setup-public.png")), "Public setup capture failed");
        button(setup, "channelSetupSave")->click();
    } else if (scenario == "skip") {
        require(wait([&] {
            auto* invite = button(setup, "channelInviteLink");
            return invite->isEnabled() && !invite->property("projectPrimaryInviteId").toString().isEmpty();
        }), "Setup Skip fixture did not automatically prepare its primary invitation");
        button(setup, "channelSetupSkip")->click();
    } else {
        private_type->setChecked(true);
        auto* invite = button(setup, "channelInviteLink");
        require(wait([&] { return invite->isEnabled(); }), "Actual invitation remained disabled");
        if (scenario == "private") {
            require(invite->text() == "Create an invite link", "Owned invite failure did not offer retry");
            require(status->isVisible() && !status->text().isEmpty(), "Invite failure feedback was hidden");
            require(setup->grab().save(folder.filePath("channel-invite-error.png")), "Invite failure capture failed");
            invite->click();
        }
        require(wait([&] { return invite->isEnabled() && invite->property("projectInviteUrl").toString().startsWith("telegram-like://join/iv1_"); }),
            "Actual private invitation was not issued");
        QApplication::clipboard()->setText("Primary invitation copy sentinel");
        invite->click();
        require(wait([&] {
            return invite->isEnabled() && !invite->property("projectInviteRequestPending").toBool()
                && QApplication::clipboard()->text() == invite->property("projectInviteUrl").toString();
        }), "Private invitation copy mismatch");
        copied_primary = QApplication::clipboard()->text();
        require(setup->grab().save(folder.filePath("channel-setup-private.png")), "Private setup capture failed");
        if (scenario == "private") {
            signal("copied-invitation", QApplication::clipboard()->text().toUtf8());
            require(wait([&] { return QFile::exists(folder.filePath("invite-redeemed")); }),
                "Copied invitation was not redeemed through actual TCP");
        }
        button(setup, "channelSetupSave")->click();
    }
    require(wait([&] { return visible_dialog("channelMembersModal") != nullptr; }),
        "Created channel did not continue to member selection");
    QPointer<QDialog> members(visible_dialog("channelMembersModal"));
    require(members->property("projectCreatedChannelId").toString() == identifier,
        "Member continuation changed channel identity");
    auto* list = members->findChild<QListWidget*>("channelMemberSelection");
    auto* add = button(members, "channelMembersAdd");
    require(list && wait([&] { return list->isEnabled(); }), "Actual member contacts did not load");
    require(members->grab().save(folder.filePath("channel-members.png")), "Member capture failed");
    if (scenario == "public" || scenario == "skip") {
        button(members, "channelMembersSkip")->click();
    } else {
        require(list->count() > 0, "Actual contact directory was empty");
        for (int row = 0; row < list->count(); ++row) {
            list->item(row)->setSelected(true);
        }
        add->click();
        if (scenario == "member-failure" || scenario == "late-member") {
            auto* error = members->findChild<QLabel*>("channelMembersStatus");
            require(error && wait([&] { return !error->text().isEmpty() && add->isEnabled(); }),
                "Actual member failure did not preserve retry");
            require(list->selectedItems().size() == 1, "Member partial commit was hidden or selected twice");
            require(error->isVisible(), "Member retry feedback was hidden");
            require(members->grab().save(folder.filePath("channel-members-error.png")), "Member failure capture failed");
            add->click();
        }
        require(wait([&] { return !members || !members->isVisible(); }), "Actual member addition did not finish");
    }
    const int expected_count = (scenario == "public" || scenario == "skip") ? 1 : 3;
    const auto expected_subtitle = expected_count == 1 ? QString("1 subscriber")
        : QString("%1 subscribers").arg(expected_count);
    require(wait([&] {
        return actions.selected_conversation() == identifier
            && actions.member_count_matches(expected_count, expected_subtitle);
    }), "Actual selected channel membership/header/profile count did not match");
    signal("channel-count-proof.json", QJsonDocument(QJsonObject{
        {"count", expected_count}, {"subtitle", expected_subtitle}, {"theme", theme}, {"scale", scale},
        {"selected_identity_matches", true}, {"header_and_profile_match", true},
    }).toJson());
    std::cout << "[ok] actual selected channel source count subtitle " << expected_count << '\n';
    if (scenario == "private") {
        const auto reopen = [&]() -> QPushButton* {
            setup = actions.open_setup(identifier);
            require(setup && setup->property("projectCreatedChannelId").toString() == identifier,
                "Primary reopen changed the created channel identity");
            auto* invite = button(setup, "channelInviteLink");
            require(wait([&] {
                return invite->isEnabled() && !invite->property("projectInviteRequestPending").toBool()
                    && invite->property("projectInviteUrl").toString().startsWith("telegram-like://join/iv1_");
            }), "Reopened setup did not automatically retrieve its primary invitation");
            return invite;
        };
        auto* invite = reopen();
        require(invite->property("projectInviteUrl").toString() == copied_primary,
            "Reopened setup created another invitation");
        require(setup->grab().save(folder.filePath("channel-primary-prepared.png")),
            "Automatically prepared primary capture failed");
        private_type = setup->findChild<QRadioButton*>("channelPrivateType");
        auto* public_type = setup->findChild<QRadioButton*>("channelPublicType");
        require(private_type && public_type, "Reopened setup types missing");
        private_type->setChecked(true);
        public_type->setChecked(true);
        private_type->setChecked(true);
        require(invite->property("projectInviteUrl").toString() == copied_primary,
            "Toggling channel type changed its primary invitation");
        QApplication::clipboard()->setText("Reopened primary copy sentinel");
        invite->click();
        require(wait([&] {
            return invite->isEnabled() && QApplication::clipboard()->text() == copied_primary;
        }), "Reopened primary Copy did not await its authorized result");
        require(setup->grab().save(folder.filePath("channel-primary-reopened.png")),
            "Reopened primary capture failed");
        signal("primary-reopened-ready", QByteArray("ready"));
        require(wait([&] { return QFile::exists(folder.filePath("primary-revoked")); }),
            "Second owner device did not revoke the actual primary");
        QApplication::clipboard()->setText("Renewed primary copy sentinel");
        invite->click();
        require(wait([&] {
            const auto current = invite->property("projectInviteUrl").toString();
            return invite->isEnabled() && current != copied_primary
                && current.startsWith("telegram-like://join/iv1_") && QApplication::clipboard()->text() == current;
        }), "Copy reused a revoked cached primary instead of the current authorized result");
        signal("primary-fresh-copy", QApplication::clipboard()->text().toUtf8());
        require(wait([&] { return QFile::exists(folder.filePath("primary-fresh-verified")); }),
            "Renewed actual primary did not redeem or old primary remained valid");
        require(setup->grab().save(folder.filePath("channel-primary-renewed.png")),
            "Renewed primary capture failed");
        signal("primary-hold-copy", QByteArray("ready"));
        QApplication::clipboard()->setText("Closed primary copy sentinel");
        invite->click();
        require(wait([&] { return QFile::exists(folder.filePath("primary-copy-committed")); }),
            "Actual primary response was not held before UI delivery");
        require(setup->grab().save(folder.filePath("channel-primary-copy-pending.png")),
            "Pending primary capture failed");
        actions.retire_context();
        setup->reject();
        signal("primary-return-copy", QByteArray("ready"));
        require(wait([&] { return QFile::exists(folder.filePath("primary-copy-returned")); }),
            "Held primary response was not resumed");
        settle(500);
        require((!setup || !setup->isVisible())
            && QApplication::clipboard()->text() == "Closed primary copy sentinel",
            "Closed or retired primary callback copied a private link");
        invite = reopen();
        setup->findChild<QRadioButton*>("channelPrivateType")->setChecked(true);
        actions.retire_context();
        QApplication::clipboard()->setText("Retired primary admission sentinel");
        invite->click();
        settle(50);
        require(!invite->property("projectInviteRequestPending").toBool()
            && QApplication::clipboard()->text() == "Retired primary admission sentinel",
            "Retired primary widget admitted another query or Copy");
        setup->reject();
        signal("primary-stale-admission-checked", QByteArray("ready"));
        std::cout << "[ok] actual primary automatic/reopen/toggle/revoke/current-copy/closed/retired flow\n";
    }
    std::cout << "[ok] actual channel create/setup/invite/member flow " << scenario.toStdString() << '\n';
}
} // namespace telegram_like::client::app_desktop
