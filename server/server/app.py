from __future__ import annotations

import hashlib
import json
import time
from collections.abc import Iterable
from contextlib import AbstractContextManager, contextmanager, nullcontext
from contextvars import ContextVar
from dataclasses import asdict, replace
from threading import Condition, RLock
from typing import Any, Callable

from .contact_cards import ContactCardIntent
from .message_sends import validate_send_request_id
from .poll_records import poll_message_references
from .protocol import (
    MessageMediaReadRequestPayload,
    MessageMentionsReadRequestPayload,
    MessageMediaReadUpdatePayload,
    AccountFeaturesResponsePayload,
    NotificationRulesUpdateRequestPayload,
    NotificationActorPolicyRequestPayload,
    FavoriteReactionSettingsUpdateRequestPayload,
    ReactionNotificationSettingsUpdateRequestPayload,
    NotificationToneUploadRequestPayload,
    NotificationToneRequestPayload,
    NotificationToneSaveRequestPayload,
    AccountFeaturesUpdateRequestPayload,
    StarsHistoryRequestPayload,
    StarsReceiptRequestPayload,
    AttachmentFetchRequestPayload,
    AttachmentFetchChunkRequestPayload,
    AccountSettingsResponsePayload,
    AccountSettingsUpdateRequestPayload,
    ArchiveSettingsUpdateRequestPayload,
    ChatFoldersUpdateRequestPayload,
    GroupInvitePrivacyUpdateRequestPayload,
    CallActionRequestPayload,
    CallHistoryChangedPayload,
    CallHistoryDeleteRequestPayload,
    CallHistoryListRequestPayload,
    CallInviteRequestPayload,
    CallStatePayload,
    SessionCallSettingsPayload,
    LanguagePackRequestPayload,
    LanguagePackDifferenceRequestPayload,
    ConferenceRequestPayload,
    ConversationCallRequestPayload,
    ConversationCallsRequestPayload,
    CallRequestGetPayload,
    ChecklistCreateRequestPayload,
    ChecklistUpdateRequestPayload,
    EmojiStatusSetRequestPayload,
    EmojiStatusCatalogRequestPayload,
    StoryListRequestPayload,
    StoryManageRequestPayload,
    StoryManageBatchRequestPayload,
    StoryPhotoRequestPayload,
    StoryReadRequestPayload,
    StoryPublishRequestPayload,
    ContactListResponsePayload,
    ContactEditRequestPayload,
    ContactShareRequestPayload,
    ContactShareResponsePayload,
    ContactTargetRequestPayload,
    ContactSelectionRequestPayload,
    ConversationCreateRequestPayload,
    ConversationOpenDirectRequestPayload,
    ConversationHistoryUpdateRequestPayload,
    ChannelDeleteRequestPayload,
    AutoDeleteRequestPayload,
    AutoDeleteResponsePayload,
    GroupPolicyRequestPayload,
    SavedMessagesHistoryUpdateRequestPayload,
    SavedMessageGroupsRequestPayload,
    SavedMessageGroupHistoryRequestPayload,
    ChannelLookupRequestPayload,
    ChannelUsernameUpdateRequestPayload,
    ChannelProfileUpdateRequestPayload,
    ChannelTransferOwnerRequestPayload,
    InviteLinkCreateRequestPayload,
    InviteLinkSourceRequestPayload,
    InviteLinkPrimaryRequestPayload,
    InviteLinkRedeemRequestPayload,
    InviteLinkRevokePayload,
    JoinRequestListRequestPayload,
    JoinRequestResolvePayload,
    ConversationDescriptor,
    ConversationPreferencesChangedPayload,
    ConversationAccessRevokedPayload,
    ConversationParticipantRequestPayload,
    ConversationLeaveRequestPayload,
    ConversationSyncRequestPayload,
    ConversationSyncResponsePayload,
    DeviceListResponsePayload,
    DeviceRevokeRequestPayload,
    SessionEndedPayload,
    DeviceTrustUpdateRequestPayload,
    ErrorCode,
    ErrorResponsePayload,
    HeartbeatAckPayload,
    HeartbeatPingRequestPayload,
    LoginRequestPayload,
    EmailRegistrationCodeRequestPayload,
    EmailRegistrationCodeResponsePayload,
    EmailPasswordResetRequestPayload,
    EmailPasswordResetResponsePayload,
    EmailAddressUpdateRequestPayload,
    EmailAddressUpdateResponsePayload,
    LoginResponsePayload,
    SessionInfoResponsePayload,
    RegisterRequestPayload,
    RegisterResponsePayload,
    ProfileResponsePayload,
    ProfileUpdateRequestPayload,
    ProfileNamePartsUpdateRequestPayload,
    ProfileBioUpdateRequestPayload,
    ProfileUsernamePayload,
    MessageDeleteRequestPayload,
    MessageDeleteBatchRequestPayload,
    MessageDeletedPayload,
    MessageDeliverPayload,
    MessageEditRequestPayload,
    MessageForwardRequestPayload,
    MessagePinRequestPayload,
    MessagePinNotifyRequestPayload,
    MessagePinsRequestPayload,
    MessagePinsClearRequestPayload,
    MessageReactionRequestPayload,
    MessageReadRequestPayload,
    MessageSearchRequestPayload,
    MessageSearchResponsePayload,
    ArchivedMessageSearchResponsePayload,
    MessageSendAttachmentRequestPayload,
    MessageSendRequestPayload,
    MessageSendContactRequestPayload,
    MessageSendContactOnceRequestPayload,
    ScheduledMessageRescheduleRequestPayload,
    ScheduledMessagesListRequestPayload,
    MessageType,
    ReportConversationRequestPayload,
    ReportConversationResponsePayload,
    ServiceCommandRequestPayload,
    PresenceQueryRequestPayload,
    PresenceQueryResponsePayload,
    PresenceUpdatePayload,
    PushTokenAckPayload,
    PushTokenDescriptor,
    PushTokenListResponsePayload,
    PushTokenRegisterRequestPayload,
    PushTokenUnregisterRequestPayload,
    AttachmentUploadInitRequestPayload,
    QuickReplyMediaUploadInitRequestPayload,
    QuickReplyPhotoBatchUploadInitRequestPayload,
    QuickReplyPhotoBatchUploadCompleteRequestPayload,
    QuickReplyPhotoAlbumUploadInitRequestPayload,
    QuickReplyPhotoAlbumUploadCompleteRequestPayload,
    QuickReplyMediaUploadCompleteRequestPayload,
    AttachmentUploadInitOnceRequestPayload,
    AttachmentUploadChunkOnceRequestPayload,
    AttachmentUploadCompleteOnceRequestPayload,
    PhotoAlbumUploadInitRequestPayload,
    PhotoAlbumUploadCompleteRequestPayload,
    PhotoAlbumSendResponsePayload,
    PhotoAlbumForwardRequestPayload,
    PhotoAlbumForwardResponsePayload,
    AttachmentUploadInitResponsePayload,
    AttachmentUploadChunkRequestPayload,
    AttachmentUploadChunkAckPayload,
    AttachmentUploadCompleteRequestPayload,
    AvatarUploadRequestPayload,
    UserAvatarGetRequestPayload,
    UserAvatarResponsePayload,
    PhoneOtpRequestPayload,
    PhoneOtpRequestResponsePayload,
    PhoneOtpVerifyRequestPayload,
    PhoneOtpVerifyResponsePayload,
    TwoFaEnableResponsePayload,
    TwoFaVerifyRequestPayload,
    TwoFaVerifyResponsePayload,
    TypingPulsePayload,
    TwoFaDisableRequestPayload,
    AccountExportResponsePayload,
    AccountArchiveIndexRequestPayload,
    AccountArchiveIndexResponsePayload,
    AccountDeleteRequestPayload,
    AccountDeleteResponsePayload,
    AccountInactivityRequestPayload,
    BlockUserRequestPayload,
    BlockUserAckPayload,
    BlockedUserDescriptor,
    BlockedUsersListResponsePayload,
    ConversationMuteUpdateRequestPayload,
    ConversationMuteUpdateResponsePayload,
    DraftSaveRequestPayload,
    DraftSaveResponsePayload,
    DraftDescriptor,
    DraftListResponsePayload,
    DraftClearRequestPayload,
    DraftClearResponsePayload,
    ConversationPinToggleRequestPayload,
    ConversationUnreadMarkUpdateRequestPayload,
    ConversationUnreadMarkUpdateResponsePayload,
    ConversationPinToggleResponsePayload,
    ConversationArchiveToggleRequestPayload,
    ConversationArchiveToggleResponsePayload,
    ProfileAvatarUpdateRequestPayload,
    ProfilePhotosRequestPayload,
    PersonalChannelRequestPayload,
    GifCatalogRequestPayload,
    StickerCatalogRequestPayload,
    StickerLibraryRequestPayload,
    StickerSetRequestPayload,
    GifCatalogItemRequestPayload,
    ProfilePhotosResponsePayload,
    ProfileAvatarUpdateResponsePayload,
    ConversationAvatarUpdateRequestPayload,
    ConversationAvatarUpdateResponsePayload,
    PollCreateRequestPayload,
    PollVoteRequestPayload,
    PollAddOptionRequestPayload,
    PollCloseRequestPayload,
    PollUpdatedPayload,
    ConversationRoleUpdateRequestPayload,
    RemoteApproveRequestPayload,
    RemoteDisconnectRequestPayload,
    RemoteInputAckPayload,
    RemoteInputEventRequestPayload,
    RemoteInviteRequestPayload,
    RemoteSessionActionRequestPayload,
    ServiceError,
    SharedMediaPageRequestPayload,
    SharedMediaPageResponsePayload,
    UserSearchRequestPayload,
    UserSearchResponsePayload,
    UserSearchResultDescriptor,
    error_message,
    make_envelope,
    make_response,
    parse_request,
)
from .connection_registry import ConnectionRegistry, Writer
from .services.auth import AuthService
from .services.attachment_store import AttachmentBlobStore
from .services.gif_library import GifLibraryService
from .services.sticker_library import StickerLibraryService
from .services.stars_history import StarsHistoryService
from .services.stories import StoriesService
from .services.emoji_status import EmojiStatusCatalogConfig, EmojiStatusService
from .services.emoji_status_collectibles import EmojiStatusCollectibleGrant, EmojiStatusCollectibleService
from .services.voice_privacy import VoicePrivacyService
from .services.business_hours import BusinessHoursService
from .services.quick_replies import QuickReplyService
from .services.quick_reply_media import QuickReplyMediaService
from .services.attachment_uploads import AttachmentUploads
from .services.quick_reply_uploads import QuickReplyUploads
from .services.business_automation import BusinessAutomationService
from .services.business_links import BusinessLinkService
from .services.business_intro import BusinessIntroService
from .services.business_bots import BusinessBotRegistration, BusinessBotsService
from .services.business_bot_chats import BusinessBotChatsService
from .services.business_bot_execution import BusinessBotExecutionService
from .services.business_location import BusinessLocationService
from .services.birthday import BirthdayService
from .services.notification_rules import NotificationRulesService
from .services.favorite_reactions import FavoriteReactionSettingsService
from .services.reaction_notifications import ReactionNotificationSettingsService
from .services.notification_activity import NotificationActivityService
from .protocol import (
    NotificationActivityGetRequestPayload, NotificationActivityListRequestPayload,
    NotificationActivityReadRequestPayload,
)
from .services.notification_tones import NotificationTonesService
from .services.notification_audio import NotificationAudioDecoder
from .notification_tones import NotificationToneLimits
from .services.chat import ChatService
from .services.rich_text import notification_text
from .services.contacts import ContactsService
from .services.input import InputService
from .services.observability import Observability
from .services.phone_otp import DisabledSender, PhoneOtpService, Sender
from .services.email_registration import EmailChallenge, canonical_email
from .services.rate_limiter import RateLimiter
from .services.account_lifecycle import AccountLifecycleService
from .services.block_mute import BlockMuteService
from .services.drafts import DraftsService
from .services.conversation_flags import ConversationFlagsService
from .services.conversation_preferences import preference_snapshot
from .services.chat_folders import ChatFoldersService
from .services.archive import ArchiveService
from .services.polls import PollsService
from .services.two_fa import TwoFAService
from .services.presence import DEFAULT_TTL_SECONDS, PresenceService
from .services.push_dispatch import PushDispatchWorker
from .services.push_tokens import PushTokenService
from .services.call_session import CallSessionService
from .services.session_call_settings import SessionCallSettingsService
from .services.language_packs import LanguagePacksService, PublishedLanguagePack
from .services.conference import ConferenceService
from .services.conversation_calls import ConversationCallsService, changes_conversation_calls
from .services.remote_session import RemoteSessionService
from .state import ConversationRecord, InMemoryState


