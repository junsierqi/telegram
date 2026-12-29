#include "app_desktop/tests/stars_history_smoke.h"
#include "app_desktop/desktop_stars.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetrics>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QPointer>
#include <QRegion>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTabBar>
#include <QThread>
#include <QTimer>

#include <limits>
#include <memory>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool value, const char* message) {
    if (!value) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(5);
    }
    return ready();
}

QWidget* visible(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->isVisible() && widget->objectName() == QLatin1String(name)) {
            return widget;
        }
    }
    return nullptr;
}

bool visible_content(QWidget* root, const char* name) {
    const auto* content = root ? root->findChild<QWidget*>(name) : nullptr;
    return content && content->isVisibleTo(root) && !content->visibleRegion().isEmpty();
}

bool history_visible(QWidget* root, int count, bool incoming) {
    const auto* name = incoming ? "starsHistoryEntry_stored-max" : "starsHistoryEntry_stored-min";
    const auto* row = root->findChild<QWidget*>(name);
    return visible_content(root, name) && row->parentWidget()
        && row->parentWidget()->height() >= count * row->height();
}

void remote(const QString& output, const QString& action) {
    QSaveFile request(QDir(output).filePath(action + ".request"));
    require(request.open(QIODevice::WriteOnly) && request.write("requested") == 9 && request.commit(),
            "Owned Stars fixture request failed");
    QFile result(QDir(output).filePath(action + ".result"));
    require(wait_for([&] { return result.isOpen() || result.open(QIODevice::ReadOnly); }),
            "Owned Stars fixture action did not finish");
    require(result.readAll() == "ok", "Owned Stars fixture action failed");
}

void capture(QWidget* widget, const QString& output, const QString& name) {
    require(widget && widget->grab().save(QDir(output).filePath(name + ".png")),
            "Actual Stars frame save failed");
    QJsonArray rows;
    for (auto* child : widget->findChildren<QWidget*>()) {
        if (child->objectName() != "starsHistoryPanel"
            && child->objectName() != "starsHistoryEntry_stored-min"
            && child->objectName() != "starsHistoryEntry_stored-max") {
            continue;
        }
        QJsonArray chain;
        for (auto* parent = child; parent; parent = parent->parentWidget()) {
            const auto position = parent->mapTo(widget, QPoint());
            const auto region = parent->visibleRegion().boundingRect();
            chain.append(QJsonObject{{"name", parent->objectName()},
                {"class", parent->metaObject()->className()}, {"visible", parent->isVisible()},
                {"hidden", parent->isHidden()}, {"window", parent->isWindow()},
                {"x", position.x()}, {"y", position.y()},
                {"width", parent->width()}, {"height", parent->height()},
                {"visible_width", region.width()}, {"visible_height", region.height()}});
            if (parent == widget) {
                break;
            }
        }
        rows.append(chain);
        if (child->objectName().startsWith("starsHistoryEntry_")) {
            require(child->grab().save(QDir(output).filePath(name + "-" + child->objectName() + ".png")),
                    "Actual Stars row diagnostic save failed");
        }
    }
    QFile diagnostics(QDir(output).filePath(name + "-widgets.json"));
    require(diagnostics.open(QIODevice::WriteOnly)
                && diagnostics.write(QJsonDocument(rows).toJson()) > 0,
            "Actual Stars widget diagnostics save failed");
}

} // namespace

void StarsHistorySmokeUrls::receive(const QUrl& url) {
    last_url = url;
    ++count;
}

