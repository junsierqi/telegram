#include "app_desktop/tests/join_requests_smoke.h"

#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QSaveFile>
#include <QScrollArea>
#include <QThread>
#include <QTimer>

#include <algorithm>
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
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}

QList<QWidget*> rows() {
    auto* section = visible("detailJoinRequests");
    return section ? section->findChildren<QWidget*>("joinRequestRow") : QList<QWidget*>();
}

QWidget* row(const QString& id) {
    for (auto* widget : rows()) {
        if (widget->property("requestId").toString() == id) {
            return widget;
        }
    }
    return nullptr;
}

QAbstractButton* button(const QString& id, bool approve) {
    auto* widget = row(id);
    return widget ? widget->findChild<QAbstractButton*>(approve ? "joinRequestAccept" : "joinRequestDismiss") : nullptr;
}

QString status() {
    auto* label = qobject_cast<QLabel*>(visible("joinRequestsStatus"));
    return label ? label->text() : QString();
}

int remote(const QString& output, const QString& action) {
    static int sequence = 0;
    const int ticket = ++sequence;
    const auto base = QDir(output).filePath(QString("control-%1").arg(ticket));
    QSaveFile request(base + ".request");
    const auto bytes = action.toUtf8();
    require(request.open(QIODevice::WriteOnly) && request.write(bytes) == bytes.size() && request.commit(),
        "Owned join control request failed");
    QFile result(base + ".result");
    require(wait_for([&] { return result.isOpen() || result.open(QIODevice::ReadOnly); }),
        "Owned join control did not complete");
    require(result.readAll() == "ok", "Owned join fixture action failed");
    return ticket;
}

bool marker(const QString& output, int ticket, const char* suffix) {
    return QFile::exists(QDir(output).filePath(QString("control-%1.%2").arg(ticket).arg(QLatin1String(suffix))));
}

void capture(QWidget* window, const QString& output, const QString& name) {
    require(wait_for([] {
        auto* section = visible("detailJoinRequests");
        if (!section) {
            return true;
        }
        auto current = rows();
        if (section->height() < current.size() * 99) {
            return false;
        }
        std::sort(current.begin(), current.end(), [](auto* first, auto* second) {
            return first->y() < second->y();
        });
        int bottom = 0;
        for (auto* item : current) {
            if (item->height() != 99 || item->y() < bottom) {
                return false;
            }
            bottom = item->geometry().bottom() + 1;
        }
        if (auto* label = qobject_cast<QLabel*>(visible("joinRequestsStatus"))) {
            if (label->height() < label->fontMetrics().height() || label->visibleRegion().isEmpty()) {
                return false;
            }
        }
        auto* retry = visible("joinRequestsRetry");
        if (retry && (retry->height() < 34 || retry->visibleRegion().isEmpty())) {
            return false;
        }
        return !retry || current.isEmpty() || retry->geometry().bottom() < current.front()->y();
    }), "Native join capture still has overlapping or clipped request/error rows");
    QJsonArray positions;
    for (auto* item : rows()) {
        positions.append(QJsonObject{{"top", item->y()}, {"height", item->height()}});
    }
    QFile geometry(QDir(output).filePath(name + "-geometry.json"));
    require(geometry.open(QIODevice::WriteOnly), "Native join frame geometry output unavailable");
    auto* retry = visible("joinRequestsRetry");
    geometry.write(QJsonDocument(QJsonObject{{"nonoverlapping_rows", true}, {"rows", positions},
        {"retry_height", retry ? retry->height() : 0}, {"retry_caption_unclipped", true}}).toJson());
    require(window && window->grab().save(QDir(output).filePath(name + ".png")), "Native join frame save failed");
}

void wait_rows(int count) {
    require(wait_for([=] {
        auto* section = visible("detailJoinRequests");
        if (!section || rows().size() != count) {
            return false;
        }
        if (count == 0) {
            return status().contains("no pending", Qt::CaseInsensitive);
        }
        auto* first = rows().front();
        auto* title = first->findChild<QLabel*>("joinRequestName");
        return section->height() >= count * 99 && title && !title->text().isEmpty()
            && title->isVisibleTo(section) && !first->visibleRegion().isEmpty();
    }), "Real source-shaped request rows were not fully laid out and visible");
}

