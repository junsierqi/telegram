#include "app_desktop/tests/business_bots_smoke.h"

#include "app_desktop/design_tokens.h"
#include "app_desktop/bubble_list_view.h"
#include "app_desktop/desktop_business.h"
#include "app_desktop/desktop_peer_qr.h"
#include "app_desktop/desktop_widgets.h"
#include "app_desktop/emoji/native_sticker_panel.h"
#include <QTabBar>
#include <QApplication>
#include <QAbstractAnimation>
#include <QCheckBox>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGlyphRun>
#include <QTextLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QImage>
#include <QIdentityProxyModel>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMenu>
#include <QAction>
#include <QMouseEvent>
#include <QPointer>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextCursor>
#include <QTextBrowser>
#include <QTextDocument>
#include <QThread>
#include <QToolButton>
#include <iostream>
#include <stdexcept>
#include <utility>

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

bool animations_finished(QWidget* owner) {
    for (auto* animation : owner->findChildren<QAbstractAnimation*>()) {
        if (animation->duration() >= 0 && animation->loopCount() != -1
            && animation->state() == QAbstractAnimation::Running) {
            return false;
        }
    }
    return true;
}

void click(QWidget* widget, QPoint position = QPoint(-1, -1)) {
    require(widget && widget->isVisible() && widget->isEnabled(), "Actual bot control unavailable");
    require(wait_for([&] { return animations_finished(widget->window()); }), "Native bot controls did not settle");
    for (auto* ancestor = widget->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
        if (auto* scroll = qobject_cast<QScrollArea*>(ancestor)) {
            scroll->ensureWidgetVisible(widget);
        }
    }
    qApp->processEvents();
    const auto point = position.x() < 0 ? widget->rect().center() : position;
    for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent event(type, point, widget->mapToGlobal(point), Qt::LeftButton,
            type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    }
}

struct RecipientGeometry {
    bool ready = true;
    QJsonArray sections;
};

QJsonObject rectangle_json(const QRect& rectangle) {
    return {{"x", rectangle.x()}, {"y", rectangle.y()},
        {"width", rectangle.width()}, {"height", rectangle.height()}};
}

RecipientGeometry recipient_geometry(QWidget* host) {
    RecipientGeometry result;
    for (auto* help : host->findChildren<QLabel*>("businessBotRecipientsAbout")) {
        if (!help->isVisible()) {
            continue;
        }
        auto* parent = help->parentWidget();
        auto* selector = parent->findChild<QWidget*>("businessRecipients", Qt::FindDirectChildrenOnly);
        if (!selector || !selector->isVisible()) {
            result.ready = false;
            continue;
        }
        const QRect selector_bounds(selector->mapTo(parent, QPoint()), selector->size());
        const QRect help_bounds(help->mapTo(parent, QPoint()), help->size());
        QJsonArray rows;
        result.ready = result.ready && selector_bounds.width() > 0 && help_bounds.width() > 0
            && selector_bounds.bottom() < help_bounds.top();
        for (auto* widget : selector->findChildren<QWidget*>()) {
            if (auto* row = dynamic_cast<NativeBusinessRecipientRow*>(widget);
                row && row->isVisibleTo(selector)) {
                const QRect bounds(row->mapTo(parent, QPoint()), row->size());
                rows.append(rectangle_json(bounds));
                result.ready = result.ready && selector_bounds.contains(bounds)
                    && bounds.bottom() < help_bounds.top();
            }
        }
        result.sections.append(QJsonObject{{"selector", rectangle_json(selector_bounds)},
            {"help", rectangle_json(help_bounds)}, {"rows", rows}});
    }
    return result;
}

void capture_business_host(QWidget* host, const QDir& directory, const QString& name,
        const std::function<bool()>& ready = [] { return true; }) {
    RecipientGeometry geometry;
    require(wait_for([&] {
        qApp->processEvents();
        geometry = recipient_geometry(host);
        return animations_finished(host) && geometry.ready && ready();
    }), "Actual bot capture did not reach its visible settled state");
    // Check after queued refreshes, then grab without another event turn that
    // could rebuild the page between the visibility check and the image.
    require(host->grab().save(directory.filePath(name + ".png")), "Original bot capture failed");
    QFile original(directory.filePath(name + ".png"));
    require(original.open(QIODevice::ReadOnly), "Original bot image cannot be read");
    QJsonObject witness{{"image", name + ".png"}, {"ready", geometry.ready},
        {"image_sha256", QString::fromLatin1(QCryptographicHash::hash(
            original.readAll(), QCryptographicHash::Sha256).toHex())},
        {"coordinate_space", "common-parent-logical-pixels"}, {"sections", geometry.sections}};
    QFile output(directory.filePath(name + "-geometry.json"));
    require(output.open(QIODevice::WriteOnly)
        && output.write(QJsonDocument(witness).toJson()) > 0, "Bot geometry witness cannot be saved");
}

bool status_visible(QDialog* page, QLabel* label) {
    return page && label && label->isVisibleTo(page)
        && page->rect().contains(QRect(label->mapTo(page, QPoint()), label->size()));
}

void leave_page(QDialog* page) {
    auto* back = page ? page->findChild<QToolButton*>("nativeSettingsBack") : nullptr;
    // Direct links have no modal history. Use the actual visible Close control.
    click(back && back->isVisible() ? back : page->findChild<QToolButton*>("nativeSettingsClose"));
}

QDialog* visible_dialog(const char* name) {
    for (auto* widget : QApplication::allWidgets()) {
        if (widget->objectName() == QLatin1String(name) && widget->isVisible()) {
            return qobject_cast<QDialog*>(widget);
        }
    }
    return nullptr;
}

void verify_business_bot_edits(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    const bool read_only = scenario == "read-only";
    require(actions.open_text_editor && actions.compose_text && actions.messages
        && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual text edit adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Text edit checkpoint failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual text edit SDK checkpoint missing");
    };
    const auto capture = [&](const QString& name) { capture_business_host(actions.host, directory, name); };
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
            return reply && reply->isEnabled() && page->findChild<QPushButton*>("businessBotSelected");
        }), "Actual edit settings did not load");
        return page;
    };
    const auto capability = QStringLiteral("Text message edit events are enabled.");
    QPointer<QDialog> page(open_settings());
    auto* status = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    if (scenario == "legacy") {
        require(status && status->text().contains("enable text message edit events")
            && !status->text().contains(capability), "Legacy connection silently acquired edit events");
        capture("edit-legacy-pending");
        signal("edit-legacy-ready");
        await("edit-legacy-checked");
    } else {
        require(status && status->text().contains(capability), "Current edit capability missing");
        capture("edit-initial-settings");
    }
    auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    if (!reply->isVisible()) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
    }
    require(wait_for([&] { return reply->isVisible() && reply->isEnabled(); })
        && reply->isChecked() == read_only, "Actual edit configuration fixture differs");
    click(reply);
    require(reply->isChecked() == !read_only, "Actual edit configuration did not change");
    leave_page(page);
    if (scenario == "save-failure") {
        require(wait_for([&] {
            auto* error = page ? page->findChild<QLabel*>("businessBotError") : nullptr;
            return page && page->isVisible() && reply->isEnabled() && reply->isChecked()
                && error && !error->text().isEmpty() && status_visible(page, error);
        }), "Failed edit configuration lost its actionable draft");
        capture("edit-save-failure");
        leave_page(page);
    }
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual edit configuration did not save");
    page = open_settings();
    status = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    require(status && status->text().contains(capability)
        && !status->text().contains("enable text message edit events")
        && page->findChild<QCheckBox*>("businessBotPermission_2")->isChecked() == !read_only,
        "Reopened edit settings differ from authoritative consent");
    capture("edit-active-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Unchanged edit settings did not close");
    actions.select_chat(true);
    signal("edit-active-ready");
    await("edit-target-ready");
    QFile target_file(directory.filePath("edit-target.json"));
    require(target_file.open(QIODevice::ReadOnly), "Actual edit target missing");
    const auto target = QJsonDocument::fromJson(target_file.readAll()).object();
    const auto message_id = target.value("message_id").toString();
    const auto find_message = [&]() -> QModelIndex {
        auto* model = actions.messages->model();
        for (int row = 0; model && row < model->rowCount(); ++row) {
            const auto index = model->index(row, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == message_id) return index;
        }
        return {};
    };
    require(!message_id.isEmpty() && wait_for([&] {
        const auto index = find_message();
        return index.isValid() && index.data(BubbleMessageModel::TextRole).toString()
            == target.value("original_text").toString();
    }), "Actual owner edit target did not reach the timeline");
    QPointer<NativeTaggedTextEdit> editor(qobject_cast<NativeTaggedTextEdit*>(
        actions.open_text_editor(message_id, parameters.value("draft").toString())));
    require(editor && editor->isVisible() && editor->objectName() == "composerInput"
        && editor->toPlainText() == target.value("original_text").toString(),
        "Actual native Edit entry did not load the canonical text");
    editor->setPlainText(parameters.value("edited_text").toString());
    capture("edit-before-submit");
    auto* send = actions.host->findChild<QPushButton*>("composerSend");
    require(send && send->isVisible() && send->isEnabled(), "Actual edit Send control unavailable");
    click(send);
    const auto ready = [&] {
        const auto index = find_message();
        if (!index.isValid() || index.data(BubbleMessageModel::TextRole).toString()
                != parameters.value("edited_text").toString()
                || !index.data(BubbleMessageModel::EditedRole).toBool()
                || actions.compose_text() != parameters.value("draft").toString()) return false;
        actions.messages->scrollTo(index, QAbstractItemView::PositionAtCenter);
        return actions.messages->viewport()->rect().intersects(actions.messages->visualRect(index));
    };
    capture_business_host(actions.host, directory, "edit-after-submit", ready);
    QFile witness(directory.filePath("edit-frame.json"));
    require(witness.open(QIODevice::WriteOnly) && witness.write(QJsonDocument(QJsonObject{
        {"message_id", message_id}, {"edited_text", parameters.value("edited_text")},
        {"draft_preserved", true}, {"edited_role", true}, {"actual_ui_submit", true}}).toJson()) > 0,
        "Actual native edit witness missing");
    signal("edit-ui-submitted");
    await("edit-sdk-checked");
}

} // namespace

void verify_hidden_media_text(QListView* view, const QModelIndex& target, const QDir& directory,
                             const QString& probe_name) {
    class EmptyMediaText final : public QIdentityProxyModel {
    public:
        explicit EmptyMediaText(const QModelIndex& target) : target_(target) {
        }
        QVariant data(const QModelIndex& index, int role) const override {
            if (role == BubbleMessageModel::TextRole && mapToSource(index) == target_) {
                return QString();
            }
            return QIdentityProxyModel::data(index, role);
        }
    private:
        QModelIndex target_;
    } empty_text(target);
    empty_text.setSourceModel(view->model());
    const auto control = empty_text.mapFromSource(target);
    const auto raw_text = target.data(BubbleMessageModel::TextRole).toString();
    const auto render = [&](const QModelIndex& index, int width) {
        QStyleOptionViewItem option;
        option.initFrom(view);
        option.widget = view;
        option.rect = QRect(0, 0, width, 500);
        option.rect.setHeight(view->itemDelegate()->sizeHint(option, index).height());
        QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        view->itemDelegate()->paint(&painter, option, index);
        return image;
    };
    const auto actual = render(target, view->viewport()->width());
    const auto empty = render(control, view->viewport()->width());
    require(directory.mkdir(probe_name), "Media body probe directory unavailable");
    const QDir probe(directory.filePath(probe_name));
    require(actual.save(probe.filePath("actual.png")) && empty.save(probe.filePath("empty-control.png")),
        "Original media delegate images unavailable");
    const bool same_size = actual.size() == empty.size();
    const bool same_pixels = actual == empty;
    const bool text_preserved = target.data(BubbleMessageModel::TextRole).toString() == raw_text;
    QJsonArray widths;
    bool widths_match = true;
    for (const int width : {160, 320, view->viewport()->width()}) {
        const auto sized_actual = render(target, width);
        const auto sized_empty = render(control, width);
        const bool matches = sized_actual == sized_empty;
        widths_match = widths_match && matches;
        widths.append(QJsonObject{{"width", width}, {"same_size", sized_actual.size() == sized_empty.size()},
            {"same_pixels", matches}});
    }
    QFile witness(probe.filePath("proof.json"));
    require(witness.open(QIODevice::WriteOnly) && witness.write(QJsonDocument(QJsonObject{
        {"raw_text", raw_text}, {"raw_text_preserved", text_preserved},
        {"actual_height", actual.height()}, {"empty_height", empty.height()},
        {"same_size", same_size}, {"same_pixels", same_pixels},
        {"widths", widths}, {"widths_match", widths_match},
        {"attachment_id", target.data(BubbleMessageModel::AttachmentIdRole).toString()}}).toJson()) > 0,
        "Media body probe witness unavailable");
    require(same_size && same_pixels && text_preserved && widths_match,
        "Hidden media raw text changes native geometry or pixels");
}

bool sticker_frame_matches(const QImage& image, const QJsonObject& document,
                           const QString& webm_reference) {
    if (image.size() != QSize(64, 64) || qAlpha(image.pixel(0, 0)) != 0) {
        return false;
    }
    bool pixels = false;
    if (document.value("format").toString() == "webp") {
        const auto pixel = image.pixel(10, 10);
        pixels = qAlpha(pixel) == 255 && qRed(pixel) == 230 && qGreen(pixel) == 40 && qBlue(pixel) == 80;
    } else if (document.value("format").toString() == "tgs") {
        int opaque_red = 0;
        bool valid = true;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const auto pixel = image.pixel(x, y);
                if (qAlpha(pixel)) {
                    valid = valid && qGreen(pixel) == 0 && qBlue(pixel) == 0 && qRed(pixel) == qAlpha(pixel);
                    opaque_red += qAlpha(pixel) == 255;
                }
            }
        }
        pixels = valid && opaque_red >= 100 && opaque_red <= 144;
    } else {
        QFile reference(webm_reference);
        require(reference.open(QIODevice::ReadOnly), "Frozen WebM reference missing");
        const auto bytes = reference.readAll();
        for (int frame = 0; frame < 4; ++frame) {
            bool matches = bytes.size() == 4 * 64 * 64 * 4;
            for (int y = 0; matches && y < 64; ++y) {
                for (int x = 0; matches && x < 64; ++x) {
                    const auto offset = (frame * 64 * 64 + y * 64 + x) * 4;
                    const auto pixel = image.pixel(x, y);
                    const auto channel = [&](int part) { return static_cast<unsigned char>(bytes[offset + part]); };
                    matches = qAlpha(pixel) == channel(3) && qAbs(qRed(pixel) - channel(2)) <= 2
                        && qAbs(qGreen(pixel) - channel(1)) <= 2 && qAbs(qBlue(pixel) - channel(0)) <= 2;
                }
            }
            pixels = pixels || matches;
        }
    }
    return pixels;
}