class ServerApplication:
    def __init__(
        self,
        state_file: str | None = None,
        *,
        db_file: str | None = None,
        pg_dsn: str | None = None,
        connection_registry: ConnectionRegistry | None = None,
        clock: Callable[[], float] | None = None,
        presence_ttl_seconds: float = DEFAULT_TTL_SECONDS,
        session_ttl_seconds: float = 0.0,
        attachment_dir: str | None = None,
        redis_cache=None,
        seed_defaults: bool = True,
        phone_otp_sender: Sender | None = None,
        email_sender: Callable[[str, str], None] | None = None,
        password_reset_sender: Callable[[str, str], None] | None = None,
        email_update_sender: Callable[[str, str], None] | None = None,
        call_relay_endpoint: str = "",
        call_membership_clock: Callable[[], float] = time.monotonic,
        support_user_id: str = "",
        notification_audio_decoder: str = "",
        notification_tone_limits: NotificationToneLimits | None = None,
        emoji_status_catalog: EmojiStatusCatalogConfig | None = None,
        emoji_status_collectible_grants: tuple[EmojiStatusCollectibleGrant, ...] = (),
        business_bot_registrations: tuple[BusinessBotRegistration, ...] = (),
        business_bot_execution_enabled: bool = False,
        language_packs: tuple[PublishedLanguagePack, ...] = (),
        public_language_codes: tuple[str, ...] = (),
        suggested_language_code: str = "",
    ) -> None:
        self.language_packs = LanguagePacksService(
            language_packs, suggested_language_code=suggested_language_code,
        )
        self.public_language_packs = self.language_packs.public_subset(public_language_codes)
        if not isinstance(support_user_id, str) or len(support_user_id) > 256 or "\0" in support_user_id:
            raise ValueError("Support account must be a bounded service user ID.")
        self.support_user_id = support_user_id
        self.state = InMemoryState(
            state_file=state_file,
            db_file=db_file,
            pg_dsn=pg_dsn,
            seed_defaults=seed_defaults,
        )
        self.clock = clock or time.time
        self.auth_service = AuthService(
            self.state,
            clock=self.clock,
            session_ttl_seconds=session_ttl_seconds,
            redis_cache=redis_cache,
        )
        self.archive_service = ArchiveService(
            self.state, on_notification_rules_changed=self._push_notification_rules,
        )
        attachments = AttachmentBlobStore(attachment_dir)
        self.stories_service = StoriesService(self.state, attachments, clock=self.clock)
        self.notification_rules = NotificationRulesService(self.state)
        self.favorite_reactions = FavoriteReactionSettingsService(self.state)
        self.reaction_notification_settings = ReactionNotificationSettingsService(self.state)
        self.notification_activity = NotificationActivityService(self.state, clock=self.clock)
        self.voice_privacy = VoicePrivacyService(self.state)
        self.business_hours = BusinessHoursService(self.state)
        self.business_automation = BusinessAutomationService(
            self.state, self.business_hours,
            template_messages=lambda actor, identifier: self.quick_replies.for_automation(actor, identifier),
        )
        self.business_links = BusinessLinkService(self.state)
        self.business_intro = BusinessIntroService(self.state)
        self.business_bots = BusinessBotsService(self.state, registrations=business_bot_registrations,
                                                 execution_enabled=business_bot_execution_enabled)
        self.business_location = BusinessLocationService(self.state)
        self.birthday = BirthdayService(self.state, self.clock)
        self.attachment_uploads = AttachmentUploads()
        self.chat_service = ChatService(
            self.state, attachment_store=attachments, voice_privacy=self.voice_privacy,
            uploads=self.attachment_uploads,
            business_automation=self.business_automation,
            stage_business_bot_messages=self._stage_business_bot_messages,
            stage_business_bot_message_edit=self._stage_business_bot_message_edit,
            stage_business_bot_message_deletions=self._stage_business_bot_message_deletions,
            is_online=lambda user_id: self.presence_service.is_user_online(user_id),
            on_business_reply=self._defer_business_reply,
            archive_service=self.archive_service, on_preference_change=self._push_delivery_preferences,
            on_scheduled_delivery=self._push_scheduled_delivery,
            on_scheduled_queue_change=lambda peer, actor: self._push_scheduled_snapshot(peer, actor, ""),
            on_auto_delete=self._push_auto_delete,
            on_history_reopened=self._push_reopened_history,
            on_call_message_deleted=self._push_call_message_deleted,
            notification_activity=self.notification_activity,
        )
        self.business_bot_chats = BusinessBotChatsService(self.state, self.business_bots, self.chat_service)
        self.business_bot_execution = BusinessBotExecutionService(
            self.state, self.business_bots, self.business_bot_chats, self.chat_service,
            auth=self.auth_service)
        self.notification_tones = NotificationTonesService(
            self.state, attachments, self.chat_service, decoder=NotificationAudioDecoder(notification_audio_decoder),
            limits=notification_tone_limits, clock=self.clock,
        )
        self.gif_library = GifLibraryService(
            self.state, attachments, self.chat_service, clock=self.clock,
            template_item=lambda actor, identifier: self.quick_reply_media.gif_item(actor, identifier),
            template_fetch=lambda actor, identifier: self.quick_reply_media.fetch(actor, identifier),
        )
        self.sticker_library = StickerLibraryService(
            self.state, attachments, self.chat_service, clock=self.clock,
        )
        self.stars_history = StarsHistoryService(self.state)
        self.emoji_status_collectibles = EmojiStatusCollectibleService(
            self.state, self.sticker_library, grants=emoji_status_collectible_grants,
        )
        self.emoji_status = EmojiStatusService(self.state, self.sticker_library, catalog=emoji_status_catalog,
                                             collectibles=self.emoji_status_collectibles)
        self.quick_reply_media = QuickReplyMediaService(
            self.state, attachments, source_reader=self.gif_library.source_for_template,
        )
        self.quick_replies = QuickReplyService(
            self.state, self.sticker_library, self.quick_reply_media,
            mutation_guard=self.chat_service.message_mutation,
        )
        self.quick_reply_uploads = QuickReplyUploads(self.attachment_uploads, self.quick_replies)
        # M116: optional Redis hot-state cache. Default None preserves the
        # pre-M116 direct-state read path; callers (server/main.py) bind a
        # bridge when --redis-url / --redis-fake is passed.
        self.redis_cache = redis_cache
        self._presence_updates = RLock()
        self.presence_service = PresenceService(
            self.state,
            clock=self.clock,
            ttl_seconds=presence_ttl_seconds,
            redis_cache=redis_cache,
        )
        self.presence_service.set_transition_handler(self._fanout_presence_transition)
        self.remote_session_service = RemoteSessionService(self.state)
        self.session_call_settings_service = SessionCallSettingsService(self.state)
        self.call_session_service = CallSessionService(
            self.state, clock=self.clock, default_relay=call_relay_endpoint,
            membership_clock=call_membership_clock, history_messages=self.chat_service,
            on_history_message=self._defer_business_reply,
        )
        self.conference_service = ConferenceService(
            self.state, clock=self.clock, relay_endpoint=call_relay_endpoint,
            membership_clock=call_membership_clock,
            membership_guard=self.chat_service.conversation_membership_guard,
        )
        self.conversation_calls_service = ConversationCallsService(self.state, self.chat_service, self.conference_service)
        self.input_service = InputService(self.state)
        self.contacts_service = ContactsService(self.state, self.presence_service)
        self.push_token_service = PushTokenService(self.state, clock=self.clock)
        if phone_otp_sender is None and not seed_defaults:
            phone_otp_sender = DisabledSender()
        self.phone_otp_service = PhoneOtpService(self.state, sender=phone_otp_sender, clock=self.clock)
        self.email_registration = EmailChallenge(email_sender, clock=self.clock)
        self.email_password_reset = EmailChallenge(
            password_reset_sender, unavailable=ErrorCode.EMAIL_RESET_UNAVAILABLE, clock=self.clock,
        )
        self.email_address_update = EmailChallenge(
            email_update_sender, unavailable=ErrorCode.EMAIL_UPDATE_UNAVAILABLE, clock=self.clock,
        )
        self.observability = Observability(clock=self.clock)
        self.rate_limiter = RateLimiter()
        self.two_fa_service = TwoFAService(self.state, clock=self.clock)
        self.account_lifecycle_service = AccountLifecycleService(
            self.state, clock=self.clock, two_fa_service=self.two_fa_service,
            discard_media=attachments.discard,
            discard_uploads=self.attachment_uploads.discard_user,
            mutation_guard=self.chat_service.message_mutation,
        )
        self._next_account_inactivity_scan = 0.0
        self.block_mute_service = BlockMuteService(self.state, clock=self.clock)
        self.drafts_service = DraftsService(self.state, clock=self.clock)
        self.conversation_flags_service = ConversationFlagsService(self.state)
        self.chat_folders_service = ChatFoldersService(self.state)
        self.polls_service = PollsService(self.state, clock=self.clock, commit_message=self.chat_service.commit_poll_message,
                                          commit_update=self.chat_service.commit_poll_update,
                                          commit_vote=self.chat_service.commit_poll_vote,
                                          mutation_guard=self.chat_service.message_mutation,
                                          close_policy=self.chat_service.can_close_poll)
        # Cheap default health check: state file load completed if we got here.
        self.observability.health.register("state_loaded", lambda: (True, "ok"))
        self.observability.health.register(
            "active_session_count",
            lambda: (True, f"{len(self.state.sessions)}"),
        )
        # Default worker uses the LogOnlyTransport for every platform —
        # safe in any environment, no credentials required. A future
        # M91 wiring (PA-008) supplies an FCMHttpTransport via
        # set_push_dispatch_worker / a custom transport_for callback.
        self.push_dispatch_worker = PushDispatchWorker(self.push_token_service)
        self.connection_registry = connection_registry or ConnectionRegistry()
        self._business_replies: ContextVar[list[MessageDeliverPayload] | None] = ContextVar("business_replies", default=None)
        self._session_endings: ContextVar[list[tuple[Writer, dict[str, Any]]] | None] = ContextVar(
            "session_endings", default=None,
        )
        self._state_access = Condition()
        self._active_state_users = 0
        self._waiting_state_writers = 0
        self._writing_state = False

    @contextmanager
    def _access_state(self, *, exclusive: bool = False):
        # Readers wait for permission changes to commit or roll back.
        # Ordinary requests and scheduled work can run concurrently.
        with self._state_access:
            if exclusive:
                self._waiting_state_writers += 1
                try:
                    self._state_access.wait_for(lambda: not self._active_state_users and not self._writing_state)
                finally:
                    self._waiting_state_writers -= 1
                self._writing_state = True
            else:
                self._state_access.wait_for(lambda: not self._waiting_state_writers and not self._writing_state)
                self._active_state_users += 1
        try:
            yield
        finally:
            with self._state_access:
                if exclusive:
                    self._writing_state = False
                else:
                    self._active_state_users -= 1
                if not self._active_state_users:
                    self._state_access.notify_all()

    def maintain(self) -> None:
        now = self.clock()
        check_accounts = now >= self._next_account_inactivity_scan
        with self._access_state():
            self.expire_ringing_calls()
            self.expire_polls()
            self.chat_service.release_due_scheduled()
            self.chat_service.expire_messages()
            if check_accounts:
                self._next_account_inactivity_scan = now + 60
                check_accounts = bool(self.account_lifecycle_service.inactive_accounts())
        if check_accounts:
            with self._access_state(exclusive=True):
                with self.conversation_calls_service.track_changes() as call_changes:
                    expired = self.account_lifecycle_service.expire_inactive_accounts()
            for sessions, summary in expired:
                self._forget_revoked_sessions(sessions, summary["user_id"], "account_expired")
                self._notify_account_removal(summary)
            self._push_conversation_calls_changes(call_changes)

    def dispatch(self, message: dict[str, Any], *,
                 business_replies: list[MessageDeliverPayload] | None = None) -> dict[str, Any]:
        # Wrap the real dispatcher so every inbound request gets a counter +
        # latency histogram tagged by message_type + outcome (ok|error).
        # Using the wall clock works because this is for monitoring, not
        # security; FakeClock is fine in tests too.
        start = time.time()
        message_type = message.get("type") or "unknown"
        pending = self._business_replies.set(business_replies)
        session_endings = []
        ending_token = self._session_endings.set(session_endings)
        try:
            with self._access_state(exclusive=message_type in (
                MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST.value,
                MessageType.ACCOUNT_DELETE_REQUEST.value, MessageType.DEVICE_REVOKE_REQUEST.value,
                MessageType.DEVICE_TRUST_UPDATE_REQUEST.value, MessageType.EMAIL_PASSWORD_RESET_REQUEST.value,
                MessageType.INVITE_LINK_REDEEM_REQUEST.value, MessageType.JOIN_REQUEST_RESOLVE_REQUEST.value,
                MessageType.CHANNEL_JOIN_REQUEST.value, MessageType.CONVERSATION_ADD_PARTICIPANT.value,
                MessageType.CONTACT_ADD.value, MessageType.CONTACT_REMOVE.value,
                MessageType.CONTACT_REMOVE_MANY.value,
                MessageType.CONVERSATION_REMOVE_PARTICIPANT.value, MessageType.CONVERSATION_LEAVE_REQUEST.value,
                MessageType.CONVERSATION_ROLE_UPDATE_REQUEST.value, MessageType.CHANNEL_DELETE_REQUEST.value,
            )):
                tracking = (self.conversation_calls_service.track_changes()
                            if changes_conversation_calls(message_type) else nullcontext(set()))
                with tracking as call_changes:
                    response = self._dispatch_inner(message)
                self._push_conversation_calls_changes(call_changes)
        except Exception:
            self.observability.metrics.inc(
                "dispatch_requests_total",
                labels={"type": message_type, "outcome": "exception"},
            )
            raise
        finally:
            self._business_replies.reset(pending)
            self._session_endings.reset(ending_token)
        for writer, event in session_endings:
            try:
                writer(event)
            except Exception:
                pass  # The route and credential have already been removed.
        if response.get("type") == MessageType.CONVERSATION_UPDATED.value:
            descriptor = response.get("payload", {})
            user = response.get("actor_user_id", "")
            descriptor["user_display_names"] = self.chat_service.conversation_user_display_names(
                descriptor.get("conversation_id", ""), user,
            )
            try:
                pins = self.chat_service.message_pin_states(
                    descriptor.get("conversation_id", ""), user,
                    (message.get("message_id", "") for message in descriptor.get("messages", [])),
                )
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=response.get("correlation_id", ""), session_id=response.get("session_id", ""),
                    actor_user_id=user, message=exc,
                )
            for message in descriptor.get("messages", []):
                if message.get("message_id") in pins:
                    message["pinned"] = pins[message["message_id"]]
            hidden = self.chat_service.hidden_message_ids(descriptor.get("conversation_id", ""), user)
            if hidden:
                descriptor["messages"] = [m for m in descriptor.get("messages", []) if m.get("message_id") not in hidden]
                descriptor["changes"] = [c for c in descriptor.get("changes", [])
                                         if c.get("message_id") not in hidden and c.get("last_read_message_id") not in hidden]
                descriptor["read_markers"] = {uid: mid for uid, mid in descriptor.get("read_markers", {}).items() if mid not in hidden}
        outcome = "error" if response.get("type") == "error" else "ok"
        self.observability.metrics.inc(
            "dispatch_requests_total",
            labels={"type": message_type, "outcome": outcome},
        )
        self.observability.metrics.observe(
            "dispatch_request_duration_seconds",
            time.time() - start,
            labels={"type": message_type},
        )
        return response

    def _dispatch_inner(self, message: dict[str, Any]) -> dict[str, Any]:
        correlation_id = message.get("correlation_id", "corr_invalid_request")
        session_id = message.get("session_id", "")
        actor_user_id = message.get("actor_user_id", "")

        try:
            request = parse_request(message)
        except (KeyError, TypeError, ValueError) as exc:
            return self._error_response(
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=actor_user_id,
                message=exc,
            )

        message_type = request.type
        payload = request.payload
        correlation_id = request.envelope.correlation_id
        session_id = request.envelope.session_id
        actor_user_id = request.envelope.actor_user_id

        if message_type == MessageType.LOGIN_REQUEST:
            try:
                assert isinstance(payload, LoginRequestPayload)
                if isinstance(payload.username, str) and "@" in payload.username:
                    try:
                        email = canonical_email(payload.username)
                    except ServiceError:
                        raise ServiceError(ErrorCode.INVALID_CREDENTIALS) from None
                    limited = self._rate_check(
                        op="email_login_request", key=email, correlation_id=correlation_id,
                        session_id=session_id, actor_user_id=actor_user_id,
                    )
                    if limited is not None:
                        return limited
                login_result = self.auth_service.login(
                    payload.username, payload.password, payload.device_id,
                    two_fa_code=payload.two_fa_code,
                )
                self.presence_service.notify_session_started(login_result["session_id"])
                return make_response(
                    MessageType.LOGIN_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=login_result["session_id"],
                    actor_user_id=login_result["user_id"],
                    payload=LoginResponsePayload(
                        session_id=login_result["session_id"],
                        user_id=login_result["user_id"],
                        display_name=login_result["display_name"],
                        device_id=login_result["device_id"],
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    message=exc,
                )

        if message_type in (MessageType.EMAIL_REGISTRATION_CODE_REQUEST, MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST):
            assert isinstance(payload, EmailRegistrationCodeRequestPayload)
            try:
                address = canonical_email(payload.email)
                reset_password = message_type == MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST
                limited = self._rate_check(
                    op=message_type.value, key="all",
                    correlation_id=correlation_id, session_id="", actor_user_id="",
                )
                if limited is not None:
                    return limited
                challenge = self.email_password_reset if reset_password else self.email_registration
                account_scope = self._email_account_id(address) if reset_password else ""
                length, ttl = challenge.request(address, scope=account_scope)
                return make_response(
                    MessageType.EMAIL_PASSWORD_RESET_CODE_RESPONSE if reset_password
                    else MessageType.EMAIL_REGISTRATION_CODE_RESPONSE,
                    correlation_id=correlation_id, session_id="", actor_user_id="",
                    payload=EmailRegistrationCodeResponsePayload(code_length=length, expires_in_seconds=ttl),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id="", actor_user_id="", message=exc,
                )

        if message_type == MessageType.EMAIL_PASSWORD_RESET_REQUEST:
            assert isinstance(payload, EmailPasswordResetRequestPayload)
            try:
                address = canonical_email(payload.email)
                limited = self._rate_check(
                    op=message_type.value, key=address, correlation_id=correlation_id,
                    session_id="", actor_user_id="",
                )
                if limited is not None:
                    return limited
                account_scope = self._email_account_id(address)
                with self.email_password_reset.confirm(address, payload.email_code, scope=account_scope):
                    revoked = self.auth_service.reset_verified_email_password(
                        account_scope, address, payload.new_password, payload.two_fa_code,
                    )
                self._forget_revoked_sessions(revoked, account_scope, "password_reset")
                return make_response(
                    MessageType.EMAIL_PASSWORD_RESET_RESPONSE, correlation_id=correlation_id,
                    session_id="", actor_user_id="",
                    payload=EmailPasswordResetResponsePayload(revoked_sessions=len(revoked)),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id="", actor_user_id="", message=exc,
                )

        if message_type == MessageType.REGISTER_REQUEST:
            assert isinstance(payload, RegisterRequestPayload)
            limited = self._rate_check(
                op="register_request",
                key=payload.username.strip().lower() if isinstance(payload.username, str) else "",
                correlation_id=correlation_id,
                session_id=session_id, actor_user_id=actor_user_id,
            )
            if limited is not None:
                return limited
            try:
                registration = {
                    "username": payload.username,
                    "password": payload.password,
                    "display_name": payload.display_name,
                    "device_id": payload.device_id,
                    "device_label": payload.device_label,
                    "platform": payload.platform,
                }
                if isinstance(payload.username, str) and "@" in payload.username:
                    email = canonical_email(payload.username)
                    with self.email_registration.confirm(email, payload.email_code):
                        register_result = self.auth_service.register(**registration, verified_email=email)
                else:
                    register_result = self.auth_service.register(**registration)
                self.presence_service.notify_session_started(register_result["session_id"])
                return make_response(
                    MessageType.REGISTER_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=register_result["session_id"],
                    actor_user_id=register_result["user_id"],
                    payload=RegisterResponsePayload(
                        session_id=register_result["session_id"],
                        user_id=register_result["user_id"],
                        display_name=register_result["display_name"],
                        device_id=register_result["device_id"],
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    message=exc,
                )

        # ---- Phone OTP (pre-authenticated) ----
        if message_type == MessageType.PHONE_OTP_REQUEST:
            assert isinstance(payload, PhoneOtpRequestPayload)
            limited = self._rate_check(
                op="phone_otp_request", key=payload.phone_number,
                correlation_id=correlation_id,
                session_id="", actor_user_id="",
            )
            if limited is not None:
                return limited
            try:
                code_length, ttl = self.phone_otp_service.request_code(payload.phone_number)
                return make_response(
                    MessageType.PHONE_OTP_REQUEST_RESPONSE,
                    correlation_id=correlation_id,
                    session_id="",
                    actor_user_id="",
                    payload=PhoneOtpRequestResponsePayload(
                        phone_number=payload.phone_number,
                        code_length=code_length,
                        expires_in_seconds=ttl,
                        supports_signup=True,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id="",
                    actor_user_id="",
                    message=exc,
                )

        if message_type == MessageType.PHONE_OTP_VERIFY_REQUEST:
            assert isinstance(payload, PhoneOtpVerifyRequestPayload)
            limited = self._rate_check(
                op="phone_otp_verify_request", key=payload.phone_number,
                correlation_id=correlation_id,
                session_id="", actor_user_id="",
            )
            if limited is not None:
                return limited
            try:
                user, sid, new_account = self.phone_otp_service.verify_code(
                    payload.phone_number, payload.code,
                    device_id=payload.device_id,
                    display_name=payload.display_name,
                    two_fa_code=payload.two_fa_code,
                    require_signup=payload.require_signup,
                    first_name=payload.first_name,
                    last_name=payload.last_name,
                )
                # New phone-registered users + new sessions both count as
                # an offline -> online presence transition. Reuse the same
                # hook AuthService.login already triggers.
                self.presence_service.notify_session_started(sid)
                return make_response(
                    MessageType.PHONE_OTP_VERIFY_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=sid,
                    actor_user_id=user.user_id,
                    payload=PhoneOtpVerifyResponsePayload(
                        session_id=sid,
                        user_id=user.user_id,
                        display_name=user.public_display_name,
                        device_id=self.state.sessions[sid].device_id,
                        new_account=new_account,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id="",
                    actor_user_id="",
                    message=exc,
                )

        if message_type in (MessageType.PUBLIC_LANGUAGES_GET_REQUEST,
                            MessageType.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST,
                            MessageType.PUBLIC_LANGUAGE_PACK_GET_REQUEST):
            try:
                if session_id != "" or actor_user_id != "":
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                       "Public language requests require empty account identity.")
                if message_type == MessageType.PUBLIC_LANGUAGE_PACK_GET_REQUEST:
                    assert isinstance(payload, LanguagePackRequestPayload)
                    resource = self.public_language_packs.get(payload.language_code)
                    response_type = MessageType.PUBLIC_LANGUAGE_PACK
                else:
                    resource = self.public_language_packs.languages()
                    response_type = MessageType.PUBLIC_LANGUAGES
                return make_response(
                    response_type, correlation_id=correlation_id,
                    session_id="", actor_user_id="", payload=resource,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id="", actor_user_id="", message=exc,
                )

        try:
            session = self.auth_service.resolve_session(session_id)
        except ValueError as exc:
            return self._error_response(
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=actor_user_id,
                message=exc,
            )

        if session.user_id != actor_user_id:
            return self._error_response(
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=actor_user_id,
                message=error_message(ErrorCode.SESSION_ACTOR_MISMATCH),
                code=ErrorCode.SESSION_ACTOR_MISMATCH,
            )

        try:
            self.account_lifecycle_service.record_activity(session.user_id)
        except ServiceError as exc:
            return self._error_response(
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                message=exc,
            )

        if message_type in (MessageType.EMAIL_ADDRESS_UPDATE_CODE_REQUEST, MessageType.EMAIL_ADDRESS_UPDATE_REQUEST):
            try:
                address = canonical_email(payload.email)
                limited = self._rate_check(
                    op=message_type.value, key=session.user_id, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id,
                )
                if limited is not None:
                    return limited
                if message_type == MessageType.EMAIL_ADDRESS_UPDATE_CODE_REQUEST:
                    assert isinstance(payload, EmailRegistrationCodeRequestPayload)
                    length, ttl = self.email_address_update.request(address, scope=session.user_id)
                    response_type = MessageType.EMAIL_ADDRESS_UPDATE_CODE_RESPONSE
                    result = EmailRegistrationCodeResponsePayload(code_length=length, expires_in_seconds=ttl)
                else:
                    assert isinstance(payload, EmailAddressUpdateRequestPayload)
                    with self.email_address_update.confirm(address, payload.email_code, scope=session.user_id):
                        self.auth_service.update_verified_email(
                            session.user_id, address, payload.password, payload.two_fa_code,
                        )
                    response_type = MessageType.EMAIL_ADDRESS_UPDATE_RESPONSE
                    result = EmailAddressUpdateResponsePayload(email=address)
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.PROFILE_USERNAME_CHECK_REQUEST:
            try:
                assert isinstance(payload, ProfileUsernamePayload)
                username = self.auth_service.check_profile_username(session.user_id, payload.username)
                return make_response(
                    MessageType.PROFILE_USERNAME_CHECK_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=ProfileUsernamePayload(username),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.PROFILE_GET_REQUEST, MessageType.PROFILE_UPDATE_REQUEST,
                            MessageType.PROFILE_NAME_PARTS_UPDATE_REQUEST,
                            MessageType.PROFILE_BIO_UPDATE_REQUEST, MessageType.PROFILE_USERNAME_UPDATE_REQUEST):
            try:
                if message_type in (MessageType.PROFILE_UPDATE_REQUEST,
                                    MessageType.PROFILE_NAME_PARTS_UPDATE_REQUEST):
                    name_updates: list[ConversationDescriptor] = []
                    related = self.chat_service.user_name_update(session.user_id, name_updates)
                    if message_type == MessageType.PROFILE_NAME_PARTS_UPDATE_REQUEST:
                        assert isinstance(payload, ProfileNamePartsUpdateRequestPayload)
                        user = self.auth_service.update_name_parts(
                            session.user_id, payload.first_name, payload.last_name,
                            related_update=related,
                            max_full_name=64 if self.business_bots.registered_user(session.user_id) else 129,
                        )
                    else:
                        assert isinstance(payload, ProfileUpdateRequestPayload)
                        user = self.auth_service.update_display_name(
                            session.user_id, payload.display_name, related_update=related,
                        )
                    for update in name_updates:
                        self._fanout_to_conversation(
                            conversation_id=update.conversation_id, origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED,
                            payload=update, correlation_id=f"push_user_name_{update.conversation_id}_{update.version}",
                        )
                elif message_type == MessageType.PROFILE_BIO_UPDATE_REQUEST:
                    assert isinstance(payload, ProfileBioUpdateRequestPayload)
                    previous = self._profile_bio_viewers(session.user_id)
                    old_bio = self.state.users[session.user_id].bio
                    user = self.auth_service.update_profile_bio(session.user_id, payload.bio)
                    if user.bio != old_bio:
                        self._notify_profile_bio_change(
                            session.user_id, previous | self._profile_bio_viewers(session.user_id)
                            | {session.user_id},
                        )
                elif message_type == MessageType.PROFILE_USERNAME_UPDATE_REQUEST:
                    assert isinstance(payload, ProfileUsernamePayload)
                    previous = self.state.users[session.user_id].public_username
                    user = self.auth_service.update_profile_username(session.user_id, payload.username)
                    if user.public_username != previous:
                        self._notify_profile_username_change(session.user_id)
                else:
                    with self.state.persistence_guard():
                        user = replace(self.state.users[session.user_id])
                if message_type in (MessageType.PROFILE_BIO_UPDATE_REQUEST,
                                    MessageType.PROFILE_USERNAME_UPDATE_REQUEST):
                    with self.state.persistence_guard():
                        user = replace(user)
                return make_response(
                    MessageType.PROFILE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ProfileResponsePayload(
                        user_id=user.user_id,
                        username=user.public_username,
                        display_name=user.public_display_name,
                        avatar_attachment_id=user.avatar_attachment_id,
                        email=user.email,
                        bio=user.bio,
                        bio_limit=self.auth_service.profile_bio_limit(user.user_id),
                        first_name=user.first_name,
                        last_name=user.last_name,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.PERSONAL_CHANNEL_GET_REQUEST, MessageType.PERSONAL_CHANNEL_UPDATE_REQUEST):
            try:
                assert isinstance(payload, PersonalChannelRequestPayload)
                if message_type == MessageType.PERSONAL_CHANNEL_UPDATE_REQUEST:
                    result = self.chat_service.update_personal_channel(
                        session.user_id, payload.conversation_id, payload.revision,
                    )
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.PERSONAL_CHANNEL_CHANGED,
                        payload=result, correlation_id="push_personal_channel",
                    )
                    self._notify_peer_profile_change(
                        session.user_id, self._account_peers(session.user_id),
                        MessageType.PEER_PERSONAL_CHANNEL_CHANGED,
                    )
                else:
                    result = self.chat_service.personal_channel(session.user_id)
                return make_response(
                    MessageType.PERSONAL_CHANNEL_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.PROFILE_PHOTOS_GET_REQUEST, MessageType.PROFILE_PHOTO_DELETE_REQUEST):
            try:
                assert isinstance(payload, ProfilePhotosRequestPayload)
                if message_type == MessageType.PROFILE_PHOTO_DELETE_REQUEST:
                    previous = self._profile_photo_viewers(session.user_id)
                    result = self.chat_service.delete_profile_photo(session.user_id, payload.photo_id, payload.revision)
                    self._notify_profile_photo_change(session.user_id, previous | self._profile_photo_viewers(session.user_id))
                else:
                    result = self.chat_service.profile_photos(session.user_id)
                return make_response(
                    MessageType.PROFILE_PHOTOS_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                    payload=ProfilePhotosResponsePayload(**result),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.PROFILE_AVATAR_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ProfileAvatarUpdateRequestPayload)
                previous = self._profile_photo_viewers(session.user_id)
                avatar = self.chat_service.update_profile_avatar(session.user_id, payload.avatar_attachment_id)
                self._notify_profile_photo_change(session.user_id, previous | self._profile_photo_viewers(session.user_id))
                return make_response(
                    MessageType.PROFILE_AVATAR_UPDATE_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                    payload=ProfileAvatarUpdateResponsePayload(user_id=session.user_id, avatar_attachment_id=avatar),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.CONVERSATION_AVATAR_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ConversationAvatarUpdateRequestPayload)
                conv, changed = self.chat_service.update_conversation_avatar(
                    payload.conversation_id, session.user_id, payload.avatar_attachment_id,
                )
                if changed:
                    self._fanout_to_conversation(
                        conversation_id=conv.conversation_id, origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.CONVERSATION_UPDATED, payload=conv,
                        correlation_id=f"push_avatar_{conv.conversation_id}",
                    )
                return make_response(
                    MessageType.CONVERSATION_AVATAR_UPDATE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ConversationAvatarUpdateResponsePayload(
                        conversation_id=conv.conversation_id,
                        avatar_attachment_id=conv.avatar_attachment_id,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.USER_AVATAR_GET_REQUEST:
            try:
                assert isinstance(payload, UserAvatarGetRequestPayload)
                if not isinstance(payload.user_id, str) or not payload.user_id or len(payload.user_id) > 128:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid user identifier.")
                return make_response(
                    MessageType.USER_AVATAR_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=UserAvatarResponsePayload(
                        user_id=payload.user_id,
                        avatar_attachment_id=self.chat_service.profile_photo_for(payload.user_id, session.user_id),
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.AVATAR_UPLOAD_REQUEST:
            try:
                assert isinstance(payload, AvatarUploadRequestPayload)
                previous = self._profile_photo_viewers(session.user_id) if not payload.conversation_id else set()
                avatar, conversation = self.chat_service.upload_avatar(session.user_id, payload.conversation_id, payload.content_b64)
                if conversation is not None:
                    self._fanout_to_conversation(
                        conversation_id=conversation.conversation_id, origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.CONVERSATION_UPDATED, payload=conversation,
                        correlation_id=f"push_avatar_{conversation.conversation_id}",
                    )
                else:
                    self._notify_profile_photo_change(session.user_id, previous | self._profile_photo_viewers(session.user_id))
                return make_response(
                    MessageType.AVATAR_UPLOAD_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id,
                    payload=ConversationAvatarUpdateResponsePayload(payload.conversation_id, avatar),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.CHECKLIST_CREATE_REQUEST, MessageType.CHECKLIST_GET_REQUEST,
                            MessageType.CHECKLIST_UPDATE_REQUEST):
            try:
                if message_type == MessageType.CHECKLIST_CREATE_REQUEST:
                    assert isinstance(payload, ChecklistCreateRequestPayload)
                    result = self.chat_service.create_checklist(payload.conversation_id, session.user_id,
                        payload.title, payload.tasks, payload.allow_add, payload.allow_mark, payload.silent,
                        payload.scheduled_at_ms)
                    if result.scheduled:
                        self._push_scheduled_snapshot(result.conversation_id, session.user_id, session_id)
                    else:
                        self._fanout_to_conversation(
                            conversation_id=result.conversation_id, origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                            payload=result, correlation_id=f"push_{result.message_id}",
                        )
                        if not result.silent:
                            self._enqueue_mock_pushes_for_offline_recipients(
                                conversation_id=result.conversation_id, sender_user_id=session.user_id,
                                body_summary=result.text,
                            )
                else:
                    assert isinstance(payload, ChecklistUpdateRequestPayload)
                    mutate = message_type == MessageType.CHECKLIST_UPDATE_REQUEST
                    result = self.chat_service.checklist(payload.conversation_id, payload.message_id, session.user_id,
                        revision=payload.revision, task_id=payload.task_id, done=payload.done,
                        new_task=payload.new_task, mutate=mutate)
                    if mutate:
                        self._fanout_to_conversation(
                            conversation_id=result.conversation_id, origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.CHECKLIST_UPDATED,
                            payload=result, correlation_id=f"push_checklist_{result.message_id}",
                        )
                return make_response(MessageType.CHECKLIST_UPDATED, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.POLL_VOTERS_REQUEST:
            try:
                result = self.polls_service.voters(session.user_id, payload)
                return make_response(MessageType.POLL_VOTERS_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (
            MessageType.POLL_CREATE_REQUEST,
            MessageType.POLL_CREATE_CONFIGURED_REQUEST,
            MessageType.POLL_VOTE_REQUEST,
            MessageType.POLL_ADD_OPTION_REQUEST,
            MessageType.POLL_CLOSE_REQUEST,
            MessageType.POLL_GET_REQUEST,
        ):
            try:
                created = message_type in (MessageType.POLL_CREATE_REQUEST, MessageType.POLL_CREATE_CONFIGURED_REQUEST)
                if created:
                    assert isinstance(payload, PollCreateRequestPayload)
                    if message_type == MessageType.POLL_CREATE_CONFIGURED_REQUEST and not isinstance(payload.settings, dict):
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                    self.chat_service.require_message_delivery(payload.conversation_id, session.user_id)
                    msg = self.polls_service.create(
                        conversation_id=payload.conversation_id,
                        sender_user_id=session.user_id,
                        question=payload.question,
                        options=payload.options,
                        multiple_choice=payload.multiple_choice,
                        settings=payload.settings,
                        photo_b64=payload.photo_b64,
                    )
                elif message_type == MessageType.POLL_VOTE_REQUEST:
                    assert isinstance(payload, PollVoteRequestPayload)
                    activity_changes = []
                    msg = self.polls_service.vote(
                        conversation_id=payload.conversation_id,
                        message_id=payload.message_id,
                        voter_user_id=session.user_id,
                        option_indices=payload.option_indices,
                        activity_changes=activity_changes,
                    )
                elif message_type == MessageType.POLL_ADD_OPTION_REQUEST:
                    assert isinstance(payload, PollAddOptionRequestPayload)
                    msg = self.polls_service.add_option(payload.conversation_id, payload.message_id,
                                                        session.user_id, payload.text)
                elif message_type == MessageType.POLL_CLOSE_REQUEST:
                    assert isinstance(payload, PollCloseRequestPayload)
                    self.chat_service.require_post_management(payload.conversation_id, session.user_id)
                    msg = self.polls_service.close(
                        conversation_id=payload.conversation_id,
                        message_id=payload.message_id,
                        actor_user_id=session.user_id,
                    )
                else:
                    assert isinstance(payload, PollCloseRequestPayload)
                    msg = self.polls_service.get(payload.conversation_id, payload.message_id, session.user_id)
                update = self._poll_update_payload(payload.conversation_id, msg, session.user_id, created)
                if message_type != MessageType.POLL_GET_REQUEST:
                    self._push_poll_update(update, session_id, session.user_id)
                if message_type == MessageType.POLL_VOTE_REQUEST:
                    self._push_notification_activity(activity_changes)
                return make_response(
                    MessageType.POLL_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=update,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.USER_SEARCH_REQUEST:
            try:
                assert isinstance(payload, UserSearchRequestPayload)
                query = payload.query.strip().casefold()
                by_username = query.startswith("@")
                if by_username:
                    query = query[1:]
                limit = max(1, min(int(payload.limit), 50))
                if not query:
                    raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD)
                contact_ids = set(self.state.contacts.get(session.user_id, []))
                results: list[UserSearchResultDescriptor] = []
                for user in sorted(self.state.users.values(), key=lambda item: item.username):
                    if user.user_id == session.user_id:
                        continue
                    search_id = user.public_user_id
                    if not search_id and user.user_id not in contact_ids:
                        continue
                    haystack = " ".join([search_id, user.public_username, user.public_display_name]).casefold()
                    matches = user.public_username.casefold().startswith(query) if by_username else query in haystack
                    if not matches:
                        continue
                    results.append(
                        UserSearchResultDescriptor(
                            user_id=user.user_id,
                            username=user.public_username,
                            display_name=user.public_display_name,
                            online=self.presence_service.status_for(user.user_id, session.user_id).online,
                            is_contact=user.user_id in contact_ids,
                        )
                    )
                    if len(results) >= limit:
                        break
                return make_response(
                    MessageType.USER_SEARCH_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=UserSearchResponsePayload(results=results),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_ADD:
            try:
                assert isinstance(payload, ContactTargetRequestPayload)
                with self.stories_service.track_feed_changes(
                    (session.user_id,), viewers=(session.user_id,),
                ) as story_changes:
                    with self._presence_updates:
                        before = self._presence_visibility(session.user_id, (payload.target_user_id,))
                        profile_values = self._profile_values(session.user_id, payload.target_user_id)
                        with self.contacts_service.track_changes(session.user_id) as change:
                            contacts = self.contacts_service.add(
                                owner_user_id=session.user_id,
                                target_user_id=payload.target_user_id,
                                display_name=payload.display_name,
                                note=payload.note,
                            )
                        self._refresh_presence_visibility(before)
                        self._refresh_profile_visibility({(session.user_id, payload.target_user_id): profile_values})
                self._push_story_feed_changes(story_changes)
                if change.changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id],
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONTACTS_CHANGED,
                        payload={"user_id": session.user_id},
                        correlation_id=f"push_contacts_{correlation_id}",
                    )
                return make_response(
                    MessageType.CONTACT_LIST_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ContactListResponsePayload(contacts=contacts),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_REMOVE:
            try:
                assert isinstance(payload, ContactTargetRequestPayload)
                with self.stories_service.track_feed_changes(
                    (session.user_id,), viewers=(session.user_id,),
                ) as story_changes:
                    with self._presence_updates:
                        before = self._presence_visibility(session.user_id, (payload.target_user_id,))
                        profile_values = self._profile_values(session.user_id, payload.target_user_id)
                        with self.contacts_service.track_changes(session.user_id) as change:
                            contacts = self.contacts_service.remove(
                                owner_user_id=session.user_id,
                                target_user_id=payload.target_user_id,
                            )
                        self._refresh_presence_visibility(before)
                        self._refresh_profile_visibility({(session.user_id, payload.target_user_id): profile_values})
                self._push_story_feed_changes(story_changes)
                if change.changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id],
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONTACTS_CHANGED,
                        payload={"user_id": session.user_id},
                        correlation_id=f"push_contacts_{correlation_id}",
                    )
                return make_response(
                    MessageType.CONTACT_LIST_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ContactListResponsePayload(contacts=contacts),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_REMOVE_MANY:
            try:
                assert isinstance(payload, ContactSelectionRequestPayload)
                with self.stories_service.track_feed_changes(
                    (session.user_id,), viewers=(session.user_id,),
                ) as story_changes:
                    with self._presence_updates:
                        before = self._presence_visibility(session.user_id, payload.target_user_ids)
                        profile_values = {
                            (session.user_id, target): self._profile_values(session.user_id, target)
                            for target in payload.target_user_ids
                            if target in self.state.users
                        }
                        with self.contacts_service.track_changes(session.user_id) as change:
                            contacts = self.contacts_service.remove_many(
                                owner_user_id=session.user_id,
                                target_user_ids=payload.target_user_ids,
                            )
                        self._refresh_presence_visibility(before)
                        self._refresh_profile_visibility(profile_values)
                self._push_story_feed_changes(story_changes)
                if change.changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id],
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONTACTS_CHANGED,
                        payload={"user_id": session.user_id},
                        correlation_id=f"push_contacts_{correlation_id}",
                    )
                return make_response(
                    MessageType.CONTACT_LIST_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ContactListResponsePayload(contacts=contacts),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_EDIT:
            try:
                assert isinstance(payload, ContactEditRequestPayload)
                with self.contacts_service.track_changes(session.user_id) as change:
                    contacts = self.contacts_service.edit(
                        owner_user_id=session.user_id,
                        target_user_id=payload.target_user_id,
                        display_name=payload.display_name,
                        note=payload.note,
                    )
                if change.changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id],
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONTACTS_CHANGED,
                        payload={"user_id": session.user_id},
                        correlation_id=f"push_contacts_{correlation_id}",
                    )
                return make_response(
                    MessageType.CONTACT_LIST_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ContactListResponsePayload(contacts=contacts),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_SHARE_REQUEST:
            try:
                assert isinstance(payload, ContactShareRequestPayload)
                display_name, username, share_text = self.contacts_service.share(
                    owner_user_id=session.user_id,
                    target_user_id=payload.target_user_id,
                )
                return make_response(
                    MessageType.CONTACT_SHARE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ContactShareResponsePayload(
                        user_id=payload.target_user_id,
                        display_name=display_name,
                        username=username,
                        share_text=share_text,
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONTACT_LIST_REQUEST:
            contacts = self.contacts_service.list(session.user_id)
            return make_response(
                MessageType.CONTACT_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=ContactListResponsePayload(contacts=contacts),
            ).to_dict()

        if message_type in (MessageType.ARCHIVE_SETTINGS_GET_REQUEST, MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST):
            try:
                with self.state.account_settings_lock:
                    if message_type == MessageType.ARCHIVE_SETTINGS_GET_REQUEST:
                        archive = self.archive_service.get(session.user_id)
                    else:
                        assert isinstance(payload, ArchiveSettingsUpdateRequestPayload)
                        archive, changed = self.archive_service.update(
                            session.user_id, payload.expected_revision, payload.unarchive_policy, payload.archive_and_mute,
                        )
                        if changed:
                            self._fanout_to_users(
                                user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                                message_type=MessageType.ARCHIVE_SETTINGS_RESPONSE, payload=archive,
                                correlation_id=f"push_archive_settings_{archive.revision}",
                            )
                return make_response(
                    MessageType.ARCHIVE_SETTINGS_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=archive,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.CHAT_FOLDERS_GET_REQUEST, MessageType.CHAT_FOLDERS_UPDATE_REQUEST):
            try:
                with self.state.account_settings_lock:
                    if message_type == MessageType.CHAT_FOLDERS_GET_REQUEST:
                        folders = self.chat_folders_service.get(session.user_id)
                    else:
                        assert isinstance(payload, ChatFoldersUpdateRequestPayload)
                        folders, changed = self.chat_folders_service.update(session.user_id, payload.expected_revision, payload.folders)
                        if changed:
                            self._fanout_to_users(
                                user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                                message_type=MessageType.CHAT_FOLDERS_RESPONSE, payload=folders,
                                correlation_id=f"push_chat_folders_{folders.revision}",
                            )
                return make_response(
                    MessageType.CHAT_FOLDERS_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=folders,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.ACCOUNT_SETTINGS_GET_REQUEST:
            return make_response(
                MessageType.ACCOUNT_SETTINGS_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=self._account_settings_payload(session.user_id),
            ).to_dict()

        if message_type in (MessageType.VOICE_PRIVACY_GET_REQUEST, MessageType.VOICE_PRIVACY_SET_REQUEST):
            try:
                if message_type == MessageType.VOICE_PRIVACY_SET_REQUEST:
                    result, changed = self.voice_privacy.update(session.user_id, payload.revision, payload.audience,
                                                                payload.always, payload.never)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.VOICE_PRIVACY_CHANGED,
                            payload=result, correlation_id="push_voice_privacy")
                else:
                    result = self.voice_privacy.get(session.user_id)
                return make_response(MessageType.VOICE_PRIVACY_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.GROUP_INVITE_PRIVACY_UPDATE_REQUEST:
            with self.state.account_settings_lock, self.state.persistence_guard():
                assert isinstance(payload, GroupInvitePrivacyUpdateRequestPayload)
                if payload.audience not in ("everybody", "contacts", "nobody"):
                    return self._error_response(
                        correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                        message="Choose a supported group invitation audience.", code=ErrorCode.INVALID_REGISTRATION_PAYLOAD,
                    )
                previous = self.state.account_settings.get(session.user_id)
                settings = {**(previous or {}), "who_can_add_to_groups": payload.audience}
                for key, proposed in (
                    ("group_invite_always_allow_user_ids", payload.always_allow_user_ids),
                    ("group_invite_never_allow_user_ids", payload.never_allow_user_ids),
                ):
                    if proposed is not None:
                        if (not isinstance(proposed, list) or any(not isinstance(user_id, str)
                                or user_id == session.user_id or user_id not in self.state.users for user_id in proposed)):
                            return self._error_response(
                                correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                                message=ServiceError(ErrorCode.INVALID_GROUP_INVITE_EXCEPTIONS),
                            )
                        settings[key] = list(dict.fromkeys(proposed))
                if set(settings.get("group_invite_always_allow_user_ids", ())).intersection(
                        settings.get("group_invite_never_allow_user_ids", ())):
                    return self._error_response(
                        correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                        message=ServiceError(ErrorCode.INVALID_GROUP_INVITE_EXCEPTIONS),
                    )
                self.state.account_settings[session.user_id] = settings
                try:
                    self.state.save_runtime_state()
                except Exception:
                    if previous is None:
                        self.state.account_settings.pop(session.user_id, None)
                    else:
                        self.state.account_settings[session.user_id] = previous
                    return self._error_response(
                        correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                        message="Could not save group invitation privacy. Try again.", code=ErrorCode.UNKNOWN,
                    )
                return make_response(
                    MessageType.ACCOUNT_SETTINGS_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=self._account_settings_payload(session.user_id),
                ).to_dict()

        if message_type == MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST:
            with self.state.account_settings_lock, self.state.persistence_guard():
                assert isinstance(payload, AccountSettingsUpdateRequestPayload)
                previous = self.state.account_settings.get(session.user_id)
                settings = {
                    **(previous or {}),
                    "notifications_enabled": bool(payload.notifications_enabled),
                    "message_preview_enabled": bool(payload.message_preview_enabled),
                    "who_can_add_to_groups": payload.who_can_add_to_groups
                    if payload.who_can_add_to_groups in ("everybody", "contacts", "nobody")
                    else "everybody",
                    "phone_number_visibility": payload.phone_number_visibility
                    if payload.phone_number_visibility in ("everybody", "contacts", "nobody")
                    else "contacts",
                    "two_step_verification_enabled": bool(payload.two_step_verification_enabled),
                    "passcode_lock_enabled": bool(payload.passcode_lock_enabled),
                    "proxy_mode": payload.proxy_mode if payload.proxy_mode in ("system", "none", "custom") else "system",
                    "proxy_host": payload.proxy_host.strip()[:128],
                    "proxy_port": max(0, min(int(payload.proxy_port), 65535)),
                    "proxy_secret": payload.proxy_secret.strip()[:128],
                }
                settings = self.notification_rules.with_account_preferences_revision(previous, settings)
                self.state.account_settings[session.user_id] = settings
                try:
                    self.state.save_runtime_state()
                except Exception:
                    if previous is None:
                        self.state.account_settings.pop(session.user_id, None)
                    else:
                        self.state.account_settings[session.user_id] = previous
                    return self._error_response(correlation_id=correlation_id, session_id=session_id,
                        actor_user_id=session.user_id, message=ServiceError(ErrorCode.UNKNOWN, "Account settings could not be saved."))
                if any(settings[key] != (previous or {}).get(key, True)
                       for key in ("notifications_enabled", "message_preview_enabled")):
                    self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.NOTIFICATION_RULES_CHANGED,
                        payload=self.notification_rules.get(session.user_id), correlation_id="push_notification_rules")
                return make_response(
                    MessageType.ACCOUNT_SETTINGS_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=self._account_settings_payload(session.user_id),
                ).to_dict()

        if message_type in (MessageType.STORY_ALBUM_LINK_REQUEST, MessageType.STORY_ALBUM_RESOLVE_REQUEST):
            try:
                if message_type == MessageType.STORY_ALBUM_LINK_REQUEST:
                    result = self.stories_service.album_link(
                        session.user_id, payload.owner_user_id, payload.album_id,
                    )
                else:
                    result = self.stories_service.resolve_album_link(session.user_id, payload.url)
                return make_response(
                    MessageType.STORY_ALBUM_LINK_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.STORY_ALBUMS_REQUEST, MessageType.STORY_ALBUM_MUTATE_REQUEST,
                            MessageType.STORY_ALBUMS_REORDER_REQUEST):
            try:
                if message_type == MessageType.STORY_ALBUMS_REORDER_REQUEST:
                    result = self.stories_service.reorder_albums(session.user_id, payload)
                elif message_type == MessageType.STORY_ALBUM_MUTATE_REQUEST:
                    result = self.stories_service.mutate_album(session.user_id, payload)
                else:
                    result = self.stories_service.albums(session.user_id, payload.owner_user_id)
                return make_response(MessageType.STORY_ALBUMS_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.STORY_REPLY_REQUEST:
            limited = self._rate_check(op="message_send", key=session_id, correlation_id=correlation_id,
                                       session_id=session_id, actor_user_id=session.user_id)
            if limited is not None:
                return limited
            try:
                recipient = self.stories_service.reply_recipient(session.user_id, payload.story_id)
                delivery, updates, replayed = self.chat_service.send_story_reply(
                    session.user_id, recipient, payload.story_id, payload.text, payload.send_key, payload.formatting,
                )
                for user_id, update in updates:
                    self._apply_conversation_preferences(user_id, update)
                    self._fanout_to_users(
                        user_ids=[user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.CONVERSATION_UPDATED, payload=update,
                        correlation_id=f"push_direct_{delivery.conversation_id}",
                    )
                if not replayed:
                    self._publish_sent_message(delivery, session_id)
                return make_response(MessageType.MESSAGE_DELIVER, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=delivery).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.STORY_READ_REQUEST, MessageType.STORY_PUBLISH_REQUEST, MessageType.STORY_LIST_REQUEST,
                            MessageType.STORY_PHOTO_REQUEST, MessageType.STORY_MANAGE_REQUEST, MessageType.STORY_LIKE_REQUEST,
                            MessageType.STORY_MANAGE_BATCH_REQUEST,
                            MessageType.STORY_VIEWERS_REQUEST, MessageType.STORY_MEDIA_REQUEST,
                            MessageType.STORY_DETAILS_REQUEST):
            try:
                changes_feed = message_type in (
                    MessageType.STORY_READ_REQUEST, MessageType.STORY_PUBLISH_REQUEST, MessageType.STORY_MANAGE_REQUEST,
                    MessageType.STORY_LIKE_REQUEST, MessageType.STORY_MANAGE_BATCH_REQUEST,
                ) or (message_type in (MessageType.STORY_PHOTO_REQUEST, MessageType.STORY_MEDIA_REQUEST)
                      and payload.mark_viewed)
                tracking = self.stories_service.track_feed_changes(
                    (session.user_id,) if message_type in (
                        MessageType.STORY_PUBLISH_REQUEST, MessageType.STORY_MANAGE_BATCH_REQUEST,
                    ) else (),
                    story_id=getattr(payload, "story_id", ""),
                ) if changes_feed else nullcontext(set())
                with tracking as story_changes:
                    if message_type == MessageType.STORY_READ_REQUEST:
                        assert isinstance(payload, StoryReadRequestPayload)
                        result = self.stories_service.mark_read(session.user_id, payload.story_id, payload.record_view)
                        kind = MessageType.STORY_UPDATED
                    elif message_type == MessageType.STORY_PUBLISH_REQUEST:
                        assert isinstance(payload, StoryPublishRequestPayload)
                        story = self.stories_service.publish(session.user_id, payload.caption, payload.audience,
                            payload.selected_user_ids, payload.duration_hours, payload.on_profile,
                            payload.content_b64, payload.mime_type)
                        result, kind = story, MessageType.STORY_UPDATED
                    elif message_type == MessageType.STORY_LIST_REQUEST:
                        assert isinstance(payload, StoryListRequestPayload)
                        result = self.stories_service.list(session.user_id, payload.owner_user_id, payload.section, payload.before)
                        kind = MessageType.STORY_LIST_RESPONSE
                    elif message_type == MessageType.STORY_PHOTO_REQUEST:
                        assert isinstance(payload, StoryPhotoRequestPayload)
                        contents = self.stories_service.photo(session.user_id, payload.story_id, payload.mark_viewed)
                        result, kind = {"story_id": payload.story_id, "content_b64": contents}, MessageType.STORY_PHOTO_RESPONSE
                    elif message_type == MessageType.STORY_MEDIA_REQUEST:
                        result = self.stories_service.media(session.user_id, payload.story_id, payload.mark_viewed)
                        kind = MessageType.STORY_MEDIA_RESPONSE
                    elif message_type == MessageType.STORY_DETAILS_REQUEST:
                        result = self.stories_service.details(session.user_id, payload.story_id)
                        kind = MessageType.STORY_UPDATED
                    elif message_type == MessageType.STORY_LIKE_REQUEST:
                        result = self.stories_service.set_like(session.user_id, payload.story_id, payload.liked)
                        kind = MessageType.STORY_UPDATED
                    elif message_type == MessageType.STORY_VIEWERS_REQUEST:
                        result = self.stories_service.viewers(session.user_id, payload.story_id, payload.liked_only, payload.before)
                        kind = MessageType.STORY_VIEWERS_RESPONSE
                    elif message_type == MessageType.STORY_MANAGE_BATCH_REQUEST:
                        assert isinstance(payload, StoryManageBatchRequestPayload)
                        result = self.stories_service.manage_batch(
                            session.user_id, payload.story_ids, payload.operation, payload.request_id,
                        )
                        kind = MessageType.STORY_MANAGE_BATCH_RESPONSE
                    else:
                        assert isinstance(payload, StoryManageRequestPayload)
                        result = self.stories_service.manage(session.user_id, payload.story_id, payload.operation)
                        kind = MessageType.STORY_UPDATED
                self._push_story_feed_changes(story_changes)
                return make_response(kind, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.NOTIFICATION_ACTIVITY_LIST_REQUEST,
                            MessageType.NOTIFICATION_ACTIVITY_GET_REQUEST,
                            MessageType.NOTIFICATION_ACTIVITY_READ_REQUEST):
            try:
                if message_type == MessageType.NOTIFICATION_ACTIVITY_LIST_REQUEST:
                    assert isinstance(payload, NotificationActivityListRequestPayload)
                    result = self.chat_service.list_notification_activity(session.user_id, payload.cursor, payload.limit)
                elif message_type == MessageType.NOTIFICATION_ACTIVITY_GET_REQUEST:
                    assert isinstance(payload, NotificationActivityGetRequestPayload)
                    result = self.chat_service.get_notification_activity(
                        session.user_id, payload.conversation_id, payload.message_id, payload.event_id,
                    )
                else:
                    assert isinstance(payload, NotificationActivityReadRequestPayload)
                    result = self.chat_service.read_notification_activity(
                        session.user_id, payload.conversation_id, payload.message_id, payload.event_ids,
                    )
                    if result["items"]:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id="", actor_user_id=session.user_id,
                            message_type=MessageType.NOTIFICATION_ACTIVITY_CHANGED, payload=result,
                            correlation_id="push_notification_activity_read",
                        )
                return make_response(
                    MessageType.NOTIFICATION_ACTIVITY_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (
            MessageType.FAVORITE_REACTION_SETTINGS_GET_REQUEST,
            MessageType.FAVORITE_REACTION_SETTINGS_UPDATE_REQUEST,
        ):
            try:
                if message_type == MessageType.FAVORITE_REACTION_SETTINGS_GET_REQUEST:
                    result = self.favorite_reactions.get(session.user_id)
                else:
                    assert isinstance(payload, FavoriteReactionSettingsUpdateRequestPayload)
                    result, changed = self.favorite_reactions.update(
                        session.user_id, payload.revision, payload.emoji,
                    )
                    if changed:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id="",
                            actor_user_id=session.user_id,
                            message_type=MessageType.FAVORITE_REACTION_SETTINGS_CHANGED,
                            payload=result,
                            correlation_id=f"push_favorite_reaction_settings_{result['revision']}",
                        )
                return make_response(
                    MessageType.FAVORITE_REACTION_SETTINGS_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (
            MessageType.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST,
            MessageType.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST,
        ):
            try:
                with self.state.account_settings_lock:
                    if message_type == MessageType.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST:
                        result = self.reaction_notification_settings.get(session.user_id)
                    else:
                        assert isinstance(payload, ReactionNotificationSettingsUpdateRequestPayload)
                        result, changed = self.reaction_notification_settings.update(
                            session.user_id, payload.revision, messages_from=payload.messages_from,
                            poll_votes_from=payload.poll_votes_from, show_previews=payload.show_previews,
                        )
                        if changed:
                            self._fanout_to_users(
                                user_ids=[session.user_id], origin_session_id="", actor_user_id=session.user_id,
                                message_type=MessageType.REACTION_NOTIFICATION_SETTINGS_CHANGED, payload=result,
                                correlation_id=f"push_reaction_notification_settings_{result['revision']}",
                            )
                return make_response(
                    MessageType.REACTION_NOTIFICATION_SETTINGS_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (
            MessageType.NOTIFICATION_TONES_LIST_REQUEST, MessageType.NOTIFICATION_TONE_UPLOAD_REQUEST,
            MessageType.NOTIFICATION_TONE_GET_REQUEST, MessageType.NOTIFICATION_TONE_DELETE_REQUEST,
            MessageType.NOTIFICATION_TONE_SAVE_REQUEST,
        ):
            try:
                changed = False
                rules_changed = False
                response_type = MessageType.NOTIFICATION_TONES_RESPONSE
                if message_type == MessageType.NOTIFICATION_TONES_LIST_REQUEST:
                    result = self.notification_tones.list(session.user_id)
                elif message_type == MessageType.NOTIFICATION_TONE_UPLOAD_REQUEST:
                    assert isinstance(payload, NotificationToneUploadRequestPayload)
                    result, changed = self.notification_tones.upload(
                        session.user_id, payload.file_name, payload.mime_type, payload.content_b64,
                    )
                    response_type = MessageType.NOTIFICATION_TONE_RESPONSE
                elif message_type == MessageType.NOTIFICATION_TONE_SAVE_REQUEST:
                    assert isinstance(payload, NotificationToneSaveRequestPayload)
                    result, changed = self.notification_tones.save_message(
                        session.user_id, payload.conversation_id, payload.message_id,
                    )
                    response_type = MessageType.NOTIFICATION_TONE_RESPONSE
                elif message_type == MessageType.NOTIFICATION_TONE_GET_REQUEST:
                    assert isinstance(payload, NotificationToneRequestPayload)
                    result = self.notification_tones.get(session.user_id, payload.tone_id)
                    response_type = MessageType.NOTIFICATION_TONE_RESPONSE
                else:
                    assert isinstance(payload, NotificationToneRequestPayload)
                    result, changed, rules_changed = self.notification_tones.delete(session.user_id, payload.tone_id)
                if changed:
                    catalog = result["catalog"] if response_type == MessageType.NOTIFICATION_TONE_RESPONSE else result
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.NOTIFICATION_TONES_CHANGED, payload=catalog,
                        correlation_id="push_notification_tones",
                    )
                if rules_changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id="", actor_user_id=session.user_id,
                        message_type=MessageType.NOTIFICATION_RULES_CHANGED,
                        payload=self.notification_rules.get(session.user_id), correlation_id="push_notification_rules",
                    )
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.NOTIFICATION_RULES_GET_REQUEST, MessageType.NOTIFICATION_RULES_UPDATE_REQUEST):
            try:
                if message_type == MessageType.NOTIFICATION_RULES_UPDATE_REQUEST:
                    assert isinstance(payload, NotificationRulesUpdateRequestPayload)
                    with self.state.conversation_preferences_lock, self.state.account_settings_lock:
                        before = self.notification_rules.get(session.user_id)
                        notification_peers = {entry["conversation_id"] for entry in before["exceptions"]}
                        if isinstance(payload.exceptions, list):
                            notification_peers.update(
                                change["conversation_id"] for change in payload.exceptions
                                if isinstance(change, dict) and isinstance(change.get("conversation_id"), str)
                            )
                        previous_versions = {
                            peer: self.state.conversation_preference_versions.get((session.user_id, peer))
                            for peer in notification_peers
                        }
                        result = self.notification_rules.update(
                            session.user_id, payload.revision, payload.category,
                            payload.enabled, payload.exceptions, int(self.clock() * 1000),
                            payload.category_muted_until_ms, payload.clear_exceptions,
                            payload.category_sound_enabled, payload.category_tone_id,
                        )
                        preferences = [
                            preference_snapshot(self.state, session.user_id, peer)
                            for peer in sorted(notification_peers)
                            if previous_versions[peer]
                            != self.state.conversation_preference_versions.get((session.user_id, peer))
                        ]
                    if result["revision"] != before["revision"]:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.NOTIFICATION_RULES_CHANGED,
                            payload=result, correlation_id="push_notification_rules",
                        )
                    for current in preferences:
                        if current is not None:
                            self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                                current.conversation_id, current.archived, current.muted_until_ms,
                            ))
                else:
                    result = self.notification_rules.get(session.user_id)
                return make_response(MessageType.NOTIFICATION_RULES_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST:
            try:
                assert isinstance(payload, NotificationActorPolicyRequestPayload)
                result = self.notification_rules.actor_policy(
                    session.user_id, payload.sender_user_id, int(self.clock() * 1000),
                )
                return make_response(
                    MessageType.NOTIFICATION_ACTOR_POLICY_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.PEER_BUSINESS_HOURS_REQUEST, MessageType.PEER_PROFILE_DETAILS_REQUEST):
            try:
                if not isinstance(payload.conversation_id, str) or len(payload.conversation_id) > 128:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid conversation.")
                conversation = self.chat_service.require_message_delivery(payload.conversation_id, session.user_id)
                if conversation.effective_peer_kind != "user":
                    raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
                target = next((user for user in conversation.participant_user_ids if user != session.user_id), session.user_id)
                now = self.clock()
                hours = self.business_hours.published(target, now)
                if message_type == MessageType.PEER_PROFILE_DETAILS_REQUEST:
                    result = {"business_hours": hours, "emoji_status": self.emoji_status.published(target, int(now * 1000)),
                              "business_intro": self.business_intro.published(target) if target != session.user_id else {},
                              "business_location": self.business_location.published(target),
                              "birthday": self.birthday.published(target, session.user_id),
                              "avatar_attachment_id": self.chat_service.profile_photo_for(target, session.user_id),
                              "bio": self.chat_service.profile_bio_for(target, session.user_id)}
                    with self.state.persistence_guard():
                        if target not in self.state.users:
                            raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                        result["username"] = self.state.users[target].public_username
                    channel = self.chat_service.personal_channel_for(target, session.user_id)
                    result["personal_channel"] = asdict(channel) if channel else None
                    response_type = MessageType.PEER_PROFILE_DETAILS_RESPONSE
                else:
                    result = hours
                    response_type = MessageType.PEER_BUSINESS_HOURS_RESPONSE
                return make_response(response_type, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_HOURS_GET_REQUEST, MessageType.BUSINESS_HOURS_UPDATE_REQUEST,
                            MessageType.BUSINESS_TIMEZONES_REQUEST):
            try:
                response_type = MessageType.BUSINESS_HOURS_RESPONSE
                if message_type == MessageType.BUSINESS_TIMEZONES_REQUEST:
                    result = self.business_hours.timezones(self.clock())
                    response_type = MessageType.BUSINESS_TIMEZONES_RESPONSE
                elif message_type == MessageType.BUSINESS_HOURS_UPDATE_REQUEST:
                    result, changed = self.business_hours.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_HOURS_CHANGED,
                            payload=result, correlation_id="push_business_hours")
                else:
                    result = self.business_hours.get(session.user_id)
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_AUTOMATION_GET_REQUEST, MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST):
            try:
                if message_type == MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST:
                    result, changed = self.business_automation.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                            message_type=MessageType.BUSINESS_AUTOMATION_CHANGED, payload=result,
                            correlation_id=f"push_business_automation_{result['kind']}",
                        )
                else:
                    result = self.business_automation.get(session.user_id, payload.kind)
                return make_response(MessageType.BUSINESS_AUTOMATION_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_LINKS_GET_REQUEST, MessageType.BUSINESS_LINK_MUTATE_REQUEST,
                            MessageType.BUSINESS_LINK_RESOLVE_REQUEST):
            try:
                response_type = MessageType.BUSINESS_LINKS_RESPONSE
                if message_type == MessageType.BUSINESS_LINK_MUTATE_REQUEST:
                    result, changed = self.business_links.mutate(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_LINKS_CHANGED,
                            payload=result, correlation_id="push_business_links")
                elif message_type == MessageType.BUSINESS_LINK_RESOLVE_REQUEST:
                    limited = self._rate_check(
                        op=message_type.value, key=session.user_id, correlation_id=correlation_id,
                        session_id=session_id, actor_user_id=session.user_id,
                    )
                    if limited is not None:
                        return limited
                    result = self.business_links.resolve(session.user_id, payload.id)
                    response_type = MessageType.BUSINESS_LINK_RESOLVE_RESPONSE
                else:
                    result = self.business_links.list(session.user_id)
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_BOT_SET_USERNAME_REQUEST,
                            MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST,
                            MessageType.BUSINESS_BOT_SET_PHOTO_REQUEST,
                            MessageType.BUSINESS_BOT_SET_BIO_REQUEST,
                            MessageType.BUSINESS_BOT_SET_NAME_REQUEST,
                            MessageType.BUSINESS_BOT_CONNECTIONS_REQUEST,
                            MessageType.BUSINESS_BOT_PHOTO_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_FILE_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_FILE_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_VOICE_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_VOICE_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_MUSIC_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_MUSIC_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_VIDEO_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_VIDEO_NOTE_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_ANIMATION_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_STICKER_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_EDIT_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_DELETION_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_MEDIA_DELETION_EVENTS_REQUEST,
                            MessageType.BUSINESS_BOT_VIDEO_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_VIDEO_NOTE_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_ANIMATION_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_STICKER_CHUNK_REQUEST,
                            MessageType.BUSINESS_BOT_EVENTS_REQUEST, MessageType.BUSINESS_BOT_REPLY_REQUEST,
                            MessageType.BUSINESS_BOT_MARK_READ_REQUEST,
                            MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
                            MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST):
            try:
                if message_type == MessageType.BUSINESS_BOT_SET_USERNAME_REQUEST:
                    result = self.business_bot_execution.set_username(session.user_id, payload)
                    if result["changed"]:
                        self._notify_profile_username_change(payload.owner_user_id)
                    response_type = MessageType.BUSINESS_BOT_SET_USERNAME_RESPONSE
                elif message_type in (MessageType.BUSINESS_BOT_SET_PHOTO_REQUEST,
                                    MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST):
                    public_photo = message_type == MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST
                    previous = self._profile_photo_viewers(payload.owner_user_id) if isinstance(
                        payload.owner_user_id, str) else set()
                    result = self.business_bot_execution.set_photo(
                        session.user_id, payload, public_photo=public_photo,
                    )
                    if result["changed"]:
                        if public_photo:
                            self._fanout_to_users(
                                user_ids=[payload.owner_user_id], origin_session_id=session_id,
                                actor_user_id=payload.owner_user_id,
                                message_type=MessageType.PROFILE_PHOTO_PRIVACY_CHANGED,
                                payload=self.chat_service.profile_photo_privacy.get(payload.owner_user_id),
                                correlation_id="push_profile_photo_privacy_changed",
                            )
                        self._notify_profile_photo_change(
                            payload.owner_user_id,
                            previous | self._profile_photo_viewers(payload.owner_user_id)
                            | {payload.owner_user_id},
                        )
                    response_type = (MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_RESPONSE if public_photo
                                     else MessageType.BUSINESS_BOT_SET_PHOTO_RESPONSE)
                elif message_type == MessageType.BUSINESS_BOT_SET_BIO_REQUEST:
                    # These are invalidation hints only; reads still enforce current privacy.
                    previous = self._profile_bio_viewers(payload.owner_user_id) if isinstance(
                        payload.owner_user_id, str) else set()
                    result = self.business_bot_execution.set_bio(session.user_id, payload)
                    if result["changed"]:
                        self._notify_profile_bio_change(
                            payload.owner_user_id,
                            previous | self._profile_bio_viewers(payload.owner_user_id)
                            | {payload.owner_user_id},
                        )
                    response_type = MessageType.BUSINESS_BOT_SET_BIO_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_SET_NAME_REQUEST:
                    result, name_updates = self.business_bot_execution.set_name(session.user_id, payload)
                    for update in name_updates:
                        self._fanout_to_conversation(
                            conversation_id=update.conversation_id, origin_session_id=session_id,
                            actor_user_id=payload.owner_user_id, message_type=MessageType.CONVERSATION_UPDATED,
                            payload=update, correlation_id=f"push_user_name_{update.conversation_id}_{update.version}",
                        )
                    response_type = MessageType.BUSINESS_BOT_SET_NAME_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_CONNECTIONS_REQUEST:
                    result = self.business_bot_execution.connections(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_CONNECTIONS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_EVENTS_REQUEST:
                    result = self.business_bot_execution.events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_PHOTO_EVENTS_REQUEST:
                    result = self.business_bot_execution.events(session.user_id, payload, photos=True)
                    response_type = MessageType.BUSINESS_BOT_PHOTO_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST:
                    result = self.business_bot_execution.photo_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_PHOTO_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_FILE_EVENTS_REQUEST:
                    result = self.business_bot_execution.file_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_FILE_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_FILE_CHUNK_REQUEST:
                    result = self.business_bot_execution.file_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_FILE_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VOICE_EVENTS_REQUEST:
                    result = self.business_bot_execution.voice_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VOICE_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VOICE_CHUNK_REQUEST:
                    result = self.business_bot_execution.voice_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VOICE_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_MUSIC_EVENTS_REQUEST:
                    result = self.business_bot_execution.music_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_MUSIC_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_MUSIC_CHUNK_REQUEST:
                    result = self.business_bot_execution.music_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_MUSIC_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VIDEO_EVENTS_REQUEST:
                    result = self.business_bot_execution.video_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VIDEO_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VIDEO_CHUNK_REQUEST:
                    result = self.business_bot_execution.video_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VIDEO_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VIDEO_NOTE_EVENTS_REQUEST:
                    result = self.business_bot_execution.video_note_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VIDEO_NOTE_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_VIDEO_NOTE_CHUNK_REQUEST:
                    result = self.business_bot_execution.video_note_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_VIDEO_NOTE_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_ANIMATION_EVENTS_REQUEST:
                    result = self.business_bot_execution.animation_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_ANIMATION_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_STICKER_EVENTS_REQUEST:
                    result = self.business_bot_execution.sticker_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_STICKER_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_EDIT_EVENTS_REQUEST:
                    result = self.business_bot_execution.edit_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_EDIT_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_DELETION_EVENTS_REQUEST:
                    result = self.business_bot_execution.deletion_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_DELETION_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_MEDIA_DELETION_EVENTS_REQUEST:
                    result = self.business_bot_execution.media_deletion_events(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_MEDIA_DELETION_EVENTS_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_ANIMATION_CHUNK_REQUEST:
                    result = self.business_bot_execution.animation_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_ANIMATION_CHUNK_RESPONSE
                elif message_type == MessageType.BUSINESS_BOT_STICKER_CHUNK_REQUEST:
                    result = self.business_bot_execution.sticker_chunk(session.user_id, payload)
                    response_type = MessageType.BUSINESS_BOT_STICKER_CHUNK_RESPONSE
                elif message_type in (MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
                                      MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST):
                    received = message_type == MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST
                    operation = (self.business_bot_execution.delete_received_messages if received
                                 else self.business_bot_execution.delete_messages)
                    result, deleted = operation(session.user_id, payload)
                    if deleted is not None:
                        for identifier in deleted.deleted_message_ids:
                            self._fanout_to_conversation(conversation_id=deleted.conversation_id,
                                origin_session_id=session_id, actor_user_id=payload.owner_user_id,
                                message_type=MessageType.MESSAGE_DELETED,
                                payload=MessageDeletedPayload(deleted.conversation_id, identifier, payload.owner_user_id),
                                correlation_id=f"push_bot_delete_{deleted.request_id}_{identifier}")
                    response_type = (MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_RESPONSE if received
                                     else MessageType.BUSINESS_BOT_DELETE_MESSAGES_RESPONSE)
                elif message_type == MessageType.BUSINESS_BOT_MARK_READ_REQUEST:
                    result, update = self.business_bot_execution.mark_read(session.user_id, payload)
                    self._fanout_to_conversation(conversation_id=payload.conversation_id,
                        origin_session_id=session_id, actor_user_id=payload.owner_user_id,
                        message_type=MessageType.MESSAGE_READ_UPDATE, payload=update,
                        correlation_id=f"push_read_{payload.conversation_id}_{payload.owner_user_id}")
                    preferences = preference_snapshot(
                        self.state, payload.owner_user_id, payload.conversation_id)
                    if preferences is not None and result["changed"]:
                        self._push_delivery_preferences(payload.owner_user_id,
                            ConversationPreferencesChangedPayload(payload.conversation_id,
                                preferences.archived, preferences.muted_until_ms))
                    response_type = MessageType.BUSINESS_BOT_MARK_READ_RESPONSE
                else:
                    limited = self._rate_check(op="message_send", key=session_id,
                        correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id)
                    if limited is not None:
                        return limited
                    result, delivery = self.business_bot_execution.reply(session.user_id, payload)
                    if delivery is not None:
                        self._publish_sent_message(delivery, session_id)
                    response_type = MessageType.BUSINESS_BOT_REPLY_RESPONSE
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                           actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_BOT_CHAT_GET_REQUEST,
                            MessageType.BUSINESS_BOT_CHAT_UPDATE_REQUEST):
            try:
                if message_type == MessageType.BUSINESS_BOT_CHAT_UPDATE_REQUEST:
                    result, changed = self.business_bot_chats.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_BOT_CHAT_CHANGED,
                            payload={"conversation_id": payload.conversation_id},
                            correlation_id="push_business_bot_chat",
                        )
                        self._push_bot_connection_changed(session.user_id, {result["bot_id"]})
                        if payload.action == "remove":
                            self._fanout_to_users(
                                user_ids=[session.user_id], origin_session_id="",
                                actor_user_id=session.user_id, message_type=MessageType.BUSINESS_BOTS_CHANGED,
                                payload=self.business_bots.get(session.user_id), correlation_id="push_business_bots",
                            )
                else:
                    result = self.business_bot_chats.get(session.user_id, payload.conversation_id)
                return make_response(
                    MessageType.BUSINESS_BOT_CHAT_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.BUSINESS_BOTS_GET_REQUEST, MessageType.BUSINESS_BOTS_LOOKUP_REQUEST,
                            MessageType.BUSINESS_BOTS_UPDATE_REQUEST):
            try:
                response_type = MessageType.BUSINESS_BOTS_RESPONSE
                if message_type == MessageType.BUSINESS_BOTS_LOOKUP_REQUEST:
                    limited = self._rate_check(
                        op=message_type.value, key=session.user_id, correlation_id=correlation_id,
                        session_id=session_id, actor_user_id=session.user_id,
                    )
                    if limited is not None:
                        return limited
                    result = self.business_bots.lookup(session.user_id, payload.query)
                    response_type = MessageType.BUSINESS_BOTS_LOOKUP_RESPONSE
                elif message_type == MessageType.BUSINESS_BOTS_UPDATE_REQUEST:
                    with self.chat_service.message_mutation():
                        previous_bot = self.business_bots.get(session.user_id)["configuration"]["bot_id"]
                        existing = (self.business_bot_chats.existing_users(session.user_id)
                                    if self.business_bots.execution_enabled else None)
                        result, changed = self.business_bots.update(
                            session.user_id, payload, _existing_users=existing)
                    if changed:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id="",
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_BOTS_CHANGED,
                            payload=result, correlation_id="push_business_bots",
                        )
                        self._push_bot_connection_changed(session.user_id,
                            {previous_bot, result["configuration"]["bot_id"]})
                else:
                    result = self.business_bots.get(session.user_id)
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.BUSINESS_INTRO_GET_REQUEST, MessageType.BUSINESS_INTRO_UPDATE_REQUEST):
            try:
                if message_type == MessageType.BUSINESS_INTRO_UPDATE_REQUEST:
                    result, changed = self.business_intro.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_INTRO_CHANGED,
                            payload=result, correlation_id="push_business_intro")
                else:
                    result = self.business_intro.get(session.user_id)
                return make_response(MessageType.BUSINESS_INTRO_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.PRESENCE_PRIVACY_GET_REQUEST, MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST):
            actor = session.user_id
            try:
                if message_type == MessageType.PRESENCE_PRIVACY_UPDATE_REQUEST:
                    with self._presence_updates:
                        before = self._presence_visibility(actor, self._account_peers(actor))
                        result, changed = self.presence_service.privacy.update(actor, payload)
                        if changed:
                            self._refresh_presence_visibility(before)
                            self._fanout_to_users(user_ids=[actor], origin_session_id=session_id,
                                actor_user_id=actor, message_type=MessageType.PRESENCE_PRIVACY_CHANGED,
                                payload=result, correlation_id="push_presence_privacy")
                else:
                    result = self.presence_service.privacy.get(actor)
                return make_response(MessageType.PRESENCE_PRIVACY_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=actor, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=actor, message=exc)

        if message_type in (MessageType.BIRTHDAY_GET_REQUEST, MessageType.BIRTHDAY_UPDATE_REQUEST):
            try:
                if message_type == MessageType.BIRTHDAY_UPDATE_REQUEST:
                    result, changed = self.birthday.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BIRTHDAY_CHANGED,
                            payload=result, correlation_id="push_birthday")
                else:
                    result = self.birthday.get(session.user_id)
                return make_response(MessageType.BIRTHDAY_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.BUSINESS_LOCATION_GET_REQUEST, MessageType.BUSINESS_LOCATION_UPDATE_REQUEST):
            try:
                if message_type == MessageType.BUSINESS_LOCATION_UPDATE_REQUEST:
                    result, changed = self.business_location.update(session.user_id, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[session.user_id], origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.BUSINESS_LOCATION_CHANGED,
                            payload=result, correlation_id="push_business_location")
                else:
                    result = self.business_location.get(session.user_id)
                return make_response(MessageType.BUSINESS_LOCATION_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST):
            try:
                if message_type == MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST:
                    assert isinstance(payload, QuickReplyPhotoAlbumUploadInitRequestPayload)
                    upload_id, chunk_size = self.quick_reply_uploads.init_photo_album(
                        session.user_id, payload,
                    )
                    response_type = MessageType.ATTACHMENT_UPLOAD_INIT_RESPONSE
                    response_payload = {"upload_id": upload_id, "chunk_size": chunk_size,
                                        "request_id": payload.request_id}
                else:
                    assert isinstance(payload, QuickReplyPhotoAlbumUploadCompleteRequestPayload)
                    response_payload = self.quick_reply_uploads.complete_photo_album(
                        session.user_id, payload.upload_id, payload.request_id,
                    )
                    response_type = MessageType.QUICK_REPLY_RESPONSE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=response_payload,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=error)

        if message_type in (MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_COMPLETE_REQUEST):
            try:
                if message_type == MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST:
                    assert isinstance(payload, QuickReplyPhotoBatchUploadInitRequestPayload)
                    upload_id, chunk_size = self.quick_reply_uploads.init_photo_batch(
                        session.user_id, payload,
                    )
                    response_type = MessageType.ATTACHMENT_UPLOAD_INIT_RESPONSE
                    response_payload = {"upload_id": upload_id, "chunk_size": chunk_size,
                                        "request_id": payload.request_id}
                else:
                    assert isinstance(payload, QuickReplyPhotoBatchUploadCompleteRequestPayload)
                    response_payload = self.quick_reply_uploads.complete_photo_batch(
                        session.user_id, payload.upload_id, payload.request_id,
                    )
                    response_type = MessageType.QUICK_REPLY_RESPONSE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=response_payload,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=error)

        if message_type in (MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST,
                            MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST,
                            MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_VOICE_UPLOAD_COMPLETE_REQUEST,
                            MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST):
            try:
                if message_type in (MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                                    MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                                    MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST,
                                    MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST):
                    assert isinstance(payload, QuickReplyMediaUploadInitRequestPayload)
                    initialize = {
                        MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST: self.quick_reply_uploads.init,
                        MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST: self.quick_reply_uploads.init_file,
                        MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST: self.quick_reply_uploads.init_voice,
                        MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST: self.quick_reply_uploads.init_video_note,
                    }[message_type]
                    upload_id, chunk_size = initialize(session.user_id, payload)
                    response_type = MessageType.ATTACHMENT_UPLOAD_INIT_RESPONSE
                    response_payload = {"upload_id": upload_id, "chunk_size": chunk_size,
                                        "request_id": payload.request_id}
                else:
                    assert isinstance(payload, QuickReplyMediaUploadCompleteRequestPayload)
                    complete = {
                        MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST: self.quick_reply_uploads.complete,
                        MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST: self.quick_reply_uploads.complete_file,
                        MessageType.QUICK_REPLY_VOICE_UPLOAD_COMPLETE_REQUEST: self.quick_reply_uploads.complete_voice,
                        MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST: self.quick_reply_uploads.complete_video_note,
                    }[message_type]
                    response_payload = complete(
                        session.user_id, payload.upload_id, payload.request_id,
                    )
                    response_type = MessageType.QUICK_REPLY_RESPONSE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=response_payload,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=error)

        if message_type in (MessageType.QUICK_REPLIES_LIST_REQUEST, MessageType.QUICK_REPLY_GET_REQUEST,
                            MessageType.QUICK_REPLY_UPDATE_REQUEST):
            try:
                response_type = MessageType.QUICK_REPLY_RESPONSE
                if message_type == MessageType.QUICK_REPLIES_LIST_REQUEST:
                    result = self.quick_replies.list(session.user_id)
                    response_type = MessageType.QUICK_REPLIES_LIST_RESPONSE
                elif message_type == MessageType.QUICK_REPLY_GET_REQUEST:
                    result = self.quick_replies.get(session.user_id, payload.id)
                else:
                    result = self.quick_replies.update(session.user_id, payload)
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.EMOJI_STATUS_CATALOG_REQUEST:
            try:
                if (not isinstance(payload, EmojiStatusCatalogRequestPayload)
                        or not isinstance(payload.actor, str)):
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
                if payload.actor not in ("", session.user_id):
                    raise ServiceError(ErrorCode.CONVERSATION_PERMISSION_DENIED)
                result = self.emoji_status.catalog(session.user_id, int(self.clock() * 1000))
                return make_response(MessageType.EMOJI_STATUS_CATALOG_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.EMOJI_STATUS_GET_REQUEST, MessageType.EMOJI_STATUS_SET_REQUEST,
                            MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST,
                            MessageType.EMOJI_STATUS_COLLECTIBLE_SET_REQUEST):
            try:
                now = int(self.clock() * 1000)
                if message_type != MessageType.EMOJI_STATUS_GET_REQUEST:
                    assert isinstance(payload, EmojiStatusSetRequestPayload)
                    if message_type == MessageType.EMOJI_STATUS_COLLECTIBLE_SET_REQUEST:
                        if (not isinstance(payload.collectible_id, str) or not payload.collectible_id
                                or payload.document_id != "" or payload.text != ""):
                            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                               "Choose an owned collectible status.")
                    elif payload.collectible_id != "":
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD,
                                           "Choose a collectible status operation.")
                    elif message_type == MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST:
                        if not isinstance(payload.document_id, str) or not payload.document_id:
                            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a custom emoji.")
                    elif payload.document_id != "":
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a custom emoji status operation.")
                    options = {} if payload.document_id == "" else {"document_id": payload.document_id}
                    if payload.collectible_id:
                        options["collectible_id"] = payload.collectible_id
                    result = self.emoji_status.update(session.user_id, payload.text, payload.duration_seconds,
                                                     payload.revision, now, **options)
                    self._publish_emoji_status(session.user_id, session_id, result)
                else:
                    result = self.emoji_status.get(session.user_id, now)
                return make_response(MessageType.EMOJI_STATUS_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.STARS_HISTORY_REQUEST, MessageType.STARS_RECEIPT_REQUEST):
            try:
                if message_type == MessageType.STARS_HISTORY_REQUEST:
                    assert isinstance(payload, StarsHistoryRequestPayload)
                    result = self.stars_history.history(
                        session.user_id, payload.filter, payload.cursor, payload.limit,
                    )
                    response_type = MessageType.STARS_HISTORY_RESPONSE
                else:
                    assert isinstance(payload, StarsReceiptRequestPayload)
                    result = self.stars_history.receipt(session.user_id, payload.id)
                    response_type = MessageType.STARS_RECEIPT_RESPONSE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.ACCOUNT_FEATURES_GET_REQUEST:
            return make_response(
                MessageType.ACCOUNT_FEATURES_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=self._account_features_payload(session.user_id),
            ).to_dict()

        if message_type == MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST:
            assert isinstance(payload, AccountFeaturesUpdateRequestPayload)
            try:
                status_result = None
                with self.state.account_settings_lock, self.state.persistence_guard():
                    previous = self.state.account_features.get(session.user_id)
                    emoji_status = payload.emoji_status
                    if isinstance(emoji_status, str):
                        emoji_status = emoji_status.strip()
                    now = int(self.clock() * 1000)
                    if emoji_status or not isinstance(emoji_status, str):
                        current = self.emoji_status.get(session.user_id, now)
                        features, status_changed = self.emoji_status.prepare_update(
                            previous, emoji_status, 0, current["revision"], now,
                        )
                        features["emoji_status"] = emoji_status
                    else:
                        features = dict(previous or {})
                        status_changed = False
                    if payload.story_title.strip() or payload.story_text.strip():
                        features["stories_count"] = int(features.get("stories_count", 0)) + 1
                        features["last_story_title"] = payload.story_title.strip()[:80] or "Story"
                        features["last_story_text"] = payload.story_text.strip()[:280]
                    if payload.gift_title.strip():
                        features["gifts_available"] = max(0, int(features.get("gifts_available", 1)) - 1)
                        features["last_gift_title"] = payload.gift_title.strip()[:80]
                        features["last_gift_recipient_user_id"] = payload.gift_recipient_user_id.strip()[:64]
                    features.setdefault("premium", False)
                    features.setdefault("stars_balance", 0)
                    features.setdefault("wallet_balance", 0)
                    features.setdefault("gifts_available", 0)
                    self.state.account_features[session.user_id] = features
                    try:
                        self.state.save_runtime_state()
                    except Exception:
                        if previous is None:
                            self.state.account_features.pop(session.user_id, None)
                        else:
                            self.state.account_features[session.user_id] = previous
                        return self._error_response(
                            correlation_id=correlation_id, session_id=session_id,
                            actor_user_id=session.user_id,
                            message=ServiceError(ErrorCode.UNKNOWN, "Could not save account changes. Try again."),
                        )
                    response = self._account_features_payload(session.user_id)
                    if status_changed:
                        status_result = self.emoji_status.get(session.user_id, now)
                if status_result is not None:
                    self._publish_emoji_status(session.user_id, session_id, status_result)
                return make_response(
                    MessageType.ACCOUNT_FEATURES_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=response,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.DEVICE_LIST_REQUEST:
            devices = self.presence_service.list_devices(session.user_id)
            return make_response(
                MessageType.DEVICE_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=DeviceListResponsePayload(devices=devices),
            ).to_dict()

        if message_type == MessageType.DEVICE_REVOKE_REQUEST:
            assert isinstance(payload, DeviceRevokeRequestPayload)
            try:
                revoked = [
                    item.session_id for item in self.state.sessions_for_user(session.user_id)
                    if item.device_id == payload.device_id
                ]
                devices = self.presence_service.revoke_device(
                    session.user_id, session.session_id, payload.device_id
                )
                self._forget_revoked_sessions(revoked, session.user_id, "device_revoked")
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )
            return make_response(
                MessageType.DEVICE_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=DeviceListResponsePayload(devices=devices),
            ).to_dict()

        if message_type == MessageType.DEVICE_TRUST_UPDATE_REQUEST:
            assert isinstance(payload, DeviceTrustUpdateRequestPayload)
            try:
                devices = self.presence_service.update_trust(
                    session.user_id, payload.device_id, payload.trusted
                )
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )
            return make_response(
                MessageType.DEVICE_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=DeviceListResponsePayload(devices=devices),
            ).to_dict()

        if message_type == MessageType.CONVERSATION_SYNC:
            assert isinstance(payload, ConversationSyncRequestPayload)
            scope = (
                {"conversation_ids": payload.conversation_ids}
                if payload.conversation_ids is not None else {}
            )
            incremental = (
                payload.conversation_ids is not None or payload.cursors or payload.versions
                or payload.history_limits or payload.before_message_ids or payload.preference_versions
            )
            try:
                conversations = self.chat_service.sync_for_user_since(
                    session.user_id,
                    payload.cursors,
                    payload.versions,
                    payload.history_limits,
                    payload.before_message_ids,
                    preference_versions=payload.preference_versions,
                    **scope,
                )
            except ServiceError as error:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=error,
                )
            for conv in conversations:
                self._apply_conversation_preferences(session.user_id, conv)
            return make_response(
                MessageType.CONVERSATION_SYNC,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=ConversationSyncResponsePayload(
                    conversations=conversations,
                    sync_mode="delta" if incremental else "snapshot",
                    removed_conversation_ids=sorted(
                        cid for cid in set(payload.cursors) | set(payload.versions) | set(payload.preference_versions)
                        if (payload.conversation_ids is None or cid in payload.conversation_ids)
                        and not self.chat_service.conversation_visible(session.user_id, cid)
                    ),
                ),
            ).to_dict()

        if message_type in (
            MessageType.SCHEDULED_MESSAGES_LIST_REQUEST,
            MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST,
            MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST,
        ):
            try:
                if message_type == MessageType.SCHEDULED_MESSAGES_LIST_REQUEST:
                    assert isinstance(payload, ScheduledMessagesListRequestPayload)
                    pending = self.chat_service.list_scheduled(payload.conversation_id, session.user_id)
                    return make_response(
                        MessageType.SCHEDULED_MESSAGES_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                        actor_user_id=session.user_id, payload=pending,
                    ).to_dict()
                if message_type == MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST:
                    assert isinstance(payload, ScheduledMessageRescheduleRequestPayload)
                    delivery = self.chat_service.reschedule_message(
                        payload.conversation_id, payload.message_id, session.user_id, payload.scheduled_at_ms,
                        schedule_repeat_period=payload.schedule_repeat_period,
                    )
                    self._push_scheduled_snapshot(payload.conversation_id, session.user_id, session_id)
                else:
                    assert isinstance(payload, MessageDeleteRequestPayload)
                    delivery = self.chat_service.send_scheduled_now(payload.conversation_id, payload.message_id, session.user_id)
                return make_response(
                    MessageType.MESSAGE_DELIVER, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=delivery,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.MESSAGE_SEND_CONTACT_ONCE:
            limited = self._rate_check(
                op="message_send", key=session_id, correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            try:
                assert isinstance(payload, MessageSendContactOnceRequestPayload)
                intent = ContactCardIntent.from_payload(payload)
                delivery, replayed = self.chat_service.send_contact_card_once(
                    session.user_id, intent,
                    lambda: self.contacts_service.contact_detail_card(session.user_id, intent),
                )
                if not replayed:
                    self._fanout_to_conversation(
                        conversation_id=delivery.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                        payload=delivery, correlation_id=f"push_{delivery.message_id}",
                    )
                    self._enqueue_mock_pushes_for_offline_recipients(
                        conversation_id=delivery.conversation_id, sender_user_id=session.user_id,
                        body_summary=delivery.text[:80],
                    )
                return make_response(
                    MessageType.MESSAGE_DELIVER, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id,
                    payload=dict(asdict(delivery), request_id=intent.request_id, replayed=replayed),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.MESSAGE_SEND_CONTACT:
            limited = self._rate_check(
                op="message_send", key=session_id, correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            try:
                assert isinstance(payload, MessageSendContactRequestPayload)
                contact = self.contacts_service.contact_card(session.user_id, payload.target_user_id)
                delivery = self.chat_service.send_contact_card(payload.conversation_id, session.user_id, contact)
                self._fanout_to_conversation(
                    conversation_id=delivery.conversation_id, origin_session_id=session_id,
                    actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                    payload=delivery, correlation_id=f"push_{delivery.message_id}",
                )
                self._enqueue_mock_pushes_for_offline_recipients(
                    conversation_id=delivery.conversation_id, sender_user_id=session.user_id,
                    body_summary=delivery.text[:80],
                )
                return make_response(
                    MessageType.MESSAGE_DELIVER, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=delivery,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.QUICK_REPLY_SEND_REQUEST:
            limited = self._rate_check(op="message_send", key=session_id, correlation_id=correlation_id,
                                       session_id=session_id, actor_user_id=session.user_id)
            if limited is not None:
                return limited
            try:
                if not isinstance(payload.conversation_id, str) or len(payload.conversation_id) > 128:
                    raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Invalid conversation.")
                reply = self.quick_replies.for_send(session.user_id, payload.id, payload.revision, payload.send_key)
                deliveries, replayed = self.chat_service.send_quick_reply(payload.conversation_id, session.user_id,
                                                                         reply, payload.send_key)
                for message in deliveries:
                    self._publish_sent_message(message, session_id)
                return make_response(MessageType.QUICK_REPLY_SEND_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id,
                                     payload={"messages": [asdict(message) for message in deliveries],
                                              "replayed": replayed}).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.MESSAGE_PHOTO_PREFLIGHT_REQUEST:
            try:
                result = self.chat_service.preflight_photo(session.user_id, payload)
                return make_response(
                    MessageType.MESSAGE_PHOTO_PREFLIGHT_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.MESSAGE_TEXT_PREFLIGHT_REQUEST:
            try:
                result = self.chat_service.preflight_text(session.user_id, payload)
                return make_response(
                    MessageType.MESSAGE_TEXT_PREFLIGHT_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.MESSAGE_SEND, MessageType.MESSAGE_SEND_FORMATTED):
            limited = self._rate_check(
                op="message_send", key=session_id,
                correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            try:
                assert isinstance(payload, MessageSendRequestPayload)
                draft_before_send = self.drafts_service.get(session.user_id, payload.conversation_id)
                request_id = validate_send_request_id(payload.request_id)
                arguments = dict(
                    conversation_id=payload.conversation_id,
                    sender_user_id=session.user_id,
                    text=payload.text,
                    reply_to_message_id=payload.reply_to_message_id,
                    silent=payload.silent,
                    scheduled_at_ms=payload.scheduled_at_ms,
                    formatting=payload.formatting,
                    schedule_repeat_period=payload.schedule_repeat_period,
                    clear_draft=payload.clear_draft,
                )
                replayed = False
                if request_id:
                    message_result, replayed = self.chat_service.send_message_once(request_id=request_id, **arguments)
                else:
                    message_result = self.chat_service.send_message(**arguments)
                if not replayed:
                    if not message_result.scheduled:
                        self._publish_sent_message(message_result, session_id)
                    else:
                        self._push_scheduled_snapshot(payload.conversation_id, session.user_id, session_id)
                # The default clears the original current draft. Independent
                # sends can preserve it; replay never applies either effect again.
                try:
                    if not replayed and payload.clear_draft:
                        self.drafts_service.clear_if_current(draft_before_send)
                except ServiceError:
                    # The delivered message has already been committed and fanned out.
                    pass
                acknowledgement = (dict(asdict(message_result), request_id=request_id, replayed=replayed)
                                   if request_id else message_result)
                return make_response(
                    MessageType.MESSAGE_DELIVER,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=acknowledgement,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.SERVICE_COMMAND:
            limited = self._rate_check(
                op="service_command", key=session_id,
                correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            try:
                assert isinstance(payload, ServiceCommandRequestPayload)
                message_result = self.chat_service.service_command(
                    conversation_id=payload.conversation_id,
                    sender_user_id=session.user_id,
                    command=payload.command,
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_DELIVER,
                    payload=message_result,
                    correlation_id=f"push_{message_result.message_id}",
                )
                return make_response(
                    MessageType.MESSAGE_DELIVER,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=message_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.MESSAGE_SEND_ATTACHMENT:
            limited = self._rate_check(
                op="message_send_attachment", key=session_id,
                correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            try:
                assert isinstance(payload, MessageSendAttachmentRequestPayload)
                message_result = self.chat_service.send_attachment_message(
                    conversation_id=payload.conversation_id,
                    sender_user_id=session.user_id,
                    caption=payload.caption,
                    filename=payload.filename,
                    mime_type=payload.mime_type,
                    content_b64=payload.content_b64,
                    declared_size_bytes=payload.size_bytes,
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_DELIVER,
                    payload=message_result,
                    correlation_id=f"push_{message_result.message_id}",
                )
                return make_response(
                    MessageType.MESSAGE_DELIVER,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=message_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.PHOTO_ALBUM_FORWARD_REQUEST, MessageType.MEDIA_ALBUM_FORWARD_REQUEST):
            try:
                assert isinstance(payload, PhotoAlbumForwardRequestPayload)
                media_album = message_type == MessageType.MEDIA_ALBUM_FORWARD_REQUEST
                forward = (self.chat_service.forward_media_album_once if media_album
                           else self.chat_service.forward_photo_album_once)
                identifiers, messages, replayed = forward(
                    source_conversation_id=payload.source_conversation_id,
                    source_message_ids=payload.source_message_ids,
                    target_conversation_id=payload.target_conversation_id,
                    actor_user_id=session.user_id, request_id=payload.request_id,
                    drop_author=payload.drop_author, drop_media_captions=payload.drop_media_captions,
                    silent=payload.silent,
                    scheduled_at_ms=payload.scheduled_at_ms,
                )
                if not replayed and messages and messages[0].scheduled:
                    self._push_scheduled_snapshot(payload.target_conversation_id, session.user_id, session_id)
                elif not replayed:
                    for message in messages:
                        self._fanout_to_conversation(
                            conversation_id=payload.target_conversation_id, origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                            payload=message, correlation_id=f"push_{message.message_id}",
                        )
                    if messages and not messages[0].silent:
                        self._enqueue_mock_pushes_for_offline_recipients(
                            conversation_id=payload.target_conversation_id, sender_user_id=session.user_id,
                            body_summary=notification_text(messages[0].text or messages[0].filename,
                                                           messages[0].formatting),
                        )
                return make_response(
                    (MessageType.MEDIA_ALBUM_FORWARD_RESPONSE if media_album
                     else MessageType.PHOTO_ALBUM_FORWARD_RESPONSE), correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id,
                    payload=PhotoAlbumForwardResponsePayload(
                        payload.source_conversation_id, payload.source_message_ids,
                        payload.target_conversation_id, payload.request_id, identifiers, messages, replayed,
                        payload.drop_author, payload.drop_media_captions,
                        payload.silent,
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.MESSAGE_FORWARD:
            try:
                assert isinstance(payload, MessageForwardRequestPayload)
                request_id = validate_send_request_id(payload.request_id)
                arguments = dict(
                    source_conversation_id=payload.source_conversation_id,
                    source_message_id=payload.source_message_id,
                    target_conversation_id=payload.target_conversation_id,
                    actor_user_id=session.user_id,
                    drop_author=payload.drop_author,
                    drop_media_captions=payload.drop_media_captions,
                    silent=payload.silent,
                    scheduled_at_ms=payload.scheduled_at_ms,
                )
                replayed = False
                if request_id:
                    message_result, replayed = self.chat_service.forward_message_once(request_id=request_id, **arguments)
                else:
                    message_result = self.chat_service.forward_message(**arguments)
                if not replayed and message_result.scheduled:
                    self._push_scheduled_snapshot(payload.target_conversation_id, session.user_id, session_id)
                elif not replayed:
                    self._fanout_to_conversation(
                        conversation_id=payload.target_conversation_id,
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.MESSAGE_DELIVER,
                        payload=message_result,
                        correlation_id=f"push_{message_result.message_id}",
                    )
                acknowledgement = (dict(
                    asdict(message_result), request_id=request_id, replayed=replayed,
                    source_conversation_id=payload.source_conversation_id,
                    source_message_id=payload.source_message_id,
                    drop_author=payload.drop_author, drop_media_captions=payload.drop_media_captions,
                ) if request_id else message_result)
                return make_response(
                    MessageType.MESSAGE_DELIVER,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=acknowledgement,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.GIF_CATALOG_REQUEST, MessageType.GIF_CATALOG_ITEM_REQUEST,
                            MessageType.GIF_LIBRARY_UPDATE_REQUEST):
            try:
                assert isinstance(payload, (GifCatalogRequestPayload, GifCatalogItemRequestPayload))
                if payload.actor != session.user_id:
                    raise ServiceError(ErrorCode.SESSION_ACTOR_MISMATCH)
                if message_type == MessageType.GIF_CATALOG_REQUEST:
                    result = self.gif_library.query(session.user_id, payload.query, payload.offset)
                    response_type = MessageType.GIF_CATALOG_RESPONSE
                elif message_type == MessageType.GIF_CATALOG_ITEM_REQUEST:
                    result = self.gif_library.item(session.user_id, payload.scope, payload.revision, payload.id)
                    response_type = MessageType.GIF_CATALOG_ITEM_RESPONSE
                else:
                    result = self.gif_library.set_saved(
                        session.user_id, payload.scope, payload.revision, payload.id, payload.saved,
                    )
                    response_type = MessageType.GIF_LIBRARY_UPDATE_RESPONSE
                    if result.changed:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                            message_type=MessageType.GIF_LIBRARY_CHANGED,
                            payload={"user_id": session.user_id, "revision": result.revision},
                            correlation_id=f"push_gif_library_{correlation_id}",
                        )
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=error,
                )

        if message_type in (MessageType.STICKER_CATALOG_REQUEST, MessageType.STICKER_CATALOG_ITEM_REQUEST,
                            MessageType.STICKER_LIBRARY_UPDATE_REQUEST, MessageType.STICKER_SET_PUBLISH_REQUEST,
                            MessageType.STICKER_SET_WITHDRAW_REQUEST):
            try:
                assert isinstance(payload, (StickerCatalogRequestPayload, StickerLibraryRequestPayload,
                                            StickerSetRequestPayload))
                if payload.actor != session.user_id:
                    raise ServiceError(ErrorCode.SESSION_ACTOR_MISMATCH)
                if message_type == MessageType.STICKER_CATALOG_REQUEST:
                    result = self.sticker_library.query(
                        session.user_id, payload.query, payload.set_id, payload.offset, payload.set_kind,
                    )
                    response_type = MessageType.STICKER_CATALOG_RESPONSE
                elif message_type == MessageType.STICKER_CATALOG_ITEM_REQUEST:
                    item = self.sticker_library.item(session.user_id, payload.scope, payload.revision, payload.id)
                    result = {"user_id": session.user_id, "scope": payload.scope,
                              "revision": payload.revision, "item": item}
                    response_type = MessageType.STICKER_CATALOG_ITEM_RESPONSE
                elif message_type == MessageType.STICKER_LIBRARY_UPDATE_REQUEST:
                    result = self.sticker_library.update(
                        session.user_id, payload.scope, payload.revision, payload.id, payload.operation, payload.enabled,
                    )
                    result.update({"id": payload.id, "operation": payload.operation, "enabled": payload.enabled})
                    response_type = MessageType.STICKER_LIBRARY_UPDATE_RESPONSE
                    if result["changed"]:
                        self._fanout_to_users(
                            user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                            message_type=MessageType.STICKER_LIBRARY_CHANGED,
                            payload={"user_id": session.user_id, "revision": result["revision"]},
                            correlation_id=f"push_sticker_library_{correlation_id}",
                        )
                else:
                    if message_type == MessageType.STICKER_SET_PUBLISH_REQUEST:
                        result = self.sticker_library.publish_set(
                            session.user_id, payload.title, payload.short_name, payload.attachment_ids,
                        )
                        response_type = MessageType.STICKER_SET_PUBLISH_RESPONSE
                    else:
                        result = self.sticker_library.withdraw_set(session.user_id, payload.set_id, payload.revision)
                        response_type = MessageType.STICKER_SET_WITHDRAW_RESPONSE
                    result["user_id"] = session.user_id
                    self._fanout_to_users(
                        user_ids=list(self.state.users), origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.STICKER_CATALOG_CHANGED,
                        payload={"revision": self.state.sticker_catalog.revision},
                        correlation_id=f"push_sticker_catalog_{correlation_id}",
                    )
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=error,
                )

        if message_type == MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST:
            try:
                assert isinstance(payload, AttachmentFetchChunkRequestPayload)
                fetched = self.quick_reply_media.fetch_chunk(
                    session.user_id, payload.attachment_id, payload.offset_bytes, payload.limit_bytes,
                )
                if fetched is None:
                    fetched = self.chat_service.fetch_attachment_chunk(
                        attachment_id=payload.attachment_id, requester_user_id=session.user_id,
                        offset_bytes=payload.offset_bytes, limit_bytes=payload.limit_bytes,
                    )
                return make_response(
                    MessageType.ATTACHMENT_FETCH_CHUNK_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=fetched,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.ATTACHMENT_FETCH_REQUEST:
            try:
                assert isinstance(payload, AttachmentFetchRequestPayload)
                fetched = self.gif_library.fetch(session.user_id, payload.attachment_id)
                if fetched is None:
                    fetched = self.sticker_library.fetch(session.user_id, payload.attachment_id)
                if fetched is None:
                    fetched = self.quick_reply_media.fetch(session.user_id, payload.attachment_id)
                if fetched is None:
                    fetched = self.chat_service.fetch_attachment(
                        attachment_id=payload.attachment_id,
                        requester_user_id=session.user_id,
                    )
                return make_response(
                    MessageType.ATTACHMENT_FETCH_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=fetched,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.MESSAGE_REACTION:
            try:
                assert isinstance(payload, MessageReactionRequestPayload)
                activity_changes = []
                updated = self.chat_service.toggle_reaction(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    message_id=payload.message_id,
                    emoji=payload.emoji,
                    activity_changes=activity_changes,
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_REACTION_UPDATED,
                    payload=updated,
                    correlation_id=f"push_reaction_{payload.message_id}_{session.user_id}",
                )
                self._push_notification_activity(activity_changes)
                return make_response(
                    MessageType.MESSAGE_REACTION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=updated,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.MESSAGE_PINS_REQUEST, MessageType.MESSAGE_PINS_CLEAR_REQUEST):
            try:
                if message_type == MessageType.MESSAGE_PINS_REQUEST:
                    assert isinstance(payload, MessagePinsRequestPayload)
                    result = self.chat_service.message_pins(actor_user_id=session.user_id, query=payload)
                    response_type = MessageType.MESSAGE_PINS_RESPONSE
                else:
                    assert isinstance(payload, MessagePinsClearRequestPayload)
                    result, events = self.chat_service.clear_message_pins(
                        actor_user_id=session.user_id, conversation_id=payload.conversation_id,
                        expected_token=payload.expected_token, expected_count=payload.expected_count,
                    )
                    for updated, own_only in events:
                        fanout = dict(
                            origin_session_id=session_id, actor_user_id=session.user_id,
                            message_type=MessageType.MESSAGE_PIN_UPDATED, payload=updated,
                            correlation_id=f"push_pin_clear_{updated.message_id}_{session.user_id}",
                        )
                        if own_only:
                            self._fanout_to_users(user_ids=[session.user_id], **fanout)
                        else:
                            self._fanout_to_conversation(conversation_id=payload.conversation_id, **fanout)
                    response_type = MessageType.MESSAGE_PINS_CLEAR_RESPONSE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.MESSAGE_PIN_NOTIFY_REQUEST:
            try:
                assert isinstance(payload, MessagePinNotifyRequestPayload)
                updated, event = self.chat_service.set_pin_notify(
                    conversation_id=payload.conversation_id, actor_user_id=session.user_id,
                    message_id=payload.message_id, notify_members=payload.notify_members,
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id, origin_session_id=session_id,
                    actor_user_id=session.user_id, message_type=MessageType.MESSAGE_PIN_UPDATED,
                    payload=updated, correlation_id=f"push_pin_{payload.message_id}_{session.user_id}",
                )
                if event is not None:
                    self._fanout_to_conversation(
                        conversation_id=payload.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                        payload=event, correlation_id=f"push_pin_service_{event.message_id}",
                    )
                return make_response(
                    MessageType.MESSAGE_PIN_UPDATED, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=updated,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.MESSAGE_PIN, MessageType.MESSAGE_PIN_SCOPED_REQUEST):
            try:
                assert isinstance(payload, MessagePinRequestPayload)
                updated = self.chat_service.set_pin(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    message_id=payload.message_id,
                    pinned=payload.pinned,
                    only_for_me=payload.only_for_me,
                )
                if payload.only_for_me:
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.MESSAGE_PIN_UPDATED, payload=updated,
                        correlation_id=f"push_pin_{payload.message_id}_{session.user_id}",
                    )
                else:
                    self._fanout_to_conversation(
                        conversation_id=payload.conversation_id,
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.MESSAGE_PIN_UPDATED,
                        payload=updated,
                        correlation_id=f"push_pin_{payload.message_id}_{session.user_id}",
                    )
                return make_response(
                    MessageType.MESSAGE_PIN_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=updated,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.MESSAGE_SEARCH_REQUEST:
            try:
                assert isinstance(payload, MessageSearchRequestPayload)
                results, next_offset, has_more = self.chat_service.search_messages(
                    user_id=session.user_id,
                    query=payload.query,
                    conversation_id=payload.conversation_id,
                    limit=payload.limit,
                    offset=payload.offset,
                    archived_only=payload.archived_only,
                )
                response_payload = (ArchivedMessageSearchResponsePayload if payload.archived_only
                                    else MessageSearchResponsePayload)
                return make_response(
                    MessageType.MESSAGE_SEARCH_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=response_payload(
                        results=results,
                        next_offset=next_offset,
                        has_more=has_more,
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.SHARED_MEDIA_PAGE_REQUEST:
            try:
                assert isinstance(payload, SharedMediaPageRequestPayload)
                entries, next_offset, has_more = self.chat_service.shared_media_page(
                    user_id=session.user_id,
                    conversation_id=payload.conversation_id,
                    kind=payload.kind,
                    offset=payload.offset,
                    limit=payload.limit,
                )
                return make_response(
                    MessageType.SHARED_MEDIA_PAGE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=SharedMediaPageResponsePayload(
                        conversation_id=payload.conversation_id,
                        kind=payload.kind,
                        entries=entries,
                        next_offset=next_offset,
                        has_more=has_more,
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.MESSAGE_EDIT, MessageType.MESSAGE_EDIT_FORMATTED):
            try:
                assert isinstance(payload, MessageEditRequestPayload)
                edited = self.chat_service.edit_message(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    message_id=payload.message_id,
                    new_text=payload.text,
                    formatting=payload.formatting,
                )
                self._fanout_message_mutation(
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_EDITED,
                    payload=edited,
                    correlation_id=f"push_edit_{payload.message_id}",
                )
                return make_response(
                    MessageType.MESSAGE_EDITED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=edited,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.MESSAGE_DELETE_BATCH_REQUEST:
            try:
                assert isinstance(payload, MessageDeleteBatchRequestPayload)
                deleted = self.chat_service.delete_messages(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    message_ids=payload.message_ids,
                    for_everyone=payload.for_everyone,
                    request_id=payload.request_id,
                )
                for identifier in deleted.deleted_message_ids:
                    event = MessageDeletedPayload(
                        deleted.conversation_id, identifier, session.user_id,
                    )
                    options = dict(
                        origin_session_id=session_id, actor_user_id=session.user_id,
                        message_type=MessageType.MESSAGE_DELETED, payload=event,
                        correlation_id=f"push_delete_{deleted.request_id}_{identifier}",
                    )
                    if deleted.for_everyone:
                        self._fanout_to_conversation(
                            conversation_id=deleted.conversation_id, **options,
                        )
                    else:
                        self._fanout_to_users(
                            user_ids=[session.user_id], include_hidden_deletions=True, **options,
                        )
                return make_response(
                    MessageType.MESSAGE_DELETE_BATCH_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=deleted,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.MESSAGE_DELETE:
            try:
                assert isinstance(payload, MessageDeleteRequestPayload)
                deleted = self.chat_service.delete_message(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    message_id=payload.message_id,
                )
                self._fanout_message_mutation(
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_DELETED,
                    payload=deleted,
                    correlation_id=f"push_delete_{payload.message_id}",
                )
                return make_response(
                    MessageType.MESSAGE_DELETED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=deleted,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.TYPING_PULSE:
            # M146: pure passthrough — validate the sender belongs to the
            # conversation, fill sender_user_id, then fan out to every
            # OTHER participant. No server-side state; clients decay the
            # animation locally after ~5s of no follow-up pulse.
            try:
                assert isinstance(payload, TypingPulsePayload)
                conv = self.state.conversations.get(payload.conversation_id)
                if conv is None:
                    raise ServiceError(ErrorCode.UNKNOWN_CONVERSATION)
                if session.user_id not in conv.participant_user_ids:
                    raise ServiceError(ErrorCode.CONVERSATION_ACCESS_DENIED)
                fanout = TypingPulsePayload(
                    conversation_id=payload.conversation_id,
                    is_typing=payload.is_typing,
                    sender_user_id=session.user_id,
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.TYPING_PULSE,
                    payload=fanout,
                    correlation_id=f"push_typing_{payload.conversation_id}_{session.user_id}",
                )
                # Acknowledge the sender with the same envelope so the
                # client knows the pulse landed; nothing to render on the
                # caller side.
                return make_response(
                    MessageType.TYPING_PULSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=fanout,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.PRIVATE_READ_TIME_REQUEST:
            try:
                assert isinstance(payload, MessageReadRequestPayload)
                peer, timestamp = self.chat_service.private_read_time(
                    payload.conversation_id, session.user_id, payload.message_id, int(self.clock() * 1000))
                visible = bool(peer) and self.presence_service.privacy.read_time_visible(peer, session.user_id)
                result = {"state": "unavailable", "read_at_ms": 0}
                if timestamp:
                    result = {"state": "available" if visible else "hidden", "read_at_ms": timestamp if visible else 0}
                return make_response(MessageType.PRIVATE_READ_TIME_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.MESSAGE_MENTIONS_READ_REQUEST:
            try:
                assert isinstance(payload, MessageMentionsReadRequestPayload)
                update, changed = self.chat_service.mark_message_mentions_read(
                    conversation_id=payload.conversation_id, reader_user_id=session.user_id,
                    message_ids=payload.message_ids, now_ms=int(self.clock() * 1000),
                )
                if changed:
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONVERSATION_MENTIONS_UPDATED, payload=update,
                        correlation_id=f"push_mentions_{time.time_ns()}",
                    )
                return make_response(
                    MessageType.MESSAGE_MENTIONS_READ_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=update,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.MESSAGE_MEDIA_READ:
            try:
                assert isinstance(payload, MessageMediaReadRequestPayload)
                update, recipients = self.chat_service.mark_message_media_read(
                    conversation_id=payload.conversation_id, message_id=payload.message_id,
                    attachment_id=payload.attachment_id, reader_user_id=session.user_id,
                    now_ms=int(self.clock() * 1000),
                )
                self._fanout_to_users(
                    user_ids=recipients, origin_session_id=session_id, actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_MEDIA_READ_UPDATE, payload=update,
                    correlation_id=f"push_media_read_{time.time_ns()}",
                )
                return make_response(
                    MessageType.MESSAGE_MEDIA_READ_UPDATE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=update,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                           actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.MESSAGE_READ:
            try:
                assert isinstance(payload, MessageReadRequestPayload)
                previous_preferences = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                update = self.chat_service.mark_read(
                    conversation_id=payload.conversation_id,
                    reader_user_id=session.user_id,
                    message_id=payload.message_id,
                    now_ms=int(self.clock() * 1000),
                )
                self._fanout_to_conversation(
                    conversation_id=payload.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.MESSAGE_READ_UPDATE,
                    payload=update,
                    correlation_id=f"push_read_{payload.conversation_id}_{session.user_id}",
                )
                preferences = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                if (preferences is not None and (previous_preferences is None
                        or preferences.version != previous_preferences.version)):
                    self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                        payload.conversation_id, preferences.archived, preferences.muted_until_ms,
                    ))
                return make_response(
                    MessageType.MESSAGE_READ_UPDATE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=update,
                    preferences_state=preferences,
                    unread_state=self.chat_service.conversation_unread_state(
                        payload.conversation_id, session.user_id,
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.INVITE_LINK_SOURCE_REQUEST,
                            MessageType.INVITE_LINK_PRIMARY_REQUEST,
                            MessageType.INVITE_LINK_CREATE_REQUEST, MessageType.INVITE_LINK_LIST_REQUEST,
                            MessageType.INVITE_LINK_REVOKE_REQUEST, MessageType.INVITE_LINK_REDEEM_REQUEST,
                            MessageType.JOIN_REQUEST_LIST_REQUEST, MessageType.JOIN_REQUEST_RESOLVE_REQUEST):
            actor = session.user_id
            descriptor = None
            try:
                if message_type == MessageType.INVITE_LINK_SOURCE_REQUEST:
                    assert isinstance(payload, InviteLinkSourceRequestPayload)
                    response_type = MessageType.INVITE_LINK_SOURCE_RESPONSE
                    result = self.chat_service.invite_link_source(
                        payload.conversation_id, actor, payload.invite_id, payload.token,
                    )
                elif message_type == MessageType.INVITE_LINK_PRIMARY_REQUEST:
                    assert isinstance(payload, InviteLinkPrimaryRequestPayload)
                    response_type = MessageType.INVITE_LINK_PRIMARY_RESPONSE
                    result = self.chat_service.ensure_primary_invite_link(payload.conversation_id, actor)
                elif message_type == MessageType.INVITE_LINK_CREATE_REQUEST:
                    assert isinstance(payload, InviteLinkCreateRequestPayload)
                    response_type = MessageType.INVITE_LINK_CREATE_RESPONSE
                    result = self.chat_service.create_invite_link(
                        payload.conversation_id, actor, payload.approval_required, payload.expires_at_ms,
                    )
                elif message_type == MessageType.INVITE_LINK_LIST_REQUEST:
                    assert isinstance(payload, JoinRequestListRequestPayload)
                    response_type = MessageType.INVITE_LINK_LIST_RESPONSE
                    result = self.chat_service.list_invite_links(payload.conversation_id, actor)
                elif message_type == MessageType.INVITE_LINK_REVOKE_REQUEST:
                    assert isinstance(payload, InviteLinkRevokePayload)
                    self.chat_service.revoke_invite_link(payload.conversation_id, actor, payload.invite_id)
                    response_type = MessageType.INVITE_LINK_REVOKE_RESPONSE
                    result = payload
                elif message_type == MessageType.INVITE_LINK_REDEEM_REQUEST:
                    assert isinstance(payload, InviteLinkRedeemRequestPayload)
                    limited = self._rate_check(
                        op=message_type.value, key=actor, correlation_id=correlation_id,
                        session_id=session_id, actor_user_id=actor,
                    )
                    if limited is not None:
                        return limited
                    result, joined = self.chat_service.redeem_invite_link(payload.token, actor)
                    response_type = MessageType.INVITE_LINK_REDEEM_RESPONSE
                    descriptor = result.conversation if joined else None
                elif message_type == MessageType.JOIN_REQUEST_LIST_REQUEST:
                    assert isinstance(payload, JoinRequestListRequestPayload)
                    response_type = MessageType.JOIN_REQUEST_LIST_RESPONSE
                    result = self.chat_service.list_join_requests(payload.conversation_id, actor)
                else:
                    assert isinstance(payload, JoinRequestResolvePayload)
                    descriptor = self.chat_service.resolve_join_request(
                        payload.conversation_id, actor, payload.user_id, payload.approved,
                    )
                    response_type = MessageType.JOIN_REQUEST_RESOLVE_RESPONSE
                    result = payload
                if descriptor is not None:
                    self._fanout_to_conversation(
                        conversation_id=descriptor.conversation_id, origin_session_id=session_id,
                        actor_user_id=actor, message_type=MessageType.CONVERSATION_UPDATED,
                        payload=descriptor, correlation_id=f"push_join_{descriptor.conversation_id}",
                    )
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=actor, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=actor, message=exc,
                )

        if message_type in (MessageType.CHANNEL_LOOKUP_REQUEST, MessageType.CHANNEL_JOIN_REQUEST,
                            MessageType.CHANNEL_USERNAME_UPDATE_REQUEST, MessageType.CHANNEL_TRANSFER_OWNER_REQUEST,
                            MessageType.CHANNEL_PROFILE_UPDATE_REQUEST):
            try:
                if message_type == MessageType.CHANNEL_LOOKUP_REQUEST:
                    assert isinstance(payload, ChannelLookupRequestPayload)
                    result = self.chat_service.lookup_public_channel(payload.username, session.user_id)
                    return make_response(
                        MessageType.CHANNEL_LOOKUP_RESPONSE, correlation_id=correlation_id,
                        session_id=session_id, actor_user_id=session.user_id, payload=result,
                    ).to_dict()
                if message_type == MessageType.CHANNEL_JOIN_REQUEST:
                    assert isinstance(payload, ChannelLookupRequestPayload)
                    descriptor, changed = self.chat_service.join_public_channel(payload.username, session.user_id)
                elif message_type == MessageType.CHANNEL_USERNAME_UPDATE_REQUEST:
                    assert isinstance(payload, ChannelUsernameUpdateRequestPayload)
                    descriptor = self.chat_service.set_public_channel_username(
                        payload.conversation_id, session.user_id, payload.username,
                    )
                    changed = True
                elif message_type == MessageType.CHANNEL_PROFILE_UPDATE_REQUEST:
                    assert isinstance(payload, ChannelProfileUpdateRequestPayload)
                    descriptor, changed = self.chat_service.update_channel_profile(
                        payload.conversation_id, session.user_id, payload.title, payload.description, payload.username,
                    )
                else:
                    assert isinstance(payload, ChannelTransferOwnerRequestPayload)
                    descriptor = self.chat_service.transfer_channel_owner(
                        payload.conversation_id, session.user_id, payload.target_user_id,
                    )
                    changed = True
                if changed:
                    self._fanout_to_conversation(
                        conversation_id=descriptor.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED,
                        payload=descriptor, correlation_id=f"push_channel_{descriptor.conversation_id}",
                    )
                return make_response(
                    MessageType.CONVERSATION_UPDATED, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=descriptor,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.GROUP_PROFILE_UPDATE_REQUEST:
            try:
                descriptor, changed = self.chat_service.update_group_profile(payload.conversation_id, session.user_id,
                                                                            payload.title, payload.description, payload.version)
                if changed:
                    self._fanout_to_conversation(
                        conversation_id=descriptor.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED, payload=descriptor,
                        correlation_id=f"push_group_profile_{descriptor.conversation_id}",
                    )
                return make_response(MessageType.CONVERSATION_UPDATED, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=descriptor).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ConversationHistoryUpdateRequestPayload)
                updated = self.chat_service.update_conversation_history(
                    payload.conversation_id, session.user_id, payload.remove_conversation, payload.for_everyone,
                )
                result = None
                for owner, update in updated:
                    if update.conversation is not None:
                        self._apply_conversation_preferences(owner, update.conversation)
                    if owner == session.user_id:
                        result = update
                    self._fanout_to_users(
                        user_ids=[owner], origin_session_id=session_id, actor_user_id=owner,
                        message_type=MessageType.CONVERSATION_HISTORY_UPDATED, payload=update,
                        correlation_id=f"push_history_{update.conversation_id}",
                    )
                assert result is not None
                return make_response(
                    MessageType.CONVERSATION_HISTORY_UPDATED, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.AUTO_DELETE_REQUEST:
            try:
                assert isinstance(payload, AutoDeleteRequestPayload)
                if not isinstance(payload.conversation_id, str):
                    raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
                if payload.conversation_ids is not None:
                    if payload.conversation_id or payload.seconds is not None:
                        raise ServiceError(ErrorCode.INVALID_CONVERSATION_KIND)
                    seconds, updates = self.chat_service.apply_default_auto_delete(session.user_id, payload.conversation_ids)
                elif payload.conversation_id:
                    seconds, updated = self.chat_service.update_auto_delete(
                        payload.conversation_id, session.user_id, payload.seconds)
                    updates = [updated] if updated is not None else []
                else:
                    seconds = self.chat_service.update_default_auto_delete(session.user_id, payload.seconds)
                    updates = []
                for updated in updates:
                    self._fanout_to_conversation(
                        conversation_id=updated.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED,
                        payload=updated, correlation_id=f"push_auto_delete_{updated.conversation_id}",
                    )
                return make_response(
                    MessageType.AUTO_DELETE_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=AutoDeleteResponsePayload(payload.conversation_id, seconds),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.GROUP_MEMBER_TAGS_REQUEST:
            try:
                result, updated = self.chat_service.group_member_tags(session.user_id, payload)
                if updated is not None:
                    self._fanout_to_conversation(
                        conversation_id=updated.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED,
                        payload=replace(updated, messages=[], read_markers={}, changes=[]),
                        correlation_id=f"push_group_tags_{updated.conversation_id}",
                    )
                return make_response(MessageType.GROUP_MEMBER_TAGS_RESPONSE, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.GROUP_POLICY_REQUEST:
            try:
                assert isinstance(payload, GroupPolicyRequestPayload)
                policy, updated = self.chat_service.group_policy(payload.conversation_id, session.user_id,
                                                                  payload.allowed, payload.slowmode_seconds, payload.revision)
                if updated is not None:
                    self._fanout_to_conversation(
                        conversation_id=updated.conversation_id, origin_session_id=session_id,
                        actor_user_id=session.user_id, message_type=MessageType.CONVERSATION_UPDATED,
                        payload=updated, correlation_id=f"push_group_policy_{updated.conversation_id}_{policy.revision}",
                    )
                return make_response(
                    MessageType.GROUP_POLICY_RESPONSE, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=policy,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.CHANNEL_DELETE_REQUEST:
            try:
                assert isinstance(payload, ChannelDeleteRequestPayload)
                recipients, update = self.chat_service.delete_channel(payload.conversation_id, session.user_id,
                                                                      payload.confirmed)
                self._fanout_to_users(
                    user_ids=recipients, origin_session_id=session_id, actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_HISTORY_UPDATED, payload=update,
                    correlation_id=f"push_channel_delete_{update.conversation_id}",
                )
                return make_response(
                    MessageType.CONVERSATION_HISTORY_UPDATED, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=update,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.SAVED_MESSAGES_GROUPS_REQUEST,
                            MessageType.SAVED_MESSAGES_GROUP_HISTORY_REQUEST):
            try:
                if message_type == MessageType.SAVED_MESSAGES_GROUPS_REQUEST:
                    assert isinstance(payload, SavedMessageGroupsRequestPayload)
                    result = self.chat_service.list_saved_message_groups(session.user_id, payload.before, payload.limit)
                    response_type = MessageType.SAVED_MESSAGES_GROUPS_RESPONSE
                else:
                    assert isinstance(payload, SavedMessageGroupHistoryRequestPayload)
                    result = self.chat_service.saved_message_group_history(
                        session.user_id, payload.group_id, payload.before_message_id, payload.limit,
                    )
                    response_type = MessageType.SAVED_MESSAGES_GROUP_HISTORY_RESPONSE
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type == MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST:
            try:
                assert isinstance(payload, SavedMessagesHistoryUpdateRequestPayload)
                updated = self.chat_service.clear_saved_messages(
                    payload.conversation_id, session.user_id, payload.remove_conversation,
                )
                if updated.conversation is not None:
                    self._apply_conversation_preferences(session.user_id, updated.conversation)
                self._fanout_to_users(
                    user_ids=[session.user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                    message_type=MessageType.SAVED_MESSAGES_HISTORY_UPDATED, payload=updated,
                    correlation_id=f"push_saved_history_{updated.conversation_id}",
                )
                return make_response(
                    MessageType.SAVED_MESSAGES_HISTORY_UPDATED, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=updated,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.LANGUAGES_GET_REQUEST, MessageType.LANGUAGE_PACK_GET_REQUEST,
                            MessageType.LANGUAGE_PACK_DIFFERENCE_REQUEST):
            try:
                if message_type == MessageType.LANGUAGE_PACK_DIFFERENCE_REQUEST:
                    assert isinstance(payload, LanguagePackDifferenceRequestPayload)
                    resource = self.language_packs.difference(payload.language_code, payload.from_version)
                    response_type = MessageType.LANGUAGE_PACK_DIFFERENCE
                elif message_type == MessageType.LANGUAGE_PACK_GET_REQUEST:
                    assert isinstance(payload, LanguagePackRequestPayload)
                    resource = self.language_packs.get(payload.language_code)
                    response_type = MessageType.LANGUAGE_PACK
                else:
                    resource = self.language_packs.languages()
                    response_type = MessageType.LANGUAGES
                return make_response(
                    response_type, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=resource,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.SESSION_CALL_SETTINGS_GET_REQUEST,
                            MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST):
            try:
                if message_type == MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST:
                    assert isinstance(payload, SessionCallSettingsPayload)
                    settings = self.session_call_settings_service.update(
                        session_id, session.user_id, payload.calls_disabled,
                    )
                else:
                    settings = self.session_call_settings_service.get(session_id, session.user_id)
                return make_response(
                    MessageType.SESSION_CALL_SETTINGS, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=settings,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.SESSION_INFO_REQUEST:
            try:
                identity = self.auth_service.session_info(session_id)
                return make_response(
                    MessageType.SESSION_INFO_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id,
                    payload=SessionInfoResponsePayload(**identity),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.SESSION_END_REQUEST:
            try:
                self.auth_service.end_session(session_id)
                self.connection_registry.unregister(session_id)
                return make_response(
                    MessageType.SESSION_END_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload={"ok": True},
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (MessageType.CONVERSATION_OPEN_DIRECT_REQUEST, MessageType.SUPPORT_CHAT_REQUEST):
            try:
                if message_type == MessageType.SUPPORT_CHAT_REQUEST:
                    target = self.support_user_id
                    if not target or target == session.user_id or target not in self.state.users:
                        raise ServiceError(ErrorCode.SUPPORT_UNAVAILABLE)
                else:
                    assert isinstance(payload, ConversationOpenDirectRequestPayload)
                    target = payload.target_user_id
                descriptor, updates = self.chat_service.open_direct(session.user_id, target)
                self._apply_conversation_preferences(session.user_id, descriptor)
                for user_id, update in updates:
                    self._apply_conversation_preferences(user_id, update)
                    self._fanout_to_users(
                        user_ids=[user_id],
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.CONVERSATION_UPDATED,
                        payload=update,
                        correlation_id=f"push_direct_{descriptor.conversation_id}",
                    )
                return make_response(
                    MessageType.CONVERSATION_UPDATED, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=descriptor,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.CONVERSATION_CREATE, MessageType.CONVERSATION_CREATE_WITH_AVATAR):
            try:
                assert isinstance(payload, ConversationCreateRequestPayload)
                descriptor = self.chat_service.create_conversation(
                    creator_user_id=session.user_id,
                    other_user_ids=payload.participant_user_ids,
                    title=payload.title,
                    peer_kind=payload.peer_kind,
                    channel_username=payload.channel_username,
                    channel_description=payload.channel_description,
                    auto_delete_seconds=payload.auto_delete_seconds,
                    avatar_content_b64=payload.avatar_content_b64,
                )
                self._fanout_to_conversation(
                    conversation_id=descriptor.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_UPDATED,
                    payload=descriptor,
                    correlation_id=f"push_create_{descriptor.conversation_id}",
                )
                return make_response(
                    MessageType.CONVERSATION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=descriptor,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONVERSATION_ADD_PARTICIPANT:
            try:
                assert isinstance(payload, ConversationParticipantRequestPayload)
                descriptor = self.chat_service.add_participant(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    new_user_id=payload.user_id,
                )
                self._fanout_to_conversation(
                    conversation_id=descriptor.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_UPDATED,
                    payload=descriptor,
                    correlation_id=f"push_add_{descriptor.conversation_id}_{payload.user_id}",
                )
                return make_response(
                    MessageType.CONVERSATION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=descriptor,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONVERSATION_REMOVE_PARTICIPANT:
            try:
                assert isinstance(payload, ConversationParticipantRequestPayload)
                descriptor = self.chat_service.remove_participant(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    target_user_id=payload.user_id,
                )
                self._fanout_to_users(
                    user_ids=descriptor.participant_user_ids,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_UPDATED,
                    payload=descriptor,
                    correlation_id=f"push_remove_{descriptor.conversation_id}_{payload.user_id}",
                )
                self._notify_conversation_access_revoked(descriptor.conversation_id, payload.user_id, session_id, session.user_id)
                response = descriptor if session.user_id in descriptor.participant_user_ids else self._removed_conversation_ack(descriptor.conversation_id)
                return make_response(
                    MessageType.CONVERSATION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=response,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONVERSATION_LEAVE_REQUEST:
            try:
                assert isinstance(payload, ConversationLeaveRequestPayload)
                descriptor = self.chat_service.leave_conversation(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    confirmed=payload.confirmed,
                )
                self._fanout_to_users(
                    user_ids=descriptor.participant_user_ids,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_UPDATED,
                    payload=descriptor,
                    correlation_id=f"push_leave_{descriptor.conversation_id}_{session.user_id}",
                )
                self._notify_conversation_access_revoked(descriptor.conversation_id, session.user_id, session_id, session.user_id)
                return make_response(
                    MessageType.CONVERSATION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=self._removed_conversation_ack(descriptor.conversation_id),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.REPORT_CONVERSATION_REQUEST, MessageType.REPORT_MESSAGES_REQUEST):
            try:
                assert isinstance(payload, ReportConversationRequestPayload)
                if message_type == MessageType.REPORT_MESSAGES_REQUEST and payload.message_ids is None:
                    raise ServiceError(ErrorCode.INVALID_REPORT_PAYLOAD)
                self.chat_service.report_conversation(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    reason=payload.reason,
                    comment=payload.comment,
                    message_ids=payload.message_ids,
                )
                return make_response(
                    MessageType.REPORT_CONVERSATION_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=ReportConversationResponsePayload(
                        conversation_id=payload.conversation_id,
                        reason=payload.reason.strip(),
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONVERSATION_ROLE_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ConversationRoleUpdateRequestPayload)
                descriptor = self.chat_service.set_role(
                    conversation_id=payload.conversation_id,
                    actor_user_id=session.user_id,
                    target_user_id=payload.target_user_id,
                    role=payload.role,
                )
                self._fanout_to_conversation(
                    conversation_id=descriptor.conversation_id,
                    origin_session_id=session_id,
                    actor_user_id=session.user_id,
                    message_type=MessageType.CONVERSATION_UPDATED,
                    payload=descriptor,
                    correlation_id=f"push_role_{descriptor.conversation_id}_{payload.target_user_id}",
                )
                return make_response(
                    MessageType.CONVERSATION_UPDATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=descriptor,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_INVITE:
            try:
                assert isinstance(payload, RemoteInviteRequestPayload)
                if payload.requester_device_id != session.device_id:
                    raise ServiceError(ErrorCode.REQUESTER_DEVICE_SESSION_MISMATCH)
                remote_result = self.remote_session_service.create_invite(
                    requester_user_id=session.user_id,
                    requester_device_id=session.device_id,
                    target_device_id=payload.target_device_id,
                )
                return make_response(
                    MessageType.REMOTE_SESSION_STATE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_APPROVE:
            try:
                assert isinstance(payload, RemoteApproveRequestPayload)
                remote_result = self.remote_session_service.approve(
                    payload.remote_session_id,
                    session.user_id,
                )
                return make_response(
                    MessageType.REMOTE_RELAY_ASSIGNMENT,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_REJECT:
            try:
                assert isinstance(payload, RemoteSessionActionRequestPayload)
                remote_result = self.remote_session_service.reject(
                    payload.remote_session_id,
                    session.user_id,
                )
                return make_response(
                    MessageType.REMOTE_SESSION_STATE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_CANCEL:
            try:
                assert isinstance(payload, RemoteSessionActionRequestPayload)
                remote_result = self.remote_session_service.cancel(
                    payload.remote_session_id,
                    session.user_id,
                )
                return make_response(
                    MessageType.REMOTE_SESSION_TERMINATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_TERMINATE:
            try:
                assert isinstance(payload, RemoteSessionActionRequestPayload)
                remote_result = self.remote_session_service.terminate(
                    payload.remote_session_id,
                    session.user_id,
                )
                return make_response(
                    MessageType.REMOTE_SESSION_TERMINATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_DISCONNECT:
            try:
                assert isinstance(payload, RemoteDisconnectRequestPayload)
                remote_result = self.remote_session_service.disconnect(
                    payload.remote_session_id,
                    session.user_id,
                    payload.reason,
                )
                return make_response(
                    MessageType.REMOTE_SESSION_TERMINATED,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.REMOTE_RENDEZVOUS_REQUEST:
            try:
                assert isinstance(payload, RemoteSessionActionRequestPayload)
                remote_result = self.remote_session_service.request_rendezvous(
                    payload.remote_session_id,
                    session.user_id,
                )
                return make_response(
                    MessageType.REMOTE_RENDEZVOUS_INFO,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=remote_result,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.HEARTBEAT_PING:
            assert isinstance(payload, HeartbeatPingRequestPayload)
            self.presence_service.touch(session_id)
            return make_response(
                MessageType.HEARTBEAT_ACK,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=HeartbeatAckPayload(
                    session_id=session_id,
                    server_timestamp_ms=self.presence_service.now_ms(),
                    client_timestamp_ms=payload.client_timestamp_ms,
                ),
            ).to_dict()

        if message_type == MessageType.PRESENCE_QUERY_REQUEST:
            limited = self._rate_check(
                op="presence_query_request", key=session_id,
                correlation_id=correlation_id,
                session_id=session_id, actor_user_id=session.user_id,
            )
            if limited is not None:
                return limited
            assert isinstance(payload, PresenceQueryRequestPayload)
            users = self.presence_service.query_users(payload.user_ids, session.user_id)
            return make_response(
                MessageType.PRESENCE_QUERY_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=PresenceQueryResponsePayload(
                    users=users,
                    server_timestamp_ms=self.presence_service.now_ms(),
                ),
            ).to_dict()

        if message_type == MessageType.REMOTE_INPUT_EVENT:
            try:
                assert isinstance(payload, RemoteInputEventRequestPayload)
                ack = self.input_service.inject(
                    remote_session_id=payload.remote_session_id,
                    actor_user_id=session.user_id,
                    kind=payload.kind,
                    data=payload.data,
                )
                return make_response(
                    MessageType.REMOTE_INPUT_ACK,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=RemoteInputAckPayload(
                        remote_session_id=ack["remote_session_id"],
                        sequence=ack["sequence"],
                        kind=ack["kind"],
                    ),
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.MESSAGE_PRIVACY_GET_REQUEST, MessageType.MESSAGE_PRIVACY_UPDATE_REQUEST):
            actor = session.user_id
            try:
                if message_type == MessageType.MESSAGE_PRIVACY_UPDATE_REQUEST:
                    result, changed = self.chat_service.update_message_privacy(actor, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[actor], origin_session_id=session_id,
                            actor_user_id=actor, message_type=MessageType.MESSAGE_PRIVACY_CHANGED,
                            payload=result, correlation_id="push_message_privacy")
                else:
                    result = self.chat_service.message_privacy.get(actor)
                return make_response(MessageType.MESSAGE_PRIVACY_RESPONSE, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=actor, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=actor, message=exc)

        if message_type in (MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST,
                            MessageType.PROFILE_BIO_PRIVACY_GET_REQUEST, MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST):
            actor = session.user_id
            photo = message_type in (MessageType.PROFILE_PHOTO_PRIVACY_GET_REQUEST, MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST)
            privacy = self.chat_service.profile_photo_privacy if photo else self.chat_service.profile_bio_privacy
            save = self.chat_service.update_profile_photo_privacy if photo else privacy.update
            viewers = self._profile_photo_viewers if photo else self._profile_bio_viewers
            notify = self._notify_profile_photo_change if photo else self._notify_profile_bio_change
            response_type = MessageType.PROFILE_PHOTO_PRIVACY_RESPONSE if photo else MessageType.PROFILE_BIO_PRIVACY_RESPONSE
            push_type = MessageType.PROFILE_PHOTO_PRIVACY_CHANGED if photo else MessageType.PROFILE_BIO_PRIVACY_CHANGED
            try:
                if message_type in (MessageType.PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST, MessageType.PROFILE_BIO_PRIVACY_UPDATE_REQUEST):
                    previous = viewers(actor)
                    result, changed = save(actor, payload)
                    if changed:
                        self._fanout_to_users(user_ids=[actor], origin_session_id=session_id,
                            actor_user_id=actor, message_type=push_type,
                            payload=result, correlation_id="push_" + push_type.value)
                        notify(actor, previous | viewers(actor))
                else:
                    result = privacy.get(actor)
                return make_response(response_type, correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=actor, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=actor, message=exc)

        if message_type in (MessageType.CALL_PRIVACY_GET_REQUEST, MessageType.CALL_PRIVACY_UPDATE_REQUEST,
                            MessageType.FORWARD_PRIVACY_GET_REQUEST, MessageType.FORWARD_PRIVACY_UPDATE_REQUEST):
            actor = session.user_id
            calls = message_type in (MessageType.CALL_PRIVACY_GET_REQUEST, MessageType.CALL_PRIVACY_UPDATE_REQUEST)
            privacy = self.call_session_service.privacy if calls else self.chat_service.forward_privacy
            response_type = MessageType.CALL_PRIVACY_RESPONSE if calls else MessageType.FORWARD_PRIVACY_RESPONSE
            push_type = MessageType.CALL_PRIVACY_CHANGED if calls else MessageType.FORWARD_PRIVACY_CHANGED
            try:
                if message_type in (MessageType.CALL_PRIVACY_UPDATE_REQUEST, MessageType.FORWARD_PRIVACY_UPDATE_REQUEST):
                    with self.call_session_service.signaling_lock if calls else nullcontext():
                        result, changed = privacy.update(actor, payload)
                        if changed:
                            self._fanout_to_users(user_ids=[actor], origin_session_id=session_id,
                                actor_user_id=actor, message_type=push_type,
                                payload=result, correlation_id="push_" + push_type.value)
                else:
                    result = privacy.get(actor)
                return make_response(response_type, correlation_id=correlation_id,
                                     session_id=session_id, actor_user_id=actor, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=actor, message=exc)

        if message_type in (MessageType.CALL_HISTORY_LIST_REQUEST, MessageType.CALL_HISTORY_DELETE_REQUEST):
            try:
                with self.call_session_service.signaling_lock:
                    if message_type == MessageType.CALL_HISTORY_LIST_REQUEST:
                        assert isinstance(payload, CallHistoryListRequestPayload)
                        result = self.call_session_service.list_history(session.user_id, payload.before, payload.limit)
                        return make_response(
                            MessageType.CALL_HISTORY_RESPONSE, correlation_id=correlation_id,
                            session_id=session_id, actor_user_id=session.user_id, payload=result,
                        ).to_dict()
                    assert isinstance(payload, CallHistoryDeleteRequestPayload)
                    self.call_session_service._validate_request_id(payload.request_id)
                    if payload.request_id and payload.call_ids is None:
                        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Choose a batch for this request id.")
                    if payload.call_ids is not None:
                        if (not isinstance(payload.call_id, str) or payload.call_id
                                or type(payload.delete_all) is not bool or payload.delete_all):
                            raise ServiceError(ErrorCode.INVALID_REGISTRATION_PAYLOAD, "Choose which calls to delete.")
                        changes = self.call_session_service.delete_history_batch(
                            session.user_id, payload.call_ids, payload.for_everyone,
                            **({"request_id": payload.request_id} if payload.request_id else {}),
                        )
                    else:
                        changes = self.call_session_service.delete_history(
                            session.user_id, payload.call_id, payload.delete_all, payload.for_everyone,
                        )
                    for user_id, removed in changes.items():
                        if removed:
                            self._fanout_to_users(
                                user_ids=[user_id], origin_session_id=session_id, actor_user_id=session.user_id,
                                message_type=MessageType.CALL_HISTORY_CHANGED, payload=CallHistoryChangedPayload(removed),
                                correlation_id=f"push_call_history_{correlation_id}",
                            )
                    return make_response(
                        MessageType.CALL_HISTORY_CHANGED, correlation_id=correlation_id, session_id=session_id,
                        actor_user_id=session.user_id,
                        payload=CallHistoryChangedPayload(changes[session.user_id], request_id=payload.request_id),
                    ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )

        if message_type in (
            MessageType.CONFERENCE_INVITATIONS_REQUEST,
            MessageType.CONFERENCE_INVITATION_GET_REQUEST,
            MessageType.CONFERENCE_INVITATION_ACCEPT_REQUEST,
            MessageType.CONFERENCE_INVITATION_DECLINE_REQUEST,
        ):
            try:
                assert isinstance(payload, ConferenceRequestPayload)
                with self.state.calls_lock:
                    invitations = self.conference_service.invitations
                    try:
                        response_type = MessageType.CONFERENCE_INVITATION
                        if message_type == MessageType.CONFERENCE_INVITATIONS_REQUEST:
                            result = {"invitations": invitations.pending(session.user_id, session_id)}
                            response_type = MessageType.CONFERENCE_INVITATIONS
                        elif message_type == MessageType.CONFERENCE_INVITATION_ACCEPT_REQUEST:
                            result = invitations.accept(session.user_id, session_id, payload.invitation_id)
                            result = self.conference_service.state_for_session(result, session.user_id, session_id)
                            response_type = MessageType.CONFERENCE_STATE
                            self._fanout_to_users(
                                user_ids=[result["owner_user_id"], *result["invited_user_ids"]],
                                origin_session_id=session_id, actor_user_id=session.user_id,
                                message_type=MessageType.CONFERENCE_STATE, payload=result,
                                correlation_id=f"push_conference_{correlation_id}",
                            )
                        elif message_type == MessageType.CONFERENCE_INVITATION_DECLINE_REQUEST:
                            result = invitations.decline(
                                session.user_id, session_id, payload.invitation_id, payload.reason,
                            )
                        else:
                            result = invitations.get(session.user_id, session_id, payload.invitation_id)
                    finally:
                        self._notify_conference_invitations()
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.CONVERSATION_CALLS_REQUEST, MessageType.CONVERSATION_CALL_REQUEST):
            try:
                with self.state.calls_lock, self.chat_service.conversation_membership_guard():
                    if message_type == MessageType.CONVERSATION_CALLS_REQUEST:
                        assert isinstance(payload, ConversationCallsRequestPayload)
                        result = self.conversation_calls_service.list(session.user_id, payload.before)
                        response_type = MessageType.CONVERSATION_CALLS_RESPONSE
                    else:
                        assert isinstance(payload, ConversationCallRequestPayload)
                        result = self.conversation_calls_service.operate(session.user_id, session_id, payload)
                        response_type = MessageType.CONVERSATION_CALL_STATE
                        if payload.operation != "get" and result["call"] is not None:
                            state = {key: value for key, value in result["call"].items()
                                     if key not in {"link_token", "member_here", "membership_known"}}
                            conversation = self.state.conversations.get(payload.conversation_id)
                            self._fanout_to_users(
                                user_ids=list(conversation.participant_user_ids) if conversation else [],
                                origin_session_id=session_id, actor_user_id=session.user_id,
                                message_type=MessageType.CONFERENCE_STATE, payload=state,
                                correlation_id=f"push_conversation_call_{correlation_id}",
                            )
                return make_response(response_type, correlation_id=correlation_id, session_id=session_id,
                                     actor_user_id=session.user_id, payload=result).to_dict()
            except ServiceError as exc:
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=exc)

        if message_type in (
            MessageType.CONFERENCE_CREATE_REQUEST,
            MessageType.CONFERENCE_JOIN_REQUEST,
            MessageType.CONFERENCE_GET_REQUEST,
            MessageType.CONFERENCE_MEMBERSHIP_REQUEST,
            MessageType.CONFERENCE_MEDIA_STATE_REQUEST,
            MessageType.CONFERENCE_PREVIEW_REQUEST,
            MessageType.CONFERENCE_LEAVE_REQUEST,
            MessageType.CONFERENCE_END_REQUEST,
            MessageType.CONFERENCE_REVOKE_LINK_REQUEST,
            MessageType.CONFERENCE_ROTATE_LINK_REQUEST,
            MessageType.CONFERENCE_RENDEZVOUS_REQUEST,
        ):
            try:
                assert isinstance(payload, ConferenceRequestPayload)
                service = self.conference_service
                with self.state.calls_lock, service.conversation_access(payload.conference_id):
                    previous_users = set()
                    room = self.state.conference_rooms.get(payload.conference_id) if isinstance(payload.conference_id, str) else None
                    if room is not None:
                        previous_users.update(room.members)
                    if message_type == MessageType.CONFERENCE_MEMBERSHIP_REQUEST:
                        result = service.membership(session.user_id, session_id, payload.conference_id)
                    elif message_type == MessageType.CONFERENCE_CREATE_REQUEST:
                        result = service.create(
                            session.user_id, session_id, payload.title, payload.invited_user_ids,
                            join_creator=payload.join_creator, video_user_ids=payload.video_user_ids,
                        )
                    elif message_type == MessageType.CONFERENCE_JOIN_REQUEST:
                        result = service.join(
                            session.user_id, session_id, payload.conference_id, payload.link_token,
                        )
                    elif message_type == MessageType.CONFERENCE_GET_REQUEST:
                        result = service.get(session.user_id, payload.conference_id, session_id=session_id)
                    elif message_type == MessageType.CONFERENCE_MEDIA_STATE_REQUEST:
                        result = service.update_media_state(
                            session.user_id, session_id, payload.conference_id,
                            payload.media_sequence, payload.muted, payload.camera_enabled,
                        )
                    elif message_type == MessageType.CONFERENCE_PREVIEW_REQUEST:
                        result = service.preview(session.user_id, payload.conference_id, payload.link_token)
                    elif message_type == MessageType.CONFERENCE_RENDEZVOUS_REQUEST:
                        result = service.rendezvous(
                            session.user_id, session_id, payload.conference_id,
                            restart_media=payload.restart_media,
                        )
                    elif message_type == MessageType.CONFERENCE_LEAVE_REQUEST:
                        result = service.leave(session.user_id, session_id, payload.conference_id)
                    else:
                        result = service.control(
                            session.user_id, payload.conference_id, payload.revision,
                            end=message_type == MessageType.CONFERENCE_END_REQUEST,
                            rotate_link=message_type == MessageType.CONFERENCE_ROTATE_LINK_REQUEST,
                        )
                    if message_type not in (MessageType.CONFERENCE_PREVIEW_REQUEST,
                                             MessageType.CONFERENCE_RENDEZVOUS_REQUEST,
                                             MessageType.CONFERENCE_MEMBERSHIP_REQUEST):
                        result = service.state_for_session(result, session.user_id, session_id)
                    notify = message_type not in (
                        MessageType.CONFERENCE_GET_REQUEST, MessageType.CONFERENCE_PREVIEW_REQUEST,
                        MessageType.CONFERENCE_MEMBERSHIP_REQUEST,
                    ) and (
                        message_type != MessageType.CONFERENCE_RENDEZVOUS_REQUEST or payload.restart_media
                    )
                    if notify:
                        # The invitation secret is returned only to its creator,
                        # never broadcast to invitees or other logged-in devices.
                        public_state = (
                            service.get(session.user_id, payload.conference_id)
                            if message_type == MessageType.CONFERENCE_RENDEZVOUS_REQUEST
                            else {key: value for key, value in result.items() if key != "link_token"}
                        )
                        users = previous_users | set(public_state["invited_user_ids"])
                        users.add(public_state["owner_user_id"])
                        users.update(member["user_id"] for member in public_state["participants"])
                        if public_state.get("conversation_id"):
                            conversation = self.state.conversations.get(public_state["conversation_id"])
                            users = set(conversation.participant_user_ids) if conversation else set()
                            public_state = {key: value for key, value in public_state.items()
                                            if key not in {"member_here", "membership_known"}}
                        self._fanout_to_users(
                            user_ids=sorted(users), origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.CONFERENCE_STATE,
                            payload=public_state,
                            correlation_id=f"push_conference_{correlation_id}",
                        )
                    self._notify_conference_invitations()
                response_type = MessageType.CONFERENCE_STATE
                if message_type == MessageType.CONFERENCE_MEMBERSHIP_REQUEST:
                    response_type = MessageType.CONFERENCE_MEMBERSHIP
                elif message_type == MessageType.CONFERENCE_RENDEZVOUS_REQUEST:
                    response_type = MessageType.CONFERENCE_RENDEZVOUS_INFO
                elif message_type == MessageType.CONFERENCE_PREVIEW_REQUEST:
                    response_type = MessageType.CONFERENCE_PREVIEW
                return make_response(
                    response_type,
                    correlation_id=correlation_id,
                    session_id=session_id, actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (MessageType.CALL_PENDING_REQUEST, MessageType.CALL_REQUEST_GET_REQUEST):
            try:
                with self.state.calls_lock:
                    self.expire_ringing_calls()
                    if message_type == MessageType.CALL_PENDING_REQUEST:
                        result = self.call_session_service.pending(session.user_id, session.device_id, session_id=session_id)
                        response_type = MessageType.CALL_PENDING
                    else:
                        assert isinstance(payload, CallRequestGetPayload)
                        result = self.call_session_service.get_request(
                            payload.request_id, session.user_id, session.device_id, session_id=session_id,
                        )
                        response_type = MessageType.CALL_STATE
                return make_response(
                    response_type, correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, payload=result,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type == MessageType.CALL_INVITE_REQUEST:
            try:
                assert isinstance(payload, CallInviteRequestPayload)
                with self.call_session_service.signaling_lock:
                    state_payload = self.call_session_service.create_invite(
                        caller_user_id=session.user_id,
                        caller_device_id=session.device_id,
                        callee_user_id=payload.callee_user_id,
                        callee_device_id=payload.callee_device_id,
                        kind=payload.kind,
                        caller_session_id=session_id,
                        lease_supported=payload.lease_supported,
                        request_id=payload.request_id,
                    )
                    if state_payload.detail != "request_replayed":
                        self._notify_call_state(state_payload, session_id, session.user_id)
                return make_response(
                    MessageType.CALL_STATE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=state_payload,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (
            MessageType.CALL_ACCEPT_REQUEST,
            MessageType.CALL_DECLINE_REQUEST,
            MessageType.CALL_END_REQUEST,
            MessageType.CALL_HEARTBEAT_REQUEST,
            MessageType.CALL_GET_REQUEST,
        ):
            try:
                assert isinstance(payload, CallActionRequestPayload)
                with self.call_session_service.signaling_lock:
                    self.expire_ringing_calls()
                    operation = {
                        MessageType.CALL_ACCEPT_REQUEST: self.call_session_service.accept,
                        MessageType.CALL_DECLINE_REQUEST: self.call_session_service.decline,
                        MessageType.CALL_END_REQUEST: self.call_session_service.end,
                        MessageType.CALL_HEARTBEAT_REQUEST: self.call_session_service.heartbeat,
                        MessageType.CALL_GET_REQUEST: self.call_session_service.get,
                    }[message_type]
                    options = {"session_id": session_id}
                    if message_type == MessageType.CALL_DECLINE_REQUEST:
                        options["reason"] = payload.reason
                    elif message_type == MessageType.CALL_ACCEPT_REQUEST:
                        options["lease_supported"] = payload.lease_supported
                    state_payload = operation(payload.call_id, session.user_id, session.device_id, **options)
                    if message_type not in (MessageType.CALL_HEARTBEAT_REQUEST, MessageType.CALL_GET_REQUEST):
                        self._notify_call_state(state_payload, session_id, session.user_id)
                return make_response(
                    MessageType.CALL_STATE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=state_payload,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CALL_RENDEZVOUS_REQUEST:
            try:
                assert isinstance(payload, CallActionRequestPayload)
                with self.call_session_service.signaling_lock:
                    rv_payload = self.call_session_service.rendezvous(
                        payload.call_id, session.user_id, session.device_id, session_id=session_id,
                    )
                return make_response(
                    MessageType.CALL_RENDEZVOUS_INFO,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=rv_payload,
                ).to_dict()
            except ValueError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.PUSH_TOKEN_REGISTER:
            try:
                assert isinstance(payload, PushTokenRegisterRequestPayload)
                self.push_token_service.register(
                    user_id=session.user_id,
                    device_id=session.device_id,
                    platform=payload.platform,
                    token=payload.token,
                )
                return make_response(
                    MessageType.PUSH_TOKEN_ACK,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=PushTokenAckPayload(
                        platform=payload.platform,
                        token=payload.token,
                        registered=True,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.PUSH_TOKEN_UNREGISTER:
            assert isinstance(payload, PushTokenUnregisterRequestPayload)
            self.push_token_service.unregister(
                user_id=session.user_id,
                device_id=session.device_id,
                platform=payload.platform,
                token=payload.token,
            )
            return make_response(
                MessageType.PUSH_TOKEN_ACK,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=PushTokenAckPayload(
                    platform=payload.platform,
                    token=payload.token,
                    registered=False,
                ),
            ).to_dict()

        if message_type == MessageType.PUSH_TOKEN_LIST_REQUEST:
            tokens = [
                PushTokenDescriptor(
                    user_id=r.user_id,
                    device_id=r.device_id,
                    platform=r.platform,
                    token=r.token,
                    registered_at_ms=r.registered_at_ms,
                )
                for r in self.push_token_service.tokens_for_user(session.user_id)
            ]
            return make_response(
                MessageType.PUSH_TOKEN_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=PushTokenListResponsePayload(tokens=tokens),
            ).to_dict()

        # ---- TOTP 2FA ----
        if message_type == MessageType.TWO_FA_STATUS_REQUEST:
            return make_response(
                MessageType.TWO_FA_STATUS_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=TwoFaVerifyResponsePayload(enabled=self.two_fa_service.is_enabled(session.user_id)),
            ).to_dict()

        if message_type == MessageType.TWO_FA_ENABLE_REQUEST:
            try:
                secret, uri = self.two_fa_service.begin_enable(session.user_id)
                return make_response(
                    MessageType.TWO_FA_ENABLE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=TwoFaEnableResponsePayload(
                        secret=secret,
                        provisioning_uri=uri,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.TWO_FA_VERIFY_REQUEST:
            try:
                assert isinstance(payload, TwoFaVerifyRequestPayload)
                self.two_fa_service.confirm_enable(session.user_id, payload.code)
                return make_response(
                    MessageType.TWO_FA_VERIFY_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=TwoFaVerifyResponsePayload(enabled=True),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.TWO_FA_DISABLE_REQUEST:
            try:
                assert isinstance(payload, TwoFaDisableRequestPayload)
                self.two_fa_service.disable(session.user_id, payload.code)
                return make_response(
                    MessageType.TWO_FA_DISABLE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=TwoFaVerifyResponsePayload(enabled=False),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        # ---- M95 Account lifecycle ----
        if message_type == MessageType.ACCOUNT_EXPORT_REQUEST:
            export = self.account_lifecycle_service.export(session.user_id)
            result = make_response(
                MessageType.ACCOUNT_EXPORT_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=AccountExportResponsePayload(
                    exported_at_ms=export["exported_at_ms"],
                    user_id=export["user_id"],
                    profile=export["profile"],
                    devices=export["devices"],
                    sessions=export["sessions"],
                    contacts=export["contacts"],
                    push_tokens=export["push_tokens"],
                    authored_messages=export["authored_messages"],
                    call_history=export["call_history"],
                    conferences=export["conferences"],
                    saved_gifs=export["saved_gifs"],
                    sticker_library=export["sticker_library"],
                    notification_tones=export.get("notification_tones", []),
                    reaction_notification_settings=export.get("reaction_notification_settings", {}),
                    private_message_pins=export.get("private_message_pins", []),
                    quick_reply_media=export.get("quick_reply_media", []),
                ),
            ).to_dict()
            if not result["payload"]["notification_tones"]:
                result["payload"].pop("notification_tones")
            if not result["payload"]["private_message_pins"]:
                result["payload"].pop("private_message_pins")
            if not result["payload"]["reaction_notification_settings"]:
                result["payload"].pop("reaction_notification_settings")
            if not result["payload"]["quick_reply_media"]:
                result["payload"].pop("quick_reply_media")
            return result

        if message_type == MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST:
            assert isinstance(payload, AccountArchiveIndexRequestPayload)
            groups = {
                "profile": ("profile",),
                "avatar": (),
                "contacts": ("contacts",),
                "sessions": ("devices", "sessions"),
                "other": ("push_tokens", "call_history", "conferences", "saved_gifs", "sticker_library"),
            }
            if (not isinstance(payload.after_chat_id, str) or len(payload.after_chat_id) > 160
                    or type(payload.include_chats) is not bool or not isinstance(payload.sections, list)
                    or len(payload.sections) > len(groups)
                    or any(not isinstance(section, str) or section not in groups for section in payload.sections)):
                return self._error_response(correlation_id=correlation_id, session_id=session_id,
                                            actor_user_id=session.user_id, message=ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD))
            metadata = {}
            if payload.sections:
                snapshot = self.account_lifecycle_service.archive_metadata(session.user_id)
                metadata = {key: snapshot[key] for section in payload.sections for key in groups[section]}
                metadata["exported_at_ms"] = snapshot["exported_at_ms"]
                if "other" in payload.sections and snapshot.get("notification_tones"):
                    metadata["notification_tones"] = snapshot["notification_tones"]
                if "other" in payload.sections and snapshot.get("reaction_notification_settings"):
                    metadata["reaction_notification_settings"] = snapshot["reaction_notification_settings"]
                if "other" in payload.sections and snapshot.get("quick_reply_media"):
                    metadata["quick_reply_media"] = snapshot["quick_reply_media"]
                avatar = snapshot["profile"]["avatar_attachment_id"]
                if "profile" in metadata:
                    metadata["profile"].pop("avatar_attachment_id")
                if "avatar" in payload.sections:
                    metadata["avatar_attachment_id"] = avatar
            chats, after = self.chat_service.account_archive_page(session.user_id, payload.after_chat_id) if payload.include_chats else ([], "")
            return make_response(
                MessageType.ACCOUNT_ARCHIVE_INDEX_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=AccountArchiveIndexResponsePayload(session.user_id, json.dumps(metadata), chats, after),
            ).to_dict()

        if message_type == MessageType.ACCOUNT_INACTIVITY_REQUEST:
            assert isinstance(payload, AccountInactivityRequestPayload)
            try:
                scope = hashlib.sha256(f"account-inactivity:{session_id}".encode("utf-8")).hexdigest()
                if payload.scope is not None and payload.scope != scope:
                    raise ServiceError(ErrorCode.ACCOUNT_INACTIVITY_CONFLICT)
                if payload.days is None:
                    policy = self.account_lifecycle_service.get_inactivity(session.user_id)
                else:
                    policy = self.account_lifecycle_service.set_inactivity(
                        session.user_id, payload.days, payload.revision,
                    )
                policy.account_scope = scope
                return make_response(
                    MessageType.ACCOUNT_INACTIVITY_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=policy,
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.ACCOUNT_DELETE_REQUEST:
            try:
                assert isinstance(payload, AccountDeleteRequestPayload)
                # Capture the user id before delete() drops the record.
                target_user_id = session.user_id
                revoked = [item.session_id for item in self.state.sessions_for_user(target_user_id)]
                with self.stories_service.track_feed_changes((target_user_id,)) as story_changes:
                    summary = self.account_lifecycle_service.delete(
                        target_user_id,
                        password=payload.password,
                        two_fa_code=payload.two_fa_code,
                    )
                self._push_story_feed_changes(story_changes)
                self._forget_revoked_sessions(revoked, target_user_id, "account_deleted", origin=session_id)
                self._notify_account_removal(summary)
                return make_response(
                    MessageType.ACCOUNT_DELETE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id="",      # session was just revoked
                    actor_user_id="",   # user no longer exists
                    payload=AccountDeleteResponsePayload(
                        user_id=summary["user_id"],
                        sessions_revoked=summary["sessions_revoked"],
                        devices_removed=summary["devices_removed"],
                        push_tokens_removed=summary["push_tokens_removed"],
                        messages_tombstoned=summary["messages_tombstoned"],
                        contacts_removed=summary["contacts_removed"],
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        # ---- M98 block + mute ----
        if message_type == MessageType.BLOCK_USER_REQUEST:
            try:
                assert isinstance(payload, BlockUserRequestPayload)
                with self.stories_service.track_feed_changes(
                    (session.user_id, payload.target_user_id), viewers=(session.user_id, payload.target_user_id),
                ) as story_changes:
                    with self._presence_updates:
                        before = self._presence_visibility(session.user_id, (payload.target_user_id,))
                        profile_values = {pair: self._profile_values(*pair) for pair in before}
                        self.block_mute_service.block(session.user_id, payload.target_user_id)
                        self._refresh_presence_visibility(before)
                        self._refresh_profile_visibility(profile_values)
                self._push_story_feed_changes(story_changes)
                return make_response(
                    MessageType.BLOCK_USER_ACK,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=BlockUserAckPayload(
                        target_user_id=payload.target_user_id,
                        blocked=True,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.UNBLOCK_USER_REQUEST:
            try:
                assert isinstance(payload, BlockUserRequestPayload)
                with self.stories_service.track_feed_changes(
                    (session.user_id, payload.target_user_id), viewers=(session.user_id, payload.target_user_id),
                ) as story_changes:
                    with self._presence_updates:
                        before = self._presence_visibility(session.user_id, (payload.target_user_id,))
                        profile_values = {pair: self._profile_values(*pair) for pair in before}
                        self.block_mute_service.unblock(session.user_id, payload.target_user_id)
                        self._refresh_presence_visibility(before)
                        self._refresh_profile_visibility(profile_values)
                self._push_story_feed_changes(story_changes)
                return make_response(
                    MessageType.BLOCK_USER_ACK,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=BlockUserAckPayload(
                        target_user_id=payload.target_user_id,
                        blocked=False,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.BLOCKED_USERS_LIST_REQUEST:
            entries = self.block_mute_service.list_blocked(session.user_id)
            return make_response(
                MessageType.BLOCKED_USERS_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=BlockedUsersListResponsePayload(
                    blocked=[
                        BlockedUserDescriptor(
                            user_id=e.target_user_id,
                            blocked_at_ms=e.blocked_at_ms,
                            display_name=user.public_display_name if (user := self.state.users.get(e.target_user_id)) else "",
                        )
                        for e in entries
                    ],
                ),
            ).to_dict()

        if message_type == MessageType.CONVERSATION_MUTE_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ConversationMuteUpdateRequestPayload)
                with self.state.conversation_preferences_lock, self.state.account_settings_lock:
                    before_rules = self.notification_rules.get(session.user_id)
                    previous = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                    stored = self.block_mute_service.set_mute(
                        session.user_id, payload.conversation_id, payload.muted_until_ms,
                    )
                    preferences = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                    after_rules = self.notification_rules.get(session.user_id)
                if after_rules["revision"] != before_rules["revision"]:
                    self._fanout_to_users(
                        user_ids=[session.user_id], origin_session_id="", actor_user_id=session.user_id,
                        message_type=MessageType.NOTIFICATION_RULES_CHANGED, payload=after_rules,
                        correlation_id="push_notification_rules",
                    )
                if preferences is not None and (previous is None or preferences.version != previous.version):
                    self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                        payload.conversation_id, preferences.archived, preferences.muted_until_ms,
                    ))
                return make_response(
                    MessageType.CONVERSATION_MUTE_UPDATE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    preferences_state=preferences,
                    payload=ConversationMuteUpdateResponsePayload(
                        conversation_id=payload.conversation_id,
                        muted_until_ms=stored,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.DRAFT_SAVE_REQUEST, MessageType.FORMATTED_DRAFT_SAVE_REQUEST):
            try:
                assert isinstance(payload, DraftSaveRequestPayload)
                record, cleared = self.drafts_service.save(
                    session.user_id,
                    payload.conversation_id,
                    payload.text,
                    reply_to_message_id=payload.reply_to_message_id,
                    formatting=payload.formatting,
                )
                return make_response(
                    MessageType.DRAFT_SAVE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=DraftSaveResponsePayload(
                        draft=DraftDescriptor(
                            conversation_id=record.conversation_id,
                            text=record.text,
                            reply_to_message_id=record.reply_to_message_id,
                            updated_at_ms=record.updated_at_ms,
                            formatting=record.formatting,
                        ),
                        cleared=cleared,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.DRAFT_LIST_REQUEST:
            drafts = self.drafts_service.list_for_user(session.user_id)
            return make_response(
                MessageType.DRAFT_LIST_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=DraftListResponsePayload(
                    drafts=[
                        DraftDescriptor(
                            conversation_id=d.conversation_id,
                            text=d.text,
                            reply_to_message_id=d.reply_to_message_id,
                            updated_at_ms=d.updated_at_ms,
                            formatting=d.formatting,
                        )
                        for d in drafts
                    ],
                ),
            ).to_dict()

        if message_type == MessageType.DRAFT_CLEAR_REQUEST:
            assert isinstance(payload, DraftClearRequestPayload)
            try:
                removed = self.drafts_service.clear(session.user_id, payload.conversation_id)
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id, message=exc,
                )
            return make_response(
                MessageType.DRAFT_CLEAR_RESPONSE,
                correlation_id=correlation_id,
                session_id=session_id,
                actor_user_id=session.user_id,
                payload=DraftClearResponsePayload(
                    conversation_id=payload.conversation_id,
                    cleared=removed,
                ),
            ).to_dict()

        if message_type == MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST:
            try:
                assert isinstance(payload, ConversationUnreadMarkUpdateRequestPayload)
                preferences, changed = self.chat_service.set_unread_mark(
                    payload.conversation_id, session.user_id, payload.unread_mark,
                )
                if changed:
                    self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                        payload.conversation_id, preferences.archived, preferences.muted_until_ms,
                    ))
                return make_response(
                    MessageType.CONVERSATION_UNREAD_MARK_UPDATE_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                    payload=ConversationUnreadMarkUpdateResponsePayload(
                        payload.conversation_id, preferences.unread_mark,
                    ), preferences_state=preferences,
                ).to_dict()
            except ServiceError as error:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=error,
                )

        if message_type == MessageType.CONVERSATION_PIN_TOGGLE_REQUEST:
            try:
                assert isinstance(payload, ConversationPinToggleRequestPayload)
                with self.state.conversation_preferences_lock:
                    previous = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                    stored = self.conversation_flags_service.set_pinned(
                        session.user_id, payload.conversation_id, payload.pinned,
                    )
                    preferences = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                if preferences is not None and (previous is None or preferences.version != previous.version):
                    self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                        payload.conversation_id, preferences.archived, preferences.muted_until_ms,
                    ))
                return make_response(
                    MessageType.CONVERSATION_PIN_TOGGLE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    preferences_state=preferences,
                    payload=ConversationPinToggleResponsePayload(
                        conversation_id=payload.conversation_id, pinned=stored,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type == MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST:
            try:
                assert isinstance(payload, ConversationArchiveToggleRequestPayload)
                with self.state.conversation_preferences_lock:
                    previous = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                    stored = self.conversation_flags_service.set_archived(
                        session.user_id, payload.conversation_id, payload.archived,
                    )
                    preferences = preference_snapshot(self.state, session.user_id, payload.conversation_id)
                if preferences is not None and (previous is None or preferences.version != previous.version):
                    self._push_delivery_preferences(session.user_id, ConversationPreferencesChangedPayload(
                        payload.conversation_id, preferences.archived, preferences.muted_until_ms,
                    ))
                return make_response(
                    MessageType.CONVERSATION_ARCHIVE_TOGGLE_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    preferences_state=preferences,
                    payload=ConversationArchiveToggleResponsePayload(
                        conversation_id=payload.conversation_id, archived=stored,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                            MessageType.PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST,
                            MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST,
                            MessageType.MEDIA_ALBUM_UPLOAD_COMPLETE_REQUEST):
            try:
                media_album = message_type in (MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST,
                                               MessageType.MEDIA_ALBUM_UPLOAD_COMPLETE_REQUEST)
                if message_type in (MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                                    MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST):
                    assert isinstance(payload, PhotoAlbumUploadInitRequestPayload)
                    initialize = (self.chat_service.init_media_album_upload if media_album
                                  else self.chat_service.init_photo_album_upload)
                    upload_id, chunk_size = initialize(
                        conversation_id=payload.conversation_id, user_id=session.user_id,
                        request_id=payload.request_id, files=payload.files, options=payload.options,
                    )
                    return make_response(
                        MessageType.ATTACHMENT_UPLOAD_INIT_RESPONSE,
                        correlation_id=correlation_id, session_id=session_id,
                        actor_user_id=session.user_id,
                        payload={"upload_id": upload_id, "chunk_size": chunk_size,
                                 "request_id": payload.request_id},
                    ).to_dict()
                assert isinstance(payload, PhotoAlbumUploadCompleteRequestPayload)
                complete = (self.chat_service.complete_media_album_upload if media_album
                            else self.chat_service.complete_photo_album_upload)
                conversation_id, identifiers, messages, replayed = complete(
                    upload_id=payload.upload_id, user_id=session.user_id, request_id=payload.request_id,
                )
                if not replayed and messages and messages[0].scheduled:
                    self._push_scheduled_snapshot(conversation_id, session.user_id, session_id)
                elif not replayed:
                    for message in messages:
                        self._fanout_to_conversation(
                            conversation_id=conversation_id, origin_session_id=session_id,
                            actor_user_id=session.user_id, message_type=MessageType.MESSAGE_DELIVER,
                            payload=message, correlation_id=f"push_{message.message_id}",
                        )
                    if messages and not messages[0].silent:
                        self._enqueue_mock_pushes_for_offline_recipients(
                            conversation_id=conversation_id, sender_user_id=session.user_id,
                            body_summary=notification_text(messages[0].text or messages[0].filename,
                                                           messages[0].formatting),
                        )
                return make_response(
                    MessageType.MEDIA_ALBUM_SEND_RESPONSE if media_album else MessageType.PHOTO_ALBUM_SEND_RESPONSE,
                    correlation_id=correlation_id, session_id=session_id, actor_user_id=session.user_id,
                    payload=PhotoAlbumSendResponsePayload(
                        conversation_id, payload.request_id, identifiers, messages, replayed,
                    ),
                ).to_dict()
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id, session_id=session_id,
                    actor_user_id=session.user_id, message=exc,
                )

        if message_type in (
            MessageType.ATTACHMENT_UPLOAD_INIT_REQUEST,
            MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST,
            MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST,
        ):
            try:
                assert isinstance(payload, AttachmentUploadInitRequestPayload)
                if message_type == MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST and not isinstance(payload.options, dict):
                    raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
                request_id = payload.request_id if isinstance(payload, AttachmentUploadInitOnceRequestPayload) else ""
                upload_id, chunk_size = self.chat_service.init_upload(
                    conversation_id=payload.conversation_id,
                    user_id=session.user_id,
                    filename=payload.filename,
                    mime_type=payload.mime_type,
                    total_size_bytes=payload.total_size_bytes,
                    options=payload.options,
                    request_id=request_id,
                    draft_before_send=(
                        self.drafts_service.get(session.user_id, payload.conversation_id)
                        if isinstance(payload.options, dict)
                        and payload.options.get("clear_draft") is True
                        and isinstance(payload.conversation_id, str)
                        else None
                    ),
                )
                response = make_response(
                    MessageType.ATTACHMENT_UPLOAD_INIT_RESPONSE,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=AttachmentUploadInitResponsePayload(
                        upload_id=upload_id, chunk_size=chunk_size,
                    ),
                ).to_dict()
                if request_id:
                    response["payload"]["request_id"] = request_id
                return response
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST,
                            MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST):
            try:
                assert isinstance(payload, AttachmentUploadChunkRequestPayload)
                request_id = payload.request_id if isinstance(payload, AttachmentUploadChunkOnceRequestPayload) else ""
                received_bytes = self.chat_service.accept_upload_chunk(
                    upload_id=payload.upload_id,
                    user_id=session.user_id,
                    sequence=payload.sequence,
                    content_b64=payload.content_b64,
                    request_id=request_id,
                )
                response = make_response(
                    MessageType.ATTACHMENT_UPLOAD_CHUNK_ACK,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=AttachmentUploadChunkAckPayload(
                        upload_id=payload.upload_id,
                        sequence=payload.sequence,
                        received_bytes=received_bytes,
                    ),
                ).to_dict()
                if request_id:
                    response["payload"]["request_id"] = request_id
                return response
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        if message_type in (MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST,
                            MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST):
            try:
                assert isinstance(payload, AttachmentUploadCompleteRequestPayload)
                request_id = payload.request_id if isinstance(payload, AttachmentUploadCompleteOnceRequestPayload) else ""
                replayed = False
                draft_before_send = None
                if request_id:
                    message_result, replayed = self.chat_service.complete_upload_once(
                        upload_id=payload.upload_id, user_id=session.user_id,
                        caption=payload.caption, request_id=request_id,
                    )
                else:
                    draft_before_send = self.chat_service.upload_draft_to_clear(
                        payload.upload_id, session.user_id,
                    )
                    message_result = self.chat_service.complete_upload(
                        upload_id=payload.upload_id, user_id=session.user_id, caption=payload.caption,
                    )
                if not replayed and message_result.scheduled:
                    self._push_scheduled_snapshot(message_result.conversation_id, session.user_id, session_id)
                elif not replayed:
                    self._fanout_to_conversation(
                        conversation_id=message_result.conversation_id,
                        origin_session_id=session_id,
                        actor_user_id=session.user_id,
                        message_type=MessageType.MESSAGE_DELIVER,
                        payload=message_result,
                        correlation_id=f"push_{message_result.message_id}",
                    )
                    if not message_result.silent:
                        self._enqueue_mock_pushes_for_offline_recipients(
                            conversation_id=message_result.conversation_id,
                            sender_user_id=session.user_id,
                            body_summary=notification_text(message_result.text or message_result.filename, message_result.formatting),
                        )
                try:
                    if draft_before_send is not None:
                        self.drafts_service.clear_if_current(draft_before_send)
                except ServiceError:
                    # The attachment is already committed and fanned out.
                    pass
                response = make_response(
                    MessageType.MESSAGE_DELIVER,
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    payload=message_result,
                ).to_dict()
                if request_id:
                    response["payload"].update(request_id=request_id, replayed=replayed)
                return response
            except ServiceError as exc:
                return self._error_response(
                    correlation_id=correlation_id,
                    session_id=session_id,
                    actor_user_id=session.user_id,
                    message=exc,
                )

        return self._error_response(
            correlation_id=correlation_id,
            session_id=session_id,
            actor_user_id=actor_user_id,
            message=f"Unsupported message type: {message_type.value}",
            code=ErrorCode.UNSUPPORTED_MESSAGE_TYPE,
        )

    def _forget_revoked_sessions(self, session_ids: list[str], user_id: str, reason: str, *, origin: str = "") -> None:
        notifications = self._session_endings.get()
        for session_id in session_ids:
            writer = self.connection_registry.detach(session_id)
            self.auth_service.invalidate_session_cache(session_id)
            if writer is not None and notifications is not None and session_id != origin:
                event = make_response(MessageType.SESSION_ENDED, correlation_id="push_session_ended",
                                      session_id=session_id, actor_user_id=user_id, payload=SessionEndedPayload(reason))
                notifications.append((writer, event.to_dict()))

    def _email_account_id(self, address: str) -> str:
        return next((user.user_id for user in self.state.users.values() if user.email == address), "")

    @staticmethod
    def _removed_conversation_ack(conversation_id: str) -> ConversationDescriptor:
        return ConversationDescriptor(conversation_id=conversation_id, participant_user_ids=[], messages=[], full_snapshot=False)

    def _notify_conversation_access_revoked(
        self, conversation_id: str, former_member: str, origin_session_id: str, actor_user_id: str,
    ) -> None:
        self._fanout_to_users(
            user_ids=[former_member], origin_session_id=origin_session_id, actor_user_id=actor_user_id,
            message_type=MessageType.CONVERSATION_ACCESS_REVOKED,
            payload=ConversationAccessRevokedPayload(conversation_id=conversation_id),
            correlation_id=f"push_revoke_{conversation_id}_{former_member}",
        )

    def _fanout_message_mutation(self, *, origin_session_id: str, actor_user_id: str, message_type: MessageType,
                                 payload: Any, correlation_id: str) -> None:
        common = dict(origin_session_id=origin_session_id, actor_user_id=actor_user_id,
                      message_type=message_type, payload=payload, correlation_id=correlation_id)
        if payload.scheduled:
            self._push_scheduled_snapshot(payload.conversation_id, actor_user_id, origin_session_id)
        else:
            self._fanout_to_conversation(conversation_id=payload.conversation_id, **common)

    def _publish_sent_message(self, message: MessageDeliverPayload, origin_session_id: str) -> None:
        self._fanout_to_conversation(
            conversation_id=message.conversation_id, origin_session_id=origin_session_id,
            actor_user_id=message.sender_user_id, message_type=MessageType.MESSAGE_DELIVER, payload=message,
            correlation_id=f"push_{message.message_id}",
        )
        if not message.silent:
            self._enqueue_mock_pushes_for_offline_recipients(
                conversation_id=message.conversation_id, sender_user_id=message.sender_user_id,
                body_summary=notification_text(message.text, message.formatting),
            )

    def _defer_business_reply(self, delivery: MessageDeliverPayload) -> None:
        pending = self._business_replies.get()
        if pending is None:
            self._publish_sent_message(delivery, "")
        else:
            pending.append(delivery)

    def publish_business_replies(self, replies: list[MessageDeliverPayload]) -> None:
        for reply in replies:
            self._publish_sent_message(reply, "")

    def _push_scheduled_snapshot(self, conversation_id: str, actor_user_id: str, origin_session_id: str) -> None:
        try:
            pending = self.chat_service.list_scheduled(conversation_id, actor_user_id)
        except ServiceError:
            return
        self._fanout_to_users(
            user_ids=[actor_user_id], origin_session_id=origin_session_id, actor_user_id=actor_user_id,
            message_type=MessageType.SCHEDULED_MESSAGES_RESPONSE, payload=pending,
            correlation_id=f"push_scheduled_{conversation_id}",
        )

    def _push_auto_delete(self, event: MessageDeletedPayload) -> None:
        self._fanout_message_mutation(
            origin_session_id="", actor_user_id=event.sender_user_id,
            message_type=MessageType.MESSAGE_DELETED, payload=event,
            correlation_id=f"push_expired_{event.message_id}",
        )

    def _push_scheduled_delivery(self, delivery: MessageDeliverPayload) -> None:
        self._fanout_to_conversation(
            conversation_id=delivery.conversation_id, origin_session_id="", actor_user_id=delivery.sender_user_id,
            message_type=MessageType.MESSAGE_DELIVER, payload=delivery,
            correlation_id=f"push_{delivery.message_id}",
        )
        self._push_scheduled_snapshot(delivery.conversation_id, delivery.sender_user_id, "")
        if not delivery.silent:
            self._enqueue_mock_pushes_for_offline_recipients(
                conversation_id=delivery.conversation_id, sender_user_id=delivery.sender_user_id,
                body_summary=notification_text(delivery.text, delivery.formatting),
            )

    def _push_call_message_deleted(self, user_id: str, event: MessageDeletedPayload) -> None:
        self._fanout_to_users(
            user_ids=[user_id], origin_session_id="", actor_user_id=event.sender_user_id,
            message_type=MessageType.MESSAGE_DELETED, payload=event,
            correlation_id=f"push_call_message_deleted_{event.message_id}",
            include_hidden_deletions=True,
        )

    def _push_reopened_history(self, user_id: str, descriptor: ConversationDescriptor) -> None:
        self._fanout_to_users(
            user_ids=[user_id], origin_session_id="", actor_user_id=user_id,
            message_type=MessageType.CONVERSATION_UPDATED, payload=descriptor,
            correlation_id=f"push_history_reopened_{descriptor.conversation_id}",
        )

    def _notify_account_removal(self, summary: dict) -> None:
        actor = summary["user_id"]
        # The lifecycle service returns these only after committing its staged
        # snapshot. Publishing while storage can still roll back would falsely
        # hang up healthy calls.
        for payload, devices in summary.get("terminated_calls", []):
            users = [user_id for user_id in devices if user_id != actor and user_id in self.state.users]
            self._fanout_to_users(
                user_ids=users, origin_session_id="", actor_user_id=actor,
                message_type=MessageType.CALL_STATE, payload=payload, devices=devices,
                call_owner_sessions=summary.get("call_owner_sessions", {}).get(payload.call_id, set()),
                correlation_id=f"push_account_removed_{payload.call_id}",
            )
        for user_id, removed in summary.get("call_history_changes", {}).items():
            if user_id in self.state.users:
                self._fanout_to_users(
                    user_ids=[user_id], origin_session_id="", actor_user_id=actor,
                    message_type=MessageType.CALL_HISTORY_CHANGED,
                    payload=CallHistoryChangedPayload(removed),
                    correlation_id=f"push_account_removed_history_{user_id}",
                )
        for invitation in summary.get("canceled_conference_invitations", []):
            self._fanout_to_users(
                user_ids=[user for user in (invitation["caller_user_id"], invitation["callee_user_id"])
                          if user in self.state.users],
                origin_session_id="", actor_user_id=actor,
                message_type=MessageType.CONFERENCE_INVITATION, payload=invitation,
                correlation_id=f"push_account_removed_{invitation['invitation_id']}",
            )
        for owner in summary.get("business_bot_owners", []):
            if owner in self.state.users:
                self._fanout_to_users(
                    user_ids=[owner], origin_session_id="", actor_user_id=owner,
                    message_type=MessageType.BUSINESS_BOTS_CHANGED, payload={"user_id": owner},
                    correlation_id="push_business_bots_account_removed",
                )
        for owner, bot in summary.get("business_bot_connections_changed", []):
            self._push_bot_connection_changed(owner, {bot})
        self._notify_account_history_changes(summary["affected_conversations"])

    def _stage_business_bot_messages(
        self, conversation: ConversationRecord, messages: list[dict],
    ) -> AbstractContextManager[None]:
        service = getattr(self, "business_bot_execution", None)
        return service.stage_messages(conversation, messages) if service is not None else nullcontext()

    def _stage_business_bot_message_edit(
        self, conversation: ConversationRecord, previous: dict, message: dict,
    ) -> AbstractContextManager[None]:
        service = getattr(self, "business_bot_execution", None)
        return service.stage_message_edit(conversation, previous, message) if service is not None else nullcontext()

    def _stage_business_bot_message_deletions(
        self, conversation: ConversationRecord, messages: list[dict], actor: str, for_everyone: bool,
    ) -> AbstractContextManager[None]:
        service = getattr(self, "business_bot_execution", None)
        return (service.stage_message_deletions(conversation, messages, actor, for_everyone)
                if service is not None else nullcontext())

    def _push_bot_connection_changed(self, owner: str, bots: set[str]) -> None:
        for bot in bots:
            if bot and self.business_bots.execution_identity(bot) is not None:
                self._fanout_to_users(user_ids=[bot], origin_session_id="", actor_user_id=bot,
                    message_type=MessageType.BUSINESS_BOT_CONNECTION_CHANGED,
                    payload={"owner_user_id": owner}, correlation_id="push_bot_connection")

    def _notify_account_history_changes(self, conversation_ids: list[str]) -> None:
        online_users = {
            session.user_id for session_id in self.connection_registry.active_sessions()
            if (session := self.state.sessions.get(session_id)) is not None
        }
        for conversation_id in conversation_ids:
            conversation = self.state.conversations[conversation_id]
            for viewer in online_users.intersection(conversation.participant_user_ids):
                update = self.chat_service.conversation_history_snapshot(conversation_id, viewer)
                if update.conversation is not None:
                    self._apply_conversation_preferences(viewer, update.conversation)
                self._fanout_to_users(
                    user_ids=[viewer], origin_session_id="", actor_user_id=viewer,
                    message_type=MessageType.CONVERSATION_HISTORY_UPDATED, payload=update,
                    correlation_id=f"push_history_account_deleted_{conversation_id}",
                )

    def _push_notification_rules(self, user_id: str, rules: dict) -> None:
        self._fanout_to_users(
            user_ids=[user_id], origin_session_id="", actor_user_id=user_id,
            message_type=MessageType.NOTIFICATION_RULES_CHANGED, payload=rules,
            correlation_id="push_notification_rules",
        )

    def _push_delivery_preferences(self, user_id: str, value: ConversationPreferencesChangedPayload) -> None:
        self._fanout_to_users(
            user_ids=[user_id], origin_session_id="", actor_user_id=user_id,
            message_type=MessageType.CONVERSATION_PREFERENCES_CHANGED, payload=value,
            correlation_id=f"push_preferences_{value.conversation_id}",
        )

    def _apply_conversation_preferences(self, user_id: str, descriptor: ConversationDescriptor) -> None:
        conversation_id = descriptor.conversation_id
        descriptor.user_display_names = self.chat_service.conversation_user_display_names(conversation_id, user_id)
        hidden = self.chat_service.hidden_message_ids(conversation_id, user_id)
        if hidden:
            descriptor.messages = [message for message in descriptor.messages if message.message_id not in hidden]
            descriptor.changes = [change for change in descriptor.changes if change.message_id not in hidden
                                  and change.last_read_message_id not in hidden]
            descriptor.read_markers = {uid: mid for uid, mid in descriptor.read_markers.items() if mid not in hidden}
        with self.state.conversation_preferences_lock:
            self.block_mute_service.get_mute(user_id, conversation_id)
            preferences = preference_snapshot(self.state, user_id, conversation_id)
            descriptor.preferences_state = preferences
            if preferences is not None:
                descriptor.pinned = preferences.pinned
                descriptor.archived = preferences.archived
                descriptor.muted_until_ms = preferences.muted_until_ms

    def _fanout_to_conversation(
        self,
        *,
        conversation_id: str,
        origin_session_id: str,
        actor_user_id: str,
        message_type: MessageType,
        payload: Any,
        correlation_id: str,
    ) -> list[str]:
        conversation = self.state.conversations.get(conversation_id)
        if conversation is None:
            return []
        return self._fanout_to_users(
            user_ids=list(conversation.participant_user_ids),
            origin_session_id=origin_session_id,
            actor_user_id=actor_user_id,
            message_type=message_type,
            payload=payload,
            correlation_id=correlation_id,
        )

    def _push_notification_activity(self, changes: list[tuple[str, list[dict]]]) -> None:
        for owner, items in changes:
            if not owner or not items:
                continue
            self._fanout_to_users(
                user_ids=[owner], origin_session_id="", actor_user_id=owner,
                message_type=MessageType.NOTIFICATION_ACTIVITY_CHANGED,
                payload={"items": items, "next_cursor": ""},
                correlation_id="push_notification_activity",
            )

    def _poll_update_payload(self, conversation: str, message: dict, viewer: str, created: bool) -> PollUpdatedPayload:
        poll = self.chat_service._poll_descriptor(message, viewer, conversation)
        assert poll is not None
        update = PollUpdatedPayload(conversation, message["message_id"], poll, message["sender_user_id"],
                                    message["text"], message["created_at_ms"], created)
        attachment = self.state.attachments.get(message.get("attachment_id", "")) if created else None
        if attachment is not None:
            update.attachment_id = attachment.attachment_id
            update.filename = attachment.filename
            update.mime_type = attachment.mime_type
            update.size_bytes = attachment.size_bytes
        return update

    def _push_poll_update(self, update: PollUpdatedPayload, origin: str, actor: str) -> None:
        with self.chat_service.message_mutation():
            conversation = self.state.conversations.get(update.conversation_id)
            message = next((item for item in conversation.messages
                            if item["message_id"] == update.message_id), None) if conversation else None
            if message is None or message.get("deleted"):
                return
            references = ([(conversation, message)] if update.created else
                          poll_message_references(self.state.conversations.values(), message))
            for peer, item in references:
                projected = self._poll_update_payload(peer.conversation_id, item, actor, update.created)
                is_origin_copy = (peer.conversation_id, item["message_id"]) == (
                    update.conversation_id, update.message_id)
                self._fanout_to_conversation(
                    conversation_id=peer.conversation_id,
                    origin_session_id=origin if is_origin_copy else "", actor_user_id=actor,
                    message_type=MessageType.POLL_UPDATED, payload=projected,
                    correlation_id=f"push_poll_{item['message_id']}",
                )

    def expire_polls(self) -> None:
        for conversation, message in self.polls_service.expire_due():
            self._push_poll_update(self._poll_update_payload(conversation, message, "", False), "", message["sender_user_id"])

    def expire_ringing_calls(self) -> None:
        with self.conversation_calls_service.track_changes() as call_changes:
            with self.call_session_service.signaling_lock:
                for payload in self.call_session_service.expire_ringing():
                    self._notify_call_state(payload, "", payload.caller_user_id)
                for state, previous_users in self.conference_service.expire_members():
                    users = previous_users | set(state["invited_user_ids"])
                    users.add(state["owner_user_id"])
                    users.update(member["user_id"] for member in state["participants"])
                    if state.get("conversation_id"):
                        conversation = self.state.conversations.get(state["conversation_id"])
                        users = set(conversation.participant_user_ids) if conversation else set()
                    self._fanout_to_users(
                        user_ids=sorted(users), origin_session_id="",
                        actor_user_id=state["owner_user_id"], message_type=MessageType.CONFERENCE_STATE,
                        payload=state, correlation_id=f"push_conference_expired_{state['conference_id']}",
                    )
                self.conference_service.invitations.expire()
                self._notify_conference_invitations()
        self._push_conversation_calls_changes(call_changes)

    def _notify_conference_invitations(self) -> None:
        for invitation in self.conference_service.invitations.drain_changes():
            self._fanout_to_users(
                user_ids=[invitation["caller_user_id"], invitation["callee_user_id"]],
                origin_session_id="", actor_user_id=invitation["caller_user_id"],
                message_type=MessageType.CONFERENCE_INVITATION, payload=invitation,
                correlation_id=f"push_{invitation['invitation_id']}_{invitation['state']}",
            )

    def _notify_call_state(self, payload: CallStatePayload, session_id: str, actor_user_id: str) -> None:
        devices = self.call_session_service.notification_devices(payload.call_id)
        self._fanout_to_users(
            user_ids=list(devices),
            origin_session_id=session_id,
            actor_user_id=actor_user_id,
            message_type=MessageType.CALL_STATE,
            payload=payload,
            correlation_id=f"push_{payload.call_id}_{payload.state}",
            devices=devices,
        )

    def _push_conversation_calls_changes(self, user_ids: Iterable[str]) -> None:
        for user_id in sorted(user_ids):
            if user_id in self.state.users:
                self._fanout_to_users(
                    user_ids=[user_id], origin_session_id="", actor_user_id=user_id,
                    message_type=MessageType.CONVERSATION_CALLS_CHANGED,
                    payload={"user_id": user_id}, correlation_id=f"push_conversation_calls_{time.time_ns()}",
                )

    def _push_story_feed_changes(self, user_ids: Iterable[str]) -> None:
        for user_id in sorted(user_ids):
            self._fanout_to_users(
                user_ids=[user_id], origin_session_id="", actor_user_id=user_id,
                message_type=MessageType.STORY_FEED_CHANGED,
                payload={"user_id": user_id}, correlation_id=f"push_story_feed_{time.time_ns()}",
            )

    def _push_conversation_mentions(self, session_id: str, user_id: str, update: dict) -> None:
        self.connection_registry.push(session_id, make_response(
            MessageType.CONVERSATION_MENTIONS_UPDATED,
            correlation_id=f"push_mentions_{time.time_ns()}",
            session_id=session_id, actor_user_id=user_id, sequence=0, payload=update,
        ).to_dict())

    def _fanout_to_users(
        self,
        *,
        user_ids: list[str],
        origin_session_id: str,
        actor_user_id: str,
        message_type: MessageType,
        payload: Any,
        correlation_id: str,
        devices: dict[str, str] | None = None,
        call_owner_sessions: set[str] | None = None,
        include_hidden_deletions: bool = False,
    ) -> list[str]:
        """Push an envelope to every session of the given users except origin.

        Skips ordinary pushes to origin_session_id, whose requester gets the
        synchronous response. Media readers also receive their private mention
        projection. Returns session_ids that actually received the
        push — missing sessions (logged-out users) are silently dropped.
        """
        delivered_to: list[str] = []
        seen_sessions: set[str] = set()
        for user_id in user_ids:
            device = devices.get(user_id) if devices else None
            conversation_id = (payload.get("conversation_id", "")
                               if isinstance(payload, dict) else getattr(payload, "conversation_id", ""))
            hidden = self.chat_service.hidden_message_ids(conversation_id, user_id)
            hidden_event = (getattr(payload, "message_id", "") in hidden
                            or getattr(payload, "last_read_message_id", "") in hidden)
            if hidden_event and not (include_hidden_deletions and message_type == MessageType.MESSAGE_DELETED):
                continue
            user_payload = payload
            mention_update = None
            mention_conversation = self.state.conversations.get(conversation_id)
            if mention_conversation and mention_conversation.effective_peer_kind == "group" and message_type in (
                MessageType.MESSAGE_DELIVER, MessageType.MESSAGE_EDITED, MessageType.MESSAGE_DELETED,
                MessageType.MESSAGE_MEDIA_READ_UPDATE,
            ):
                try:
                    mention_update = self.chat_service.message_mentions_snapshot(
                        conversation_id, user_id, [getattr(payload, "message_id", "")],
                    )
                except ServiceError:
                    pass
                if isinstance(payload, MessageDeliverPayload) and mention_update is not None:
                    rows = mention_update["messages"]
                    user_payload = replace(payload, mention_status=rows[0]["mention_status"] if rows else None)
            if (isinstance(payload, MessageMediaReadUpdatePayload)
                    or (isinstance(payload, MessageDeliverPayload)
                        and isinstance(payload.document_media, dict)
                        and payload.document_media.get("kind") in ("voice", "video_note"))):
                try:
                    unread = self.chat_service.message_media_unread(conversation_id, payload.message_id, user_id)
                except ServiceError:
                    continue
                if isinstance(payload, MessageMediaReadUpdatePayload) and unread is None:
                    continue
                user_payload = replace(user_payload, media_unread=unread)
            if isinstance(payload, ConversationDescriptor):
                user_payload = replace(payload)
                try:
                    pins = self.chat_service.message_pin_states(
                        payload.conversation_id, user_id, (message.message_id for message in payload.messages),
                    )
                    mentions = self.chat_service.message_mentions_snapshot(
                        payload.conversation_id, user_id,
                        [row.message_id for row in [*payload.messages, *payload.changes]],
                    )
                except ServiceError:
                    continue
                statuses = {row["message_id"]: row["mention_status"] for row in mentions["messages"]}
                user_payload.mention_state = mentions["mention_state"]
                user_payload.messages = [replace(
                    message, pinned=pins.get(message.message_id, message.pinned),
                    mention_status=statuses.get(message.message_id),
                ) for message in payload.messages]
                user_payload.changes = [replace(change, mention_status=statuses.get(change.message_id))
                    for change in payload.changes if change.kind != "mention_read"
                    or (change.mention_status and change.mention_status.get("user_id") == user_id)]
                self._apply_conversation_preferences(user_id, user_payload)
            elif isinstance(payload, (PollUpdatedPayload, MessageDeliverPayload)) and payload.poll is not None:
                try:
                    message = self.polls_service.get(conversation_id, payload.message_id, user_id)
                except ServiceError:
                    continue
                poll = self.chat_service._poll_descriptor(message, user_id, conversation_id)
                user_payload = replace(user_payload, poll=poll)
            preferences_state = None
            if message_type == MessageType.CONVERSATION_PREFERENCES_CHANGED:
                preferences_state = preference_snapshot(self.state, user_id, conversation_id)
                if preferences_state is None:
                    continue
            unread_state = None
            unread_state_loaded = False
            for session in self.state.sessions_for_user(user_id):
                if session.session_id == origin_session_id:
                    # The synchronous media ACK contains body playback state,
                    # while its account-private mention count still needs delivery.
                    if message_type == MessageType.MESSAGE_MEDIA_READ_UPDATE and mention_update is not None:
                        self._push_conversation_mentions(session.session_id, user_id, mention_update)
                    continue
                if device and session.device_id != device:
                    continue
                if (message_type == MessageType.CALL_STATE and isinstance(user_payload, CallStatePayload)
                        and user_payload.state == "ringing" and user_id == user_payload.callee_user_id
                        and session.calls_disabled):
                    continue
                if session.session_id in seen_sessions:
                    continue
                seen_sessions.add(session.session_id)
                if not unread_state_loaded:
                    unread_state_loaded = True
                    if isinstance(conversation_id, str) and conversation_id:
                        try:
                            unread_state = self.chat_service.conversation_unread_state(conversation_id, user_id)
                        except ServiceError:
                            # Removal events can outlive the recipient's membership.
                            pass
                session_payload = user_payload
                if message_type == MessageType.CONFERENCE_INVITATION:
                    session_payload = {
                        **user_payload,
                        "accepted_here": self.conference_service.invitations.accepted_here(
                            user_payload["invitation_id"], session.session_id,
                        ),
                    }
                elif message_type == MessageType.CONFERENCE_STATE and isinstance(user_payload, dict):
                    session_payload = self.conference_service.state_for_session(
                        user_payload, user_id, session.session_id,
                    )
                elif message_type == MessageType.CALL_STATE and isinstance(user_payload, CallStatePayload):
                    session_payload = replace(
                        user_payload, owned_here=(session.session_id in call_owner_sessions
                            if call_owner_sessions is not None else self.call_session_service.owned_here(
                                user_payload.call_id, session.session_id,
                            )),
                        request_id=(user_payload.request_id
                            if call_owner_sessions is not None and user_id == user_payload.caller_user_id
                                and session.session_id in call_owner_sessions
                            else self.call_session_service.request_id_for_session(
                                user_payload.call_id, session.session_id,
                            )),
                    )
                envelope = make_response(
                    message_type,
                    correlation_id=correlation_id,
                    session_id=session.session_id,
                    actor_user_id=actor_user_id,
                    sequence=0,
                    payload=session_payload,
                    unread_state=unread_state,
                    preferences_state=preferences_state,
                ).to_dict()
                if self.connection_registry.push(session.session_id, envelope):
                    delivered_to.append(session.session_id)
                if mention_update is not None:
                    self._push_conversation_mentions(session.session_id, user_id, mention_update)
        return delivered_to

    def _rate_check(
        self,
        *,
        op: str,
        key: str,
        correlation_id: str,
        session_id: str,
        actor_user_id: str,
    ) -> dict[str, Any] | None:
        """Returns None when the request is allowed, or a typed RATE_LIMITED
        error response when the bucket is empty. Increments
        `rate_limited_total{type=op}` so operators see the rejections."""
        if self.rate_limiter.try_acquire(op, key):
            return None
        self.observability.metrics.inc(
            "rate_limited_total", labels={"type": op},
        )
        return self._error_response(
            correlation_id=correlation_id,
            session_id=session_id,
            actor_user_id=actor_user_id,
            message=ServiceError(ErrorCode.RATE_LIMITED),
        )

    def _enqueue_mock_pushes_for_offline_recipients(
        self,
        *,
        conversation_id: str,
        sender_user_id: str,
        body_summary: str,
    ) -> None:
        """For every conversation participant that has NO fresh session, queue
        a mock push delivery via PushTokenService. The actual FCM/APNs HTTP
        transport is PA-008 — for now this just records intent so validators
        can assert the wake-up surface fired."""
        conversation = self.state.conversations.get(conversation_id)
        if conversation is None:
            return
        now_ms = int(self.clock() * 1000)
        for user_id in conversation.participant_user_ids:
            if user_id == sender_user_id:
                continue
            if self.presence_service.is_user_online(user_id):
                continue
            enabled, sound, preview, tone_id = self.notification_rules.delivery_policy(user_id, conversation, now_ms)
            if not enabled:
                continue
            self.push_token_service.notify_offline_recipient(
                user_id=user_id,
                kind="message_deliver",
                body_summary=body_summary if preview else "New message",
                sound_enabled=sound, tone_id=tone_id,
            )

    def _account_peers(self, user_id: str) -> set[str]:
        peer_ids: set[str] = set()
        for conversation in self.state.conversations.values():
            if user_id in conversation.participant_user_ids:
                peer_ids.update(conversation.participant_user_ids)
        with self.state.contacts_lock:
            peer_ids.update(self.state.contacts.get(user_id, ()))
            peer_ids.update(owner for owner, contacts in self.state.contacts.items() if user_id in contacts)
        peer_ids.discard(user_id)
        return peer_ids

    def _presence_visibility(self, user_id: str, peers: Iterable[str]) -> dict[tuple[str, str], bool]:
        visible = self.presence_service.privacy.visible
        known = sorted(peer for peer in peers if isinstance(peer, str) and peer != user_id and peer in self.state.users)
        pairs = [(user_id, peer) for peer in known] + [(peer, user_id) for peer in known]
        return {(owner, viewer): visible(owner, viewer) for owner, viewer in pairs}

    def _refresh_presence_visibility(self, before: dict[tuple[str, str], bool]) -> None:
        for (owner, viewer), was_visible in before.items():
            if was_visible != self.presence_service.privacy.visible(owner, viewer):
                status = self.presence_service.status_for(owner, viewer)
                self._send_presence(owner, [viewer], status.online, status.last_seen_at_ms, status.approximate)

    def _fanout_presence_transition(self, user_id: str, online: bool) -> None:
        with self._presence_updates:
            peers = sorted(peer for peer in self._account_peers(user_id)
                           if self.presence_service.privacy.visible(user_id, peer))
            if peers:
                self._send_presence(user_id, peers, online, self.presence_service.last_seen_ms(user_id))

    def _send_presence(self, user_id: str, peer_ids: list[str], online: bool, last_seen: int, approximate: str = "") -> None:
        self._fanout_to_users(user_ids=peer_ids, origin_session_id="", actor_user_id=user_id,
            message_type=MessageType.PRESENCE_UPDATE,
            payload=PresenceUpdatePayload(user_id=user_id, online=online, last_seen_at_ms=last_seen, approximate=approximate),
            correlation_id=f"push_presence_{user_id}_{'on' if online else 'off'}")

    def _profile_photo_viewers(self, owner: str) -> set[str]:
        return {viewer for viewer in self._account_peers(owner) if self.chat_service.profile_photo_for(owner, viewer)}

    def _profile_bio_viewers(self, owner: str) -> set[str]:
        return {viewer for viewer in self._account_peers(owner) if self.chat_service.profile_bio_for(owner, viewer)}

    def _profile_values(self, owner: str, viewer: str) -> tuple[str, str]:
        return self.chat_service.profile_photo_for(owner, viewer), self.chat_service.profile_bio_for(owner, viewer)

    def _refresh_profile_visibility(self, before: dict[tuple[str, str], tuple[str, str]]) -> None:
        for (owner, viewer), (old_photo, old_bio) in before.items():
            photo, bio = self._profile_values(owner, viewer)
            if old_photo != photo:
                self._notify_profile_photo_change(owner, {viewer})
            if old_bio != bio:
                self._notify_profile_bio_change(owner, {viewer})

    def _notify_profile_photo_change(self, owner: str, peers: set[str]) -> None:
        self._notify_peer_profile_change(owner, peers, MessageType.PEER_PROFILE_PHOTO_CHANGED)

    def _notify_profile_username_change(self, owner: str) -> None:
        peers = {peer for peer in self._account_peers(owner)
                 if not self.presence_service.privacy.blocked_pair(owner, peer)}
        self._notify_peer_profile_change(owner, peers | {owner}, MessageType.PEER_PROFILE_USERNAME_CHANGED)

    def _notify_profile_bio_change(self, owner: str, peers: set[str]) -> None:
        self._notify_peer_profile_change(owner, peers, MessageType.PEER_PROFILE_BIO_CHANGED)

    def _notify_peer_profile_change(self, owner: str, peers: set[str], message_type: MessageType) -> None:
        if peers:
            self._fanout_to_users(user_ids=sorted(peers), origin_session_id="", actor_user_id=owner,
                message_type=message_type, payload={"user_id": owner},
                correlation_id=f"push_{message_type.value}_{owner}")

    def _account_settings_payload(self, user_id: str) -> AccountSettingsResponsePayload:
        settings = self.state.account_settings.get(user_id, {})
        return AccountSettingsResponsePayload(
            user_id=user_id,
            notifications_enabled=bool(settings.get("notifications_enabled", True)),
            message_preview_enabled=bool(settings.get("message_preview_enabled", True)),
            who_can_add_to_groups=str(settings.get("who_can_add_to_groups", "everybody")),
            phone_number_visibility=str(settings.get("phone_number_visibility", "contacts")),
            two_step_verification_enabled=bool(settings.get("two_step_verification_enabled", False)),
            passcode_lock_enabled=bool(settings.get("passcode_lock_enabled", False)),
            proxy_mode=str(settings.get("proxy_mode", "system")),
            proxy_host=str(settings.get("proxy_host", "")),
            proxy_port=int(settings.get("proxy_port", 0) or 0),
            proxy_secret=str(settings.get("proxy_secret", "")),
            group_invite_always_allow_user_ids=list(settings.get("group_invite_always_allow_user_ids", ())),
            group_invite_never_allow_user_ids=list(settings.get("group_invite_never_allow_user_ids", ())),
        )

    def _publish_emoji_status(self, user_id: str, origin_session_id: str, status: dict) -> None:
        self._fanout_to_users(
            user_ids=[user_id], origin_session_id=origin_session_id, actor_user_id=user_id,
            message_type=MessageType.EMOJI_STATUS_CHANGED, payload=status,
            correlation_id="push_emoji_status",
        )
        peers = {
            viewer for conversation in self.state.conversations.copy().values()
            if conversation.effective_peer_kind == "user" and user_id in conversation.participant_user_ids
            for viewer in conversation.participant_user_ids if viewer != user_id
        }
        self._notify_peer_profile_change(user_id, peers, MessageType.PEER_EMOJI_STATUS_CHANGED)

    def _account_features_payload(self, user_id: str) -> AccountFeaturesResponsePayload:
        with self.state.account_settings_lock:
            features = self.state.account_features.get(user_id, {})
            status = self.emoji_status.get(user_id, int(self.clock() * 1000))
            return AccountFeaturesResponsePayload(
                user_id=user_id,
                premium=features.get("premium") is True,
                stars_balance=int(features.get("stars_balance", 0) or 0),
                wallet_balance=int(features.get("wallet_balance", 0) or 0),
                gifts_available=int(features.get("gifts_available", 0) or 0),
                stories_count=int(features.get("stories_count", 0) or 0),
                emoji_status=status["text"],
                last_story_title=str(features.get("last_story_title", "")),
                last_gift_title=str(features.get("last_gift_title", "")),
                scheduled_repeats_supported=True,
                text_send_clear_draft_supported=True,
                media_send_clear_draft_supported=True,
                media_send_once_supported=True,
                photo_album_send_supported=True,
                photo_album_send_schedule_supported=True,
                media_album_send_supported=True,
                media_album_send_schedule_supported=True,
                photo_album_forward_supported=True,
                media_album_forward_supported=True,
                media_album_forward_silent_supported=True,
                media_album_forward_schedule_supported=True,
                message_forward_silent_supported=True,
                photo_album_forward_silent_supported=True,
                message_forward_schedule_supported=True,
                photo_album_forward_schedule_supported=True,
            )

    def _error_response(
        self,
        *,
        correlation_id: str,
        session_id: str,
        actor_user_id: str,
        message: str | ServiceError,
        code: ErrorCode | None = None,
    ) -> dict[str, Any]:
        if isinstance(message, ServiceError):
            code = message.code
            human = message.human_message
        else:
            human = message if isinstance(message, str) else str(message)
            if code is None:
                code = ErrorCode.UNKNOWN
        return make_response(
            MessageType.ERROR,
            correlation_id=correlation_id,
            session_id=session_id,
            actor_user_id=actor_user_id,
            payload=ErrorResponsePayload(code=code.value, message=human),
        ).to_dict()

    def run(self) -> None:
        print("[server] control plane starting")
        print(f"[server] {self.auth_service.describe()}")
        print(f"[server] {self.chat_service.describe()}")
        print(f"[server] {self.presence_service.describe()}")
        print(f"[server] {self.remote_session_service.describe()}")

        login_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.LOGIN_REQUEST,
                    correlation_id="corr_login_1",
                    sequence=1,
                ),
                "payload": {
                    "username": "alice",
                    "password": "alice_pw",
                    "device_id": "dev_alice_win",
                },
            }
        )
        print(f"[server] demo login response: {login_response}")

        session_id = login_response["payload"]["session_id"]
        actor_user_id = login_response["payload"]["user_id"]

        devices_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.DEVICE_LIST_REQUEST,
                    correlation_id="corr_devices_1",
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    sequence=2,
                ),
                "payload": {},
            }
        )
        print(f"[server] demo device list response: {devices_response}")

        chat_sync_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.CONVERSATION_SYNC,
                    correlation_id="corr_sync_1",
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    sequence=3,
                ),
                "payload": {},
            }
        )
        print(f"[server] demo conversation sync response: {chat_sync_response}")

        message_send_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.MESSAGE_SEND,
                    correlation_id="corr_msg_1",
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    sequence=4,
                ),
                "payload": {
                    "conversation_id": "conv_alice_bob",
                    "text": "control plane chat message from alice",
                },
            }
        )
        print(f"[server] demo message send response: {message_send_response}")

        invite_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.REMOTE_INVITE,
                    correlation_id="corr_remote_1",
                    session_id=session_id,
                    actor_user_id=actor_user_id,
                    sequence=5,
                ),
                "payload": {
                    "requester_device_id": "dev_alice_win",
                    "target_device_id": "dev_bob_win",
                },
            }
        )
        print(f"[server] demo remote invite response: {invite_response}")

        bob_login_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.LOGIN_REQUEST,
                    correlation_id="corr_login_2",
                    sequence=6,
                ),
                "payload": {
                    "username": "bob",
                    "password": "bob_pw",
                    "device_id": "dev_bob_win",
                },
            }
        )
        print(f"[server] demo bob login response: {bob_login_response}")

        approve_response = self.dispatch(
            {
                **make_envelope(
                    MessageType.REMOTE_APPROVE,
                    correlation_id="corr_remote_2",
                    session_id=bob_login_response["payload"]["session_id"],
                    actor_user_id=bob_login_response["payload"]["user_id"],
                    sequence=7,
                ),
                "payload": {
                    "remote_session_id": invite_response["payload"]["remote_session_id"]
                },
            }
        )
        print(f"[server] demo remote approval response: {approve_response}")


def create_app(
    state_file: str | None = None,
    *,
    db_file: str | None = None,
    pg_dsn: str | None = None,
    attachment_dir: str | None = None,
    session_ttl_seconds: float = 0.0,
    redis_cache=None,
    seed_defaults: bool = True,
    phone_otp_sender: Sender | None = None,
    email_sender: Callable[[str, str], None] | None = None,
    password_reset_sender: Callable[[str, str], None] | None = None,
    email_update_sender: Callable[[str, str], None] | None = None,
    call_relay_endpoint: str = "",
    support_user_id: str = "",
    notification_audio_decoder: str = "",
    notification_tone_limits: NotificationToneLimits | None = None,
    emoji_status_catalog: EmojiStatusCatalogConfig | None = None,
    emoji_status_collectible_grants: tuple[EmojiStatusCollectibleGrant, ...] = (),
    business_bot_registrations: tuple[BusinessBotRegistration, ...] = (),
    business_bot_execution_enabled: bool = False,
    language_packs: tuple[PublishedLanguagePack, ...] = (),
    public_language_codes: tuple[str, ...] = (),
    suggested_language_code: str = "",
) -> ServerApplication:
    return ServerApplication(
        state_file=state_file,
        db_file=db_file,
        pg_dsn=pg_dsn,
        attachment_dir=attachment_dir,
        session_ttl_seconds=session_ttl_seconds,
        redis_cache=redis_cache,
        seed_defaults=seed_defaults,
        phone_otp_sender=phone_otp_sender,
        email_sender=email_sender,
        password_reset_sender=password_reset_sender,
        email_update_sender=email_update_sender,
        call_relay_endpoint=call_relay_endpoint,
        support_user_id=support_user_id,
        notification_audio_decoder=notification_audio_decoder,
        notification_tone_limits=notification_tone_limits,
        emoji_status_catalog=emoji_status_catalog,
        emoji_status_collectible_grants=emoji_status_collectible_grants,
        business_bot_registrations=business_bot_registrations,
        business_bot_execution_enabled=business_bot_execution_enabled,
        language_packs=language_packs,
        public_language_codes=public_language_codes,
        suggested_language_code=suggested_language_code,
    )
