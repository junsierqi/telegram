#include "app_desktop/tests/pinned_messages_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/history/pinned_messages_widgets.h"
#include "transport/control_plane_client.h"

#include <QApplication>
#include <QBuffer>
#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPixmap>
#include <QPushButton>
#include <QTextBrowser>
#include <QThread>
#include <QTimer>
#include <QToolButton>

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

void settle() {
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void await(const std::function<bool()>& ready, const char* message) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < 10000) {
        settle();
        QThread::msleep(5);
    }
    require(ready(), message);
}

void click_at(QWidget* button, QPointF local) {
    require(button && button->isVisible() && button->isEnabled(), "Actual pinned control is unavailable");
    const QPointF global(button->mapToGlobal(local.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, local, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(button, &press);
    QApplication::sendEvent(button, &release);
    settle();
}

void click(QWidget* button) {
    require(button, "Actual pinned control is missing");
    click_at(button, button->rect().center());
}

QPushButton* affirmative(QDialog* page) {
    if (page) {
        for (auto* button : page->findChildren<QPushButton*>()) {
            if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                return button;
            }
        }
    }
    return nullptr;
}

QModelIndex message_index(BubbleListView* view, const QString& id) {
    for (int row = 0; row < view->model()->rowCount(); ++row) {
        if (view->messageIdAtRow(row) == id) {
            return view->model()->index(row, 0);
        }
    }
    throw std::runtime_error("Actual pinned bubble is missing");
}

void menu_action(QWidget* host, BubbleListView* view, const QString& id, const QString& label) {
    const auto index = message_index(view, id);
    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
    settle();
    auto chosen = std::make_shared<bool>(false);
    auto owned = std::make_shared<QPointer<QMenu>>();
    QTimer::singleShot(0, host, [chosen, owned, label] {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        *owned = menu;
        if (menu && menu->objectName() == "pinnedMessageMenu") {
            for (auto* action : menu->actions()) {
                if (action->text().remove('&') == label && action->isEnabled()) {
                    action->trigger();
                    *chosen = true;
                    break;
                }
            }
            menu->close();
        }
    });
    QTimer::singleShot(1000, host, [owned] {
        if (*owned) {
            (*owned)->close();
        }
    });
    const auto point = view->visualRect(index).center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, view->viewport()->mapToGlobal(point));
    QApplication::sendEvent(view->viewport(), &event);
    require(*chosen, "Actual pinned context action was not reached");
}
} // namespace