namespace {

void verify_business_bot_deletion_events(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    const bool media_feed = parameters.value("media_feed").toBool();
    const bool read_only = scenario == "read-only";
    require(actions.open_message_deleter && actions.compose_text && actions.messages
        && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual deletion event adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Deletion event checkpoint failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual deletion SDK checkpoint missing");
    };
    const auto capture = [&](const QString& name) { capture_business_host(actions.host, directory, name); };
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
            return reply && reply->isEnabled() && page->findChild<QPushButton*>("businessBotSelected");
        }), "Actual deletion settings did not load");
        return page;
    };
    const auto capability = media_feed ? QStringLiteral("Media message deletion events are enabled.")
                                       : QStringLiteral("Text message deletion events are enabled.");
    const auto pending_capability = media_feed ? QStringLiteral("enable media message deletion events")
                                               : QStringLiteral("enable text message deletion events");
    QPointer<QDialog> page(open_settings());
    auto* status = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    if (scenario == "legacy") {
        require(status && status->text().contains(pending_capability)
            && !status->text().contains(capability), "Legacy connection silently acquired deletion notices");
        capture("deletion-events-legacy-pending");
        signal("deletion-events-legacy-ready");
        await("deletion-events-legacy-checked");
    } else {
        require(status && status->text().contains(capability), "Current deletion capability missing");
        capture("deletion-events-initial-settings");
    }
    auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    if (!reply->isVisible()) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
    }
    require(wait_for([&] { return reply->isVisible() && reply->isEnabled(); })
        && reply->isChecked() == read_only, "Actual deletion configuration fixture differs");
    click(reply);
    require(reply->isChecked() == !read_only, "Actual deletion configuration did not change");
    leave_page(page);
    if (scenario == "config-save-failure") {
        require(wait_for([&] {
            auto* error = page ? page->findChild<QLabel*>("businessBotError") : nullptr;
            return page && page->isVisible() && reply->isEnabled() && reply->isChecked()
                && error && !error->text().isEmpty() && status_visible(page, error);
        }), "Failed deletion configuration lost its draft");
        capture("deletion-events-config-failure");
        leave_page(page);
    }
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual deletion configuration did not save");
    page = open_settings();
    status = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    require(status && status->text().contains(capability)
        && !status->text().contains(pending_capability)
        && page->findChild<QCheckBox*>("businessBotPermission_2")->isChecked() == !read_only,
        "Reopened deletion settings differ from authoritative consent");
    capture("deletion-events-active-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Unchanged deletion settings did not close");
    actions.select_chat(true);
    signal("deletion-events-active-ready");
    await("deletion-events-target-ready");
    QFile target_file(directory.filePath("deletion-events-target.json"));
    require(target_file.open(QIODevice::ReadOnly), "Actual deletion target missing");
    const auto target = QJsonDocument::fromJson(target_file.readAll()).object();
    const auto message_id = target.value("message_id").toString();
    const auto attachment_id = target.value("attachment_id").toString();
    const auto find_message = [&]() -> QModelIndex {
        auto* model = actions.messages->model();
        for (int row = 0; model && row < model->rowCount(); ++row) {
            const auto index = model->index(row, 0);
            if (index.data(BubbleMessageModel::MessageIdRole).toString() == message_id) {
                return index;
            }
        }
        return {};
    };
    require(!message_id.isEmpty() && wait_for([&] {
        const auto index = find_message();
        return index.isValid() && index.data(BubbleMessageModel::TextRole).toString()
            == target.value("original_text").toString() && (!media_feed || (!attachment_id.isEmpty()
                && index.data(BubbleMessageModel::AttachmentIdRole).toString() == attachment_id));
    }), "Actual owner deletion target did not reach timeline");
    if (find_message().data(BubbleMessageModel::StickerDocumentRole).toBool()) {
        verify_hidden_media_text(actions.messages, find_message(), directory, "sticker-body-probe");
    } else if (find_message().data(BubbleMessageModel::VideoNoteDocumentRole).toBool()) {
        verify_hidden_media_text(actions.messages, find_message(), directory, "round-video-body-probe");
    }
    const auto draft = parameters.value("draft").toString();
    const auto button = [](QDialog* dialog, QMessageBox::StandardButton standard) -> QPushButton* {
        for (auto* value : dialog->findChildren<QPushButton*>()) {
            if (value->property("nativeStandardButton").toInt() == int(standard)) {
                return value;
            }
        }
        return nullptr;
    };
    QPointer<QDialog> confirmation(actions.open_message_deleter(message_id, draft));
    require(confirmation && confirmation->isVisible() && actions.compose_text() == draft,
        "Actual deletion confirmation did not preserve draft");
    if (scenario == "normal") {
        click(button(confirmation, QMessageBox::No));
        require(wait_for([&] { return !confirmation || !confirmation->isVisible(); })
            && find_message().isValid() && actions.compose_text() == draft,
            "Cancelling deletion changed message or ordinary draft");
        signal("deletion-events-cancel-ready");
        await("deletion-events-cancel-checked");
        confirmation = actions.open_message_deleter(message_id, draft);
    }
    require(confirmation && confirmation->isVisible(), "Actual deletion dialog unavailable");
    auto* everyone = confirmation->findChild<QCheckBox*>("deleteForEveryone");
    require(everyone && everyone->isVisible() && everyone->isEnabled() && everyone->isChecked(),
        "Actual ordinary deletion scope fixture differs");
    if (scenario == "own-only") {
        click(everyone);
        require(!everyone->isChecked(), "Actual owner-only deletion scope did not change");
    }
    const auto fully_visible = [&](QWidget* control) {
        if (!control || !control->isVisible()) {
            return false;
        }
        for (auto* ancestor = control->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
            if (!ancestor->rect().contains(QRect(control->mapTo(ancestor, QPoint()), control->size()))) {
                return false;
            }
            if (ancestor == confirmation) {
                return true;
            }
        }
        return false;
    };
    const auto scope_ready = [&] {
        return fully_visible(everyone) && (scenario != "own-only"
            || fully_visible(confirmation->findChild<QCheckBox*>("deleteRememberChoice")));
    };
    // The confirmation slide owns an unparented animation; wait for actual clipping bounds.
    capture_business_host(actions.host, directory, "deletion-events-confirmation", scope_ready);
    const bool scope_controls_fully_visible = scope_ready();
    require(scope_controls_fully_visible, "Actual deletion scope controls remain clipped");
    click(button(confirmation, QMessageBox::Yes));
    if (scenario == "delete-save-failure") {
        require(wait_for([&] {
            auto* error = confirmation ? confirmation->findChild<QLabel*>("nativeMessageError") : nullptr;
            auto* retry = confirmation ? button(confirmation, QMessageBox::Yes) : nullptr;
            return confirmation && confirmation->isVisible() && error && !error->text().isEmpty()
                && error->isVisible() && retry && retry->isEnabled() && find_message().isValid()
                && actions.compose_text() == draft;
        }), "Failed canonical deletion lost its message/draft/retry");
        capture("deletion-events-delete-failure");
        signal("deletion-events-failure-ready");
        await("deletion-events-failure-checked");
        click(button(confirmation, QMessageBox::Yes));
    }
    const auto ready = [&] {
        return (!confirmation || !confirmation->isVisible()) && !find_message().isValid()
            && actions.compose_text() == draft;
    };
    capture_business_host(actions.host, directory, "deletion-events-after-submit", ready);
    QFile witness(directory.filePath("deletion-events-frame.json"));
    require(witness.open(QIODevice::WriteOnly) && witness.write(QJsonDocument(QJsonObject{
        {"message_id", message_id}, {"draft_preserved", true}, {"row_removed", true},
        {"actual_ui_submit", true}, {"for_everyone", scenario != "own-only"},
        {"original_attachment_id", attachment_id},
        {"scope_controls_fully_visible", scope_controls_fully_visible}}).toJson()) > 0,
        "Actual deletion frame witness missing");
    signal("deletion-events-ui-submitted");
    await("deletion-events-sdk-checked");
}

enum class BusinessBotMediaKind { Photo, File, Voice, Music, Video, VideoNote, Animation, Sticker };

void verify_business_bot_media(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters,
        BusinessBotMediaKind kind = BusinessBotMediaKind::Photo) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    const bool read_only = scenario == "read-only";
    const bool files = kind == BusinessBotMediaKind::File;
    const bool voices = kind == BusinessBotMediaKind::Voice;
    const bool music = kind == BusinessBotMediaKind::Music;
    const bool video = kind == BusinessBotMediaKind::Video;
    const bool round = kind == BusinessBotMediaKind::VideoNote;
    const bool animation = kind == BusinessBotMediaKind::Animation;
    const bool sticker = kind == BusinessBotMediaKind::Sticker;
    require((sticker ? actions.open_sticker_selector && actions.compose_text && actions.messages
                    : round ? actions.start_video_note_recording && actions.recorded_video_note && actions.compose_text
                        && actions.messages && actions.open_message_photo && actions.message_photo_image
                    : voices ? actions.start_voice_recording && actions.recorded_voice && actions.compose_text && actions.messages
                    : files || music ? bool(actions.open_file_sender) && actions.messages
                    : actions.open_photo_sender && actions.open_message_photo && actions.message_photo_image)
        && (!(video || animation) || actions.messages)
        && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual media workflow adapter/theme/scale differs");
    const auto qualify = [files, voices, music, video, round, animation, sticker](QString name) {
        if (sticker) {
            return name.replace("media-photo", "sticker").replace("media-", "sticker-");
        }
        if (animation) {
            return name.replace("media-photo", "animation-frame").replace("media-", "animation-");
        }
        if (round) {
            return name.replace("media-photo", "round-video").replace("media-", "round-");
        }
        if (video) {
            return name.replace("media-photo", "videos-video").replace("media-", "videos-");
        }
        return music ? name.replace("media-", "music-")
            : voices ? name.replace("media-", "voices-") : files ? name.replace("media-", "files-") : name;
    };
    const auto capability = sticker ? QString("Sticker access is enabled.") : animation ? QString("GIF and animation access is enabled.") : round ? QString("Video message access is enabled.") : video ? QString("Video access is enabled.") : music ? QString("Music access is enabled.")
                                  : voices ? QString("Voice message access is enabled.") : files ? QString("File access is enabled.")
                                  : QString("PNG/JPEG photo access is enabled.");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(qualify(name)));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Media checkpoint failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(qualify(name))); }, 15000),
            "Actual media SDK checkpoint missing");
    };
    const auto capture = [&](const QString& name) {
        capture_business_host(actions.host, directory, qualify(name));
    };
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
            return reply && reply->isEnabled() && page->findChild<QPushButton*>("businessBotSelected");
        }), "Actual media settings did not load");
        return page;
    };
    QPointer<QDialog> page(open_settings());
    auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    if (scenario == "legacy") {
        require(caption && caption->text().contains("Change and save this configuration")
            && !caption->text().contains(capability),
            "Legacy connection silently acquired media access");
        capture("media-legacy-pending");
        signal("media-legacy-ready");
        await("media-legacy-checked");
    } else {
        require(caption && caption->text().contains(capability),
            "Current media capability missing");
        capture("media-initial-settings");
    }
    auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    if (!reply->isVisible()) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
    }
    require(wait_for([&] { return reply->isVisible() && reply->isEnabled(); })
        && reply->isChecked() == read_only, "Actual media configuration fixture differs");
    click(reply);
    require(reply->isChecked() == !read_only, "Actual media configuration did not change");
    leave_page(page);
    if (scenario == "save-failure") {
        require(wait_for([&] {
            auto* error = page ? page->findChild<QLabel*>("businessBotError") : nullptr;
            return page && page->isVisible() && reply->isEnabled() && reply->isChecked()
                && error && !error->text().isEmpty() && status_visible(page, error);
        }), "Failed media configuration did not preserve an actionable draft");
        capture("media-save-failure");
        leave_page(page);
    }
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual media configuration did not save");
    page = open_settings();
    require(wait_for([&] {
        auto* current = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return current && current->text().contains(capability)
            && !current->text().contains("Change and save this configuration")
            && page->findChild<QCheckBox*>("businessBotPermission_2")->isChecked() == !read_only;
    }), "Actual media configuration did not restore authoritative state");
    capture("media-active-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Unchanged media settings did not close");
    actions.select_chat(true);
    if (sticker) {
        const auto draft = parameters.value("draft").toString();
        QPointer<QWidget> selector(actions.open_sticker_selector(draft));
        auto* tabs = selector ? selector->findChild<QTabBar*>("emojiPanelTabs") : nullptr;
        auto* search = selector ? selector->findChild<NativeTaggedTextEdit*>("stickerPanelSearch") : nullptr;
        require(selector && selector->isVisible() && tabs && search, "Actual sticker selector did not open");
        tabs->setCurrentIndex(1);
        search->setPlainText(parameters.value("pack_title").toString());
        QPointer<QPushButton> cell;
        require(wait_for([&] {
            for (auto* button : selector->findChildren<QPushButton*>("stickerCatalogItem")) {
                if (button->property("stickerId").toString() == parameters.value("sticker_id").toString()
                    && button->property("stickerLoaded").toBool() && button->isVisible() && button->isEnabled()) {
                    cell = button;
                    return true;
                }
            }
            return false;
        }), "Actual catalogue sticker did not load");
        capture("media-picker");
        click(cell);
        require(wait_for([&] {
            return (!selector || !selector->isVisible()) && actions.compose_text() == draft;
        }), "Actual sticker selection did not preserve the ordinary compose draft");
    } else if (round) {
        const auto draft = QString("Preserved ordinary round-video draft");
        QPointer<QWidget> recording(actions.start_video_note_recording(draft));
        const auto recorder_ready = [&] {
            auto* send = recording ? recording->findChild<QPushButton*>("videoNoteSend") : nullptr;
            auto* preview = recording ? recording->findChild<QLabel*>("videoNotePreview") : nullptr;
            return recording && recording->isVisible() && recording->property("videoNoteCaptureFixture").toBool()
                && send && send->isEnabled() && preview && !preview->pixmap().isNull();
        };
        const auto recorder_ready_result = wait_for(recorder_ready);
        if (!recorder_ready_result) {
            const auto* status = recording ? recording->findChild<QLabel*>("videoNoteRecorderStatus") : nullptr;
            const auto* send = recording ? recording->findChild<QPushButton*>("videoNoteSend") : nullptr;
            const auto* preview = recording ? recording->findChild<QLabel*>("videoNotePreview") : nullptr;
            const auto image_name = qualify("media-recording-not-ready") + ".png";
            const auto image_saved = recording && recording->grab().save(directory.filePath(image_name));
            const QJsonObject diagnostic{
                {"diagnostic_only", true}, {"ready", recorder_ready_result},
                {"recorder_present", bool(recording)}, {"recorder_visible", recording && recording->isVisible()},
                {"fixture", recording && recording->property("videoNoteCaptureFixture").toBool()},
                {"send_present", send != nullptr}, {"send_enabled", send && send->isEnabled()},
                {"preview_present", preview != nullptr}, {"preview_has_image", preview && !preview->pixmap().isNull()},
                {"status", status ? status->text() : QString()},
                {"image", image_name}, {"image_saved", image_saved}, {"pixel_parity_accepted", false}};
            const auto diagnostic_bytes = QJsonDocument(diagnostic).toJson(QJsonDocument::Compact);
            std::cerr << "[video-note-readiness] " << diagnostic_bytes.constData() << std::endl;
            QFile output(directory.filePath(image_name + ".json"));
            if (output.open(QIODevice::WriteOnly)) {
                output.write(diagnostic_bytes);
            }
        }
        require(recorder_ready_result, "Actual synthetic round recorder did not produce preview frames");
        click(recording->findChild<QPushButton*>("videoNoteCancel"));
        require(wait_for([&] { return (!recording || !recording->isVisible()) && actions.compose_text() == draft; })
            && actions.recorded_video_note().isEmpty(), "Actual round Cancel changed draft or retained bytes");
        capture("media-recording-cancelled");
        recording = actions.start_video_note_recording(draft);
        require(wait_for([&] {
            auto* time = recording ? recording->findChild<QLabel*>("videoNoteRecorderStatus") : nullptr;
            return recorder_ready() && time && time->text() == "0:02";
        }), "Actual round recording clock did not advance to two seconds");
        capture("media-recording");
        click(recording->findChild<QPushButton*>("videoNoteSend"));
        require(wait_for([&] {
            return (!recording || !recording->isVisible()) && actions.compose_text() == draft
                && !actions.recorded_video_note().isEmpty();
        }), "Actual round Send did not return encoded bytes and preserve draft");
        const auto source = actions.recorded_video_note();
        QFile file(directory.filePath("round-native-source.mp4"));
        require(file.open(QIODevice::WriteOnly) && file.write(source) == source.size(),
            "Actual round encoded source witness could not be saved");
    } else if (voices) {
        const auto draft = QString("Preserved ordinary voice draft");
        QPointer<QWidget> recording(actions.start_voice_recording(draft));
        require(wait_for([&] {
            return recording && recording->isVisible() && recording->property("voiceCaptureFixture").toBool();
        }), "Actual voice fixture recording did not start");
        auto* cancel = recording->findChild<QPushButton*>("ghost");
        require(cancel && cancel->isVisible() && cancel->isEnabled(), "Actual voice Cancel control missing");
        click(cancel);
        require(wait_for([&] { return recording && !recording->isVisible() && actions.compose_text() == draft; }),
            "Actual voice cancel lost the compose draft");
        require(actions.recorded_voice().isEmpty(), "Cancelled voice retained recording bytes");
        capture("media-voice-cancelled");
        recording = actions.start_voice_recording(draft);
        require(wait_for([&] {
            auto* time = recording ? recording->findChild<QLabel*>("voiceRecordingTime") : nullptr;
            return recording && recording->isVisible() && recording->property("voiceCaptureFixture").toBool()
                && time && time->text() != "0:00";
        }), "Actual voice recording clock did not advance");
        capture("media-voice-recording");
        auto* send = recording->findChild<QPushButton*>("voiceSendAction");
        require(send && send->isVisible() && send->isEnabled(), "Actual voice Send control missing");
        click(send);
        require(wait_for([&] { return recording && !recording->isVisible() && actions.compose_text() == draft; }),
            "Actual voice Send did not restore the composer");
        const auto wave = actions.recorded_voice();
        QFile source(directory.filePath("voices-native-source.wav"));
        require(!wave.isEmpty() && source.open(QIODevice::WriteOnly) && source.write(wave) == wave.size(),
            "Actual voice capture source bytes missing");
    } else {
        const auto& sender = files || music ? actions.open_file_sender : actions.open_photo_sender;
        QPointer<QDialog> preview(sender(parameters.value(animation ? "animation_file" : video ? "video_file" : files || music ? "file" : "photo_file").toString(),
                                        parameters.value("caption").toString()));
        auto* send = preview ? preview->findChild<QPushButton*>("sendFilesSend") : nullptr;
        require(wait_for([&] { return preview && preview->isVisible() && send && send->isEnabled(); }),
                "Actual media sending preview did not become ready");
        capture(music ? "media-music-preview" : "media-photo-preview");
        click(send);
        require(wait_for([&] { return !preview || !preview->isVisible(); }), "Actual media Send did not close preview");
    }
    signal("media-desktop-sent");
    await("media-read-checked");
    QFile canonical(directory.filePath(qualify("media-canonical-message.json")));
    require(canonical.open(QIODevice::ReadOnly), "Actual persisted desktop media identity missing");
    const auto identity = QJsonDocument::fromJson(canonical.readAll()).object();
    if (sticker) {
        auto* view = actions.messages;
        QJsonObject witness;
        const auto ready = [&] {
            if (!view || !view->isVisible() || !view->model()) {
                return false;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString() != identity.value("message_id").toString()) {
                    continue;
                }
                const auto image = index.data(BubbleMessageModel::ThumbnailRole).value<QPixmap>().toImage()
                    .convertToFormat(QImage::Format_ARGB32_Premultiplied);
                if (index.data(BubbleMessageModel::AttachmentIdRole).toString() != identity.value("attachment_id").toString()
                    || !index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                    || !index.data(BubbleMessageModel::StickerLoadedRole).toBool()
                    || index.data(BubbleMessageModel::StickerErrorRole).toBool()
                    || index.data(BubbleMessageModel::AnimatedDocumentRole).toBool()
                    || index.data(BubbleMessageModel::VideoNoteDocumentRole).toBool()
                    || image.size() != QSize(64, 64) || qAlpha(image.pixel(0, 0)) != 0
                    || actions.compose_text() != parameters.value("draft").toString()) {
                    return false;
                }
                const auto document = identity.value("document_media").toObject().value("sticker").toObject();
                if (index.data(BubbleMessageModel::StickerAltRole).toString() != document.value("alt").toString()
                    || index.data(BubbleMessageModel::StickerSetIdRole).toString() != document.value("set_id").toString()) {
                    return false;
                }
                const bool pixels = sticker_frame_matches(image, document,
                    parameters.value("webm_reference").toString());
                const auto rectangle = view->visualRect(index);
                const bool visible = !rectangle.isEmpty() && view->viewport()->rect().intersects(rectangle);
                if (!pixels || !visible) {
                    return false;
                }
                require(image.save(directory.filePath("sticker-decoded-frame.png")), "Decoded sticker frame witness failed");
                witness = QJsonObject{{"message_id", identity.value("message_id")},
                    {"attachment_id", identity.value("attachment_id")}, {"filename", identity.value("filename")},
                    {"visible", visible}, {"sticker_document", true}, {"decoded_width", image.width()},
                    {"decoded_height", image.height()}, {"draft_preserved", true}, {"canonical_pixels", true}};
                return true;
            }
            return false;
        };
        capture_business_host(actions.host, directory, "sticker-timeline", ready);
        QFile output(directory.filePath("sticker-frame.json"));
        require(output.open(QIODevice::WriteOnly) && output.write(QJsonDocument(witness).toJson()) > 0,
            "Actual sticker frame witness failed");
    } else if (files || voices || music) {
        auto* view = actions.messages;
        QJsonObject witness;
        const auto ready = [&] {
            if (!view || !view->isVisible() || !view->model()) {
                return false;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString()
                    != identity.value("message_id").toString()) {
                    continue;
                }
                if (index.data(BubbleMessageModel::FilenameRole).toString()
                        != identity.value("filename").toString()
                    || index.data(BubbleMessageModel::TextRole).toString()
                        != parameters.value("caption").toString()
                    || index.data(BubbleMessageModel::AttachmentIdRole).toString()
                        != identity.value("attachment_id").toString()) {
                    return false;
                }
                if (voices && (!index.data(BubbleMessageModel::VoiceDocumentRole).toBool()
                    || index.data(BubbleMessageModel::VoiceDurationRole).toLongLong()
                        != identity.value("document_media").toObject().value("duration_ms").toInteger())) {
                    return false;
                }
                if (music && (!index.data(BubbleMessageModel::MusicDocumentRole).toBool()
                    || index.data(BubbleMessageModel::VoiceDocumentRole).toBool())) {
                    return false;
                }
                view->scrollTo(index, QAbstractItemView::PositionAtCenter);
                QStyleOptionViewItem option;
                option.initFrom(view);
                option.rect = view->visualRect(index);
                const auto* delegate = qobject_cast<BubbleDelegate*>(view->itemDelegate());
                const auto card = delegate ? delegate->attachmentCardRect(option, index) : QRect();
                const bool visible = card.width() > 60 && card.height() == 44
                    && view->viewport()->rect().contains(card);
                witness = {{"message_id", identity.value("message_id")},
                    {"attachment_id", identity.value("attachment_id")},
                    {"filename", index.data(BubbleMessageModel::FilenameRole).toString()},
                    {"caption", index.data(BubbleMessageModel::TextRole).toString()},
                    {"card", rectangle_json(card)}, {"visible", visible}};
                if (voices) {
                    witness.insert("voice_document", index.data(BubbleMessageModel::VoiceDocumentRole).toBool());
                    witness.insert("duration_ms", index.data(BubbleMessageModel::VoiceDurationRole).toLongLong());
                }
                if (music) {
                    witness.insert("music_document", index.data(BubbleMessageModel::MusicDocumentRole).toBool());
                    witness.insert("voice_document", index.data(BubbleMessageModel::VoiceDocumentRole).toBool());
                    witness.insert("duration_ms", index.data(BubbleMessageModel::VoiceDurationRole).toLongLong());
                }
                return visible;
            }
            return false;
        };
        capture_business_host(actions.host, directory, music ? "music-music-timeline"
            : voices ? "voices-voice-timeline" : "files-file-timeline", ready);
        QFile output(directory.filePath(music ? "music-music-card.json"
            : voices ? "voices-voice-card.json" : "files-file-card.json"));
        require(output.open(QIODevice::WriteOnly)
            && output.write(QJsonDocument(witness).toJson()) > 0, "Actual media card witness failed");
    } else {
        if (video || round || animation) {
            auto* view = actions.messages;
            QJsonObject witness;
            const auto document_matches = [&] {
                const auto document = identity.value("document_media");
                if (round) {
                    return document.toObject().value("kind").toString() == "video_note";
                }
                if (!animation || parameters.value("image_gif").toBool()) {
                    return document.isNull();
                }
                const auto attributes = document.toObject();
                const auto duration_ms = attributes.value("duration_ms").toInteger();
                return attributes.value("kind").toString() == "animation"
                    && attributes.value("width").toInt() == 64 && attributes.value("height").toInt() == 48
                    && (duration_ms == 0 || duration_ms == 1000);
            };
            const auto video_ready = [&] {
                if (!view || !view->isVisible() || !view->model()
                    || !document_matches()) {
                    return false;
                }
                for (int row = 0; row < view->model()->rowCount(); ++row) {
                    const auto index = view->model()->index(row, 0);
                    if (index.data(BubbleMessageModel::MessageIdRole).toString()
                        != identity.value("message_id").toString()) {
                        continue;
                    }
                    if (index.data(BubbleMessageModel::AttachmentIdRole).toString()
                            != identity.value("attachment_id").toString()
                        || index.data(BubbleMessageModel::FilenameRole).toString()
                            != identity.value("filename").toString()
                        || index.data(BubbleMessageModel::AttachmentMimeRole).toString()
                            != (animation && parameters.value("image_gif").toBool() ? "image/gif" : "video/mp4")
                        || index.data(BubbleMessageModel::TextRole).toString() != parameters.value("caption").toString()
                        || index.data(BubbleMessageModel::AnimatedDocumentRole).toBool() != animation
                        || index.data(BubbleMessageModel::StickerDocumentRole).toBool()
                        || index.data(BubbleMessageModel::VideoNoteDocumentRole).toBool() != round
                        || index.data(BubbleMessageModel::VoiceDocumentRole).toBool()
                        || index.data(BubbleMessageModel::MusicDocumentRole).toBool()) {
                        return false;
                    }
                    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
                    QStyleOptionViewItem option;
                    option.initFrom(view);
                    option.rect = view->visualRect(index);
                    const auto* delegate = qobject_cast<BubbleDelegate*>(view->itemDelegate());
                    const auto frame = delegate ? delegate->photoRect(option, index) : QRect();
                    const bool visible = frame.width() > 60 && frame.height() > 40
                        && view->viewport()->rect().contains(frame);
                    witness = {{"message_id", identity.value("message_id")},
                        {"attachment_id", identity.value("attachment_id")}, {"filename", identity.value("filename")},
                        {"mime_type", index.data(BubbleMessageModel::AttachmentMimeRole).toString()},
                        {"animated_document", animation}, {"sticker_document", false}, {"video_note_document", round},
                        {"voice_document", false}, {"music_document", false},
                        {"frame", rectangle_json(frame)}, {"visible", visible},
                        {"video_duration_ms", index.data(BubbleMessageModel::VideoDurationRole).toLongLong()}};
                    return visible;
                }
                return false;
            };
            capture_business_host(actions.host, directory, qualify("media-photo-timeline"), video_ready);
            QFile output(directory.filePath(animation ? "animation-frame.json" : round ? "round-video-frame.json" : "videos-video-frame.json"));
            require(output.open(QIODevice::WriteOnly)
                && output.write(QJsonDocument(witness).toJson()) > 0, "Actual video frame witness failed");
        }
        QPointer<QWidget> viewer;
        const auto pixels_ready = [&] {
            if (!viewer) {
                viewer = actions.open_message_photo(identity.value("message_id").toString());
            }
            const auto image = actions.message_photo_image();
            if (!viewer || !viewer->isVisible() || image.isNull()) {
                return false;
            }
            const auto pixel = image.pixelColor(image.width() / 2, image.height() / 2);
            if (animation) {
                const auto image_gif = parameters.value("image_gif").toBool();
                if (image.size() != (image_gif ? QSize(16, 8) : QSize(64, 48))) {
                    return false;
                }
                const auto points = parameters.value("frame_points").toArray();
                const auto frames = parameters.value("frame_samples").toArray();
                for (const auto& value : frames) {
                    const auto samples = value.toArray();
                    if (points.isEmpty() || samples.size() != points.size()) {
                        continue;
                    }
                    bool matches = true;
                    for (int i = 0; i < points.size(); ++i) {
                        const auto point = points[i].toArray();
                        const auto expected = samples[i].toArray();
                        if (point.size() != 2 || expected.size() != 3
                            || !image.rect().contains(QPoint(point[0].toInt(), point[1].toInt()))) {
                            matches = false;
                            break;
                        }
                        const auto actual = image.pixelColor(point[0].toInt(), point[1].toInt());
                        matches = matches && qAbs(actual.red() - expected[0].toInt()) <= 8
                            && qAbs(actual.green() - expected[1].toInt()) <= 8
                            && qAbs(actual.blue() - expected[2].toInt()) <= 8;
                    }
                    if (matches) {
                        return animations_finished(viewer);
                    }
                }
                return false;
            }
            if (round) {
                return image.size() == QSize(320, 320) && qAbs(pixel.red() - 45) <= 8
                    && pixel.green() >= 102 && pixel.green() <= 197 && qAbs(pixel.blue() - 195) <= 8
                    && animations_finished(viewer);
            }
            const auto expected = parameters.value(video ? "frame_color" : "photo_color").toArray();
            return expected.size() == 3 && qAbs(pixel.red() - expected[0].toInt()) <= 8
                && qAbs(pixel.green() - expected[1].toInt()) <= 8 && qAbs(pixel.blue() - expected[2].toInt()) <= 8
                && animations_finished(viewer);
        };
        require(wait_for([&] { qApp->processEvents(); return pixels_ready(); }),
                "Actual persisted desktop media did not decode in its visible viewer");
        require(viewer->grab().save(directory.filePath(qualify("media-photo-viewer.png"))), "Original media viewer capture failed");
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QApplication::sendEvent(viewer, &escape);
        require(wait_for([&] { return !viewer || !viewer->isVisible(); }), "Actual media viewer did not close");
        capture("media-photo-timeline");
    }
    page = open_settings();
    click(page->findChild<QPushButton*>("businessBotRemove"));
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual media disconnect did not save");
    signal("media-revoked-ready");
    await("media-revoked-checked");
    page = actions.open_page();
    require(page && wait_for([&] {
        auto* search = page->findChild<QLineEdit*>("businessBotUsername");
        return search && search->isVisible() && search->isEnabled()
            && !page->findChild<QPushButton*>("businessBotSelected");
    }), "Actual disconnected media configuration did not restore");
    capture("media-revoked-settings");
    leave_page(page);
    std::cout << (video ? "[bots-video] " : music ? "[bots-music] " : voices ? "[bots-voice] " : files ? "[bots-files] " : "[bots-media] ") << scenario.toStdString()
        << " actual UI/Core/service/SDK ok\n";
}

