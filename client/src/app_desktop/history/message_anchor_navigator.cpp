#include "app_desktop/history/message_anchor_navigator.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>

#include <utility>

namespace telegram_like::client::app_desktop {

MessageAnchorNavigator::MessageAnchorNavigator(QObject* parent, std::size_t max_pages)
    : QObject(parent), max_pages_(max_pages) {}

void MessageAnchorNavigator::navigate(MessageAnchorActions actions) {
    cancel();
    if (!actions.valid || !actions.focus || !actions.cursor || !actions.load_page) {
        return;
    }
    job_.emplace(Job{std::move(actions), {}, 0, false});
    advance(serial_);
}

void MessageAnchorNavigator::cancel() {
    ++serial_;
    job_.reset();
}

bool MessageAnchorNavigator::active() const noexcept {
    return job_.has_value();
}

void MessageAnchorNavigator::advance(std::uint64_t serial) {
    if (!job_ || serial != serial_ || job_->waiting) {
        return;
    }
    const auto valid = job_->actions.valid;
    const bool current = valid();
    if (!job_ || serial != serial_) {
        return;
    }
    if (!current) {
        cancel();
        return;
    }
    const auto focus = job_->actions.focus;
    const bool focused = focus();
    if (!job_ || serial != serial_) {
        return;
    }
    if (focused) {
        cancel();
        return;
    }
    const auto read_cursor = job_->actions.cursor;
    const auto cursor = read_cursor();
    if (!job_ || serial != serial_) {
        return;
    }
    if (!cursor.has_more) {
        fail(MessageAnchorFailure::Unavailable);
        return;
    }
    if (cursor.before.empty() || !job_->requested_cursors.insert(cursor.before).second) {
        fail(MessageAnchorFailure::Stalled);
        return;
    }
    if (job_->pages >= max_pages_) {
        fail(MessageAnchorFailure::BudgetExceeded);
        return;
    }
    const auto page = ++job_->pages;
    job_->waiting = true;
    const auto load_page = job_->actions.load_page;
    const QPointer guard(this);
    load_page([guard, serial, page](bool ok) {
        // The application's event loop outlives desktop widgets. Queue through
        // it so a late worker completion never dereferences a destroyed owner.
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [guard, serial, page, ok] {
                if (guard) {
                    guard->completed(serial, page, ok);
                }
            },
            Qt::QueuedConnection);
    });
}

void MessageAnchorNavigator::completed(std::uint64_t serial, std::size_t page, bool ok) {
    if (!job_ || serial != serial_ || !job_->waiting || job_->pages != page) {
        return;
    }
    job_->waiting = false;
    const auto valid = job_->actions.valid;
    const bool current = valid();
    if (!job_ || serial != serial_) {
        return;
    }
    if (!current) {
        cancel();
        return;
    }
    if (!ok) {
        fail(MessageAnchorFailure::LoadingFailed);
        return;
    }
    QTimer::singleShot(0, this, [this, serial] { advance(serial); });
}

void MessageAnchorNavigator::fail(MessageAnchorFailure failure) {
    auto failed = job_->actions.failed;
    cancel();
    if (failed) {
        failed(failure);
    }
}

} // namespace telegram_like::client::app_desktop
