#include "app_desktop/media/native_attachment_fetch.h"

#include <QCoreApplication>
#include <QPointer>
#include <QThreadPool>
#include <exception>
#include <utility>

namespace telegram_like::client::app_desktop {

NativeAttachmentFetch::NativeAttachmentFetch(QObject* parent) : QObject(parent) {
}

void NativeAttachmentFetch::clear() {
    ++generation_;
}

void NativeAttachmentFetch::load(Fetch fetch, Complete complete) {
    const auto generation = ++generation_;
    const QPointer<NativeAttachmentFetch> life(this);
    const QPointer<QCoreApplication> application(QCoreApplication::instance());
    QThreadPool::globalInstance()->start([
        life, application, generation, fetch = std::move(fetch), complete = std::move(complete)]() mutable {
        backend::AttachmentFetchResult result;
        try {
            if (fetch) {
                result = fetch();
            }
        } catch (const std::exception&) {
            result.error_code = "attachment_fetch_failed";
            result.error_message = "Attachment could not be loaded.";
        }
        if (application) {
            QMetaObject::invokeMethod(application,
                [life, generation, complete = std::move(complete), result = std::move(result)]() mutable {
                    if (life && life->generation_ == generation && complete) {
                        complete(std::move(result));
                    }
                }, Qt::QueuedConnection);
        }
    });
}

} // namespace telegram_like::client::app_desktop