void verify_business_bot_photo(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    require(actions.open_bio && actions.open_self && actions.open_peer
        && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual photo workflow adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Photo barrier failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual Bot photo device checkpoint missing");
    };
    const auto colored = [](QLabel* label, QColor color) {
        if (!label || !label->isVisible() || label->pixmap().isNull()) {
            return false;
        }
        const auto image = label->pixmap().toImage();
        return image.pixelColor(image.width() / 2, image.height() / 2).rgb() == color.rgb();
    };
    const auto red = QColor(205, 45, 70);
    const auto blue = QColor(30, 85, 210);
    const auto capture_self = [&](QWidget* page, const QString& frame) {
        auto* scroll = page ? page->findChild<QScrollArea*>("profileModalScroll") : nullptr;
        auto* hero = page ? page->findChild<QWidget*>("profileModalHero") : nullptr;
        const auto state = [&] {
            QLabel* username = nullptr;
            if (page) {
                for (auto* label : page->findChildren<QLabel*>("profileLink")) {
                    if (label->property("nativeProfileLinkTarget").toString() == "username") {
                        username = label;
                        break;
                    }
                }
            }
            const auto hero_bottom = hero ? hero->mapTo(page, hero->rect().bottomLeft()).y() : -1;
            const auto username_top = username ? username->mapTo(page, QPoint()).y() : -1;
            auto* empty = page ? page->findChild<QLabel*>("profileModalStoriesEmpty") : nullptr;
            const bool loaded = empty && empty->text() != "Loading...";
            return QJsonObject{{"scroll", scroll ? scroll->verticalScrollBar()->value() : -1},
                {"hero_bottom", hero_bottom}, {"username_top", username_top}, {"stories_loaded", loaded},
                {"ready", scroll && hero && username && username->isVisible() && loaded
                    && username_top > hero_bottom && animations_finished(page)}};
        };
        std::cout << "[photo-self-layout] initial " << QJsonDocument(state()).toJson(QJsonDocument::Compact).constData() << '\n';
        if (scroll) {
            scroll->verticalScrollBar()->setValue(0);
        }
        const auto ready = wait_for([&] { return state().value("ready").toBool(); });
        std::cout << "[photo-self-layout] settled " << QJsonDocument(state()).toJson(QJsonDocument::Compact).constData() << '\n';
        require(page && page->grab().save(directory.filePath(frame + (ready ? ".png" : "-failed.png"))),
            "Self photo page capture failed");
        require(ready, "Self photo page layout did not settle at its canonical top position");
    };
    if (scenario == "restore") {
        QPointer<QWidget> editor(actions.open_bio());
        const auto restored = editor && wait_for([&] {
            return colored(editor->findChild<QLabel*>("accountInformationAvatar"), red);
        });
        if (!restored && editor) {
            editor->grab().save(directory.filePath("photo-restored-editor-failed.png"));
        }
        require(restored, "Fresh desktop edit page did not restore the persisted main photo");
        require(editor->grab().save(directory.filePath("photo-restored-editor.png")), "Restored editor capture failed");
        auto* photo_action = editor->findChild<QToolButton*>("accountInformationPhotoAction");
        require(wait_for([&] {
            return photo_action && photo_action->isVisible()
                && !photo_action->testAttribute(Qt::WA_TransparentForMouseEvents);
        }), "Fresh desktop persisted photo did not become openable");
        click(photo_action);
        QPointer<QWidget> restored_gallery;
        require(wait_for([&] {
            restored_gallery = actions.host->findChild<QWidget*>("ownProfilePhotoViewer");
            if (!restored_gallery || !restored_gallery->isVisible()
                || restored_gallery->property("projectOwnPhotoRevision").toLongLong() != 1) {
                return false;
            }
            const auto image = restored_gallery->grab().toImage();
            return !image.isNull()
                && image.pixelColor(image.width() / 2, image.height() / 2).rgb() == red.rgb();
        }), "Fresh desktop could not open the persisted photo history");
        require(restored_gallery->grab().save(directory.filePath("photo-restored-gallery.png")), "Restored gallery capture failed");
        restored_gallery->close();
        require(wait_for([&] { return !restored_gallery || !restored_gallery->isVisible(); }), "Restored history did not close");
        qobject_cast<QDialog*>(editor.data())->reject();
        require(wait_for([&] { return !editor || !editor->isVisible(); }), "Restored editor did not close");
        QPointer<QWidget> self(actions.open_self());
        require(self && wait_for([&] {
            return colored(self->findChild<QLabel*>("profileModalAvatar"), red);
        }), "Fresh desktop self profile did not restore the persisted main photo");
        capture_self(self, "photo-restored-self");
        std::cout << "[bots-photo] restore ok\n";
        return;
    }
    if (scenario == "public-visible" || scenario == "public-hidden") {
        const auto main_visible = scenario == "public-visible";
        auto* avatar = qobject_cast<QLabel*>(actions.open_peer());
        const auto green = QColor(20, 170, 110);
        const auto empty = [&] {
            return avatar && avatar->isVisible() && !colored(avatar, red)
                && !colored(avatar, blue) && !colored(avatar, green);
        };
        require(wait_for([&] { return colored(avatar, main_visible ? green : red); }),
            "Initial peer main/public photo differs from current privacy");
        capture_business_host(actions.host, directory, "public-peer-loaded");
        signal("public-peer-ready");
        await("public-peer-committed");
        require(wait_for([&] { return colored(avatar, main_visible ? green : blue); }),
            "Peer public update did not respect main-photo visibility");
        capture_business_host(actions.host, directory, "public-peer-live");
        signal("public-peer-remove-ready");
        await("public-peer-remove-committed");
        require(wait_for([&] { return main_visible ? colored(avatar, green) : empty(); }),
            "Public removal exposed a private main photo or retained the public photo");
        capture_business_host(actions.host, directory, "public-peer-cleared");
        signal("public-peer-block-ready");
        await("public-peer-blocked");
        require(wait_for(empty), "Blocked peer retained a main or public photo");
        capture_business_host(actions.host, directory, "public-peer-blocked");
        std::cout << "[bots-photo] " << scenario.toStdString() << " ok\n";
        return;
    }
    if (scenario.startsWith("peer-")) {
        auto* avatar = qobject_cast<QLabel*>(actions.open_peer());
        const bool visible = scenario == "peer-visible";
        const auto expected = [&](QColor color) {
            return avatar && avatar->isVisible()
                && (visible ? colored(avatar, color) : !colored(avatar, red) && !colored(avatar, blue));
        };
        const auto diagnostic = [&](const char* stage) {
            const auto image = avatar ? avatar->pixmap().toImage() : QImage();
            const QJsonObject state{
                {"exists", bool(avatar)}, {"visible", avatar && avatar->isVisible()},
                {"loaded", avatar ? avatar->property("projectAvatarLoadedAttachment").toString() : QString()},
                {"expected", parameters.value("initial_photo_id").toString()},
                {"image_width", image.width()}, {"image_height", image.height()},
                {"center", image.isNull() ? QString() : image.pixelColor(image.width() / 2, image.height() / 2).name()},
                {"red", red.name()}, {"blue", blue.name()}};
            std::cout << "[photo-peer-render] " << stage << ' '
                << QJsonDocument(state).toJson(QJsonDocument::Compact).constData() << '\n';
        };
        diagnostic("initial");
        const auto ready = wait_for([&] { return expected(red); });
        diagnostic("settled");
        if (!ready) {
            capture_business_host(actions.host, directory, "photo-peer-initial-failed");
        }
        require(ready, "Actual peer initial photo violates visibility");
        capture_business_host(actions.host, directory, "photo-peer-loaded");
        signal("photo-peer-ready");
        await("photo-peer-committed");
        QFile result(directory.filePath("peer-result.json"));
        require(result.open(QIODevice::ReadOnly), "Actual peer photo result missing");
        const auto id = QJsonDocument::fromJson(result.readAll()).object().value("photo_id").toString();
        require(!id.isEmpty(), "Committed peer photo identity missing");
        require(wait_for([&] { return expected(blue); }), "Actual peer photo did not refresh safely");
        capture_business_host(actions.host, directory, "photo-peer-live");
        std::cout << "[bots-photo] " << scenario.toStdString() << " ok\n";
        return;
    }
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_128");
            return checkbox && checkbox->isEnabled();
        }), "Actual photo permission page did not load");
        return page;
    };
    const auto toggle = [&](QDialog* page, bool expected) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_profile"));
        auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_128");
        require(wait_for([&] { return checkbox && checkbox->isVisible() && checkbox->isEnabled(); })
            && checkbox->isChecked() != expected, "Actual requested photo permission differs");
        click(checkbox);
        require(checkbox->isChecked() == expected, "Actual photo checkbox did not change");
        QPointer<QDialog> pending(page);
        leave_page(page);
        require(wait_for([&] { return !pending || !pending->isVisible(); }), "Actual photo consent save failed");
    };
    QPointer<QDialog> page(open_settings());
    if (scenario == "upgrade") {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        require(caption && caption->text().contains("edit main and public profile photos")
            && caption->text().contains("Change and save permissions")
            && !caption->text().contains("Static main profile photo editing is enabled."),
            "Old127 silently enabled128");
        capture_business_host(actions.host, directory, "photo-upgrade-pending");
        signal("photo-legacy-ready");
        await("photo-legacy-checked");
        toggle(page, false);
        page = open_settings();
    }
    toggle(page, true);
    page = open_settings();
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && caption->text().contains("Static main profile photo editing is enabled.")
            && caption->text().contains("Public photos require a compatible service.")
            && !caption->text().contains("Change and save permissions");
    }), "Actual static main photo capability not enabled");
    capture_business_host(actions.host, directory, "photo-authorized-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Photo settings did not close");
    signal("photo-consent-ready");
    await("photo-committed");
    if (scenario == "public-editor") {
        require(bool(actions.open_privacy), "Public-photo privacy adapter missing");
        QPointer<QWidget> owner(actions.open_bio());
        require(owner && wait_for([&] {
            return colored(owner->findChild<QLabel*>("accountInformationAvatar"), QColor(20, 170, 110));
        }), "Public Bot write replaced the owner's main photo");
        require(owner->grab().save(directory.filePath("public-owner-main-unchanged.png")),
            "Public owner main-photo capture failed");
        qobject_cast<QDialog*>(owner.data())->reject();
        require(wait_for([&] { return !owner || !owner->isVisible(); }), "Owner editor did not close");
        const auto open_privacy = [&]() -> QDialog* {
            auto* parent = actions.open_privacy();
            auto* row = parent ? parent->findChild<QPushButton*>("liveProfilePhotoPrivacy") : nullptr;
            require(wait_for([&] { return row && row->isVisible() && row->isEnabled(); }),
                "Real profile-photo privacy row missing");
            if (auto* scroll = parent->findChild<QScrollArea*>()) {
                scroll->ensureWidgetVisible(row);
            }
            click(row);
            const auto ready = wait_for([&] {
                auto* child = visible_dialog("privacyRuleModal");
                return child && child->property("privacyRuleId").toString() == "photo";
            });
            if (!ready) {
                actions.host->grab().save(directory.filePath("public-privacy-open-failed.png"));
                QJsonArray visible;
                for (auto* widget : QApplication::allWidgets()) {
                    if (widget->isVisible() && qobject_cast<QDialog*>(widget)) {
                        visible.append(widget->objectName());
                    }
                }
                std::cout << "[public-privacy-open] "
                    << QJsonDocument(visible).toJson(QJsonDocument::Compact).constData() << '\n';
            }
            require(ready, "Real profile-photo privacy editor did not open");
            return visible_dialog("privacyRuleModal");
        };
        const auto reveal = [&](QDialog* child, QWidget* control) {
            require(child && control && control->isVisible(), "Public-photo editor control missing");
            if (auto* scroll = child->findChild<QScrollArea*>()) {
                scroll->ensureWidgetVisible(control);
                require(wait_for([&] {
                    return scroll->viewport()->rect().contains(QRect(
                        control->mapTo(scroll->viewport(), QPoint()), control->size()));
                }), "Public-photo control remains outside the actual viewport");
            }
        };
        const auto cancel = [&](QDialog* child) {
            QPointer<QDialog> guarded(child);
            QPushButton* control = nullptr;
            for (auto* button : child->findChildren<QPushButton*>()) {
                if (button->text() == "Cancel" && button->isVisible()) {
                    control = button;
                    break;
                }
            }
            reveal(child, control);
            click(control);
            require(wait_for([&] {
                return (!guarded || !guarded->isVisible()) && animations_finished(actions.host);
            }), "Public-photo privacy Cancel did not close the editor");
        };
        QPointer<QDialog> privacy(open_privacy());
        auto* remove = privacy->findChild<QPushButton*>("projectPublicProfilePhotoRemove");
        auto* set = privacy->findChild<QPushButton*>("projectPublicProfilePhoto");
        require(remove && remove->isVisible() && set && set->text() == "Update Public Photo",
            "Reopened owner privacy did not restore the public photo");
        reveal(privacy, remove);
        bool public_help = false;
        for (auto* label : privacy->findChildren<QLabel*>()) {
            if (label->property("nativeSettingsHelp").toBool()) {
                public_help |= label->text().contains("public photo") && label->text().contains("Blocked users");
            }
        }
        require(public_help, "Public-photo privacy help contradicts fallback or block behavior");
        auto* footer_save = privacy->findChild<QPushButton*>("privacyRuleSave");
        require(footer_save && footer_save->height() >= QFontMetricsF(footer_save->font()).height() + 7,
            "Public-photo privacy footer clips the text below its source top inset");
        capture_business_host(actions.host, directory, "public-owner-settings");
        click(remove);
        require(!remove->isVisible() && set->text() == "Set Public Photo",
            "Local public-photo removal draft did not remain local");
        capture_business_host(actions.host, directory, "public-owner-draft");
        signal("public-live-ready");
        await("public-live-committed");
        auto* save = privacy->findChild<QPushButton*>("privacyRuleSave");
        reveal(privacy, save);
        click(save);
        await("public-stale-response");
        require(wait_for([&] { return privacy && privacy->isVisible() && save->isEnabled(); })
            && set->text() == "Set Public Photo" && !remove->isVisible(),
            "Stale privacy save discarded the draft or closed as success");
        capture_business_host(actions.host, directory, "public-owner-conflict");
        signal("public-stale-checked");
        cancel(privacy);
        privacy = open_privacy();
        remove = privacy->findChild<QPushButton*>("projectPublicProfilePhotoRemove");
        set = privacy->findChild<QPushButton*>("projectPublicProfilePhoto");
        require(remove && remove->isVisible() && set && set->text() == "Update Public Photo",
            "Privacy reopen did not show the newer public photo after conflict");
        reveal(privacy, remove);
        capture_business_host(actions.host, directory, "public-owner-reopened");
        signal("public-remove-ready");
        await("public-remove-committed");
        cancel(privacy);
        privacy = open_privacy();
        remove = privacy->findChild<QPushButton*>("projectPublicProfilePhotoRemove");
        set = privacy->findChild<QPushButton*>("projectPublicProfilePhoto");
        require(remove && !remove->isVisible() && set && set->text() == "Set Public Photo",
            "Privacy reopen retained the removed public photo");
        reveal(privacy, set);
        capture_business_host(actions.host, directory, "public-owner-cleared");
        cancel(privacy);
        page = open_settings();
        toggle(page, false);
        page = open_settings();
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        require(caption && !caption->text().contains("Static main profile photo editing is enabled."),
            "Revoked public-photo capability remains enabled");
        capture_business_host(actions.host, directory, "public-revoked-settings");
        signal("public-revoked-ready");
        await("public-revoked-checked");
        std::cout << "[bots-photo] public-editor ok\n";
        return;
    }
    QPointer<QWidget> editor(actions.open_bio());
    const auto editor_photo = [&] { return editor ? editor->findChild<QLabel*>("accountInformationAvatar") : nullptr; };
    require(wait_for([&] { return colored(editor_photo(), red); }), "Owner photo did not load after Bot write");
    require(editor->grab().save(directory.filePath("photo-owner-loaded.png")), "Owner photo capture failed");
    signal("photo-live-ready");
    await("photo-live-committed");
    require(wait_for([&] { return colored(editor_photo(), blue); }), "Live owner photo did not refresh");
    require(editor->grab().save(directory.filePath("photo-owner-live.png")), "Live owner photo capture failed");
    qobject_cast<QDialog*>(editor.data())->reject();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Owner photo editor did not close");
    editor = actions.open_bio();
    require(wait_for([&] { return colored(editor_photo(), blue); }), "Reopened owner photo differs");
    require(editor->grab().save(directory.filePath("photo-owner-reopened.png")), "Reopened photo capture failed");
    qobject_cast<QDialog*>(editor.data())->reject();
    require(wait_for([&] { return !editor || !editor->isVisible(); }), "Reopened editor did not close");
    QPointer<QWidget> self(actions.open_self());
    const auto self_photo = [&] { return self ? self->findChild<QLabel*>("profileModalAvatar") : nullptr; };
    require(wait_for([&] { return colored(self_photo(), blue); }), "Self profile did not load current photo");
    QPointer<QWidget> gallery;
    if (scenario == "normal") {
        click(self->findChild<QToolButton*>("profileModalPhotoAction"));
        const auto gallery_color = [&](QColor color) {
            if (!gallery || !gallery->isVisible()) {
                return false;
            }
            const auto image = gallery->grab().toImage();
            return !image.isNull()
                && image.pixelColor(image.width() / 2, image.height() / 2).rgb() == color.rgb();
        };
        require(wait_for([&] {
            gallery = actions.host->findChild<QWidget*>("ownProfilePhotoViewer");
            return gallery && gallery->property("projectOwnPhotoRevision").toLongLong() == 2
                && gallery_color(blue);
        }), "Actual own history did not open the selected blue photo");
        require(gallery->grab().save(directory.filePath("photo-gallery-opened.png")), "Gallery capture failed");
        signal("photo-gallery-new-ready");
        await("photo-gallery-new-committed");
        require(wait_for([&] {
            return gallery && gallery->property("projectOwnPhotoRevision").toLongLong() == 3
                && gallery_color(blue) && colored(self_photo(), QColor(20, 170, 110));
        }), "New main photo lost history selection or failed to refresh the own profile");
        require(gallery->grab().save(directory.filePath("photo-gallery-selection-kept.png")), "Updated gallery capture failed");
        signal("photo-gallery-remove-ready");
        await("photo-gallery-remove-committed");
        require(wait_for([&] {
            return gallery && gallery->property("projectOwnPhotoRevision").toLongLong() == 4
                && gallery_color(blue) && colored(self_photo(), blue);
        }), "Removing a different current photo lost the viewed history selection");
        require(gallery->grab().save(directory.filePath("photo-gallery-fallback.png")), "Gallery fallback capture failed");
    }
    signal("photo-remove-ready");
    await("photo-remove-committed");
    if (scenario == "normal") {
        require(wait_for([&] { return !gallery || !gallery->isVisible(); }),
            "Removed selected photo remained open in the actual history viewer");
    }
    require(wait_for([&] { return colored(self_photo(), red); }), "Remove-current did not restore previous photo");
    capture_self(self, "photo-self-restored");
    signal("photo-clear-ready");
    await("photo-clear-committed");
    require(wait_for([&] {
        return self_photo() && self_photo()->isVisible()
            && self_photo()->property("projectAvatarLoadedAttachment").toString().isEmpty()
            && self_photo()->property("selectedAvatarImage").value<QImage>().isNull()
            && !colored(self_photo(), red) && !colored(self_photo(), blue);
    }), "Last photo removal retained a stale image");
    capture_self(self, "photo-self-cleared");
    qobject_cast<QDialog*>(self.data())->reject();
    require(wait_for([&] { return !self || !self->isVisible(); }), "Self photo profile did not close");
    page = open_settings();
    toggle(page, false);
    page = open_settings();
    auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    require(caption && !caption->text().contains("Static main profile photo editing is enabled."),
        "Revoked photo permission remained enabled");
    capture_business_host(actions.host, directory, "photo-revoked-settings");
    signal("photo-revoked-ready");
    await("photo-revoked-checked");
    std::cout << "[bots-photo] " << scenario.toStdString() << " ok\n";
}

