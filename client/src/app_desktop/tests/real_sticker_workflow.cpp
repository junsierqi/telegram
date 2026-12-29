#include "app_desktop/tests/real_sticker_workflow.h"

#include "app_desktop/desktop_chat_export.h"
#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_template_history.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/emoji/native_sticker_panel.h"
#include "app_desktop/media/native_photo_preparation.h"
#include "app_desktop/media/native_photo_content.h"
#include "app_desktop/media/native_attachment_content.h"
#include "backend/chat_backend.h"
#include <QAbstractAnimation>
#include <QAction>
#include <QApplication>
#include <QCryptographicHash>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMessageAuthenticationCode>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QStyleOptionViewItem>
#include <QTabBar>
#include <QThread>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>
#include <iostream>
#include <iterator>
#include <memory>
#include <set>
#include <stdexcept>

namespace telegram_like::client::app_desktop {
namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool wait_for(const std::function<bool()>& condition) {
    QElapsedTimer elapsed;
    elapsed.start();
    while (!condition() && elapsed.elapsed() < 8000) {
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
    return condition();
}

std::vector<media::StickerItem> template_sticker_sources(
        const std::shared_ptr<backend::ChatBackend>& service, const std::string& actor) {
    std::vector<media::StickerItem> sources;
    for (const auto& query : {"Desktop sticker library", "Desktop animated stickers"}) {
        const auto page = service->sticker_catalog_query({actor, query, {}, {}, 1});
        require(page.state == media::StickerCatalogState::Ready, "the template sticker catalogue is unavailable");
        for (const auto& group : page.groups) {
            sources.insert(sources.end(), group.items.begin(), group.items.end());
        }
    }
    require(sources.size() == 3, "the template fixture needs WebP, TGS and WebM sources");
    std::sort(sources.begin(), sources.end(), [](const auto& left, const auto& right) {
        return int(left.document.sticker->format) < int(right.document.sticker->format);
    });
    require(sources[0].document.sticker->format == media::StickerFormat::Webp
        && sources[1].document.sticker->format == media::StickerFormat::Tgs
        && sources[2].document.sticker->format == media::StickerFormat::Webm,
        "the template fixture formats are incomplete");
    return sources;
}

bool template_selector_ready(NativeEmojiPanel* selector) {
    if (!selector || !selector->isVisible()) {
        return false;
    }
    for (const auto* name : {"emojiPanelReveal", "emojiPanelOpacity"}) {
        const auto* animation = selector->findChild<QAbstractAnimation*>(QLatin1String(name));
        if (animation && animation->state() != QAbstractAnimation::Stopped) {
            return false;
        }
    }
    return true;
}

std::pair<NativeEmojiPanel*, QPushButton*> template_sticker_choice(QDialog* page, const media::StickerItem& item,
        bool favorites_only = false) {
    page->findChild<QPushButton*>("businessTemplateEmoji")->click();
    auto* selector = page->findChild<NativeEmojiPanel*>("businessTemplateEmojiPanel");
    require(selector, "the template sticker selector did not open");
    selector->setHoverEnabled(false);
    selector->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(1);
    auto* search = selector->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
    require(search, "the template sticker selector has no catalogue search");
    search->setPlainText(favorites_only ? QString() : item.document.sticker->format == media::StickerFormat::Webp
        ? "Desktop sticker library" : "Desktop animated stickers");
    QPointer<QPushButton> cell;
    require(wait_for([&] {
        if (!template_selector_ready(selector)) {
            return false;
        }
        for (auto* candidate : selector->findChildren<QPushButton*>("stickerCatalogItem")) {
            if (candidate->isVisible() && candidate->property("stickerId").toString().toStdString() == item.id
                && (!favorites_only || candidate->property("stickerGroup").toInt() == int(media::StickerGroupKind::Favorites))
                && candidate->property("stickerLoaded").toBool()) {
                cell = candidate;
                return true;
            }
        }
        return false;
    }), "the real template sticker did not load its canonical bytes");
    return {selector, cell.data()};
}

QModelIndex visible_message_index(const std::string& message, QPointer<BubbleListView>& timeline) {
    for (auto* widget : QApplication::allWidgets()) {
        auto* view = qobject_cast<BubbleListView*>(widget);
        if (!view || !view->isVisible()) {
            continue;
        }
        const auto matches = view->model()->match(view->model()->index(0, 0),
            BubbleMessageModel::MessageIdRole, QString::fromStdString(message), 1, Qt::MatchExactly);
        if (!matches.empty()) {
            timeline = view;
            view->scrollTo(matches.front());
            return matches.front();
        }
    }
    return {};
}

media::GifItem template_gif_source(const std::shared_ptr<backend::ChatBackend>& service,
                                   const std::string& actor) {
    const auto page = service->gif_catalog_query({actor, "desktop-library-animation", {}, 1});
    require(page.state == media::GifState::Ready, "the template GIF catalogue is unavailable");
    const auto item = std::find_if(page.items.begin(), page.items.end(), [](const auto& candidate) {
        return media::valid_gif_item(candidate) && candidate.mime_type == "video/mp4";
    });
    require(item != page.items.end(), "the actual animated GIFV source is missing");
    return *item;
}

std::pair<NativeEmojiPanel*, QPushButton*> template_gif_choice(QDialog* page, const media::GifItem& item,
        const QString& query = "desktop-library-animation") {
    page->findChild<QPushButton*>("businessTemplateEmoji")->click();
    auto* selector = page->findChild<NativeEmojiPanel*>("businessTemplateEmojiPanel");
    require(selector, "the template GIF selector did not open");
    selector->setHoverEnabled(false);
    selector->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(2);
    auto* search = selector->findChild<NativeTaggedTextEdit*>("gifPanelSearch");
    require(search, "the template GIF selector has no search");
    search->setPlainText(query);
    QPointer<QPushButton> cell;
    require(wait_for([&] {
        if (!template_selector_ready(selector)) {
            return false;
        }
        for (auto* candidate : selector->findChildren<QPushButton*>("gifCatalogItem")) {
            if (candidate->isVisible() && candidate->property("gifId").toString().toStdString() == item.id
                && candidate->property("gifFrameNumber").toInt() >= (item.mime_type == "image/gif" ? 1 : 2)) {
                cell = candidate;
                return true;
            }
        }
        return false;
    }), "the template GIF selector did not decode and animate the real source");
    return {selector, cell.data()};
}

bool choose_template_path(QWidget* owner, const QString& path, const QString& filter,
                          const std::function<void()>& trigger, bool accept_dialog = true) {
    const bool native_dialogs_disabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_dialog_policy = qScopeGuard([&] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, native_dialogs_disabled);
    });
    bool handled = false;
    QTimer picker;
    picker.setInterval(10);
    QObject::connect(&picker, &QTimer::timeout, owner, [&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (auto* dialog = qobject_cast<QFileDialog*>(widget); dialog && dialog->isVisible()) {
                picker.stop();
                handled = true;
                if (!filter.isEmpty()) {
                    dialog->selectNameFilter(filter);
                }
                dialog->selectFile(path);
                QMetaObject::invokeMethod(dialog, accept_dialog ? "accept" : "reject", Qt::QueuedConnection);
                return;
            }
        }
    });
    picker.start();
    trigger();
    const bool selected = handled || wait_for([&] { return handled; });
    picker.stop();
    return selected;
}

QDialog* open_template_attachment(QDialog* page, QPushButton* attach, const QString& path,
                                  const QString& filter, const QString& object_name) {
    require(choose_template_path(page, path, filter, [attach] { attach->click(); }),
        "the actual template attachment file picker was not exercised");
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == object_name && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    throw std::runtime_error("the actual template attachment preview did not open");
}

media::PhotoItem append_template_photo(QDialog* page, NativeBusinessTemplateEditor* editor,
        const std::shared_ptr<backend::ChatBackend>& service, const QString& output, const QString& prefix,
        const QString& caption, const QColor& color = QColor("#29a39a")) {
    const auto original_draft = editor->composer()->richState();
    NativeRichTextState photo_caption;
    photo_caption.text = caption;
    if (!caption.isEmpty()) {
        photo_caption.spans = {{0, 5, "**"}};
    }
    editor->composer()->setRichState(photo_caption);
    const auto path = QDir(output).filePath(prefix + "-source.png");
    QImage original(960, 540, QImage::Format_RGB32);
    original.fill(color);
    require(original.save(path, "PNG"), "the native template photo fixture could not be written");
    auto* attach = page->findChild<QPushButton*>("businessTemplateAttach");
    require(attach && attach->isVisible() && attach->isEnabled(), "the photo attachment control is unavailable");
    const bool native_dialogs_disabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_dialog_policy = qScopeGuard([&] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, native_dialogs_disabled);
    });
    const auto open_photo = [&] {
        return open_template_attachment(page, attach, path, {}, "businessTemplatePhotoModal");
    };
    const auto before = editor->history()->messages().size();
    auto* preview = open_photo();
    preview->reject();
    require(editor->history()->messages().size() == before && editor->composer()->richState() == photo_caption,
        "cancelling the photo preview changed the template or caption draft");
    preview = open_photo();
    for (const auto* name : {"sendFilesAdd", "sendFilesAsDocuments", "sendFilesGroupItems", "sendFilesTitleMenuButton"}) {
        auto* control = preview->findChild<QWidget*>(name);
        require(control && !control->isVisible(), "the single photo preview exposed unsupported file actions");
    }
    // The source changes after preparation; preview/edit/upload must use its immutable snapshot.
    QImage replacement(19, 17, QImage::Format_RGB32);
    replacement.fill(Qt::red);
    require(replacement.save(path, "PNG"), "the immutable photo source counterexample could not be written");
    auto* photo_preview = preview->findChild<QWidget*>("sendPhotoPreview");
    require(photo_preview, "the actual photo preview is missing");
    const auto point = QPointF(photo_preview->rect().center());
    const auto global = QPointF(photo_preview->mapToGlobal(point.toPoint()));
    QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(photo_preview, &press);
    QApplication::sendEvent(photo_preview, &release);
    QPointer<QDialog> photo_editor;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "photoEditorModal" && widget->isVisible()) {
                photo_editor = qobject_cast<QDialog*>(widget);
                return bool(photo_editor);
            }
        }
        return false;
    }), "the shared photo editor did not open from the template preview");
    auto* editing = photo_editor->findChild<NativePhotoEditor*>();
    require(editing, "the shared native photo editor is missing");
    editing->rotateCounterclockwise();
    const auto expected = editing->editedImage();
    require(expected.size() == QSize(540, 960), "the photo editor reread the changed source or lost rotation");
    photo_editor->findChild<QPushButton*>("photoEditorApply")->click();
    require(preview->grab().save(QDir(output).filePath(prefix + "-preview.png")), "photo preview capture failed");
    preview->findChild<QPushButton*>("sendFilesSend")->click();
    if (prefix == "quick-reply-photo") {
        auto* retry = preview->findChild<QPushButton*>("sendFilesSend");
        require(wait_for([&] { return retry->isEnabled() && retry->text() == "Retry"; }),
            "the actual mismatched photo acknowledgement was not rejected by the client");
        require(editor->history()->messages().size() == before,
            "the rejected photo acknowledgement was incorrectly applied to the template view");
        const auto caption_fields = preview->findChildren<NativeTaggedTextEdit*>();
        require(caption_fields.size() == 1 && !caption_fields.front()->isEnabled(),
            "an uncertain photo save allowed its caption to change");
        auto* snapshot = preview->findChild<QWidget*>("sendPhotoPreview");
        require(snapshot, "the uncertain photo save lost its prepared snapshot");
        for (auto* button : snapshot->findChildren<QToolButton*>()) {
            require(!button->isEnabled(), "an uncertain photo save allowed its media to change");
        }
        require(preview->grab().save(QDir(output).filePath(prefix + "-retry.png")),
            "the actual uncertain photo save capture failed");
        retry->click();
        std::cout << "[ok ] desktop rejected a mismatched photo ACK and retried its frozen intent\n";
    }
    require(wait_for([&] { return editor->history()->messages().size() == before + 1; }),
        "saving the actual photo preview did not update the canonical template");
    // Keep an owned snapshot across event processing and the history's timer-driven layout.
    const auto message = editor->history()->messages().back();
    require(message.photo && message.body == photo_caption && editor->composer()->text().isEmpty(),
        "the saved photo lost its caption or did not clear its submitted draft");
    const auto photo = *message.photo;
    const auto fetched = service->fetch_attachment(photo.attachment_id);
    require(fetched.ok && fetched.content == encode_native_photo_png(expected).toStdString()
        && photo.width == expected.width() && photo.height == expected.height(),
        "the service did not retain the actual edited snapshot bytes");
    for (auto* bubble : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
        if (bubble->property("templateMessageId").toString() == message.id) {
            editor->history()->ensureWidgetVisible(bubble);
        }
    }
    QElapsedTimer rendered;
    rendered.start();
    require(wait_for([&] {
        return rendered.elapsed() >= 160 && !editor->history()->media_frame(message.id).isNull();
    }),
        "the saved photo did not decode through the actual template view");
    const auto thumbnail = editor->history()->media_frame(message.id);
    require(thumbnail.width() <= 430 && thumbnail.height() <= 430,
        "the template retained a full resolution photo as its thumbnail");
    require(page->grab().save(QDir(output).filePath(prefix + "-template.png")), "photo template capture failed");
    editor->composer()->setRichState(original_draft);
    std::cout << "[ok ] desktop picked, cancelled, edited and saved immutable private photo template bytes\n";
    return photo;
}

