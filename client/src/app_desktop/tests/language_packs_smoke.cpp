#include "app_desktop/tests/language_packs_smoke.h"

#include "app_desktop/desktop_widgets.h"
#include "app_desktop/localization/language_resources.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QThread>
#include <QTimer>
#include <QtGlobal>
#include <exception>
#include <optional>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!ready() && elapsed.elapsed() < 15000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QByteArray read(const QString& path) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot read owned language evidence");
    return file.readAll();
}

void write(const QString& path, const QByteArray& bytes) {
    QSaveFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit(),
        "Cannot write owned language evidence");
}

std::optional<QByteArray> cache_bytes(const QString& path) {
    return QFileInfo::exists(path) ? std::optional(read(path)) : std::nullopt;
}

NativeRadioButton* choice(QDialog* page, const QString& code) {
    for (auto* row : page->findChildren<NativeRadioButton*>("languageChoice")) {
        if (row->property("languageCode").toString() == code) {
            return row;
        }
    }
    return nullptr;
}

void capture(QWidget* widget, const QDir& folder, const QString& name) {
    require(widget && widget->grab().save(folder.filePath(name+".png")), "Native language capture failed");
    const QJsonObject geometry{{"width", widget->width()}, {"height", widget->height()},
        {"device_pixel_ratio", widget->devicePixelRatioF()}};
    write(folder.filePath(name+".geometry.json"), QJsonDocument(geometry).toJson());
}

void result(const LanguagePacksSmokeActions& actions, const QDir& folder, const QString& scenario,
    const QString& phase, const QJsonObject& lineage = {}) {
    QJsonObject proof = lineage;
    const auto path = folder.filePath("language-resources.json");
    proof.insert("passed", true);
    proof.insert("phase", phase);
    proof.insert("scenario", scenario);
    proof.insert("pid", double(QCoreApplication::applicationPid()));
    proof.insert("language_code", QString::fromStdString(native_language_resources().snapshot().language_code));
    proof.insert("publisher", QString::fromStdString(native_language_resources().snapshot().publisher));
    proof.insert("compiled_qt", QT_VERSION_STR);
    proof.insert("runtime_qt", qVersion());
    proof.insert("pending_requests", int(actions.pending()));
    proof.insert("cache_exists", QFileInfo::exists(path));
    if (QFileInfo::exists(path)) {
        proof.insert("cache_sha256", QString::fromLatin1(QCryptographicHash::hash(read(path), QCryptographicHash::Sha256).toHex()));
    }
    write(folder.filePath("language-"+phase+"-result.json"), QJsonDocument(proof).toJson());
}
} // namespace