void verify_business_bot_username(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    require(actions.open_username && actions.open_bio && actions.open_self && actions.open_peer
        && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual username adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Username barrier failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual username device checkpoint missing");
    };
    const auto capture = [&](const QString& name) { capture_business_host(actions.host, directory, name); };
    const auto close = [&](QWidget* widget) {
        QPointer<QWidget> pending(widget);
        auto* dialog = qobject_cast<QDialog*>(widget);
        require(dialog, "Actual username workflow dialog missing");
        dialog->reject();
        require(wait_for([&] { return (!pending || !pending->isVisible()) && animations_finished(actions.host); }),
            "Actual username workflow dialog did not close");
    };
    const auto self_has_username = [](QWidget* page, const QString& expected) {
        if (!page || !page->isVisible()) {
            return false;
        }
        bool found = false;
        for (auto* label : page->findChildren<QLabel*>()) {
            if (label->property("nativeProfileLinkTarget").toString() == "username"
                && label->isVisibleTo(page)) {
                if (expected.isEmpty() || !label->visibleRegion().contains(label->rect())
                    || label->property("nativeProfileLinkText").toString() != "@" + expected) {
                    return false;
                }
                found = true;
            }
        }
        return expected.isEmpty() || found;
    };
    const auto open_username = [&](const QString& expected) -> QWidget* {
        auto* page = actions.open_username();
        require(page && wait_for([&] {
            auto* input = page->findChild<QLineEdit*>("accountUsernameInput");
            return input && input->isEnabled() && input->text() == (expected.isEmpty() ? QString() : "@" + expected);
        }), "Actual username form did not load canonical value");
        auto* save = page->findChild<QPushButton*>("projectAccountUsernameSave");
        require(save && save->height() >= QFontMetricsF(save->font()).height() + 7,
            "Actual username Save glyphs do not fit");
        return page;
    };
    const auto cancel_username = [&](QWidget* page) {
        QPushButton* cancel = nullptr;
        for (auto* button : page->findChildren<QPushButton*>()) if (button->text() == "Cancel") cancel = button;
        QPointer<QWidget> pending(page);
        click(cancel);
        require(wait_for([&] { return (!pending || !pending->isVisible()) && animations_finished(actions.host); }),
            "Actual username Cancel did not close the current form");
    };

    if (scenario == "peer") {
        require(actions.open_peer(), "Actual username peer did not open");
        auto* link = actions.host->findChild<QLabel*>("detailLink");
        auto* qr = actions.host->findChild<QToolButton*>("detailPeerQr");
        const auto check = [&](const QString& expected) {
            require(wait_for([&] {
                return link && qr && qr->property("profileHandle").toString() == expected
                    && (expected.isEmpty() ? !qr->isVisible() && !link->isVisible() && link->text().isEmpty()
                        : qr->isVisible() && link->isVisibleTo(actions.host)
                            && link->visibleRegion().contains(link->rect())
                            && link->text().contains("@" + expected));
            }), "Actual peer username/link differs from current service data");
        };
        check("seed_username");
        capture("username-peer-loaded");
        click(qr);
        QPointer<QDialog> qr_page;
        require(wait_for([&] { qr_page = visible_dialog("profileQrModal"); return bool(qr_page); }),
            "Actual peer username QR did not open");
        QPointer<NativePeerQrSurface> surface;
        for (auto* widget : qr_page->findChildren<QWidget*>()) {
            if (auto* candidate = dynamic_cast<NativePeerQrSurface*>(widget)) surface = candidate;
        }
        require(surface, "Actual peer username QR surface missing");
        // The source bloom lasts 800ms; its center plane keeps moving afterward.
        // Observe actual modules without requiring that continuous animation to stop.
        QElapsedTimer bloom, modules_visible;
        bloom.start();
        int patterned_rows = 0;
        const auto expected_link = QString("telegram-like://user/seed_username");
        const bool qr_ready = wait_for([&] {
            if (!surface || surface->property("qrPayload").toString() != expected_link) {
                modules_visible.invalidate();
                return false;
            }
            const auto image = surface->grab().toImage();
            const auto card = surface->cardGeometry();
            const auto area = card.adjusted(card.width() / 12, card.height() / 12,
                -card.width() / 12, -card.height() / 4);
            const auto ratio = image.devicePixelRatio();
            const auto sample = image.copy(QRect(qRound(area.x() * ratio), qRound(area.y() * ratio),
                qRound(area.width() * ratio), qRound(area.height() * ratio)).intersected(image.rect()));
            if (sample.width() < 8 || sample.height() < 8) {
                modules_visible.invalidate();
                return false;
            }
            patterned_rows = 0;
            for (const int row : {1, 2, 3}) {
                int transitions = 0;
                bool previous = false;
                for (int column = 0; column != sample.width(); ++column) {
                    const bool dark = qGray(sample.pixel(column, row * sample.height() / 4)) < 160;
                    if (column && dark != previous) ++transitions;
                    previous = dark;
                }
                if (transitions >= 8) ++patterned_rows;
            }
            if (patterned_rows < 2) {
                modules_visible.invalidate();
                return false;
            }
            if (!modules_visible.isValid()) modules_visible.start();
            return bloom.elapsed() >= 800 && modules_visible.elapsed() >= 150;
        });
        QFile qr_observation(directory.filePath("username-peer-qr-observation.json"));
        require(qr_observation.open(QIODevice::WriteOnly)
            && qr_observation.write(QJsonDocument(QJsonObject{{"ready", qr_ready},
                {"payload", surface ? surface->property("qrPayload").toString() : QString()},
                {"card", surface ? rectangle_json(surface->cardGeometry()) : QJsonObject()},
                {"patterned_rows", patterned_rows}, {"elapsed_ms", int(bloom.elapsed())}}).toJson()) > 0,
            "Actual peer QR observation could not be saved");
        if (!qr_ready) {
            capture("username-peer-qr-not-ready");
            if (surface) surface->grab().save(directory.filePath("username-peer-qr-surface-not-ready.png"));
        }
        require(qr_ready, "Actual peer username QR modules did not become visible after bloom");
        capture("username-peer-qr");
        for (const auto& stage : {std::pair{"live", "live_username"}, {"clear", ""}, {"owner", "owner_username"}}) {
            signal("username-peer-" + QString(stage.first) + "-ready");
            await("username-peer-" + QString(stage.first) + "-committed");
            if (QString(stage.first) == "live") {
                require(wait_for([&] { return !qr_page || !qr_page->isVisible(); }),
                    "Retired username QR stayed open after the service mutation");
            }
            check(stage.second);
            capture("username-peer-" + QString(stage.first));
        }
        actions.select_chat(false);
        actions.retire_context();
        signal("username-peer-retired-ready");
        await("username-peer-retired-committed");
        require(wait_for([&] { return !qr->isVisible() && !link->text().contains("retired_username"); }),
            "Retired peer context accepted a new username");
        capture("username-peer-retired");
        std::cout << "[bots-username] peer ok\n";
        return;
    }
    if (scenario == "restore") {
        auto* owner = actions.open_bio();
        auto* row = owner ? owner->findChild<NativeSettingsRow*>("accountInformationUsername") : nullptr;
        require(row && wait_for([&] { return row->value() == "@restore_username"; }),
            "Cold owner page did not restore persisted username");
        capture("username-restored-owner");
        auto* form = open_username("restore_username");
        capture("username-restored-form");
        cancel_username(form);
        close(owner);
        auto* self = actions.open_self();
        require(self && wait_for([&] { return self_has_username(self, "restore_username"); }),
            "Cold self profile did not restore persisted public link");
        capture_business_host(actions.host, directory, "username-restored-self", [&] {
            return self_has_username(self, "restore_username");
        });
        std::cout << "[bots-username] restore ok\n";
        return;
    }

    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_256");
            return checkbox && checkbox->isEnabled() && page->findChild<QLabel*>("businessBotExecutionUnavailable");
        }), "Actual username permission page did not load");
        return page;
    };
    const auto toggle = [&](QDialog* page, bool expected) {
        auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_256");
        if (!checkbox->isVisible()) click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_profile"));
        require(wait_for([&] { return checkbox->isVisible() && checkbox->isEnabled(); })
            && checkbox->isChecked() != expected, "Actual requested username permission differs");
        click(checkbox);
        require(checkbox->isChecked() == expected, "Actual username checkbox did not change");
        if (expected) {
            QPointer<QDialog> warning;
            require(wait_for([&] {
                warning = visible_dialog("businessBotPermissionWarning");
                return bool(warning);
            }), "Actual username permission warning did not open");
            auto* body = warning->findChild<QTextBrowser*>("nativeMessageText");
            const auto expected_warning = nativeBusinessLabel("lng_chatbots_warning_username_text")
                .replace("**", "").replace("{bot}", "Studio exact");
            require(body && body->toPlainText() == expected_warning,
                "Actual username warning differs from source consent text");
            capture("username-consent-warning");
            QPushButton* okay = nullptr;
            for (auto* button : warning->findChildren<QPushButton*>()) {
                if (button->text() == "OK") okay = button;
            }
            click(okay);
            require(wait_for([&] { return !warning || !warning->isVisible(); }),
                "Actual username consent warning did not close");
        }
        QPointer<QDialog> pending(page);
        leave_page(page);
        require(wait_for([&] { return !pending || !pending->isVisible(); }), "Actual username consent did not save");
    };
    QPointer<QDialog> settings(open_settings());
    if (scenario == "upgrade") {
        auto* caption = settings->findChild<QLabel*>("businessBotExecutionUnavailable");
        require(caption->text().contains("edit public username")
            && caption->text().contains("Change and save permissions")
            && !caption->text().contains("Public username editing is enabled."), "Old255 silently enabled256");
        capture("username-upgrade-pending");
        signal("username-legacy-ready");
        await("username-legacy-checked");
        toggle(settings, false);
        settings = open_settings();
    }
    toggle(settings, true);
    settings = open_settings();
    require(wait_for([&] {
        return settings->findChild<QLabel*>("businessBotExecutionUnavailable")->text()
            .contains("Public username editing is enabled.");
    }), "Actual granted username capability was not displayed");
    capture("username-authorized-settings");
    close(settings);
    signal("username-consent-ready");

    QPointer<QWidget> owner;
    if (scenario == "save-failure") {
        await("username-bot-fault-checked");
        owner = actions.open_bio();
        auto* row = owner ? owner->findChild<NativeSettingsRow*>("accountInformationUsername") : nullptr;
        require(row && wait_for([&] { return row->value() == "@alice"; }),
            "Failed Bot save changed the actual owner row");
        capture("username-bot-fault-owner");
        signal("username-recover-ready");
    }
    await("username-committed");
    if (!owner) {
        signal("username-owner-query-started");
        owner = actions.open_bio();
    }
    auto* row = owner ? owner->findChild<NativeSettingsRow*>("accountInformationUsername") : nullptr;
    require(row, "Actual owner username row missing");
    if (scenario == "stale-read") {
        await("username-remote-after-held");
        require(wait_for([&] { return row->value() == "Loading..."; }), "Actual username invalidation was not consumed");
        signal("username-old-result-release");
    }
    const auto initial = scenario == "stale-read" ? QString("stale_username") : QString("bot_username");
    require(wait_for([&] { return row->value() == "@" + initial; }), "Actual owner username did not load or rejected newer data");
    capture("username-owner-loaded");
    if (scenario == "stale-read") signal("username-stale-read-checked");
    signal("username-live-ready");
    await("username-live-committed");
    require(wait_for([&] { return row->value() == "@live_username"; }), "Open owner username row stayed stale");
    capture("username-owner-live");
    auto* form = open_username("live_username");
    auto* input = form->findChild<QLineEdit*>("accountUsernameInput");
    input->setText("local_draft");
    signal("username-dirty-ready");
    await("username-dirty-committed");
    require(wait_for([&] { return row->value() == "@different_username"; }) && input->text() == "local_draft",
        "Remote username update discarded local draft or left owner row stale");
    capture("username-owner-draft-kept");
    auto* copy = form->findChild<QPushButton*>("projectAccountUsernameCopy");
    require(copy && wait_for([&] { return copy->isVisible() && copy->isEnabled(); }),
        "Current persisted username link did not become copyable");
    const auto clipboard_before = QApplication::clipboard()->text();
    click(copy);
    require(QApplication::clipboard()->text() == "telegram-like://user/different_username",
        "Copy Link exposed a retired username or unsaved draft");
    QApplication::clipboard()->setText(clipboard_before);
    if (scenario == "save-failure") {
        auto* save = form->findChild<QPushButton*>("projectAccountUsernameSave");
        auto* status = form->findChild<QLabel*>("accountUsernameCheck");
        require(wait_for([&] { return save && save->isEnabled(); }), "Actual username draft never became saveable");
        click(save);
        require(wait_for([&] { return save->isEnabled() && status->text().contains("Could not save"); })
            && input->text() == "local_draft", "Failed owner save lost draft or did not offer retry");
        require(wait_for([&] { return row->value() == "@different_username"; }), "Failed owner save failed canonical readback");
        capture("username-owner-save-failure");
        QPointer<QWidget> pending(form);
        click(save);
        require(wait_for([&] { return (!pending || !pending->isVisible()) && row->value() == "@local_draft"; }),
            "Actual owner retry did not persist username and refresh parent row");
        signal("username-owner-retry-ready");
        await("username-owner-retry-checked");
    } else {
        cancel_username(form);
    }
    const auto reopened = scenario == "save-failure" ? QString("local_draft") : QString("different_username");
    form = open_username(reopened);
    capture("username-owner-reopened");
    cancel_username(form);
    close(owner);

    QPointer<QWidget> self(actions.open_self());
    require(self && wait_for([&] { return self_has_username(self, reopened); }), "Actual self username did not load");
    for (const auto& stage : {std::pair{"self", QString("self_username")},
                              {"boundary", QString("a") + QString(31, 'z')}, {"clear", QString()}}) {
        signal("username-" + QString(stage.first) + "-ready");
        await("username-" + QString(stage.first) + "-committed");
        require(wait_for([&] { return self_has_username(self, stage.second); }),
            "Open self username/link did not follow canonical mutation");
        capture_business_host(actions.host, directory, "username-self-" + QString(stage.first), [&] {
            return self_has_username(self, stage.second);
        });
    }
    close(self);
    form = open_username({});
    capture("username-cleared-form");
    cancel_username(form);
    settings = open_settings();
    toggle(settings, false);
    settings = open_settings();
    require(!settings->findChild<QLabel*>("businessBotExecutionUnavailable")->text()
        .contains("Public username editing is enabled."), "Revoked username permission remained enabled");
    capture("username-revoked-settings");
    signal("username-revoked-ready");
    await("username-revoked-checked");
    std::cout << "[bots-username] " << scenario.toStdString() << " ok\n";
}