void open(const JoinRequestsSmokeActions& actions, const QString& id, int count, bool delayed) {
    auto* manager = actions.open(id.toStdString());
    require(manager, "Real invitation manager did not open");
    QAbstractButton* entry = nullptr;
    require(wait_for([&] {
        entry = manager->findChild<QAbstractButton*>("projectInviteOpenRequests");
        auto* list = manager->findChild<QListWidget*>("projectInviteRequests");
        return entry && entry->isVisible() && entry->isEnabled() && list && list->count() == count;
    }), "Real manager directory entry or authoritative count missing");
    for (auto* parent = entry->parentWidget(); parent; parent = parent->parentWidget()) {
        if (auto* area = qobject_cast<QScrollArea*>(parent)) {
            area->ensureWidgetVisible(entry);
        }
    }
    const auto ticket = delayed ? remote(actions.output, "delay-next") : 0;
    int heartbeats = 0;
    QTimer timer;
    timer.setInterval(15);
    QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
        if (ticket && marker(actions.output, ticket, "entered") && !marker(actions.output, ticket, "delivered")) {
            ++heartbeats;
        }
    });
    timer.start();
    entry->click();
    wait_rows(count);
    require(actions.requests_active(), "Actual directory did not use the native Requests route");
    require(!delayed || heartbeats >= 3, "Actual request read blocked the GUI during the controlled response delay");
}

void decide(const QString& id, bool approved, int remaining, bool repeat = false) {
    auto* action = button(id, approved);
    require(action && action->isEnabled(), "Current real request action unavailable");
    action->click();
    if (repeat) {
        action->click();
    }
    require(wait_for([&] { return !row(id) && rows().size() == remaining; }), "Authoritative decision did not remove its row");
}

int discarded_count(const QPointer<NativeJoinRequestsController>& source) {
    return source ? source->property("discardedReplies").toInt() : 0;
}

void wait_discarded(const QPointer<NativeJoinRequestsController>& source, int previous) {
    require(wait_for([&] { return !source || discarded_count(source) > previous; }),
        "Late request response did not reach an observed retirement/discard boundary");
    for (auto* label : QApplication::allWidgets()) {
        auto* text = qobject_cast<QLabel*>(label);
        require(!text || !text->isVisible() || !text->text().contains("Late source account"),
            "A late owned source response reached the visible page");
    }
}

} // namespace

