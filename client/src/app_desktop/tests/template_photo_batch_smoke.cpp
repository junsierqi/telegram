#include "app_desktop/tests/template_photo_batch_smoke.h"

#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_template_history.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/design_tokens.h"
#include "backend/chat_backend.h"

#include <QApplication>
#include <QCheckBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStringList>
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

QPushButton* button(QWidget* parent, const char* name) {
    auto* result = parent ? parent->findChild<QPushButton*>(name) : nullptr;
    require(result && result->isVisible() && result->isEnabled(), "Actual photo batch action unavailable");
    return result;
}

void click(QWidget* widget) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual clickable photo control unavailable");
    const auto point = widget->rect().center();
    const auto global = widget->mapToGlobal(point);
    QMouseEvent down(QEvent::MouseButtonPress, point, global,
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &down);
    QMouseEvent up(QEvent::MouseButtonRelease, point, global,
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(widget, &up);
}

QList<QWidget*> photo_previews(QWidget* owner) {
    QList<QWidget*> result;
    for (auto* widget : owner->findChildren<QWidget*>("sendPhotoPreview")) {
        if (widget->isVisible()) {
            result.push_back(widget);
        }
    }
    return result;
}

} // namespace

void verify_template_photo_batch(const TemplatePhotoBatchSmokeActions& actions) {
    const QDir directory(actions.evidence);
    QFile input(directory.filePath("photo-batch-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned photo batch parameters missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("id").toString();
    const auto theme = parameters.value("theme").toString();
    const int scale = parameters.value("scale").toInt();
    require(QStringList{"normal", "retry", "replay", "close", "retired", "nonpremium",
        "capacity", "invalid", "single"}.contains(scenario), "Unknown photo batch scenario");
    require(QStringList{"light", "dark"}.contains(theme) && (scale == 1 || scale == 2),
        "Owned photo batch theme/DPR parameters invalid");
    require(design::is_dark_theme() == (theme == "dark"), "Actual photo batch theme differs");
    require(actions.host && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(scale)),
        "Actual photo batch scale differs");
    QStringList paths;
    for (const auto& path : parameters.value("paths").toArray()) {
        paths.push_back(path.toString());
    }
    require(paths.size() == 2 && !identifier.isEmpty(), "Owned two-photo selection missing");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5,
            "Owned photo batch synchronization signal failed");
    };
    const auto capture = [&](const QString& name, QWidget* widget = nullptr) {
        auto* target = widget ? widget : actions.host;
        require(target && target->grab().save(directory.filePath(name + ".png")),
            "Original full-host photo batch capture failed");
    };
    QPointer<QDialog> page = actions.open_template(identifier, "photo_batch_native");
    require(page && page->isVisible(), "Actual photo template page did not open");
    const auto editor_for = [](QDialog* owner) {
        return owner ? dynamic_cast<NativeBusinessTemplateEditor*>(
            owner->findChild<QWidget*>("businessTemplateEditor")) : nullptr;
    };
    auto* editor = editor_for(page);
    require(editor, "Actual template editor missing");
    auto* field = editor->composer();
    field->setPlainText("Batch **caption**");
    const auto draft = field->richState();
    const auto baseline = actions.service->quick_reply(identifier.toStdString());
    const int baseline_count = baseline.ok ? static_cast<int>(baseline.messages.size()) : 0;
    require(baseline_count == (scenario == "capacity" ? 19 : 0), "Unexpected owned template baseline");
    const auto select_photos = [&]() -> QDialog* {
        auto* attach = button(page, "businessTemplateAttach");
        attach->setProperty("businessTemplatePhotoPaths", paths);
        attach->click();
        qApp->processEvents();
        auto* preview = qobject_cast<QDialog*>(visible_widget("businessTemplatePhotosModal"));
        if (preview) {
            auto* grouping = preview->findChild<QCheckBox*>("sendFilesGroupItems");
            require(grouping && grouping->isEnabled(), "Photo grouping choice missing");
            if (grouping->isChecked()) {
                grouping->click();
                qApp->processEvents();
            }
        }
        return preview;
    };
    if (scenario == "nonpremium") {
        require(!select_photos(), "NonPremium photo batch opened a save preview");
        require(wait_for([&] { return visible_widget("premiumFeatureModal") != nullptr; }),
            "Photo batch Premium gate missing");
        require(field->richState() == draft, "Premium gate consumed the composer");
        capture("photo-batch-nonpremium");
        std::cout << "[ok] photo batch Premium gate without private save\n";
        return;
    }
    if (scenario == "invalid") {
        require(!select_photos() && field->richState() == draft,
            "Invalid second file opened a partial preview or consumed its draft");
        require(!actions.service->quick_reply(identifier.toStdString()).ok,
            "Invalid selection created a hidden template");
        capture("photo-batch-invalid-file");
        std::cout << "[ok] invalid photo selection has no partial private effect\n";
        return;
    }
    QPointer<QDialog> preview = select_photos();
    require(preview && wait_for([&] { return photo_previews(preview).size() == 2; }),
        "Shared independent photo preview missing");
    auto* grouping = preview->findChild<QCheckBox*>("sendFilesGroupItems");
    require(grouping && grouping->isVisible() && !grouping->isChecked() && grouping->isEnabled()
        && !grouping->accessibleDescription().isEmpty(), "Explicit independent photo choice was not retained");
    require(preview->findChildren<QWidget*>("sendAlbumPreview").isEmpty(),
        "Independent photos were presented as a grouped album");
    capture("photo-batch-preview-cancel");
    button(preview, "sendFilesCancel")->click();
    require(wait_for([&] { return !preview || !preview->isVisible(); }) && field->richState() == draft,
        "Canceled photo batch consumed the underlying composer");
    const auto after_cancel = actions.service->quick_reply(identifier.toStdString());
    require(after_cancel.ok == baseline.ok && (!baseline.ok
        || (after_cancel.revision == baseline.revision && after_cancel.messages.size() == baseline.messages.size())),
        "Canceled preview changed durable state");
    preview = select_photos();
    require(preview && wait_for([&] { return photo_previews(preview).size() == 2; }),
        "Shared preview did not reopen");
    int expected_count = 2;
    if (scenario == "single") {
        const auto tiles = photo_previews(preview);
        auto* remove = tiles.front()->findChild<QToolButton*>("sendPhotoRemove");
        require(remove, "Shared per-photo remove control missing");
        remove->click();
        require(wait_for([&] { return photo_previews(preview).size() == 1; }),
            "Removing one photo did not retain the other");
        expected_count = 1;
    }
    const auto tiles = photo_previews(preview);
    auto* scroll = preview->findChild<QScrollArea*>("sendFilesScrollArea");
    require(scroll && !tiles.isEmpty(), "Shared preview scroll missing");
    scroll->ensureWidgetVisible(tiles.front());
    click(tiles.front());
    require(wait_for([&] { return visible_widget("photoEditorModal") != nullptr; }),
        "Actual shared photo editor did not open");
    QPointer<QWidget> crop_page = visible_widget("photoEditorModal");
    auto* photo_editor = crop_page->findChild<NativePhotoEditor*>();
    require(photo_editor && !photo_editor->editedImage().isNull(), "Shared photo editor has no real image");
    const auto before_edit = photo_editor->editedImage().size();
    click(photo_editor->findChild<QWidget*>("photoEditorRotate"));
    require(wait_for([&] { return photo_editor->editedImage().size() == before_edit.transposed(); }),
        "Actual photo rotation did not change encoded dimensions");
    const auto edited_image = photo_editor->editedImage().convertToFormat(QImage::Format_RGBA8888);
    capture("photo-batch-edit");
    click(photo_editor->findChild<QWidget*>("photoEditorApply"));
    require(wait_for([&] { return !crop_page || !crop_page->isVisible(); }),
        "Shared photo edit did not return to the preview");
    require(wait_for([&] { return photo_previews(preview).size() == expected_count; }),
        "Applying photo edit lost a selected image");
    capture("photo-batch-preview");
    auto* save = button(preview, "sendFilesSend");
    auto* caption = preview->findChild<NativeTaggedTextEdit*>();
    require(caption, "Actual caption editor missing");
    const auto saved_caption = caption->richState();
    save->click();
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("photo-batch-committed")); }),
            "Actual photo batch did not reach its held committed response");
        if (scenario == "retired") {
            actions.retire_context();
        }
        preview->reject();
        page->reject();
        signal("photo-batch-release");
        require(wait_for([&] { return QFile::exists(directory.filePath("photo-batch-returned")); }),
            "Held photo batch reply was not released");
        const auto committed = actions.service->quick_reply(identifier.toStdString());
        require(committed.ok && committed.messages.size() == 2 && committed.revision == 2,
            "Closing the preview lost its actual committed result");
        page = actions.open_template(identifier, "photo_batch_native");
        editor = editor_for(page);
        require(editor, "Fresh page after closed batch did not open");
        editor->composer()->setPlainText("Kept newer draft");
        require(wait_for([&] { return editor->history()->messages().size() == 2; }),
            "Fresh page lost the committed photo batch");
        for (const auto& row : committed.messages) {
            const auto id = QString::fromStdString(row.id);
            QWidget* bubble = nullptr;
            for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
                if (candidate->property("templateMessageId").toString() == id) {
                    bubble = candidate;
                    break;
                }
            }
            require(bubble, "Fresh page photo bubble missing");
            editor->history()->ensureWidgetVisible(bubble);
            require(wait_for([&] { return bubble->property("templatePhotoState").toString() == "ready"
                && !editor->history()->media_frame(id).isNull(); }),
                "Fresh page private photo did not finish decoding");
        }
        require(editor->composer()->text() == "Kept newer draft"
            && !visible_widget("businessTemplatePhotosModal"),
            "Old photo completion reopened its preview or changed the newer composer");
        capture("photo-batch-closed");
        std::cout << "[ok] photo batch committed result survives closed/retired owner\n";
        return;
    }
    if (scenario == "retry" || scenario == "replay" || scenario == "capacity") {
        require(wait_for([&] { return preview && preview->isVisible() && save->isEnabled(); }),
            "Photo batch save failure did not retain retry");
        const auto failed = actions.service->quick_reply(identifier.toStdString());
        if (scenario == "replay") {
            require(failed.ok && failed.revision == 2 && failed.messages.size() == 2
                && !caption->isEnabled() && caption->richState() == saved_caption,
                "Unknown batch ACK did not retain committed state and locked caption");
            for (auto* control : preview->findChildren<QToolButton*>("sendPhotoRemove")) {
                require(!control->isEnabled(), "Unknown ACK allowed photo mutation");
            }
        } else {
            require(failed.ok == baseline.ok && (!baseline.ok || failed.revision == baseline.revision)
                && caption->isEnabled(), "Definite failed batch partially changed the template");
        }
        capture("photo-batch-save-error");
        if (scenario == "capacity") {
            require(failed.messages.size() == 19 && field->richState() == draft,
                "Capacity failure consumed the composer or partially saved a photo");
            std::cout << "[ok] native photo batch capacity denial is atomic\n";
            return;
        }
        save->click();
    }
    require(wait_for([&] {
        return (!preview || !preview->isVisible()) && editor->history()->messages().size() == expected_count;
    }), "Actual photo batch save did not acknowledge all images");
    require(field->text().isEmpty(), "Successful photo batch did not consume its original draft");
    const auto saved = actions.service->quick_reply(identifier.toStdString());
    require(saved.ok && saved.revision == 2 && saved.messages.size() == expected_count,
        "Actual canonical photo batch has wrong count or revision");
    for (int index = 0; index < expected_count; ++index) {
        const auto& row = saved.messages[index];
        require(row.photo && !row.gif && !row.file && !row.voice && !row.video_note && !row.sticker,
            "Canonical photo was promoted to another media kind");
        const auto fetched = actions.service->fetch_attachment(row.photo->attachment_id);
        const auto bytes = QByteArray::fromStdString(fetched.content);
        const auto image = QImage::fromData(bytes, "PNG");
        require(fetched.ok && image.size() == QSize(row.photo->width, row.photo->height)
            && bytes.size() == row.photo->size_bytes
            && QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()
                == QByteArray::fromStdString(row.photo->sha256), "Actual photo bytes/metadata/hash differ");
        if (index == 0) {
            require(image.convertToFormat(QImage::Format_RGBA8888) == edited_image,
                "Saved private photo lost the actual editor output");
        }
        require(row.text == (index + 1 == expected_count ? "Batch caption" : ""),
            "Shared caption was attached to the wrong photo");
    }
    page->reject();
    page = actions.open_template(identifier, "photo_batch_native");
    editor = editor_for(page);
    require(editor && editor->history()->messages().size() == expected_count,
        "Reopened actual photo template lost its images");
    const auto bubble_for = [&](const QString& id) -> QWidget* {
        for (auto* widget : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
            if (widget->property("templateMessageId").toString() == id) {
                return widget;
            }
        }
        return nullptr;
    };
    for (const auto& row : saved.messages) {
        const auto id = QString::fromStdString(row.id);
        auto* bubble = bubble_for(id);
        require(bubble, "Actual photo history bubble missing");
        editor->history()->ensureWidgetVisible(bubble);
        require(wait_for([&] { return bubble->property("templatePhotoState").toString() == "ready"
            && !editor->history()->media_frame(id).isNull(); }),
            "Actual private photo did not decode in shared template history");
    }
    capture("photo-batch-history");
    auto* first_bubble = bubble_for(QString::fromStdString(saved.messages.front().id));
    editor->history()->ensureWidgetVisible(first_bubble);
    click(first_bubble);
    require(wait_for([&] { return visible_widget("templatePhotoViewer") != nullptr; }),
        "Actual existing private photo viewer did not open");
    QPointer<QWidget> viewer = visible_widget("templatePhotoViewer");
    require(wait_for([&] { const auto current = actions.viewer_state();
        return current.count == expected_count
            && current.message_id == QString::fromStdString(saved.messages.front().id)
            && current.image.size() == QSize(saved.messages.front().photo->width, saved.messages.front().photo->height);
    }), "Existing photo viewer did not load its actual private source");
    capture("photo-batch-viewer-first", viewer);
    if (expected_count > 1) {
        QKeyEvent next(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
        QApplication::sendEvent(viewer, &next);
        require(wait_for([&] { const auto current = actions.viewer_state();
            return current.message_id == QString::fromStdString(saved.messages[1].id)
                && current.image.size() == QSize(saved.messages[1].photo->width, saved.messages[1].photo->height);
        }), "Existing private viewer navigation lost ordered batch membership");
        capture("photo-batch-viewer-second", viewer);
    }
    viewer->close();
    QJsonArray ids;
    for (const auto& row : saved.messages) {
        ids.push_back(QString::fromStdString(row.photo->attachment_id));
    }
    QFile proof(directory.filePath("photo-batch-native-proof.json"));
    const auto document = QJsonDocument(QJsonObject{
        {"case", scenario}, {"count", expected_count}, {"revision", saved.revision},
        {"photo_ids", ids}, {"theme", theme}, {"scale", scale},
        {"actual_edit_bytes_verified", true}, {"actual_private_history_decode", true},
        {"actual_shared_viewer", true}, {"cancel_preserved_draft", true},
    }).toJson();
    require(proof.open(QIODevice::WriteOnly) && proof.write(document) == document.size(),
        "Actual native photo batch proof could not be written");
    std::cout << "[ok] actual independent template photos preview/edit/save/reopen/decode/viewer "
        << expected_count << '\n';
}

} // namespace telegram_like::client::app_desktop