void verify_stars_history(const StarsHistorySmokeActions& actions) {
    require(actions.provider && actions.provider->capabilities().stars_history,
            "Actual Stars read capability missing");
    auto saved_clipboard = std::make_unique<QMimeData>();
    if (const auto* source = QGuiApplication::clipboard()->mimeData()) {
        for (const auto& format : source->formats()) {
            saved_clipboard->setData(format, source->data(format));
        }
    }
    const QString sentinel = "owned Stars clipboard sentinel";
    const auto restore_clipboard = qScopeGuard([&] {
        const auto current = QGuiApplication::clipboard()->text();
        if (current == sentinel || current == "exact64-max") {
            QGuiApplication::clipboard()->setMimeData(saved_clipboard.release());
        }
    });
    StarsHistorySmokeUrls urls;
    QDesktopServices::setUrlHandler("https", &urls, "receive");
    const auto restore_urls = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
    int pending_pulses = 0;
    QTimer heartbeat;
    heartbeat.setInterval(10);
    QObject::connect(&heartbeat, &QTimer::timeout, [&] {
        if (QFile::exists(QDir(actions.output).filePath("history-entered.marker"))
            && !QFile::exists(QDir(actions.output).filePath("history-released.marker"))) {
            ++pending_pulses;
        }
    });
    heartbeat.start();
    const QPointer<QDialog> page(actions.open());
    require(page, "Actual Stars page did not open");
    QPointer<QWidget> history;
    require(wait_for([&] {
        history = page->findChild<QWidget*>("starsHistoryPanel");
        return history && history->property("starsHistoryKnown").toBool()
            && history->property("starsHistoryCount").toInt() == 100
            && history_visible(page, 100, false);
    }), "Actual Stars first100 paged entries unavailable");
    heartbeat.stop();
    require(pending_pulses >= 3, "Stars network request blocked the GUI event loop");
    capture(page, actions.output, "history-first100");
    auto* more = page->findChild<QAbstractButton*>("starsHistoryMore");
    require(more && more->isVisible(), "Actual Stars continuation control missing");
    more->click();
    require(wait_for([&] { return history->property("starsHistoryCount").toInt() == 125; }),
            "Actual Stars continuation lost or duplicated rows");
    require(!more->isVisible(), "Completed Stars page still offers continuation");
    auto* tabs = page->findChild<QTabBar*>("starsHistoryTabs");
    require(tabs && tabs->count() == 3, "Actual incoming/outgoing history filters unavailable");
    const auto select_filter = [&](int filter, int count) {
        for (int index = 0; index < tabs->count(); ++index) {
            if (tabs->tabData(index).toInt() == filter) {
                tabs->setCurrentIndex(index);
                break;
            }
        }
        require(wait_for([&] {
            return history->property("starsHistoryFilter").toInt() == filter
                && history->property("starsHistoryCount").toInt() == count
                && history_visible(page, count, filter == 1);
        }), "Actual Stars filter result mismatch");
    };
    select_filter(1, 63);
    capture(page, actions.output, "history-incoming");
    select_filter(2, 62);
    capture(page, actions.output, "history-outgoing");
    select_filter(0, 125);
    const auto open_receipt = [&] {
        auto* row = page->findChild<QAbstractButton*>("starsHistoryEntry_stored-max");
        require(row, "Actual owner transaction row missing");
        row->click();
        QPointer<QWidget> receipt;
        require(wait_for([&] {
            receipt = visible("starsReceiptModal");
            return receipt && receipt->property("starsReceiptEntryId").toString() == "stored-max"
                && visible_content(receipt, "starsReceiptAmount");
        }), "Actual owner receipt unavailable");
        return receipt;
    };
    auto receipt = open_receipt();
    auto* amount = receipt->findChild<QLabel*>("starsReceiptAmount");
    require(amount && amount->text() == nativeStarsExactAmount(
                (std::numeric_limits<qint64>::max)(), 999999999, true),
            "Actual receipt lost exact64 amount");
    require(QFontMetrics(amount->font()).horizontalAdvance(amount->text()) <= amount->width(),
            "Actual exact64 receipt amount is clipped");
    capture(receipt, actions.output, "receipt-exact64");
    auto* copy = receipt->findChild<QAbstractButton*>("starsReceiptTransactionId");
    auto* link = receipt->findChild<QAbstractButton*>("starsReceiptSuccessUrl");
    require(copy && copy->isEnabled() && link, "Actual receipt actions missing");
    copy->click();
    require(wait_for([&] { return QGuiApplication::clipboard()->text() == "exact64-max"; }),
            "Actual fresh receipt ID copy failed");
    link->click();
    require(wait_for([&] { return urls.count == 1; })
                && urls.last_url == QUrl("https://receipts.example.invalid/owned"),
            "Actual fresh receipt URL dispatch failed");
    remote(actions.output, "change-receipt");
    QGuiApplication::clipboard()->setText(sentinel);
    copy->click();
    require(receipt->property("starsReceiptBusy").toBool(), "Actual receipt refresh was not asynchronous");
    require(wait_for([&] { return !receipt->property("starsReceiptBusy").toBool(); }),
            "Actual stale receipt check did not finish");
    require(QGuiApplication::clipboard()->text() == sentinel, "Stale receipt changed clipboard");
    auto* state = receipt->findChild<QLabel*>("starsReceiptState");
    require(state && state->isVisible() && state->text().contains("changed"),
            "Actual changed receipt lacks an actionable message");
    capture(receipt, actions.output, "receipt-changed");
    auto* close = receipt->findChild<QAbstractButton*>("starsReceiptClose");
    require(close, "Actual receipt close control missing");
    close->click();
    require(wait_for([&] { return !receipt || !receipt->isVisible(); }), "Actual receipt failed to close");
    remote(actions.output, "hold-receipt");
    auto* row = page->findChild<QAbstractButton*>("starsHistoryEntry_stored-max");
    require(row, "Owner transaction row lost after receipt close");
    row->click();
    require(wait_for([&] {
        return QFile::exists(QDir(actions.output).filePath("receipt-entered.marker"));
    }), "Actual delayed receipt did not reach owned service");
    actions.invalidate();
    require(wait_for([&] { return !visible("starsReceiptModal"); }),
            "Stale account receipt stayed active");
    remote(actions.output, "release-receipt");
    require(wait_for([&] {
        return QFile::exists(QDir(actions.output).filePath("receipt-delivered.marker"));
    }), "Owned delayed receipt did not release");
    QElapsedTimer drain;
    drain.start();
    while (drain.elapsed() < 500) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(5);
    }
    require(!visible("starsReceiptModal"), "Late response reopened a stale account receipt");
    actions.restore();
    if (page) {
        page->reject();
    }
}

} // namespace telegram_like::client::app_desktop