media::AttachmentItem append_template_file(QDialog* page, NativeBusinessTemplateEditor* editor,
        const std::shared_ptr<backend::ChatBackend>& service, const QString& output,
        const QString& prefix, const QString& caption) {
    const auto original_draft = editor->composer()->richState();
    NativeRichTextState file_caption;
    file_caption.text = caption;
    if (!caption.isEmpty()) {
        file_caption.spans = {{0, 4, "**"}};
    }
    editor->composer()->setRichState(file_caption);
    QByteArray original(192 * 1024 + 19, Qt::Uninitialized);
    for (qsizetype index = 0; index < original.size(); ++index) {
        original[index] = char((index * 37 + 11) % 256);
    }
    const auto path = QDir(output).filePath(prefix + "-source.bin");
    {
        QFile source(path);
        require(source.open(QIODevice::WriteOnly) && source.write(original) == original.size(),
            "the original file fixture could not be written");
    }
    auto* attach = page->findChild<QPushButton*>("businessTemplateAttach");
    require(attach && attach->isEnabled(), "the file attachment control is unavailable");
    const bool native_dialogs_disabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
    const auto restore_policy = qScopeGuard([&] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, native_dialogs_disabled);
    });
    const auto open_file = [&] {
        return open_template_attachment(page, attach, path, "All files (*)", "businessTemplateFileModal");
    };
    const auto before = editor->history()->messages().size();
    auto* preview = open_file();
    preview->reject();
    require(editor->history()->messages().size() == before && editor->composer()->richState() == file_caption,
        "cancelling file preview changed the template or caption draft");
    preview = open_file();
    for (const auto* name : {"sendFilesAdd", "sendFilesAsDocuments", "sendFilesGroupItems", "sendFilesTitleMenuButton"}) {
        auto* control = preview->findChild<QWidget*>(name);
        require(control && !control->isVisible(), "the single file preview exposed unsupported actions");
    }
    require(!preview->findChild<QWidget*>("sendPhotoPreview"), "opaque file was converted into a photo preview");
    {
        QFile source(path);
        require(source.open(QIODevice::WriteOnly | QIODevice::Truncate) && source.write("Changed source") > 0,
            "the source-overwrite counterexample could not be written");
    }
    const auto click_name = [&] {
        auto* row = preview->findChild<QWidget*>("sendFilePreview");
        require(row, "the shared file preview row is missing");
        const QPointF point(110, 14);
        const QPointF global(row->mapToGlobal(point.toPoint()));
        QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(row, &press);
        QApplication::sendEvent(row, &release);
    };
    click_name();
    QPointer<QDialog> rename;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "renameSendFileModal" && widget->isVisible()) {
                rename = qobject_cast<QDialog*>(widget);
                return bool(rename);
            }
        }
        return false;
    }), "the shared rename dialog did not open from the real file name");
    auto* name = rename->findChild<NativeTaggedTextEdit*>("renameSendFileInput");
    require(name, "the shared rename input is missing");
    name->setPlainText(prefix + "-renamed");
    bool renamed = false;
    for (auto* button : rename->findChildren<QPushButton*>()) {
        if (button->text() == "Save") {
            renamed = true;
            button->click();
            break;
        }
    }
    require(renamed && wait_for([&] { return !rename || !rename->isVisible(); }), "file rename was not accepted");
    require(preview->grab().save(QDir(output).filePath(prefix + "-preview.png")), "file preview capture failed");
    preview->findChild<QPushButton*>("sendFilesSend")->click();
    if (prefix == "quick-reply-file") {
        auto* retry = preview->findChild<QPushButton*>("sendFilesSend");
        require(wait_for([&] { return retry->isEnabled() && retry->text() == "Retry"; }),
            "the mismatched file ACK was not rejected");
        require(editor->history()->messages().size() == before, "bad file ACK changed the template view");
        const auto fields = preview->findChildren<NativeTaggedTextEdit*>();
        require(fields.size() == 1 && !fields.front()->isEnabled(), "uncertain file caption remained editable");
        click_name();
        for (auto* widget : QApplication::allWidgets()) {
            require(widget->objectName() != "renameSendFileModal" || !widget->isVisible(),
                "an uncertain file save allowed its frozen name to change");
        }
        require(preview->grab().save(QDir(output).filePath(prefix + "-retry.png")), "uncertain file capture failed");
        retry->click();
        std::cout << "[ok ] desktop rejected a mismatched file ACK and retried its immutable original intent\n";
    }
    require(wait_for([&] { return editor->history()->messages().size() == before + 1; }),
        "saving the real file preview did not update its template");
    const auto message = editor->history()->messages().back();
    require(message.file && message.body == file_caption && editor->composer()->text().isEmpty(),
        "the saved file lost its caption or did not consume the submitted draft");
    const auto file = *message.file;
    const auto fetched = service->fetch_attachment(file.attachment_id);
    require(file.filename == (prefix + "-renamed.bin").toStdString() && fetched.ok
        && fetched.content == original.toStdString() && file.size_bytes == original.size()
        && file.sha256 == QCryptographicHash::hash(original, QCryptographicHash::Sha256).toHex().toStdString(),
        "file upload lost the rename or reread the overwritten source");
    QPointer<QWidget> bubble;
    for (auto* candidate : editor->history()->findChildren<QWidget*>("templateMessageBubble")) {
        if (candidate->property("templateMessageId").toString() == message.id) {
            bubble = candidate;
            editor->history()->ensureWidgetVisible(candidate);
        }
    }
    QElapsedTimer settled;
    settled.start();
    require(wait_for([&] { return bubble && settled.elapsed() >= 160 && bubble->isVisible(); }),
        "the actual file template row did not settle");
    require(page->grab().save(QDir(output).filePath(prefix + "-template.png")), "file template capture failed");
    const auto saved_path = QDir(output).filePath(prefix + "-saved.bin");
    const bool selected = choose_template_path(page, saved_path, {}, [&] {
        const QPointF point(30, 26);
        const QPointF global(bubble->mapToGlobal(point.toPoint()));
        QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, point, global, Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(bubble, &press);
        if (bubble) {
            QApplication::sendEvent(bubble, &release);
        }
    });
    require(selected && wait_for([&] { return QFileInfo::exists(saved_path); }), "real private file Save As did not finish");
    QFile saved(saved_path);
    require(saved.open(QIODevice::ReadOnly) && saved.readAll() == original, "checksummed private Save As changed the original bytes");
    require(page->grab().save(QDir(output).filePath(prefix + "-saved.png")), "private Save As capture failed");
    editor->composer()->setRichState(original_draft);
    std::cout << "[ok ] desktop picked, cancelled, renamed and saved immutable file bytes through actual private Save As\n";
    return file;
}

QJsonObject verify_template_file_copy(const std::shared_ptr<backend::ChatBackend>& owner,
        const std::shared_ptr<backend::ChatBackend>& recipient, const auto& message,
        const media::AttachmentItem& file, const QString& capture) {
    const auto source = owner->fetch_attachment(file.attachment_id);
    const auto copy = recipient->fetch_attachment(message.attachment_id);
    require(source.ok && copy.ok && source.content == copy.content && copy.mime_type == file.mime_type
        && message.attachment_id != file.attachment_id && media::is_sent_as_file(message.document_media),
        "the recipient file copy lost original bytes, explicit file kind or independent identity");
    QPointer<BubbleListView> timeline;
    require(wait_for([&] {
        const auto index = visible_message_index(message.message_id, timeline);
        if (!index.isValid() || index.data(BubbleMessageModel::FilenameRole).toString().toStdString() != file.filename) {
            return false;
        }
        const auto* delegate = dynamic_cast<BubbleDelegate*>(timeline->itemDelegate());
        QStyleOptionViewItem option;
        option.widget = timeline;
        option.rect = timeline->visualRect(index);
        return delegate && !delegate->attachmentCardRect(option, index).isEmpty();
    }), "the actual file copy did not render through the shared document card");
    require(timeline->grab().save(capture), "file recipient timeline capture failed");
    return {{"asset_id", QString::fromStdString(file.id)}, {"filename", QString::fromStdString(file.filename)},
        {"mime_type", QString::fromStdString(file.mime_type)}, {"size_bytes", double(file.size_bytes)},
        {"sha256", QString::fromStdString(file.sha256)}, {"message_id", QString::fromStdString(message.message_id)},
        {"attachment_id", QString::fromStdString(message.attachment_id)}};
}

QJsonObject verify_template_photo_copy(const std::shared_ptr<backend::ChatBackend>& owner,
        const std::shared_ptr<backend::ChatBackend>& recipient, const auto& message,
        const media::PhotoItem& photo, const QString& capture) {
    const auto source = owner->fetch_attachment(photo.attachment_id);
    const auto copy = recipient->fetch_attachment(message.attachment_id);
    require(source.ok && copy.ok && source.content == copy.content && copy.mime_type == "image/png"
        && message.attachment_id != photo.attachment_id && !message.document_media,
        "the photo recipient copy lost actual bytes or shared the private asset identity");
    QPointer<BubbleListView> timeline;
    const auto index = [&] { return visible_message_index(message.message_id, timeline); };
    require(wait_for([&] {
        const auto current = index();
        return current.isValid() && !current.data(BubbleMessageModel::ThumbnailRole).template value<QPixmap>().isNull();
    }), "the copied photo did not load in the actual message timeline");
    const auto* delegate = dynamic_cast<BubbleDelegate*>(timeline->itemDelegate());
    QStyleOptionViewItem option;
    option.widget = timeline;
    option.rect = timeline->visualRect(index());
    require(delegate && delegate->attachmentCardRect(option, index()).isEmpty(),
        "the copied photo exposed generic file controls");
    require(timeline->grab().save(capture), "the actual photo timeline capture failed");
    std::cout << "[ok ] actual photo timeline kept independent image bytes without generic file controls\n";
    return {{"asset_id", QString::fromStdString(photo.id)},
        {"attachment_id", QString::fromStdString(message.attachment_id)},
        {"message_id", QString::fromStdString(message.message_id)},
        {"sha256", QString::fromStdString(photo.sha256)}, {"size_bytes", double(photo.size_bytes)},
        {"width", photo.width}, {"height", photo.height}, {"filename", QString::fromStdString(photo.filename)}};
}

void verify_timeline_gif(const std::string& message, const QString& capture) {
    QPointer<BubbleListView> timeline;
    const auto index = [&] { return visible_message_index(message, timeline); };
    require(wait_for([&] {
        const auto current = index();
        return current.isValid() && current.data(BubbleMessageModel::GifLoadedRole).toBool()
            && !current.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().isNull();
    }), "the copied template GIF did not decode in the actual timeline");
    const auto first = index().data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage().copy();
    require(wait_for([&] {
        return index().data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage() != first;
    }), "the copied template GIF did not advance real timeline frames");
    const auto* delegate = dynamic_cast<BubbleDelegate*>(timeline->itemDelegate());
    QStyleOptionViewItem option;
    option.widget = timeline;
    option.rect = timeline->visualRect(index());
    require(delegate && delegate->attachmentCardRect(option, index()).isEmpty(),
        "the copied GIF timeline exposed generic file controls beneath its animation");
    require(timeline && timeline->grab().save(capture), "the actual GIF timeline capture failed");
    std::cout << "[ok ] actual GIF timeline kept animation/caption without generic file controls\n";
}

QString fixture_factor(const QByteArray& secret, qint64 unix_seconds) {
    QByteArray key;
    unsigned int bucket = 0;
    int bits = 0;
    for (const auto character : secret.toUpper()) {
        if (character == '=') {
            break;
        }
        const int value = character >= 'A' && character <= 'Z' ? character - 'A'
            : character >= '2' && character <= '7' ? character - '2' + 26 : -1;
        require(value >= 0, "the fixture TOTP secret is not valid base32");
        bucket = (bucket << 5) | static_cast<unsigned int>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            key.append(static_cast<char>((bucket >> bits) & 255));
            bucket &= (1u << bits) - 1;
        }
    }
    require(!key.isEmpty(), "the fixture TOTP secret is empty");
    QByteArray counter(8, '\0');
    auto step = static_cast<quint64>(unix_seconds / 30);
    for (int index = 7; index >= 0; --index) {
        counter[index] = static_cast<char>(step & 255);
        step >>= 8;
    }
    const auto digest = QMessageAuthenticationCode::hash(counter, key, QCryptographicHash::Sha1);
    require(digest.size() == 20, "the fixture TOTP hash could not be computed");
    const auto offset = static_cast<unsigned char>(digest.back()) & 15;
    quint32 number = static_cast<unsigned char>(digest[offset]) & 127;
    for (int index = 1; index < 4; ++index) {
        number = (number << 8) | static_cast<unsigned char>(digest[offset + index]);
    }
    return QString::number(number % 1000000).rightJustified(6, '0');
}

std::string current_fixture_factor(const std::string& fallback) {
    const auto secret = qgetenv("TELEGRAM_WORKFLOW_FACTOR_SECRET");
    return secret.isEmpty() ? fallback : fixture_factor(secret, QDateTime::currentSecsSinceEpoch()).toStdString();
}

void refresh_fixture_factor() {
    if (qgetenv("TELEGRAM_WORKFLOW_FACTOR_SECRET").isEmpty()) {
        return;
    }
    require(fixture_factor("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", 59) == "287082",
        "the fixture TOTP calculation did not match its independent reference vector");
    const auto refresh = [] {
        const auto code = current_fixture_factor({});
        qputenv("TELEGRAM_WORKFLOW_FACTOR", QByteArray::fromStdString(code));
    };
    refresh();
    if (!qApp->findChild<QTimer*>("workflowFactorRefresh")) {
        auto* timer = new QTimer(qApp);
        timer->setObjectName("workflowFactorRefresh");
        timer->setInterval(5000);
        QObject::connect(timer, &QTimer::timeout, qApp, refresh);
        timer->start();
    }
}
}

