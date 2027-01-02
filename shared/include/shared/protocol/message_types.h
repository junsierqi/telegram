#pragma once

#include <cstdint>
#include <string_view>

namespace telegram_like::shared::protocol {

enum class MessageType : std::uint16_t {
    kLoginRequest = 1,
    kLoginResponse = 2,
    kPresenceUpdate = 3,
    kMessageSend = 4,
    kMessageDeliver = 5,
    kAttachmentIntent = 6,
    kAttachmentReady = 7,
    kRemoteInvite = 8,
    kRemoteApprove = 9,
    kHeartbeat = 10,
    kSessionRefresh = 11,
    kConversationSync = 12,
    kMessageAck = 13,
    kDeviceListRequest = 14,
    kDeviceListResponse = 15,
    kRemoteReject = 16,
    kRemoteCancel = 17,
    kRemoteSessionState = 18,
    kRemoteRendezvousInfo = 19,
    kRemoteRelayAssignment = 20,
    kRemoteSessionTerminated = 21,
    kError = 22,
    kRemoteTerminate = 23,
    kRemoteDisconnect = 24,
    kRemoteRendezvousRequest = 25,
    kRemoteInputEvent = 26,
    kRemoteInputAck = 27,
    kMessageForward = 28,
    kMessageReaction = 29,
    kMessageReactionUpdated = 30,
    kMessagePin = 31,
    kMessagePinUpdated = 32,
    kMessageSearchRequest = 33,
    kMessageSearchResponse = 34,
    kServiceCommand = 35,
    kGifCatalogRequest = 36,
    kGifCatalogResponse = 37,
    kGifCatalogItemRequest = 38,
    kGifCatalogItemResponse = 39,
    kGifLibraryUpdateRequest = 40,
    kGifLibraryUpdateResponse = 41,
    kGifLibraryChanged = 42,
    kStickerCatalogRequest = 43,
    kStickerCatalogResponse = 44,
    kStickerCatalogItemRequest = 45,
    kStickerCatalogItemResponse = 46,
    kStickerLibraryUpdateRequest = 47,
    kStickerLibraryUpdateResponse = 48,
    kStickerLibraryChanged = 49,
    kStickerCatalogChanged = 50,
    kStickerSetPublishRequest = 51,
    kStickerSetPublishResponse = 52,
    kStickerSetWithdrawRequest = 53,
    kStickerSetWithdrawResponse = 54,
    kMessageDeleteBatchRequest = 55,
    kMessageDeleteBatchResponse = 56,
    kSupportChatRequest = 57,
    kContactRemoveMany = 58,
    kContactsChanged = 59,
    kStoryFeedChanged = 60,
    kStoryReadRequest = 61,
    kConversationCallsRequest = 62,
    kConversationCallsResponse = 63,
    kConversationCallRequest = 64,
    kConversationCallState = 65,
    kConversationCallsChanged = 66,
    kStarsHistoryRequest = 67,
    kStarsHistoryResponse = 68,
    kStarsReceiptRequest = 69,
    kStarsReceiptResponse = 70,
    kFavoriteReactionSettingsGetRequest = 71,
    kFavoriteReactionSettingsUpdateRequest = 72,
    kFavoriteReactionSettingsResponse = 73,
    kFavoriteReactionSettingsChanged = 74
};

[[nodiscard]] constexpr std::string_view to_string(MessageType type) {
    switch (type) {
    case MessageType::kFavoriteReactionSettingsGetRequest:
        return "favorite_reaction_settings_get_request";
    case MessageType::kFavoriteReactionSettingsUpdateRequest:
        return "favorite_reaction_settings_update_request";
    case MessageType::kFavoriteReactionSettingsResponse:
        return "favorite_reaction_settings_response";
    case MessageType::kFavoriteReactionSettingsChanged:
        return "favorite_reaction_settings_changed";
    case MessageType::kStarsHistoryRequest:
        return "stars_history_request";
    case MessageType::kStarsHistoryResponse:
        return "stars_history_response";
    case MessageType::kStarsReceiptRequest:
        return "stars_receipt_request";
    case MessageType::kStarsReceiptResponse:
        return "stars_receipt_response";
    case MessageType::kConversationCallsRequest:
        return "conversation_calls_request";
    case MessageType::kConversationCallsResponse:
        return "conversation_calls_response";
    case MessageType::kConversationCallRequest:
        return "conversation_call_request";
    case MessageType::kConversationCallState:
        return "conversation_call_state";
    case MessageType::kConversationCallsChanged:
        return "conversation_calls_changed";
    case MessageType::kStoryReadRequest:
        return "story_read_request";
    case MessageType::kStoryFeedChanged:
        return "story_feed_changed";
    case MessageType::kContactsChanged:
        return "contacts_changed";
    case MessageType::kContactRemoveMany:
        return "contact_remove_many";
    case MessageType::kSupportChatRequest:
        return "support_chat_request";
    case MessageType::kLoginRequest:
        return "login_request";
    case MessageType::kLoginResponse:
        return "login_response";
    case MessageType::kPresenceUpdate:
        return "presence_update";
    case MessageType::kMessageSend:
        return "message_send";
    case MessageType::kMessageDeliver:
        return "message_deliver";
    case MessageType::kAttachmentIntent:
        return "attachment_intent";
    case MessageType::kAttachmentReady:
        return "attachment_ready";
    case MessageType::kRemoteInvite:
        return "remote_invite";
    case MessageType::kRemoteApprove:
        return "remote_approve";
    case MessageType::kHeartbeat:
        return "heartbeat";
    case MessageType::kSessionRefresh:
        return "session_refresh";
    case MessageType::kConversationSync:
        return "conversation_sync";
    case MessageType::kMessageAck:
        return "message_ack";
    case MessageType::kDeviceListRequest:
        return "device_list_request";
    case MessageType::kDeviceListResponse:
        return "device_list_response";
    case MessageType::kRemoteReject:
        return "remote_reject";
    case MessageType::kRemoteCancel:
        return "remote_cancel";
    case MessageType::kRemoteSessionState:
        return "remote_session_state";
    case MessageType::kRemoteRendezvousInfo:
        return "remote_rendezvous_info";
    case MessageType::kRemoteRelayAssignment:
        return "remote_relay_assignment";
    case MessageType::kRemoteSessionTerminated:
        return "remote_session_terminated";
    case MessageType::kError:
        return "error";
    case MessageType::kRemoteTerminate:
        return "remote_terminate";
    case MessageType::kRemoteDisconnect:
        return "remote_disconnect";
    case MessageType::kRemoteRendezvousRequest:
        return "remote_rendezvous_request";
    case MessageType::kRemoteInputEvent:
        return "remote_input_event";
    case MessageType::kRemoteInputAck:
        return "remote_input_ack";
    case MessageType::kMessageForward:
        return "message_forward";
    case MessageType::kMessageReaction:
        return "message_reaction";
    case MessageType::kMessageReactionUpdated:
        return "message_reaction_updated";
    case MessageType::kMessagePin:
        return "message_pin";
    case MessageType::kMessagePinUpdated:
        return "message_pin_updated";
    case MessageType::kMessageSearchRequest:
        return "message_search_request";
    case MessageType::kMessageSearchResponse:
        return "message_search_response";
    case MessageType::kGifCatalogRequest:
        return "gif_catalog_request";
    case MessageType::kGifCatalogResponse:
        return "gif_catalog_response";
    case MessageType::kGifCatalogItemRequest:
        return "gif_catalog_item_request";
    case MessageType::kGifCatalogItemResponse:
        return "gif_catalog_item_response";
    case MessageType::kGifLibraryUpdateRequest:
        return "gif_library_update_request";
    case MessageType::kGifLibraryUpdateResponse:
        return "gif_library_update_response";
    case MessageType::kGifLibraryChanged:
        return "gif_library_changed";
    case MessageType::kStickerCatalogRequest:
        return "sticker_catalog_request";
    case MessageType::kStickerCatalogResponse:
        return "sticker_catalog_response";
    case MessageType::kStickerCatalogItemRequest:
        return "sticker_catalog_item_request";
    case MessageType::kStickerCatalogItemResponse:
        return "sticker_catalog_item_response";
    case MessageType::kStickerLibraryUpdateRequest:
        return "sticker_library_update_request";
    case MessageType::kStickerLibraryUpdateResponse:
        return "sticker_library_update_response";
    case MessageType::kStickerLibraryChanged:
        return "sticker_library_changed";
    case MessageType::kStickerCatalogChanged:
        return "sticker_catalog_changed";
    case MessageType::kStickerSetPublishRequest:
        return "sticker_set_publish_request";
    case MessageType::kStickerSetPublishResponse:
        return "sticker_set_publish_response";
    case MessageType::kStickerSetWithdrawRequest:
        return "sticker_set_withdraw_request";
    case MessageType::kStickerSetWithdrawResponse:
        return "sticker_set_withdraw_response";
    case MessageType::kServiceCommand:
        return "service_command";
    case MessageType::kMessageDeleteBatchRequest:
        return "message_delete_batch_request";
    case MessageType::kMessageDeleteBatchResponse:
        return "message_delete_batch_response";
    }

    return "unknown";
}

}  // namespace telegram_like::shared::protocol
