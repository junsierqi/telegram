#include "app_desktop/media/native_image_saved_toast.h"
#include "app_desktop/desktop_assets.h"
#include "app_desktop/desktop_animation_policy.h"
#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QTimer>
#include <QtMath>
#include <algorithm>

namespace telegram_like::client::app_desktop {
namespace {
constexpr auto link = "local:show-saved-image";
const QString phrase = QStringLiteral("Image was saved to your Downloads folder");
const QString markup = QStringLiteral("Image was saved to your <a href=\"local:show-saved-image\" "
                                      "style=\"color:#4db8ff;text-decoration:none\">Downloads</a> folder");
} // namespace
struct NativeImageSavedToast::Impl {
    NativeImageSavedToast* owner;
    QPointer<QWidget> viewer;
    QLabel* text;
    QIcon check;
    QGraphicsOpacityEffect* opacity;
    NativePropertyAnimation* animation;
    QTimer hold, watch;
    QString path;
    Current current;
    Reveal reveal;
    bool disposed = false;
    enum class Phase { Showing, Holding, Hiding } phase = Phase::Showing;
    explicit Impl(NativeImageSavedToast* widget, QWidget* parent) : owner(widget), viewer(parent) {
        text = new QLabel(owner);
        text->setObjectName("imageSavedText");
        text->setTextFormat(Qt::RichText);
        text->setWordWrap(true);
        text->setIndent(0);
        text->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        text->setOpenExternalLinks(false);
        text->setFocusPolicy(Qt::StrongFocus);
        auto font = QApplication::font();
        font.setPixelSize(16);
        text->setFont(font);
        text->setStyleSheet("color:#ffffff;background:transparent;border:0;padding:0;margin:0;font-size:16px");
        check = desktop_assets::application_grayscale_icon(":/application/media_saved/save_check", Qt::white);
        opacity = new QGraphicsOpacityEffect(owner);
        owner->setGraphicsEffect(opacity);
        animation = new NativePropertyAnimation(opacity, "opacity", owner);
        hold.setSingleShot(true);
        watch.setInterval(100);
        QObject::connect(animation, &QPropertyAnimation::finished, owner, [this] {
            if (phase == Phase::Showing) {
                phase = Phase::Holding;
                hold.start(2000);
            } else if (phase == Phase::Hiding) {
                dispose();
            }
        });
        QObject::connect(&hold, &QTimer::timeout, owner, [this] {
            if (!live()) {
                dispose();
                return;
            }
            phase = Phase::Hiding;
            animation->stop();
            animation->setDuration(2500);
            animation->setStartValue(opacity->opacity());
            animation->setEndValue(0.);
            animation->start();
        });
        QObject::connect(&watch, &QTimer::timeout, owner, [this] {
            if (!live()) {
                dispose();
            }
        });
        QObject::connect(text, &QLabel::linkActivated, owner, [this](const QString& target) {
            if (target != QString::fromLatin1(link)) {
                return;
            }
            if (!live()) {
                dispose();
                return;
            }
            const QPointer<NativeImageSavedToast> life(owner);
            const auto operation = reveal;
            const auto saved = path;
            const bool ok = operation && operation(saved);
            if (!life) {
                return;
            }
            if (!live()) {
                dispose();
                return;
            }
            if (!ok) {
                text->setText(markup + "<br>Could not open this folder.");
                text->setAccessibleName(phrase + " Could not open this folder.");
                layout();
            }
        });
        parent->installEventFilter(owner);
    }
    ~Impl() {
        hold.stop();
        watch.stop();
        QObject::disconnect(animation, nullptr, owner, nullptr);
        animation->stop();
        QObject::disconnect(text, nullptr, owner, nullptr);
        if (viewer) {
            viewer->removeEventFilter(owner);
        }
    }
    bool live() const { return !disposed && viewer && viewer->isVisible() && (!current || current()); }
    void dispose() {
        if (disposed) {
            return;
        }
        disposed = true;
        hold.stop();
        watch.stop();
        animation->stop();
        owner->hide();
        owner->deleteLater();
    }
    void layout() {
        if (!viewer) {
            return;
        }
        text->ensurePolished();
        const QFontMetricsF metrics(text->font());
        const int text_width = qCeil(metrics.horizontalAdvance(phrase));
        const int width = std::min(std::max(1, viewer->width() - 24), text_width + 84);
        const int body = std::max(1, width - 84);
        const int height = std::max(qCeil(metrics.height()), text->heightForWidth(body)) + 39;
        owner->resize(width, height);
        text->setGeometry(55, 19, body, height - 39);
        owner->move((viewer->width() - width) / 2, (viewer->height() - height) / 2);
    }
    void start(QString saved, Current guard, Reveal operation) {
        hold.stop();
        watch.stop();
        animation->stop();
        path = std::move(saved);
        current = std::move(guard);
        reveal = std::move(operation);
        text->setText(markup);
        text->setAccessibleName(phrase);
        owner->setAccessibleName(phrase);
        layout();
        phase = Phase::Showing;
        opacity->setOpacity(0.);
        owner->show();
        owner->raise();
        watch.start();
        animation->setDuration(200);
        animation->setStartValue(0.);
        animation->setEndValue(1.);
        animation->start();
    }
};
NativeImageSavedToast::NativeImageSavedToast(QWidget* viewer)
    : QWidget(viewer), impl_(std::make_unique<Impl>(this, viewer)) {
    setObjectName("nativeImageSavedToast");
    setAttribute(Qt::WA_TranslucentBackground);
    setFocusPolicy(Qt::NoFocus);
}
NativeImageSavedToast::~NativeImageSavedToast() = default;
NativeImageSavedToast* NativeImageSavedToast::showSaved(QWidget* viewer, const QString& path, Current current,
                                                        Reveal reveal) {
    if (!viewer || !viewer->isVisible() || path.isEmpty() || (current && !current())) {
        return nullptr;
    }
    auto* value = dynamic_cast<NativeImageSavedToast*>(
        viewer->findChild<QWidget*>("nativeImageSavedToast", Qt::FindDirectChildrenOnly));
    if (value && value->impl_->disposed) {
        value->setObjectName("retiredImageSavedToast");
        value = nullptr;
    }
    if (!value) {
        value = new NativeImageSavedToast(viewer);
    }
    value->impl_->start(path, std::move(current), std::move(reveal));
    return value;
}
void NativeImageSavedToast::dismissFor(QWidget* viewer) {
    if (!viewer) {
        return;
    }
    for (auto* widget : viewer->findChildren<QWidget*>("nativeImageSavedToast", Qt::FindDirectChildrenOnly)) {
        if (auto* value = dynamic_cast<NativeImageSavedToast*>(widget)) {
            value->impl_->dispose();
        }
    }
}
QString NativeImageSavedToast::savedPath() const { return impl_->path; }
bool NativeImageSavedToast::eventFilter(QObject* object, QEvent* event) {
    if (object == impl_->viewer) {
        if (event->type() == QEvent::Resize) {
            impl_->layout();
        } else if (event->type() == QEvent::Hide || event->type() == QEvent::Close) {
            impl_->dispose();
        }
    }
    return QWidget::eventFilter(object, event);
}
void NativeImageSavedToast::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(44, 48, 51, 229));
    painter.drawRoundedRect(rect(), 9, 9);
    impl_->check.paint(&painter, QRect(23, 21, 22, 18));
}
} // namespace telegram_like::client::app_desktop