void run_real_automatic_sticker_workflow(const RealAutomaticStickerWorkflow& actions) {
    const auto before = actions.service->business_automation("away");
    require(before.ok && !before.rule.enabled && before.rule.revision == 2,
        "the automatic sticker case must follow both original text rule checks");
    auto* page = actions.open_rule();
    require(page, "the automatic sticker rule page did not open");
    auto* enabled = page->findChild<QPushButton*>("businessAutomationEnabled");
    require(enabled && enabled->accessibleDescription() == "Off", "the automatic sticker rule was already enabled");
    enabled->click();
    auto* template_button = page->findChild<QPushButton*>("businessAutomationTemplate");
    require(template_button && wait_for([&] { return template_button->isVisible(); }),
        "the automatic sticker template entry did not appear");
    template_button->click();
    QPointer<QDialog> editor_page;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "businessTemplateModal" && widget->isVisible()) {
                editor_page = qobject_cast<QDialog*>(widget);
                return bool(editor_page);
            }
        }
        return false;
    }), "the automatic sticker template did not open");
    auto* editor = dynamic_cast<NativeBusinessTemplateEditor*>(editor_page->findChild<QWidget*>("businessTemplateEditor"));
    require(editor && editor->history()->messages().size() == 1
        && editor->history()->messages().front().body.text == "Desktop away reply",
        "the automatic sticker case lost the original Away text");
    const auto sources = template_sticker_sources(actions.service, actions.actor);
    QJsonArray source_ids;
    for (const auto& source : sources) {
        const auto count = editor->history()->messages().size();
        const auto [selector, cell] = template_sticker_choice(editor_page, source);
        const QPointer<NativeEmojiPanel> selected(selector);
        cell->click();
        require(wait_for([&] { return editor->history()->messages().size() == count + 1; }),
            "the automatic template did not save a chosen real sticker");
        require(wait_for([&] { return !selected || !selected->isVisible(); }),
            "the automatic template selector did not hide");
        source_ids.push_back(QString::fromStdString(source.id));
    }
    const auto gif_source = template_gif_source(actions.service, actions.actor);
    const auto [gif_selector, gif_cell] = template_gif_choice(editor_page, gif_source);
    const QPointer<NativeEmojiPanel> selected_gif(gif_selector);
    gif_cell->click();
    require(wait_for([&] { return editor->history()->messages().size() == 5; }),
        "the automatic template did not append its GIF");
    require(wait_for([&] { return !selected_gif || !selected_gif->isVisible(); }),
        "the automatic GIF selector did not hide");
    const auto gif_asset = editor->history()->messages().back().gif;
    require(gif_asset && gif_asset->id != gif_source.id, "the automatic GIF has no independent owner asset");
    const auto photo_asset = append_template_photo(editor_page, editor, actions.service,
        actions.output_directory, "automatic-photo", {});
    const auto file_asset = append_template_file(editor_page, editor, actions.service,
        actions.output_directory, "automatic-file", {});
    const auto template_id = editor_page->property("businessTemplateId").toString().toStdString();
    editor_page->reject();
    require(page->grab().save(QDir(actions.output_directory).filePath("automatic-sticker-rule.png")),
        "the actual automatic sticker rule capture failed");
    page->findChild<QToolButton*>("nativeSettingsBack")->click();
    require(wait_for(actions.save_finished), "the automatic sticker rule did not finish saving");
    const auto saved = actions.service->business_automation("away");
    require(saved.ok && saved.rule.enabled && saved.rule.revision == 3 && saved.rule.template_id == template_id,
        "the native automatic sticker rule did not reach the service");
    actions.show_conversation("conv_alice_bob");
    const auto incoming = actions.customer->send_message("conv_alice_bob", "Desktop customer requests automatic stickers");
    require(incoming.ok, "the real customer could not trigger the automatic sticker rule");
    const auto history = actions.customer->conversation_history_page("conv_alice_bob", {}, 100);
    require(history.ok && history.conversations.size() == 1, "the automatic recipient history is unavailable");
    const auto& rows = history.conversations.front().messages;
    const auto customer = std::find_if(rows.begin(), rows.end(), [&](const auto& row) {
        return row.message_id == incoming.message_id;
    });
    require(customer != rows.end() && std::distance(customer, rows.end()) == 8,
        "the desktop automatic batch is missing, duplicated or recursive");
    const auto text = std::next(customer);
    require(text->text == "Desktop away reply" && text->sender_user_id == actions.actor,
        "the automatic batch lost its original text");
    QJsonArray message_ids{QString::fromStdString(text->message_id)};
    QJsonArray attachment_ids;
    QPointer<BubbleListView> timeline;
    int source_index = 0;
    for (auto row = std::next(text); source_index < int(sources.size()); ++row, ++source_index) {
        const auto& source = sources[source_index];
        const auto original = actions.service->fetch_attachment(source.attachment_id);
        const auto copy = actions.customer->fetch_attachment(row->attachment_id);
        require(row->sender_user_id == actions.actor && row->text.empty() && row->document_media == source.document
            && row->attachment_id != source.id && original.ok && copy.ok && original.content == copy.content,
            "the automatic recipient copy differs from its canonical sticker");
        const auto index = [&] { return visible_message_index(row->message_id, timeline); };
        require(wait_for([&] {
            const auto current = index();
            return current.isValid() && current.data(BubbleMessageModel::StickerDocumentRole).toBool()
                && current.data(BubbleMessageModel::StickerLoadedRole).toBool();
        }), "the automatic sticker did not decode in the actual desktop timeline");
        if (source.document.sticker->format != media::StickerFormat::Webp) {
            const auto first = index().data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage().copy();
            require(wait_for([&] {
                return index().data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage() != first;
            }), "the automatic TGS/WebM sticker remained on a static poster");
        }
        require(timeline->grab().save(QDir(actions.output_directory).filePath(
            QString("automatic-sticker-timeline-%1.png").arg(source_index))),
            "the automatic sticker timeline capture failed");
        message_ids.push_back(QString::fromStdString(row->message_id));
        attachment_ids.push_back(QString::fromStdString(row->attachment_id));
    }
    const auto& gif_row = *std::next(text, 4);
    const auto original_gif = actions.service->fetch_attachment(gif_source.attachment_id);
    const auto copied_gif = actions.customer->fetch_attachment(gif_row.attachment_id);
    require(gif_row.sender_user_id == actions.actor && gif_row.text.empty()
        && gif_row.document_media == gif_source.document && original_gif.ok && copied_gif.ok
        && original_gif.content == copied_gif.content && gif_row.attachment_id != gif_asset->attachment_id
        && gif_row.attachment_id != gif_source.attachment_id,
        "the automatic GIF copy lost canonical bytes or reused an owner identity");
    message_ids.push_back(QString::fromStdString(gif_row.message_id));
    verify_timeline_gif(gif_row.message_id, QDir(actions.output_directory).filePath("automatic-gif-timeline.png"));
    const QJsonObject gif_proof{{"source_id", QString::fromStdString(gif_source.attachment_id)},
        {"asset_id", QString::fromStdString(gif_asset->attachment_id)},
        {"attachment_id", QString::fromStdString(gif_row.attachment_id)},
        {"message_id", QString::fromStdString(gif_row.message_id)}};
    const auto& photo_row = *std::next(text, 5);
    require(photo_row.text.empty() && photo_row.sender_user_id == actions.actor,
        "the automatic photo changed its caption or sender");
    const auto photo_proof = verify_template_photo_copy(actions.service, actions.customer, photo_row, photo_asset,
        QDir(actions.output_directory).filePath("automatic-photo-timeline.png"));
    message_ids.push_back(QString::fromStdString(photo_row.message_id));
    const auto& file_row = rows.back();
    require(file_row.text.empty() && file_row.sender_user_id == actions.actor,
        "the automatic file changed its caption or sender");
    const auto file_proof = verify_template_file_copy(actions.service, actions.customer, file_row, file_asset,
        QDir(actions.output_directory).filePath("automatic-file-timeline.png"));
    message_ids.push_back(QString::fromStdString(file_row.message_id));
    page = actions.open_rule();
    require(page, "the saved automatic sticker rule did not reopen");
    enabled = page->findChild<QPushButton*>("businessAutomationEnabled");
    require(enabled && enabled->accessibleDescription() == "On", "the reopened automatic sticker rule lost its enabled state");
    enabled->click();
    page->findChild<QToolButton*>("nativeSettingsBack")->click();
    require(wait_for(actions.save_finished), "the automatic sticker rule did not finish disabling");
    const auto disabled = actions.service->business_automation("away");
    require(disabled.ok && !disabled.rule.enabled && disabled.rule.revision == 4,
        "the native automatic sticker disable did not reach the service");
    QFile proof(QDir(actions.output_directory).filePath("automatic-sticker-workflow.json"));
    require(proof.open(QIODevice::WriteOnly), "the measured automatic sticker proof could not be written");
    proof.write(QJsonDocument(QJsonObject{{"template_id", QString::fromStdString(template_id)},
        {"incoming_id", QString::fromStdString(incoming.message_id)}, {"message_ids", message_ids},
        {"source_ids", source_ids}, {"attachment_ids", attachment_ids}, {"gif", gif_proof}, {"photo", photo_proof}, {"file", file_proof},
        {"before_revision", double(before.rule.revision)}, {"enabled_revision", double(saved.rule.revision)},
        {"disabled_revision", double(disabled.rule.revision)}}).toJson());
    actions.show_conversation(actions.original_conversation);
    std::cout << "[ok ] desktop configured, delivered and animated real automatic sticker templates\n";
    std::cout << "[ok ] desktop configured, delivered and animated a real automatic GIF template\n";
    std::cout << "[ok ] desktop configured and delivered a real automatic photo template\n";
    std::cout << "[ok ] desktop configured and delivered an original automatic file template\n";
}

