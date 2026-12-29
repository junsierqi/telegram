#include "app_desktop/stars_history_view.h"

#include <QTimeZone>
#include <QUrl>

namespace telegram_like::client::app_desktop {
namespace {

std::optional<PreviewStarsHistoryEntry> entry_view(const backend::StarsHistoryEntry& source) {
    PreviewStarsHistoryEntry result;
    result.id = source.id;
    result.peer_id = source.peer_id;
    result.transaction_id = QString::fromStdString(source.transaction_id);
    result.title = QString::fromStdString(source.title);
    result.description = QString::fromStdString(source.description);
    result.peer_name = QString::fromStdString(source.peer_name);
    result.whole = source.whole;
    result.nano = source.nano;
    result.incoming = source.incoming;
    result.can_copy_id = source.can_copy_id;
    result.date = QDateTime::fromMSecsSinceEpoch(source.created_at_ms, QTimeZone::UTC);
    if (source.success_at_ms) {
        result.success_date = QDateTime::fromMSecsSinceEpoch(*source.success_at_ms, QTimeZone::UTC);
    }
    result.success_url = QString::fromStdString(source.success_url);
    if (source.status == "complete") {
        result.status = PreviewStarsHistoryStatus::Complete;
    } else if (source.status == "pending") {
        result.status = PreviewStarsHistoryStatus::Pending;
    } else if (source.status == "failed") {
        result.status = PreviewStarsHistoryStatus::Failed;
    } else if (source.status == "refunded") {
        result.status = PreviewStarsHistoryStatus::Refunded;
    } else {
        return {};
    }
    if (source.kind == "top_up") {
        result.kind = PreviewStarsHistoryKind::TopUp;
    } else if (source.kind == "gift") {
        result.kind = PreviewStarsHistoryKind::Gift;
    } else if (source.kind == "purchase") {
        result.kind = PreviewStarsHistoryKind::Purchase;
    } else if (source.kind == "refund") {
        result.kind = PreviewStarsHistoryKind::Refund;
    } else if (source.kind == "other") {
        result.kind = PreviewStarsHistoryKind::Other;
    } else {
        return {};
    }
    if (source.origin == "peer") {
        result.origin = PreviewStarsHistoryOrigin::Peer;
    } else if (source.origin == "app_store") {
        result.origin = PreviewStarsHistoryOrigin::AppStore;
    } else if (source.origin == "play_market") {
        result.origin = PreviewStarsHistoryOrigin::PlayMarket;
    } else if (source.origin == "fragment") {
        result.origin = PreviewStarsHistoryOrigin::Fragment;
    } else if (source.origin == "premium_bot") {
        result.origin = PreviewStarsHistoryOrigin::PremiumBot;
    } else if (source.origin == "ads") {
        result.origin = PreviewStarsHistoryOrigin::Ads;
    } else if (source.origin == "api") {
        result.origin = PreviewStarsHistoryOrigin::API;
    } else if (source.origin == "other") {
        result.origin = PreviewStarsHistoryOrigin::Other;
    } else {
        return {};
    }
    if (result.id.empty() || !result.date.isValid() || result.nano < 0 || result.nano >= 1000000000
        || (result.whole < 0 && result.incoming)
        || ((result.whole > 0 || (result.whole == 0 && result.nano > 0)) && !result.incoming)) {
        return {};
    }
    if (!result.success_url.isEmpty()) {
        const QUrl url(result.success_url);
        if (!url.isValid() || url.scheme() != "https" || url.host().isEmpty() || !url.userInfo().isEmpty()) {
            return {};
        }
    }
    return result;
}

} // namespace

std::optional<PreviewStarsHistoryPage> stars_history_view(
        backend::ChatBackend& provider, const std::string& actor, PreviewStarsHistoryFilter filter,
        const std::string& cursor) {
    if (!provider.capabilities().stars_history) {
        return preview_stars_history(provider, actor, filter, cursor);
    }
    PreviewStarsHistoryPage view;
    view.actor = actor;
    view.filter = filter;
    backend::StarsHistoryRequest request;
    switch (filter) {
    case PreviewStarsHistoryFilter::All:
        request.filter = backend::StarsHistoryFilter::All;
        break;
    case PreviewStarsHistoryFilter::Incoming:
        request.filter = backend::StarsHistoryFilter::Incoming;
        break;
    case PreviewStarsHistoryFilter::Outgoing:
        request.filter = backend::StarsHistoryFilter::Outgoing;
        break;
    default:
        view.error_code = "invalid_input_payload";
        view.error = "Invalid transaction history filter.";
        return view;
    }
    request.cursor = cursor;
    const auto result = provider.stars_history_get(request);
    if (!result.ok || result.user_id != actor) {
        view.error_code = result.error_code.empty()
            ? QString("bad_response") : QString::fromStdString(result.error_code);
        view.error = result.error_message.empty()
            ? QString("Transaction history is unavailable.") : QString::fromStdString(result.error_message);
        return view;
    }
    view.account_scope = result.account_scope;
    view.revision = result.revision;
    view.next_cursor = result.next_cursor;
    view.all_loaded = result.all_loaded;
    view.has_incoming = result.has_incoming;
    view.has_outgoing = result.has_outgoing;
    for (const auto& value : result.entries) {
        auto entry = entry_view(value);
        if (!entry) {
            view.entries.clear();
            view.error_code = "bad_response";
            view.error = "Transaction history is unavailable.";
            return view;
        }
        view.entries.push_back(std::move(*entry));
    }
    view.state = PreviewStarsDataState::Ready;
    return view;
}

std::optional<PreviewStarsReceiptSnapshot> stars_receipt_view(
        backend::ChatBackend& provider, const std::string& actor, const std::string& id) {
    if (!provider.capabilities().stars_history) {
        return preview_stars_receipt(provider, actor, id);
    }
    PreviewStarsReceiptSnapshot view;
    view.actor = actor;
    view.id = id;
    const auto result = provider.stars_receipt_get(id);
    if (!result.ok || result.user_id != actor || result.id != id) {
        view.error = result.error_message.empty()
            ? QString("Transaction details are unavailable.") : QString::fromStdString(result.error_message);
        return view;
    }
    view.account_scope = result.account_scope;
    view.revision = result.revision;
    if (result.entry) {
        view.entry = entry_view(*result.entry);
        if (!view.entry) {
            view.error = "Transaction details are unavailable.";
            return view;
        }
    }
    view.state = PreviewStarsDataState::Ready;
    return view;
}

} // namespace telegram_like::client::app_desktop