void verify_business_bot_bio(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    require(actions.open_bio && actions.open_self && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual bio workflow adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Bio barrier failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual Bot bio device checkpoint missing");
    };
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
            auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_64");
            return caption && checkbox && checkbox->isEnabled();
        }), "Actual bio permission page did not load");
        return page;
    };
    const auto toggle_bio = [&](QDialog* page, bool expected) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_profile"));
        auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_64");
        require(wait_for([&] { return checkbox && checkbox->isVisible() && checkbox->isEnabled(); })
            && checkbox->isChecked() != expected, "Actual requested bio permission differs");
        click(checkbox);
        require(checkbox->isChecked() == expected, "Actual bio checkbox did not change");
        QPointer<QDialog> pending(page);
        leave_page(page);
        require(wait_for([&] { return !pending || !pending->isVisible(); }), "Actual bio consent save failed");
    };
    QPointer<QDialog> page(open_settings());
    if (scenario == "upgrade") {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        require(caption->text().contains("edit profile bio")
            && caption->text().contains("Change and save permissions")
            && !caption->text().contains("Profile bio editing is enabled."), "Old63 silently enabled64");
        capture_business_host(actions.host, directory, "bio-upgrade-pending");
        signal("bio-legacy-ready");
        await("bio-legacy-checked");
        toggle_bio(page, false);
        page = open_settings();
    }
    toggle_bio(page, true);
    page = open_settings();
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && caption->text().contains("Profile bio editing is enabled.")
            && !caption->text().contains("Change and save permissions");
    }), "Actual bio capability not enabled after owner consent");
    capture_business_host(actions.host, directory, "bio-authorized-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Bio settings did not close");
    signal("bio-consent-ready");
    await("bio-committed");
    QPointer<QWidget> editor(actions.open_bio());
    const auto field = [&]() -> NativeTaggedTextEdit* {
        return editor ? editor->findChild<NativeTaggedTextEdit*>("accountInformationBio") : nullptr;
    };
    const auto ready_bio = [&](const QString& value) {
        return wait_for([&] { return field() && field()->isEnabled() && field()->toPlainText() == value; });
    };
    const auto capture_editor = [&](const QString& frame) {
        require(editor && editor->grab().save(directory.filePath(frame + ".png")), "Actual bio editor capture failed");
    };
    const auto close_editor = [&] {
        require(editor, "Actual bio editor missing");
        qobject_cast<QDialog*>(editor.data())->reject();
        require(wait_for([&] { return !editor || !editor->isVisible(); }), "Actual bio editor did not close");
    };
    require(ready_bio("Bot Multi Word Bio"), "Actual owner bio did not load after Bot update");
    capture_editor("bio-owner-loaded");
    signal("bio-live-ready");
    await("bio-live-committed");
    require(ready_bio("Live Bot Bio"), "Clean owner editor did not refresh from Bot hint");
    capture_editor("bio-owner-live");
    field()->setPlainText("Unsaved local draft");
    signal("bio-dirty-ready");
    await("bio-dirty-committed");
    auto* status = editor->findChild<QLabel*>("accountProjectBioStatus");
    auto* save = editor->findChild<QPushButton*>("accountProjectBioSave");
    require(wait_for([&] { return status && status->text() == "Bio changed. Your draft was kept."; })
        && field()->toPlainText() == "Unsaved local draft" && save && save->isEnabled(),
        "External bio change lost the unsaved owner draft");
    capture_editor("bio-owner-draft-kept");
    close_editor();
    editor = actions.open_bio();
    require(ready_bio("Other Bot Bio"), "Reopened bio differs from canonical external value");
    capture_editor("bio-owner-reopened");
    close_editor();
    QPointer<QWidget> self(actions.open_self());
    require(self && wait_for([&] { return self->property("projectProfileBio").toString() == "Other Bot Bio"; }),
        "Actual self profile initial bio did not load");
    signal("bio-self-ready");
    await("bio-self-committed");
    require(wait_for([&] { return self->property("projectProfileBio").toString() == "Self Profile Bot Bio"; }),
        "Actual self profile did not refresh from Bot hint");
    const auto rendered_bio = [&]() -> NativeTaggedTextEdit* {
        return self ? self->findChild<NativeTaggedTextEdit*>("profileModalBio") : nullptr;
    };
    const auto describe_render = [&](const char* phase) {
        const auto* value = rendered_bio();
        std::cout << "[bio-self-render] " << phase << " page_visible=" << bool(self && self->isVisible())
            << " field_exists=" << bool(value) << " field_visible=" << bool(value && value->isVisible())
            << " text=" << (value ? value->toPlainText().toUtf8().toStdString() : "<missing>") << '\n';
    };
    describe_render("initial");
    const bool render_ready = wait_for([&] {
        const auto* value = rendered_bio();
        return value && value->isVisible() && value->toPlainText() == "Self Profile Bot Bio"
            && animations_finished(self->window());
    });
    describe_render("settled");
    if (!render_ready && self) {
        self->grab().save(directory.filePath("bio-self-failed.png"));
    }
    require(render_ready, "Actual self profile bio presentation differs from loaded value");
    require(self->grab().save(directory.filePath("bio-self-live.png")), "Actual self bio capture failed");
    qobject_cast<QDialog*>(self.data())->reject();
    require(wait_for([&] { return !self || !self->isVisible(); }), "Actual self profile did not close");
    signal("bio-boundary-ready");
    await("bio-boundary-committed");
    editor = actions.open_bio();
    const auto boundary = QString::fromUcs4(U"\U0001f600").repeated(140);
    require(ready_bio(boundary), "Actual owner bio did not restore140 supplementary characters");
    auto* counter = editor->findChild<QLabel*>("accountInformationBioRemaining");
    save = editor->findChild<QPushButton*>("accountProjectBioSave");
    require(counter && counter->text() == "0" && save && !save->isEnabled(), "Bio scalar140 count/no-op differs");
    field()->setPlainText(boundary + QString::fromUcs4(U"\U0001f600"));
    require(counter->text() == "-1" && !save->isEnabled(), "Bio141 supplementary enabled Save");
    field()->setPlainText(boundary);
    const auto header_layout = [&] {
        auto* cover = editor->findChild<QWidget*>("accountInformationCover");
        auto* identity = editor->findChild<QWidget*>("accountInformationIdentity");
        auto* name = editor->findChild<QLabel*>("accountInformationName");
        auto* online = editor->findChild<QLabel*>("accountInformationStatus");
        const auto bounds = [&](QWidget* widget) {
            return widget ? QRect(widget->mapTo(editor, QPoint()), widget->size()) : QRect();
        };
        const bool ready = cover && identity && name && online && field()
            && bounds(cover).contains(bounds(identity)) && bounds(identity).contains(bounds(name))
            && bounds(identity).contains(bounds(online)) && bounds(cover).bottom() < bounds(field()).top();
        return QJsonObject{{"ready", ready}, {"cover", rectangle_json(bounds(cover))},
            {"identity", rectangle_json(bounds(identity))}, {"name", rectangle_json(bounds(name))},
            {"online", rectangle_json(bounds(online))}, {"bio", rectangle_json(bounds(field()))}};
    };
    std::cout << "[bio-editor-layout] initial "
        << QJsonDocument(header_layout()).toJson(QJsonDocument::Compact).constData() << '\n';
    const bool header_ready = wait_for([&] { return header_layout().value("ready").toBool(); });
    std::cout << "[bio-editor-layout] settled "
        << QJsonDocument(header_layout()).toJson(QJsonDocument::Compact).constData() << '\n';
    if (!header_ready) {
        capture_editor("bio-owner-140-failed");
    }
    require(header_ready, "Long bio overlaps or clips the owner identity cover");
    field()->moveCursor(QTextCursor::End);
    field()->ensureCursorVisible();
    const auto describe_cursor = [&](const char* phase) {
        std::cout << "[bio-editor-scroll] " << phase << " position=" << field()->textCursor().position()
            << " document_characters=" << field()->document()->characterCount()
            << " logical_utf16=" << field()->toPlainText().size() << " at_end=" << field()->textCursor().atEnd()
            << " cursor=" << QJsonDocument(rectangle_json(field()->cursorRect())).toJson(QJsonDocument::Compact).constData()
            << " viewport=" << QJsonDocument(rectangle_json(field()->viewport()->rect())).toJson(QJsonDocument::Compact).constData()
            << " value=" << field()->verticalScrollBar()->value()
            << " maximum=" << field()->verticalScrollBar()->maximum() << '\n';
    };
    describe_cursor("initial");
    // Inline emoji use physical document objects; logical Unicode indices differ.
    const bool end_ready = wait_for([&] {
        return field()->textCursor().atEnd() && field()->viewport()->rect().contains(field()->cursorRect());
    });
    describe_cursor("settled");
    if (!end_ready) {
        capture_editor("bio-owner-140-end-failed");
    }
    require(end_ready, "Restored140-character bio end is not reachable in the bounded editor");
    capture_editor("bio-owner-140");
    close_editor();
    signal("bio-clear-ready");
    await("bio-clear-committed");
    editor = actions.open_bio();
    require(ready_bio(QString()), "Actual owner cleared bio did not reload");
    capture_editor("bio-owner-cleared");
    close_editor();
    page = open_settings();
    toggle_bio(page, false);
    page = open_settings();
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && !caption->text().contains("Profile bio editing is enabled.");
    }), "Revoked64 still advertised enabled");
    capture_business_host(actions.host, directory, "bio-revoked-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Revoked bio page did not close");
    signal("bio-revoked-ready");
    await("bio-revoked-checked");
    std::cout << "[bots-bio] " << scenario.toStdString() << " ok\n";
}