void run_real_template_sticker_workflow(const RealTemplateStickerWorkflow& actions) {
    const auto find_dialog = [](const QString& name) -> QDialog* {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == name && widget->isVisible()) {
                return qobject_cast<QDialog*>(widget);
            }
        }
        return nullptr;
    };
    const auto confirm = [&](const QString& name) {
        QPointer<QDialog> dialog;
        require(wait_for([&] {
            dialog = find_dialog(name);
            return bool(dialog);
        }),
            "the sticker template confirmation is missing");
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                button->click();
                return;
            }
        }
        throw std::runtime_error("the sticker template confirmation button is missing");
    };
    const auto trigger = [](QMenu* menu, const QString& label) {
        require(menu, "the sticker template action menu is missing");
        const QPointer<QMenu> life(menu);
        for (auto* action : menu->actions()) {
            if (action->text() == label) {
                action->trigger();
                if (life) {
                    life->close();
                }
                return;
            }
        }
        throw std::runtime_error("the sticker template action is missing");
    };
    const auto own = actions.service->open_direct_conversation(actions.actor);
    require(own.ok, "the sticker template Saved target could not be opened");
    const auto saved_peer = own.conversation.conversation_id;
    const auto history_before = actions.service->conversation_history_page(saved_peer, {}, 50);
    require(history_before.ok, "the sticker template history baseline is unavailable");
    std::set<std::string> original_messages;
    for (const auto& chat : history_before.conversations) {
        for (const auto& message : chat.messages) {
            original_messages.insert(message.message_id);
        }
    }

    const auto sources = template_sticker_sources(actions.service, actions.actor);
    {
        const auto limit_id = "local:" + QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        backend::QuickReplyUpdate update;
        update.operation = backend::QuickReplyOperation::Create;
        update.revision = 1;
        update.name = "template_sticker_capacity";
        update.sticker_id = sources[0].id;
        auto stored = actions.service->quick_reply(limit_id, update);
        require(stored.ok, "the component capacity template could not be created");
        for (int count = 1; count < 20; ++count) {
            update.operation = backend::QuickReplyOperation::Append;
            update.revision = stored.revision;
            stored = actions.service->quick_reply(limit_id, update);
            require(stored.ok, "the component capacity template could not append its real sticker");
        }
        QDialog component;
        component.setFixedSize(430, 1900);
        auto* layout = new QVBoxLayout(&component);
        auto* history = new NativeTemplateHistory(&component);
        layout->addWidget(history);
        history->contextValid = [&] { return actions.service->user_id() == actions.actor; };
        history->set_sticker_scope({actions.service, "template-capacity-component", actions.actor, limit_id, 1});
        QVector<NativeTemplateMessage> messages;
        for (const auto& message : stored.messages) {
            messages.push_back({QString::fromStdString(message.id), {}, message.sticker});
        }
        require(history->setMessages(std::move(messages)), "the actual capacity snapshot did not enter its component");
        component.show();
        const auto loaded = [&] {
            return int(std::count_if(stored.messages.begin(), stored.messages.end(), [&](const auto& message) {
                return !history->sticker_frame(QString::fromStdString(message.id)).isNull();
            }));
        };
        const bool complete = wait_for([&] { return loaded() == 20; });
        QFile proof(QDir(actions.output_directory).filePath("quick-reply-sticker-capacity.json"));
        require(proof.open(QIODevice::WriteOnly), "the component capacity proof could not be saved");
        proof.write(QJsonDocument(QJsonObject{{"service_rows", int(stored.messages.size())},
            {"loaded_rows", loaded()}, {"viewport_height", history->viewport()->height()}}).toJson());
        require(complete, "the twenty-message template component did not load all real sticker frames");
        component.hide();
        update = {};
        update.operation = backend::QuickReplyOperation::Delete;
        update.revision = stored.revision;
        require(actions.service->quick_reply(limit_id, update).deleted,
            "the component capacity template could not be removed");
    }
    QPointer<QDialog> list = actions.open_replies();
    list->findChild<QPushButton*>("businessQuickRepliesAdd")->click();
    const QString shortcut_name = "template_sticker_workflow";
    actions.name_shortcut(shortcut_name);
    QPointer<QDialog> page;
    require(wait_for([&] {
        page = find_dialog("businessTemplateModal");
        return bool(page);
    }),
        "the live sticker template editor did not open");
    const auto id = page->property("businessTemplateId").toString();
    auto* editor = dynamic_cast<NativeBusinessTemplateEditor*>(page->findChild<QWidget*>("businessTemplateEditor"));
    require(editor, "the live sticker template history is missing");
    editor->composer()->setText("Template sticker text");
    const auto open_existing = [&](bool empty_draft = false) {
        if (empty_draft) {
            require(wait_for([&] { return list && list->isVisible(); }), "the shortcut list did not return");
            list->findChild<QPushButton*>("businessQuickRepliesAdd")->click();
            actions.name_shortcut(shortcut_name);
        } else {
            QPointer<QPushButton> row;
            require(wait_for([&] {
                if (!list) {
                    return false;
                }
                row = list->findChild<QPushButton*>("businessShortcutRow_" + id);
                return row && row->isVisible();
            }), "the saved sticker shortcut row is missing");
            row->click();
        }
        require(wait_for([&] {
            page = find_dialog("businessTemplateModal");
            return bool(page);
        }),
            "the saved sticker template could not reopen");
        editor = dynamic_cast<NativeBusinessTemplateEditor*>(page->findChild<QWidget*>("businessTemplateEditor"));
        require(editor, "the reopened sticker template editor is missing");
    };
    const auto choose = [&](const media::StickerItem& item, bool retire_page = false) {
        const auto draft = editor->composer()->richState();
        const auto count = editor->history()->messages().size();
        const auto [selector, cell] = template_sticker_choice(page, item);
        if (count == 0 && !retire_page) {
            require(selector->grab().save(QDir(actions.output_directory).filePath("quick-reply-sticker-selector.png")),
                "the real template selector screenshot failed");
        }
        cell->click();
        if (retire_page) {
            const QPointer<NativeEmojiPanel> retired_selector(selector);
            page->reject();
            require(wait_for([&] {
                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                return !retired_selector;
            }), "the closed template retained its selector");
            require(!actions.service->quick_reply(id.toStdString()).ok,
                "a late selection saved a closed empty template");
            open_existing(true);
            require(page->property("businessTemplateId").toString() == id,
                "reopening the named empty draft allocated another shortcut identity");
            require(editor && editor->history()->messages().empty() && editor->composer()->richState() == draft,
                "reopening the cancelled template lost its independent text draft");
            return;
        }
        require(wait_for([&] { return editor->history()->messages().size() == count + 1; }),
            "the selected sticker was not saved to its real template");
        require(editor->composer()->richState() == draft, "saving a sticker consumed the independent text draft");
        const QPointer<NativeEmojiPanel> selected_panel(selector);
        require(wait_for([&] { return !selected_panel || !selected_panel->isVisible(); }),
            "the accepted template selector did not finish hiding");
    };
    choose(sources[0], true);
    choose(sources[0]);
    page->findChild<QPushButton*>("businessTemplateSend")->click();
    require(editor->history()->messages().size() == 2 && editor->composer()->text().isEmpty(),
        "the mixed template did not save its text through the original path");
    editor->composer()->setText("Preserved unsent template note");
    choose(sources[1]);
    choose(sources[2]);
    choose(sources[0]);
    const auto extra = editor->history()->messages().back().id;
    auto* history = editor->history();
    const auto bubble_for = [&](const QString& message) -> QWidget* {
        for (auto* widget : history->findChildren<QWidget*>("templateMessageBubble")) {
            if (widget->property("templateMessageId").toString() == message) {
                return widget;
            }
        }
        return nullptr;
    };
    QJsonArray context_lifecycle;
    const auto closed_confirmations = [] {
        int count = 0;
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "businessTemplateDeleteMessage" && !widget->isVisible()) {
                ++count;
            }
        }
        return count;
    };
    // Event delivery can replace the history snapshot; retain the requested ID.
    const auto context_menu = [&](const QString message) {
        const int pending_before = closed_confirmations();
        // Complete the previous action's deferred widget cleanup before the next user event.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        qApp->processEvents(QEventLoop::AllEvents, 20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        context_lifecycle.append(QJsonObject{{"message", message},
            {"closed_confirmations_before", pending_before},
            {"closed_confirmations_after", closed_confirmations()}});
        QFile lifecycle(QDir(actions.output_directory).filePath("quick-reply-sticker-context-set-lifecycle.json"));
        require(lifecycle.open(QIODevice::WriteOnly) && lifecycle.write(QJsonDocument(context_lifecycle).toJson()) > 0,
            "the actual context-menu lifecycle proof could not save");
        auto* bubble = bubble_for(message);
        require(bubble, "the actual sticker template bubble is missing");
        history->ensureWidgetVisible(bubble);
        QContextMenuEvent event(QContextMenuEvent::Mouse, bubble->rect().center(),
            bubble->mapToGlobal(bubble->rect().center()));
        QApplication::sendEvent(bubble, &event);
        QPointer<QMenu> menu;
        require(wait_for([&] {
            for (auto* candidate : page->findChildren<QMenu*>("businessTemplateMessageMenu")) {
                if (candidate->isVisible()) {
                    menu = candidate;
                    return true;
                }
            }
            return false;
        }), "the current template context menu did not open");
        return menu.data();
    };
    const auto template_sticker_message = [&](const media::StickerItem& source) {
        const auto message = std::find_if(history->messages().begin(), history->messages().end(),
            [&](const auto& item) { return item.sticker && item.sticker->id == source.id; });
        require(message != history->messages().end(), "the current template sticker source is missing");
        return message->id;
    };
    const auto open_context_set = [&](const media::StickerItem& source, const QString& capture = {},
                                      const QString& expected = QStringLiteral("Add Stickers")) {
        const auto selectors_before = page->findChildren<NativeEmojiPanel*>().size();
        const QPointer<QMenu> menu = context_menu(template_sticker_message(source));
        QPointer<QAction> action;
        const bool ready = wait_for([&] {
            action = menu ? menu->findChild<QAction*>("businessTemplateStickerSet") : nullptr;
            return action && action->isEnabled() && action->text() == expected;
        });
        if (menu && !capture.isEmpty()) {
            require(menu->grab().save(QDir(actions.output_directory).filePath(capture)),
                "the actual template set context menu capture failed");
        }
        if (!ready) {
            const auto pack = actions.service->sticker_catalog_query(
                {actions.actor, {}, source.document.sticker->set_id, {}, 1});
            const auto stored = actions.service->quick_reply(id.toStdString());
            QJsonArray groups;
            for (const auto& group : pack.groups) {
                groups.append(QJsonObject{{"id", QString::fromStdString(group.id)}, {"installed", group.installed}});
            }
            QJsonArray labels;
            if (menu) {
                for (auto* item : menu->actions()) {
                    labels.append(QJsonObject{{"text", item->text()}, {"enabled", item->isEnabled()}});
                }
            }
            const auto* host = dynamic_cast<DesktopModalHost*>(page->parentWidget());
            const auto* focus = QApplication::focusWidget();
            const QJsonObject evidence{{"source", QString::fromStdString(source.id)},
                {"set_id", QString::fromStdString(source.document.sticker->set_id)},
                {"expected", expected}, {"actual", action ? action->text() : QString()},
                {"enabled", action && action->isEnabled()}, {"menu_alive", bool(menu)},
                {"menu_visible", menu && menu->isVisible()}, {"parent_active", host && host->activeDialog() == page},
                {"focus", focus ? focus->objectName() : QString()},
                {"selected_count", history->selectedMessageIds().size()},
                {"template_revision", qint64(stored.revision)}, {"pack_revision", qint64(pack.revision)},
                {"pack_state", int(pack.state)}, {"groups", groups}, {"menu_labels", labels}};
            QFile proof(QDir(actions.output_directory).filePath(capture.isEmpty()
                ? "quick-reply-sticker-context-set-menu-failed.json" : capture + ".json"));
            require(proof.open(QIODevice::WriteOnly) && proof.write(QJsonDocument(evidence).toJson()) > 0,
                "the failed current set menu diagnostic could not save");
        }
        require(ready, "the template context did not expose the current installed-state set action");
        action->trigger();
        if (menu) {
            menu->close();
        }
        QPointer<QDialog> dialog;
        require(wait_for([&] {
            dialog = find_dialog("stickerSetModal");
            return dialog && dialog->isVisible();
        }), "the template context did not open its shared sticker-set window");
        require(page->findChildren<NativeEmojiPanel*>().size() == selectors_before,
            "opening a set from context constructed an extra emoji selector");
        return dialog;
    };
    const auto open_template_set = [&](const media::StickerItem& source) {
        const auto [selector, cell] = template_sticker_choice(page, source);
        QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, QPoint(10, 10)));
        const QPointer<QMenu> menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        require(menu, "the template selector sticker menu did not open");
        auto* action = menu->findChild<QAction*>("stickerCatalogSet");
        require(action && action->isEnabled(), "the existing View Sticker Set action is unavailable");
        action->trigger();
        if (menu) {
            menu->close();
        }
        QPointer<QDialog> dialog;
        require(wait_for([&] {
            dialog = find_dialog("stickerSetModal");
            return dialog && dialog->isVisible();
        }), "the template selector did not open its existing set window");
        return dialog;
    };
    const auto loaded_set_cell = [&](QDialog* dialog, const media::StickerItem& source) {
        QPointer<QPushButton> cell;
        require(wait_for([&] {
            for (auto* candidate : dialog->findChildren<QPushButton*>("stickerCatalogItem")) {
                if (candidate->isVisible() && candidate->property("stickerId").toString().toStdString() == source.id
                    && candidate->property("stickerLoaded").toBool()) {
                    cell = candidate;
                    return true;
                }
            }
            return false;
        }), "the actual set window did not decode its canonical source sticker");
        return cell;
    };
    const auto verify_set_choice = [&](const media::StickerItem& source, const QString& prefix, const auto& open) {
        const auto draft = editor->composer()->richState();
        const auto before = actions.service->quick_reply(id.toStdString());
        const auto original = actions.service->fetch_attachment(source.attachment_id);
        require(before.ok && original.ok, "the nested sticker-set choice baseline is unavailable");
        const auto selectors_before = page->findChildren<NativeEmojiPanel*>().size();
        const auto dialog = open(source);
        auto* install = dialog->template findChild<QPushButton*>("stickerSetInstall");
        require(install && wait_for([&] { return install->isEnabled(); }), "the nested set installation state is unavailable");
        const auto initial_install_label = install->text();
        install->click();
        require(wait_for([&] { return install->isEnabled() && install->text() != initial_install_label; }),
            "the nested set installation did not change through the service");
        install->click();
        require(wait_for([&] { return install->isEnabled() && install->text() == initial_install_label; }),
            "the nested set did not restore its original installation state");
        const auto cell = loaded_set_cell(dialog, source);
        const auto* host = dynamic_cast<DesktopModalHost*>(page->parentWidget());
        const bool child_active = host && host->activeDialog() == dialog;
        require(child_active, "the real set child does not own the active modal context");
        require(dialog->grab().save(QDir(actions.output_directory).filePath(prefix + "-window.png")),
            "the actual nested set window capture failed");
        cell->click();
        const bool appended = wait_for([&] {
            return history->messages().size() == qsizetype(before.messages.size()) + 1 && (!dialog || !dialog->isVisible());
        });
        const auto after = actions.service->quick_reply(id.toStdString());
        QJsonObject evidence{{"actor", QString::fromStdString(actions.actor)},
            {"id", QString::fromStdString(source.id)},
            {"set_id", QString::fromStdString(source.document.sticker->set_id)},
            {"mime_type", QString::fromStdString(source.mime_type)}, {"host_active_child", child_active},
            {"selector_count_before", qint64(selectors_before)},
            {"selector_count_after", qint64(page->findChildren<NativeEmojiPanel*>().size())},
            {"append_observed", appended}, {"before_count", qint64(before.messages.size())},
            {"after_count", qint64(after.messages.size())}, {"before_revision", qint64(before.revision)},
            {"after_revision", qint64(after.revision)}, {"draft_kept", editor->composer()->richState() == draft},
            {"size", qint64(original.content.size())}, {"sha256", QString::fromLatin1(QCryptographicHash::hash(
                QByteArray(original.content.data(), qsizetype(original.content.size())), QCryptographicHash::Sha256).toHex())}};
        const auto write_probe = [&] {
            QFile proof(QDir(actions.output_directory).filePath(prefix + "-probe.json"));
            require(proof.open(QIODevice::WriteOnly) && proof.write(QJsonDocument(evidence).toJson()) > 0,
                "the actual nested set choice proof could not save");
        };
        write_probe();
        require(appended && after.ok && after.messages.size() == before.messages.size() + 1,
            "sticker-set choice did not append to the template while nested modal is active");
        require(after.revision == before.revision + 1 && after.messages.back().sticker
                && after.messages.back().sticker->id == source.id
                && after.messages.back().sticker->document == source.document && editor->composer()->richState() == draft,
            "the nested set choice changed source identity or consumed the independent draft");
        const auto selected_body = actions.service->fetch_attachment(after.messages.back().sticker->attachment_id);
        require(selected_body.ok && selected_body.content == original.content && selected_body.mime_type == source.mime_type,
            "the nested set selection lost its canonical original bytes");
        const auto added_id = history->messages().back().id;
        history->ensureWidgetVisible(bubble_for(added_id));
        require(wait_for([&] { return !history->media_frame(added_id).isNull(); })
                && page->grab().save(QDir(actions.output_directory).filePath(prefix + "-selected-page.png")),
            "the appended set sticker did not render in the actual template");
        trigger(context_menu(added_id), nativeBusinessLabel("lng_context_delete_msg"));
        confirm("businessTemplateDeleteMessage");
        const auto restored = actions.service->quick_reply(id.toStdString());
        require(restored.ok && restored.messages.size() == before.messages.size()
                && restored.revision == before.revision + 2 && editor->composer()->richState() == draft,
            "the nested set test did not restore its original template and draft");
        for (std::size_t index = 0; index < before.messages.size(); ++index) {
            require(restored.messages[index].id == before.messages[index].id
                    && restored.messages[index].text == before.messages[index].text
                    && restored.messages[index].sticker == before.messages[index].sticker,
                "the nested set choice changed an original stored message");
        }
        evidence.insert("restored_count", qint64(restored.messages.size()));
        evidence.insert("restored_revision", qint64(restored.revision));
        write_probe();
    };
    for (std::size_t index = 0; index < sources.size(); ++index) {
        verify_set_choice(sources[index], QString("quick-reply-sticker-set-%1").arg(index), open_template_set);
    }
    const auto verify_set_owner_close = [&](const auto& open, const QString& proof_name) {
        const auto before = actions.service->quick_reply(id.toStdString());
        const auto draft = editor->composer()->richState();
        const auto dialog = open(sources.front());
        const auto cell = loaded_set_cell(dialog, sources.front());
        page->reject();
        const bool stale_cell_survived = bool(cell);
        if (cell) {
            cell->click();
        }
        require(wait_for([&] { return !dialog || !dialog->isVisible(); }),
            "closing the template left an orphan sticker-set child");
        const auto after = actions.service->quick_reply(id.toStdString());
        require(after.ok && after.revision == before.revision && after.messages.size() == before.messages.size(),
            "the closed template owner accepted a stale set choice");
        QFile proof(QDir(actions.output_directory).filePath(proof_name));
        require(proof.open(QIODevice::WriteOnly), "the set owner-close proof could not open");
        const QJsonObject evidence{{"stale_cell_survived", stale_cell_survived},
            {"before_revision", qint64(before.revision)}, {"after_revision", qint64(after.revision)},
            {"before_count", qint64(before.messages.size())}, {"after_count", qint64(after.messages.size())},
            {"child_closed", !dialog || !dialog->isVisible()}};
        require(proof.write(QJsonDocument(evidence).toJson()) > 0, "the set owner-close proof could not save");
        open_existing();
        history = editor->history();
        require(editor->composer()->richState() == draft && history->messages().size() == qsizetype(before.messages.size()),
            "reopening after the set owner-close probe lost source content or draft");
    };
    verify_set_owner_close(open_template_set, "quick-reply-sticker-set-owner-close.json");
    std::cout << "[ok ] desktop selected template WebP TGS and WebM from active nested set dialogs and rejected closed-owner choices\n";
    for (std::size_t index = 0; index < sources.size(); ++index) {
        const auto prefix = QString("quick-reply-sticker-context-set-%1").arg(index);
        verify_set_choice(sources[index], prefix, [&](const media::StickerItem& source) {
            return open_context_set(source, prefix + "-menu.png");
        });
    }
    {
        const auto& source = sources.front();
        const auto before = actions.service->quick_reply(id.toStdString());
        const auto draft = editor->composer()->richState();
        const auto query_pack = [&] {
            const auto pack = actions.service->sticker_catalog_query(
                {actions.actor, {}, source.document.sticker->set_id, {}, 1});
            require(pack.state == media::StickerCatalogState::Ready && pack.groups.size() == 1
                    && pack.groups.front().id == source.document.sticker->set_id,
                "the context set installation baseline is unavailable");
            return pack.groups.front().installed;
        };
        const bool initial_installed = query_pack();
        require(!initial_installed, "the context fixture set did not restore its original installation state");
        auto dialog = open_context_set(source, "quick-reply-sticker-context-set-uninstalled-menu.png");
        const auto toggle_installation = [&](bool enabled) {
            const QPointer<QPushButton> button = dialog->findChild<QPushButton*>("stickerSetInstall");
            const QString label = enabled ? "Remove Stickers" : "Add stickers";
            require(button && wait_for([&] { return button->isEnabled() && button->text() != label; }),
                "the shared set window has no current installation action");
            button->click();
            require(wait_for([&] { return button && button->isEnabled() && button->text() == label; }),
                "the shared set window did not change current installed state");
        };
        toggle_installation(true);
        dialog->reject();
        require(query_pack(), "the context set installation was not retained by the service");
        dialog = open_context_set(source, "quick-reply-sticker-context-set-installed-menu.png", "View Sticker Set");
        toggle_installation(false);
        dialog->reject();
        const bool restored_installed = query_pack();
        const auto after = actions.service->quick_reply(id.toStdString());
        require(!restored_installed && after.ok && after.revision == before.revision
                && after.messages.size() == before.messages.size() && editor->composer()->richState() == draft,
            "viewing and cancelling the installed-state set windows changed the template or draft");
        QFile proof(QDir(actions.output_directory).filePath("quick-reply-sticker-context-set-install.json"));
        require(proof.open(QIODevice::WriteOnly), "the context installation proof could not open");
        const QJsonObject evidence{{"set_id", QString::fromStdString(source.document.sticker->set_id)},
            {"initial_installed", initial_installed}, {"restored_installed", restored_installed},
            {"before_revision", qint64(before.revision)}, {"after_revision", qint64(after.revision)},
            {"before_count", qint64(before.messages.size())}, {"after_count", qint64(after.messages.size())},
            {"draft_kept", editor->composer()->richState() == draft}};
        require(proof.write(QJsonDocument(evidence).toJson()) > 0, "the context installation proof could not save");
    }
    verify_set_owner_close([&](const media::StickerItem& source) { return open_context_set(source); },
        "quick-reply-sticker-context-set-owner-close.json");
    {
        const auto text = std::find_if(history->messages().begin(), history->messages().end(),
            [](const auto& item) { return !item.sticker; });
        require(text != history->messages().end(), "the non-sticker context fixture is missing");
        const auto expected_id = text->id;
        const auto previous_storage = reinterpret_cast<quintptr>(history->messages().constData());
        auto replacement = history->messages();
        replacement.detach();
        const auto refresh_done = std::make_shared<bool>(false);
        QTimer::singleShot(0, history,
            [history, messages = std::move(replacement), previous_storage, refresh_done]() mutable {
                *refresh_done = history->setMessages(std::move(messages))
                    && reinterpret_cast<quintptr>(history->messages().constData()) != previous_storage;
            });
        QPointer<QMenu> menu = context_menu(text->id);
        const auto retained_id = context_lifecycle.last().toObject().value("message").toString();
        require(*refresh_done && retained_id == expected_id,
            "the template context lost its requested ID across an actual history replacement");
        QFile refresh_proof(QDir(actions.output_directory).filePath("quick-reply-sticker-context-set-refresh.json"));
        require(refresh_proof.open(QIODevice::WriteOnly)
                && refresh_proof.write(QJsonDocument(QJsonObject{{"snapshot_replaced", *refresh_done},
                    {"expected_id", expected_id}, {"retained_id", retained_id}}).toJson()) > 0,
            "the template context refresh proof could not save");
        require(!menu->findChild<QAction*>("businessTemplateStickerSet"),
            "a non-sticker template context exposed a sticker set");
        menu->close();
        const auto message_id = template_sticker_message(sources.front());
        history->setMessageSelected(message_id, true);
        menu = context_menu(message_id);
        require(!menu->findChild<QAction*>("businessTemplateStickerSet"),
            "a multiselection context exposed a single sticker set");
        menu->close();
        history->clearSelection();
    }
    std::cout << "[ok ] desktop opened current template sticker sets from context, chose three canonical formats without extra selectors and rejected stale owners\n";
    for (std::size_t source_index = 0; source_index < sources.size(); ++source_index) {
        const auto& source = sources[source_index];
        const auto message_id = template_sticker_message(source);
        const auto draft = editor->composer()->richState();
        const auto before = actions.service->quick_reply(id.toStdString());
        const auto initial = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
        const auto current = actions.service->sticker_catalog_item(actions.actor, initial.scope, initial.revision, source.id);
        const auto original = actions.service->fetch_attachment(source.attachment_id);
        require(before.ok && initial.state == media::StickerCatalogState::Ready && current && original.ok,
            "the actual sticker favorite baseline is unavailable");
        const auto prefix = QString("quick-reply-sticker-favorite-%1").arg(source_index);
        QString visible_favorite_id;
        for (const bool enabled : {!current->favorite, current->favorite}) {
            auto* menu = context_menu(message_id);
            const QString label = enabled ? "Add to Favorites" : "Remove from Favorites";
            QPointer<QAction> favorite;
            require(wait_for([&] {
                for (auto* action : menu->actions()) {
                    if (action->text() == label && action->isEnabled()) {
                        favorite = action;
                        return true;
                    }
                }
                return false;
            }), "the actual template menu did not read current favorite state");
            require(!favorite->icon().isNull()
                    && favorite->property("nativeMenuIconKey").toString()
                        == (enabled ? "menu_favorite" : "menu_unfavorite"),
                "the template favorite action did not use its pinned source icon");
            require(menu->grab().save(QDir(actions.output_directory).filePath(
                prefix + (enabled ? "-add-menu.png" : "-remove-menu.png"))),
                "the actual sticker favorite menu capture failed");
            trigger(menu, label);
            require(wait_for([&] { return !page->property("templateStickerFavoriteBusy").toBool(); }),
                "the actual template sticker favorite update did not finish");
            const auto library = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
            const auto changed = actions.service->sticker_catalog_item(actions.actor, library.scope, library.revision, source.id);
            require(library.state == media::StickerCatalogState::Ready && changed && changed->favorite == enabled,
                "the real sticker favorite membership did not match the menu action");
            if (enabled) {
                const auto [selector, cell] = template_sticker_choice(page, *changed, true);
                require(cell && cell->property("stickerGroup").toInt() == int(media::StickerGroupKind::Favorites)
                        && cell->property("stickerLoaded").toBool(),
                    "the actual Favorites group did not decode the saved template sticker");
                visible_favorite_id = cell->property("stickerId").toString();
                const auto capture = selector->grab().toImage();
                const int probe = qRound(20 * capture.devicePixelRatio());
                require(capture.pixelColor(probe, probe).alpha() == 255
                        && capture.save(QDir(actions.output_directory).filePath(prefix + "-library.png")),
                    "the stable actual Favorites selector capture failed");
                selector->hide();
            }
            const auto after = actions.service->quick_reply(id.toStdString());
            require(after.ok && after.revision == before.revision && after.messages.size() == before.messages.size()
                    && editor->composer()->richState() == draft,
                "a favorite action mutated the independent template or draft");
            for (std::size_t index = 0; index < before.messages.size(); ++index) {
                require(after.messages[index].id == before.messages[index].id
                        && after.messages[index].text == before.messages[index].text
                        && after.messages[index].sticker == before.messages[index].sticker,
                    "a favorite action changed stored template message content");
            }
        }
        const auto restored = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
        const auto restored_item = actions.service->sticker_catalog_item(
            actions.actor, restored.scope, restored.revision, source.id);
        const auto retained = actions.service->fetch_attachment(source.attachment_id);
        require(restored_item && restored_item->favorite == current->favorite
                && restored.revision == initial.revision + 2 && retained.ok && retained.content == original.content
                && visible_favorite_id.toStdString() == source.id,
            "the favorite test did not restore source membership or preserve original bytes");
        QFile proof(QDir(actions.output_directory).filePath(prefix + ".json"));
        require(proof.open(QIODevice::WriteOnly), "the actual sticker favorite proof could not open");
        const QJsonObject evidence{{"id", QString::fromStdString(source.id)},
            {"library_id", visible_favorite_id}, {"actor", QString::fromStdString(actions.actor)},
            {"mime_type", QString::fromStdString(source.mime_type)},
            {"initial_favorite", current->favorite}, {"restored_favorite", restored_item->favorite},
            {"before_revision", qint64(initial.revision)}, {"after_revision", qint64(restored.revision)},
            {"template_revision", qint64(before.revision)}, {"size", qint64(original.content.size())},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(
                QByteArray(original.content.data(), qsizetype(original.content.size())), QCryptographicHash::Sha256).toHex())}};
        require(proof.write(QJsonDocument(evidence).toJson()) > 0, "the sticker favorite evidence could not save");
    }
    std::cout << "[ok ] desktop toggled template WebP TGS and WebM Favorites from fresh menus and decoded their actual Favorites cells\n";
    const auto add_template_gif = [&](const QString& message_id, const media::GifItem& source,
            const backend::AttachmentFetchResult& original, const QString& prefix) {
        const auto draft = editor->composer()->richState();
        const auto before = actions.service->quick_reply(id.toStdString());
        const auto initial = actions.service->gif_catalog_query({actions.actor, "", "", 1});
        require(before.ok && initial.state == media::GifState::Ready, "the GIF Add source is unavailable");
        auto* menu = context_menu(message_id);
        require(!menu->actions().isEmpty() && menu->actions().front()->text() == "Add to GIFs"
                && menu->actions().front()->property("nativeMenuIconKey").toString() == "menu_gif"
                && !menu->actions().front()->icon().isNull(), "the source GIF Add action/order/icon is missing");
        require(menu->grab().save(QDir(actions.output_directory).filePath(prefix + "-add-menu.png")),
            "the actual Add to GIFs menu capture failed");
        trigger(menu, "Add to GIFs");
        require(wait_for([&] { return !page->property("templateGifSaveBusy").toBool(); }),
            "the actual template GIF Add did not finish");
        const auto saved = actions.service->gif_catalog_query({actions.actor, "", "", 1});
        require(saved.state == media::GifState::Ready && saved.items.size() == initial.items.size() + 1
                && saved.revision == initial.revision + 1, "Add to GIFs did not create exactly one library copy");
        const auto copy = saved.items.front();
        const auto fetched = actions.service->fetch_attachment(copy.attachment_id);
        require(copy.saved && copy.id != source.id && copy.attachment_id != source.attachment_id
                && copy.filename == source.filename && copy.mime_type == source.mime_type
                && copy.document == source.document && fetched.ok && fetched.content == original.content,
            "the saved GIF was not an independent exact original copy");
        trigger(context_menu(message_id), "Add to GIFs");
        require(wait_for([&] { return !page->property("templateGifSaveBusy").toBool(); }),
            "the repeated GIF Add did not finish");
        const auto repeated = actions.service->gif_catalog_query({actions.actor, "", "", 1});
        const auto after = actions.service->quick_reply(id.toStdString());
        require(repeated.items == saved.items && repeated.revision == saved.revision
                && after.ok && after.revision == before.revision && after.messages.size() == before.messages.size()
                && editor->composer()->richState() == draft, "repeated Add toggled membership or mutated the template/draft");
        const auto [selector, cell] = template_gif_choice(page, copy, {});
        require(cell && cell->isVisible() && wait_for([&] {
            for (auto* item : selector->findChildren<QPushButton*>("gifCatalogItem")) {
                if (item->isVisible() && item->property("gifFrameNumber").toInt() < 1) {
                    return false;
                }
            }
            return true;
        }), "the actual saved GIF library did not render its visible entries");
        const auto rendered_cell = cell->grab().toImage();
        const int background_probe = qRound(5 * rendered_cell.devicePixelRatio());
        const auto library_background = rendered_cell.pixelColor(background_probe, background_probe);
        require(library_background == native_theme_color("emojiPanBg", Qt::white),
            "the rendered GIF library letterbox does not match the source theme background");
        const auto library_image = selector->grab().toImage();
        const int surface_probe = qRound(20 * library_image.devicePixelRatio());
        require(library_image.pixelColor(surface_probe, surface_probe).alpha() == 255
                && library_image.save(QDir(actions.output_directory).filePath(prefix + "-library.png")),
            "the actual saved GIF library capture failed");
        const auto visible_id = cell->property("gifId").toString();
        const auto visible_frames = cell->property("gifFrameNumber").toInt();
        selector->hide();
        require(editor->composer()->richState() == draft,
            "viewing the saved library consumed the independent template draft");
        QFile proof(QDir(actions.output_directory).filePath(prefix + "-add.json"));
        require(proof.open(QIODevice::WriteOnly), "the actual GIF library evidence could not open");
        const QJsonObject evidence{{"source", QString::fromStdString(source.id)},
            {"saved", QString::fromStdString(copy.id)}, {"mime_type", QString::fromStdString(copy.mime_type)},
            {"library_id", visible_id}, {"library_frames", visible_frames},
            {"library_background", library_background.name()},
            {"size", qint64(fetched.content.size())}, {"revision", qint64(saved.revision)},
            {"sha256", QString::fromLatin1(QCryptographicHash::hash(
                QByteArray(fetched.content.data(), qsizetype(fetched.content.size())), QCryptographicHash::Sha256).toHex())}};
        require(proof.write(QJsonDocument(evidence).toJson()) > 0, "the GIF library evidence could not save");
        return copy;
    };
    const auto remove_saved_gif = [&](const media::GifItem& copy) {
        const auto library = actions.service->gif_catalog_query({actions.actor, "", "", 1});
        require(library.state == media::GifState::Ready
                && actions.service->gif_catalog_set_saved(actions.actor, library.scope, library.revision, copy, false),
            "the test-owned saved GIF could not be removed through the existing library");
    };
    const auto context_save = [&](const QString& message_id, const media::AttachmentItem& attachment,
            const backend::AttachmentFetchResult& original, const QString& prefix, bool gif = false) {
        require(bool(actions.photo_viewer), "the private media viewer observation callback is missing");
        const auto source = actions.service->quick_reply(id.toStdString());
        const auto source_message = std::find_if(source.messages.begin(), source.messages.end(),
            [&](const auto& message) { return message.id == message_id.toStdString(); });
        require(source.ok && source_message != source.messages.end(), "the context-save source is missing");
        const bool sticker = bool(source_message->sticker);
        const auto source_unchanged = [&] {
            const auto after = actions.service->quick_reply(id.toStdString());
            if (!after.ok || after.revision != source.revision || after.messages.size() != source.messages.size()) {
                return false;
            }
            for (std::size_t index = 0; index < source.messages.size(); ++index) {
                const auto& before = source.messages[index];
                const auto& actual = after.messages[index];
                const bool same_spans = std::equal(actual.formatting.spans.begin(), actual.formatting.spans.end(),
                    before.formatting.spans.begin(), before.formatting.spans.end(), [](const auto& a, const auto& b) {
                        return a.offset == b.offset && a.length == b.length && a.tags == b.tags;
                    });
                const bool same_blocks = std::equal(actual.formatting.blocks.begin(), actual.formatting.blocks.end(),
                    before.formatting.blocks.begin(), before.formatting.blocks.end(), [](const auto& a, const auto& b) {
                        return a.position == b.position && a.length == b.length && a.tag == b.tag
                            && a.quote_id == b.quote_id;
                    });
                if (actual.id != before.id || actual.text != before.text || !same_spans || !same_blocks
                    || actual.sticker != before.sticker || actual.gif != before.gif || actual.photo != before.photo
                    || actual.file != before.file) {
                    return false;
                }
            }
            return true;
        };
        constexpr std::int64_t source_limit = 8LL * 1024 * 1024;
        const auto checked = checked_attachment_metadata(original, attachment.attachment_id,
            attachment.filename, attachment.mime_type, source_limit);
        require(checked && *checked == attachment, "the original context-save metadata does not match actual bytes");
        for (int fault = 0; fault < 6; ++fault) {
            auto altered = original;
            if (fault == 0) {
                altered.ok = false;
            } else if (fault == 1) {
                altered.attachment_id += "-wrong";
            } else if (fault == 2) {
                altered.filename += ".wrong";
            } else if (fault == 3) {
                altered.mime_type = "application/octet-stream";
            } else if (fault == 4) {
                ++altered.size_bytes;
            } else {
                altered.content.clear();
            }
            require(!checked_attachment_metadata(altered, attachment.attachment_id,
                        attachment.filename, attachment.mime_type, source_limit),
                "the shared context-save metadata check accepted an inconsistent fetch");
        }
        const auto downloads = [&] {
            QFile index(QDir(actions.output_directory).filePath("local-download-index.json"));
            if (!index.exists()) {
                return QJsonArray();
            }
            require(index.open(QIODevice::ReadOnly), "the actual local download index could not be read");
            const auto document = QJsonDocument::fromJson(index.readAll());
            require(document.isObject() && document.object().value("files").isArray(),
                "the actual local download index is malformed");
            QJsonArray rows;
            for (const auto& value : document.object().value("files").toArray()) {
                if (value.toObject().value("attachment").toString().toStdString() == attachment.attachment_id) {
                    rows.push_back(value);
                }
            }
            return rows;
        };
        const auto draft_before = editor->composer()->richState();
        const auto downloads_before = downloads();
        const auto extension = QFileInfo(QString::fromStdString(attachment.filename)).suffix();
        const auto cancelled_path = QDir(actions.output_directory).filePath(prefix + "-context-cancel." + extension);
        auto* menu = context_menu(message_id);
        const int save_index = sticker ? 2 : gif ? 1 : 0;
        if (sticker) {
            require(wait_for([&] {
                return menu->actions().size() > 1 && menu->actions()[0]->isEnabled()
                    && menu->actions()[1]->isEnabled();
            }), "the sticker context metadata did not finish loading before Save As");
        }
        require(menu->actions().size() >= save_index + 2
                    && (!gif || menu->actions()[0]->text() == "Add to GIFs")
                    && menu->actions()[save_index]->text() == "Save As..."
                    && menu->actions()[save_index + 1]->text() == "Copy Image",
            "the private media menu lost its Save As/Copy Image order");
        require(menu->actions()[save_index]->isEnabled()
                && !menu->actions()[save_index]->icon().isNull()
                && menu->actions()[save_index]->property("nativeMenuIconKey").toString()
                    == (sticker || gif ? "menu_download" : "menu_save_image"),
            "the media original Save As action is unavailable or lost its source icon");
        require(menu->grab().save(QDir(actions.output_directory).filePath(prefix + "-context-menu.png")),
            "the actual private media context menu capture failed");
        require(choose_template_path(page, cancelled_path, {}, [&] { trigger(menu, "Save As..."); }, false),
            "the actual private media context cancel dialog did not open");
        require(!QFileInfo::exists(cancelled_path) && downloads() == downloads_before
                    && editor->composer()->richState() == draft_before && !actions.photo_viewer()
                    && source_unchanged(),
            "cancelled media context save changed bytes, history, draft or viewer");
        const auto saved_path = QDir(actions.output_directory).filePath(prefix + "-context-saved." + extension);
        require(choose_template_path(page, saved_path, {}, [&] {
            trigger(context_menu(message_id), "Save As...");
        }) && wait_for([&] { return QFileInfo::exists(saved_path); }),
            "the actual private media context Save As did not finish");
        QFile saved(saved_path);
        require(saved.open(QIODevice::ReadOnly) && saved.readAll().toStdString() == original.content
                    && !actions.photo_viewer() && editor->composer()->richState() == draft_before
                    && source_unchanged(),
            "media context Save As changed original bytes/draft or opened a viewer");
        saved.close();
        const auto rows = downloads();
        require(rows.size() == 1, "context save did not record exactly one actual attachment key");
        const auto row = rows[0].toObject();
        require(row["origin"].toString() == "private-template"
                    && row["peer"].toString().toStdString() == actions.actor
                    && !row["account"].toString().isEmpty() && row["message_id"].toString().isEmpty()
                    && QFileInfo(row["path"].toString()).absoluteFilePath() == QFileInfo(saved_path).absoluteFilePath(),
            "media context save fabricated chat authority or lost its actual owner/path");
        // A later save may update this attachment key; preserve its actual current row.
        QFile proof(QDir(actions.output_directory).filePath(prefix + "-context-save.json"));
        require(proof.open(QIODevice::WriteOnly), "the actual media download row proof could not be written");
        proof.write(QJsonDocument(row).toJson());
        proof.close();
        auto* bubble = bubble_for(message_id);
        require(bubble, "the saved media source bubble disappeared");
        history->ensureWidgetVisible(bubble);
        if (gif) {
            require(wait_for([&] {
                bool source_visible = false;
                for (const auto& message : history->messages()) {
                    if (!message.gif) {
                        continue;
                    }
                    const auto* visible = bubble_for(message.id);
                    if (!visible || !QRect(visible->mapTo(history->viewport(), QPoint()), visible->size())
                            .intersects(history->viewport()->rect())) {
                        continue;
                    }
                    source_visible = source_visible || message.id == message_id;
                    const auto state = visible->property("templateGifState").toString();
                    if (history->media_frame(message.id).isNull() || (state != "playing" && state != "paused")) {
                        return false;
                    }
                }
                return source_visible;
            }), "the private GIF did not restore its real poster after Save As");
        }
        require(page->grab().save(QDir(actions.output_directory).filePath(prefix + "-context-saved-page.png")),
            "the actual media context save source capture failed");
    };
    const auto library_before_save = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
    require(library_before_save.state == media::StickerCatalogState::Ready,
        "the actual sticker library baseline is unavailable");
    for (std::size_t index = 0; index < sources.size(); ++index) {
        const auto& source = sources[index];
        const auto original = actions.service->fetch_attachment(source.attachment_id);
        const auto metadata = checked_attachment_metadata(original, source.attachment_id,
            source.filename, source.mime_type, 2LL * 1024 * 1024);
        require(metadata && std::uint64_t(metadata->size_bytes) == source.size_bytes,
            "the canonical sticker original metadata is inconsistent");
        context_save(template_sticker_message(source), *metadata, original,
            QString("quick-reply-sticker-original-%1").arg(index));
    }
    const auto library_after_save = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
    require(library_after_save.state == media::StickerCatalogState::Ready
            && library_after_save.scope == library_before_save.scope
            && library_after_save.revision == library_before_save.revision
            && library_after_save.groups == library_before_save.groups,
        "saving original stickers changed the actual account library");
    {
        const auto source = actions.service->quick_reply(id.toStdString());
        const auto draft = editor->composer()->richState();
        const QPointer<QMenu> menu = context_menu(template_sticker_message(sources.front()));
        QPointer<QAction> save;
        for (auto* action : menu->actions()) {
            if (action->text() == "Save As...") {
                save = action;
            }
        }
        require(save && save->isEnabled(), "the stale-owner Save As fixture is unavailable");
        const QPointer<QWidget> owner = page->parentWidget();
        page->reject();
        const bool survived = bool(save);
        const auto stale_path = QDir(actions.output_directory).filePath("quick-reply-sticker-stale.webp");
        require(owner && !choose_template_path(owner, stale_path, {}, [&] {
            if (save) {
                save->trigger();
            }
        }), "the closed template owner opened a new original-save picker");
        const auto after = actions.service->quick_reply(id.toStdString());
        require(survived && !QFileInfo::exists(stale_path) && after.ok
                && after.revision == source.revision && after.messages.size() == source.messages.size(),
            "the stale template save action did not survive or changed its source");
        open_existing();
        history = editor->history();
        require(editor->composer()->richState() == draft, "the stale save action changed the template draft");
    }
    std::cout << "[ok ] desktop cancelled and saved original template WebP TGS and WebM with unchanged library and rejected closed-owner save\n";
    trigger(context_menu(extra), nativeBusinessLabel("lng_context_delete_msg"));
    confirm("businessTemplateDeleteMessage");
    require(history->messages().size() == 4, "the native sticker deletion did not remove exactly one message");
    const auto first_id = history->messages().front().id;
    const auto* back = page->findChild<QToolButton*>("nativeSettingsBack");
    const auto* more = page->findChild<QToolButton*>("businessTemplateMore");
    require(back && more, "the normal template header controls are missing");
    const auto back_geometry = back->geometry();
    const auto more_geometry = more->geometry();
    trigger(context_menu(first_id), nativeBusinessLabel("lng_context_select_msg"));
    require(history->selectedMessageIds() == QStringList{first_id}, "the sticker bubble could not be selected");
    page->findChild<QToolButton*>("businessTemplateSelectionClear")->click();
    require(history->selectedMessageIds().empty(), "the native template selection did not clear");
    require(wait_for([&] {
        return back->isVisible() && more->isVisible() && back->geometry() == back_geometry
            && more->geometry() == more_geometry
            && !page->findChild<QToolButton*>("businessTemplateSelectionClear")->isVisible()
            && !page->findChild<QToolButton*>("businessTemplateSelectionDelete")->isVisible();
    }), "the template selection header did not finish its actual layout");
    require(wait_for([&] { return !history->sticker_frame(first_id).isNull(); }),
        "the saved WebP template did not decode");
    trigger(context_menu(first_id), "Copy Image");
    require(QApplication::clipboard()->image().convertToFormat(QImage::Format_ARGB32)
        == history->sticker_frame(first_id).convertToFormat(QImage::Format_ARGB32),
        "the sticker image did not copy from the shared player");

    auto stored = actions.service->quick_reply(id.toStdString());
    require(stored.ok && stored.messages.size() == 4 && stored.messages[0].sticker
        && stored.messages[1].text == "Template sticker text" && stored.messages[2].sticker
        && stored.messages[3].sticker, "the canonical mixed template is incomplete");
    QJsonArray frame_hashes;
    for (const int index : {0, 2, 3}) {
        const auto message_id = QString::fromStdString(stored.messages[index].id);
        QWidget* bubble = nullptr;
        for (auto* widget : history->findChildren<QWidget*>("templateMessageBubble")) {
            if (widget->property("templateMessageId").toString() == message_id) {
                bubble = widget;
            }
        }
        require(bubble, "the saved media template bubble is missing");
        history->ensureWidgetVisible(bubble);
        require(wait_for([&] { return !history->sticker_frame(message_id).isNull(); }),
            "the saved template sticker did not decode through the shared player");
        const auto first = history->sticker_frame(message_id).copy();
        if (index != 0) {
            require(wait_for([&] {
                const auto next = history->sticker_frame(message_id);
                return !next.isNull() && next != first;
            }), "the saved TGS/WebM template did not advance actual frames");
        }
        frame_hashes.append(QString::fromLatin1(QCryptographicHash::hash(
            QByteArrayView(reinterpret_cast<const char*>(first.constBits()), first.sizeInBytes()),
            QCryptographicHash::Sha256).toHex()));
        require(page->grab().save(QDir(actions.output_directory).filePath(
            "quick-reply-sticker-" + QString::number(index) + ".png")), "template screenshot failed");
    }
    const auto gif_source = template_gif_source(actions.service, actions.actor);
    const auto draft = editor->composer()->richState();
    const auto [gif_selector, gif_cell] = template_gif_choice(page, gif_source);
    require(gif_selector->grab().save(QDir(actions.output_directory).filePath("quick-reply-gif-selector.png")),
        "the actual template GIF selector capture failed");
    const QPointer<NativeEmojiPanel> selected_gif(gif_selector);
    gif_cell->click();
    require(wait_for([&] { return history->messages().size() == 5; }), "the template did not append its GIF");
    require(editor->composer()->richState() == draft, "the ordinary GIF choice consumed the independent draft");
    require(wait_for([&] { return !selected_gif || !selected_gif->isVisible(); }),
        "the template GIF selector did not hide");
    const auto gif_id = history->messages().back().id;
    const auto gif_asset = history->messages().back().gif;
    require(gif_asset && gif_asset->id != gif_source.id, "the template reused its source GIF identity");
    trigger(context_menu(gif_id), nativeBusinessLabel("lng_context_edit_msg"));
    NativeRichTextState caption;
    caption.text = "GIF template caption";
    caption.spans = {{0, 3, "**"}};
    editor->composer()->setRichState(caption);
    page->findChild<QPushButton*>("businessTemplateSend")->click();
    require(wait_for([&] { return history->messages().back().body == caption; }),
        "the native GIF caption edit did not reach its canonical template");
    require(history->messages().back().gif == gif_asset && editor->composer()->richState() == draft,
        "editing a GIF caption replaced its asset or lost the compose draft");

    // Exercise the selector's separate caption action, then remove exactly its additional message.
    const auto [caption_selector, caption_cell] = template_gif_choice(page, gif_source);
    caption_cell->customContextMenuRequested(caption_cell->rect().center());
    QPointer<QMenu> caption_menu;
    require(wait_for([&] {
        caption_menu = caption_selector->findChild<QMenu*>("gifCatalogMenu");
        return caption_menu && caption_menu->isVisible();
    }), "the GIF caption action menu did not open");
    trigger(caption_menu, "Send GIF with caption");
    require(wait_for([&] { return history->messages().size() == 6; }),
        "the GIF caption selection did not save its message");
    require(history->messages().back().body == draft && editor->composer()->text().isEmpty(),
        "the accepted GIF caption selection did not consume exactly its captured draft");
    const auto extra_gif_id = history->messages().back().id;
    trigger(context_menu(extra_gif_id), nativeBusinessLabel("lng_context_delete_msg"));
    confirm("businessTemplateDeleteMessage");
    require(history->messages().size() == 5, "the extra GIF caption message was not removed");
    editor->composer()->setRichState(draft);

    auto* gif_bubble = bubble_for(gif_id);
    require(gif_bubble, "the actual template GIF bubble is missing");
    history->ensureWidgetVisible(gif_bubble);
    require(wait_for([&] { return !history->media_frame(gif_id).isNull(); }),
        "the private template GIF did not decode");
    if (gif_bubble->property("templateGifState").toString() == "paused") {
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(20, 20),
            QPointF(gif_bubble->mapToGlobal(QPoint(20, 20))), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(gif_bubble, &press);
    }
    const auto first_gif_frame = history->media_frame(gif_id).copy();
    require(wait_for([&] {
        const auto next = history->media_frame(gif_id);
        return !next.isNull() && next != first_gif_frame;
    }), "the native template GIF did not advance real frames");
    require(page->grab().save(QDir(actions.output_directory).filePath("quick-reply-gif-caption.png")),
        "the actual template GIF caption capture failed");
    trigger(context_menu(gif_id), "Copy Image");
    require(!QApplication::clipboard()->image().isNull()
        && QApplication::clipboard()->image().size() == history->media_frame(gif_id).size(),
        "the decoded GIF image did not enter the clipboard");
    stored = actions.service->quick_reply(id.toStdString());
    require(stored.ok && stored.messages.size() == 5 && stored.messages.back().gif == gif_asset
        && stored.messages.back().text == "GIF template caption", "the canonical GIF caption is incomplete");
    const auto gif_original = actions.service->fetch_attachment(gif_asset->attachment_id);
    const auto gif_metadata = checked_attachment_metadata(gif_original, gif_asset->attachment_id,
        gif_asset->filename, gif_asset->mime_type, 8LL * 1024 * 1024);
    require(gif_metadata.has_value(), "the private GIFV original metadata is unavailable");
    context_save(gif_id, *gif_metadata, gif_original, "quick-reply-gif", true);
    const auto saved_gif = add_template_gif(gif_id, *gif_asset, gif_original, "quick-reply-gif");
    remove_saved_gif(saved_gif);

    const auto legacy_catalog = actions.service->gif_catalog_query({actions.actor, "legacy-selector", {}, 1});
    require(legacy_catalog.state == media::GifState::Ready, "the existing legacy GIF source is unavailable");
    const auto legacy_source = std::find_if(legacy_catalog.items.begin(), legacy_catalog.items.end(),
        [](const auto& item) { return item.mime_type == "image/gif" && media::valid_gif_item(item); });
    require(legacy_source != legacy_catalog.items.end(), "the earlier legacy image GIF fixture is missing");
    const auto [legacy_selector, legacy_cell] = template_gif_choice(page, *legacy_source, "legacy-selector");
    const QPointer<NativeEmojiPanel> selected_legacy(legacy_selector);
    legacy_cell->click();
    require(wait_for([&] {
        return history->messages().size() == 6 && (!selected_legacy || !selected_legacy->isVisible());
    }), "the temporary legacy image GIF template did not finish saving");
    const auto legacy_id = history->messages().back().id;
    const auto legacy_asset = history->messages().back().gif;
    require(legacy_asset && legacy_asset->id != legacy_source->id,
        "the private legacy GIF reused its source identity");
    trigger(context_menu(legacy_id), nativeBusinessLabel("lng_context_edit_msg"));
    editor->composer()->setText("Legacy GIF template caption");
    page->findChild<QPushButton*>("businessTemplateSend")->click();
    require(wait_for([&] { return history->messages().back().body.text == "Legacy GIF template caption"; })
                && history->messages().back().gif == legacy_asset && editor->composer()->richState() == draft,
        "the temporary legacy GIF caption replaced its bytes or lost the independent draft");
    const auto legacy_original = actions.service->fetch_attachment(legacy_asset->attachment_id);
    const auto legacy_metadata = checked_attachment_metadata(legacy_original, legacy_asset->attachment_id,
        legacy_asset->filename, legacy_asset->mime_type, 8LL * 1024 * 1024);
    require(legacy_metadata.has_value(), "the private legacy GIF original metadata is unavailable");
    context_save(legacy_id, *legacy_metadata, legacy_original, "quick-reply-legacy-gif", true);
    const auto saved_legacy = add_template_gif(legacy_id, *legacy_asset, legacy_original, "quick-reply-legacy-gif");
    trigger(context_menu(legacy_id), nativeBusinessLabel("lng_context_delete_msg"));
    confirm("businessTemplateDeleteMessage");
    require(wait_for([&] { return history->messages().size() == 5; })
                && editor->composer()->richState() == draft && history->messages().back().gif == gif_asset,
        "removing the temporary legacy GIF changed the canonical template or draft");
    const auto independent_legacy = actions.service->fetch_attachment(saved_legacy.attachment_id);
    require(independent_legacy.ok && independent_legacy.content == legacy_original.content
            && !actions.service->fetch_attachment(legacy_asset->attachment_id).ok,
        "template removal did not revoke the source independently of the saved GIF copy");
    remove_saved_gif(saved_legacy);
    std::cout << "[ok ] desktop added private GIFV and image GIF to the library without toggling or changing the template\n";
    std::cout << "[ok ] desktop cancelled and saved original private GIFV and image GIF from context menus without a viewer\n";
    const auto photo_asset = append_template_photo(page, editor, actions.service,
        actions.output_directory, "quick-reply-photo", "Photo template caption");
    const auto photo_id = history->messages().back().id;
    {
        const auto independent_draft = editor->composer()->richState();
        const auto original_caption = history->messages().back().body;
        QStringList fillers;
        auto* photo_send = page->findChild<QPushButton*>("businessTemplateSend");
        for (int index = 6; index < 20; ++index) {
            editor->composer()->setText("Temporary photo capacity " + QString::number(index));
            photo_send->click();
            require(wait_for([&] { return history->messages().size() == index + 1; }),
                "the actual photo capacity setup did not save its filler message");
            fillers.push_back(history->messages().back().id);
        }
        trigger(context_menu(photo_id), nativeBusinessLabel("lng_context_edit_msg"));
        require(editor->composer()->isVisible() && editor->composer()->isEnabled() && photo_send->isEnabled(),
            "photo caption editing was blocked by the twenty-message append limit");
        auto changed_caption = original_caption;
        changed_caption.text = "Photo caption at capacity";
        editor->composer()->setRichState(changed_caption);
        photo_send->click();
        require(wait_for([&] { return history->messages()[5].body == changed_caption; }),
            "the photo caption edit at capacity did not reach the actual template");
        require(history->messages().size() == 20 && history->messages()[5].photo == photo_asset,
            "editing a full template appended a message or changed its photo identity");
        QElapsedTimer layout_settled;
        layout_settled.start();
        require(wait_for([&] { return layout_settled.elapsed() >= 160; }),
            "the full-template edit layout did not settle");
        auto* edited_bubble = bubble_for(photo_id);
        require(edited_bubble, "the edited photo bubble disappeared at capacity");
        history->ensureWidgetVisible(edited_bubble);
        qApp->processEvents(QEventLoop::AllEvents, 20);
        require(page->grab().save(QDir(actions.output_directory).filePath("quick-reply-photo-capacity.png")),
            "the actual full-template photo caption capture failed");
        for (const auto& filler : fillers) {
            require(history->setMessageSelected(filler, true), "the capacity filler could not be selected");
        }
        page->findChild<QToolButton*>("businessTemplateSelectionDelete")->click();
        confirm("businessTemplateDeleteSelected");
        require(wait_for([&] { return history->messages().size() == 6; }),
            "the capacity cleanup removed original template messages or retained fillers");
        trigger(context_menu(photo_id), nativeBusinessLabel("lng_context_edit_msg"));
        editor->composer()->setRichState(original_caption);
        photo_send->click();
        require(wait_for([&] { return history->messages()[5].body == original_caption; }),
            "the original photo caption could not be restored through the native edit action");
        editor->composer()->setRichState(independent_draft);
        std::cout << "[ok ] desktop edited a photo at the twenty-message limit and retained its original media\n";
    }
    QApplication::clipboard()->clear();
    trigger(context_menu(photo_id), "Copy Image");
    require(wait_for([&] { return QApplication::clipboard()->image().size() == QSize(photo_asset.width, photo_asset.height); }),
        "Copy Image used the bounded thumbnail instead of the full photo bytes");
    stored = actions.service->quick_reply(id.toStdString());
    require(stored.ok && stored.messages.size() == 6 && stored.messages.back().photo == photo_asset,
        "the canonical mixed photo template is incomplete");
    {
        require(actions.photo_viewer && actions.viewer_image && actions.viewer_message && actions.viewer_rotation,
            "the actual template photo viewer adapter is missing");
        const auto original = actions.service->fetch_attachment(photo_asset.attachment_id);
        const auto pixels = QImage::fromData(QByteArray::fromStdString(original.content));
        require(original.ok && pixels.size() == QSize(photo_asset.width, photo_asset.height)
            && decode_owned_photo(photo_asset, original) == pixels,
            "the private photo decoder did not retain the original pixels");
        context_save(photo_id, media::photo_attachment_item(photo_asset), original, "quick-reply-photo");
        std::cout << "[ok ] desktop cancelled and saved original private photo from its context menu without a viewer\n";
        for (int fault = 0; fault < 7; ++fault) {
            auto altered = original;
            auto metadata = photo_asset;
            if (fault == 0) {
                altered.attachment_id += "-wrong";
            } else if (fault == 1) {
                altered.filename += ".wrong";
            } else if (fault == 2) {
                altered.mime_type = "image/jpeg";
            } else if (fault == 3) {
                ++altered.size_bytes;
            } else if (fault == 4) {
                altered.content.front() ^= 1;
            } else if (fault == 5) {
                ++metadata.width;
            } else {
                altered.ok = false;
            }
            require(decode_owned_photo(metadata, altered).isNull(),
                "a declared corrupt private photo response was accepted");
        }
        const auto navigation_photo = append_template_photo(page, editor, actions.service, actions.output_directory,
            "quick-reply-viewer-extra", "Extra viewer photo", QColor("#7253a8"));
        const auto navigation_fetched = actions.service->fetch_attachment(navigation_photo.attachment_id);
        const auto navigation_pixels = QImage::fromData(QByteArray::fromStdString(navigation_fetched.content));
        require(navigation_fetched.ok && !navigation_pixels.isNull() && navigation_pixels != pixels,
            "the real navigation photo must have distinct original pixels");
        const auto extra_id = history->messages().back().id;
        require(history->messages().size() == 7 && navigation_photo.id != photo_asset.id,
            "the real viewer navigation setup lost the original template");
        const auto open_photo = [&] {
            auto* bubble = bubble_for(photo_id);
            require(bubble, "the actual template photo bubble is missing");
            history->ensureWidgetVisible(bubble);
            const QPointF point(30, 30);
            const QPointF global(bubble->mapToGlobal(point.toPoint()));
            QMouseEvent press(QEvent::MouseButtonPress, point, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(bubble, &press);
            require(wait_for([&] { return actions.photo_viewer() && actions.viewer_message() == photo_id
                && actions.viewer_image() == pixels; }),
                "clicking the template photo did not open its original full image");
            return QPointer<QWidget>(actions.photo_viewer());
        };
        auto viewer = open_photo();
        require(viewer->grab().save(QDir(actions.output_directory).filePath("quick-reply-photo-viewer.png")),
            "the actual full-photo viewer capture failed");
        auto* next = viewer->findChild<QToolButton*>("viewerNext");
        auto* previous = viewer->findChild<QToolButton*>("viewerPrevious");
        require(next && previous && next->isVisible(), "the private photo collection has no navigation");
        next->click();
        require(wait_for([&] { return actions.viewer_message() == extra_id
            && actions.viewer_image() == navigation_pixels; }),
            "native Next did not select and load the second private photo");
        require(viewer->grab().save(QDir(actions.output_directory).filePath("quick-reply-photo-viewer-next.png")),
            "the distinct private photo navigation capture failed");
        previous->click();
        require(wait_for([&] { return actions.viewer_message() == photo_id && actions.viewer_image() == pixels; }),
            "native Previous did not recover the first original photo");
        viewer->findChild<QToolButton*>("viewerRotate")->click();
        require(actions.viewer_rotation() == 270 && actions.viewer_image() == pixels,
            "native viewer rotation changed original photo pixels or did not rotate");
        require(viewer->grab().save(QDir(actions.output_directory).filePath("quick-reply-photo-viewer-rotated.png")),
            "the actual rotated viewer capture failed");
        viewer->findChild<QToolButton*>("viewerMore")->click();
        auto* menu = viewer->findChild<QMenu*>("templatePhotoViewerMenu");
        require(menu && menu->actions().size() == 3, "the template viewer exposed unsupported chat actions");
        QApplication::clipboard()->clear();
        trigger(menu, "Copy");
        if (QGuiApplication::platformName() == "windows") {
            // Replay a delayed notification without a newer native clipboard operation.
            require(QMetaObject::invokeMethod(QApplication::clipboard(), "dataChanged", Qt::DirectConnection),
                "the delayed clipboard notification could not be replayed");
        }
        require(wait_for([&] { return QApplication::clipboard()->image() == pixels; }),
            "viewer Copy did not preserve the original full pixels after rotation");
        const auto saved_path = QDir(actions.output_directory).filePath("quick-reply-photo-viewer-saved.png");
        require(choose_template_path(viewer, saved_path, {}, [&] {
            viewer->findChild<QToolButton*>("viewerSave")->click();
        }) && wait_for([&] { return QFileInfo::exists(saved_path); }),
            "the actual private photo viewer Save As did not finish");
        QFile saved(saved_path);
        require(saved.open(QIODevice::ReadOnly) && saved.readAll().toStdString() == original.content,
            "the rotated viewer Save As changed the original PNG bytes");
        saved.close();
        viewer->close();
        require(wait_for([&] { return !actions.photo_viewer(); }), "the native viewer did not close");
        viewer = open_photo();
        // Removing the temporary photo advances the captured source revision.
        trigger(context_menu(extra_id), nativeBusinessLabel("lng_context_delete_msg"));
        confirm("businessTemplateDeleteMessage");
        require(wait_for([&] { return history->messages().size() == 6 && !actions.photo_viewer(); }),
            "source revision change did not close the stale template viewer");
        require(!actions.service->fetch_attachment(navigation_photo.attachment_id).ok
            && actions.service->fetch_attachment(photo_asset.attachment_id).ok,
            "viewer navigation cleanup retained the extra private bytes or removed the original");
        viewer = open_photo();
        page->reject();
        require(wait_for([&] { return !actions.photo_viewer(); }), "closing the source retained its private viewer");
        open_existing();
        history = editor->history();
        stored = actions.service->quick_reply(id.toStdString());
        require(stored.ok && stored.messages.size() == 6 && stored.messages.back().photo == photo_asset,
            "viewer actions changed the canonical template or its original photo");
        std::cout << "[ok ] desktop opened original private photo viewer, navigated, rotated, copied, saved and retired stale sources\n";
    }
    const auto file_asset = append_template_file(page, editor, actions.service,
        actions.output_directory, "quick-reply-file", "File template caption");
    const auto file_message_id = editor->history()->messages().back().id;
    const auto file_draft = editor->composer()->richState();
    trigger(context_menu(file_message_id), nativeBusinessLabel("lng_context_edit_msg"));
    NativeRichTextState edited_file_caption;
    edited_file_caption.text = "File template caption edited";
    edited_file_caption.spans = {{0, 4, "**"}};
    editor->composer()->setRichState(edited_file_caption);
    page->findChild<QPushButton*>("businessTemplateSend")->click();
    require(wait_for([&] { return editor->history()->messages().back().body == edited_file_caption; })
        && editor->history()->messages().back().file == file_asset && editor->composer()->richState() == file_draft,
        "the native file caption edit lost its media or independent draft");
    require(page->grab().save(QDir(actions.output_directory).filePath("quick-reply-file-template.png")),
        "the edited file template capture failed");
    stored = actions.service->quick_reply(id.toStdString());
    require(stored.ok && stored.messages.size() == 7 && stored.messages.back().file == file_asset,
        "the canonical mixed file template is incomplete");
    const auto before_send = actions.service->conversation_history_page(saved_peer, {}, 50);
    std::set<std::string> unchanged;
    for (const auto& chat : before_send.conversations) {
        for (const auto& message : chat.messages) {
            unchanged.insert(message.message_id);
        }
    }
    require(before_send.ok && unchanged == original_messages, "saving a template created hidden Saved messages");
    page->reject();
    open_existing();
    require(editor && editor->history()->messages().size() == 7
        && editor->composer()->text() == "Preserved unsent template note", "reopening lost template media or draft");
    actions.close_dialogs();
    actions.send_saved("/template_sticker", id);
    const auto after_send = actions.service->conversation_history_page(saved_peer, {}, 50);
    require(after_send.ok, "the sent sticker template history is unavailable");
    QJsonArray message_ids, attachment_ids, source_ids;
    QJsonObject gif_proof{{"source_id", QString::fromStdString(gif_source.attachment_id)},
        {"asset_id", QString::fromStdString(gif_asset->attachment_id)}};
    QJsonObject photo_proof, file_proof;
    std::vector<std::string> sticker_messages;
    std::size_t position = 0;
    for (const auto& chat : after_send.conversations) {
        for (const auto& message : chat.messages) {
            if (original_messages.contains(message.message_id)) {
                continue;
            }
            require(position < stored.messages.size(), "the native template sent unexpected extra messages");
            const auto& expected = stored.messages[position++];
            require(message.text == expected.text, "the native mixed template changed message order");
            message_ids.append(QString::fromStdString(message.message_id));
            if (expected.sticker) {
                const auto original = actions.service->fetch_attachment(expected.sticker->attachment_id);
                const auto cloned = actions.service->fetch_attachment(message.attachment_id);
                require(original.ok && cloned.ok && original.content == cloned.content
                    && message.attachment_id != expected.sticker->attachment_id
                    && message.document_media == expected.sticker->document,
                    "the native template lost canonical bytes or shared the source asset identity");
                attachment_ids.append(QString::fromStdString(message.attachment_id));
                source_ids.append(QString::fromStdString(expected.sticker->id));
                sticker_messages.push_back(message.message_id);
            } else if (expected.gif) {
                const auto original = actions.service->fetch_attachment(expected.gif->attachment_id);
                const auto cloned = actions.service->fetch_attachment(message.attachment_id);
                require(original.ok && cloned.ok && original.content == cloned.content
                    && message.attachment_id != expected.gif->attachment_id
                    && message.document_media == expected.gif->document && message.formatting.blocks.empty()
                    && message.formatting.spans.size() == 1 && message.formatting.spans[0].offset == 0
                    && message.formatting.spans[0].length == 3 && message.formatting.spans[0].tags == "**",
                    "the native GIF copy lost bytes, rich caption or independent identity");
                gif_proof["message_id"] = QString::fromStdString(message.message_id);
                gif_proof["attachment_id"] = QString::fromStdString(message.attachment_id);
            } else if (expected.photo) {
                require(message.formatting.spans.size() == 1 && message.formatting.spans.front().offset == 0
                    && message.formatting.spans.front().length == 5 && message.formatting.spans.front().tags == "**",
                    "the manual photo copy lost its actual rich caption");
                photo_proof = verify_template_photo_copy(actions.service, actions.service, message, *expected.photo,
                    QDir(actions.output_directory).filePath("quick-reply-photo-timeline.png"));
            } else if (expected.file) {
                require(message.formatting.spans.size() == 1 && message.formatting.spans.front().offset == 0
                    && message.formatting.spans.front().length == 4 && message.formatting.spans.front().tags == "**",
                    "the manual file copy lost its actual rich caption");
                file_proof = verify_template_file_copy(actions.service, actions.service, message, *expected.file,
                    QDir(actions.output_directory).filePath("quick-reply-file-timeline.png"));
            }
        }
    }
    require(position == 7, "the native shortcut did not send all mixed template messages");
    QPointer<BubbleListView> sent_view;
    for (const auto& message : sticker_messages) {
        require(wait_for([&] {
            const auto index = visible_message_index(message, sent_view);
            return index.isValid() && index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                && index.data(BubbleMessageModel::StickerLoadedRole).toBool();
        }), "the template batch sticker did not render in the real Saved timeline");
    }
    require(sent_view && sent_view->grab().save(QDir(actions.output_directory).filePath("quick-reply-sticker-timeline.png")),
        "the real sent-template timeline screenshot failed");
    verify_timeline_gif(gif_proof["message_id"].toString().toStdString(),
        QDir(actions.output_directory).filePath("quick-reply-gif-timeline.png"));
    list = actions.open_replies();
    open_existing();
    page->findChild<QToolButton*>("businessTemplateMore")->click();
    trigger(page->findChild<QMenu*>("businessTemplateMoreMenu"), nativeBusinessLabel("lng_context_delete_shortcut"));
    confirm("businessTemplateDeleteShortcut");
    require(!actions.service->quick_reply(id.toStdString()).ok, "the temporary sticker shortcut was not deleted");
    require(!actions.service->fetch_attachment(gif_asset->attachment_id).ok,
        "deleting the shortcut retained its private GIF asset");
    require(actions.service->fetch_attachment(gif_proof["attachment_id"].toString().toStdString()).ok,
        "deleting the shortcut removed its independent recipient copy");
    require(!actions.service->fetch_attachment(photo_asset.attachment_id).ok
        && actions.service->fetch_attachment(photo_proof["attachment_id"].toString().toStdString()).ok,
        "deleting the shortcut retained its private photo or removed the recipient copy");
    require(!actions.service->fetch_attachment(file_asset.attachment_id).ok
        && actions.service->fetch_attachment(file_proof["attachment_id"].toString().toStdString()).ok,
        "deleting the shortcut retained its private file or removed its independent copy");
    actions.close_dialogs();
    QFile proof(QDir(actions.output_directory).filePath("quick-reply-sticker-workflow.json"));
    require(proof.open(QIODevice::WriteOnly), "the measured template proof could not be written");
    proof.write(QJsonDocument(QJsonObject{{"shortcut_id", id}, {"saved_conversation", QString::fromStdString(saved_peer)},
        {"message_ids", message_ids}, {"attachment_ids", attachment_ids}, {"source_ids", source_ids},
        {"frame_sha256", frame_hashes}, {"gif", gif_proof}, {"photo", photo_proof}, {"file", file_proof}}).toJson());
    std::cout << "[ok ] desktop saved/reopened/played/copied/deleted real sticker templates and sent an ordered mixed batch\n";
    std::cout << "[ok ] desktop selected, captioned, reopened, animated and sent a real GIF template\n";
    std::cout << "[ok ] desktop saved, reopened, copied and sent a real photo template\n";
    std::cout << "[ok ] desktop saved, renamed, reopened, edited, downloaded and sent an original file template\n";
}