void verify_pinned_messages(const PinnedMessagesSmokeActions& actions) {
    require(actions.host && actions.bar && actions.messages && actions.provider, "Pinned workflow missing real controls");
    backend::MessagePinsQuery query;
    query.conversation_id = actions.conversation;
    const auto metadata = actions.provider->message_pins(query);
    require(metadata.ok && metadata.count == 5 && metadata.selected_message, "Owned five-pin service fixture missing");
    const auto top = metadata.top_message_id;
    actions.refresh(true);
    const auto tail = actions.current();
    require(std::none_of(tail.messages.begin(), tail.messages.end(), [&](const auto& row) { return row.message_id == top; }),
            "Unloaded pin fixture accidentally loaded the target");
    await([&] { return actions.bar->isVisible() && actions.bar->property("pinCount").toInt() == 5; },
          "Authoritative count did not reach actual unloaded PinBar");
    const auto capture = [&](QWidget* widget, const char* name) {
        settle();
        require(widget && widget->grab().save(QDir(actions.output).filePath(QString::fromLatin1(name) + ".png")),
                "Pinned workflow frame capture failed");
    };
    capture(actions.host, "pinned-unloaded-bar");
    click(actions.bar);
    await([&] { return actions.focused() == QString::fromStdString(top); }, "Actual unloaded pin did not navigate through history");
    await([&] { return actions.bar->property("pinIndex").toInt() == 3; }, "Actual pin cycling did not select predecessor");
    capture(actions.host, "pinned-previous-bar");
    click(actions.bar->findChild<QToolButton*>("pinnedMessagesAction"));
    auto* view = actions.host->findChild<QWidget*>("pinnedMessagesView");
    require(view && view->isVisible(), "Native show-all action did not open pinned history");
    auto* title = view->findChild<QLabel*>("pinnedMessagesTitle");
    await([&] { return title && title->text() == "5 pinned messages"; }, "Pinned history count missing");
    auto* pinned_view = dynamic_cast<PinnedMessagesView*>(view);
    require(pinned_view, "Actual pinned view type missing");
    backend::MessagePinsQuery first_query;
    first_query.conversation_id = actions.conversation;
    const auto first_result = actions.provider->message_pins(first_query);
    require(first_result.ok && !first_result.conversation.messages.empty(),
            "Actual first-render pinned snapshot missing");
    PinnedMessagesContext first_context;
    first_context.provider = actions.provider;
    first_context.actor = actions.provider->user_id();
    first_context.session = actions.provider->session_id();
    first_context.scope = pinned_view->message_store().account_scope();
    first_context.conversation = actions.conversation;
    require(!first_context.actor.empty() && !first_context.scope.empty(),
            "Actual pinned context missing authenticated identity");
    // A loaded first render must work without a preceding loading render.
    PinnedMessagesController first_controller(nullptr, [first_context] { return first_context; }, [] {});
    first_controller.set_preview(first_result);
    require(first_controller.error().empty(), "Actual pinned preview snapshot was rejected");
    PinnedMessagesView first_view;
    first_view.render(first_controller, first_context, {}, DesktopBubblePalette{});
    const auto& first_store = first_view.message_store();
    const auto* first_peer = first_store.selected_conversation();
    QFile identity(QDir(actions.output).filePath("pinned-first-render-identity.json"));
    require(identity.open(QIODevice::WriteOnly), "First-render identity evidence unavailable");
    identity.write(QJsonDocument(QJsonObject{
        {"expected_actor", QString::fromStdString(first_context.actor)},
        {"first_actor", QString::fromStdString(first_store.current_user_id())},
        {"native_actor", QString::fromStdString(pinned_view->message_store().current_user_id())},
        {"scope_matches", first_store.account_scope() == first_context.scope},
        {"source_rows", qint64(first_result.conversation.messages.size())},
        {"view_rows", first_peer ? qint64(first_peer->messages.size()) : 0},
    }).toJson());
    identity.close();
    require(first_store.current_user_id() == first_context.actor,
            "First loaded pinned render lost its authenticated actor");
    require(first_store.account_scope() == first_context.scope && first_peer
                && first_peer->conversation_id == first_context.conversation,
            "First loaded pinned render lost its account or conversation");
    require(first_peer->messages.size() == first_result.conversation.messages.size()
                && std::all_of(first_result.conversation.messages.begin(), first_result.conversation.messages.end(),
                    [&](const auto& source) {
                        return std::any_of(first_peer->messages.begin(), first_peer->messages.end(),
                            [&](const auto& row) { return row.message_id == source.message_id; });
                    }), "First loaded pinned render changed actual source rows");
    require(pinned_view->message_store().current_user_id() == first_context.actor,
            "Actual main-window pinned view lost its authenticated actor");
    capture(actions.host, "pinned-history");
    click(view->findChild<QToolButton*>("pinnedMessagesSearchButton"));
    auto* search = view->findChild<QLineEdit*>("pinnedMessagesSearch");
    require(search && search->isVisible(), "Pinned history search did not open");
    search->setText("source 20");
    auto* history = view->findChild<BubbleListView*>("pinnedMessagesHistory");
    auto* results = view->findChild<QListWidget*>("pinnedMessagesSearchResults");
    auto* counter = view->findChild<QPushButton*>("pinnedSearchCount");
    await([&] { return results && results->count() == 1 && counter && counter->text() == "1 of 1"; },
          "Real pinned text search did not populate its independent result subset");
    require(actions.current().messages.size() > 1, "Pinned search contaminated canonical history");
    require(!view->findChild<QPushButton*>("pinnedMessagesFooter")->isVisible(), "Search retained the normal clear footer");
    capture(actions.host, "pinned-search");
    click(counter);
    require(results->isVisible(), "Search result list did not open");
    capture(actions.host, "pinned-search-results");
    click_at(results->viewport(), results->visualItemRect(results->item(0)).center());
    require(!results->isVisible() && history->isVisible(), "Choosing a search result did not return to pinned history");
    click(view->findChild<QToolButton*>("pinnedSearchSender"));
    auto* sender_page = actions.host->findChild<QDialog*>("pinnedSearchSenderModal");
    require(sender_page, "Actual pinned sender chooser missing");
    QPushButton* bob = nullptr;
    for (auto* row : sender_page->findChildren<QPushButton*>()) {
        if (row->property("pinnedSenderId").toString() == "u_bob") {
            bob = row;
        }
    }
    click(bob);
    await([&] { return counter->text() == "No results"; }, "Sender filter did not reach authoritative search");
    click(view->findChild<QToolButton*>("pinnedSearchSender"));
    sender_page = actions.host->findChild<QDialog*>("pinnedSearchSenderModal");
    QPushButton* all = nullptr;
    for (auto* row : sender_page->findChildren<QPushButton*>()) {
        if (row->property("pinnedSenderId").isValid() && row->property("pinnedSenderId").toString().isEmpty()) {
            all = row;
        }
    }
    click(all);
    await([&] { return counter->text() == "1 of 1"; }, "Sender filter reset did not recover");
    click(view->findChild<QToolButton*>("pinnedSearchDate"));
    await([&] { return actions.host->findChild<QDialog*>("pinnedSearchCalendarModal") != nullptr; },
          "Actual pinned calendar did not open");
    QPointer<QDialog> calendar(actions.host->findChild<QDialog*>("pinnedSearchCalendarModal"));
    auto* calendar_view = calendar->findChild<NativeCalendarView*>();
    require(calendar_view, "Actual native pinned calendar view missing");
    capture(calendar, "pinned-search-calendar");
    auto* days = calendar_view->daysWidget();
    const int day_offset = int(days->property("calendarFirstDate").toDate().daysTo(QDate::currentDate()));
    click_at(days, QPointF(14 + day_offset % 7 * 48 + 24, day_offset / 7 * 40 + 20));
    await([&] { return !calendar || !calendar->isVisible(); }, "Actual calendar date click did not navigate");
    search->clear();
    await([&] { return results->count() == 5 && counter->text() == "1 of 5"; }, "Pinned search clear did not restore its result set");
    click(view->findChild<QToolButton*>("pinnedSearchNext"));
    await([&] { return counter->text() == "2 of 5"; }, "Pinned search result navigation did not advance");
    click(view->findChild<QToolButton*>("pinnedSearchPrevious"));
    require(counter->text() == "1 of 5", "Pinned search previous did not restore position");
    click(view->findChild<QToolButton*>("pinnedMessagesBack"));
    require(view->isVisible() && !search->isVisible() && title->isVisible(), "Search Back did not restore pinned section");
    QString photo;
    for (const auto& row : metadata.conversation.messages) {
        if (row.text == "native pin source 20") {
            photo = QString::fromStdString(row.message_id);
        }
    }
    const auto photo_index = message_index(history, photo);
    history->scrollTo(photo_index, QAbstractItemView::PositionAtCenter);
    settle();
    auto* delegate = dynamic_cast<BubbleDelegate*>(history->itemDelegate());
    require(delegate, "Actual pinned photo delegate missing");
    QStyleOptionViewItem photo_option;
    photo_option.initFrom(history->viewport());
    await([&] {
        photo_option.rect = history->visualRect(photo_index);
        return !delegate->photoRect(photo_option, photo_index).isEmpty();
    }, "Actual pinned photo never produced a hit rectangle");
    click_at(history->viewport(), delegate->photoRect(photo_option, photo_index).center());
    await([&] { return actions.media_ready && actions.media_ready(); }, "Pinned photo did not decode from its independent source");
    QWidget* viewer = nullptr;
    for (auto* candidate : actions.host->findChildren<QWidget*>("nativePhotoViewer")) {
        if (candidate->isVisible()) {
            viewer = candidate;
        }
    }
    require(viewer && viewer->property("sourcePeer").toString() == QString::fromStdString(actions.conversation),
            "Pinned photo used another source conversation");
    capture(viewer, "pinned-photo-viewer");
    click(viewer->findChild<QAbstractButton*>("viewerClose"));
    settle();
    const auto first = QString::fromStdString(metadata.conversation.messages[0].message_id);
    const auto second = QString::fromStdString(metadata.conversation.messages[1].message_id);
    menu_action(actions.host, history, first, "Select Message");
    menu_action(actions.host, history, second, "Select Message");
    auto* selection = view->findChild<QWidget*>("pinnedSelectionHeader");
    require(selection && selection->isVisible() && history->selectedMessageIds().size() == 2,
            "Pinned native menus did not select both independent rows");
    menu_action(actions.host, history, first, "Copy Selected");
    require(QApplication::clipboard()->text() == "native pin source 0\n\nnative pin source 10",
            "Pinned Copy Selected used ordinary history or the wrong order");
    capture(actions.host, "pinned-selection");
    click(selection->findChild<QAbstractButton*>("selectionCancel"));
    require(history->selectedMessageIds().isEmpty(), "Pinned selection Cancel retained rows");
    const auto voice_index = message_index(history, second);
    require(voice_index.data(BubbleMessageModel::AttachmentMimeRole).toString() == "audio/wav",
            "Pinned typed voice metadata was lost");
    if (!metadata.can_manage) {
        require(voice_index.data(BubbleMessageModel::MediaUnreadRole).toBool(), "Incoming pinned voice was already heard");
    }
    history->scrollTo(voice_index, QAbstractItemView::PositionAtCenter);
    settle();
    QStyleOptionViewItem voice_option;
    voice_option.initFrom(history->viewport());
    voice_option.rect = history->visualRect(voice_index);
    const auto voice_rect = delegate->attachmentCardRect(voice_option, voice_index);
    require(!voice_rect.isEmpty(), "Pinned voice did not produce a native card");
    click_at(history->viewport(), QPoint(voice_rect.left() + 20, voice_rect.center().y()));
    await([&] { return actions.audio_playing && actions.audio_playing(); }, "Pinned voice never entered real PlayingState");
    if (!metadata.can_manage) {
        await([&] {
            return !message_index(history, second).data(BubbleMessageModel::MediaUnreadRole).toBool();
        }, "Unloaded pinned voice receipt did not refresh its derived row");
        const auto heard = actions.provider->message_pins(query);
        const auto found = std::find_if(heard.conversation.messages.begin(), heard.conversation.messages.end(),
            [&](const auto& row) { return row.message_id == second.toStdString(); });
        require(found != heard.conversation.messages.end() && found->media_unread == std::optional<bool>(false),
                "Pinned voice fabricated heard state without a service receipt");
    }
    capture(actions.host, "pinned-voice-playing");
    voice_option.rect = history->visualRect(message_index(history, second));
    const auto pause_rect = delegate->attachmentCardRect(voice_option, message_index(history, second));
    click_at(history->viewport(), QPoint(pause_rect.left() + 20, pause_rect.center().y()));
    await([&] { return !actions.audio_playing(); }, "Pinned voice did not pause");
    if (!metadata.can_manage) {
        const auto remote_voice = std::find_if(metadata.conversation.messages.begin(), metadata.conversation.messages.end(),
            [](const auto& row) { return row.text == "native pin source 30"; });
        require(remote_voice != metadata.conversation.messages.end(), "Remote receipt voice fixture missing");
        const auto identifier = QString::fromStdString(remote_voice->message_id);
        require(message_index(history, identifier).data(BubbleMessageModel::MediaUnreadRole).toBool(),
                "Unplayed second voice lost its independent unread flag");
        const auto arguments = QApplication::arguments();
        const auto option = [&](const QString& name) {
            const auto index = arguments.indexOf(name);
            require(index >= 0 && index + 1 < arguments.size(), "Remote receipt requires the owned service arguments");
            return arguments[index + 1].toStdString();
        };
        transport::ControlPlaneClient mirror;
        require(mirror.connect(option("--host"), static_cast<unsigned short>(std::stoul(option("--port"))))
            && mirror.login(option("--user"), option("--password"), "pinned-receipt-mirror").ok
            && mirror.user_id() == actions.provider->user_id() && mirror.session_id() != actions.provider->session_id(),
            "Remote media receipt did not use another authenticated connection");
        require(mirror.mark_message_media_read({actions.conversation, remote_voice->message_id, remote_voice->attachment_id}).ok,
                "Remote media receipt was rejected");
        await([&] {
            return !message_index(history, identifier).data(BubbleMessageModel::MediaUnreadRole).toBool();
        }, "Another connection's media receipt did not refresh pinned history");
        capture(actions.host, "pinned-remote-voice-receipt");
    }
    click(view->findChild<QToolButton*>("pinnedMessagesBack"));
    require(!view->isVisible(), "Pinned history Back did not restore original chat");

    actions.show_list();
    await([&] { return view->isVisible() && history->model()->rowCount() > 0; }, "Pinned history did not reopen for forwarding");
    menu_action(actions.host, history, first, "Forward");
    auto* forward = actions.host->findChild<QDialog*>("forwardRecipientModal");
    auto* recipients = forward ? forward->findChild<QListWidget*>("forwardRecipients") : nullptr;
    require(forward && recipients, "Pinned forwarding recipient chooser missing");
    QListWidgetItem* recipient = nullptr;
    for (int row = 0; row < recipients->count(); ++row) {
        if (recipients->item(row)->data(Qt::UserRole).toString() == QString::fromStdString(actions.conversation)) {
            recipient = recipients->item(row);
            break;
        }
    }
    require(recipient, "Pinned forwarding destination missing");
    recipients->scrollToItem(recipient);
    settle();
    click_at(recipients->viewport(), recipients->visualItemRect(recipient).center());
    auto* preview = actions.host->findChild<QWidget*>("composerReplyBar");
    auto* send = actions.host->findChild<QAbstractButton*>("composerSend");
    await([&] { return !view->isVisible() && preview && preview->isVisible() && send && send->isVisible()
        && send->isEnabled() && actions.current().conversation_id == actions.conversation; },
        "Pinned forward did not reveal its recipient composer");
    capture(actions.host, "pinned-forward-recipient");
    click(send);
    await([&] { return !preview->isVisible(); }, "Pinned captured-source forward did not finish");
    const auto forwarded = actions.provider->conversation_history_page(actions.conversation, {}, 50);
    require(forwarded.ok && std::any_of(forwarded.conversations.begin(), forwarded.conversations.end(), [&](const auto& peer) {
        return peer.conversation_id == actions.conversation && std::any_of(peer.messages.begin(), peer.messages.end(), [&](const auto& row) {
            return row.forwarded_from_conversation_id == actions.conversation && row.forwarded_from_message_id == first.toStdString();
        });
    }), "Pinned forward did not persist its unloaded source reference");
    actions.refresh(true);

    if (!metadata.can_manage) {
        actions.show_list();
        await([&] { return view->findChild<QPushButton*>("pinnedMessagesFooter")->isVisible()
            && view->findChild<QPushButton*>("pinnedMessagesFooter")->isEnabled()
            && view->findChild<QPushButton*>("pinnedMessagesFooter")->text() == "HIDE ALL"; }, "Readonly pinned footer granted management");
        click(view->findChild<QPushButton*>("pinnedMessagesFooter"));
        auto* page = actions.host->findChild<QDialog*>("hidePinnedMessagesModal");
        require(page && affirmative(page), "Readonly local hide confirmation missing");
        capture(page, "pinned-hide-confirm");
        click(affirmative(page));
        await([&] { return !actions.bar->isVisible(); }, "Readonly local hide did not hide bar");
        require(actions.provider->message_pins(query).count == 5, "Local hide mutated authoritative pins");
        actions.pin_newer();
        actions.refresh(true);
        await([&] { return actions.bar->isVisible() && actions.bar->property("pinCount").toInt() == 6; },
              "A newly pinned top message did not restore the locally hidden bar");
    } else {
        actions.refresh(false);
        const auto complete = actions.current();
        const auto older = std::find_if(complete.messages.begin(), complete.messages.end(), [](const auto& row) {
            return row.text == "native pin source 5";
        });
        require(older != complete.messages.end(), "Owned older unpinned target missing");
        QPointer<QDialog> page(actions.pin(older->message_id));
        await([&] { return page && affirmative(page) && affirmative(page)->isEnabled(); }, "Old-target authority did not arrive");
        auto* text = page->findChild<QTextBrowser*>("nativeMessageText");
        auto* notify = page->findChild<QCheckBox*>("pinNotifyMembers");
        require(text && text->toPlainText() == "Do you want to pin an older message while leaving a more recent one pinned?"
                && notify && !notify->isVisible(), "Source older-target prompt or checkbox absence differs");
        capture(page, "pinned-old-confirm");
        click(affirmative(page));
        await([&] { return !page || !page->isVisible(); }, "Actual old pin did not finish");
        require(actions.provider->message_pins(query).count == 6, "Actual old pin did not persist");
        actions.show_list();
        await([&] { return title->text() == "6 pinned messages"; }, "Old pin did not reach pinned history");
        menu_action(actions.host, history, QString::fromStdString(older->message_id), "Delete");
        page = actions.host->findChild<QDialog*>("deleteMessageModal");
        require(page && affirmative(page), "Pinned captured-source Delete confirmation missing");
        if (auto* revoke = page->findChild<QCheckBox*>("deleteForEveryone"); revoke && !revoke->isChecked()) {
            click(revoke);
        }
        click(affirmative(page));
        await([&] { return !page || !page->isVisible(); }, "Pinned captured-source Delete did not finish");
        await([&] { return title->text() == "5 pinned messages"; }, "Deleted pin remained in its derived index");
        require(actions.provider->message_pins(query).count == 5, "Pinned Delete did not reach authoritative service");
        auto* footer = view->findChild<QPushButton*>("pinnedMessagesFooter");
        await([&] { return footer->isEnabled(); }, "Actual clear footer unavailable");
        click(footer);
        page = actions.host->findChild<QDialog*>("clearPinnedMessagesModal");
        require(page && affirmative(page), "Actual clear confirmation missing");
        capture(page, "pinned-clear-confirm");
        click(affirmative(page));
        await([&] { return !page || !page->isVisible() || page->findChild<QLabel*>("nativeMessageError"); },
              "Actual clear/readback did not complete");
        if (page && page->isVisible()) {
            auto* error = page->findChild<QLabel*>("nativeMessageError");
            require(error && error->text().contains("changed", Qt::CaseInsensitive), "Unexpected clear failure");
            capture(page, "pinned-clear-conflict");
            page->reject();
            settle();
            actions.show_list();
            await([&] { return title->text() == "6 pinned messages" && footer->isEnabled(); }, "Conflict refresh did not retain the new pin");
            click(footer);
            page = actions.host->findChild<QDialog*>("clearPinnedMessagesModal");
            require(page && affirmative(page), "Refreshed clear confirmation missing");
            click(affirmative(page));
            await([&] { return !page || !page->isVisible(); }, "Confirmed fresh clear did not complete");
        }
        await([&] { return !actions.bar->isVisible(); }, "Cleared authoritative bar stayed visible");
        require(actions.provider->message_pins(query).count == 0, "Actual clear left pinned messages");

        QStringList photos;
        for (int index = 0; index < 9; ++index) {
            QImage image(16, 16, QImage::Format_RGB32);
            image.fill(QColor(38 + index * 10, 137, 191));
            QByteArray bytes;
            QBuffer buffer(&bytes);
            require(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"), "Pinned thumbnail fixture encode failed");
            // The unchanged attachment bucket allows two uploads per second.
            QThread::msleep(510);
            settle();
            const auto sent = actions.provider->send_attachment(actions.conversation, "pinned fetch queue",
                "queued-photo.png", "image/png", std::string(bytes.constData(), bytes.size()));
            require(sent.ok, ("Pinned thumbnail upload failed: " + sent.error_code).c_str());
            const auto pinned = actions.provider->set_message_pin(actions.conversation, sent.message_id, true);
            require(pinned.ok, ("Pinned thumbnail fixture pin failed: " + pinned.error_code).c_str());
            photos.push_back(QString::fromStdString(sent.message_id));
        }
        actions.refresh(false);
        actions.show_list();
        await([&] {
            if (title->text() != "9 pinned messages") {
                return false;
            }
            return std::all_of(photos.begin(), photos.end(), [&](const auto& id) {
                return !message_index(history, id).data(BubbleMessageModel::ThumbnailRole).template value<QPixmap>().isNull();
            });
        }, "Pinned thumbnail queue stopped after its first eight requests");
        capture(actions.host, "pinned-thumbnail-queue");
        await([&] { return footer->isVisible() && footer->isEnabled(); }, "Queued photo clear footer stayed disabled");
        click(footer);
        page = actions.host->findChild<QDialog*>("clearPinnedMessagesModal");
        require(page && affirmative(page), "Queued photo clear confirmation missing");
        click(affirmative(page));
        await([&] { return !page || !page->isVisible(); }, "Queued photo cleanup did not finish");
        require(actions.provider->message_pins(query).count == 0, "Queued photo pins remained after native clear");
    }
    QFile result(QDir(actions.output).filePath("pinned-messages-result.json"));
    require(result.open(QIODevice::WriteOnly), "Pinned workflow result write failed");
    result.write(QJsonDocument(QJsonObject{{"result", "PASS"}, {"count", 5},
        {"can_manage", metadata.can_manage}, {"unloaded_navigation", true},
        {"pixel_parity", false}}).toJson());
    std::cout << "[ok] actual pinned messages count/cycle/unloaded/search/old/clear-or-hide\n";
}
} // namespace telegram_like::client::app_desktop
