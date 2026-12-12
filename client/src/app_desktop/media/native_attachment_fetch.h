#pragma once

#include "backend/backend_models.h"

#include <QObject>
#include <functional>

namespace telegram_like::client::app_desktop {

// GUI-owned completion lifetime for attachment consumers; decoding remains with each consumer.
class NativeAttachmentFetch final : public QObject {
public:
    using Fetch = std::function<backend::AttachmentFetchResult()>;
    using Complete = std::function<void(backend::AttachmentFetchResult)>;

    explicit NativeAttachmentFetch(QObject* parent = nullptr);
    void load(Fetch fetch, Complete complete);
    void clear();

private:
    quint64 generation_ = 0;
};

} // namespace telegram_like::client::app_desktop