void verify_language_packs(const LanguagePacksSmokeActions& actions) {
    require(actions.host && !actions.evidence.isEmpty(), "Owned language workflow missing");
    const QDir folder(actions.evidence);
    const auto scenario = QString::fromUtf8(read(folder.filePath("language-case"))).trimmed();
    const auto restart_phase = folder.filePath("language-restart-phase.json");
    if (QFileInfo::exists(restart_phase)) {
        const auto lineage = QJsonDocument::fromJson(read(restart_phase)).object();
        const auto code = lineage.value("language_code").toString();
        require(!lineage.value("nonce").toString().isEmpty()
            && lineage.value("parent_pid").toDouble() != double(QCoreApplication::applicationPid()),
            "Restart did not replace the process");
        require(QString::fromStdString(native_language_resources().snapshot().language_code) == code,
            "Startup did not restore the selected language");
        if (scenario.startsWith("update")) {
            const auto& saved = native_language_resources().snapshot();
            require(saved.packs.size() == 2, "Updated base chain missing after restart");
            for (const auto& pack : saved.packs) {
                require(pack.language.version == (pack.language.language_code == "en" ? 7u : 3u),
                    "Restart did not retain the final selected/base versions");
            }
            require(native_language_text("lng_fixture_deleted", "Original") == "Base restored"
                && native_language_text("lng_fixture_base_update", "Original") == "New base"
                && native_language_text("lng_fixture_empty", "Original").isEmpty(),
                "Deleted override, explicit empty or base update was lost after restart");
        }
        QPointer<QDialog> page = actions.open_page();
        auto* title = page ? page->findChild<QLabel*>("nativeLanguageTitle") : nullptr;
        auto* selected = page ? choice(page, code) : nullptr;
        const auto expected = code == "en" ? QStringLiteral("Language") : QString::fromUtf8("\xe8\xaf\xad\xe8\xa8\x80");
        require(title && title->text() == expected && selected && selected->isChecked(),
            "Pre-login cached language did not reach the actual title/current choice");
        capture(page, folder, "language-cached-restart");
        actions.close_all();
        actions.connect();
        QPointer<QDialog> settings = actions.open_settings();
        require(settings, "Restart Settings page missing");
        NativeSettingsRow* language = nullptr;
        for (auto* row : settings->findChildren<NativeSettingsRow*>("settingsHubRow")) {
            if (row->property("nativeSettingsIcon").toString() == "language") {
                language = row;
            }
        }
        require(language && language->label() == expected
            && language->value() == (code == "en" ? QStringLiteral("English") : QString::fromUtf8("\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87")),
            "Restart lost the actual Settings source-key label or native language value");
        capture(settings, folder, "language-settings-restart");
        actions.close_all();
        require(wait_for([&] { return actions.pending() == 0; }), "Restart language workers did not drain");
        result(actions, folder, scenario, "restart", lineage);
        return;
    }

    const auto original = native_language_resources().snapshot();
    const auto old_cache = cache_bytes(folder.filePath("language-resources.json"));
    const auto unchanged = [&] {
        require(native_language_resources().snapshot() == original
            && cache_bytes(folder.filePath("language-resources.json")) == old_cache,
            "Unconfirmed, failed or stale selection changed resources or durable choice");
    };
    QPointer<QDialog> page = actions.open_page();
    require(page, "Actual native language page missing");
    if (scenario == "directory-closed") {
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-directory-held")); }),
            "Actual directory request was not held");
        actions.close_all();
        write(folder.filePath("language-directory-release"), "release");
        require(wait_for([&] { return actions.pending() == 0; }), "Closed directory worker did not drain");
        qApp->processEvents();
        unchanged();
        result(actions, folder, scenario, "parent");
        return;
    }
    require(wait_for([&] {
        return page && (page->property("languageDirectoryReady").toBool()
            || !page->property("languageErrorCode").toString().isEmpty());
    }), "Actual language directory did not complete");
    if (scenario == "directory-failure") {
        require(!page->property("languageDirectoryReady").toBool(), "Owned directory failure was confirmed");
        auto* retry = page->findChild<QPushButton*>("languageRetry");
        require(retry && retry->isVisible() && retry->isEnabled(), "Directory retry missing");
        unchanged();
        capture(page, folder, "language-directory-failure");
        retry->click();
        require(wait_for([&] { return page->property("languageDirectoryReady").toBool(); }), "Directory retry did not recover");
    }
    require(page->property("languageDirectoryReady").toBool(), "Actual language directory failed");
    auto* english = choice(page, "en");
    require(english, "Original English choice missing");
    if (scenario == "empty") {
        require(page->findChildren<NativeRadioButton*>("languageChoice").size() == 1 && english->isChecked(),
            "Empty service advertised fictitious published languages");
        capture(page, folder, "language-empty");
        actions.close_all();
        unchanged();
        result(actions, folder, scenario, "parent");
        return;
    }
    auto* chinese = choice(page, "zh-CN");
    require(chinese && page->findChildren<NativeRadioButton*>("languageChoice").size() == 2,
        "Actual two-language publication did not replace the static list");
    QFont font("Open Sans");
    font.setPixelSize(13);
    require(chinese->height() == 18+2*QFontMetrics(font).height(), "Pinned two-line language row geometry changed");
    auto* search = page->findChild<QLineEdit*>("languageSearchInput");
    require(search && search->height() == 32, "Actual native language search missing");
    search->setText("chinese");
    require(!chinese->isHidden() && english->isHidden(), "English-name search did not filter actual directory");
    search->setText(QString::fromUtf8("\xe7\xae\x80\xe4\xbd\x93"));
    require(!chinese->isHidden(), "Native-name search lost Unicode");
    search->setText("owned-no-language-match");
    require(page->findChild<QLabel*>("languageEmpty")->isVisible(), "No-result state missing");
    search->clear();
    capture(page, folder, "language-initial");
    const auto code = scenario == "english" ? QStringLiteral("en") : QStringLiteral("zh-CN");
    if (scenario == "update-current") {
        chinese->click();
        qApp->processEvents();
        require(actions.pending() == 0 && !page->property("languageConfirmationPending").toBool()
            && !actions.host->property("languageRestartRequested").toBool(),
            "Current resources unnecessarily requested confirmation or restart");
        unchanged();
        actions.close_all();
        result(actions, folder, scenario, "parent");
        return;
    }
    if (scenario == "closed" || scenario == "covered" || scenario == "stale") {
        choice(page, code)->click();
        require(wait_for([&] { return QFileInfo::exists(folder.filePath("language-pack-held")); }),
            "Actual full language request was not held");
        QPointer<QDialog> cover;
        if (scenario == "closed") {
            actions.close_all();
        } else if (scenario == "covered") {
            cover = actions.cover();
        } else {
            actions.invalidate();
        }
        write(folder.filePath("language-pack-release"), "release");
        require(wait_for([&] { return actions.pending() == 0; }), "Held language worker did not drain");
        qApp->processEvents();
        unchanged();
        require(!actions.host->property("languageRestartRequested").toBool(), "Stale selection restarted the application");
        if (cover) {
            require(actions.active() == cover, "Covered language response replaced the active modal");
            capture(cover, folder, "language-covered");
        }
        actions.close_all();
        result(actions, folder, scenario, "parent");
        return;
    }
    const auto choose_language = [&](bool accept) {
        bool confirmed = false;
        std::exception_ptr failure;
        QTimer prompt;
        QObject::connect(&prompt, &QTimer::timeout, [&] {
            if (confirmed || failure || !page || !page->property("languageConfirmationPending").toBool()) {
                return;
            }
            auto* confirmation = actions.active();
            if (!confirmation || confirmation == page) {
                return;
            }
            confirmed = true;
            try {
                capture(confirmation, folder, accept ? "language-confirm" : "language-cancel");
                actions.choose(confirmation, accept);
            } catch (...) {
                failure = std::current_exception();
                confirmation->reject();
            }
        });
        prompt.start(5);
        auto* row = choice(page, code);
        require(row && row->isEnabled(), "Actual language activation unavailable");
        row->click();
        const auto completed = wait_for([&] {
            if (confirmed || failure || !page) {
                return true;
            }
            const auto* error = page->findChild<QLabel*>("languageStatus");
            return !page->property("languageRequestPending").toBool() && error && error->isVisible();
        });
        prompt.stop();
        require(completed, "Actual language activation did not complete");
        if (failure) {
            std::rethrow_exception(failure);
        }
        return confirmed;
    };
    if (scenario == "pack-failure" || scenario == "inconsistent"
            || scenario == "update-failure" || scenario == "update-future") {
        require(!choose_language(false), "Failed or inconsistent full language response reached confirmation");
        unchanged();
        require(!page->property("languageErrorCode").toString().isEmpty(), "Full language failure lost its error code");
        capture(page, folder, "language-pack-failure");
        if (scenario != "update-future") {
            require(choose_language(false), "Actual language retry did not recover");
        }
        unchanged();
    } else if (scenario == "directory-failure" || scenario == "cancel") {
        require(choose_language(false), "Source language confirmation missing");
        unchanged();
    } else if (scenario == "save-failure" || scenario == "restart-failure") {
        require(choose_language(true), "Language failure control did not reach the actual confirmation");
        unchanged();
        require(!actions.host->property("languageRestartRequested").toBool(), "Failed language transaction claimed restart");
        auto* error = page->findChild<QLabel*>("languageStatus");
        require(error && error->isVisible() && !error->text().isEmpty(), "Language transaction failure was hidden");
        capture(page, folder, "language-transaction-failure");
    } else {
        require(scenario == "success" || scenario == "english" || scenario == "update"
            || scenario == "update-base" || scenario == "update-full", "Unknown owned language scenario");
        require(choose_language(true) && actions.host->property("languageRestartRequested").toBool()
            && QFileInfo::exists(folder.filePath("language-restart-request.json")),
            "Actual language choice did not launch a replacement process");
        require(QString::fromStdString(native_language_resources().snapshot().language_code) == code,
            "Confirmed choice did not reach the active resources");
        result(actions, folder, scenario, "parent");
        return;
    }
    actions.close_all();
    require(wait_for([&] { return actions.pending() == 0; }), "Native language workers did not drain");
    result(actions, folder, scenario, "parent");
}

} // namespace telegram_like::client::app_desktop