void verify_business_bot_name(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    require(actions.open_name && design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual name workflow adapter/theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile file(directory.filePath(name));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Name barrier failed");
    };
    const auto await = [&](const QString& name) {
        require(wait_for([&] { return QFile::exists(directory.filePath(name)); }, 15000),
            "Actual Bot name device checkpoint missing");
    };
    const auto open_settings = [&]() -> QDialog* {
        auto* page = actions.open_page();
        require(page && wait_for([&] {
            auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
            auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_32");
            return caption && checkbox && checkbox->isEnabled();
        }), "Actual name permission page did not load");
        return page;
    };
    const auto toggle_name = [&](QDialog* page, bool expected) {
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_profile"));
        auto* checkbox = page->findChild<QCheckBox*>("businessBotPermission_32");
        require(wait_for([&] { return checkbox && checkbox->isVisible() && checkbox->isEnabled(); })
            && checkbox->isChecked() != expected, "Actual requested name permission differs");
        click(checkbox);
        require(checkbox->isChecked() == expected, "Actual name checkbox did not change");
        QPointer<QDialog> pending(page);
        leave_page(page);
        require(wait_for([&] { return !pending || !pending->isVisible(); }), "Actual name consent save failed");
    };
    QPointer<QDialog> page(open_settings());
    if (scenario == "upgrade") {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        require(caption->text().contains("edit profile name")
            && caption->text().contains("Change and save permissions")
            && !caption->text().contains("Profile name editing is enabled."), "Old31 silently enabled32");
        capture_business_host(actions.host, directory, "name-upgrade-pending");
        signal("name-legacy-ready");
        await("name-legacy-checked");
        toggle_name(page, false);
        page = open_settings();
    }
    toggle_name(page, true);
    page = open_settings();
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && caption->text().contains("Profile name editing is enabled.")
            && !caption->text().contains("Change and save permissions");
    }), "Actual name capability not enabled after owner consent");
    capture_business_host(actions.host, directory, "name-authorized-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Name settings did not close");
    signal("name-consent-ready");
    await("name-committed");
    const auto check_name = [&](const QString& first, const QString& last, const QString& frame) {
        QPointer<QWidget> dialog(actions.open_name());
        require(dialog && wait_for([&] { return dialog->property("profileNameLoaded").toBool(); }),
            "Actual owner name did not load after Bot update");
        auto* first_input = dialog->findChild<NativeTaggedTextEdit*>("profileEditFirstName");
        auto* last_input = dialog->findChild<NativeTaggedTextEdit*>("profileEditLastName");
        require(first_input && last_input && first_input->toPlainText() == first && last_input->toPlainText() == last,
            "Actual owner name boundaries differ after Bot update");
        require(wait_for([&] { return animations_finished(dialog); }),
            "Actual owner name animations did not settle");
        require(dialog->grab().save(directory.filePath(frame + ".png")), "Actual owner name capture failed");
        static_cast<QDialog*>(dialog.data())->reject();
        require(wait_for([&] { return !dialog || !dialog->isVisible(); }), "Actual owner name did not close");
    };
    check_name("Bot Multi Word", "Family Multi Word", "name-owner-loaded");
    check_name("Bot Multi Word", "Family Multi Word", "name-owner-reopened");
    signal("name-boundary-ready");
    await("name-boundary-committed");
    check_name(QString::fromUcs4(U"\U0001f600").repeated(64), QString::fromUcs4(U"\U0001f680").repeated(64),
        "name-owner-64-each");
    page = open_settings();
    toggle_name(page, false);
    page = open_settings();
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && !caption->text().contains("Profile name editing is enabled.");
    }), "Revoked32 still advertised enabled");
    capture_business_host(actions.host, directory, "name-revoked-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Revoked name page did not close");
    signal("name-revoked-ready");
    await("name-revoked-checked");
    std::cout << "[bots-name] " << scenario.toStdString() << " ok\n";
}

void verify_business_bot_deletion(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    const bool only_delete = scenario == "delete-only";
    const bool received = parameters.value("received").toBool();
    const uint expected_mask = only_delete ? (received ? 17 : 9) : (received ? 31 : 15);
    const QString capability = received ? "Deletion of received messages is enabled."
        : "Deletion of this bot's sent messages is enabled.";
    const QString bar_capability = received ? "Can delete received messages" : "Can delete this bot's messages";
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual deletion theme or scale differs");
    const auto signal = [&](const QString& name) {
        QFile output(directory.filePath(name));
        require(output.open(QIODevice::WriteOnly) && output.write("ready") == 5, "Deletion barrier failed");
    };
    const auto capture = [&](const QString& name) {
        capture_business_host(actions.host, directory, name);
    };
    actions.select_chat(true);
    auto* bar = actions.host->findChild<QWidget*>("businessBotChatBar");
    require(bar, "Actual deletion chat bar absent");
    auto* toggle = bar->findChild<QPushButton*>("businessBotChatToggle");
    auto* status = bar->findChild<QLabel*>("businessBotChatStatus");
    require(toggle && status, "Actual deletion controls absent");
    const auto settled = [&] { return !bar->property("requestPending").toBool(); };
    if (scenario == "upgrade") {
        for (int step = 0; step != 2; ++step) {
            QPointer<QDialog> page(actions.open_page());
            require(page, "Actual deletion upgrade page missing");
            require(wait_for([&] {
                auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
                return caption && caption->text().contains(step == 0
                    ? "Change and save permissions" : "Mark as read is enabled.")
                    && !caption->text().contains(capability);
            }), "Actual legacy deletion activation boundary differs");
            capture(step == 0 ? "deletion-upgrade-pending" : "deletion-upgrade-disabled");
            if (step == 0) {
                signal("deletion-legacy-ready");
                require(wait_for([&] { return QFile::exists(directory.filePath("deletion-legacy-checked")); }),
                    "Actual legacy deletion denial missing");
            }
            click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
            auto* permission = page->findChild<QCheckBox*>(received ? "businessBotPermission_16" : "businessBotPermission_8");
            require(wait_for([&] { return permission && permission->isVisible() && permission->isEnabled(); }),
                "Actual Delete Sent permission control unavailable");
            require(permission->isChecked() == (step == 0), "Actual requested Delete Sent differs");
            click(permission);
            require(permission->isChecked() == (step != 0), "Actual Delete Sent did not change");
            leave_page(page);
            require(wait_for([&] { return !page || !page->isVisible(); }),
                "Actual deletion permission save/readback did not close");
        }
    }
    require(wait_for([&] { return bar->isVisible() && settled()
        && bar->property("executionPermissions").toUInt() == expected_mask
        && status->text().contains(bar_capability); }),
        "Actual Delete Sent capability absent");
    const auto target_row = [&]() -> QModelIndex {
        for (auto* view : actions.host->findChildren<BubbleListView*>()) {
            if (!view->isVisible() || !view->model()) {
                continue;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                if (index.data(BubbleMessageModel::MessageIdRole).toString()
                    == parameters.value("target_message_id").toString()) {
                    view->scrollTo(index, QAbstractItemView::PositionAtBottom);
                    return index;
                }
            }
        }
        return {};
    };
    require(wait_for([&] { return target_row().isValid(); }), "Actual Bot deletion target row absent");
    if (received) {
        require(!target_row().data(BubbleMessageModel::OutgoingRole).toBool(),
            "Actual received deletion target is not incoming");
    } else {
        require(target_row().data(BubbleMessageModel::BusinessBotAuthorRole).toMap().value("id").toString()
            == parameters.value("bot_id").toString(), "Deletion target lost trusted Bot author");
    }
    capture("deletion-before");
    if (only_delete) {
        require(!toggle->isVisible(), "Delete-only connection invented a source Stop control");
    } else {
        require(wait_for([&] { return settled() && toggle->isVisible() && toggle->isEnabled(); }),
            "Actual deletion pause did not settle");
        click(toggle);
        require(wait_for([&] { return settled() && bar->property("paused").toBool(); }),
            "Actual deletion Pause failed");
        capture("deletion-paused");
        signal("deletion-paused-ready");
        require(wait_for([&] { return QFile::exists(directory.filePath("deletion-paused-checked")); }),
            "Actual paused deletion denial missing");
        click(toggle);
        require(wait_for([&] { return settled() && !bar->property("paused").toBool()
            && bar->property("executionPermissions").toUInt() == expected_mask; }), "Deletion Resume failed");
        capture("deletion-resumed");
    }
    signal("deletion-ready");
    require(wait_for([&] { return QFile::exists(directory.filePath("deletion-committed"))
        && !target_row().isValid(); }, 12000), "Actual Bot delete push did not remove native row");
    capture("deletion-after");
    signal("deletion-observed");
    QPointer<QDialog> page(actions.open_page());
    require(page, "Actual deletion settings page absent");
    require(wait_for([&] {
        auto* caption = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return caption && caption->text().contains(capability);
    }), "Actual deletion settings capability missing");
    capture("deletion-settings");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Deletion settings close failed");
    auto* settings = bar->findChild<QToolButton*>("businessBotChatSettings");
    require(wait_for([&] { return settled() && settings && settings->isVisible() && settings->isEnabled(); }),
        "Actual deletion Revoke control unavailable");
    click(settings);
    QMenu* menu = nullptr;
    require(wait_for([&] { menu = bar->findChild<QMenu*>("businessBotChatMenu"); return menu && menu->isVisible(); }),
        "Actual deletion menu missing");
    QAction* remove = nullptr;
    for (auto* action : menu->actions()) {
        if (action->objectName() == "businessBotChatRemove") {
            remove = action;
        }
    }
    require(remove && remove->isEnabled(), "Actual deletion Revoke action unavailable");
    click(menu, menu->actionGeometry(remove).center());
    require(wait_for([&] { return settled() && !bar->isVisible(); }), "Actual deletion Revoke failed");
    capture("deletion-removed");
    signal("deletion-removed-ready");
    require(wait_for([&] { return QFile::exists(directory.filePath("deletion-removed-checked")); }),
        "Actual removed deletion replay denial missing");
    signal("deletion-native-done");
    std::cout << (received ? "[bots-received-deletion] actual native incoming row deletion/upgrade/pause/revoke ok\n"
                           : "[bots-deletion] actual native sent row deletion/upgrade/pause/revoke ok\n");
}