void run_real_sticker_workflow(const RealStickerWorkflow& actions) {
    refresh_fixture_factor();
    QPointer<NativeEmojiPanel> panel;
    const auto open = [&] {
        panel = actions.open_selector();
        require(panel, "the real sticker selector did not open");
        panel->setHoverEnabled(false);
        panel->resize(345, 320);
        auto* tabs = panel->findChild<QTabBar*>("emojiPanelTabs");
        require(tabs, "the real sticker selector tabs were missing");
        tabs->setCurrentIndex(1);
    };
    open();
    auto* stickers = panel->findChild<QWidget*>("nativeStickerCatalog");
    auto* search = panel->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
    require(stickers && search, "the real sticker selector controls were missing");
    const auto cells = [&] { return stickers->findChildren<QPushButton*>("stickerCatalogItem"); };
    const auto loaded = [&] { return cells().size() == 1 && cells().front()->property("stickerLoaded").toBool(); };
    const auto menu_for = [&](QPushButton* cell) {
        QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
            Q_ARG(QPoint, QPoint(10, 10)));
        auto* menu = cell->findChild<QMenu*>("stickerCatalogMenu");
        require(menu, "the real sticker context menu did not open");
        return QPointer<QMenu>(menu);
    };
    search->setPlainText("Desktop sticker library");
    require(wait_for(loaded), "the real sticker search result did not decode its WebP file");
    const auto identifier = cells().front()->property("stickerId").toString().toStdString();
    auto menu = menu_for(cells().front());
    auto* view_set = menu->findChild<QAction*>("stickerCatalogSet");
    require(view_set, "the real sticker context menu omitted View Pack");
    view_set->trigger();
    if (menu) {
        menu->close();
    }
    QPointer<QDialog> set_dialog;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            if (widget->objectName() == "stickerSetModal" && widget->isVisible()) {
                set_dialog = qobject_cast<QDialog*>(widget);
            }
        }
        return bool(set_dialog);
    }), "View Pack did not open its real service dialog");
    auto* install = set_dialog->findChild<QPushButton*>("stickerSetInstall");
    require(install && wait_for([&] { return install->isEnabled(); }), "the real set could not be installed");
    install->click();
    require(wait_for([&] { return install->isEnabled() && install->text() == "Remove Stickers"; }),
        "the installed sticker set was not read back from the service");
    install->click();
    require(wait_for([&] { return install->isEnabled() && install->text() == "Add stickers"; }),
        "the removed sticker set remained installed");
    set_dialog->reject();
    open();
    require(wait_for(loaded), "the selector did not recover after its set dialog closed");
    menu = menu_for(cells().front());
    auto* favorite = menu->findChild<QAction*>("stickerCatalogFavorite");
    require(favorite, "the real sticker favorite action was missing");
    favorite->trigger();
    if (menu) {
        menu->close();
    }
    search->clear();
    require(wait_for(loaded), "the saved real sticker favorite was not rendered");
    require(panel->grab().save(QDir(actions.output_directory).filePath("real-sticker-library.png")),
        "the real sticker selector screenshot failed");
    auto observer = backend::make_backend("project");
    require(observer && observer->connect(actions.host, actions.port)
        && observer->login_with_two_factor(actions.username, actions.password,
            "desktop-sticker-second-device", current_fixture_factor(actions.two_factor_code)).ok,
        "the second sticker device could not sign in");
    const auto saved = observer->sticker_catalog_query({actions.actor, {}, {}, {}, 1});
    require(saved.state == media::StickerCatalogState::Ready
        && observer->sticker_catalog_action({actions.actor, saved.scope, identifier, saved.revision,
            media::StickerActionKind::SetFavorite, false}).status == media::StickerActionStatus::Applied,
        "the second device could not remove the sticker favorite");
    auto* state = stickers->findChild<QLabel*>("stickerCatalogState");
    require(state && wait_for([&] {
        return cells().empty() && state->isVisible() && state->text() == "No stickers found";
    }), "the open sticker selector did not refresh the second device's removal");
    search->setPlainText("Desktop sticker library");
    require(wait_for(loaded), "the real sticker search did not recover after favorite removal");
    const auto expected = actions.service->fetch_attachment(identifier);
    require(expected.ok, "the selected real sticker file became unavailable");
    cells().front()->click();
    require(wait_for([&] { return actions.uploads_idle() && !actions.uploaded_attachment().empty(); }),
        "clicking the real sticker did not send its document to the service");
    const auto uploaded = actions.service->fetch_attachment(actions.uploaded_attachment());
    require(uploaded.ok && uploaded.mime_type == "image/webp" && uploaded.content == expected.content,
        "the sent real sticker bytes changed during upload");
    const auto sent_history = actions.service->conversation_history_page(actions.peer, {}, 50);
    std::string sent_message_id;
    std::optional<media::DocumentMedia> sent_document;
    for (const auto& conversation : sent_history.conversations) {
        if (conversation.conversation_id != actions.peer) {
            continue;
        }
        for (const auto& message : conversation.messages) {
            if (message.attachment_id == actions.uploaded_attachment()) {
                sent_message_id = message.message_id;
                sent_document = message.document_media;
            }
        }
    }
    require(sent_history.ok && !sent_message_id.empty(), "the sent sticker history is unavailable");
    static_assert(BubbleMessageModel::DocumentAvailableRole == BubbleMessageModel::ChecklistMessageRole + 1);
    QPointer<BubbleListView> timeline;
    require(wait_for([&] {
        for (auto* widget : QApplication::allWidgets()) {
            auto* view = qobject_cast<BubbleListView*>(widget);
            if (!view || !view->isVisible()) {
                continue;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString().toStdString() != sent_message_id) {
                    continue;
                }
                timeline = view;
                view->scrollTo(index);
                return index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                    && index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                    && !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool()
                    && index.data(BubbleMessageModel::MediaDimensionsRole).toSize() == QSize(64, 64);
            }
        }
        return false;
    }), "the sent service sticker did not decode in the actual chat timeline");
    require(timeline && timeline->grab().save(QDir(actions.output_directory).filePath("real-sticker-timeline.png")),
        "the real sticker timeline screenshot failed");
    require(sent_document.has_value(), "the sent sticker lost its document attributes");
    DesktopChatStore signal_store;
    signal_store.set_account_scope("sticker-signal-lifetime-regression");
    signal_store.set_current_user(actions.actor);
    signal_store.apply_sync(sent_history);
    signal_store.set_selected_conversation(actions.peer);
    QPointer<BubbleListView> signal_view(new BubbleListView);
    signal_view->setStore(&signal_store, actions.actor);
    QObject::connect(signal_view->model(), &QAbstractItemModel::dataChanged, qApp, [signal_view] {
        delete signal_view.data();
    });
    QPixmap signal_frame(64, 64);
    signal_frame.fill(Qt::transparent);
    signal_view->set_sticker_frame(QString::fromStdString(sent_message_id),
        QString::fromStdString(actions.uploaded_attachment()), *sent_document, signal_frame);
    require(!signal_view, "the sticker data-change lifetime regression did not close its test view");
    for (const bool include_stickers : {true, false}) {
        ChatExportOptions options;
        options.destination = actions.output_directory;
        options.title = "Sticker export classification";
        options.html = false;
        options.json = true;
        options.media_mask = include_stickers ? exports::media::sticker : exports::media::photo;
        options.max_attachment_size = 8 * exports::mebibyte;
        const auto exported = export_chat_history(*actions.service, actions.peer, options, std::atomic_bool(false));
        require(exported.error.isEmpty() && !exported.directory.isEmpty(),
            "the real sticker history could not be exported");
        QFile manifest(QDir(exported.directory).filePath("result.json"));
        require(manifest.open(QIODevice::ReadOnly), "the sticker history export manifest is missing");
        bool found = false;
        for (const auto& value : QJsonDocument::fromJson(manifest.readAll()).object()["messages"].toArray()) {
            const auto message = value.toObject();
            const auto attachment = message["attachment"].toObject();
            if (message["id"].toString().toStdString() != sent_message_id) {
                continue;
            }
            found = true;
            const auto file = attachment["file"];
            require(include_stickers ? file.isString() && file.toString().endsWith(".webp") : file.isNull(),
                "the export selected a real sticker as a photo or omitted it from stickers");
            if (include_stickers) {
                QFile media_file(QDir(exported.directory).filePath(file.toString()));
                require(media_file.open(QIODevice::ReadOnly) && media_file.readAll().toStdString() == expected.content,
                    "the exported real sticker file differs from its service bytes");
            }
        }
        require(found, "the sent sticker is absent from the exported history");
    }
    const auto shared = actions.service->shared_media_page(actions.peer, "media", 0, 100);
    require(shared.ok && std::none_of(shared.entries.begin(), shared.entries.end(), [&](const auto& entry) {
        return entry.attachment_id == actions.uploaded_attachment() || entry.filename == "smile.webp";
    }), "a sent sticker leaked into the shared photos/videos directory");
    require(wait_for([&] {
        const auto recent = actions.service->sticker_catalog_query({actions.actor, {}, {}, {}, 2});
        return recent.state == media::StickerCatalogState::Ready
            && std::any_of(recent.groups.begin(), recent.groups.end(), [&](const auto& group) {
                return group.kind == media::StickerGroupKind::Recent && !group.items.empty()
                    && group.items.front().id == identifier;
            });
    }), "the queued sticker selection was not persisted in Recent");
    observer->disconnect();

    const auto animated_page = actions.service->sticker_catalog_query(
        {actions.actor, "Desktop animated stickers", {}, {}, 3});
    std::vector<media::StickerItem> animated_items;
    for (const auto& group : animated_page.groups) {
        animated_items.insert(animated_items.end(), group.items.begin(), group.items.end());
    }
    require(animated_page.state == media::StickerCatalogState::Ready && animated_items.size() == 2,
        "the real animated sticker fixture catalogue is incomplete");
    require(std::count_if(animated_items.begin(), animated_items.end(), [](const auto& item) {
        return item.mime_type == "application/x-tgsticker";
    }) == 1 && std::count_if(animated_items.begin(), animated_items.end(), [](const auto& item) {
        return item.mime_type == "video/webm";
    }) == 1, "the real fixture must cover both TGS and WebM sticker formats");
    for (const auto& item : animated_items) {
        panel = actions.open_selector();
        require(panel, "the animated service sticker selector did not open");
        panel->setHoverEnabled(false);
        panel->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(1);
        auto* animated_panel = panel->findChild<QWidget*>("nativeStickerCatalog");
        auto* animated_search = panel->findChild<NativeTaggedTextEdit*>("stickerPanelSearch");
        require(animated_panel && animated_search, "the animated sticker selector controls are missing");
        animated_search->setPlainText("Desktop animated stickers");
        QPointer<QPushButton> selected;
        require(wait_for([&] {
            for (auto* cell : animated_panel->findChildren<QPushButton*>("stickerCatalogItem")) {
                if (cell->property("stickerId").toString().toStdString() == item.id
                    && cell->property("stickerLoaded").toBool()) {
                    selected = cell;
                    return true;
                }
            }
            return false;
        }), "the service TGS/WebM sticker did not decode in the selector");
        const auto original = actions.service->fetch_attachment(item.attachment_id);
        std::set<std::string> previous_attachments;
        const auto previous_history = actions.service->conversation_history_page(actions.peer, {}, 50);
        require(previous_history.ok, "the animated sticker history baseline is unavailable");
        for (const auto& conversation : previous_history.conversations) {
            for (const auto& message : conversation.messages) {
                previous_attachments.insert(message.attachment_id);
            }
        }
        std::string attachment;
        selected->click();
        require(wait_for([&] {
            if (!actions.uploads_idle()) {
                return false;
            }
            const auto history = actions.service->conversation_history_page(actions.peer, {}, 50);
            if (!history.ok) {
                return false;
            }
            for (const auto& conversation : history.conversations) {
                if (conversation.conversation_id != actions.peer) {
                    continue;
                }
                for (const auto& message : conversation.messages) {
                    if (message.sender_user_id == actions.actor && message.mime_type == item.mime_type
                        && message.document_media == item.document && message.filename == item.filename
                        && !message.attachment_id.empty() && !previous_attachments.contains(message.attachment_id)) {
                        attachment = message.attachment_id;
                        return true;
                    }
                }
            }
            return false;
        }), "the animated sticker selection did not complete a real service upload");
        const auto transferred = actions.service->fetch_attachment(attachment);
        require(original.ok && transferred.ok && transferred.mime_type == item.mime_type
            && transferred.content == original.content, "the animated sticker send changed its original bytes");
        const auto animated_index = [&] {
            if (timeline) {
                for (int row = 0; row < timeline->model()->rowCount(); ++row) {
                    const auto index = timeline->model()->index(row, 0);
                    if (index.data(BubbleMessageModel::AttachmentIdRole).toString().toStdString() == attachment) {
                        timeline->scrollTo(index);
                        return index;
                    }
                }
            }
            return QModelIndex{};
        };
        require(wait_for([&] {
            const auto index = animated_index();
            return index.isValid() && index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                && index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                && !index.data(BubbleMessageModel::AnimatedDocumentRole).toBool();
        }), "the sent TGS/WebM sticker did not decode in the actual chat timeline");
        const auto frame_hash = [&] {
            const auto frame = animated_index().data(BubbleMessageModel::ThumbnailRole)
                .value<QPixmap>().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
            return QCryptographicHash::hash(QByteArray(reinterpret_cast<const char*>(frame.constBits()),
                frame.sizeInBytes()), QCryptographicHash::Sha256);
        };
        const auto first_frame = frame_hash();
        require(wait_for([&] {
            return animated_index().data(BubbleMessageModel::StickerLoadedRole).toBool()
                && frame_hash() != first_frame;
        }),
            "the real service TGS/WebM chat sticker remained on a static poster");
    }
    require(timeline && timeline->grab().save(QDir(actions.output_directory).filePath("real-animated-sticker-timeline.png")),
        "the real animated sticker timeline screenshot failed");
    std::cout << "[ok ] desktop sent and animated real service TGS and WebM stickers in the chat timeline\n";

    const auto legacy_gif = QByteArray::fromBase64(
        "R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7");
    require(actions.service->send_attachment(actions.peer, "", "legacy-selector.gif", "image/gif",
        legacy_gif.toStdString()).ok, "the legacy image GIF source could not be uploaded");
    panel = actions.open_selector();
    require(panel, "the legacy GIF selector did not open");
    panel->setHoverEnabled(false);
    panel->findChild<QTabBar*>("emojiPanelTabs")->setCurrentIndex(2);
    auto* gifs = panel->findChild<QWidget*>("nativeGifCatalog");
    auto* gif_search = panel->findChild<NativeTaggedTextEdit*>("gifPanelSearch");
    require(gifs && gif_search, "the legacy GIF selector controls were missing");
    gif_search->setPlainText("legacy-selector");
    require(wait_for([&] { return gifs->findChildren<QPushButton*>("gifCatalogItem").size() == 1; }),
        "the real service did not return the legacy GIF result");
    auto* cell = gifs->findChildren<QPushButton*>("gifCatalogItem").front();
    QMetaObject::invokeMethod(cell, "customContextMenuRequested", Qt::DirectConnection,
        Q_ARG(QPoint, QPoint(10, 10)));
    QPointer<QMenu> gif_menu(cell->findChild<QMenu*>("gifCatalogMenu"));
    auto* save = gif_menu ? gif_menu->findChild<QAction*>("gifCatalogSave") : nullptr;
    require(save, "the legacy image GIF context menu omitted Add to GIFs");
    save->trigger();
    if (gif_menu) {
        gif_menu->close();
    }
    media::GifPage saved_gif;
    require(wait_for([&] {
        saved_gif = actions.service->gif_catalog_query({actions.actor, {}, {}, 1});
        return saved_gif.state == media::GifState::Ready && saved_gif.items.size() == 1
            && saved_gif.items.front().filename == "legacy-selector.gif" && saved_gif.items.front().saved;
    }), "the legacy GIF favorite was not persisted by the selector");
    require(actions.service->gif_catalog_set_saved(actions.actor, saved_gif.scope, saved_gif.revision,
        saved_gif.items.front(), false), "the legacy GIF favorite could not be removed");
    std::cout << "[ok ] desktop saved and removed a legacy image GIF through the real selector\n";
}
}
