#include "app_desktop/tests/template_photo_album_smoke.h"

#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_template_history.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/design_tokens.h"
#include "app_desktop/native_photo_group.h"
#include "backend/chat_backend.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& ready, int limit = 8000) {
    QElapsedTimer timer;
    timer.start();
    while (!ready() && timer.elapsed() < limit) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return ready();
}

QWidget* visible_widget(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
            return widget;
        }
    }
    return nullptr;
}

void mouse(QWidget* widget, QEvent::Type type, QPoint point, Qt::MouseButton button) {
    QMouseEvent event(type, point, widget->mapToGlobal(point), button,
        type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &event);
}

void click(QWidget* widget, QPoint point) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual album control unavailable");
    mouse(widget, QEvent::MouseButtonPress, point, Qt::LeftButton);
    mouse(widget, QEvent::MouseButtonRelease, point, Qt::LeftButton);
}

QPushButton* button(QWidget* owner, const char* name) {
    auto* result = owner ? owner->findChild<QPushButton*>(name) : nullptr;
    require(result && result->isVisible() && result->isEnabled(), "Actual album button unavailable");
    return result;
}

} // namespace

void verify_template_photo_album(const TemplatePhotoAlbumSmokeActions& actions) {
    require(native_photo_group_caption({"", "Caption"}) == 1
        && native_photo_group_caption({"First", "Second"}) == -1
        && native_photo_group_caption({"", ""}) == -1, "Pinned unique group caption rule differs");
    const auto& base = actions.templates;
    const QDir directory(base.evidence);
    QFile input(directory.filePath("photo-album-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned album input missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("id").toString();
    int count = parameters.value("count").toInt();
    require(count >= 2 && count <= 20, "Owned album count invalid");
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(base.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual album theme or scale differs");
    const auto capture = [&](const QString& name, QWidget* widget = nullptr) {
        require((widget ? widget : base.host)->grab().save(directory.filePath(name + ".png")),
            "Original full-window album capture failed");
    };
    const auto signal = [&](const char* name) {
        QFile file(directory.filePath(QLatin1String(name)));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Album barrier failed");
    };
    if (scenario.startsWith("receiver")) {
        actions.open_peer();
        auto* history = actions.history;
        require(history && history->isVisible(), "Actual recipient history missing");
        QStringList expected;
        for (const auto& value : parameters.value("message_ids").toArray()) {
            expected.push_back(value.toString());
        }
        require(expected.size() == count, "Owned recipient identities missing");
        const auto row_for = [&](const QString& id) {
            for (int row = 0; row < history->model()->rowCount(); ++row) {
                const auto index = history->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString() == id) {
                    return index;
                }
                for (const auto& value : index.data(BubbleMessageModel::PhotoGroupRole).toList()) {
                    if (value.toMap().value("id").toString() == id) {
                        return index;
                    }
                }
            }
            return QModelIndex();
        };
        QSet<int> grouped_rows;
        for (const auto& id : expected) {
            require(wait_for([&] {
                const auto row = row_for(id);
                if (!row.isValid()) {
                    return false;
                }
                const auto members = row.data(BubbleMessageModel::PhotoGroupRole).toList();
                if (members.isEmpty()) {
                    return !row.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().isNull();
                }
                for (const auto& value : members) {
                    if (value.toMap().value("id").toString() == id) {
                        return !value.toMap().value("frame").value<QPixmap>().isNull();
                    }
                }
                return false;
            }), "Actual recipient album member did not decode");
            const auto members = row_for(id).data(BubbleMessageModel::PhotoGroupRole).toList();
            if (!members.isEmpty()) {
                require(members.size() >= 2 && members.size() <= 10, "Recipient group size is invalid");
                grouped_rows.insert(row_for(id).row());
            }
            require(history->focusMessage(id) && history->selectMessage(id), "Album member focus/selection failed");
        }
        require(grouped_rows.size() == count / 10 + (count % 10 >= 2 ? 1 : 0),
            "Recipient native group count differs from the prepared split");
        require(history->selectedMessageIds() == expected, "Recipient selection lost original member identities");
        capture("photo-album-recipient-selection");
        history->clearMessageSelection(false);
        require(wait_for([&] { return !visible_widget("scheduledSelectionHeader"); }),
            "Recipient selection header did not settle");
        history->scrollToBottom();
        qApp->processEvents();
        capture("photo-album-recipient-history-last");
        const auto row = row_for(expected[1]);
        history->scrollTo(row);
        qApp->processEvents();
        auto* delegate = dynamic_cast<BubbleDelegate*>(history->itemDelegate());
        require(delegate, "Actual recipient delegate missing");
        QStyleOptionViewItem option;
        option.rect = history->visualRect(row);
        QVector<QSize> sizes;
        int member_index = -1;
        const auto members = row.data(BubbleMessageModel::PhotoGroupRole).toList();
        for (int index = 0; index < members.size(); ++index) {
            const auto member = members[index].toMap();
            sizes.push_back(member.value("size").toSize());
            if (member.value("id").toString() == expected[1]) {
                member_index = index;
            }
        }
        require(member_index >= 0, "Recipient photos were displayed as independent rows");
        const auto bounds = delegate->photoRect(option, row);
        const auto layout = native_photo_group_layout(sizes, bounds.width());
        require(layout.tiles.size() == members.size(), "Recipient group geometry lost members");
        capture("photo-album-recipient-history");
        click(history->viewport(), layout.tiles[member_index].translated(bounds.topLeft()).center());
        require(wait_for([&] { return base.viewer_state().message_id == expected[1]
            && !base.viewer_state().image.isNull(); }), "Recipient tile opened the wrong photo");
        auto* viewer = actions.viewer_window();
        require(viewer && viewer->isVisible(), "Actual recipient viewer window missing");
        capture("photo-album-recipient-viewer", viewer);
        viewer->close();
        if (parameters.value("member_delete").toBool()) {
            history->clearMessageSelection(false);
            require(history->selectMessage(expected.front()), "Original group member could not be selected for deletion");
            actions.delete_selected();
            require(wait_for([&] { return visible_widget("deleteMessageModal"); }), "Native member Delete confirmation missing");
            auto* confirmation = qobject_cast<QDialog*>(visible_widget("deleteMessageModal"));
            require(confirmation, "Shared native Delete confirmation missing");
            if (auto* everyone = confirmation->findChild<QCheckBox*>("deleteForEveryone")) {
                everyone->setChecked(false);
            }
            capture("photo-album-recipient-delete-confirmation");
            QPushButton* submit = nullptr;
            for (auto* candidate : confirmation->findChildren<QPushButton*>("nativeMessageButton")) {
                if (candidate->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                    submit = candidate;
                    break;
                }
            }
            require(submit && submit->isVisible() && submit->isEnabled(), "Actual native Delete action missing");
            submit->click();
            require(wait_for([&] { return !visible_widget("deleteMessageModal") && !row_for(expected.front()).isValid(); }),
                "Actual member deletion retained the hidden album cell");
            for (const auto& id : expected.mid(1)) {
                require(row_for(id).isValid(), "Member deletion removed another photo");
            }
            require(wait_for([&] {
                return history->selectedMessageIds().isEmpty() && !visible_widget("scheduledSelectionHeader");
            }), "Member Delete selection/header did not settle");
            capture("photo-album-recipient-delete");
            QFile proof(directory.filePath("photo-album-recipient-delete.json"));
            const auto document = QJsonDocument(QJsonObject{{"message_id", expected.front()},
                {"remaining", expected.size() - 1}, {"actual_native_confirmation", true}}).toJson();
            require(proof.open(QIODevice::WriteOnly) && proof.write(document) == document.size(), "Member Delete proof write failed");
        }
        std::cout << "[ok] actual recipient grouped rows/decodes/member focus/selection/tile viewer\n";
        return;
    }
    QPointer<QDialog> page = base.open_template(identifier, "photo_album_native");
    require(page && page->isVisible(), "Actual album template page missing");
    const auto editor_for = [](QDialog* owner) {
        return owner ? dynamic_cast<NativeBusinessTemplateEditor*>(owner->findChild<QWidget*>("businessTemplateEditor")) : nullptr;
    };
    auto* editor = editor_for(page);
    require(editor, "Actual album editor missing");
    auto* field = editor->composer();
    field->setPlainText("Album **caption**");
    const auto draft = field->richState();
    QStringList paths;
    for (const auto& value : parameters.value("paths").toArray()) {
        paths.push_back(value.toString());
    }
    auto* attach = button(page, "businessTemplateAttach");
    const auto select_photos = [&]() -> QDialog* {
        attach->setProperty("businessTemplatePhotoPaths", paths);
        attach->click();
        qApp->processEvents();
        return qobject_cast<QDialog*>(visible_widget("businessTemplatePhotosModal"));
    };
    if (scenario == "nonpremium" || scenario == "invalid") {
        require(!select_photos() && field->richState() == draft, "Rejected album changed the draft");
        if (scenario == "nonpremium") {
            require(wait_for([&] { return visible_widget("premiumFeatureModal"); }), "Album Premium gate missing");
        }
        capture("photo-album-rejected");
        return;
    }
    QPointer<QDialog> preview = select_photos();
    require(preview, "Actual grouped preview did not open");
    auto* grouping = preview->findChild<QCheckBox*>("sendFilesGroupItems");
    require(grouping && grouping->isChecked() && grouping->isEnabled(), "Default album grouping unavailable");
    const int groups = count / 10 + (count % 10 >= 2 ? 1 : 0);
    require(preview->findChildren<QWidget*>("sendAlbumPreview").size() == groups, "Preview group splitting differs");
    capture("photo-album-preview");
    if (scenario == "normal") {
        grouping->click();
        require(preview->findChildren<QWidget*>("sendAlbumPreview").isEmpty(), "Explicit independent preview failed");
        capture("photo-album-independent-choice");
        button(preview, "sendFilesCancel")->click();
        require(field->richState() == draft, "Cancel consumed the template draft");
        preview = select_photos();
        grouping = preview->findChild<QCheckBox*>("sendFilesGroupItems");
    }
    if (scenario == "remove") {
        auto* remove = preview->findChild<QToolButton*>("sendPhotoRemove");
        require(remove, "Actual album member removal missing");
        remove->click();
        --count;
    }
    QImage edited_image;
    if (scenario == "edit" || scenario == "reorder") {
        QPointer<QWidget> album = preview->findChild<QWidget*>("sendAlbumPreview");
        require(album, "Editable grouped preview missing");
        const auto tiles = actions.preview_tiles(album);
        require(tiles.size() >= 2, "Actual preview tile geometry missing");
        auto* scroll = preview->findChild<QScrollArea*>("sendFilesScrollArea");
        require(scroll, "Actual preview scroll missing");
        scroll->ensureWidgetVisible(album);
        if (scenario == "edit") {
            click(album, tiles.front().center());
            require(wait_for([&] { return visible_widget("photoEditorModal"); }), "Grouped tile did not open real editor");
            auto* crop_page = visible_widget("photoEditorModal");
            auto* photo_editor = crop_page->findChild<NativePhotoEditor*>();
            require(photo_editor && !photo_editor->editedImage().isNull(), "Grouped editor has no source image");
            const auto size = photo_editor->editedImage().size();
            auto* rotate = photo_editor->findChild<QWidget*>("photoEditorRotate");
            click(rotate, rotate->rect().center());
            require(photo_editor->editedImage().size() == size.transposed(), "Grouped editor rotation failed");
            edited_image = photo_editor->editedImage().convertToFormat(QImage::Format_RGBA8888);
            auto* apply = photo_editor->findChild<QWidget*>("photoEditorApply");
            click(apply, apply->rect().center());
        } else {
            mouse(album, QEvent::MouseButtonPress, tiles[0].center(), Qt::LeftButton);
            QElapsedTimer timer;
            timer.start();
            require(wait_for([&] { return timer.elapsed() > QApplication::startDragTime() + 20; }), "Drag hold failed");
            const auto target = tiles[1].center() + QPoint(8, 0);
            mouse(album, QEvent::MouseMove, target, Qt::NoButton);
            mouse(album, QEvent::MouseButtonRelease, target, Qt::LeftButton);
            require(wait_for([&] { return !album || !album->isEnabled() || !album->findChild<QWidget*>("sendAlbumDragSurface")->isVisible(); }),
                "Actual group reorder did not settle");
            qApp->processEvents();
        }
        capture("photo-album-modified");
    }
    auto* save = button(preview, "sendFilesSend");
    save->click();
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("photo-album-committed")); }), "Album commit barrier missing");
        if (scenario == "retired") {
            base.retire_context();
        }
        preview->reject();
        page->reject();
        signal("photo-album-release");
        require(wait_for([&] { return QFile::exists(directory.filePath("photo-album-returned")); }), "Album release missing");
    } else if (scenario == "retry" || scenario == "replay" || scenario == "capacity" || scenario == "old") {
        require(wait_for([&] { return preview && preview->isVisible() && save->isEnabled(); }), "Album failure lost preview");
        require(grouping->isEnabled() == (scenario != "replay"), "Uncertain album retry changed route ownership");
        if (scenario == "replay") {
            for (auto* album : preview->findChildren<QWidget*>("sendAlbumPreview")) {
                require(!album->isEnabled(), "Unknown-result retry still allows album editing or reordering");
            }
        }
        capture("photo-album-retry");
        if (scenario == "capacity") {
            require(field->richState() == draft, "Capacity error consumed draft");
            return;
        }
        if (scenario == "old") {
            grouping->click();
            require(wait_for([&] { return !grouping->isChecked()
                && preview->findChildren<QWidget*>("sendAlbumPreview").isEmpty(); }),
                "Explicit independent choice retained grouped preview");
        }
        save->click();
        require(wait_for([&] { return !preview || !preview->isVisible(); }), "Album retry did not settle");
    } else {
        require(wait_for([&] { return !preview || !preview->isVisible(); }), "Actual album save failed");
    }
    const auto saved = base.service->quick_reply(identifier.toStdString());
    require(saved.ok && saved.messages.size() == std::size_t(count) && saved.revision == 2, "Actual album state differs");
    const auto caption_index = scenario == "old" ? count - 1 : ((count - 1) / 10) * 10;
    int captions = 0;
    for (int index = 0; index < count; ++index) {
        const auto& message = saved.messages[index];
        require(message.photo.has_value(), "Actual saved album member is not a photo");
        const bool singleton = count % 10 == 1 && index + 1 == count;
        require(message.grouped_id.empty() == (scenario == "old" || count == 1 || singleton), "Saved grouping differs");
        if (!message.text.empty()) {
            ++captions;
            require(message.text == "Album caption", "Album caption changed");
            if (scenario != "reorder") {
                require(index == caption_index, "Common caption is not on the pinned last-group first member");
            }
        }
    }
    require(captions == 1, "Album caption was lost or duplicated");
    if (!edited_image.isNull()) {
        const auto fetched = base.service->fetch_attachment(saved.messages.front().photo->attachment_id);
        require(fetched.ok && QImage::fromData(QByteArray::fromStdString(fetched.content))
            .convertToFormat(QImage::Format_RGBA8888) == edited_image, "Grouped save changed actual edited pixels");
    }
    if (page) {
        page->reject();
    }
    page = base.open_template(identifier, "photo_album_native");
    editor = editor_for(page);
    require(editor, "Actual saved album did not reopen");
    auto* history = editor->history();
    require(wait_for([&] { return history->messages().size() == count; }), "Reopened album lost members");
    const auto bubble_for = [&](const QString& id) -> QWidget* {
        for (auto* bubble : history->findChildren<QWidget*>("templateMessageBubble")) {
            if (bubble->property("templateMessageId").toString() == id) {
                return bubble;
            }
        }
        return nullptr;
    };
    for (int index = 0; index < count; ++index) {
        const auto& member = saved.messages[index];
        const auto leader_index = member.grouped_id.empty() ? index : (index / 10) * 10;
        auto* leader = bubble_for(QString::fromStdString(saved.messages[leader_index].id));
        require(leader && leader->isVisible(), "Private album leader missing");
        history->ensureWidgetVisible(leader);
        const auto id = QString::fromStdString(member.id);
        require(wait_for([&] { return !history->media_frame(id).isNull(); }), "Private album member did not decode");
        require(history->setMessageSelected(id, true), "Private member selection failed");
    }
    require(history->selectedMessageIds().size() == count, "Private selection lost group members");
    history->clearSelection();
    history->verticalScrollBar()->setValue(history->verticalScrollBar()->maximum());
    qApp->processEvents();
    capture("photo-album-private-history-last");
    auto* first = bubble_for(QString::fromStdString(saved.messages.front().id));
    history->ensureWidgetVisible(first);
    qApp->processEvents();
    capture("photo-album-private-history");
    const auto tiles = first->property("templatePhotoGroupTiles").value<QVector<QRect>>();
    if (count >= 2 && scenario != "old") {
        require(tiles.size() == std::min(count, 10), "Private grouped history split into independent rows");
        click(first, tiles[1].center());
        const auto wanted = QString::fromStdString(saved.messages[1].id);
        require(wait_for([&] { return base.viewer_state().message_id == wanted && !base.viewer_state().image.isNull(); }),
            "Private group tile opened the wrong member");
        auto* viewer = actions.viewer_window();
        require(viewer && viewer->isVisible(), "Actual private viewer window missing");
        capture("photo-album-private-viewer", viewer);
    }
    QJsonArray ids;
    for (const auto& member : saved.messages) {
        ids.push_back(QString::fromStdString(member.photo->id));
    }
    QFile proof(directory.filePath("photo-album-native-proof.json"));
    const auto document = QJsonDocument(QJsonObject{{"case", scenario}, {"count", count},
        {"photo_ids", ids}, {"actual_private_group_decode", true}, {"actual_member_selection", true}}).toJson();
    require(proof.open(QIODevice::WriteOnly) && proof.write(document) == document.size(), "Album proof write failed");
    std::cout << "[ok] actual photo album preview/save/retry/reopen/group/member/viewer " << count << '\n';
}

} // namespace telegram_like::client::app_desktop