void verify_business_bot_execution(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual execution theme/scale differs");
    const auto signal = [&](const QString& name) {
        QFile output(directory.filePath(name));
        require(output.open(QIODevice::WriteOnly) && output.write("ready") == 5, "Execution barrier failed");
    };
    const auto capture = [&](const QString& name) {
        capture_business_host(actions.host, directory, name);
    };
    const auto font_file = parameters.value("cjk_font").toString();
    if (!font_file.isEmpty()) {
        const auto id = QFontDatabase::addApplicationFont(font_file);
        const auto families = QFontDatabase::applicationFontFamilies(id);
        require(id >= 0 && !families.isEmpty(), "Owned CJK font fixture unavailable");
        QFontDatabase::addApplicationFallbackFontFamily(QChar::Script_Han, families.front());
        QTextLayout layout(parameters.value("bot_name").toString(), QApplication::font());
        layout.beginLayout();
        layout.createLine();
        layout.endLayout();
        bool shaped = false;
        for (const auto& run : layout.glyphRuns()) {
            for (const auto glyph : run.glyphIndexes()) {
                require(glyph != 0, "Owned CJK font fixture retained missing glyphs");
                shaped = true;
            }
        }
        require(shaped, "Owned CJK font fixture did not shape the actual name");
        QFile output(directory.filePath("execution-font.json"));
        require(output.open(QIODevice::WriteOnly)
            && output.write(QJsonDocument(QJsonObject{{"family", families.front()},
                {"han_fallback_fixture", true}, {"actual_name_glyphs_present", true}}).toJson()) > 0,
            "Owned font fixture witness missing");
    }
    const auto scenario = parameters.value("case").toString();
    const bool read_case = scenario == "mark-read" || scenario == "read-upgrade";
    const uint expected_mask = read_case ? 7 : 3;
    actions.select_chat(true);
    auto* bar = actions.host->findChild<QWidget*>("businessBotChatBar");
    require(bar, "Actual execution chat bar absent");
    auto* toggle = bar->findChild<QPushButton*>("businessBotChatToggle");
    auto* status = bar->findChild<QLabel*>("businessBotChatStatus");
    require(toggle && status, "Actual execution chat controls absent");
    const auto settled = [&] { return !bar->property("requestPending").toBool(); };
    if (scenario == "reconnect" || scenario == "read-upgrade") {
        for (int step = 0; step != 2; ++step) {
            QPointer<QDialog> reconnect_page(actions.open_page());
            require(reconnect_page, "Actual reconnect settings page missing");
            require(wait_for([&] {
                auto* caption = reconnect_page->findChild<QLabel*>("businessBotExecutionUnavailable");
                return caption && caption->text().contains(step == 0
                    ? (scenario == "read-upgrade" ? "Change and save permissions" : "Reconnect this bot")
                    : (scenario == "read-upgrade" ? "Text access and replies" : "Text access is enabled."));
            }), "Actual legacy or read-only capability caption differs");
            capture(step == 0 ? "execution-reconnect-required" : "execution-reconnected-read-only");
            if (step == 0) {
                signal("execution-legacy-ready");
                require(wait_for([&] { return QFile::exists(directory.filePath("execution-legacy-checked")); }),
                    "Actual legacy no-activation witness missing");
            }
            click(reconnect_page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
            auto* reply = reconnect_page->findChild<QCheckBox*>(scenario == "read-upgrade"
                ? "businessBotPermission_4" : "businessBotPermission_2");
            require(wait_for([&] { return reply && reply->isVisible() && reply->isEnabled(); }),
                "Actual reconnect Reply control unavailable");
            require(reply->isChecked() == (step == 0), "Actual reconnect requested policy differs");
            click(reply);
            require(reply->isChecked() == (step != 0), "Actual reconnect policy did not change");
            leave_page(reconnect_page);
            require(wait_for([&] { return !reconnect_page || !reconnect_page->isVisible(); }),
                "Actual reconnect policy save/readback did not close");
        }
    }
    require(wait_for([&] { return bar->isVisible() && settled()
        && bar->property("executionPermissions").toUInt() == expected_mask; }), "Actual text reply capability absent");
    if (read_case) {
        require(status->text().contains("Mark as read enabled"), "Native effective read capability missing");
        actions.select_chat(false);
        const auto unread = [&]() -> int {
            for (auto* list : actions.host->findChildren<QListWidget*>()) {
                if (!list->isVisible()) {
                    continue;
                }
                for (int row = 0; row < list->count(); ++row) {
                    auto* item = list->item(row);
                    if (item->data(Qt::UserRole).toString() == "conv_alice_bob") {
                        // Main ChatListRole: ChatTitleRole=UserRole+10, then snippet/time/unread.
                        return item->data(Qt::UserRole + 13).toInt();
                    }
                }
            }
            return -1;
        };
        signal("execution-read-unselected");
        require(wait_for([&] { return unread() > 0; }), "Actual unselected incoming unread badge missing");
        capture("execution-before-bot-read");
        signal("execution-read-observed");
        require(wait_for([&] { return QFile::exists(directory.filePath("execution-read-checked"))
            && unread() == 0; }), "Bot read push did not clear actual unselected native unread badge");
        capture("execution-after-bot-read");
        signal("execution-read-rendered");
        actions.select_chat(true);
        require(wait_for([&] { return settled() && bar->isVisible()
            && bar->property("executionPermissions").toUInt() == expected_mask; }),
            "Native read-enabled bar did not settle");
    }
    capture("execution-connected");
    signal("execution-ready");
    const auto actual_row = [&]() -> QModelIndex {
        for (auto* view : actions.host->findChildren<BubbleListView*>()) {
            if (!view->isVisible() || !view->model()) {
                continue;
            }
            for (int row = 0; row < view->model()->rowCount(); ++row) {
                const auto index = view->model()->index(row, 0);
                const auto author = index.data(BubbleMessageModel::BusinessBotAuthorRole).toMap();
                if (author.value("id").toString() == parameters.value("bot_id").toString()
                    && index.data(BubbleMessageModel::TextRole).toString() == "Actual SDK native Bot reply") {
                    view->scrollTo(index, QAbstractItemView::PositionAtBottom);
                    return index;
                }
            }
        }
        return {};
    };
    require(wait_for([&] { return actual_row().isValid(); }, 12000), "Real Bot push lost author in native model");
    const auto row = actual_row();
    require(row.data(BubbleMessageModel::BusinessBotAuthorRole).toMap().value("name").toString()
        == parameters.value("bot_name").toString(), "Native Bot author name differs");
    require(wait_for([&] {
        return QFile::exists(directory.filePath("execution-reply-checked"));
    }), "Actual Bot replay did not finish before owner pause");
    require(wait_for([&] {
        qApp->processEvents();
        return settled() && toggle->isVisible() && toggle->isEnabled();
    }), "Actual execution controls did not settle after message policy refresh");
    capture("execution-attributed-reply");
    click(toggle);
    require(wait_for([&] { return settled() && bar->property("paused").toBool(); }), "Native execution pause failed");
    require(bar->property("executionPermissions").toUInt() == 0
        && status->text().contains("unavailable"), "Paused bar claimed effective reply permission");
    capture("execution-paused");
    signal("execution-paused-ready");
    require(wait_for([&] { return QFile::exists(directory.filePath("execution-paused-checked")); }),
        "Actual paused denial witness missing");
    click(toggle);
    require(wait_for([&] { return settled() && !bar->property("paused").toBool()
        && bar->property("executionPermissions").toUInt() == expected_mask; }), "Native execution resume failed");
    capture("execution-resumed");
    QPointer<QDialog> page(actions.open_page());
    require(page, "Execution settings page absent");
    require(wait_for([&] {
        auto* state = page->findChild<QLabel*>("businessBotExecutionUnavailable");
        return state && state->text().contains("Text access and replies are enabled");
    }), "Settings did not show actual supported text rights");
    capture("execution-settings");
    // Closing an unchanged page keeps its canonical connection and receipt scope.
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Execution settings did not close");
    capture("execution-settings-closed");
    auto* settings = bar->findChild<QToolButton*>("businessBotChatSettings");
    require(wait_for([&] { return settled() && settings && settings->isVisible() && settings->isEnabled(); }),
        "Actual execution Remove control unavailable");
    click(settings);
    QMenu* menu = nullptr;
    require(wait_for([&] {
        menu = bar->findChild<QMenu*>("businessBotChatMenu");
        return menu && menu->isVisible();
    }), "Actual execution menu missing");
    QAction* remove = nullptr;
    for (auto* action : menu->actions()) {
        if (action->objectName() == "businessBotChatRemove") {
            remove = action;
        }
    }
    require(remove && remove->isEnabled(), "Actual execution Remove action unavailable");
    click(menu, menu->actionGeometry(remove).center());
    require(wait_for([&] { return settled() && !bar->isVisible(); }), "Actual execution Remove did not revoke chat");
    capture("execution-removed");
    signal("execution-removed-ready");
    require(wait_for([&] { return QFile::exists(directory.filePath("execution-removed-checked")); }),
        "Actual removed Bot read/write denial witness missing");
    signal("execution-native-done");
    std::cout << "[bots-execution] actual native attributed reply/pause/resume/settings/remove ok\n";
}

void verify_business_bot_chat(const BusinessBotsSmokeActions& actions, const QJsonObject& parameters) {
    const QDir directory(actions.evidence);
    const auto scenario = parameters.value("case").toString();
    require(actions.select_chat && actions.retire_context, "Actual chat selection actions missing");
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual bot chat theme or scale differs");
    const auto capture = [&](const QString& name) {
        require(wait_for([&] { return animations_finished(actions.host); }), "Bot chat animation did not settle");
        qApp->processEvents();
        require(actions.host->grab().save(directory.filePath(name + ".png")), "Original bot chat capture failed");
    };
    const auto signal = [&](const char* name) {
        QFile file(directory.filePath(QLatin1String(name)));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Bot chat barrier failed");
    };
    if (scenario == "empty-selected") {
        QPointer<QDialog> page(actions.open_page());
        require(page && page->isVisible(), "Actual post-delete Bots settings missing");
        require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected"); }),
            "Post-delete canonical bot did not load");
        auto* selected = page->findChild<QRadioButton*>("businessRecipientsSelected");
        auto* all = page->findChild<QRadioButton*>("businessRecipientsAll");
        require(selected && all && selected->isChecked() && !all->isChecked(),
            "Loading an empty selected scope widened it to all chats");
        capture("chat-empty-selected");
        click(selected);
        QPointer<QDialog> picker;
        require(wait_for([&] { picker = visible_dialog("businessRecipientsPicker"); return picker && picker->isVisible(); }),
            "Actual empty selected recipient picker missing");
        click(picker->findChild<QPushButton*>("businessRecipientsCancel"));
        require(wait_for([&] { return !picker || !picker->isVisible(); }), "Actual recipient Cancel failed");
        require(selected->isChecked() && !all->isChecked(), "Recipient Cancel widened the empty selected scope");
        capture("chat-empty-selected-cancel");
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Unchanged empty scope did not close");
        capture("chat-empty-selected-closed");
        std::cout << "[bots-chat] empty-selected ok\n";
        return;
    }
    actions.select_chat(true);
    auto* bar = actions.host->findChild<QWidget*>("businessBotChatBar");
    require(bar != nullptr, "Production bot chat bar missing");
    auto* toggle = bar->findChild<QPushButton*>("businessBotChatToggle");
    auto* retry = bar->findChild<QPushButton*>("businessBotChatRetry");
    auto* status = bar->findChild<QLabel*>("businessBotChatStatus");
    auto* settings = bar->findChild<QToolButton*>("businessBotChatSettings");
    require(toggle && retry && status && settings, "Production bot chat controls missing");
    const auto settled = [&] { return !bar->property("requestPending").toBool(); };
    const auto visible_status = [&] {
        return bar->isVisibleTo(actions.host) && status->isVisibleTo(actions.host)
            && actions.host->rect().contains(QRect(status->mapTo(actions.host, QPoint()), status->size()));
    };
    if (scenario == "ineligible") {
        require(wait_for([&] { return QFile::exists(directory.filePath("ineligible-chat-returned")) && settled(); }),
            "Actual nonordinary peer query was not witnessed");
        require(!bar->isVisible(), "Ineligible bot peer showed a retrying chat control bar");
        capture("chat-ineligible-hidden");
        std::cout << "[bots-chat] ineligible ok\n";
        return;
    }
    if (scenario == "old") {
        require(wait_for([&] { return QFile::exists(directory.filePath("old-chat-returned")) && settled(); }),
            "Old provider query was not witnessed");
        require(!bar->isVisible(), "Old service invented a bot chat capability");
        capture("chat-old-provider");
        std::cout << "[bots-chat] old-provider ok\n";
        return;
    }
    require(wait_for([&] { return bar->isVisible() && settled(); }), "Actual bot chat state not shown");
    if (scenario == "load-retry") {
        require(visible_status() && status->text().contains("could not be loaded") && retry->isVisible(),
            "Actual initial chat error was not visibly shown");
        capture("chat-load-error");
        click(retry);
        require(wait_for([&] { return settled() && settings->isVisible() && !retry->isVisible(); }),
            "Read-only initial chat retry failed");
    }
    require(visible_status() && status->text().contains("not available"), "Bar claimed unavailable execution worked");
    require(bar->property("conversationId").toString() == "conv_alice_bob", "Bot chat bar targets a different peer");
    if (scenario == "long-name") {
        auto* name = bar->findChild<QLabel*>("businessBotChatName");
        require(name && name->text() == QString(64, QLatin1Char('W')) && name->toolTip() == name->text(),
            "Long actual identity was replaced or lost its full accessible tooltip");
        require(actions.host->rect().contains(QRect(settings->mapTo(actions.host, QPoint()), settings->size()))
            && actions.host->rect().contains(QRect(toggle->mapTo(actions.host, QPoint()), toggle->size())),
            "Long bot name displaced the actual chat controls outside the host");
    }
    capture("chat-connected");
    if (scenario == "deleted-bot") {
        signal("delete-bot-ready");
        require(wait_for([&] { return settled() && !bar->isVisible(); }),
            "Committed bot account deletion did not invalidate the selected-peer bar");
        capture("chat-bot-account-deleted");
        std::cout << "[bots-chat] deleted-bot ok\n";
        return;
    }
    if (scenario == "private") {
        signal("private-chat-ready");
        require(wait_for([&] { return settled() && bar->property("paused").toBool(); }),
            "Actual owner-private chat invalidation did not reread");
        capture("chat-private-paused");
        std::cout << "[bots-chat] private ok\n";
        return;
    }
    if (scenario != "read-only" && scenario != "capacity") {
        require(toggle->isVisible() && toggle->text() == "Stop", "Source Stop control missing");
        click(toggle);
        if (scenario == "rebind" || scenario == "retire") {
            require(wait_for([&] { return QFile::exists(directory.filePath("chat-write-committed")); }),
                "Actual pending chat write did not reach barrier");
            if (scenario == "retire") {
                actions.retire_context();
            }
            actions.select_chat(false);
            require(!bar->isVisible(), "Former peer bar survived actual selection clear");
            signal("chat-write-release");
            require(wait_for([&] { return QFile::exists(directory.filePath("chat-write-returned")); }),
                "Actual held chat reply did not return");
            require(wait_for([&] { qApp->processEvents(); return !bar->isVisible(); }),
                "Retired chat reply resurrected a former bar");
            capture("chat-retired-hidden");
            if (scenario == "rebind") {
                actions.select_chat(true);
                require(wait_for([&] { return settled() && bar->isVisible() && bar->property("paused").toBool(); }),
                    "Rebound actual peer did not load durable paused state");
                capture("chat-rebound-paused");
            }
            std::cout << "[bots-chat] " << scenario.toStdString() << " ok\n";
            return;
        }
        if (scenario == "save-retry" || scenario == "conflict") {
            require(wait_for([&] { return settled() && retry->isVisible(); }), "Failed chat update did not offer retry");
            require(visible_status() && !bar->property("paused").toBool(), "Failed chat write became optimistic success");
            capture("chat-write-error");
            if (scenario == "conflict") {
                require(!toggle->isVisible(), "Conflict readback did not load the current read-only policy");
                std::cout << "[bots-chat] conflict ok\n";
                return;
            }
            click(retry);
            require(wait_for([&] { return settled() && !retry->isVisible(); }), "Chat readback retry failed");
            click(toggle);
        }
        if (scenario == "unknown-retry") {
            require(wait_for([&] { return settled() && bar->property("unknownWrite").toBool(); }),
                "Unconfirmed chat write was not locked");
            require(visible_status() && !toggle->isEnabled() && !settings->isEnabled() && retry->isVisible(),
                "Unknown chat write allowed a second mutation");
            capture("chat-unknown-write");
            click(retry);
        }
        require(wait_for([&] { return settled() && bar->property("paused").toBool() && !retry->isVisible(); }),
            "Actual pause/readback failed");
        require(toggle->text() == "Start" && status->text().contains("unavailable"), "Paused source/status mismatch");
        capture("chat-paused");
        click(toggle);
        require(wait_for([&] { return settled() && !bar->property("paused").toBool(); }), "Actual resume failed");
        capture("chat-resumed");
    } else {
        require(!toggle->isVisible(), "Read-only requested policy exposed Stop");
    }
    click(settings);
    QPointer<QMenu> menu;
    require(wait_for([&] {
        menu = bar->findChild<QMenu*>("businessBotChatMenu");
        return menu && menu->isVisible();
    }), "Source bot menu missing");
    require(menu->grab().save(directory.filePath("chat-menu-widget.png")), "Original native popup grab failed");
    QAction* manage = nullptr;
    QAction* remove = nullptr;
    for (auto* action : menu->actions()) {
        if (action->objectName() == "businessBotChatManage") manage = action;
        if (action->objectName() == "businessBotChatRemove") remove = action;
    }
    require(manage && remove && remove->isEnabled(), "Source bot menu actions missing");
    if (scenario == "capacity") {
        click(menu, menu->actionGeometry(remove).center());
        require(wait_for([&] { return settled() && retry->isVisible(); }), "Full exclusion failure did not offer readback retry");
        require(visible_status() && bar->isVisible() && !bar->property("unknownWrite").toBool()
            && status->text().contains("100") && status->text().contains("Manage bot"),
            "Full exclusion failure hid the bar or lost its actionable limit/readback message");
        capture("chat-capacity-error");
        std::cout << "[bots-chat] capacity ok\n";
        return;
    }
    if (scenario == "retired-source") {
        // Source retirement has no trusted identity to render in the existing settings row.
        // The safe revoke control must still execute against the canonical old connection.
        click(menu, menu->actionGeometry(remove).center());
        require(wait_for([&] { return settled() && !bar->isVisible(); }), "Retired-source revoke failed");
        capture("chat-retired-source-removed");
        std::cout << "[bots-chat] retired-source ok\n";
        return;
    }
    click(menu, menu->actionGeometry(manage).center());
    QPointer<QDialog> page;
    require(wait_for([&] { page = visible_dialog("businessBotsModal"); return page && page->isVisible(); }),
        "Manage did not open the existing actual Bots page");
    require(wait_for([&] { return page && page->findChild<QPushButton*>("businessBotSelected"); }),
        "Existing Bots page did not load the canonical connection");
    capture("chat-manage-settings");
    const auto configuration_before_manage = bar->property("configurationRevision").toLongLong();
    if (scenario == "own-settings") {
        auto* mark_read = page->findChild<QCheckBox*>("businessBotPermission_4");
        require(mark_read && !mark_read->isChecked(), "Actual source permission fixture differs");
        click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
        require(wait_for([&] { return mark_read->isVisible() && animations_finished(page); }),
            "Actual source message-permission group did not expand");
        click(mark_read);
    } else if (scenario == "own-disconnect") {
        click(page->findChild<QPushButton*>("businessBotRemove"));
    }
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Unchanged Manage page did not close");
    if (scenario == "own-settings") {
        require(wait_for([&] { return settled() && bar->isVisible()
            && bar->property("configurationRevision").toLongLong() > configuration_before_manage; }),
            "Same-session global settings save left the bot chat bar stale");
        capture("chat-own-settings-refreshed");
    } else if (scenario == "own-disconnect") {
        require(wait_for([&] { return settled() && !bar->isVisible(); }),
            "Same-session global disconnect left the old bot chat bar visible");
        capture("chat-own-disconnect-hidden");
        std::cout << "[bots-chat] own-disconnect ok\n";
        return;
    }
    if (menu && !menu->isVisible()) {
        // This synchronous workflow pumps events inside the outer UI callback.
        // Deliver the real popup's queued deletion before the next user action.
        QCoreApplication::sendPostedEvents(menu, QEvent::DeferredDelete);
    }
    require(wait_for([&] { return !menu; }), "Closed popup ownership was retained");
    click(settings);
    require(wait_for([&] { menu = bar->findChild<QMenu*>("businessBotChatMenu"); return menu && menu->isVisible(); }),
        "Bot menu did not reopen");
    remove = nullptr;
    for (auto* action : menu->actions()) {
        if (action->objectName() == "businessBotChatRemove") remove = action;
    }
    require(remove && remove->isEnabled(), "Actual revoke action missing");
    click(menu, menu->actionGeometry(remove).center());
    require(wait_for([&] { return settled() && !bar->isVisible(); }), "Actual canonical removal did not hide bar");
    capture("chat-removed");
    std::cout << "[bots-chat] " << scenario.toStdString() << " ok\n";
}

} // namespace