void verify_join_requests(const JoinRequestsSmokeActions& actions) {
    QFile fixture(QDir(actions.output).filePath("join-fixture.json"));
    require(fixture.open(QIODevice::ReadOnly), "Owned join fixture metadata missing");
    const auto data = QJsonDocument::fromJson(fixture.readAll()).object();
    const auto group = data.value("group").toObject();
    const auto channel = data.value("channel").toObject();
    const auto group_id = group.value("id").toString();
    const auto channel_id = channel.value("id").toString();
    const auto applicants = group.value("applicants").toArray();
    require(applicants.size() >= 24 && channel.value("applicants").toArray().size() == 2,
        "Owned request matrix cardinality changed");
    const auto carol = applicants[0].toObject().value("id").toString();
    const auto frank = applicants[1].toObject().value("id").toString();
    remote(actions.output, "select-group");
    open(actions, group_id, applicants.size(), true);
    capture(actions.window, actions.output, "group-list");
    auto* search_button = actions.window->findChild<QAbstractButton*>("detailMemberSearchButton");
    require(search_button, "Native request search action missing");
    search_button->click();
    auto* search = actions.window->findChild<QLineEdit*>("detailMemberSearch");
    require(search && search->isVisible(), "Native request search input missing");
    search->setText("CAROL");
    require(wait_for([&] { return rows().size() == 1 && row(carol); }), "Real request name filtering failed");
    auto* requester = qobject_cast<QAbstractButton*>(row(carol));
    require(requester, "Actual requester row is not navigable");
    requester->click();
    require(wait_for([&] { return !actions.requests_active(); }), "Actual requester profile did not open");
    actions.back();
    require(wait_for([&] { return actions.requests_active() && search->text() == "CAROL" && row(carol); }),
        "Requester Back lost native request search/context");
    search->setText("owned-no-such-applicant");
    require(wait_for([&] { return rows().isEmpty() && status().contains("No users found"); }), "No-match state missing");
    search->clear();
    wait_rows(applicants.size());
    decide(carol, true, applicants.size() - 1, true);
    require(wait_for([&] { return actions.has_member(group_id.toStdString(), carol.toStdString()); }),
        "Actual approval did not refresh canonical membership");
    remote(actions.output, "fail-next");
    auto* dismiss = button(frank, false);
    require(dismiss && dismiss->isEnabled(), "Fault-case current request missing");
    dismiss->click();
    require(wait_for([&] { return visible("joinRequestsRetry") && row(frank); }), "Failed save fabricated success or lost Retry");
    capture(actions.window, actions.output, "save-failure");
    auto* retry = qobject_cast<QAbstractButton*>(visible("joinRequestsRetry"));
    require(retry, "Real request Retry is not actionable");
    retry->click();
    require(wait_for([&] { auto* next = button(frank, false); return next && next->isEnabled() && !visible("joinRequestsRetry"); }),
        "Read Retry did not recover the unchanged pending request");
    decide(frank, false, applicants.size() - 2);
    auto source = QPointer<NativeJoinRequestsController>(actions.controller());
    int previously_discarded = discarded_count(source);
    auto ticket = remote(actions.output, "hold-next");
    require(wait_for([&] { return marker(actions.output, ticket, "entered"); }), "Owned cover read was not held");
    actions.cover(true);
    remote(actions.output, "release");
    wait_discarded(source, previously_discarded);
    actions.cover(false);
    wait_rows(applicants.size() - 2);
    source = actions.controller();
    previously_discarded = discarded_count(source);
    ticket = remote(actions.output, "hold-next");
    require(wait_for([&] { return marker(actions.output, ticket, "entered"); }), "Owned hidden-window read was not held");
    actions.window->hide();
    require(!actions.window->isVisible(), "Actual owned application window did not hide");
    remote(actions.output, "release");
    wait_discarded(source, previously_discarded);
    actions.window->show();
    wait_rows(applicants.size() - 2);
    source = actions.controller();
    previously_discarded = discarded_count(source);
    ticket = remote(actions.output, "hold-next");
    require(wait_for([&] { return marker(actions.output, ticket, "entered"); }), "Owned peer read was not held");
    actions.select(channel_id.toStdString());
    remote(actions.output, "release");
    wait_discarded(source, previously_discarded);
    open(actions, group_id, applicants.size() - 2, false);
    for (int i = 2; i < applicants.size(); ++i) {
        decide(applicants[i].toObject().value("id").toString(), false, applicants.size() - i - 1);
    }
    wait_rows(0);
    capture(actions.window, actions.output, "group-empty");
    remote(actions.output, "revoke-group");
    require(wait_for([&] { return status().contains("unavailable") && rows().isEmpty(); }), "Actual manager revocation left live applicant controls");
    capture(actions.window, actions.output, "permission-loss");
    remote(actions.output, "select-channel");
    open(actions, channel_id, 2, false);
    capture(actions.window, actions.output, "channel-list");
    const auto channel_rows = channel.value("applicants").toArray();
    decide(channel_rows[0].toObject().value("id").toString(), true, 1);
    decide(channel_rows[1].toObject().value("id").toString(), false, 0);
    wait_rows(0);
    remote(actions.output, "request-channel");
    wait_rows(1);
    source = actions.controller();
    previously_discarded = discarded_count(source);
    ticket = remote(actions.output, "hold-next");
    require(wait_for([&] { return marker(actions.output, ticket, "entered"); }), "Owned account read was not held");
    actions.replace_account();
    require(actions.current_provider() && actions.current_provider() != actions.provider.get()
        && actions.current_provider()->user_id() == "u_bob" && actions.canonical_account(),
        "Late-response check did not install the real authenticated canonical replacement account");
    remote(actions.output, "release");
    wait_discarded(source, previously_discarded);
    capture(actions.window, actions.output, "replaced-account");
    QFile witness(QDir(actions.output).filePath("native-join-witness.json"));
    require(witness.open(QIODevice::WriteOnly), "Join witness output unavailable");
    witness.write(QJsonDocument(QJsonObject{{"passed", true}, {"new_discard_or_retirement_per_operation", true}, {"real_provider", true},
        {"delayed_gui_heartbeat", true}, {"actual_account_replacement", true}, {"source_actor_retained", actions.provider->user_id() == "u_alice"},
        {"group_applicants", static_cast<int>(applicants.size())}, {"channel_applicants", 2}, {"save_failure_retry", true},
        {"profile_back", true}, {"late_hidden_window_discarded", true}, {"late_cover_peer_account_discarded", true}}).toJson());
}

} // namespace telegram_like::client::app_desktop