void verify_business_bots(const BusinessBotsSmokeActions& actions) {
    const QDir directory(actions.evidence);
    QFile deletion_events_input(directory.filePath("business-bot-deletion-events-input.json"));
    if (deletion_events_input.exists()) {
        require(deletion_events_input.open(QIODevice::ReadOnly), "Owned deletion event parameters missing");
        verify_business_bot_deletion_events(actions, QJsonDocument::fromJson(deletion_events_input.readAll()).object());
        std::cout << "[bots-deletion-events] actual native confirmation/settings/Bot events verified\n";
        return;
    }
    QFile edit_input(directory.filePath("business-bot-edit-input.json"));
    if (edit_input.exists()) {
        require(edit_input.open(QIODevice::ReadOnly), "Owned text edit parameters missing");
        verify_business_bot_edits(actions, QJsonDocument::fromJson(edit_input.readAll()).object());
        std::cout << "[bots-edits] actual native Edit/settings/Bot events verified\n";
        return;
    }
    QFile sticker_input(directory.filePath("business-bot-sticker-input.json"));
    if (sticker_input.exists()) {
        require(sticker_input.open(QIODevice::ReadOnly), "Owned sticker parameters missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(sticker_input.readAll()).object(), BusinessBotMediaKind::Sticker);
        std::cout << "[bots-sticker] actual native picker/settings/Bot reads verified\n";
        return;
    }
    QFile animation_input(directory.filePath("business-bot-animation-input.json"));
    if (animation_input.exists()) {
        require(animation_input.open(QIODevice::ReadOnly), "Owned animation parameters missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(animation_input.readAll()).object(), BusinessBotMediaKind::Animation);
        std::cout << "[bots-animation] actual native sender/settings/Bot reads verified\n";
        return;
    }
    QFile round_input(directory.filePath("business-bot-video-note-input.json"));
    if (round_input.exists()) {
        require(round_input.open(QIODevice::ReadOnly), "Owned round-video parameters missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(round_input.readAll()).object(), BusinessBotMediaKind::VideoNote);
        std::cout << "[bots-video-note] actual native recorder/settings/Bot reads verified\n";
        return;
    }
    QFile video_input(directory.filePath("business-bot-video-input.json"));
    if (video_input.exists()) {
        require(video_input.open(QIODevice::ReadOnly), "Owned video input missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(video_input.readAll()).object(), BusinessBotMediaKind::Video);
        return;
    }
    QFile music_input(directory.filePath("business-bot-music-input.json"));
    if (music_input.exists()) {
        require(music_input.open(QIODevice::ReadOnly), "Owned music input missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(music_input.readAll()).object(), BusinessBotMediaKind::Music);
        return;
    }
    QFile voice_input(directory.filePath("business-bot-voice-input.json"));
    if (voice_input.exists()) {
        require(voice_input.open(QIODevice::ReadOnly), "Owned voice input missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(voice_input.readAll()).object(), BusinessBotMediaKind::Voice);
        return;
    }
    QFile files_input(directory.filePath("business-bot-files-input.json"));
    if (files_input.exists()) {
        require(files_input.open(QIODevice::ReadOnly), "Owned file input missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(files_input.readAll()).object(), BusinessBotMediaKind::File);
        return;
    }
    QFile media_input(directory.filePath("business-bot-media-input.json"));
    if (media_input.exists()) {
        require(media_input.open(QIODevice::ReadOnly), "Owned media input missing");
        verify_business_bot_media(actions, QJsonDocument::fromJson(media_input.readAll()).object());
        return;
    }
    QFile username_input(directory.filePath("business-bot-username-input.json"));
    if (username_input.exists()) {
        require(username_input.open(QIODevice::ReadOnly), "Owned username input missing");
        verify_business_bot_username(actions, QJsonDocument::fromJson(username_input.readAll()).object());
        return;
    }
    QFile photo_input(directory.filePath("business-bot-photo-input.json"));
    if (photo_input.exists()) {
        require(photo_input.open(QIODevice::ReadOnly), "Owned photo input missing");
        verify_business_bot_photo(actions, QJsonDocument::fromJson(photo_input.readAll()).object());
        return;
    }
    QFile bio_input(directory.filePath("business-bot-bio-input.json"));
    if (bio_input.exists()) {
        require(bio_input.open(QIODevice::ReadOnly), "Owned bio input missing");
        verify_business_bot_bio(actions, QJsonDocument::fromJson(bio_input.readAll()).object());
        return;
    }
    QFile name_input(directory.filePath("business-bot-name-input.json"));
    if (name_input.exists()) {
        require(name_input.open(QIODevice::ReadOnly), "Owned name input missing");
        verify_business_bot_name(actions, QJsonDocument::fromJson(name_input.readAll()).object());
        return;
    }
    QFile deletion_input(directory.filePath("business-bot-deletion-input.json"));
    if (deletion_input.exists()) {
        require(deletion_input.open(QIODevice::ReadOnly), "Owned deletion input missing");
        verify_business_bot_deletion(actions, QJsonDocument::fromJson(deletion_input.readAll()).object());
        return;
    }
    QFile execution_input(directory.filePath("business-bot-execution-input.json"));
    if (execution_input.exists()) {
        require(execution_input.open(QIODevice::ReadOnly), "Owned execution input missing");
        verify_business_bot_execution(actions, QJsonDocument::fromJson(execution_input.readAll()).object());
        return;
    }
    QFile chat_input(directory.filePath("business-bot-chat-input.json"));
    if (chat_input.exists()) {
        require(chat_input.open(QIODevice::ReadOnly), "Owned bot chat input missing");
        verify_business_bot_chat(actions, QJsonDocument::fromJson(chat_input.readAll()).object());
        return;
    }
    QFile input(directory.filePath("business-bots-input.json"));
    require(input.open(QIODevice::ReadOnly), "Owned bot input missing");
    const auto parameters = QJsonDocument::fromJson(input.readAll()).object();
    const auto scenario = parameters.value("case").toString();
    const auto identifier = parameters.value("bot_id").toString();
    require(design::is_dark_theme() == (parameters.value("theme").toString() == "dark")
        && qFuzzyCompare(actions.host->devicePixelRatioF(), qreal(parameters.value("scale").toInt())),
        "Actual bot theme or scale differs");
    const auto capture = [&](const QString& name) {
        capture_business_host(actions.host, directory, name);
    };
    const auto signal = [&](const char* name) {
        QFile file(directory.filePath(QLatin1String(name)));
        require(file.open(QIODevice::WriteOnly) && file.write("ready") == 5, "Bot barrier failed");
    };
    QPointer<QDialog> page(actions.open_page());
    require(page && page->isVisible(), "Actual bot page missing");
    auto* search = page->findChild<QLineEdit*>("businessBotUsername");
    auto* error = page->findChild<QLabel*>("businessBotError");
    auto* execution = page->findChild<QLabel*>("businessBotExecutionUnavailable");
    require(search && error && execution && execution->isVisible()
        && execution->text().contains("not available", Qt::CaseInsensitive), "Execution boundary missing");
    if (scenario == "old" || scenario == "initial-retry") {
        require(wait_for([&] { return !error->text().isEmpty() && status_visible(page, error); }), "Actual load rejection missing");
        auto* retry = page->findChild<QPushButton*>("businessBotRetry");
        require(retry && retry->isVisible() && status_visible(page, error), "Actual visible load status/retry missing");
        capture("business-bots-load-error");
        if (scenario == "old") {
            require(!search->isEnabled(), "Old service allowed editing");
            leave_page(page);
            require(wait_for([&] { return !page || !page->isVisible(); }), "Unavailable page trapped navigation");
            std::cout << "[ok] actual native business bots old provider\n";
            return;
        }
        click(retry);
    }
    if (scenario == "nonpremium") {
        auto* status = page->findChild<QLabel*>("businessBotLookupState");
        require(wait_for([&] { return status && status->text().contains("Premium", Qt::CaseInsensitive); }),
            "Actual Premium boundary missing");
        require(!search->isEnabled(), "Non-Premium edit enabled");
        capture("business-bots-premium");
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Non-Premium navigation blocked");
        std::cout << "[ok] actual native business bots Premium boundary\n";
        return;
    }
    require(wait_for([&] { return search->isEnabled(); }), "Actual initial load did not enable lookup");
    capture("business-bots-empty");
    if (scenario == "private-clean") {
        signal("business-bots-push-ready");
        require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
            "Clean page did not refresh from a real private hint");
        auto* marked = page->findChild<QCheckBox*>("businessBotPermission_4");
        require(marked && marked->isChecked(), "Private hint did not read authoritative policy");
        capture("business-bots-private-clean");
        click(page->findChild<QPushButton*>("businessBotRemove"));
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Clean push disconnect failed");
        std::cout << "[ok] actual native business bots clean private hint/readback/disconnect\n";
        return;
    }
    search->setText(scenario == "unsupported" ? "legacybot" : scenario == "empty" ? "humanbot" : "@studio");
    auto* status = page->findChild<QLabel*>("businessBotLookupState");
    require(status, "Actual lookup status missing");
    if (scenario == "empty" || scenario == "unsupported") {
        require(wait_for([&] { return !status->text().isEmpty()
            && !status->text().contains("Loading", Qt::CaseInsensitive); }), "Actual empty lookup unresolved");
        require(page->findChildren<QPushButton*>(QRegularExpression("^businessBotAdd_")).empty(),
            "Unsupported bot or ordinary human offered as bot");
        capture("business-bots-lookup-boundary");
        search->clear();
        leave_page(page);
        require(wait_for([&] { return !page || !page->isVisible(); }), "Boundary navigation blocked");
        std::cout << "[ok] actual native business bots lookup boundary\n";
        return;
    }
    require(wait_for([&] { return page->findChildren<QPushButton*>(
        QRegularExpression("^businessBotAdd_")).size() == 3; }), "Actual trusted lookup did not return three bots");
    capture("business-bots-lookup");
    click(page->findChild<QPushButton*>("businessBotAdd_" + identifier));
    require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
        "Actual bot selection missing");
    click(page->findChild<QPushButton*>("businessBotGroup_lng_chatbots_manage_messages"));
    require(wait_for([&] { return page->findChild<QCheckBox*>("businessBotPermission_2")->isVisible(); }),
        "Actual message policy group did not expand");
    auto* mandatory = page->findChild<QCheckBox*>("businessBotPermission_1");
    auto* reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    require(mandatory && mandatory->isChecked() && !mandatory->isEnabled(), "Mandatory view policy changed");
    require(reply && reply->isVisible() && reply->isEnabled(), "Actual reply policy unavailable");
    click(reply);
    require(reply->isChecked(), "Actual requested reply policy unchanged");
    if (scenario == "policy") {
        for (const auto* group : {"businessBotGroup_lng_chatbots_manage_profile", "businessBotGroup_lng_chatbots_manage_gifts"}) {
            click(page->findChild<QPushButton*>(group));
        }
        for (unsigned flag = 2; flag <= 0x4000; flag <<= 1) {
            auto* check = page->findChild<QAbstractButton*>("businessBotPermission_" + QString::number(flag));
            require(wait_for([&] { return check && check->isVisible(); }), "Actual policy group remained collapsed");
            if (!check->isChecked()) {
                if (flag == 0x4000) {
                    click(page->findChild<QPushButton*>("businessBotPermissionRow_16384"));
                } else {
                    click(check);
                }
            }
            if (flag == 0x100 || flag == 0x400 || flag == 0x1000 || flag == 0x2000) {
                require(wait_for([&] { return visible_dialog("businessBotPermissionWarning"); }), "Actual risky policy warning missing");
                auto* warning = visible_dialog("businessBotPermissionWarning");
                capture("business-bots-policy-warning-" + QString::number(flag));
                QPushButton* okay = nullptr;
                for (auto* button : warning->findChildren<QPushButton*>()) {
                    if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Ok)) {
                        okay = button;
                    }
                }
                click(okay);
                require(wait_for([&] { return !visible_dialog("businessBotPermissionWarning"); }), "Actual policy warning did not close");
            }
            require(check->isChecked(), "Actual policy bit did not change");
        }
    }
    if (scenario == "recipients" || scenario == "covered") {
        click(page->findChild<QRadioButton*>("businessRecipientsSelected"));
        require(wait_for([&] { return visible_dialog("businessRecipientsPicker"); }), "Actual recipient picker missing");
        auto* picker = visible_dialog("businessRecipientsPicker");
        auto* list = picker->findChild<QListWidget*>("businessRecipientsList");
        require(list, "Actual recipient list missing");
        if (scenario == "covered") {
            signal("business-bots-push-ready");
            require(wait_for([&] { return error->text().contains("changed", Qt::CaseInsensitive); }),
                "Covered page did not read a real private hint");
            require(picker->isVisible() && reply->isChecked(), "Private hint displaced covered picker or draft");
        }
        for (const auto* key : {"type:new", "user:u_bob"}) {
            QListWidgetItem* item = nullptr;
            for (int row = 0; row < list->count(); ++row) {
                if (list->item(row)->data(Qt::UserRole).toString() == QLatin1String(key)) {
                    item = list->item(row);
                }
            }
            require(item, "Actual recipient option missing");
            list->scrollToItem(item);
            qApp->processEvents();
            click(list->viewport(), list->visualItemRect(item).center());
            require(item->isSelected(), "Actual recipient selection unchanged");
        }
        capture("business-bots-recipients");
        click(picker->findChild<QPushButton*>("businessRecipientsSave"));
        require(wait_for([&] { return !visible_dialog("businessRecipientsPicker"); }), "Actual recipient picker did not close");
    }
    if (scenario == "private-dirty") {
        signal("business-bots-push-ready");
        require(wait_for([&] { return error->text().contains("changed", Qt::CaseInsensitive); }),
            "Dirty page did not read a real private hint");
        require(reply->isChecked(), "Private hint replaced the dirty policy draft");
    }
    capture("business-bots-selected");
    leave_page(page);
    if (scenario == "close" || scenario == "retired") {
        require(wait_for([&] { return QFile::exists(directory.filePath("business-bots-committed")); }),
            "Actual pending save barrier missing");
        if (scenario == "retired") {
            actions.retire_context();
            require(wait_for([&] { return !page || !page->isVisible(); }), "Retired page remained active");
        } else {
            leave_page(page);
            require(wait_for([&] { return visible_dialog("businessBotUnknownCloseModal"); }),
                "Actual unconfirmed save leave prompt missing");
            auto* confirm = visible_dialog("businessBotUnknownCloseModal");
            capture("business-bots-unconfirmed-leave");
            QPushButton* yes = nullptr;
            for (auto* button : confirm->findChildren<QPushButton*>()) {
                if (button->property("nativeStandardButton").toInt() == int(QMessageBox::Yes)) {
                    yes = button;
                }
            }
            click(yes);
            require(wait_for([&] { return !page || !page->isVisible(); }), "Confirmed leave did not close page");
        }
        signal("business-bots-release");
        require(wait_for([&] { return QFile::exists(directory.filePath("business-bots-returned")); }),
            "Owned pending response did not release");
        QElapsedTimer settle;
        settle.start();
        while (settle.elapsed() < 350) {
            qApp->processEvents();
            QThread::msleep(5);
        }
        require(!visible_dialog("businessBotsModal"), "Late callback reopened a closed or retired page");
        capture("business-bots-after-late-result");
        std::cout << "[ok] actual native business bots pending lifecycle\n";
        return;
    }
    if (scenario == "unknown-retry") {
        require(wait_for([&] {
            auto* retry = page ? page->findChild<QPushButton*>("businessBotRetry") : nullptr;
            return retry && retry->isVisible() && !reply->isEnabled() && status_visible(page, error)
                && error->text().contains("Owned unconfirmed readback failure");
        }), "Unconfirmed save/readback did not keep a locked retryable draft");
        capture("business-bots-unconfirmed-retry");
        click(page->findChild<QPushButton*>("businessBotRetry"));
    }
    if (scenario == "retry" || scenario == "conflict" || scenario == "private-dirty" || scenario == "covered") {
        require(wait_for([&] { return page && page->isVisible() && reply->isEnabled()
            && !error->text().isEmpty() && status_visible(page, error); }), "Actual rejected save/readback did not preserve draft");
        require(reply->isChecked() && status_visible(page, error), "Rejected save discarded draft or hid its error");
        capture("business-bots-save-error");
        leave_page(page);
    }
    require(wait_for([&] { return !page || !page->isVisible(); }, 12000), "Actual async save did not close page");
    page = actions.open_page();
    require(page, "Actual saved page did not reopen");
    require(wait_for([&] { return page->findChild<QPushButton*>("businessBotSelected") != nullptr; }),
        "Actual saved bot did not reload");
    reply = page->findChild<QCheckBox*>("businessBotPermission_2");
    require(reply && reply->isChecked(), "Requested policy did not reload");
    if (scenario == "policy") {
        for (unsigned flag = 1; flag <= 0x4000; flag <<= 1) {
            auto* check = page->findChild<QAbstractButton*>("businessBotPermission_" + QString::number(flag));
            require(check && check->isChecked(), "Stored requested policy bit did not reload");
        }
    }
    capture("business-bots-reopened");
    click(page->findChild<QPushButton*>("businessBotRemove"));
    require(wait_for([&] { return page->findChild<QLineEdit*>("businessBotUsername")->isVisible(); }),
        "Actual disconnect draft missing");
    leave_page(page);
    require(wait_for([&] { return !page || !page->isVisible(); }), "Actual disconnect did not save");
    std::cout << "[ok] actual native business bots lookup/configure/reload/disconnect\n";
}

} // namespace telegram_like::client::app_desktop
