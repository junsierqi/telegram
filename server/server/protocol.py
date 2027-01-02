from __future__ import annotations

from dataclasses import asdict, dataclass, field
from enum import StrEnum
from typing import Any

MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES = 64 * 1024


class ErrorCode(StrEnum):
    """Typed error codes. The wire format uses these snake_case values.

    Keep in sync with shared/include/shared/protocol/errors.h.
    """

    UNKNOWN = "unknown"
    STARS_HISTORY_UNAVAILABLE = "stars_history_unavailable"
    STARS_HISTORY_CURSOR_EXPIRED = "stars_history_cursor_expired"
    SUPPORT_UNAVAILABLE = "support_unavailable"
    INVALID_CREDENTIALS = "invalid_credentials"
    INVALID_SESSION = "invalid_session"
    SESSION_ACTOR_MISMATCH = "session_actor_mismatch"
    UNSUPPORTED_MESSAGE_TYPE = "unsupported_message_type"
    UNKNOWN_CONVERSATION = "unknown_conversation"
    CONVERSATION_ACCESS_DENIED = "conversation_access_denied"
    EMPTY_MESSAGE = "empty_message"
    UNKNOWN_REMOTE_SESSION = "unknown_remote_session"
    UNKNOWN_REQUESTER_DEVICE = "unknown_requester_device"
    UNKNOWN_TARGET_DEVICE = "unknown_target_device"
    REQUESTER_DEVICE_USER_MISMATCH = "requester_device_user_mismatch"
    REQUESTER_DEVICE_SESSION_MISMATCH = "requester_device_session_mismatch"
    DEVICE_ACTION_DENIED = "device_action_denied"
    SELF_REMOTE_SESSION_NOT_ALLOWED = "self_remote_session_not_allowed"
    REMOTE_SESSION_NOT_AWAITING_APPROVAL = "remote_session_not_awaiting_approval"
    REMOTE_APPROVAL_DENIED = "remote_approval_denied"
    REMOTE_REJECTION_DENIED = "remote_rejection_denied"
    REMOTE_CANCEL_DENIED = "remote_cancel_denied"
    REMOTE_TERMINATE_DENIED = "remote_terminate_denied"
    REMOTE_DISCONNECT_DENIED = "remote_disconnect_denied"
    REMOTE_RENDEZVOUS_DENIED = "remote_rendezvous_denied"
    REMOTE_SESSION_ALREADY_TERMINAL = "remote_session_already_terminal"
    REMOTE_SESSION_NOT_ACTIVE = "remote_session_not_active"
    REMOTE_SESSION_NOT_READY_FOR_RENDEZVOUS = "remote_session_not_ready_for_rendezvous"
    REMOTE_INPUT_DENIED = "remote_input_denied"
    UNSUPPORTED_INPUT_KIND = "unsupported_input_kind"
    INVALID_INPUT_PAYLOAD = "invalid_input_payload"
    USERNAME_TAKEN = "username_taken"
    WEAK_PASSWORD = "weak_password"
    DEVICE_ID_TAKEN = "device_id_taken"
    INVALID_REGISTRATION_PAYLOAD = "invalid_registration_payload"
    UNKNOWN_USER = "unknown_user"
    CONVERSATION_PARTICIPANT_ALREADY_PRESENT = "conversation_participant_already_present"
    CONVERSATION_PARTICIPANT_NOT_PRESENT = "conversation_participant_not_present"
    CONVERSATION_TOO_FEW_PARTICIPANTS = "conversation_too_few_participants"
    INVALID_CONVERSATION_KIND = "invalid_conversation_kind"
    CHANNEL_TITLE_REQUIRED = "channel_title_required"
    INVALID_CHANNEL_DESCRIPTION = "invalid_channel_description"
    INVALID_PROFILE_BIO = "invalid_profile_bio"
    INVALID_PROFILE_USERNAME = "invalid_profile_username"
    CHANNEL_POST_FORBIDDEN = "channel_post_forbidden"
    GROUP_SEND_FORBIDDEN = "group_send_forbidden"
    GROUP_SLOW_MODE = "group_slow_mode"
    INVALID_GROUP_POLICY = "invalid_group_policy"
    GROUP_POLICY_CONFLICT = "group_policy_conflict"
    GROUP_PROFILE_CONFLICT = "group_profile_conflict"
    VOICE_PRIVACY_CONFLICT = "voice_privacy_conflict"
    VOICE_MESSAGES_RESTRICTED = "voice_messages_restricted"
    MESSAGES_RESTRICTED = "messages_restricted"
    MESSAGE_PRIVACY_CONFLICT = "message_privacy_conflict"
    MESSAGE_PINS_CONFLICT = "message_pins_conflict"
    MESSAGE_PRIVACY_PREMIUM_REQUIRED = "message_privacy_premium_required"
    INVALID_GROUP_PROFILE = "invalid_group_profile"
    CHANNEL_OWNER_CANNOT_LEAVE = "channel_owner_cannot_leave"
    CHANNEL_NOT_FOUND = "channel_not_found"
    INVALID_CHANNEL_USERNAME = "invalid_channel_username"
    CHANNEL_USERNAME_TAKEN = "channel_username_taken"
    INVITE_INVALID_OR_EXPIRED = "invite_invalid_or_expired"
    INVALID_INVITE_POLICY = "invalid_invite_policy"
    JOIN_REQUEST_NOT_FOUND = "join_request_not_found"
    UNKNOWN_MESSAGE = "unknown_message"
    MESSAGE_EDIT_DENIED = "message_edit_denied"
    MESSAGE_DELETE_DENIED = "message_delete_denied"
    MESSAGE_ALREADY_DELETED = "message_already_deleted"
    INVALID_CHAT_FOLDER = "invalid_chat_folder"
    CHAT_FOLDERS_CONFLICT = "chat_folders_conflict"
    INVALID_ARCHIVE_SETTINGS = "invalid_archive_settings"
    ARCHIVE_SETTINGS_CONFLICT = "archive_settings_conflict"
    NOTIFICATION_RULES_CONFLICT = "notification_rules_conflict"
    NOTIFICATION_TONE_INVALID = "notification_tone_invalid"
    NOTIFICATION_TONE_TOO_BIG = "notification_tone_too_big"
    NOTIFICATION_TONE_TOO_LONG = "notification_tone_too_long"
    NOTIFICATION_TONE_LIMIT = "notification_tone_limit"
    NOTIFICATION_TONE_UNAVAILABLE = "notification_tone_unavailable"
    NOTIFICATION_TONE_NOT_FOUND = "notification_tone_not_found"
    FAVORITE_REACTION_SETTINGS_CONFLICT = "favorite_reaction_settings_conflict"
    REACTION_NOTIFICATION_SETTINGS_CONFLICT = "reaction_notification_settings_conflict"
    SCHEDULE_REPEAT_PREMIUM_REQUIRED = "schedule_repeat_premium_required"
    EMOJI_STATUS_CONFLICT = "emoji_status_conflict"
    QUICK_REPLY_CONFLICT = "quick_reply_conflict"
    QUICK_REPLY_NOT_FOUND = "quick_reply_not_found"
    BUSINESS_HOURS_CONFLICT = "business_hours_conflict"
    BUSINESS_AUTOMATION_CONFLICT = "business_automation_conflict"
    BUSINESS_LINK_CONFLICT = "business_link_conflict"
    BUSINESS_LINK_MISSING = "business_link_missing"
    BUSINESS_INTRO_CONFLICT = "business_intro_conflict"
    BUSINESS_BOTS_CONFLICT = "business_bots_conflict"
    BUSINESS_LOCATION_CONFLICT = "business_location_conflict"
    BIRTHDAY_CONFLICT = "birthday_conflict"
    PRESENCE_PRIVACY_CONFLICT = "presence_privacy_conflict"
    CALL_PRIVACY_CONFLICT = "call_privacy_conflict"
    FORWARD_PRIVACY_CONFLICT = "forward_privacy_conflict"
    PROFILE_PHOTO_PRIVACY_CONFLICT = "profile_photo_privacy_conflict"
    PROFILE_PHOTOS_CONFLICT = "profile_photos_conflict"
    INVALID_PERSONAL_CHANNEL = "invalid_personal_channel"
    GIF_LIBRARY_CONFLICT = "gif_library_conflict"
    GIF_LIBRARY_LIMIT = "gif_library_limit"
    STICKER_LIBRARY_CONFLICT = "sticker_library_conflict"
    STICKER_LIBRARY_LIMIT = "sticker_library_limit"
    PERSONAL_CHANNEL_CONFLICT = "personal_channel_conflict"
    PROFILE_BIO_PRIVACY_CONFLICT = "profile_bio_privacy_conflict"
    GROUP_MEMBER_TAG_CONFLICT = "group_member_tag_conflict"
    STORY_ALBUM_CONFLICT = "story_album_conflict"
    CONTACT_SELF_NOT_ALLOWED = "contact_self_not_allowed"
    CONTACT_ALREADY_ADDED = "contact_already_added"
    CONTACT_NOT_PRESENT = "contact_not_present"
    INVALID_CONTACT_SELECTION = "invalid_contact_selection"
    REPORT_REASON_REQUIRED = "report_reason_required"
    MESSAGE_REPORT_DENIED = "message_report_denied"
    INVALID_REPORT_PAYLOAD = "invalid_report_payload"
    LEAVE_CONFIRMATION_REQUIRED = "leave_confirmation_required"
    CHANNEL_DELETE_CONFIRMATION_REQUIRED = "channel_delete_confirmation_required"
    ATTACHMENT_TOO_LARGE = "attachment_too_large"
    INVALID_ATTACHMENT_PAYLOAD = "invalid_attachment_payload"
    UNKNOWN_ATTACHMENT = "unknown_attachment"
    ATTACHMENT_ACCESS_DENIED = "attachment_access_denied"
    UNKNOWN_UPLOAD = "unknown_upload"
    UPLOAD_TOO_LARGE = "upload_too_large"
    UPLOAD_CHUNK_OUT_OF_ORDER = "upload_chunk_out_of_order"
    UPLOAD_SIZE_MISMATCH = "upload_size_mismatch"
    UPLOAD_LIMIT_REACHED = "upload_limit_reached"
    INVALID_PHONE_NUMBER = "invalid_phone_number"
    PHONE_OTP_RATE_LIMITED = "phone_otp_rate_limited"
    PHONE_OTP_UNAVAILABLE = "phone_otp_unavailable"
    PHONE_OTP_DELIVERY_FAILED = "phone_otp_delivery_failed"
    PHONE_SIGNUP_REQUIRED = "phone_signup_required"
    INVALID_OTP_CODE = "invalid_otp_code"
    OTP_EXPIRED = "otp_expired"
    OTP_ATTEMPTS_EXHAUSTED = "otp_attempts_exhausted"
    INVALID_EMAIL_ADDRESS = "invalid_email_address"
    INVALID_EMAIL_CODE = "invalid_email_code"
    EMAIL_TAKEN = "email_taken"
    EMAIL_REGISTRATION_UNAVAILABLE = "email_registration_unavailable"
    EMAIL_RESET_UNAVAILABLE = "email_reset_unavailable"
    EMAIL_UPDATE_UNAVAILABLE = "email_update_unavailable"
    EMAIL_DELIVERY_FAILED = "email_delivery_failed"
    GROUP_INVITE_RESTRICTED = "group_invite_restricted"
    INVALID_GROUP_INVITE_EXCEPTIONS = "invalid_group_invite_exceptions"
    RATE_LIMITED = "rate_limited"
    TWO_FA_ALREADY_ENABLED = "two_fa_already_enabled"
    TWO_FA_NOT_ENABLED = "two_fa_not_enabled"
    INVALID_TWO_FA_CODE = "invalid_two_fa_code"
    TWO_FA_REQUIRED = "two_fa_required"
    ACCOUNT_DELETE_AUTH_FAILED = "account_delete_auth_failed"
    ACCOUNT_INACTIVITY_CONFLICT = "account_inactivity_conflict"
    BLOCKED_BY_RECIPIENT = "blocked_by_recipient"
    ALREADY_BLOCKED = "already_blocked"
    NOT_BLOCKED = "not_blocked"
    # M102 polls
    NOT_A_POLL = "not_a_poll"
    POLL_CLOSED = "poll_closed"
    POLL_INVALID_OPTION = "poll_invalid_option"
    POLL_TOO_FEW_OPTIONS = "poll_too_few_options"
    POLL_CLOSE_DENIED = "poll_close_denied"
    POLL_VOTER_LIST_CHANGED = "poll_voter_list_changed"
    CHECKLIST_CONFLICT = "checklist_conflict"
    # M103 group permissions + admin roles
    CONVERSATION_PERMISSION_DENIED = "conversation_permission_denied"
    CONVERSATION_OWNER_ROLE_IMMUTABLE = "conversation_owner_role_immutable"
    CONVERSATION_INVALID_ROLE = "conversation_invalid_role"
    # M109 voice / video calls
    UNKNOWN_CALL = "unknown_call"
    CALL_PARTICIPANT_DENIED = "call_participant_denied"
    CALLS_RESTRICTED = "calls_restricted"
    CALL_NOT_RINGING = "call_not_ringing"
    CALL_ALREADY_TERMINAL = "call_already_terminal"
    CONVERSATION_CALL_ALREADY_ACTIVE = "conversation_call_already_active"
    CALL_NOT_ACTIVE = "call_not_active"
    CALL_MEDIA_UNAVAILABLE = "call_media_unavailable"
    CALL_INVALID_KIND = "call_invalid_kind"


_ERROR_MESSAGES: dict[ErrorCode, str] = {
    ErrorCode.STARS_HISTORY_UNAVAILABLE: "Transaction history is unavailable.",
    ErrorCode.STARS_HISTORY_CURSOR_EXPIRED: "Transaction history changed. Reload to continue.",
    ErrorCode.UNKNOWN: "Unknown error.",
    ErrorCode.SUPPORT_UNAVAILABLE: "Support chat is unavailable on this server.",
    ErrorCode.INVALID_CREDENTIALS: "The username or password is invalid.",
    ErrorCode.INVALID_SESSION: "The session id is unknown or has expired.",
    ErrorCode.SESSION_ACTOR_MISMATCH: "The actor user does not own this session.",
    ErrorCode.UNSUPPORTED_MESSAGE_TYPE: "The server does not know how to handle this message type.",
    ErrorCode.UNKNOWN_CONVERSATION: "No conversation matches that id.",
    ErrorCode.CONVERSATION_ACCESS_DENIED: "The sender is not a participant of this conversation.",
    ErrorCode.EMPTY_MESSAGE: "A message cannot be empty.",
    ErrorCode.UNKNOWN_REMOTE_SESSION: "No remote session matches that id.",
    ErrorCode.UNKNOWN_REQUESTER_DEVICE: "The requester device is unknown.",
    ErrorCode.UNKNOWN_TARGET_DEVICE: "The target device is unknown.",
    ErrorCode.REQUESTER_DEVICE_USER_MISMATCH: "Requester device does not belong to the actor user.",
    ErrorCode.REQUESTER_DEVICE_SESSION_MISMATCH: "Requester device does not match the current session.",
    ErrorCode.DEVICE_ACTION_DENIED: "That device cannot be modified by this session.",
    ErrorCode.SELF_REMOTE_SESSION_NOT_ALLOWED: "A user cannot remote-control their own device.",
    ErrorCode.REMOTE_SESSION_NOT_AWAITING_APPROVAL: "Action requires the session to be awaiting approval.",
    ErrorCode.REMOTE_APPROVAL_DENIED: "Only the target user can approve this remote session.",
    ErrorCode.REMOTE_REJECTION_DENIED: "Only the target user can reject this remote session.",
    ErrorCode.REMOTE_CANCEL_DENIED: "Only participants can cancel this remote session.",
    ErrorCode.REMOTE_TERMINATE_DENIED: "Only participants can terminate this remote session.",
    ErrorCode.REMOTE_DISCONNECT_DENIED: "Only participants can mark this remote session disconnected.",
    ErrorCode.REMOTE_RENDEZVOUS_DENIED: "Only participants can request rendezvous info.",
    ErrorCode.REMOTE_SESSION_ALREADY_TERMINAL: "The remote session is already in a terminal state.",
    ErrorCode.REMOTE_SESSION_NOT_ACTIVE: "Action requires the session to be in an active (post-approval) state.",
    ErrorCode.REMOTE_SESSION_NOT_READY_FOR_RENDEZVOUS: "Rendezvous info is only available after approval.",
    ErrorCode.REMOTE_INPUT_DENIED: "Only the requester of an active remote session can inject input events.",
    ErrorCode.UNSUPPORTED_INPUT_KIND: "Unsupported input kind.",
    ErrorCode.INVALID_INPUT_PAYLOAD: "Input payload missing required fields for this kind.",
    ErrorCode.USERNAME_TAKEN: "That username is already registered.",
    ErrorCode.WEAK_PASSWORD: "Password is too short (minimum 8 characters).",
    ErrorCode.DEVICE_ID_TAKEN: "That device_id is already registered.",
    ErrorCode.INVALID_REGISTRATION_PAYLOAD: "Registration payload is missing or malformed.",
    ErrorCode.UNKNOWN_USER: "No user matches that user_id.",
    ErrorCode.CONVERSATION_PARTICIPANT_ALREADY_PRESENT: "That user is already a participant in this conversation.",
    ErrorCode.CONVERSATION_PARTICIPANT_NOT_PRESENT: "That user is not a participant in this conversation.",
    ErrorCode.CONVERSATION_TOO_FEW_PARTICIPANTS: "A conversation must have at least two participants.",
    ErrorCode.INVALID_CONVERSATION_KIND: "Choose a group or channel.",
    ErrorCode.CHANNEL_TITLE_REQUIRED: "Enter a channel title of one to 128 characters.",
    ErrorCode.INVALID_CHANNEL_DESCRIPTION: "Enter a channel description of at most 255 characters.",
    ErrorCode.INVALID_PROFILE_BIO: "Your bio is longer than the allowed limit or contains invalid text.",
    ErrorCode.INVALID_PROFILE_USERNAME: "Use 5 to 32 letters, digits or underscores, starting with a letter.",
    ErrorCode.CHANNEL_POST_FORBIDDEN: "Only the channel owner and administrators can manage posts.",
    ErrorCode.GROUP_SEND_FORBIDDEN: "Group permissions do not allow this type of message.",
    ErrorCode.GROUP_SLOW_MODE: "Slow mode is enabled for this group.",
    ErrorCode.INVALID_GROUP_POLICY: "Choose supported group permissions and a valid slow mode interval.",
    ErrorCode.GROUP_POLICY_CONFLICT: "Permissions changed on another device. Reopen the page to edit the latest settings.",
    ErrorCode.INVALID_GROUP_PROFILE: "Enter a valid group name, description and photo.",
    ErrorCode.GROUP_PROFILE_CONFLICT: "The group profile changed. Reload it before trying again.",
    ErrorCode.GROUP_MEMBER_TAG_CONFLICT: "The member tag changed. Reload it before trying again.",
    ErrorCode.CHANNEL_OWNER_CANNOT_LEAVE: "The owner cannot leave this channel.",
    ErrorCode.CHANNEL_NOT_FOUND: "No public channel has that username.",
    ErrorCode.INVALID_CHANNEL_USERNAME: "Use 5 to 32 letters, digits or underscores starting with a letter.",
    ErrorCode.CHANNEL_USERNAME_TAKEN: "That channel username is already in use.",
    ErrorCode.INVITE_INVALID_OR_EXPIRED: "This invitation is invalid, expired or revoked.",
    ErrorCode.INVALID_INVITE_POLICY: "Choose valid invitation settings.",
    ErrorCode.JOIN_REQUEST_NOT_FOUND: "This join request is no longer pending.",
    ErrorCode.UNKNOWN_MESSAGE: "No message matches that id in this conversation.",
    ErrorCode.MESSAGE_EDIT_DENIED: "Only the original sender can edit this message.",
    ErrorCode.MESSAGE_DELETE_DENIED: "Only the original sender can delete this message.",
    ErrorCode.MESSAGE_ALREADY_DELETED: "That message has already been deleted.",
    ErrorCode.INVALID_CHAT_FOLDER: "Choose a valid chat folder.",
    ErrorCode.CHAT_FOLDERS_CONFLICT: "Your chat folders changed on another device. Reload and try again.",
    ErrorCode.INVALID_ARCHIVE_SETTINGS: "Choose valid archive settings.",
    ErrorCode.ARCHIVE_SETTINGS_CONFLICT: "Your archive settings changed on another device. Reload and try again.",
    ErrorCode.NOTIFICATION_RULES_CONFLICT: "Notification rules changed on another device. Reload and try again.",
    ErrorCode.NOTIFICATION_TONE_INVALID: "Choose a valid short audio file.",
    ErrorCode.NOTIFICATION_TONE_TOO_BIG: "That sound exceeds the notification sound size limit.",
    ErrorCode.NOTIFICATION_TONE_TOO_LONG: "That sound exceeds the notification sound duration limit.",
    ErrorCode.NOTIFICATION_TONE_LIMIT: "Your saved notification sound limit has been reached.",
    ErrorCode.NOTIFICATION_TONE_UNAVAILABLE: "Custom notification sounds are unavailable on this service.",
    ErrorCode.NOTIFICATION_TONE_NOT_FOUND: "That notification sound is unavailable.",
    ErrorCode.FAVORITE_REACTION_SETTINGS_CONFLICT: "Favorite reaction changed on another device. Reload and try again.",
    ErrorCode.REACTION_NOTIFICATION_SETTINGS_CONFLICT: "Notification preferences changed on another device. Reload and try again.",
    ErrorCode.EMOJI_STATUS_CONFLICT: "The status changed on another device. Reload and try again.",
    ErrorCode.BIRTHDAY_CONFLICT: "Your birthday settings changed on another device. Reload and try again.",
    ErrorCode.PRESENCE_PRIVACY_CONFLICT: "Your last seen and online settings changed on another device. Reload and try again.",
    ErrorCode.CALL_PRIVACY_CONFLICT: "Your call privacy settings changed on another device. Reload and try again.",
    ErrorCode.FORWARD_PRIVACY_CONFLICT: "Your forwarded message privacy settings changed on another device. Reload and try again.",
    ErrorCode.PROFILE_PHOTO_PRIVACY_CONFLICT: "Your profile photo privacy settings changed on another device. Reload and try again.",
    ErrorCode.PROFILE_PHOTOS_CONFLICT: "Your profile photos changed on another device. Reload and try again.",
    ErrorCode.INVALID_PERSONAL_CHANNEL: "Select a public broadcast channel you manage.",
    ErrorCode.GIF_LIBRARY_CONFLICT: "Your GIF library changed. Reload and try again.",
    ErrorCode.GIF_LIBRARY_LIMIT: "Remove a saved GIF before adding another one.",
    ErrorCode.STICKER_LIBRARY_CONFLICT: "Your sticker catalogue changed. Reload and try again.",
    ErrorCode.STICKER_LIBRARY_LIMIT: "The sticker library limit has been reached.",
    ErrorCode.PERSONAL_CHANNEL_CONFLICT: "Your personal channel changed on another device. Reload and try again.",
    ErrorCode.PROFILE_BIO_PRIVACY_CONFLICT: "Your bio privacy settings changed on another device. Reload and try again.",
    ErrorCode.VOICE_PRIVACY_CONFLICT: "Your voice message privacy settings changed on another device. Reload and try again.",
    ErrorCode.VOICE_MESSAGES_RESTRICTED: "This person limits who can send them voice and video messages.",
    ErrorCode.MESSAGE_PRIVACY_CONFLICT: "Your message privacy settings changed on another device. Reload and try again.",
    ErrorCode.MESSAGE_PINS_CONFLICT: "Pinned messages changed on another device. Reload and try again.",
    ErrorCode.MESSAGES_RESTRICTED: "This person limits who can send them messages.",
    ErrorCode.MESSAGE_PRIVACY_PREMIUM_REQUIRED: "This message privacy setting requires Premium.",
    ErrorCode.SCHEDULE_REPEAT_PREMIUM_REQUIRED: "Repeating scheduled messages require Premium.",
    ErrorCode.QUICK_REPLY_CONFLICT: "The quick reply changed on another device. Reload it before trying again.",
    ErrorCode.QUICK_REPLY_NOT_FOUND: "This quick reply no longer exists.",
    ErrorCode.BUSINESS_HOURS_CONFLICT: "Your business hours changed on another device. Reload and try again.",
    ErrorCode.BUSINESS_AUTOMATION_CONFLICT: "Your automatic business replies changed on another device. Reload and try again.",
    ErrorCode.BUSINESS_LINK_CONFLICT: "The business chat link changed. Reload it before trying again.",
    ErrorCode.BUSINESS_LINK_MISSING: "This business chat link is no longer available.",
    ErrorCode.BUSINESS_INTRO_CONFLICT: "Your business intro changed on another device. Reload and try again.",
    ErrorCode.BUSINESS_BOTS_CONFLICT: "Business bot settings changed on another device.",
    ErrorCode.BUSINESS_LOCATION_CONFLICT: "Your business location changed on another device. Reload and try again.",
    ErrorCode.STORY_ALBUM_CONFLICT: "The story album changed. Reload it before trying again.",
    ErrorCode.CONTACT_SELF_NOT_ALLOWED: "A user cannot add themselves as a contact.",
    ErrorCode.CONTACT_ALREADY_ADDED: "That user is already in your contact list.",
    ErrorCode.CONTACT_NOT_PRESENT: "That user is not in your contact list.",
    ErrorCode.INVALID_CONTACT_SELECTION: "The selected contacts are invalid. Refresh the list and try again.",
    ErrorCode.REPORT_REASON_REQUIRED: "A report must include a reason.",
    ErrorCode.MESSAGE_REPORT_DENIED: "You can report visible messages written by another account.",
    ErrorCode.INVALID_REPORT_PAYLOAD: "The report details or selected messages are invalid.",
    ErrorCode.LEAVE_CONFIRMATION_REQUIRED: "Leaving a conversation requires confirmation.",
    ErrorCode.CHANNEL_DELETE_CONFIRMATION_REQUIRED: "Deleting a channel requires confirmation.",
    ErrorCode.ATTACHMENT_TOO_LARGE: "Attachment exceeds the maximum allowed size.",
    ErrorCode.INVALID_ATTACHMENT_PAYLOAD: "Attachment payload is missing fields or malformed.",
    ErrorCode.UNKNOWN_ATTACHMENT: "No attachment matches that id.",
    ErrorCode.ATTACHMENT_ACCESS_DENIED: "You are not a participant of the attachment's conversation.",
    ErrorCode.UNKNOWN_UPLOAD: "No active upload session matches that id.",
    ErrorCode.UPLOAD_TOO_LARGE: "Upload exceeds the maximum allowed total size.",
    ErrorCode.UPLOAD_CHUNK_OUT_OF_ORDER: "Upload chunks must arrive in monotonically increasing sequence.",
    ErrorCode.UPLOAD_SIZE_MISMATCH: "Stitched chunk total does not match the declared upload size.",
    ErrorCode.UPLOAD_LIMIT_REACHED: "Maximum concurrent uploads per user reached.",
    ErrorCode.INVALID_PHONE_NUMBER: "Phone number is missing or not in E.164 format.",
    ErrorCode.PHONE_OTP_RATE_LIMITED: "Too many OTP requests for this phone number; wait before retrying.",
    ErrorCode.PHONE_OTP_UNAVAILABLE: "SMS sign-in is unavailable on this server.",
    ErrorCode.PHONE_OTP_DELIVERY_FAILED: "Could not send the SMS code. Wait before requesting another code.",
    ErrorCode.PHONE_SIGNUP_REQUIRED: "Enter your name to create your account.",
    ErrorCode.INVALID_OTP_CODE: "OTP code does not match the most recent issued code.",
    ErrorCode.OTP_EXPIRED: "OTP code has expired; request a new one.",
    ErrorCode.OTP_ATTEMPTS_EXHAUSTED: "Too many OTP verification attempts; request a new code.",
    ErrorCode.INVALID_EMAIL_ADDRESS: "Enter a valid email address.",
    ErrorCode.INVALID_EMAIL_CODE: "The email code is incorrect or expired. Request a new code if needed.",
    ErrorCode.EMAIL_TAKEN: "This email already has an account. Sign in instead.",
    ErrorCode.EMAIL_REGISTRATION_UNAVAILABLE: "Email registration is unavailable on this server.",
    ErrorCode.EMAIL_RESET_UNAVAILABLE: "Password reset by email is unavailable on this server.",
    ErrorCode.EMAIL_UPDATE_UNAVAILABLE: "Email changes are unavailable on this server.",
    ErrorCode.EMAIL_DELIVERY_FAILED: "Could not send the verification email. Wait before retrying.",
    ErrorCode.GROUP_INVITE_RESTRICTED: "A selected account does not allow this group invitation.",
    ErrorCode.INVALID_GROUP_INVITE_EXCEPTIONS: "Choose existing accounts and put each account in only one exception list.",
    ErrorCode.RATE_LIMITED: "Too many requests for this session; slow down and retry.",
    ErrorCode.TWO_FA_ALREADY_ENABLED: "Two-factor authentication is already enabled for this account.",
    ErrorCode.TWO_FA_NOT_ENABLED: "Two-factor authentication is not enabled for this account.",
    ErrorCode.INVALID_TWO_FA_CODE: "TOTP code does not match; check the authenticator app and retry.",
    ErrorCode.TWO_FA_REQUIRED: "Two-factor authentication is required; include two_fa_code on login.",
    ErrorCode.ACCOUNT_DELETE_AUTH_FAILED: "Account delete must be confirmed with the current password (and TOTP if 2FA is enabled).",
    ErrorCode.ACCOUNT_INACTIVITY_CONFLICT: "The inactivity period changed on another device. Reload it and try again.",
    ErrorCode.BLOCKED_BY_RECIPIENT: "The recipient has blocked you; the message was not delivered.",
    ErrorCode.ALREADY_BLOCKED: "That user is already on your block list.",
    ErrorCode.NOT_BLOCKED: "That user is not on your block list.",
    ErrorCode.NOT_A_POLL: "That message is not a poll; vote/close are not applicable.",
    ErrorCode.POLL_CLOSED: "Voting on this poll has been closed by the author.",
    ErrorCode.POLL_INVALID_OPTION: "The selected option index is out of range for this poll.",
    ErrorCode.POLL_TOO_FEW_OPTIONS: "A poll must have at least two options.",
    ErrorCode.POLL_CLOSE_DENIED: "Only the poll author can close the poll.",
    ErrorCode.POLL_VOTER_LIST_CHANGED: "The poll results changed. Reopen the voter list to see the latest votes.",
    ErrorCode.CHECKLIST_CONFLICT: "The checklist changed on another device. Reload it before trying again.",
    ErrorCode.CONVERSATION_PERMISSION_DENIED: "Your role in this conversation does not allow that action.",
    ErrorCode.CONVERSATION_OWNER_ROLE_IMMUTABLE: "The conversation owner's role cannot be changed.",
    ErrorCode.CONVERSATION_INVALID_ROLE: "Role must be one of: owner, admin, member.",
    ErrorCode.UNKNOWN_CALL: "No call matches that call_id.",
    ErrorCode.CALL_PARTICIPANT_DENIED: "Only the caller or callee may act on this call.",
    ErrorCode.CALLS_RESTRICTED: "This person limits who can call them.",
    ErrorCode.CALL_NOT_RINGING: "This call is not in a ringing state.",
    ErrorCode.CALL_ALREADY_TERMINAL: "This call is already in a terminal state.",
    ErrorCode.CONVERSATION_CALL_ALREADY_ACTIVE: "Join the call already active in this chat.",
    ErrorCode.CALL_NOT_ACTIVE: "This call is not in an active (accepted) state.",
    ErrorCode.CALL_MEDIA_UNAVAILABLE: "This service has no reachable call relay configured.",
    ErrorCode.CALL_INVALID_KIND: "Call kind must be 'audio' or 'video'.",
}


def error_message(code: ErrorCode) -> str:
    return _ERROR_MESSAGES.get(code, "Unknown error.")


class ServiceError(ValueError):
    """Raised by services to signal a typed error outcome.

    The dispatch layer turns this into a typed ERROR response payload.
    """

    def __init__(self, code: ErrorCode, message: str | None = None) -> None:
        self.code = code
        self.human_message = message or error_message(code)
        super().__init__(code.value)


class MessageType(StrEnum):
    LOGIN_REQUEST = "login_request"
    LOGIN_RESPONSE = "login_response"
    EMAIL_REGISTRATION_CODE_REQUEST = "email_registration_code_request"
    EMAIL_REGISTRATION_CODE_RESPONSE = "email_registration_code_response"
    EMAIL_PASSWORD_RESET_CODE_REQUEST = "email_password_reset_code_request"
    EMAIL_PASSWORD_RESET_CODE_RESPONSE = "email_password_reset_code_response"
    EMAIL_PASSWORD_RESET_REQUEST = "email_password_reset_request"
    EMAIL_PASSWORD_RESET_RESPONSE = "email_password_reset_response"
    EMAIL_ADDRESS_UPDATE_CODE_REQUEST = "email_address_update_code_request"
    EMAIL_ADDRESS_UPDATE_CODE_RESPONSE = "email_address_update_code_response"
    EMAIL_ADDRESS_UPDATE_REQUEST = "email_address_update_request"
    EMAIL_ADDRESS_UPDATE_RESPONSE = "email_address_update_response"
    REGISTER_REQUEST = "register_request"
    REGISTER_RESPONSE = "register_response"
    SESSION_END_REQUEST = "session_end_request"
    SESSION_END_RESPONSE = "session_end_response"
    SESSION_INFO_REQUEST = "session_info_request"
    SESSION_INFO_RESPONSE = "session_info_response"
    PROFILE_GET_REQUEST = "profile_get_request"
    PROFILE_UPDATE_REQUEST = "profile_update_request"
    PROFILE_NAME_PARTS_UPDATE_REQUEST = "profile_name_parts_update_request"
    PROFILE_BIO_UPDATE_REQUEST = "profile_bio_update_request"
    PROFILE_USERNAME_CHECK_REQUEST = "profile_username_check_request"
    PROFILE_USERNAME_CHECK_RESPONSE = "profile_username_check_response"
    PROFILE_USERNAME_UPDATE_REQUEST = "profile_username_update_request"
    PROFILE_RESPONSE = "profile_response"
    USER_SEARCH_REQUEST = "user_search_request"
    USER_SEARCH_RESPONSE = "user_search_response"
    PRESENCE_UPDATE = "presence_update"  # fanned out by presence service on transitions
    PRESENCE_QUERY_REQUEST = "presence_query_request"
    PRESENCE_QUERY_RESPONSE = "presence_query_response"
    HEARTBEAT_PING = "heartbeat_ping"
    HEARTBEAT_ACK = "heartbeat_ack"
    CONVERSATION_SYNC = "conversation_sync"
    CONVERSATION_CREATE = "conversation_create"
    CONVERSATION_CREATE_WITH_AVATAR = "conversation_create_with_avatar"
    CONVERSATION_OPEN_DIRECT_REQUEST = "conversation_open_direct_request"
    SUPPORT_CHAT_REQUEST = "support_chat_request"
    SAVED_MESSAGES_HISTORY_UPDATE_REQUEST = "saved_messages_history_update_request"
    SAVED_MESSAGES_HISTORY_UPDATED = "saved_messages_history_updated"
    SAVED_MESSAGES_GROUPS_REQUEST = "saved_messages_groups_request"
    SAVED_MESSAGES_GROUPS_RESPONSE = "saved_messages_groups_response"
    SAVED_MESSAGES_GROUP_HISTORY_REQUEST = "saved_messages_group_history_request"
    SAVED_MESSAGES_GROUP_HISTORY_RESPONSE = "saved_messages_group_history_response"
    CONVERSATION_HISTORY_UPDATE_REQUEST = "conversation_history_update_request"
    CONVERSATION_HISTORY_UPDATED = "conversation_history_updated"
    CHANNEL_DELETE_REQUEST = "channel_delete_request"
    AUTO_DELETE_REQUEST = "auto_delete_request"
    AUTO_DELETE_RESPONSE = "auto_delete_response"
    GROUP_POLICY_REQUEST = "group_policy_request"
    GROUP_MEMBER_TAGS_REQUEST = "group_member_tags_request"
    GROUP_MEMBER_TAGS_RESPONSE = "group_member_tags_response"
    GROUP_POLICY_RESPONSE = "group_policy_response"
    GROUP_PROFILE_UPDATE_REQUEST = "group_profile_update_request"
    CONVERSATION_ADD_PARTICIPANT = "conversation_add_participant"
    CONVERSATION_ACCESS_REVOKED = "conversation_access_revoked"
    CHANNEL_LOOKUP_REQUEST = "channel_lookup_request"
    CHANNEL_LOOKUP_RESPONSE = "channel_lookup_response"
    CHANNEL_JOIN_REQUEST = "channel_join_request"
    CHANNEL_USERNAME_UPDATE_REQUEST = "channel_username_update_request"
    CHANNEL_PROFILE_UPDATE_REQUEST = "channel_profile_update_request"
    CHANNEL_TRANSFER_OWNER_REQUEST = "channel_transfer_owner_request"
    INVITE_LINK_SOURCE_REQUEST = "invite_link_source_request"
    INVITE_LINK_SOURCE_RESPONSE = "invite_link_source_response"
    INVITE_LINK_PRIMARY_REQUEST = "invite_link_primary_request"
    INVITE_LINK_PRIMARY_RESPONSE = "invite_link_primary_response"
    INVITE_LINK_CREATE_REQUEST = "invite_link_create_request"
    INVITE_LINK_CREATE_RESPONSE = "invite_link_create_response"
    INVITE_LINK_REVOKE_REQUEST = "invite_link_revoke_request"
    INVITE_LINK_REVOKE_RESPONSE = "invite_link_revoke_response"
    INVITE_LINK_LIST_REQUEST = "invite_link_list_request"
    INVITE_LINK_LIST_RESPONSE = "invite_link_list_response"
    INVITE_LINK_REDEEM_REQUEST = "invite_link_redeem_request"
    INVITE_LINK_REDEEM_RESPONSE = "invite_link_redeem_response"
    JOIN_REQUEST_LIST_REQUEST = "join_request_list_request"
    JOIN_REQUEST_LIST_RESPONSE = "join_request_list_response"
    JOIN_REQUEST_RESOLVE_REQUEST = "join_request_resolve_request"
    JOIN_REQUEST_RESOLVE_RESPONSE = "join_request_resolve_response"
    CONVERSATION_REMOVE_PARTICIPANT = "conversation_remove_participant"
    CONVERSATION_UPDATED = "conversation_updated"
    MESSAGE_SEND = "message_send"
    MESSAGE_SEND_FORMATTED = "message_send_formatted"
    MESSAGE_TEXT_PREFLIGHT_REQUEST = "message_text_preflight_request"
    MESSAGE_TEXT_PREFLIGHT_RESPONSE = "message_text_preflight_response"
    MESSAGE_PHOTO_PREFLIGHT_REQUEST = "message_photo_preflight_request"
    MESSAGE_PHOTO_PREFLIGHT_RESPONSE = "message_photo_preflight_response"
    SCHEDULED_MESSAGES_LIST_REQUEST = "scheduled_messages_list_request"
    SCHEDULED_MESSAGES_RESPONSE = "scheduled_messages_response"
    SCHEDULED_MESSAGE_RESCHEDULE_REQUEST = "scheduled_message_reschedule_request"
    SCHEDULED_MESSAGE_SEND_NOW_REQUEST = "scheduled_message_send_now_request"
    MESSAGE_DELIVER = "message_deliver"
    SERVICE_COMMAND = "service_command"
    MESSAGE_READ = "message_read"
    MESSAGE_READ_UPDATE = "message_read_update"
    MESSAGE_MEDIA_READ = "message_media_read"
    MESSAGE_MEDIA_READ_UPDATE = "message_media_read_update"
    MESSAGE_MENTIONS_READ_REQUEST = "message_mentions_read_request"
    MESSAGE_MENTIONS_READ_RESPONSE = "message_mentions_read_response"
    CONVERSATION_MENTIONS_UPDATED = "conversation_mentions_updated"
    MESSAGE_EDIT = "message_edit"
    MESSAGE_EDIT_FORMATTED = "message_edit_formatted"
    MESSAGE_EDITED = "message_edited"
    MESSAGE_DELETE = "message_delete"
    MESSAGE_DELETED = "message_deleted"
    MESSAGE_DELETE_BATCH_REQUEST = "message_delete_batch_request"
    MESSAGE_DELETE_BATCH_RESPONSE = "message_delete_batch_response"
    MESSAGE_FORWARD = "message_forward"
    MESSAGE_REACTION = "message_reaction"
    MESSAGE_REACTION_UPDATED = "message_reaction_updated"
    MESSAGE_PIN = "message_pin"
    MESSAGE_PIN_SCOPED_REQUEST = "message_pin_scoped_request"
    MESSAGE_PIN_NOTIFY_REQUEST = "message_pin_notify_request"
    MESSAGE_PINS_REQUEST = "message_pins_request"
    MESSAGE_PINS_RESPONSE = "message_pins_response"
    MESSAGE_PINS_CLEAR_REQUEST = "message_pins_clear_request"
    MESSAGE_PINS_CLEAR_RESPONSE = "message_pins_clear_response"
    MESSAGE_PIN_UPDATED = "message_pin_updated"
    # M146: client-driven typing presence pulse. Client sends one with
    # is_typing=true while composing (debounced ~2s) and one with
    # is_typing=false on send/blur. Server fans out to every other
    # conversation participant; clients render via TypingIndicator
    # with a 5s local decay so a missed STOP doesn't leave the dots
    # spinning forever.
    TYPING_PULSE = "typing_pulse"
    MESSAGE_SEARCH_REQUEST = "message_search_request"
    MESSAGE_SEARCH_RESPONSE = "message_search_response"
    MESSAGE_SEND_ATTACHMENT = "message_send_attachment"
    MESSAGE_SEND_CONTACT_ONCE = "message_send_contact_once"
    MESSAGE_SEND_CONTACT = "message_send_contact"
    ATTACHMENT_FETCH_REQUEST = "attachment_fetch_request"
    ATTACHMENT_FETCH_RESPONSE = "attachment_fetch_response"
    ATTACHMENT_FETCH_CHUNK_REQUEST = "attachment_fetch_chunk_request"
    ATTACHMENT_FETCH_CHUNK_RESPONSE = "attachment_fetch_chunk_response"
    DEVICE_LIST_REQUEST = "device_list_request"
    DEVICE_LIST_RESPONSE = "device_list_response"
    DEVICE_REVOKE_REQUEST = "device_revoke_request"
    SESSION_CALL_SETTINGS_GET_REQUEST = "session_call_settings_get_request"
    SESSION_CALL_SETTINGS_UPDATE_REQUEST = "session_call_settings_update_request"
    SESSION_CALL_SETTINGS = "session_call_settings"
    LANGUAGES_GET_REQUEST = "languages_get_request"
    PUBLIC_LANGUAGES_GET_REQUEST = "public_languages_get_request"
    PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST = "public_language_suggestion_get_request"
    PUBLIC_LANGUAGES = "public_languages"
    PUBLIC_LANGUAGE_PACK_GET_REQUEST = "public_language_pack_get_request"
    PUBLIC_LANGUAGE_PACK = "public_language_pack"
    LANGUAGES = "languages"
    LANGUAGE_PACK_GET_REQUEST = "language_pack_get_request"
    LANGUAGE_PACK = "language_pack"
    LANGUAGE_PACK_DIFFERENCE_REQUEST = "language_pack_difference_request"
    LANGUAGE_PACK_DIFFERENCE = "language_pack_difference"
    SESSION_ENDED = "session_ended"
    DEVICE_TRUST_UPDATE_REQUEST = "device_trust_update_request"
    CONTACT_ADD = "contact_add"
    CONTACT_REMOVE = "contact_remove"
    CONTACT_REMOVE_MANY = "contact_remove_many"
    CONTACT_EDIT = "contact_edit"
    CONTACTS_CHANGED = "contacts_changed"
    STORY_FEED_CHANGED = "story_feed_changed"
    CONTACT_SHARE_REQUEST = "contact_share_request"
    CONTACT_SHARE_RESPONSE = "contact_share_response"
    CONTACT_LIST_REQUEST = "contact_list_request"
    CONTACT_LIST_RESPONSE = "contact_list_response"
    ACCOUNT_SETTINGS_GET_REQUEST = "account_settings_get_request"
    ACCOUNT_SETTINGS_UPDATE_REQUEST = "account_settings_update_request"
    GROUP_INVITE_PRIVACY_UPDATE_REQUEST = "group_invite_privacy_update_request"
    VOICE_PRIVACY_GET_REQUEST = "voice_privacy_get_request"
    VOICE_PRIVACY_SET_REQUEST = "voice_privacy_set_request"
    VOICE_PRIVACY_RESPONSE = "voice_privacy_response"
    VOICE_PRIVACY_CHANGED = "voice_privacy_changed"
    ACCOUNT_SETTINGS_RESPONSE = "account_settings_response"
    CHAT_FOLDERS_GET_REQUEST = "chat_folders_get_request"
    CHAT_FOLDERS_UPDATE_REQUEST = "chat_folders_update_request"
    CHAT_FOLDERS_RESPONSE = "chat_folders_response"
    ARCHIVE_SETTINGS_GET_REQUEST = "archive_settings_get_request"
    NOTIFICATION_ACTOR_POLICY_REQUEST = "notification_actor_policy_request"
    NOTIFICATION_ACTOR_POLICY_RESPONSE = "notification_actor_policy_response"
    NOTIFICATION_RULES_GET_REQUEST = "notification_rules_get_request"
    NOTIFICATION_RULES_UPDATE_REQUEST = "notification_rules_update_request"
    NOTIFICATION_RULES_RESPONSE = "notification_rules_response"
    NOTIFICATION_RULES_CHANGED = "notification_rules_changed"
    NOTIFICATION_TONES_LIST_REQUEST = "notification_tones_list_request"
    NOTIFICATION_TONE_UPLOAD_REQUEST = "notification_tone_upload_request"
    NOTIFICATION_TONE_GET_REQUEST = "notification_tone_get_request"
    NOTIFICATION_TONE_DELETE_REQUEST = "notification_tone_delete_request"
    NOTIFICATION_TONE_SAVE_REQUEST = "notification_tone_save_request"
    NOTIFICATION_TONES_RESPONSE = "notification_tones_response"
    NOTIFICATION_TONE_RESPONSE = "notification_tone_response"
    NOTIFICATION_TONES_CHANGED = "notification_tones_changed"
    FAVORITE_REACTION_SETTINGS_GET_REQUEST = "favorite_reaction_settings_get_request"
    FAVORITE_REACTION_SETTINGS_UPDATE_REQUEST = "favorite_reaction_settings_update_request"
    FAVORITE_REACTION_SETTINGS_RESPONSE = "favorite_reaction_settings_response"
    FAVORITE_REACTION_SETTINGS_CHANGED = "favorite_reaction_settings_changed"
    REACTION_NOTIFICATION_SETTINGS_GET_REQUEST = "reaction_notification_settings_get_request"
    REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST = "reaction_notification_settings_update_request"
    REACTION_NOTIFICATION_SETTINGS_RESPONSE = "reaction_notification_settings_response"
    REACTION_NOTIFICATION_SETTINGS_CHANGED = "reaction_notification_settings_changed"
    NOTIFICATION_ACTIVITY_LIST_REQUEST = "notification_activity_list_request"
    NOTIFICATION_ACTIVITY_GET_REQUEST = "notification_activity_get_request"
    NOTIFICATION_ACTIVITY_READ_REQUEST = "notification_activity_read_request"
    NOTIFICATION_ACTIVITY_RESPONSE = "notification_activity_response"
    NOTIFICATION_ACTIVITY_CHANGED = "notification_activity_changed"
    ARCHIVE_SETTINGS_UPDATE_REQUEST = "archive_settings_update_request"
    ARCHIVE_SETTINGS_RESPONSE = "archive_settings_response"
    CONVERSATION_PREFERENCES_CHANGED = "conversation_preferences_changed"
    ACCOUNT_FEATURES_GET_REQUEST = "account_features_get_request"
    STARS_HISTORY_REQUEST = "stars_history_request"
    STARS_RECEIPT_REQUEST = "stars_receipt_request"
    ACCOUNT_FEATURES_UPDATE_REQUEST = "account_features_update_request"
    EMOJI_STATUS_GET_REQUEST = "emoji_status_get_request"
    EMOJI_STATUS_CATALOG_REQUEST = "emoji_status_catalog_request"
    EMOJI_STATUS_CATALOG_RESPONSE = "emoji_status_catalog_response"
    EMOJI_STATUS_SET_REQUEST = "emoji_status_set_request"
    EMOJI_STATUS_DOCUMENT_SET_REQUEST = "emoji_status_document_set_request"
    EMOJI_STATUS_COLLECTIBLE_SET_REQUEST = "emoji_status_collectible_set_request"
    EMOJI_STATUS_RESPONSE = "emoji_status_response"
    EMOJI_STATUS_CHANGED = "emoji_status_changed"
    PEER_EMOJI_STATUS_CHANGED = "peer_emoji_status_changed"
    QUICK_REPLIES_LIST_REQUEST = "quick_replies_list_request"
    QUICK_REPLIES_LIST_RESPONSE = "quick_replies_list_response"
    QUICK_REPLY_GET_REQUEST = "quick_reply_get_request"
    QUICK_REPLY_UPDATE_REQUEST = "quick_reply_update_request"
    QUICK_REPLY_RESPONSE = "quick_reply_response"
    QUICK_REPLY_SEND_REQUEST = "quick_reply_send_request"
    QUICK_REPLY_SEND_RESPONSE = "quick_reply_send_response"
    QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST = "quick_reply_photo_upload_init_request"
    QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST = "quick_reply_photo_upload_complete_request"
    QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST = "quick_reply_photo_batch_upload_init_request"
    QUICK_REPLY_PHOTO_BATCH_UPLOAD_COMPLETE_REQUEST = "quick_reply_photo_batch_upload_complete_request"
    QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST = "quick_reply_photo_album_upload_init_request"
    QUICK_REPLY_PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST = "quick_reply_photo_album_upload_complete_request"
    QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST = "quick_reply_file_upload_init_request"
    QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST = "quick_reply_file_upload_complete_request"
    QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST = "quick_reply_voice_upload_init_request"
    QUICK_REPLY_VOICE_UPLOAD_COMPLETE_REQUEST = "quick_reply_voice_upload_complete_request"
    QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST = "quick_reply_video_note_upload_init_request"
    QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST = "quick_reply_video_note_upload_complete_request"
    BUSINESS_HOURS_GET_REQUEST = "business_hours_get_request"
    BUSINESS_HOURS_UPDATE_REQUEST = "business_hours_update_request"
    BUSINESS_HOURS_RESPONSE = "business_hours_response"
    BUSINESS_HOURS_CHANGED = "business_hours_changed"
    BUSINESS_AUTOMATION_GET_REQUEST = "business_automation_get_request"
    BUSINESS_AUTOMATION_UPDATE_REQUEST = "business_automation_update_request"
    BUSINESS_AUTOMATION_RESPONSE = "business_automation_response"
    BUSINESS_AUTOMATION_CHANGED = "business_automation_changed"
    BUSINESS_LINKS_GET_REQUEST = "business_links_get_request"
    BUSINESS_LINK_MUTATE_REQUEST = "business_link_mutate_request"
    BUSINESS_LINKS_RESPONSE = "business_links_response"
    BUSINESS_LINKS_CHANGED = "business_links_changed"
    BUSINESS_LINK_RESOLVE_REQUEST = "business_link_resolve_request"
    BUSINESS_LINK_RESOLVE_RESPONSE = "business_link_resolve_response"
    BUSINESS_INTRO_GET_REQUEST = "business_intro_get_request"
    BUSINESS_INTRO_UPDATE_REQUEST = "business_intro_update_request"
    BUSINESS_INTRO_RESPONSE = "business_intro_response"
    BUSINESS_INTRO_CHANGED = "business_intro_changed"
    BUSINESS_BOTS_GET_REQUEST = "business_bots_get_request"
    BUSINESS_BOTS_LOOKUP_REQUEST = "business_bots_lookup_request"
    BUSINESS_BOTS_UPDATE_REQUEST = "business_bots_update_request"
    BUSINESS_BOTS_RESPONSE = "business_bots_response"
    BUSINESS_BOTS_LOOKUP_RESPONSE = "business_bots_lookup_response"
    BUSINESS_BOTS_CHANGED = "business_bots_changed"
    BUSINESS_BOT_CHAT_GET_REQUEST = "business_bot_chat_get_request"
    BUSINESS_BOT_CHAT_UPDATE_REQUEST = "business_bot_chat_update_request"
    BUSINESS_BOT_CHAT_RESPONSE = "business_bot_chat_response"
    BUSINESS_BOT_CHAT_CHANGED = "business_bot_chat_changed"
    BUSINESS_BOT_CONNECTIONS_REQUEST = "business_bot_connections_request"
    BUSINESS_BOT_CONNECTIONS_RESPONSE = "business_bot_connections_response"
    BUSINESS_BOT_EVENTS_REQUEST = "business_bot_events_request"
    BUSINESS_BOT_EVENTS_RESPONSE = "business_bot_events_response"
    BUSINESS_BOT_PHOTO_EVENTS_REQUEST = "business_bot_photo_events_request"
    BUSINESS_BOT_PHOTO_EVENTS_RESPONSE = "business_bot_photo_events_response"
    BUSINESS_BOT_PHOTO_CHUNK_REQUEST = "business_bot_photo_chunk_request"
    BUSINESS_BOT_PHOTO_CHUNK_RESPONSE = "business_bot_photo_chunk_response"
    BUSINESS_BOT_FILE_EVENTS_REQUEST = "business_bot_file_events_request"
    BUSINESS_BOT_FILE_EVENTS_RESPONSE = "business_bot_file_events_response"
    BUSINESS_BOT_FILE_CHUNK_REQUEST = "business_bot_file_chunk_request"
    BUSINESS_BOT_FILE_CHUNK_RESPONSE = "business_bot_file_chunk_response"
    BUSINESS_BOT_VOICE_EVENTS_REQUEST = "business_bot_voice_events_request"
    BUSINESS_BOT_VOICE_EVENTS_RESPONSE = "business_bot_voice_events_response"
    BUSINESS_BOT_VOICE_CHUNK_REQUEST = "business_bot_voice_chunk_request"
    BUSINESS_BOT_VOICE_CHUNK_RESPONSE = "business_bot_voice_chunk_response"
    BUSINESS_BOT_MUSIC_EVENTS_REQUEST = "business_bot_music_events_request"
    BUSINESS_BOT_MUSIC_EVENTS_RESPONSE = "business_bot_music_events_response"
    BUSINESS_BOT_MUSIC_CHUNK_REQUEST = "business_bot_music_chunk_request"
    BUSINESS_BOT_MUSIC_CHUNK_RESPONSE = "business_bot_music_chunk_response"
    BUSINESS_BOT_VIDEO_EVENTS_REQUEST = "business_bot_video_events_request"
    BUSINESS_BOT_VIDEO_NOTE_EVENTS_REQUEST = "business_bot_video_note_events_request"
    BUSINESS_BOT_ANIMATION_EVENTS_REQUEST = "business_bot_animation_events_request"
    BUSINESS_BOT_STICKER_EVENTS_REQUEST = "business_bot_sticker_events_request"
    BUSINESS_BOT_EDIT_EVENTS_REQUEST = "business_bot_edit_events_request"
    BUSINESS_BOT_EDIT_EVENTS_RESPONSE = "business_bot_edit_events_response"
    BUSINESS_BOT_DELETION_EVENTS_REQUEST = "business_bot_deletion_events_request"
    BUSINESS_BOT_DELETION_EVENTS_RESPONSE = "business_bot_deletion_events_response"
    BUSINESS_BOT_MEDIA_DELETION_EVENTS_REQUEST = "business_bot_media_deletion_events_request"
    BUSINESS_BOT_MEDIA_DELETION_EVENTS_RESPONSE = "business_bot_media_deletion_events_response"
    BUSINESS_BOT_VIDEO_EVENTS_RESPONSE = "business_bot_video_events_response"
    BUSINESS_BOT_VIDEO_NOTE_EVENTS_RESPONSE = "business_bot_video_note_events_response"
    BUSINESS_BOT_ANIMATION_EVENTS_RESPONSE = "business_bot_animation_events_response"
    BUSINESS_BOT_STICKER_EVENTS_RESPONSE = "business_bot_sticker_events_response"
    BUSINESS_BOT_VIDEO_CHUNK_REQUEST = "business_bot_video_chunk_request"
    BUSINESS_BOT_VIDEO_NOTE_CHUNK_REQUEST = "business_bot_video_note_chunk_request"
    BUSINESS_BOT_ANIMATION_CHUNK_REQUEST = "business_bot_animation_chunk_request"
    BUSINESS_BOT_STICKER_CHUNK_REQUEST = "business_bot_sticker_chunk_request"
    BUSINESS_BOT_VIDEO_CHUNK_RESPONSE = "business_bot_video_chunk_response"
    BUSINESS_BOT_VIDEO_NOTE_CHUNK_RESPONSE = "business_bot_video_note_chunk_response"
    BUSINESS_BOT_ANIMATION_CHUNK_RESPONSE = "business_bot_animation_chunk_response"
    BUSINESS_BOT_STICKER_CHUNK_RESPONSE = "business_bot_sticker_chunk_response"
    BUSINESS_BOT_REPLY_REQUEST = "business_bot_reply_request"
    BUSINESS_BOT_REPLY_RESPONSE = "business_bot_reply_response"
    BUSINESS_BOT_SET_USERNAME_REQUEST = "business_bot_set_username_request"
    BUSINESS_BOT_SET_USERNAME_RESPONSE = "business_bot_set_username_response"
    BUSINESS_BOT_SET_PHOTO_REQUEST = "business_bot_set_photo_request"
    BUSINESS_BOT_SET_PHOTO_RESPONSE = "business_bot_set_photo_response"
    BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST = "business_bot_set_public_photo_request"
    BUSINESS_BOT_SET_PUBLIC_PHOTO_RESPONSE = "business_bot_set_public_photo_response"
    BUSINESS_BOT_SET_BIO_REQUEST = "business_bot_set_bio_request"
    BUSINESS_BOT_SET_BIO_RESPONSE = "business_bot_set_bio_response"
    BUSINESS_BOT_SET_NAME_REQUEST = "business_bot_set_name_request"
    BUSINESS_BOT_SET_NAME_RESPONSE = "business_bot_set_name_response"
    BUSINESS_BOT_MARK_READ_REQUEST = "business_bot_mark_read_request"
    BUSINESS_BOT_MARK_READ_RESPONSE = "business_bot_mark_read_response"
    BUSINESS_BOT_DELETE_MESSAGES_REQUEST = "business_bot_delete_messages_request"
    BUSINESS_BOT_DELETE_MESSAGES_RESPONSE = "business_bot_delete_messages_response"
    BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST = "business_bot_delete_received_messages_request"
    BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_RESPONSE = "business_bot_delete_received_messages_response"
    BUSINESS_BOT_CONNECTION_CHANGED = "business_bot_connection_changed"
    BUSINESS_LOCATION_GET_REQUEST = "business_location_get_request"
    BUSINESS_LOCATION_UPDATE_REQUEST = "business_location_update_request"
    BUSINESS_LOCATION_RESPONSE = "business_location_response"
    BUSINESS_LOCATION_CHANGED = "business_location_changed"
    BIRTHDAY_GET_REQUEST = "birthday_get_request"
    BIRTHDAY_UPDATE_REQUEST = "birthday_update_request"
    BIRTHDAY_RESPONSE = "birthday_response"
    BIRTHDAY_CHANGED = "birthday_changed"
    PRESENCE_PRIVACY_GET_REQUEST = "presence_privacy_get_request"
    PRESENCE_PRIVACY_UPDATE_REQUEST = "presence_privacy_update_request"
    PRESENCE_PRIVACY_RESPONSE = "presence_privacy_response"
    PRESENCE_PRIVACY_CHANGED = "presence_privacy_changed"
    PRIVATE_READ_TIME_REQUEST = "private_read_time_request"
    PRIVATE_READ_TIME_RESPONSE = "private_read_time_response"
    CALL_PRIVACY_GET_REQUEST = "call_privacy_get_request"
    CALL_PRIVACY_UPDATE_REQUEST = "call_privacy_update_request"
    CALL_PRIVACY_RESPONSE = "call_privacy_response"
    CALL_PRIVACY_CHANGED = "call_privacy_changed"
    FORWARD_PRIVACY_GET_REQUEST = "forward_privacy_get_request"
    FORWARD_PRIVACY_UPDATE_REQUEST = "forward_privacy_update_request"
    FORWARD_PRIVACY_RESPONSE = "forward_privacy_response"
    FORWARD_PRIVACY_CHANGED = "forward_privacy_changed"
    PROFILE_PHOTO_PRIVACY_GET_REQUEST = "profile_photo_privacy_get_request"
    PROFILE_PHOTO_PRIVACY_UPDATE_REQUEST = "profile_photo_privacy_update_request"
    PROFILE_PHOTO_PRIVACY_RESPONSE = "profile_photo_privacy_response"
    PROFILE_PHOTO_PRIVACY_CHANGED = "profile_photo_privacy_changed"
    PEER_PROFILE_PHOTO_CHANGED = "peer_profile_photo_changed"
    PROFILE_BIO_PRIVACY_GET_REQUEST = "profile_bio_privacy_get_request"
    PROFILE_BIO_PRIVACY_UPDATE_REQUEST = "profile_bio_privacy_update_request"
    PROFILE_BIO_PRIVACY_RESPONSE = "profile_bio_privacy_response"
    PROFILE_BIO_PRIVACY_CHANGED = "profile_bio_privacy_changed"
    PEER_PROFILE_BIO_CHANGED = "peer_profile_bio_changed"
    PEER_PROFILE_USERNAME_CHANGED = "peer_profile_username_changed"
    MESSAGE_PRIVACY_GET_REQUEST = "message_privacy_get_request"
    MESSAGE_PRIVACY_UPDATE_REQUEST = "message_privacy_update_request"
    MESSAGE_PRIVACY_RESPONSE = "message_privacy_response"
    MESSAGE_PRIVACY_CHANGED = "message_privacy_changed"
    BUSINESS_TIMEZONES_REQUEST = "business_timezones_request"
    BUSINESS_TIMEZONES_RESPONSE = "business_timezones_response"
    PEER_BUSINESS_HOURS_REQUEST = "peer_business_hours_request"
    PEER_BUSINESS_HOURS_RESPONSE = "peer_business_hours_response"
    PEER_PROFILE_DETAILS_REQUEST = "peer_profile_details_request"
    PEER_PROFILE_DETAILS_RESPONSE = "peer_profile_details_response"
    ACCOUNT_FEATURES_RESPONSE = "account_features_response"
    STARS_HISTORY_RESPONSE = "stars_history_response"
    STARS_RECEIPT_RESPONSE = "stars_receipt_response"
    REPORT_CONVERSATION_REQUEST = "report_conversation_request"
    REPORT_CONVERSATION_RESPONSE = "report_conversation_response"
    REPORT_MESSAGES_REQUEST = "report_messages_request"
    CONVERSATION_LEAVE_REQUEST = "conversation_leave_request"
    SHARED_MEDIA_PAGE_REQUEST = "shared_media_page_request"
    SHARED_MEDIA_PAGE_RESPONSE = "shared_media_page_response"
    REMOTE_INVITE = "remote_invite"
    REMOTE_APPROVE = "remote_approve"
    REMOTE_REJECT = "remote_reject"
    REMOTE_CANCEL = "remote_cancel"
    REMOTE_TERMINATE = "remote_terminate"
    REMOTE_DISCONNECT = "remote_disconnect"
    REMOTE_RENDEZVOUS_REQUEST = "remote_rendezvous_request"
    REMOTE_INPUT_EVENT = "remote_input_event"
    REMOTE_INPUT_ACK = "remote_input_ack"
    REMOTE_SESSION_STATE = "remote_session_state"
    REMOTE_RENDEZVOUS_INFO = "remote_rendezvous_info"
    REMOTE_RELAY_ASSIGNMENT = "remote_relay_assignment"
    REMOTE_SESSION_TERMINATED = "remote_session_terminated"
    PUSH_TOKEN_REGISTER = "push_token_register"
    PUSH_TOKEN_UNREGISTER = "push_token_unregister"
    PUSH_TOKEN_LIST_REQUEST = "push_token_list_request"
    PUSH_TOKEN_LIST_RESPONSE = "push_token_list_response"
    PUSH_TOKEN_ACK = "push_token_ack"
    # Chunked attachment upload (M88) — for files >1 MB the small-file
    # MESSAGE_SEND_ATTACHMENT path is bypassed in favour of init/chunk/complete.
    ATTACHMENT_UPLOAD_INIT_REQUEST = "attachment_upload_init_request"
    ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST = "attachment_upload_init_configured_request"
    ATTACHMENT_UPLOAD_INIT_RESPONSE = "attachment_upload_init_response"
    ATTACHMENT_UPLOAD_CHUNK_REQUEST = "attachment_upload_chunk_request"
    ATTACHMENT_UPLOAD_CHUNK_ACK = "attachment_upload_chunk_ack"
    ATTACHMENT_UPLOAD_COMPLETE_REQUEST = "attachment_upload_complete_request"
    ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST = "attachment_upload_init_once_request"
    ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST = "attachment_upload_chunk_once_request"
    ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST = "attachment_upload_complete_once_request"
    PHOTO_ALBUM_UPLOAD_INIT_REQUEST = "photo_album_upload_init_request"
    PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST = "photo_album_upload_complete_request"
    PHOTO_ALBUM_SEND_RESPONSE = "photo_album_send_response"
    MEDIA_ALBUM_UPLOAD_INIT_REQUEST = "media_album_upload_init_request"
    MEDIA_ALBUM_UPLOAD_COMPLETE_REQUEST = "media_album_upload_complete_request"
    MEDIA_ALBUM_SEND_RESPONSE = "media_album_send_response"
    PHOTO_ALBUM_FORWARD_REQUEST = "photo_album_forward_request"
    PHOTO_ALBUM_FORWARD_RESPONSE = "photo_album_forward_response"
    MEDIA_ALBUM_FORWARD_REQUEST = "media_album_forward_request"
    MEDIA_ALBUM_FORWARD_RESPONSE = "media_album_forward_response"
    # Phone-number + OTP authentication (M90)
    PHONE_OTP_REQUEST = "phone_otp_request"
    PHONE_OTP_REQUEST_RESPONSE = "phone_otp_request_response"
    PHONE_OTP_VERIFY_REQUEST = "phone_otp_verify_request"
    PHONE_OTP_VERIFY_RESPONSE = "phone_otp_verify_response"
    # M94 TOTP 2FA
    TWO_FA_STATUS_REQUEST = "two_fa_status_request"
    TWO_FA_STATUS_RESPONSE = "two_fa_status_response"
    TWO_FA_ENABLE_REQUEST = "two_fa_enable_request"
    TWO_FA_ENABLE_RESPONSE = "two_fa_enable_response"
    TWO_FA_VERIFY_REQUEST = "two_fa_verify_request"
    TWO_FA_VERIFY_RESPONSE = "two_fa_verify_response"
    TWO_FA_DISABLE_REQUEST = "two_fa_disable_request"
    TWO_FA_DISABLE_RESPONSE = "two_fa_disable_response"
    # M95 GDPR-style account lifecycle
    ACCOUNT_EXPORT_REQUEST = "account_export_request"
    ACCOUNT_EXPORT_RESPONSE = "account_export_response"
    ACCOUNT_ARCHIVE_INDEX_REQUEST = "account_archive_index_request"
    ACCOUNT_ARCHIVE_INDEX_RESPONSE = "account_archive_index_response"
    ACCOUNT_DELETE_REQUEST = "account_delete_request"
    ACCOUNT_DELETE_RESPONSE = "account_delete_response"
    ACCOUNT_INACTIVITY_REQUEST = "account_inactivity_request"
    ACCOUNT_INACTIVITY_RESPONSE = "account_inactivity_response"
    # M98 block + mute
    BLOCK_USER_REQUEST = "block_user_request"
    UNBLOCK_USER_REQUEST = "unblock_user_request"
    BLOCKED_USERS_LIST_REQUEST = "blocked_users_list_request"
    BLOCKED_USERS_LIST_RESPONSE = "blocked_users_list_response"
    BLOCK_USER_ACK = "block_user_ack"
    CONVERSATION_MUTE_UPDATE_REQUEST = "conversation_mute_update_request"
    CONVERSATION_MUTE_UPDATE_RESPONSE = "conversation_mute_update_response"
    # M99 server-side drafts
    DRAFT_SAVE_REQUEST = "draft_save_request"
    FORMATTED_DRAFT_SAVE_REQUEST = "formatted_draft_save_request"
    DRAFT_SAVE_RESPONSE = "draft_save_response"
    DRAFT_LIST_REQUEST = "draft_list_request"
    DRAFT_LIST_RESPONSE = "draft_list_response"
    DRAFT_CLEAR_REQUEST = "draft_clear_request"
    DRAFT_CLEAR_RESPONSE = "draft_clear_response"
    # M100 pinned + archived chats (per-user)
    CONVERSATION_UNREAD_MARK_UPDATE_REQUEST = "conversation_unread_mark_update_request"
    CONVERSATION_UNREAD_MARK_UPDATE_RESPONSE = "conversation_unread_mark_update_response"
    CONVERSATION_PIN_TOGGLE_REQUEST = "conversation_pin_toggle_request"
    CONVERSATION_PIN_TOGGLE_RESPONSE = "conversation_pin_toggle_response"
    CONVERSATION_ARCHIVE_TOGGLE_REQUEST = "conversation_archive_toggle_request"
    CONVERSATION_ARCHIVE_TOGGLE_RESPONSE = "conversation_archive_toggle_response"
    # M101 profile + group avatars
    PROFILE_AVATAR_UPDATE_REQUEST = "profile_avatar_update_request"
    PROFILE_PHOTOS_GET_REQUEST = "profile_photos_get_request"
    PROFILE_PHOTO_DELETE_REQUEST = "profile_photo_delete_request"
    PROFILE_PHOTOS_RESPONSE = "profile_photos_response"
    PERSONAL_CHANNEL_GET_REQUEST = "personal_channel_get_request"
    GIF_CATALOG_REQUEST = "gif_catalog_request"
    GIF_CATALOG_RESPONSE = "gif_catalog_response"
    GIF_CATALOG_ITEM_REQUEST = "gif_catalog_item_request"
    GIF_CATALOG_ITEM_RESPONSE = "gif_catalog_item_response"
    GIF_LIBRARY_UPDATE_REQUEST = "gif_library_update_request"
    GIF_LIBRARY_UPDATE_RESPONSE = "gif_library_update_response"
    GIF_LIBRARY_CHANGED = "gif_library_changed"
    STICKER_CATALOG_REQUEST = "sticker_catalog_request"
    STICKER_CATALOG_RESPONSE = "sticker_catalog_response"
    STICKER_CATALOG_ITEM_REQUEST = "sticker_catalog_item_request"
    STICKER_CATALOG_ITEM_RESPONSE = "sticker_catalog_item_response"
    STICKER_LIBRARY_UPDATE_REQUEST = "sticker_library_update_request"
    STICKER_LIBRARY_UPDATE_RESPONSE = "sticker_library_update_response"
    STICKER_LIBRARY_CHANGED = "sticker_library_changed"
    STICKER_CATALOG_CHANGED = "sticker_catalog_changed"
    STICKER_SET_PUBLISH_REQUEST = "sticker_set_publish_request"
    STICKER_SET_PUBLISH_RESPONSE = "sticker_set_publish_response"
    STICKER_SET_WITHDRAW_REQUEST = "sticker_set_withdraw_request"
    STICKER_SET_WITHDRAW_RESPONSE = "sticker_set_withdraw_response"
    PERSONAL_CHANNEL_UPDATE_REQUEST = "personal_channel_update_request"
    PERSONAL_CHANNEL_RESPONSE = "personal_channel_response"
    PERSONAL_CHANNEL_CHANGED = "personal_channel_changed"
    PEER_PERSONAL_CHANNEL_CHANGED = "peer_personal_channel_changed"
    PROFILE_AVATAR_UPDATE_RESPONSE = "profile_avatar_update_response"
    CONVERSATION_AVATAR_UPDATE_REQUEST = "conversation_avatar_update_request"
    CONVERSATION_AVATAR_UPDATE_RESPONSE = "conversation_avatar_update_response"
    AVATAR_UPLOAD_REQUEST = "avatar_upload_request"
    AVATAR_UPLOAD_RESPONSE = "avatar_upload_response"
    USER_AVATAR_GET_REQUEST = "user_avatar_get_request"
    USER_AVATAR_RESPONSE = "user_avatar_response"
    # M102 polls (live as a special message type in conversation history)
    POLL_CREATE_REQUEST = "poll_create_request"
    POLL_CREATE_CONFIGURED_REQUEST = "poll_create_configured_request"
    POLL_VOTE_REQUEST = "poll_vote_request"
    POLL_CLOSE_REQUEST = "poll_close_request"
    POLL_GET_REQUEST = "poll_get_request"
    POLL_VOTERS_REQUEST = "poll_voters_request"
    POLL_VOTERS_RESPONSE = "poll_voters_response"
    POLL_ADD_OPTION_REQUEST = "poll_add_option_request"
    CHECKLIST_CREATE_REQUEST = "checklist_create_request"
    CHECKLIST_GET_REQUEST = "checklist_get_request"
    CHECKLIST_UPDATE_REQUEST = "checklist_update_request"
    CHECKLIST_UPDATED = "checklist_updated"
    STORY_PUBLISH_REQUEST = "story_publish_request"
    STORY_READ_REQUEST = "story_read_request"
    STORY_MANAGE_REQUEST = "story_manage_request"
    STORY_MANAGE_BATCH_REQUEST = "story_manage_batch_request"
    STORY_MANAGE_BATCH_RESPONSE = "story_manage_batch_response"
    STORY_LIKE_REQUEST = "story_like_request"
    STORY_VIEWERS_REQUEST = "story_viewers_request"
    STORY_VIEWERS_RESPONSE = "story_viewers_response"
    STORY_UPDATED = "story_updated"
    STORY_LIST_REQUEST = "story_list_request"
    STORY_LIST_RESPONSE = "story_list_response"
    STORY_PHOTO_REQUEST = "story_photo_request"
    STORY_PHOTO_RESPONSE = "story_photo_response"
    STORY_MEDIA_REQUEST = "story_media_request"
    STORY_MEDIA_RESPONSE = "story_media_response"
    STORY_REPLY_REQUEST = "story_reply_request"
    STORY_DETAILS_REQUEST = "story_details_request"
    STORY_ALBUMS_REQUEST = "story_albums_request"
    STORY_ALBUM_MUTATE_REQUEST = "story_album_mutate_request"
    STORY_ALBUMS_REORDER_REQUEST = "story_albums_reorder_request"
    STORY_ALBUMS_RESPONSE = "story_albums_response"
    STORY_ALBUM_LINK_REQUEST = "story_album_link_request"
    STORY_ALBUM_RESOLVE_REQUEST = "story_album_resolve_request"
    STORY_ALBUM_LINK_RESPONSE = "story_album_link_response"
    POLL_UPDATED = "poll_updated"
    # M103 group permissions + admin roles
    CONVERSATION_ROLE_UPDATE_REQUEST = "conversation_role_update_request"
    # M109 voice / video calls
    CALL_INVITE_REQUEST = "call_invite_request"
    CALL_ACCEPT_REQUEST = "call_accept_request"
    CALL_DECLINE_REQUEST = "call_decline_request"
    CALL_HEARTBEAT_REQUEST = "call_heartbeat_request"
    CALL_GET_REQUEST = "call_get_request"
    CALL_REQUEST_GET_REQUEST = "call_request_get_request"
    CALL_PENDING_REQUEST = "call_pending_request"
    CALL_PENDING = "call_pending"
    CALL_END_REQUEST = "call_end_request"
    CALL_RENDEZVOUS_REQUEST = "call_rendezvous_request"
    CALL_HISTORY_LIST_REQUEST = "call_history_list_request"
    CALL_HISTORY_RESPONSE = "call_history_response"
    CALL_HISTORY_DELETE_REQUEST = "call_history_delete_request"
    CALL_HISTORY_CHANGED = "call_history_changed"
    CALL_STATE = "call_state"
    CALL_RENDEZVOUS_INFO = "call_rendezvous_info"
    CONFERENCE_CREATE_REQUEST = "conference_create_request"
    CONVERSATION_CALLS_REQUEST = "conversation_calls_request"
    CONVERSATION_CALLS_RESPONSE = "conversation_calls_response"
    CONVERSATION_CALL_REQUEST = "conversation_call_request"
    CONVERSATION_CALL_STATE = "conversation_call_state"
    CONVERSATION_CALLS_CHANGED = "conversation_calls_changed"
    CONFERENCE_JOIN_REQUEST = "conference_join_request"
    CONFERENCE_GET_REQUEST = "conference_get_request"
    CONFERENCE_MEMBERSHIP_REQUEST = "conference_membership_request"
    CONFERENCE_MEDIA_STATE_REQUEST = "conference_media_state_request"
    CONFERENCE_MEMBERSHIP = "conference_membership"
    CONFERENCE_PREVIEW_REQUEST = "conference_preview_request"
    CONFERENCE_PREVIEW = "conference_preview"
    CONFERENCE_INVITATIONS_REQUEST = "conference_invitations_request"
    CONFERENCE_INVITATIONS = "conference_invitations"
    CONFERENCE_INVITATION_GET_REQUEST = "conference_invitation_get_request"
    CONFERENCE_INVITATION_ACCEPT_REQUEST = "conference_invitation_accept_request"
    CONFERENCE_INVITATION_DECLINE_REQUEST = "conference_invitation_decline_request"
    CONFERENCE_INVITATION = "conference_invitation"
    CONFERENCE_LEAVE_REQUEST = "conference_leave_request"
    CONFERENCE_END_REQUEST = "conference_end_request"
    CONFERENCE_REVOKE_LINK_REQUEST = "conference_revoke_link_request"
    CONFERENCE_ROTATE_LINK_REQUEST = "conference_rotate_link_request"
    CONFERENCE_RENDEZVOUS_REQUEST = "conference_rendezvous_request"
    CONFERENCE_RENDEZVOUS_INFO = "conference_rendezvous_info"
    CONFERENCE_STATE = "conference_state"
    ERROR = "error"


@dataclass(slots=True)
class Envelope:
    type: MessageType
    correlation_id: str
    session_id: str
    actor_user_id: str
    sequence: int

    def to_dict(self) -> dict[str, Any]:
        return {
            "type": self.type.value,
            "correlation_id": self.correlation_id,
            "session_id": self.session_id,
            "actor_user_id": self.actor_user_id,
            "sequence": self.sequence,
        }


@dataclass(slots=True)
class RequestMessage:
    envelope: Envelope
    payload: Any

    @property
    def type(self) -> MessageType:
        return self.envelope.type


@dataclass(slots=True)
class ConversationPreferencesStatePayload:
    conversation_id: str
    user_id: str
    pinned: bool
    archived: bool
    muted_until_ms: int
    version: int
    unread_mark: bool = False


@dataclass(slots=True)
class ConversationUnreadStatePayload:
    conversation_id: str
    user_id: str
    unread_count: int
    version: int
    last_read_message_id: str = ""


@dataclass(slots=True)
class ResponseMessage:
    envelope: Envelope
    payload: Any
    unread_state: ConversationUnreadStatePayload | None = None
    preferences_state: ConversationPreferencesStatePayload | None = None

    def to_dict(self) -> dict[str, Any]:
        if hasattr(self.payload, "__dataclass_fields__"):
            payload = asdict(self.payload)
        else:
            payload = self.payload
        result = {**self.envelope.to_dict(), "payload": payload}
        if self.unread_state is not None:
            result["unread_state"] = asdict(self.unread_state)
        if self.preferences_state is not None:
            result["preferences_state"] = asdict(self.preferences_state)
        return result


@dataclass(slots=True)
class ErrorResponsePayload:
    code: str
    message: str


@dataclass(slots=True)
class LoginResponsePayload:
    session_id: str
    user_id: str
    display_name: str
    device_id: str


@dataclass(slots=True)
class SessionInfoResponsePayload:
    session_id: str
    user_id: str
    display_name: str
    device_id: str
    identifier: str


@dataclass(slots=True)
class EmptyPayload:
    pass


@dataclass(slots=True)
class LoginRequestPayload:
    username: str
    password: str
    device_id: str
    # M94: optional. When the user has 2FA enabled, login fails with
    # TWO_FA_REQUIRED unless this carries a valid 6-digit TOTP code.
    two_fa_code: str = ""


@dataclass(slots=True)
class RegisterRequestPayload:
    username: str
    password: str
    display_name: str
    device_id: str
    device_label: str = ""
    platform: str = "unknown"
    email_code: str = ""


@dataclass(slots=True)
class EmailRegistrationCodeRequestPayload:
    email: str


@dataclass(slots=True)
class EmailRegistrationCodeResponsePayload:
    code_length: int
    expires_in_seconds: int


@dataclass(slots=True)
class EmailPasswordResetRequestPayload:
    email: str
    email_code: str
    new_password: str
    two_fa_code: str = ""


@dataclass(slots=True)
class EmailPasswordResetResponsePayload:
    revoked_sessions: int


@dataclass(slots=True)
class EmailAddressUpdateRequestPayload:
    email: str
    email_code: str
    password: str
    two_fa_code: str = ""


@dataclass(slots=True)
class EmailAddressUpdateResponsePayload:
    email: str


@dataclass(slots=True)
class RegisterResponsePayload:
    session_id: str
    user_id: str
    display_name: str
    device_id: str


@dataclass(slots=True)
class ProfileUpdateRequestPayload:
    display_name: str


@dataclass(slots=True)
class ProfileNamePartsUpdateRequestPayload:
    first_name: str
    last_name: str


@dataclass(slots=True)
class ProfileBioUpdateRequestPayload:
    bio: str


@dataclass(slots=True)
class ProfileUsernamePayload:
    username: str


@dataclass(slots=True)
class ProfileResponsePayload:
    user_id: str
    username: str
    display_name: str
    avatar_attachment_id: str = ""  # M101
    email: str = ""
    bio: str = ""
    bio_limit: int = 70
    can_change_username: bool = True
    supports_name_parts: bool = True
    first_name: str | None = None
    last_name: str | None = None


@dataclass(slots=True)
class UserSearchRequestPayload:
    query: str
    limit: int = 20


@dataclass(slots=True)
class UserSearchResultDescriptor:
    user_id: str
    username: str
    display_name: str
    online: bool
    is_contact: bool


@dataclass(slots=True)
class UserSearchResponsePayload:
    results: list[UserSearchResultDescriptor]


@dataclass(slots=True)
class MessageSendRequestPayload:
    conversation_id: str
    text: str
    reply_to_message_id: str = ""
    silent: bool = False
    scheduled_at_ms: int = 0
    formatting: dict[str, Any] | None = None
    request_id: str = ""
    schedule_repeat_period: int = 0
    clear_draft: bool = True


@dataclass(slots=True)
class MessageTextPreflightRequestPayload:
    targets: list[dict[str, str]]
    text: str
    reply_to_message_id: str = ""
    silent: bool = False
    scheduled_at_ms: int = 0
    formatting: dict[str, Any] | None = None
    schedule_repeat_period: int = 0
    clear_draft: bool = False


@dataclass(slots=True)
class MessagePhotoPreflightRequestPayload:
    targets: list[dict[str, str]]
    filename: str
    mime_type: str
    size_bytes: int
    caption: str
    comment: str = ""
    formatting: dict[str, Any] | None = None
    silent: bool = False
    scheduled_at_ms: int = 0


@dataclass(slots=True)
class MessageSendContactRequestPayload:
    conversation_id: str
    target_user_id: str


@dataclass(slots=True)
class MessageSendContactOnceRequestPayload:
    conversation_id: str
    request_id: str
    target_user_id: str = ""
    display_name: str = ""
    vcard: str = ""


@dataclass(slots=True)
class ContactCardPayload:
    user_id: str
    display_name: str
    username: str


@dataclass(slots=True)
class ContactVcardPayload(ContactCardPayload):
    vcard: str


@dataclass(slots=True)
class ServiceCommandRequestPayload:
    conversation_id: str
    command: str


@dataclass(slots=True)
class RemoteInviteRequestPayload:
    requester_device_id: str
    target_device_id: str


@dataclass(slots=True)
class RemoteApproveRequestPayload:
    remote_session_id: str


@dataclass(slots=True)
class RemoteSessionActionRequestPayload:
    remote_session_id: str


@dataclass(slots=True)
class RemoteDisconnectRequestPayload:
    remote_session_id: str
    reason: str = "peer_disconnected"


# ---- M109 voice / video calls ----
@dataclass(slots=True)
class CallInviteRequestPayload:
    callee_user_id: str
    callee_device_id: str
    kind: str  # "audio" | "video"
    lease_supported: bool = False
    request_id: str = ""


@dataclass(slots=True)
class CallRequestGetPayload:
    request_id: str


@dataclass(slots=True)
class ConferenceRequestPayload:
    conference_id: str = ""
    title: str = ""
    invited_user_ids: list[str] = field(default_factory=list)
    link_token: str = ""
    revision: int = 0
    join_creator: bool = True
    restart_media: bool = False
    invitation_id: str = ""
    reason: str = "declined"
    video_user_ids: list[str] = field(default_factory=list)
    media_sequence: int | None = None
    muted: bool | None = None
    camera_enabled: bool | None = None


@dataclass(slots=True)
class ConversationCallsRequestPayload:
    before: str = ""


@dataclass(slots=True)
class ConversationCallRequestPayload:
    conversation_id: str = ""
    operation: str = "get"
    conference_id: str = ""
    revision: int = 0
    send_key: str = ""


@dataclass(slots=True)
class CallActionRequestPayload:
    """Call actions; decline additionally accepts an optional busy reason."""
    call_id: str
    reason: str = "declined"
    lease_supported: bool = False


@dataclass(slots=True)
class CallStatePayload:
    call_id: str
    caller_user_id: str
    caller_device_id: str
    callee_user_id: str
    callee_device_id: str
    kind: str  # "audio" | "video"
    state: str  # "ringing" | "accepted" | "declined" | "ended" | "canceled"
    detail: str = ""
    lease_timeout_ms: int = 0
    owned_here: bool = False
    caller_display_name: str = ""
    callee_display_name: str = ""
    request_id: str = ""


@dataclass(slots=True)
class PendingCallsPayload:
    calls: list[CallStatePayload]
    has_more: bool = False


@dataclass(slots=True)
class CallRendezvousInfoPayload:
    call_id: str
    state: str
    relay_region: str
    relay_endpoint: str
    relay_key_b64: str  # AES-256-GCM session key, same wire format as M106
    relay_sender_id: str = ""
    relay_recipient_id: str = ""
    relay_registration: str = ""


@dataclass(slots=True)
class CallHistoryListRequestPayload:
    before: str
    limit: int


@dataclass(slots=True)
class CallHistoryDeleteRequestPayload:
    call_id: str
    delete_all: bool
    for_everyone: bool
    call_ids: list[str] | None = None
    request_id: str = ""


@dataclass(slots=True)
class CallHistoryEntryPayload:
    call_id: str
    peer_user_id: str
    peer_display_name: str
    outgoing: bool
    kind: str
    outcome: str
    started_at_ms: int
    ended_at_ms: int
    duration_ms: int
    conversation_id: str = ""
    message_id: str = ""
    message_version: int = 0


@dataclass(slots=True)
class CallHistoryResponsePayload:
    entries: list[CallHistoryEntryPayload]
    next_before: str


@dataclass(slots=True)
class CallHistoryChangedPayload:
    removed_call_ids: list[str]
    request_id: str = ""


@dataclass(slots=True)
class DeviceDescriptor:
    device_id: str
    label: str
    platform: str
    trusted: bool
    active: bool


@dataclass(slots=True)
class DeviceListResponsePayload:
    devices: list[DeviceDescriptor]


@dataclass(slots=True)
class DeviceRevokeRequestPayload:
    device_id: str


@dataclass(slots=True)
class SessionCallSettingsPayload:
    calls_disabled: bool


@dataclass(frozen=True, slots=True)
class LanguageDescriptor:
    language_code: str
    base_language_code: str
    plural_code: str
    name: str
    native_name: str
    version: int


@dataclass(slots=True)
class LanguagePackRequestPayload:
    language_code: str


@dataclass(slots=True)
class LanguagePackDifferenceRequestPayload:
    language_code: str
    from_version: int


@dataclass(slots=True)
class SessionEndedPayload:
    reason: str


@dataclass(slots=True)
class DeviceTrustUpdateRequestPayload:
    device_id: str
    trusted: bool


@dataclass(slots=True)
class ContactDescriptor:
    user_id: str
    display_name: str
    online: bool
    note: dict[str, object] | None = None


@dataclass(slots=True)
class ContactTargetRequestPayload:
    target_user_id: str
    display_name: str | None = None
    note: dict[str, object] | None = None


MAX_CONTACT_SELECTION = 10000
MAX_CONTACT_ID_LENGTH = 128


def contact_selection_ids(value: object) -> list[str]:
    if not isinstance(value, list) or not 1 <= len(value) <= MAX_CONTACT_SELECTION:
        raise ServiceError(ErrorCode.INVALID_CONTACT_SELECTION)
    for target in value:
        if (
            not isinstance(target, str)
            or not 1 <= len(target) <= MAX_CONTACT_ID_LENGTH
            or target != target.strip()
            or any(ord(char) < 32 or 127 <= ord(char) <= 159 or 0xD800 <= ord(char) <= 0xDFFF for char in target)
        ):
            raise ServiceError(ErrorCode.INVALID_CONTACT_SELECTION)
    return list(dict.fromkeys(value))


@dataclass(slots=True)
class ContactSelectionRequestPayload:
    target_user_ids: list[str]


@dataclass(slots=True)
class ContactEditRequestPayload:
    target_user_id: str
    display_name: str
    note: dict[str, object] | None = None


@dataclass(slots=True)
class ContactShareRequestPayload:
    target_user_id: str


@dataclass(slots=True)
class ContactShareResponsePayload:
    user_id: str
    display_name: str
    username: str
    share_text: str


@dataclass(slots=True)
class ContactListResponsePayload:
    contacts: list[ContactDescriptor]


@dataclass(slots=True)
class PeerConversationRequestPayload:
    conversation_id: str


@dataclass(slots=True)
class BusinessHoursUpdateRequestPayload:
    enabled: bool
    timezone: str
    week: list[dict]
    revision: int


@dataclass(slots=True)
class BusinessAutomationRequestPayload:
    kind: str
    revision: int
    rule: dict | None


@dataclass(slots=True)
class BusinessLinkRequestPayload:
    id: str
    operation: str
    revision: int
    title: str
    text: str
    formatting: dict | None


@dataclass(slots=True)
class BusinessBotConnectionsRequestPayload:
    after_owner_user_id: str
    limit: int


@dataclass(slots=True)
class BusinessBotEventsRequestPayload:
    owner_user_id: str
    connection_id: str
    after_event_id: int
    limit: int


@dataclass(slots=True)
class BusinessBotPhotoChunkRequestPayload:
    owner_user_id: str
    connection_id: str
    pause_revision: int
    conversation_id: str
    message_id: str
    attachment_id: str
    offset_bytes: int
    limit_bytes: int


@dataclass(slots=True)
class BusinessBotAttachmentChunkRequestPayload:
    owner_user_id: str
    connection_id: str
    pause_revision: int
    conversation_id: str
    message_id: str
    attachment_id: str
    offset_bytes: int
    limit_bytes: int


@dataclass(slots=True)
class BusinessBotDeleteMessagesRequestPayload:
    owner_user_id: str
    connection_id: str
    pause_revision: int
    conversation_id: str
    message_ids: list[str]
    request_id: str


@dataclass(slots=True)
class BusinessBotSetUsernameRequestPayload:
    owner_user_id: str
    connection_id: str
    username: str


@dataclass(slots=True)
class BusinessBotSetPhotoRequestPayload:
    owner_user_id: str
    connection_id: str
    content_b64: str


@dataclass(slots=True)
class BusinessBotSetBioRequestPayload:
    owner_user_id: str
    connection_id: str
    bio: str


@dataclass(slots=True)
class BusinessBotSetNameRequestPayload:
    owner_user_id: str
    connection_id: str
    first_name: str
    last_name: str


@dataclass(slots=True)
class BusinessBotMarkReadRequestPayload:
    owner_user_id: str
    connection_id: str
    pause_revision: int
    conversation_id: str
    message_id: str


@dataclass(slots=True)
class BusinessBotReplyRequestPayload:
    owner_user_id: str
    connection_id: str
    pause_revision: int
    conversation_id: str
    request_id: str
    text: str
    reply_to_message_id: str


@dataclass(slots=True)
class BusinessBotChatUpdateRequestPayload:
    conversation_id: str
    configuration_revision: int
    pause_revision: int
    action: str


@dataclass(slots=True)
class BusinessBotsLookupRequestPayload:
    query: str


@dataclass(slots=True)
class BusinessBotsUpdateRequestPayload:
    revision: int
    configuration: dict


@dataclass(slots=True)
class BusinessIntroUpdateRequestPayload:
    title: str
    description: str
    greeting_icon: str
    revision: int


@dataclass(slots=True)
class BusinessLocationUpdateRequestPayload:
    address: str
    latitude_e6: int | None
    longitude_e6: int | None
    revision: int


@dataclass(slots=True)
class BirthdayUpdateRequestPayload:
    revision: int
    date: dict | None
    privacy: dict | None


@dataclass(slots=True)
class QuickReplySendRequestPayload:
    conversation_id: str
    id: str
    revision: int
    send_key: str


@dataclass(slots=True)
class QuickReplyRequestPayload:
    id: str
    operation: str
    revision: int
    name: str
    message_id: str
    message_ids: list[str]
    text: str
    formatting: dict | None
    sticker_id: str = ""
    gif_id: str = ""
    photo_id: str = ""
    file_id: str = ""
    voice_id: str = ""
    video_note_id: str = ""


@dataclass(slots=True)
class QuickReplyMediaUploadInitRequestPayload:
    mutation: QuickReplyRequestPayload
    filename: str
    mime_type: str
    total_size_bytes: int
    request_id: str


@dataclass(slots=True)
class QuickReplyMediaUploadCompleteRequestPayload:
    upload_id: str
    request_id: str


@dataclass(slots=True)
class QuickReplyPhotoBatchUploadInitRequestPayload:
    mutation: QuickReplyRequestPayload
    files: list[dict]
    request_id: str


@dataclass(slots=True)
class QuickReplyPhotoBatchUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyPhotoAlbumUploadInitRequestPayload(QuickReplyPhotoBatchUploadInitRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyPhotoAlbumUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyPhotoUploadInitRequestPayload(QuickReplyMediaUploadInitRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyFileUploadInitRequestPayload(QuickReplyMediaUploadInitRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyVoiceUploadInitRequestPayload(QuickReplyMediaUploadInitRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyVideoNoteUploadInitRequestPayload(QuickReplyMediaUploadInitRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyPhotoUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyFileUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyVoiceUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class QuickReplyVideoNoteUploadCompleteRequestPayload(QuickReplyMediaUploadCompleteRequestPayload):
    pass


@dataclass(slots=True)
class EmojiStatusCatalogRequestPayload:
    actor: str = ""


@dataclass(slots=True)
class EmojiStatusSetRequestPayload:
    text: str
    duration_seconds: int
    revision: int
    document_id: str = ""
    collectible_id: str = ""


@dataclass(slots=True)
class VoicePrivacySetRequestPayload:
    revision: int
    audience: str
    always: list[str]
    never: list[str]


@dataclass(slots=True)
class NotificationActorPolicyRequestPayload:
    sender_user_id: str


@dataclass(slots=True)
class NotificationRulesUpdateRequestPayload:
    revision: int
    category: str
    enabled: bool | None
    exceptions: list[dict[str, Any]]
    category_muted_until_ms: int | None
    clear_exceptions: bool
    category_sound_enabled: bool | None = None
    category_tone_id: str | None = None


@dataclass(slots=True)
class NotificationActivityListRequestPayload:
    cursor: str = ""
    limit: int = 100


@dataclass(slots=True)
class NotificationActivityGetRequestPayload:
    conversation_id: str
    message_id: str
    event_id: str


@dataclass(slots=True)
class NotificationActivityReadRequestPayload:
    conversation_id: str
    message_id: str
    event_ids: list[str]


@dataclass(slots=True)
class ReactionNotificationSettingsUpdateRequestPayload:
    revision: int
    messages_from: int | None = None
    poll_votes_from: int | None = None
    show_previews: bool | None = None


@dataclass(slots=True)
class NotificationToneUploadRequestPayload:
    file_name: str
    mime_type: str
    content_b64: str


@dataclass(slots=True)
class NotificationToneRequestPayload:
    tone_id: str


@dataclass(slots=True)
class NotificationToneSaveRequestPayload:
    conversation_id: str
    message_id: str


@dataclass(slots=True)
class FavoriteReactionSettingsUpdateRequestPayload:
    revision: int
    emoji: str


@dataclass(slots=True)
class AccountSettingsUpdateRequestPayload:
    notifications_enabled: bool = True
    message_preview_enabled: bool = True
    who_can_add_to_groups: str = "everybody"
    phone_number_visibility: str = "contacts"
    two_step_verification_enabled: bool = False
    passcode_lock_enabled: bool = False
    proxy_mode: str = "system"
    proxy_host: str = ""
    proxy_port: int = 0
    proxy_secret: str = ""

@dataclass(slots=True)
class ChatFolderDescriptor:
    folder_id: str
    name: str
    categories: list[str]
    included_conversation_ids: list[str]
    excluded_conversation_ids: list[str]
    exclude_archived: bool
    exclude_read: bool
    exclude_muted: bool


@dataclass(slots=True)
class ChatFoldersUpdateRequestPayload:
    expected_revision: int
    folders: list[dict[str, Any]]


@dataclass(slots=True)
class ChatFoldersResponsePayload:
    revision: int
    folders: list[ChatFolderDescriptor]

@dataclass(slots=True)
class ArchiveSettingsUpdateRequestPayload:
    expected_revision: int
    unarchive_policy: str
    archive_and_mute: bool


@dataclass(slots=True)
class ArchiveSettingsResponsePayload:
    revision: int
    unarchive_policy: str
    archive_and_mute: bool


@dataclass(slots=True)
class ConversationPreferencesChangedPayload:
    conversation_id: str
    archived: bool
    muted_until_ms: int


@dataclass(slots=True)
class GroupInvitePrivacyUpdateRequestPayload:
    audience: str
    always_allow_user_ids: list[str] | None = None
    never_allow_user_ids: list[str] | None = None


@dataclass(slots=True)
class AccountSettingsResponsePayload:
    user_id: str
    notifications_enabled: bool = True
    message_preview_enabled: bool = True
    who_can_add_to_groups: str = "everybody"
    phone_number_visibility: str = "contacts"
    two_step_verification_enabled: bool = False
    passcode_lock_enabled: bool = False
    proxy_mode: str = "system"
    proxy_host: str = ""
    proxy_port: int = 0
    proxy_secret: str = ""
    group_invite_always_allow_user_ids: list[str] = field(default_factory=list)
    group_invite_never_allow_user_ids: list[str] = field(default_factory=list)


@dataclass(slots=True)
class AccountFeaturesUpdateRequestPayload:
    emoji_status: str = ""
    story_title: str = ""
    story_text: str = ""
    gift_title: str = ""
    gift_recipient_user_id: str = ""


@dataclass(slots=True)
class StarsHistoryRequestPayload:
    filter: str = "all"
    cursor: str = ""
    limit: int = 50


@dataclass(slots=True)
class StarsReceiptRequestPayload:
    id: str = ""


@dataclass(slots=True)
class AccountFeaturesResponsePayload:
    user_id: str
    premium: bool = False
    stars_balance: int = 0
    wallet_balance: int = 0
    gifts_available: int = 0
    stories_count: int = 0
    emoji_status: str = ""
    last_story_title: str = ""
    last_gift_title: str = ""
    scheduled_repeats_supported: bool = False
    text_send_clear_draft_supported: bool = False
    media_send_clear_draft_supported: bool = False
    media_send_once_supported: bool = False
    photo_album_send_supported: bool = False
    photo_album_forward_supported: bool = False
    message_forward_silent_supported: bool = False
    photo_album_forward_silent_supported: bool = False
    message_forward_schedule_supported: bool = False
    photo_album_forward_schedule_supported: bool = False
    photo_album_send_schedule_supported: bool = False
    media_album_send_supported: bool = False
    media_album_send_schedule_supported: bool = False
    media_album_forward_supported: bool = False
    media_album_forward_silent_supported: bool = False
    media_album_forward_schedule_supported: bool = False


@dataclass(slots=True)
class ReportConversationRequestPayload:
    conversation_id: str
    reason: str
    comment: str = ""
    message_ids: list[str] | None = None


@dataclass(slots=True)
class ReportConversationResponsePayload:
    conversation_id: str
    reason: str
    accepted: bool = True


@dataclass(slots=True)
class ConversationLeaveRequestPayload:
    conversation_id: str
    confirmed: bool = False


@dataclass(slots=True)
class SharedMediaPageRequestPayload:
    conversation_id: str
    kind: str = "media"
    offset: int = 0
    limit: int = 30


@dataclass(slots=True)
class SharedMediaEntryDescriptor:
    conversation_id: str
    message_id: str
    sender_user_id: str
    text: str
    created_at_ms: int = 0
    attachment_id: str = ""
    filename: str = ""
    mime_type: str = ""
    size_bytes: int = 0
    link: str = ""


@dataclass(slots=True)
class SharedMediaPageResponsePayload:
    conversation_id: str
    kind: str
    entries: list[SharedMediaEntryDescriptor]
    next_offset: int = 0
    has_more: bool = False


@dataclass(slots=True)
class PollOptionDescriptor:
    """Vote option carried inside PollDescriptor.options. Tallies are
    computed live on the server from the (poll → user_id → option_index)
    map kept on the message dict, not stored separately."""
    text: str
    vote_count: int = 0


@dataclass(slots=True)
class PollDescriptor:
    """M102 poll state. `multiple_choice` toggles whether one user can
    select more than one option. `closed` freezes voting (only the
    author may close). The `voters` list reports which option indices
    the *requesting* user voted for — None for non-voters."""
    options: list[PollOptionDescriptor] = field(default_factory=list)
    multiple_choice: bool = False
    closed: bool = False
    total_voters: int = 0
    revision: int = 0
    my_choices: list[int] | None = None
    description: str = ""
    revoting: bool = True
    close_at_ms: int = 0
    results_hidden: bool = False
    quiz: bool = False
    correct_options: list[int] = field(default_factory=list)
    explanation: str = ""
    public_votes: bool = False
    open_answers: bool = False
    shuffle_options: bool = False
    option_order: list[int] | None = None
    option_photo_ids: list[str] | None = None
    explanation_photo_id: str = ""
    can_close: bool | None = None
    can_add_option: bool | None = None


@dataclass(slots=True)
class CallMessagePayload:
    call_id: str
    kind: str
    outcome: str
    duration_ms: int


@dataclass(slots=True)
class PinMessageActionPayload:
    message_id: str
    notify_members: bool


@dataclass(slots=True)
class MessageDescriptor:
    message_id: str
    sender_user_id: str
    text: str
    created_at_ms: int = 0
    edited: bool = False
    deleted: bool = False
    attachment_id: str = ""
    filename: str = ""
    mime_type: str = ""
    size_bytes: int = 0
    reply_to_message_id: str = ""
    forwarded_from_conversation_id: str = ""
    forwarded_from_message_id: str = ""
    forwarded_from_sender_user_id: str = ""
    reaction_summary: str = ""
    pinned: bool = False
    silent: bool = False
    scheduled_at_ms: int = 0
    scheduled: bool = False
    # M102: poll state. `poll` is None for normal messages; for polls the
    # poll question lives in `text` and `poll` carries the option list,
    # current tallies, vote rule, and closed flag. Embedded directly so
    # one round-trip surfaces both the chat history and the poll status.
    poll: "PollDescriptor | None" = None
    checklist: "ChecklistDescriptor | None" = None
    contact_card: ContactCardPayload | None = None
    formatting: dict[str, Any] | None = None
    story_reply_to_id: str = ""
    forwarded_from_name: str = ""
    document_media: dict[str, Any] | None = None
    call_action: CallMessagePayload | None = None
    schedule_repeat_period: int = 0
    media_unread: bool | None = None
    pin_action: PinMessageActionPayload | None = None
    mention_status: dict[str, Any] | None = None
    grouped_id: str = ""
    business_bot: dict[str, Any] | None = None


@dataclass(slots=True)
class ConversationChangeDescriptor:
    version: int
    kind: str
    message_id: str = ""
    sender_user_id: str = ""
    text: str = ""
    reader_user_id: str = ""
    last_read_message_id: str = ""
    reply_to_message_id: str = ""
    forwarded_from_conversation_id: str = ""
    forwarded_from_message_id: str = ""
    forwarded_from_sender_user_id: str = ""
    reaction_summary: str = ""
    pinned: bool = False
    silent: bool = False
    scheduled_at_ms: int = 0
    scheduled: bool = False
    formatting: dict[str, Any] | None = None
    poll: PollDescriptor | None = None
    checklist: "ChecklistDescriptor | None" = None
    forwarded_from_name: str = ""
    schedule_repeat_period: int = 0
    attachment_id: str = ""
    media_unread: bool | None = None
    pin_action: PinMessageActionPayload | None = None
    mention_status: dict[str, Any] | None = None
    grouped_id: str = ""
    business_bot: dict[str, Any] | None = None


@dataclass(slots=True)
class GroupProfileUpdateRequestPayload:
    conversation_id: str
    title: str
    description: str
    version: int


@dataclass(slots=True)
class GroupPolicyRequestPayload:
    conversation_id: str
    allowed: int | None = None
    slowmode_seconds: int | None = None
    revision: int | None = None


@dataclass(slots=True)
class GroupPolicyPayload:
    conversation_id: str
    allowed: int
    supported: int
    slowmode_seconds: int
    revision: int


@dataclass(slots=True)
class GroupMemberTagsRequestPayload:
    conversation_id: str
    target_user_id: str
    tag: str | None
    revision: int | None


@dataclass(slots=True)
class ConversationDescriptor:
    conversation_id: str
    participant_user_ids: list[str]
    messages: list[MessageDescriptor]
    title: str = ""
    unread_count: int | None = None
    read_markers: dict[str, str] = field(default_factory=dict)
    version: int = 0
    changes: list[ConversationChangeDescriptor] = field(default_factory=list)
    next_before_message_id: str = ""
    has_more: bool = False
    # M100 per-user view flags. These reflect the actor's preferences only,
    # not a global property of the conversation. Sync materializes them
    # from the per-(user, conversation) maps in InMemoryState.
    pinned: bool = False
    archived: bool = False
    muted_until_ms: int = 0
    # M101: group/conversation avatar pointer. Empty = default.
    avatar_attachment_id: str = ""
    # M103: per-(conversation, user) role map. Same canonical strings as
    # the server side ("owner", "admin", "member"). Missing entries are
    # implicit members; the client can still use this to render badges
    # or gate UI affordances.
    roles: dict[str, str] = field(default_factory=dict)

    peer_kind: str = ""
    full_snapshot: bool = True
    channel_username: str = ""
    channel_description: str = ""
    auto_delete_seconds: int = 0
    group_policy: GroupPolicyPayload | None = None
    group_member_tags: dict[str, str] = field(default_factory=dict)
    group_member_tag_revision: int = 0
    user_display_names: dict[str, str] = field(default_factory=dict)
    preferences_state: ConversationPreferencesStatePayload | None = None
    mention_state: dict[str, Any] | None = None


@dataclass(slots=True)
class ConversationAccessRevokedPayload:
    conversation_id: str


@dataclass(slots=True)
class ChannelLookupRequestPayload:
    username: str


@dataclass(slots=True)
class ChannelLookupResponsePayload:
    conversation_id: str
    title: str
    username: str
    joined: bool
    description: str = ""


@dataclass(slots=True)
class ChannelUsernameUpdateRequestPayload:
    conversation_id: str
    username: str


@dataclass(slots=True)
class ChannelProfileUpdateRequestPayload:
    conversation_id: str
    title: str
    description: str
    username: str


@dataclass(slots=True)
class ChannelTransferOwnerRequestPayload:
    conversation_id: str
    target_user_id: str


@dataclass(slots=True)
class InviteLinkSourceRequestPayload:
    conversation_id: str
    invite_id: str
    token: str


@dataclass(slots=True)
class InviteLinkSourceResponsePayload:
    conversation_id: str
    invite_id: str
    token: str
    url: str
    approval_required: bool
    expires_at_ms: int
    permanent: bool


@dataclass(slots=True)
class InviteLinkPrimaryRequestPayload:
    conversation_id: str


@dataclass(slots=True)
class InviteLinkPrimaryResponsePayload:
    conversation_id: str
    invite_id: str
    token: str
    creator_user_id: str
    permanent: bool = True
    approval_required: bool = False
    expires_at_ms: int = 0


@dataclass(slots=True)
class InviteLinkCreateRequestPayload:
    conversation_id: str
    approval_required: bool = False
    expires_at_ms: int = 0


@dataclass(slots=True)
class InviteLinkCreateResponsePayload:
    conversation_id: str
    invite_id: str
    token: str
    approval_required: bool
    expires_at_ms: int


@dataclass(slots=True)
class InviteLinkRevokePayload:
    conversation_id: str
    invite_id: str


@dataclass(slots=True)
class InviteLinkDescriptor:
    invite_id: str
    approval_required: bool
    expires_at_ms: int


@dataclass(slots=True)
class InviteLinkListResponsePayload:
    conversation_id: str
    links: list[InviteLinkDescriptor]


@dataclass(slots=True)
class InviteLinkRedeemRequestPayload:
    token: str


@dataclass(slots=True)
class InviteLinkRedeemResponsePayload:
    conversation_id: str
    status: str
    conversation: ConversationDescriptor | None = None


@dataclass(slots=True)
class JoinRequestListRequestPayload:
    conversation_id: str


@dataclass(slots=True)
class JoinRequestDescriptor:
    user_id: str
    invite_id: str
    requested_at_ms: int
    display_name: str = ""


@dataclass(slots=True)
class JoinRequestListResponsePayload:
    conversation_id: str
    requests: list[JoinRequestDescriptor]


@dataclass(slots=True)
class JoinRequestResolvePayload:
    conversation_id: str
    user_id: str
    approved: bool


@dataclass(slots=True)
class TypingPulsePayload:
    """M146 typing pulse — request shape (sender_user_id stays empty;
    server fills it before fanout) and fanout shape (sender_user_id
    set to the originating session's user)."""
    conversation_id: str
    is_typing: bool = True
    sender_user_id: str = ""


@dataclass(slots=True)
class MessageReadRequestPayload:
    conversation_id: str
    message_id: str


@dataclass(slots=True)
class MessageReadUpdatePayload:
    conversation_id: str
    reader_user_id: str
    last_read_message_id: str


@dataclass(slots=True)
class MessageMediaReadRequestPayload:
    conversation_id: str
    message_id: str
    attachment_id: str


@dataclass(slots=True)
class MessageMentionsReadRequestPayload:
    conversation_id: str
    message_ids: list[str]


@dataclass(slots=True)
class MessageMediaReadUpdatePayload:
    conversation_id: str
    message_id: str
    attachment_id: str
    media_unread: bool = False


@dataclass(slots=True)
class MessageEditRequestPayload:
    conversation_id: str
    message_id: str
    text: str
    formatting: dict[str, Any] | None = None


@dataclass(slots=True)
class MessageEditedPayload:
    conversation_id: str
    message_id: str
    text: str
    sender_user_id: str
    edited: bool = True
    scheduled: bool = False
    formatting: dict[str, Any] | None = None


@dataclass(slots=True)
class ScheduledMessagesListRequestPayload:
    conversation_id: str


@dataclass(slots=True)
class ScheduledMessagesResponsePayload:
    conversation_id: str
    messages: list[MessageDescriptor]
    revision: int


@dataclass(slots=True)
class ScheduledMessageRescheduleRequestPayload:
    conversation_id: str
    message_id: str
    scheduled_at_ms: int
    schedule_repeat_period: int | None = None


@dataclass(slots=True)
class MessageDeleteRequestPayload:
    conversation_id: str
    message_id: str


@dataclass(slots=True)
class MessageDeleteBatchRequestPayload:
    conversation_id: str
    message_ids: list[str]
    for_everyone: bool
    request_id: str


@dataclass(slots=True)
class MessageDeleteBatchResponsePayload:
    conversation_id: str
    deleted_message_ids: list[str]
    for_everyone: bool
    request_id: str


@dataclass(slots=True)
class MessageDeletedPayload:
    conversation_id: str
    message_id: str
    sender_user_id: str
    deleted: bool = True
    scheduled: bool = False


@dataclass(slots=True)
class MessagesDeletedPayload(MessageDeletedPayload):
    message_ids: list[str] = field(default_factory=list)


@dataclass(slots=True)
class MessageForwardRequestPayload:
    source_conversation_id: str
    source_message_id: str
    target_conversation_id: str
    drop_author: bool = False
    drop_media_captions: bool = False
    request_id: str = ""
    silent: bool = False
    scheduled_at_ms: int = 0


@dataclass(slots=True)
class MessageReactionRequestPayload:
    conversation_id: str
    message_id: str
    emoji: str


@dataclass(slots=True)
class MessageReactionUpdatedPayload:
    conversation_id: str
    message_id: str
    actor_user_id: str
    emoji: str
    reaction_summary: str


@dataclass(slots=True)
class MessagePinRequestPayload:
    conversation_id: str
    message_id: str
    pinned: bool
    only_for_me: bool = False


@dataclass(slots=True)
class MessagePinNotifyRequestPayload:
    conversation_id: str
    message_id: str
    notify_members: bool


@dataclass(slots=True)
class MessagePinsRequestPayload:
    conversation_id: str
    around_message_id: str = ""
    include_anchor: bool = True
    before_message_id: str = ""
    after_message_id: str = ""
    limit: int = 50
    text_query: str = ""
    expected_token: str = ""
    sender_user_id: str = ""
    around_created_at_ms: int = 0


@dataclass(slots=True)
class MessagePinsResponsePayload:
    query: MessagePinsRequestPayload
    conversation: ConversationDescriptor
    count: int
    matched_count: int
    start_index: int
    selected_index: int
    selected_message: MessageDescriptor | None
    top_message_id: str
    oldest_message_id: str
    next_before_message_id: str
    next_after_message_id: str
    state_token: str
    page_token: str
    can_manage: bool
    target_can_pin: bool
    target_pinned: bool
    target_is_old: bool


@dataclass(slots=True)
class MessagePinsClearRequestPayload:
    conversation_id: str
    expected_token: str
    expected_count: int


@dataclass(slots=True)
class MessagePinsClearResponsePayload:
    conversation_id: str
    expected_token: str
    affected_count: int
    remaining_count: int
    state_token: str
    version: int


@dataclass(slots=True)
class MessagePinUpdatedPayload:
    conversation_id: str
    message_id: str
    actor_user_id: str
    pinned: bool


@dataclass(slots=True)
class MessageSearchRequestPayload:
    query: str
    conversation_id: str = ""
    limit: int = 50
    offset: int = 0
    archived_only: bool = False


@dataclass(slots=True)
class MessageSearchResultDescriptor:
    conversation_id: str
    conversation_title: str
    message_id: str
    sender_user_id: str
    text: str
    created_at_ms: int = 0
    attachment_id: str = ""
    filename: str = ""
    snippet: str = ""
    grouped_id: str = ""


@dataclass(slots=True)
class MessageSearchResponsePayload:
    results: list[MessageSearchResultDescriptor]
    next_offset: int = 0
    has_more: bool = False


@dataclass(slots=True)
class ArchivedMessageSearchResponsePayload(MessageSearchResponsePayload):
    archived_only: bool = True


@dataclass(slots=True)
class ConversationCreateRequestPayload:
    participant_user_ids: list[str]
    title: str = ""
    peer_kind: str = "group"
    channel_username: str = ""
    channel_description: str = ""
    auto_delete_seconds: int | None = None
    avatar_content_b64: str = ""


@dataclass(slots=True)
class ConversationOpenDirectRequestPayload:
    target_user_id: str


@dataclass(slots=True)
class SavedMessagesHistoryUpdateRequestPayload:
    conversation_id: str
    remove_conversation: bool


@dataclass(slots=True)
class SavedMessageGroupsRequestPayload:
    before: str = ""
    limit: int = 50


@dataclass(slots=True)
class SavedMessageGroupHistoryRequestPayload:
    group_id: str
    before_message_id: str = ""
    limit: int = 50


@dataclass(slots=True)
class ConversationHistoryUpdateRequestPayload:
    conversation_id: str
    remove_conversation: bool
    for_everyone: bool


@dataclass(slots=True)
class ChannelDeleteRequestPayload:
    conversation_id: str
    confirmed: bool


@dataclass(slots=True)
class AutoDeleteRequestPayload:
    conversation_id: str
    seconds: int | None
    conversation_ids: list[str] | None = None


@dataclass(slots=True)
class AutoDeleteResponsePayload:
    conversation_id: str
    seconds: int


@dataclass(slots=True)
class SavedMessagesHistoryUpdatedPayload:
    conversation_id: str
    removed: bool
    conversation: ConversationDescriptor | None = None


@dataclass(slots=True)
class SavedMessageGroupDescriptor:
    group_id: str
    kind: str
    title: str
    message_count: int
    last_message: MessageDescriptor
    source_conversation_id: str = ""
    peer_user_id: str = ""
    can_open_source: bool = False


@dataclass(slots=True)
class SavedMessageGroupsResponsePayload:
    conversation_id: str
    groups: list[SavedMessageGroupDescriptor]
    next_before: str = ""
    version: int = 0


@dataclass(slots=True)
class SavedMessageGroupHistoryResponsePayload:
    group_id: str
    group: SavedMessageGroupDescriptor
    conversation: ConversationDescriptor


@dataclass(slots=True)
class ConversationParticipantRequestPayload:
    conversation_id: str
    user_id: str


@dataclass(slots=True)
class ConversationSyncRequestPayload:
    cursors: dict[str, str] = field(default_factory=dict)
    versions: dict[str, int] = field(default_factory=dict)
    history_limits: dict[str, int] = field(default_factory=dict)
    before_message_ids: dict[str, str] = field(default_factory=dict)
    conversation_ids: list[str] | None = None
    preference_versions: dict[str, int] = field(default_factory=dict)


def conversation_scope_ids(value: object) -> list[str]:
    if not isinstance(value, list) or len(value) > 1000:
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
    try:
        valid = all(
            isinstance(item, str) and 0 < len(item.encode("utf-8")) <= 256
            for item in value
        )
    except UnicodeError:
        valid = False
    if not valid or len(set(value)) != len(value):
        raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
    return list(value)


@dataclass(slots=True)
class ConversationSyncResponsePayload:
    conversations: list[ConversationDescriptor]
    sync_mode: str = "snapshot"
    removed_conversation_ids: list[str] = field(default_factory=list)


@dataclass(slots=True)
class MessageDeliverPayload:
    conversation_id: str
    message_id: str
    sender_user_id: str
    text: str
    created_at_ms: int = 0
    attachment_id: str = ""
    filename: str = ""
    mime_type: str = ""
    size_bytes: int = 0
    reply_to_message_id: str = ""
    forwarded_from_conversation_id: str = ""
    forwarded_from_message_id: str = ""
    forwarded_from_sender_user_id: str = ""
    silent: bool = False
    scheduled_at_ms: int = 0
    scheduled: bool = False
    contact_card: ContactCardPayload | None = None
    formatting: dict[str, Any] | None = None
    checklist: "ChecklistDescriptor | None" = None
    story_reply_to_id: str = ""
    forwarded_from_name: str = ""
    document_media: dict[str, Any] | None = None
    call_action: CallMessagePayload | None = None
    schedule_repeat_period: int = 0
    poll: "PollDescriptor | None" = None
    media_unread: bool | None = None
    pin_action: PinMessageActionPayload | None = None
    mention_status: dict[str, Any] | None = None
    grouped_id: str = ""
    business_bot: dict[str, Any] | None = None


@dataclass(slots=True)
class MessageSendAttachmentRequestPayload:
    conversation_id: str
    caption: str
    filename: str
    mime_type: str
    content_b64: str
    size_bytes: int


@dataclass(slots=True)
class AttachmentFetchRequestPayload:
    attachment_id: str


@dataclass(slots=True)
class AttachmentFetchResponsePayload:
    attachment_id: str
    conversation_id: str
    uploader_user_id: str
    filename: str
    mime_type: str
    size_bytes: int
    content_b64: str


@dataclass(slots=True)
class AttachmentFetchChunkRequestPayload:
    attachment_id: str
    offset_bytes: int
    limit_bytes: int = MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES


@dataclass(slots=True)
class AttachmentFetchChunkResponsePayload:
    attachment_id: str
    conversation_id: str
    uploader_user_id: str
    filename: str
    mime_type: str
    size_bytes: int
    offset_bytes: int
    complete: bool
    content_b64: str


@dataclass(slots=True)
class RemoteSessionStatePayload:
    remote_session_id: str
    state: str
    target_user_id: str
    target_device_id: str


@dataclass(slots=True)
class RemoteRelayAssignmentPayload:
    remote_session_id: str
    state: str
    relay_region: str
    relay_endpoint: str


@dataclass(slots=True)
class RemoteSessionTerminatedPayload:
    remote_session_id: str
    state: str
    detail: str


@dataclass(slots=True)
class RemoteRendezvousCandidate:
    kind: str  # "host" | "srflx" | "relay"
    address: str
    port: int
    priority: int


@dataclass(slots=True)
class RemoteRendezvousInfoPayload:
    remote_session_id: str
    state: str
    candidates: list[RemoteRendezvousCandidate]
    relay_region: str
    relay_endpoint: str
    # M106 / D9: AES-256-GCM key shared by both peers for media-plane AEAD,
    # base64-encoded. Empty string means the session is unencrypted (legacy).
    # The control plane is treated as already-trusted here; future work
    # negotiates the key without putting it on the wire.
    relay_key_b64: str = ""


# Input events are small and vary by kind, so carry a generic payload dict
# alongside the kind string. Dispatch validates required fields per kind.
@dataclass(slots=True)
class RemoteInputEventRequestPayload:
    remote_session_id: str
    kind: str  # "key" | "mouse_move" | "mouse_button" | "scroll"
    data: dict[str, Any]


@dataclass(slots=True)
class RemoteInputAckPayload:
    remote_session_id: str
    sequence: int
    kind: str


@dataclass(slots=True)
class HeartbeatPingRequestPayload:
    client_timestamp_ms: int = 0


@dataclass(slots=True)
class HeartbeatAckPayload:
    session_id: str
    server_timestamp_ms: int
    client_timestamp_ms: int


@dataclass(slots=True)
class PresenceQueryRequestPayload:
    user_ids: list[str]


@dataclass(slots=True)
class PresenceUserStatus:
    user_id: str
    online: bool
    last_seen_at_ms: int
    approximate: str = ""


@dataclass(slots=True)
class PresenceQueryResponsePayload:
    users: list[PresenceUserStatus]
    server_timestamp_ms: int


@dataclass(slots=True)
class PushTokenRegisterRequestPayload:
    """Mobile client tells the server which platform-issued push token (FCM
    registration ID, APNs device token, …) corresponds to its session/device,
    so the server can deliver wake-ups when the TCP control plane is offline.

    `platform` is the free-form transport label: "fcm" / "apns" / "wns" /
    "mock" — server treats it opaquely and just stores it alongside the
    token so a future delivery worker can pick the right transport.
    """
    platform: str
    token: str


@dataclass(slots=True)
class PushTokenUnregisterRequestPayload:
    platform: str
    token: str


@dataclass(slots=True)
class PushTokenAckPayload:
    platform: str
    token: str
    registered: bool  # True for register, False for unregister


@dataclass(slots=True)
class PushTokenDescriptor:
    user_id: str
    device_id: str
    platform: str
    token: str
    registered_at_ms: int


@dataclass(slots=True)
class PushTokenListResponsePayload:
    tokens: list[PushTokenDescriptor]


@dataclass(slots=True)
class AttachmentUploadInitRequestPayload:
    """Begin a chunked upload. The 1 MB inline send-attachment path is still
    fast for small files; this path lifts the cap up to 64 MB by streaming."""
    conversation_id: str
    filename: str
    mime_type: str
    total_size_bytes: int
    options: dict[str, Any] | None = None


@dataclass(slots=True)
class AttachmentUploadInitResponsePayload:
    upload_id: str
    chunk_size: int  # server-suggested max chunk byte size for the client


@dataclass(slots=True)
class AttachmentUploadChunkRequestPayload:
    upload_id: str
    sequence: int      # 0-based monotonic chunk index
    content_b64: str


@dataclass(slots=True)
class AttachmentUploadChunkAckPayload:
    upload_id: str
    sequence: int
    received_bytes: int  # cumulative bytes received so far


@dataclass(slots=True)
class AttachmentUploadCompleteRequestPayload:
    upload_id: str
    caption: str = ""


@dataclass(slots=True)
class AttachmentUploadInitOnceRequestPayload(AttachmentUploadInitRequestPayload):
    request_id: str = ""


@dataclass(slots=True)
class AttachmentUploadChunkOnceRequestPayload(AttachmentUploadChunkRequestPayload):
    request_id: str = ""


@dataclass(slots=True)
class AttachmentUploadCompleteOnceRequestPayload(AttachmentUploadCompleteRequestPayload):
    request_id: str = ""


@dataclass(slots=True)
class PhotoAlbumUploadInitRequestPayload:
    conversation_id: str
    request_id: str
    files: list[dict]
    options: dict[str, Any] | None = None


@dataclass(slots=True)
class PhotoAlbumUploadCompleteRequestPayload:
    upload_id: str
    request_id: str


@dataclass(slots=True)
class PhotoAlbumSendResponsePayload:
    conversation_id: str
    request_id: str
    message_ids: list[str]
    messages: list[MessageDeliverPayload]
    replayed: bool


@dataclass(slots=True)
class PhotoAlbumForwardRequestPayload:
    source_conversation_id: str
    source_message_ids: list[str]
    target_conversation_id: str
    request_id: str
    drop_author: bool = False
    drop_media_captions: bool = False
    silent: bool = False
    scheduled_at_ms: int = 0


@dataclass(slots=True)
class PhotoAlbumForwardResponsePayload:
    source_conversation_id: str
    source_message_ids: list[str]
    conversation_id: str
    request_id: str
    message_ids: list[str]
    messages: list[MessageDeliverPayload]
    replayed: bool
    drop_author: bool
    drop_media_captions: bool
    silent: bool = False


@dataclass(slots=True)
class PhoneOtpRequestPayload:
    """Request delivery of a sign-in code through the configured SMS provider."""
    phone_number: str  # E.164 format, e.g. "+15551234567"


@dataclass(slots=True)
class PhoneOtpRequestResponsePayload:
    phone_number: str
    code_length: int
    expires_in_seconds: int
    supports_signup: bool = False


@dataclass(slots=True)
class PhoneOtpVerifyRequestPayload:
    """Submit the 6-digit code the user typed in. Server creates / re-uses a
    user keyed by phone number, mints a session, and returns the same shape
    LOGIN_RESPONSE would produce so client code paths converge."""
    phone_number: str
    code: str
    device_id: str
    display_name: str = ""
    two_fa_code: str = ""
    require_signup: bool = False
    first_name: str | None = None
    last_name: str | None = None


@dataclass(slots=True)
class PhoneOtpVerifyResponsePayload:
    session_id: str
    user_id: str
    display_name: str
    device_id: str
    new_account: bool


# ---- M94 TOTP 2FA ----

@dataclass(slots=True)
class TwoFaEnableResponsePayload:
    """Server-issued enrollment material. Client renders the URI as a QR
    code, the user scans into an authenticator app, then submits the first
    code via TWO_FA_VERIFY_REQUEST to flip 2FA on."""
    secret: str          # base32-encoded TOTP secret
    provisioning_uri: str  # otpauth://totp/...


@dataclass(slots=True)
class TwoFaVerifyRequestPayload:
    code: str            # 6-digit TOTP code from the authenticator app


@dataclass(slots=True)
class TwoFaVerifyResponsePayload:
    enabled: bool


@dataclass(slots=True)
class TwoFaDisableRequestPayload:
    code: str            # require a fresh TOTP to turn 2FA off


# ---- M95 account lifecycle ----

@dataclass(slots=True)
class AccountExportResponsePayload:
    """Account summary and visible activity. Device and push registrations
    carry descriptive metadata without live credentials."""
    exported_at_ms: int
    user_id: str
    profile: dict[str, Any]
    devices: list[dict[str, Any]]
    sessions: list[dict[str, Any]]
    contacts: list[dict[str, Any]]
    push_tokens: list[dict[str, Any]]
    authored_messages: list[dict[str, Any]]
    call_history: list[dict[str, Any]] = field(default_factory=list)
    conferences: list[dict[str, Any]] = field(default_factory=list)
    saved_gifs: list[dict[str, Any]] = field(default_factory=list)
    sticker_library: dict[str, Any] = field(default_factory=dict)
    notification_tones: list[dict[str, Any]] = field(default_factory=list)
    reaction_notification_settings: dict[str, Any] = field(default_factory=dict)
    private_message_pins: list[dict[str, str]] = field(default_factory=list)
    quick_reply_media: list[dict[str, Any]] = field(default_factory=list)

@dataclass(slots=True)
class AccountArchiveIndexRequestPayload:
    after_chat_id: str
    include_chats: bool
    sections: list[str]


@dataclass(slots=True)
class AccountArchiveIndexResponsePayload:
    user_id: str
    metadata_json: str
    chats: list[dict[str, Any]]
    next_after_chat_id: str


@dataclass(slots=True)
class AccountDeleteRequestPayload:
    """Confirms the deletion intent: server verifies password (+ TOTP code
    if 2FA is enabled). This is a two-factor confirmation by design — losing
    the account is irreversible."""
    password: str
    two_fa_code: str = ""


@dataclass(slots=True)
class AccountDeleteResponsePayload:
    user_id: str
    sessions_revoked: int
    devices_removed: int
    push_tokens_removed: int
    messages_tombstoned: int
    contacts_removed: int


@dataclass(slots=True)
class AccountInactivityRequestPayload:
    days: int | None = None
    revision: int | None = None
    scope: str | None = None


@dataclass(slots=True)
class AccountInactivityResponsePayload:
    user_id: str
    days: int
    revision: int
    configured: bool
    expiration_enforced: bool
    account_scope: str = ""


# ---- M98 block + mute ----

@dataclass(slots=True)
class BlockUserRequestPayload:
    """target_user_id is the user being added to / removed from the actor's
    block list. Block is one-directional in our model: A blocking B prevents
    B from sending DMs to A but doesn't affect groups they share."""
    target_user_id: str


@dataclass(slots=True)
class BlockUserAckPayload:
    target_user_id: str
    blocked: bool  # true after BLOCK_USER, false after UNBLOCK_USER


@dataclass(slots=True)
class BlockedUserDescriptor:
    user_id: str
    blocked_at_ms: int
    display_name: str = ""


@dataclass(slots=True)
class BlockedUsersListResponsePayload:
    blocked: list[BlockedUserDescriptor]


@dataclass(slots=True)
class ConversationMuteUpdateRequestPayload:
    """muted_until_ms semantics:
       0  -> not muted (un-mute)
      -1  -> muted forever
       N  -> muted until wall-clock ms epoch N
    """
    conversation_id: str
    muted_until_ms: int


@dataclass(slots=True)
class ConversationMuteUpdateResponsePayload:
    conversation_id: str
    muted_until_ms: int


# ---- M99 drafts ----

@dataclass(slots=True)
class DraftSaveRequestPayload:
    """Save / overwrite the draft for (current user, conversation_id).
    Empty text auto-clears the draft (same UX as Telegram). Optional
    reply_to_message_id lets a half-typed reply follow the user across
    devices."""
    conversation_id: str
    text: str
    reply_to_message_id: str = ""
    formatting: dict[str, Any] | None = None


@dataclass(slots=True)
class DraftDescriptor:
    conversation_id: str
    text: str
    reply_to_message_id: str
    updated_at_ms: int
    formatting: dict[str, Any] | None = None


@dataclass(slots=True)
class DraftSaveResponsePayload:
    draft: DraftDescriptor
    cleared: bool   # true when an empty text auto-cleared the entry


@dataclass(slots=True)
class DraftListResponsePayload:
    drafts: list[DraftDescriptor]


@dataclass(slots=True)
class DraftClearRequestPayload:
    conversation_id: str


@dataclass(slots=True)
class DraftClearResponsePayload:
    conversation_id: str
    cleared: bool   # false if there was nothing to clear


# ---- M100 pinned + archived chats (per-user) ----

@dataclass(slots=True)
class ConversationUnreadMarkUpdateRequestPayload:
    conversation_id: str
    unread_mark: bool


@dataclass(slots=True)
class ConversationUnreadMarkUpdateResponsePayload:
    conversation_id: str
    unread_mark: bool


@dataclass(slots=True)
class ConversationPinToggleRequestPayload:
    """Toggle the per-user pinned flag for a conversation. `pinned=true`
    pins, `pinned=false` unpins. Pinning is a per-user preference — bob
    pinning conv_alice_bob does not affect alice's view."""
    conversation_id: str
    pinned: bool


@dataclass(slots=True)
class ConversationPinToggleResponsePayload:
    conversation_id: str
    pinned: bool


@dataclass(slots=True)
class ConversationArchiveToggleRequestPayload:
    """Same shape as pin: per-user archive flag. Archived conversations
    typically render in a separate list on the client; the server just
    persists the flag and exposes it via conversation_sync."""
    conversation_id: str
    archived: bool


@dataclass(slots=True)
class ConversationArchiveToggleResponsePayload:
    conversation_id: str
    archived: bool


# ---- M101 profile + group avatars ----

@dataclass(slots=True)
class ProfileAvatarUpdateRequestPayload:
    """Set or clear the actor's profile avatar. Empty `attachment_id`
    clears it (revert to default). The bytes themselves come from the
    chunked upload pipeline — we only persist the pointer here."""
    avatar_attachment_id: str


@dataclass(slots=True)
class ProfileAvatarUpdateResponsePayload:
    user_id: str
    avatar_attachment_id: str


@dataclass(slots=True)
class ProfilePhotosRequestPayload:
    photo_id: str = ""
    revision: int | None = None


@dataclass(slots=True)
class ProfilePhotosResponsePayload:
    user_id: str
    revision: int
    current_photo_id: str
    photo_ids: list[str]


@dataclass(slots=True)
class PersonalChannelRequestPayload:
    conversation_id: str = ""
    revision: int | None = None


@dataclass(slots=True)
class GifCatalogRequestPayload:
    actor: str = ""
    query: str = ""
    offset: str = ""


@dataclass(slots=True)
class GifCatalogItemRequestPayload:
    actor: str = ""
    scope: str = ""
    revision: int | None = None
    id: str = ""
    saved: bool | None = None


@dataclass(slots=True)
class GifItemPayload:
    id: str
    attachment_id: str
    filename: str
    mime_type: str
    document_media: dict[str, object]
    saved: bool


@dataclass(slots=True)
class GifCatalogResponsePayload:
    user_id: str
    scope: str
    revision: int
    items: list[GifItemPayload]
    next_offset: str = ""


@dataclass(slots=True)
class GifLibraryUpdateResponsePayload:
    user_id: str
    scope: str
    revision: int
    saved: bool
    changed: bool


@dataclass(slots=True)
class StickerCatalogRequestPayload:
    actor: str = ""
    query: str = ""
    set_id: str = ""
    offset: str = ""
    set_kind: str = "regular"


@dataclass(slots=True)
class StickerLibraryRequestPayload:
    actor: str = ""
    scope: str = ""
    revision: int | None = None
    id: str = ""
    operation: str = ""
    enabled: bool | None = None


@dataclass(slots=True)
class StickerSetRequestPayload:
    actor: str = ""
    title: str = ""
    short_name: str = ""
    attachment_ids: list[str] = field(default_factory=list)
    set_id: str = ""
    revision: int | None = None


@dataclass(slots=True)
class PersonalChannelDescriptor:
    conversation_id: str
    title: str
    username: str
    subscriber_count: int
    latest_message_id: str = ""
    latest_message_text: str = ""
    latest_message_at_ms: int = 0
    avatar_attachment_id: str = ""


@dataclass(slots=True)
class PersonalChannelResponsePayload:
    user_id: str
    revision: int
    channel: PersonalChannelDescriptor | None
    choices: list[PersonalChannelDescriptor]


@dataclass(slots=True)
class ConversationAvatarUpdateRequestPayload:
    """Set or clear a group/conversation avatar. Only participants may
    update; UNKNOWN_CONVERSATION + CONVERSATION_ACCESS_DENIED enforced."""
    conversation_id: str
    avatar_attachment_id: str


@dataclass(slots=True)
class ConversationAvatarUpdateResponsePayload:
    conversation_id: str
    avatar_attachment_id: str


@dataclass(slots=True)
class AvatarUploadRequestPayload:
    content_b64: str
    conversation_id: str = ""


@dataclass(slots=True)
class UserAvatarGetRequestPayload:
    user_id: str


@dataclass(slots=True)
class UserAvatarResponsePayload:
    user_id: str
    avatar_attachment_id: str


# ---- M102 polls ----

@dataclass(slots=True)
class PollCreateRequestPayload:
    """Author posts a poll into a conversation. The question goes into
    `text`; `options` is a list of option strings. `multiple_choice`
    flips between Telegram's "single answer" and "multiple answers"
    poll modes."""
    conversation_id: str
    question: str
    options: list[str]
    multiple_choice: bool = False
    settings: dict[str, Any] | None = None
    photo_b64: str = ""


@dataclass(slots=True)
class PollVoteRequestPayload:
    """User votes on (conversation_id, message_id). `option_indices` is
    a list because multiple-choice polls accept >=1 indices in a single
    request. For single-choice polls only the first index is honored;
    sending more is rejected."""
    conversation_id: str
    message_id: str
    option_indices: list[int]


@dataclass(slots=True)
class PollAddOptionRequestPayload:
    conversation_id: str
    message_id: str
    text: str


@dataclass(slots=True)
class PollVotersRequestPayload:
    conversation_id: str
    message_id: str
    option: int
    offset: int
    limit: int
    revision: int


@dataclass(slots=True)
class PollCloseRequestPayload:
    """Close voting. Only the poll author may invoke; everyone else
    receives POLL_CLOSE_DENIED."""
    conversation_id: str
    message_id: str


@dataclass(slots=True)
class PollUpdatedPayload:
    """Server -> all participants whenever a poll's tallies or closed
    state change. Carries the canonical post-state of the poll so the
    client can re-render without recomputing."""
    conversation_id: str
    message_id: str
    poll: PollDescriptor
    sender_user_id: str = ""
    question: str = ""
    created_at_ms: int = 0
    created: bool = False
    attachment_id: str = ""
    filename: str = ""
    mime_type: str = ""
    size_bytes: int = 0


@dataclass(slots=True)
class ChecklistTask:
    task_id: int
    text: str
    done_by: str = ""
    done_at_ms: int = 0


@dataclass(slots=True)
class ChecklistDescriptor:
    tasks: list[ChecklistTask]
    allow_add: bool
    allow_mark: bool
    revision: int


@dataclass(slots=True)
class ChecklistCreateRequestPayload:
    conversation_id: str
    title: str
    tasks: list[str]
    allow_add: bool
    allow_mark: bool
    silent: bool
    scheduled_at_ms: int


@dataclass(slots=True)
class ChecklistUpdateRequestPayload:
    conversation_id: str
    message_id: str
    revision: int
    task_id: int
    done: bool | None
    new_task: str


@dataclass(slots=True)
class StoryPublishRequestPayload:
    caption: str
    audience: str
    selected_user_ids: list[str]
    duration_hours: int
    on_profile: bool
    content_b64: str
    mime_type: str = "image/png"


@dataclass(slots=True)
class StoryListRequestPayload:
    owner_user_id: str
    section: str
    before: str


@dataclass(slots=True)
class StoryPhotoRequestPayload:
    story_id: str
    mark_viewed: bool


@dataclass(slots=True)
class StoryReadRequestPayload:
    story_id: str
    record_view: bool


@dataclass(slots=True)
class StoryReplyRequestPayload:
    story_id: str
    text: str
    send_key: str
    formatting: dict | None


@dataclass(slots=True)
class StoryAlbumRequestPayload:
    owner_user_id: str
    album_id: str
    operation: str
    revision: int
    title: str
    story_ids: list[str]


@dataclass(slots=True)
class StoryAlbumLinkRequestPayload:
    owner_user_id: str
    album_id: str


@dataclass(slots=True)
class StoryAlbumResolveRequestPayload:
    url: str


@dataclass(slots=True)
class StoryAlbumsReorderRequestPayload:
    owner_user_id: str
    revision: int
    album_ids: list[str]


@dataclass(slots=True)
class StoryViewersRequestPayload:
    story_id: str
    liked_only: bool
    before: str


@dataclass(slots=True)
class StoryLikeRequestPayload:
    story_id: str
    liked: bool


@dataclass(slots=True)
class StoryManageRequestPayload:
    story_id: str
    operation: str


@dataclass(slots=True)
class StoryManageBatchRequestPayload:
    story_ids: list[str]
    operation: str
    request_id: str


# ---- M103 group permissions + admin roles ----

@dataclass(slots=True)
class ConversationRoleUpdateRequestPayload:
    """Set the target_user_id's role in a conversation. Only owners can
    promote a member to admin or demote an admin to member. The owner
    role itself is immutable — there is exactly one owner (the
    creator), and they can't be demoted via this RPC."""
    conversation_id: str
    target_user_id: str
    role: str  # "admin" | "member"


@dataclass(slots=True)
class PresenceUpdatePayload:
    """Pushed to peers (anyone sharing a conversation) when a user's online
    state transitions. Subscribers update their local presence cache without
    needing to poll PRESENCE_QUERY_REQUEST."""
    user_id: str
    online: bool
    last_seen_at_ms: int
    approximate: str = ""


def make_envelope(
    message_type: MessageType,
    *,
    correlation_id: str,
    session_id: str = "",
    actor_user_id: str = "",
    sequence: int = 0,
) -> dict[str, Any]:
    return Envelope(
        type=message_type,
        correlation_id=correlation_id,
        session_id=session_id,
        actor_user_id=actor_user_id,
        sequence=sequence,
    ).to_dict()


def parse_request(message: dict[str, Any]) -> RequestMessage:
    payload = message.get("payload", {})
    message_type = MessageType(message["type"])
    return RequestMessage(
        envelope=Envelope(
            type=message_type,
            correlation_id=message.get("correlation_id", "corr_missing"),
            session_id=message.get("session_id", ""),
            actor_user_id=message.get("actor_user_id", ""),
            sequence=message.get("sequence", 0),
        ),
        payload=parse_request_payload(message_type, payload),
    )


def parse_request_payload(message_type: MessageType, payload: dict[str, Any]) -> Any:
    if message_type == MessageType.VOICE_PRIVACY_SET_REQUEST:
        return VoicePrivacySetRequestPayload(payload.get("revision", -1), payload.get("audience", ""),
                                             payload.get("always", []), payload.get("never", []))
    if message_type == MessageType.VOICE_PRIVACY_GET_REQUEST:
        return {}
    if message_type == MessageType.POLL_ADD_OPTION_REQUEST:
        return PollAddOptionRequestPayload(payload.get("conversation_id", ""), payload.get("message_id", ""),
                                           payload.get("text", ""))
    if message_type == MessageType.POLL_VOTERS_REQUEST:
        return PollVotersRequestPayload(
            payload.get("conversation_id", ""), payload.get("message_id", ""),
            payload.get("option", -1), payload.get("offset", 0), payload.get("limit", 20), payload.get("revision", 0),
        )
    if message_type == MessageType.GROUP_PROFILE_UPDATE_REQUEST:
        return GroupProfileUpdateRequestPayload(payload.get("conversation_id", ""), payload.get("title", ""),
                                                payload.get("description", ""), payload.get("version", -1))
    if message_type in (MessageType.PEER_BUSINESS_HOURS_REQUEST, MessageType.PEER_PROFILE_DETAILS_REQUEST):
        return PeerConversationRequestPayload(payload.get("conversation_id", ""))
    if message_type == MessageType.BUSINESS_BOT_CONNECTIONS_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"after_owner_user_id", "limit"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotConnectionsRequestPayload(**payload)
    if message_type in (MessageType.BUSINESS_BOT_EVENTS_REQUEST, MessageType.BUSINESS_BOT_PHOTO_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_FILE_EVENTS_REQUEST, MessageType.BUSINESS_BOT_VOICE_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_MUSIC_EVENTS_REQUEST, MessageType.BUSINESS_BOT_VIDEO_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_VIDEO_NOTE_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_ANIMATION_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_STICKER_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_EDIT_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_DELETION_EVENTS_REQUEST,
                        MessageType.BUSINESS_BOT_MEDIA_DELETION_EVENTS_REQUEST):
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "after_event_id", "limit"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotEventsRequestPayload(**payload)
    if message_type in (MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST, MessageType.BUSINESS_BOT_FILE_CHUNK_REQUEST,
                        MessageType.BUSINESS_BOT_VOICE_CHUNK_REQUEST, MessageType.BUSINESS_BOT_MUSIC_CHUNK_REQUEST,
                        MessageType.BUSINESS_BOT_VIDEO_CHUNK_REQUEST, MessageType.BUSINESS_BOT_VIDEO_NOTE_CHUNK_REQUEST,
                        MessageType.BUSINESS_BOT_ANIMATION_CHUNK_REQUEST,
                        MessageType.BUSINESS_BOT_STICKER_CHUNK_REQUEST):
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "pause_revision", "conversation_id",
                "message_id", "attachment_id", "offset_bytes", "limit_bytes"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if message_type == MessageType.BUSINESS_BOT_PHOTO_CHUNK_REQUEST:
            return BusinessBotPhotoChunkRequestPayload(**payload)
        return BusinessBotAttachmentChunkRequestPayload(**payload)
    if message_type in (MessageType.BUSINESS_BOT_DELETE_MESSAGES_REQUEST,
                        MessageType.BUSINESS_BOT_DELETE_RECEIVED_MESSAGES_REQUEST):
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "pause_revision", "conversation_id",
                "message_ids", "request_id"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotDeleteMessagesRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_SET_USERNAME_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"owner_user_id", "connection_id", "username"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotSetUsernameRequestPayload(**payload)
    if message_type in (MessageType.BUSINESS_BOT_SET_PHOTO_REQUEST,
                        MessageType.BUSINESS_BOT_SET_PUBLIC_PHOTO_REQUEST):
        if not isinstance(payload, dict) or set(payload) != {"owner_user_id", "connection_id", "content_b64"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotSetPhotoRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_SET_BIO_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"owner_user_id", "connection_id", "bio"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotSetBioRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_SET_NAME_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "first_name", "last_name"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotSetNameRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_MARK_READ_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "pause_revision", "conversation_id", "message_id"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotMarkReadRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_REPLY_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {
                "owner_user_id", "connection_id", "pause_revision", "conversation_id",
                "request_id", "text", "reply_to_message_id"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotReplyRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOT_CHAT_GET_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"conversation_id"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return PeerConversationRequestPayload(payload["conversation_id"])
    if message_type == MessageType.BUSINESS_BOT_CHAT_UPDATE_REQUEST:
        if (not isinstance(payload, dict) or set(payload) != {
                "conversation_id", "configuration_revision", "pause_revision", "action"}
                or not isinstance(payload["action"], str)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return BusinessBotChatUpdateRequestPayload(**payload)
    if message_type == MessageType.BUSINESS_BOTS_GET_REQUEST:
        if not isinstance(payload, dict) or payload:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Bot settings get accepts an empty payload.")
        return {}
    if message_type == MessageType.BUSINESS_BOTS_LOOKUP_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"query"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Supply only a bot username query.")
        return BusinessBotsLookupRequestPayload(payload["query"])
    if message_type == MessageType.BUSINESS_BOTS_UPDATE_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"revision", "configuration"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD, "Supply bot settings and their revision.")
        return BusinessBotsUpdateRequestPayload(payload["revision"], payload["configuration"])
    if message_type == MessageType.BUSINESS_HOURS_UPDATE_REQUEST:
        return BusinessHoursUpdateRequestPayload(payload.get("enabled"), payload.get("timezone", ""),
                                                 payload.get("week"), payload.get("revision", -1))
    if message_type in (MessageType.BUSINESS_HOURS_GET_REQUEST, MessageType.BUSINESS_TIMEZONES_REQUEST):
        return {}
    if message_type in (MessageType.BUSINESS_AUTOMATION_GET_REQUEST, MessageType.BUSINESS_AUTOMATION_UPDATE_REQUEST):
        return BusinessAutomationRequestPayload(payload.get("kind", ""), payload.get("revision", -1), payload.get("rule"))
    if message_type in (MessageType.BUSINESS_LINK_MUTATE_REQUEST, MessageType.BUSINESS_LINK_RESOLVE_REQUEST):
        return BusinessLinkRequestPayload(payload.get("id", ""), payload.get("operation", ""), payload.get("revision", -1),
                                          payload.get("title", ""), payload.get("text", ""), payload.get("formatting"))
    if message_type in (MessageType.BUSINESS_LINKS_GET_REQUEST, MessageType.BUSINESS_INTRO_GET_REQUEST,
                        MessageType.BUSINESS_LOCATION_GET_REQUEST, MessageType.BIRTHDAY_GET_REQUEST):
        return {}
    if message_type == MessageType.BUSINESS_INTRO_UPDATE_REQUEST:
        return BusinessIntroUpdateRequestPayload(payload.get("title", ""), payload.get("description", ""),
                                                 payload.get("greeting_icon", ""), payload.get("revision", -1))
    if message_type == MessageType.BUSINESS_LOCATION_UPDATE_REQUEST:
        return BusinessLocationUpdateRequestPayload(payload.get("address", ""), payload.get("latitude_e6"),
                                                     payload.get("longitude_e6"), payload.get("revision", -1))
    if message_type == MessageType.BIRTHDAY_UPDATE_REQUEST:
        return BirthdayUpdateRequestPayload(payload.get("revision", -1), payload.get("date"), payload.get("privacy"))
    if message_type == MessageType.QUICK_REPLY_SEND_REQUEST:
        return QuickReplySendRequestPayload(
            payload.get("conversation_id", ""), payload.get("id", ""),
            payload.get("revision", 0), payload.get("send_key", ""),
        )
    if message_type in (MessageType.QUICK_REPLY_GET_REQUEST, MessageType.QUICK_REPLY_UPDATE_REQUEST,
                        MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                        MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                        MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST,
                        MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST,
                        MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST,
                        MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST):
        mutation = QuickReplyRequestPayload(
            payload.get("id", ""), payload.get("operation", ""), payload.get("revision", 0),
            payload.get("name", ""), payload.get("message_id", ""), payload.get("message_ids", []), payload.get("text", ""),
            payload.get("formatting"), payload.get("sticker_id", ""), payload.get("gif_id", ""),
            payload.get("photo_id", ""), payload.get("file_id", ""), payload.get("voice_id", ""),
            payload.get("video_note_id", ""),
        )
        if message_type in (MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST):
            request_type = (QuickReplyPhotoAlbumUploadInitRequestPayload
                            if message_type == MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_INIT_REQUEST
                            else QuickReplyPhotoBatchUploadInitRequestPayload)
            return request_type(
                mutation, payload.get("files", []), payload.get("request_id", ""),
            )
        if message_type in (MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST,
                            MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST):
            request_type = {
                MessageType.QUICK_REPLY_PHOTO_UPLOAD_INIT_REQUEST: QuickReplyPhotoUploadInitRequestPayload,
                MessageType.QUICK_REPLY_FILE_UPLOAD_INIT_REQUEST: QuickReplyFileUploadInitRequestPayload,
                MessageType.QUICK_REPLY_VOICE_UPLOAD_INIT_REQUEST: QuickReplyVoiceUploadInitRequestPayload,
                MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_INIT_REQUEST: QuickReplyVideoNoteUploadInitRequestPayload,
            }[message_type]
            return request_type(
                mutation, payload.get("filename", ""), payload.get("mime_type", ""),
                payload.get("total_size_bytes", 0), payload.get("request_id", ""),
            )
        return mutation
    if message_type == MessageType.QUICK_REPLY_PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST:
        return QuickReplyPhotoAlbumUploadCompleteRequestPayload(
            payload.get("upload_id", ""), payload.get("request_id", ""),
        )
    if message_type == MessageType.QUICK_REPLY_PHOTO_BATCH_UPLOAD_COMPLETE_REQUEST:
        return QuickReplyPhotoBatchUploadCompleteRequestPayload(
            payload.get("upload_id", ""), payload.get("request_id", ""),
        )
    if message_type in (MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST,
                        MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST,
                        MessageType.QUICK_REPLY_VOICE_UPLOAD_COMPLETE_REQUEST,
                        MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST):
        request_type = {
            MessageType.QUICK_REPLY_PHOTO_UPLOAD_COMPLETE_REQUEST: QuickReplyPhotoUploadCompleteRequestPayload,
            MessageType.QUICK_REPLY_FILE_UPLOAD_COMPLETE_REQUEST: QuickReplyFileUploadCompleteRequestPayload,
            MessageType.QUICK_REPLY_VOICE_UPLOAD_COMPLETE_REQUEST: QuickReplyVoiceUploadCompleteRequestPayload,
            MessageType.QUICK_REPLY_VIDEO_NOTE_UPLOAD_COMPLETE_REQUEST: QuickReplyVideoNoteUploadCompleteRequestPayload,
        }[message_type]
        return request_type(
            payload.get("upload_id", ""), payload.get("request_id", ""),
        )
    if message_type == MessageType.QUICK_REPLIES_LIST_REQUEST:
        return {}
    if message_type == MessageType.EMOJI_STATUS_CATALOG_REQUEST:
        return EmojiStatusCatalogRequestPayload(payload.get("actor", ""))
    if message_type in (MessageType.EMOJI_STATUS_SET_REQUEST,
                        MessageType.EMOJI_STATUS_DOCUMENT_SET_REQUEST,
                        MessageType.EMOJI_STATUS_COLLECTIBLE_SET_REQUEST):
        return EmojiStatusSetRequestPayload(
            payload.get("text", ""), payload.get("duration_seconds", 0), payload.get("revision", -1),
            payload.get("document_id", ""),
            payload.get("collectible_id", ""),
        )
    if message_type == MessageType.NOTIFICATION_ACTIVITY_LIST_REQUEST:
        return NotificationActivityListRequestPayload(payload.get("cursor", ""), payload.get("limit", 100))
    if message_type == MessageType.NOTIFICATION_ACTIVITY_GET_REQUEST:
        return NotificationActivityGetRequestPayload(
            payload.get("conversation_id", ""), payload.get("message_id", ""), payload.get("event_id", ""),
        )
    if message_type == MessageType.NOTIFICATION_ACTIVITY_READ_REQUEST:
        return NotificationActivityReadRequestPayload(
            payload.get("conversation_id", ""), payload.get("message_id", ""), payload.get("event_ids", []),
        )
    if message_type == MessageType.FAVORITE_REACTION_SETTINGS_GET_REQUEST:
        if not isinstance(payload, dict) or payload:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return {}
    if message_type == MessageType.FAVORITE_REACTION_SETTINGS_UPDATE_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"revision", "emoji"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return FavoriteReactionSettingsUpdateRequestPayload(payload["revision"], payload["emoji"])
    if message_type == MessageType.REACTION_NOTIFICATION_SETTINGS_GET_REQUEST:
        return {}
    if message_type == MessageType.REACTION_NOTIFICATION_SETTINGS_UPDATE_REQUEST:
        return ReactionNotificationSettingsUpdateRequestPayload(
            payload.get("revision", -1), payload.get("messages_from"),
            payload.get("poll_votes_from"), payload.get("show_previews"),
        )
    if message_type == MessageType.NOTIFICATION_TONES_LIST_REQUEST:
        return {}
    if message_type == MessageType.NOTIFICATION_TONE_UPLOAD_REQUEST:
        return NotificationToneUploadRequestPayload(
            payload.get("file_name", ""), payload.get("mime_type", ""), payload.get("content_b64", ""),
        )
    if message_type in (MessageType.NOTIFICATION_TONE_GET_REQUEST, MessageType.NOTIFICATION_TONE_DELETE_REQUEST):
        return NotificationToneRequestPayload(payload.get("tone_id", ""))
    if message_type == MessageType.NOTIFICATION_TONE_SAVE_REQUEST:
        return NotificationToneSaveRequestPayload(payload.get("conversation_id", ""), payload.get("message_id", ""))
    if message_type == MessageType.NOTIFICATION_ACTOR_POLICY_REQUEST:
        if (not isinstance(payload, dict) or set(payload) != {"sender_user_id"}
                or not isinstance(payload["sender_user_id"], str) or not payload["sender_user_id"]):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return NotificationActorPolicyRequestPayload(payload["sender_user_id"])
    if message_type == MessageType.NOTIFICATION_RULES_GET_REQUEST:
        return {}
    if message_type == MessageType.NOTIFICATION_RULES_UPDATE_REQUEST:
        return NotificationRulesUpdateRequestPayload(
            payload.get("revision", -1), payload.get("category", ""), payload.get("enabled"),
            payload.get("exceptions", []), payload.get("category_muted_until_ms"), payload.get("clear_exceptions", False),
            payload.get("category_sound_enabled"), payload.get("category_tone_id"),
        )
    if message_type == MessageType.LOGIN_REQUEST:
        return LoginRequestPayload(
            username=payload["username"],
            password=payload["password"],
            device_id=payload["device_id"],
            two_fa_code=payload.get("two_fa_code", ""),
        )
    if message_type in (MessageType.CONVERSATION_CREATE, MessageType.CONVERSATION_CREATE_WITH_AVATAR):
        return ConversationCreateRequestPayload(
            participant_user_ids=payload.get("participant_user_ids", []),
            title=payload.get("title", ""),
            peer_kind=payload.get("peer_kind", "group"),
            channel_username=payload.get("channel_username", ""),
            channel_description=payload.get("channel_description", ""),
            auto_delete_seconds=payload.get("auto_delete_seconds"),
            avatar_content_b64=payload["avatar_content_b64"] if message_type == MessageType.CONVERSATION_CREATE_WITH_AVATAR else "",
        )
    if message_type == MessageType.CONVERSATION_OPEN_DIRECT_REQUEST:
        return ConversationOpenDirectRequestPayload(target_user_id=payload["target_user_id"])
    if message_type == MessageType.SAVED_MESSAGES_GROUPS_REQUEST:
        return SavedMessageGroupsRequestPayload(before=payload.get("before", ""), limit=payload.get("limit", 50))
    if message_type == MessageType.SAVED_MESSAGES_GROUP_HISTORY_REQUEST:
        return SavedMessageGroupHistoryRequestPayload(
            group_id=payload.get("group_id", ""), before_message_id=payload.get("before_message_id", ""),
            limit=payload.get("limit", 50),
        )
    if message_type == MessageType.SAVED_MESSAGES_HISTORY_UPDATE_REQUEST:
        return SavedMessagesHistoryUpdateRequestPayload(
            conversation_id=payload["conversation_id"], remove_conversation=payload.get("remove_conversation", False),
        )
    if message_type == MessageType.CONVERSATION_HISTORY_UPDATE_REQUEST:
        return ConversationHistoryUpdateRequestPayload(
            conversation_id=payload["conversation_id"],
            remove_conversation=payload.get("remove_conversation", False),
            for_everyone=payload.get("for_everyone", False),
        )
    if message_type == MessageType.CHANNEL_DELETE_REQUEST:
        return ChannelDeleteRequestPayload(conversation_id=payload["conversation_id"],
                                           confirmed=payload.get("confirmed", False))
    if message_type == MessageType.AUTO_DELETE_REQUEST:
        return AutoDeleteRequestPayload(conversation_id=payload.get("conversation_id", ""),
                                        seconds=payload.get("seconds"), conversation_ids=payload.get("conversation_ids"))
    if message_type == MessageType.GROUP_POLICY_REQUEST:
        return GroupPolicyRequestPayload(conversation_id=payload["conversation_id"],
                                         allowed=payload.get("allowed"), slowmode_seconds=payload.get("slowmode_seconds"),
                                         revision=payload.get("revision"))
    if message_type == MessageType.GROUP_MEMBER_TAGS_REQUEST:
        return GroupMemberTagsRequestPayload(payload.get("conversation_id", ""), payload.get("target_user_id", ""),
                                            payload.get("tag"), payload.get("revision"))
    if message_type in (MessageType.CHANNEL_LOOKUP_REQUEST, MessageType.CHANNEL_JOIN_REQUEST):
        return ChannelLookupRequestPayload(username=payload["username"])
    if message_type == MessageType.CHANNEL_USERNAME_UPDATE_REQUEST:
        return ChannelUsernameUpdateRequestPayload(conversation_id=payload["conversation_id"], username=payload["username"])
    if message_type == MessageType.CHANNEL_PROFILE_UPDATE_REQUEST:
        return ChannelProfileUpdateRequestPayload(conversation_id=payload["conversation_id"], title=payload["title"],
                                                  description=payload["description"], username=payload["username"])
    if message_type == MessageType.CHANNEL_TRANSFER_OWNER_REQUEST:
        return ChannelTransferOwnerRequestPayload(conversation_id=payload["conversation_id"],
                                                  target_user_id=payload["target_user_id"])
    if message_type == MessageType.INVITE_LINK_SOURCE_REQUEST:
        return InviteLinkSourceRequestPayload(
            conversation_id=payload["conversation_id"], invite_id=payload["invite_id"],
            token=payload["token"],
        )
    if message_type == MessageType.INVITE_LINK_PRIMARY_REQUEST:
        return InviteLinkPrimaryRequestPayload(conversation_id=payload["conversation_id"])
    if message_type == MessageType.INVITE_LINK_CREATE_REQUEST:
        return InviteLinkCreateRequestPayload(conversation_id=payload["conversation_id"],
                                              approval_required=payload.get("approval_required", False),
                                              expires_at_ms=payload.get("expires_at_ms", 0))
    if message_type == MessageType.INVITE_LINK_REVOKE_REQUEST:
        return InviteLinkRevokePayload(conversation_id=payload["conversation_id"], invite_id=payload["invite_id"])
    if message_type == MessageType.INVITE_LINK_REDEEM_REQUEST:
        return InviteLinkRedeemRequestPayload(token=payload["token"])
    if message_type in (MessageType.JOIN_REQUEST_LIST_REQUEST, MessageType.INVITE_LINK_LIST_REQUEST):
        return JoinRequestListRequestPayload(conversation_id=payload["conversation_id"])
    if message_type == MessageType.JOIN_REQUEST_RESOLVE_REQUEST:
        return JoinRequestResolvePayload(conversation_id=payload["conversation_id"], user_id=payload["user_id"],
                                         approved=payload["approved"])
    if message_type in (
        MessageType.CONVERSATION_ADD_PARTICIPANT,
        MessageType.CONVERSATION_REMOVE_PARTICIPANT,
    ):
        return ConversationParticipantRequestPayload(
            conversation_id=payload["conversation_id"],
            user_id=payload["user_id"],
        )
    if message_type == MessageType.MESSAGE_MENTIONS_READ_REQUEST:
        if set(payload) != {"conversation_id", "message_ids"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        conversation_id = payload.get("conversation_id")
        identifiers = payload.get("message_ids")
        try:
            valid = (
                isinstance(conversation_id, str) and 0 < len(conversation_id.encode("utf-8")) <= 256
                and isinstance(identifiers, list) and 1 <= len(identifiers) <= 100
                and all(isinstance(value, str) and 0 < len(value.encode("utf-8")) <= 256
                        for value in identifiers)
                and len(identifiers) == len(set(identifiers))
            )
        except UnicodeError:
            valid = False
        if not valid:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessageMentionsReadRequestPayload(conversation_id, identifiers)
    if message_type == MessageType.MESSAGE_MEDIA_READ:
        values = [payload.get(key) for key in ("conversation_id", "message_id", "attachment_id")]
        try:
            valid = all(isinstance(value, str) and 0 < len(value.encode("utf-8")) <= 256
                        for value in values)
        except UnicodeError:
            valid = False
        if not valid:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessageMediaReadRequestPayload(*values)
    if message_type in (MessageType.MESSAGE_READ, MessageType.PRIVATE_READ_TIME_REQUEST):
        return MessageReadRequestPayload(
            conversation_id=payload["conversation_id"],
            message_id=payload["message_id"],
        )
    if message_type == MessageType.TYPING_PULSE:
        return TypingPulsePayload(
            conversation_id=payload["conversation_id"],
            is_typing=bool(payload.get("is_typing", True)),
            sender_user_id=str(payload.get("sender_user_id", "")),
        )
    if message_type == MessageType.SCHEDULED_MESSAGES_LIST_REQUEST:
        return ScheduledMessagesListRequestPayload(conversation_id=payload["conversation_id"])
    if message_type == MessageType.SCHEDULED_MESSAGE_RESCHEDULE_REQUEST:
        return ScheduledMessageRescheduleRequestPayload(
            conversation_id=payload["conversation_id"], message_id=payload["message_id"],
            scheduled_at_ms=payload["scheduled_at_ms"],
            schedule_repeat_period=payload.get("schedule_repeat_period"),
        )
    if message_type in (MessageType.MESSAGE_EDIT, MessageType.MESSAGE_EDIT_FORMATTED):
        return MessageEditRequestPayload(
            conversation_id=payload["conversation_id"],
            message_id=payload["message_id"],
            text=payload["text"],
            formatting=payload["formatting"] if message_type == MessageType.MESSAGE_EDIT_FORMATTED else None,
        )
    if message_type == MessageType.MESSAGE_DELETE_BATCH_REQUEST:
        return MessageDeleteBatchRequestPayload(
            conversation_id=payload["conversation_id"], message_ids=payload["message_ids"],
            for_everyone=payload["for_everyone"], request_id=payload["request_id"],
        )
    if message_type in (MessageType.MESSAGE_DELETE, MessageType.SCHEDULED_MESSAGE_SEND_NOW_REQUEST):
        return MessageDeleteRequestPayload(
            conversation_id=payload["conversation_id"],
            message_id=payload["message_id"],
        )
    if message_type == MessageType.MESSAGE_FORWARD:
        return MessageForwardRequestPayload(
            source_conversation_id=payload["source_conversation_id"],
            source_message_id=payload["source_message_id"],
            target_conversation_id=payload["target_conversation_id"],
            drop_author=payload.get("drop_author", False),
            drop_media_captions=payload.get("drop_media_captions", False),
            request_id=payload.get("request_id", ""),
            silent=payload.get("silent", False),
            scheduled_at_ms=payload.get("scheduled_at_ms", 0),
        )
    if message_type == MessageType.MESSAGE_REACTION:
        return MessageReactionRequestPayload(
            conversation_id=payload["conversation_id"],
            message_id=payload["message_id"],
            emoji=payload["emoji"],
        )
    if message_type in (MessageType.MESSAGE_PIN, MessageType.MESSAGE_PIN_SCOPED_REQUEST):
        allowed = {"conversation_id", "message_id", "pinned"}
        required = {"conversation_id", "message_id"}
        if message_type == MessageType.MESSAGE_PIN_SCOPED_REQUEST:
            allowed.add("only_for_me")
            required = set(allowed)
        if (not isinstance(payload, dict) or set(payload) - allowed or required - set(payload)
                or any(not isinstance(payload.get(key), str) or not payload[key]
                       for key in ("conversation_id", "message_id"))
                or type(payload.get("pinned", True)) is not bool
                or type(payload.get("only_for_me", False)) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessagePinRequestPayload(
            conversation_id=payload["conversation_id"],
            message_id=payload["message_id"],
            pinned=payload.get("pinned", True),
            only_for_me=payload.get("only_for_me", False),
        )
    if message_type == MessageType.MESSAGE_PINS_REQUEST:
        defaults = MessagePinsRequestPayload("")
        allowed = set(asdict(defaults))
        if (not isinstance(payload, dict) or set(payload) - allowed
                or not isinstance(payload.get("conversation_id"), str) or not payload["conversation_id"]
                or type(payload.get("include_anchor", True)) is not bool
                or type(payload.get("limit", 50)) is not int
                or not 1 <= payload.get("limit", 50) <= 100
                or any(not isinstance(payload.get(key, ""), str) for key in (
                    "around_message_id", "before_message_id", "after_message_id", "text_query", "expected_token", "sender_user_id",
                ))
                or type(payload.get("around_created_at_ms", 0)) is not int
                or not 0 <= payload.get("around_created_at_ms", 0) <= 9_007_199_254_740_991
                or len(payload.get("text_query", "")) > 256
                or sum(bool(payload.get(key)) for key in (
                    "around_message_id", "before_message_id", "after_message_id",
                )) + bool(payload.get("around_created_at_ms", 0)) > 1):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        token = payload.get("expected_token", "")
        if token and (len(token) != 64 or any(char not in "0123456789abcdef" for char in token)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if (payload.get("before_message_id") or payload.get("after_message_id")) and not token:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessagePinsRequestPayload(**payload)
    if message_type == MessageType.MESSAGE_PINS_CLEAR_REQUEST:
        if (not isinstance(payload, dict)
                or set(payload) != {"conversation_id", "expected_token", "expected_count"}
                or not isinstance(payload.get("conversation_id"), str) or not payload["conversation_id"]
                or not isinstance(payload.get("expected_token"), str)
                or len(payload["expected_token"]) != 64
                or any(char not in "0123456789abcdef" for char in payload["expected_token"])
                or type(payload.get("expected_count")) is not int or payload["expected_count"] < 0):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessagePinsClearRequestPayload(**payload)
    if message_type == MessageType.MESSAGE_PIN_NOTIFY_REQUEST:
        if (not isinstance(payload, dict)
                or set(payload) != {"conversation_id", "message_id", "notify_members"}
                or any(not isinstance(payload.get(key), str) or not payload[key]
                       for key in ("conversation_id", "message_id"))
                or type(payload.get("notify_members")) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessagePinNotifyRequestPayload(
            payload["conversation_id"], payload["message_id"], payload["notify_members"],
        )
    if message_type == MessageType.MESSAGE_SEARCH_REQUEST:
        return MessageSearchRequestPayload(
            query=payload.get("query", ""),
            conversation_id=payload.get("conversation_id", ""),
            limit=int(payload.get("limit", 50)),
            offset=int(payload.get("offset", 0)),
            archived_only=payload.get("archived_only", False),
        )
    if message_type == MessageType.SHARED_MEDIA_PAGE_REQUEST:
        return SharedMediaPageRequestPayload(
            conversation_id=payload["conversation_id"],
            kind=payload.get("kind", "media"),
            offset=int(payload.get("offset", 0)),
            limit=int(payload.get("limit", 30)),
        )
    if message_type == MessageType.MESSAGE_SEND_CONTACT_ONCE:
        return MessageSendContactOnceRequestPayload(
            conversation_id=payload.get("conversation_id"),
            request_id=payload.get("request_id"),
            target_user_id=payload.get("target_user_id", ""),
            display_name=payload.get("display_name", ""),
            vcard=payload.get("vcard", ""),
        )
    if message_type == MessageType.MESSAGE_SEND_CONTACT:
        return MessageSendContactRequestPayload(conversation_id=payload["conversation_id"],
                                                target_user_id=payload["target_user_id"])
    if message_type == MessageType.MESSAGE_SEND_ATTACHMENT:
        return MessageSendAttachmentRequestPayload(
            conversation_id=payload["conversation_id"],
            caption=payload.get("caption", ""),
            filename=payload["filename"],
            mime_type=payload.get("mime_type", "application/octet-stream"),
            content_b64=payload["content_b64"],
            size_bytes=int(payload["size_bytes"]),
        )
    if message_type == MessageType.ATTACHMENT_FETCH_REQUEST:
        return AttachmentFetchRequestPayload(attachment_id=payload["attachment_id"])
    if message_type == MessageType.ATTACHMENT_FETCH_CHUNK_REQUEST:
        offset = payload.get("offset_bytes")
        limit = payload.get("limit_bytes", MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES)
        if (type(offset) is not int or offset < 0 or type(limit) is not int
                or not 1 <= limit <= MAX_ATTACHMENT_DOWNLOAD_CHUNK_BYTES):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return AttachmentFetchChunkRequestPayload(
            attachment_id=payload["attachment_id"], offset_bytes=offset, limit_bytes=limit,
        )
    if message_type in (MessageType.EMAIL_REGISTRATION_CODE_REQUEST, MessageType.EMAIL_PASSWORD_RESET_CODE_REQUEST,
                        MessageType.EMAIL_ADDRESS_UPDATE_CODE_REQUEST):
        return EmailRegistrationCodeRequestPayload(email=payload["email"])
    if message_type == MessageType.EMAIL_PASSWORD_RESET_REQUEST:
        return EmailPasswordResetRequestPayload(
            email=payload["email"], email_code=payload["email_code"], new_password=payload["new_password"],
            two_fa_code=payload.get("two_fa_code", ""),
        )
    if message_type == MessageType.EMAIL_ADDRESS_UPDATE_REQUEST:
        return EmailAddressUpdateRequestPayload(
            email=payload["email"], email_code=payload["email_code"], password=payload["password"],
            two_fa_code=payload.get("two_fa_code", ""),
        )
    if message_type == MessageType.REGISTER_REQUEST:
        return RegisterRequestPayload(
            username=payload["username"],
            password=payload["password"],
            display_name=payload["display_name"],
            device_id=payload["device_id"],
            device_label=payload.get("device_label", ""),
            platform=payload.get("platform", "unknown"),
            email_code=payload.get("email_code", ""),
        )
    if message_type == MessageType.PROFILE_UPDATE_REQUEST:
        return ProfileUpdateRequestPayload(display_name=payload["display_name"])
    if message_type == MessageType.PROFILE_NAME_PARTS_UPDATE_REQUEST:
        if (set(payload) != {"first_name", "last_name"}
                or not isinstance(payload["first_name"], str)
                or not isinstance(payload["last_name"], str)):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return ProfileNamePartsUpdateRequestPayload(payload["first_name"], payload["last_name"])
    if message_type == MessageType.PROFILE_BIO_UPDATE_REQUEST:
        return ProfileBioUpdateRequestPayload(bio=payload["bio"])
    if message_type in (MessageType.PROFILE_USERNAME_CHECK_REQUEST, MessageType.PROFILE_USERNAME_UPDATE_REQUEST):
        return ProfileUsernamePayload(username=payload["username"])
    if message_type == MessageType.USER_SEARCH_REQUEST:
        return UserSearchRequestPayload(
            query=payload.get("query", ""),
            limit=int(payload.get("limit", 20)),
        )
    if message_type == MessageType.CONVERSATION_SYNC:
        preference_versions = payload.get("preference_versions", {})
        if (not isinstance(preference_versions, dict)
                or any(not isinstance(key, str) or not key or type(value) is not int
                       or not 0 <= value <= 2147483647
                       for key, value in preference_versions.items())):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        raw_cursors = payload.get("cursors", {})
        cursors = raw_cursors if isinstance(raw_cursors, dict) else {}
        raw_versions = payload.get("versions", {})
        versions = raw_versions if isinstance(raw_versions, dict) else {}
        raw_history_limits = payload.get("history_limits", payload.get("message_limits", {}))
        history_limits = raw_history_limits if isinstance(raw_history_limits, dict) else {}
        raw_before_message_ids = payload.get("before_message_ids", {})
        before_message_ids = raw_before_message_ids if isinstance(raw_before_message_ids, dict) else {}
        return ConversationSyncRequestPayload(
            preference_versions=dict(preference_versions),
            cursors={str(key): str(value) for key, value in cursors.items() if str(value)},
            versions={
                str(key): int(value)
                for key, value in versions.items()
            },
            history_limits={
                str(key): int(value)
                for key, value in history_limits.items()
            },
            before_message_ids={
                str(key): str(value)
                for key, value in before_message_ids.items()
                if str(value)
            },
            conversation_ids=(
                conversation_scope_ids(payload["conversation_ids"])
                if payload.get("conversation_ids") is not None else None
            ),
        )
    if message_type == MessageType.SESSION_CALL_SETTINGS_UPDATE_REQUEST:
        if (not isinstance(payload, dict) or set(payload) != {"calls_disabled"}
                or type(payload["calls_disabled"]) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return SessionCallSettingsPayload(calls_disabled=payload["calls_disabled"])
    if message_type in (MessageType.LANGUAGE_PACK_GET_REQUEST, MessageType.LANGUAGE_PACK_DIFFERENCE_REQUEST,
                        MessageType.PUBLIC_LANGUAGE_PACK_GET_REQUEST):
        difference = message_type == MessageType.LANGUAGE_PACK_DIFFERENCE_REQUEST
        required = {"language_code", "from_version"} if difference else {"language_code"}
        if (not isinstance(payload, dict) or set(payload) != required
                or not isinstance(payload["language_code"], str)
                or not 1 <= len(payload["language_code"]) <= 64
                or not payload["language_code"].isascii()
                or not payload["language_code"][0].isalnum()
                or any(not (char.isalnum() or char in "_-")
                       for char in payload["language_code"])):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        if difference:
            if type(payload["from_version"]) is not int or not 1 <= payload["from_version"] <= 2147483647:
                raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
            return LanguagePackDifferenceRequestPayload(payload["language_code"], payload["from_version"])
        return LanguagePackRequestPayload(payload["language_code"])
    if message_type in (MessageType.SESSION_END_REQUEST, MessageType.SESSION_INFO_REQUEST,
                        MessageType.SESSION_CALL_SETTINGS_GET_REQUEST, MessageType.LANGUAGES_GET_REQUEST,
                        MessageType.PUBLIC_LANGUAGES_GET_REQUEST,
                        MessageType.PUBLIC_LANGUAGE_SUGGESTION_GET_REQUEST):
        if not isinstance(payload, dict) or payload:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return EmptyPayload()
    if message_type in (
        MessageType.DEVICE_LIST_REQUEST,
        MessageType.CONTACT_LIST_REQUEST,
        MessageType.PROFILE_GET_REQUEST,
        MessageType.SUPPORT_CHAT_REQUEST,
        MessageType.ACCOUNT_SETTINGS_GET_REQUEST,
        MessageType.ACCOUNT_FEATURES_GET_REQUEST,
    ):
        return EmptyPayload()
    if message_type == MessageType.GROUP_INVITE_PRIVACY_UPDATE_REQUEST:
        return GroupInvitePrivacyUpdateRequestPayload(audience=payload["audience"],
                                                       always_allow_user_ids=payload.get("always_allow_user_ids"),
                                                       never_allow_user_ids=payload.get("never_allow_user_ids"))
    if message_type == MessageType.CHAT_FOLDERS_UPDATE_REQUEST:
        return ChatFoldersUpdateRequestPayload(
            expected_revision=payload.get("expected_revision", -1), folders=payload.get("folders"),
        )
    if message_type == MessageType.ARCHIVE_SETTINGS_UPDATE_REQUEST:
        return ArchiveSettingsUpdateRequestPayload(
            expected_revision=payload.get("expected_revision", -1),
            unarchive_policy=payload.get("unarchive_policy"),
            archive_and_mute=payload.get("archive_and_mute"),
        )
    if message_type == MessageType.ACCOUNT_SETTINGS_UPDATE_REQUEST:
        return AccountSettingsUpdateRequestPayload(
            notifications_enabled=bool(payload.get("notifications_enabled", True)),
            message_preview_enabled=bool(payload.get("message_preview_enabled", True)),
            who_can_add_to_groups=payload.get("who_can_add_to_groups", "everybody"),
            phone_number_visibility=payload.get("phone_number_visibility", "contacts"),
            two_step_verification_enabled=bool(payload.get("two_step_verification_enabled", False)),
            passcode_lock_enabled=bool(payload.get("passcode_lock_enabled", False)),
            proxy_mode=payload.get("proxy_mode", "system"),
            proxy_host=payload.get("proxy_host", ""),
            proxy_port=int(payload.get("proxy_port", 0) or 0),
            proxy_secret=payload.get("proxy_secret", ""),
        )
    if message_type == MessageType.STARS_HISTORY_REQUEST:
        if not isinstance(payload, dict) or set(payload) - {"filter", "cursor", "limit"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return StarsHistoryRequestPayload(
            filter=payload.get("filter", "all"), cursor=payload.get("cursor", ""),
            limit=payload.get("limit", 50),
        )
    if message_type == MessageType.STARS_RECEIPT_REQUEST:
        if not isinstance(payload, dict) or set(payload) != {"id"}:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return StarsReceiptRequestPayload(id=payload["id"])
    if message_type == MessageType.ACCOUNT_FEATURES_UPDATE_REQUEST:
        return AccountFeaturesUpdateRequestPayload(
            emoji_status=payload.get("emoji_status", ""),
            story_title=payload.get("story_title", ""),
            story_text=payload.get("story_text", ""),
            gift_title=payload.get("gift_title", ""),
            gift_recipient_user_id=payload.get("gift_recipient_user_id", ""),
        )
    if message_type in (MessageType.CONTACT_ADD, MessageType.CONTACT_REMOVE):
        return ContactTargetRequestPayload(target_user_id=payload["target_user_id"],
                                           display_name=payload.get("display_name"), note=payload.get("note"))
    if message_type == MessageType.CONTACT_REMOVE_MANY:
        return ContactSelectionRequestPayload(
            target_user_ids=contact_selection_ids(payload.get("target_user_ids")),
        )
    if message_type == MessageType.CONTACT_EDIT:
        return ContactEditRequestPayload(
            target_user_id=payload["target_user_id"],
            display_name=payload.get("display_name", ""),
            note=payload.get("note"),
        )
    if message_type == MessageType.CONTACT_SHARE_REQUEST:
        return ContactShareRequestPayload(target_user_id=payload["target_user_id"])
    if message_type in (MessageType.REPORT_CONVERSATION_REQUEST, MessageType.REPORT_MESSAGES_REQUEST):
        return ReportConversationRequestPayload(
            conversation_id=payload["conversation_id"],
            reason=payload.get("reason", ""),
            comment=payload.get("comment", ""),
            message_ids=payload["message_ids"] if message_type == MessageType.REPORT_MESSAGES_REQUEST else None,
        )
    if message_type == MessageType.CONVERSATION_LEAVE_REQUEST:
        return ConversationLeaveRequestPayload(
            conversation_id=payload["conversation_id"],
            confirmed=bool(payload.get("confirmed", False)),
        )
    if message_type == MessageType.DEVICE_REVOKE_REQUEST:
        return DeviceRevokeRequestPayload(device_id=payload["device_id"])
    if message_type == MessageType.DEVICE_TRUST_UPDATE_REQUEST:
        return DeviceTrustUpdateRequestPayload(
            device_id=payload["device_id"],
            trusted=bool(payload["trusted"]),
        )
    if message_type == MessageType.MESSAGE_PHOTO_PREFLIGHT_REQUEST:
        return MessagePhotoPreflightRequestPayload(
            targets=payload.get("targets", []), filename=payload.get("filename", ""),
            mime_type=payload.get("mime_type", ""), size_bytes=payload.get("size_bytes", 0),
            caption=payload.get("caption", ""), comment=payload.get("comment", ""),
            formatting=payload.get("formatting"), silent=payload.get("silent", False),
            scheduled_at_ms=payload.get("scheduled_at_ms", 0),
        )
    if message_type == MessageType.MESSAGE_TEXT_PREFLIGHT_REQUEST:
        return MessageTextPreflightRequestPayload(
            targets=payload.get("targets", []), text=payload.get("text", ""),
            reply_to_message_id=payload.get("reply_to_message_id", ""),
            silent=payload.get("silent", False), scheduled_at_ms=payload.get("scheduled_at_ms", 0),
            formatting=payload.get("formatting"),
            schedule_repeat_period=payload.get("schedule_repeat_period", 0),
            clear_draft=payload.get("clear_draft", False),
        )
    if message_type in (MessageType.MESSAGE_SEND, MessageType.MESSAGE_SEND_FORMATTED):
        clear_draft = payload.get("clear_draft", True)
        if type(clear_draft) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return MessageSendRequestPayload(
            conversation_id=payload["conversation_id"],
            text=payload["text"],
            reply_to_message_id=payload.get("reply_to_message_id", ""),
            silent=bool(payload.get("silent", False)),
            scheduled_at_ms=(
                payload.get("scheduled_at_ms", 0)
                if "schedule_repeat_period" in payload
                else int(payload.get("scheduled_at_ms", 0) or 0)
            ),
            formatting=payload["formatting"] if message_type == MessageType.MESSAGE_SEND_FORMATTED else None,
            request_id=payload.get("request_id", ""),
            schedule_repeat_period=payload.get("schedule_repeat_period", 0),
            clear_draft=clear_draft,
        )
    if message_type == MessageType.SERVICE_COMMAND:
        return ServiceCommandRequestPayload(
            conversation_id=payload["conversation_id"],
            command=payload["command"],
        )
    if message_type == MessageType.REMOTE_INVITE:
        return RemoteInviteRequestPayload(
            requester_device_id=payload["requester_device_id"],
            target_device_id=payload["target_device_id"],
        )
    if message_type == MessageType.REMOTE_APPROVE:
        return RemoteApproveRequestPayload(remote_session_id=payload["remote_session_id"])
    if message_type in (
        MessageType.REMOTE_REJECT,
        MessageType.REMOTE_CANCEL,
        MessageType.REMOTE_TERMINATE,
        MessageType.REMOTE_RENDEZVOUS_REQUEST,
    ):
        return RemoteSessionActionRequestPayload(remote_session_id=payload["remote_session_id"])
    if message_type == MessageType.REMOTE_DISCONNECT:
        return RemoteDisconnectRequestPayload(
            remote_session_id=payload["remote_session_id"],
            reason=payload.get("reason", "peer_disconnected"),
        )
    if message_type in (
        MessageType.CONFERENCE_CREATE_REQUEST,
        MessageType.CONFERENCE_JOIN_REQUEST,
        MessageType.CONFERENCE_GET_REQUEST,
        MessageType.CONFERENCE_MEMBERSHIP_REQUEST,
        MessageType.CONFERENCE_MEDIA_STATE_REQUEST,
        MessageType.CONFERENCE_PREVIEW_REQUEST,
        MessageType.CONFERENCE_INVITATIONS_REQUEST,
        MessageType.CONFERENCE_INVITATION_GET_REQUEST,
        MessageType.CONFERENCE_INVITATION_ACCEPT_REQUEST,
        MessageType.CONFERENCE_INVITATION_DECLINE_REQUEST,
        MessageType.CONFERENCE_LEAVE_REQUEST,
        MessageType.CONFERENCE_END_REQUEST,
        MessageType.CONFERENCE_REVOKE_LINK_REQUEST,
        MessageType.CONFERENCE_ROTATE_LINK_REQUEST,
        MessageType.CONFERENCE_RENDEZVOUS_REQUEST,
    ):
        return ConferenceRequestPayload(
            conference_id=payload.get("conference_id", ""), title=payload.get("title", ""),
            invited_user_ids=payload.get("invited_user_ids", []),
            link_token=payload.get("link_token", ""), revision=payload.get("revision", 0),
            join_creator=payload.get("join_creator", True),
            restart_media=payload.get("restart_media", False),
            invitation_id=payload.get("invitation_id", ""), reason=payload.get("reason", "declined"),
            video_user_ids=payload.get("video_user_ids", []),
            media_sequence=payload.get("media_sequence"),
            muted=payload.get("muted"), camera_enabled=payload.get("camera_enabled"),
        )
    if message_type == MessageType.CALL_INVITE_REQUEST:
        return CallInviteRequestPayload(
            callee_user_id=payload.get("callee_user_id", ""),
            callee_device_id=payload.get("callee_device_id", ""),
            kind=payload.get("kind", "audio"),
            lease_supported=payload.get("lease_supported", False),
            request_id=payload.get("request_id", ""),
        )
    if message_type == MessageType.CALL_HISTORY_LIST_REQUEST:
        return CallHistoryListRequestPayload(before=payload.get("before", ""), limit=payload.get("limit", 50))
    if message_type == MessageType.CALL_HISTORY_DELETE_REQUEST:
        return CallHistoryDeleteRequestPayload(
            call_id=payload.get("call_id", ""), delete_all=payload.get("delete_all", False),
            for_everyone=payload.get("for_everyone", False), call_ids=payload.get("call_ids"),
            request_id=payload.get("request_id", ""),
        )
    if message_type == MessageType.CALL_PENDING_REQUEST:
        return {}
    if message_type == MessageType.CALL_REQUEST_GET_REQUEST:
        return CallRequestGetPayload(request_id=payload.get("request_id", ""))
    if message_type in (
        MessageType.CALL_ACCEPT_REQUEST,
        MessageType.CALL_DECLINE_REQUEST,
        MessageType.CALL_END_REQUEST,
        MessageType.CALL_HEARTBEAT_REQUEST,
        MessageType.CALL_GET_REQUEST,
        MessageType.CALL_RENDEZVOUS_REQUEST,
    ):
        return CallActionRequestPayload(
            call_id=payload["call_id"], reason=payload.get("reason", "declined"),
            lease_supported=payload.get("lease_supported", False),
        )
    if message_type == MessageType.REMOTE_INPUT_EVENT:
        return RemoteInputEventRequestPayload(
            remote_session_id=payload["remote_session_id"],
            kind=payload["kind"],
            data=payload.get("data", {}),
        )
    if message_type == MessageType.HEARTBEAT_PING:
        return HeartbeatPingRequestPayload(
            client_timestamp_ms=int(payload.get("client_timestamp_ms", 0)),
        )
    if message_type == MessageType.PRESENCE_QUERY_REQUEST:
        return PresenceQueryRequestPayload(
            user_ids=list(payload.get("user_ids", [])),
        )
    if message_type == MessageType.PUSH_TOKEN_REGISTER:
        return PushTokenRegisterRequestPayload(
            platform=payload.get("platform", ""),
            token=payload.get("token", ""),
        )
    if message_type == MessageType.PUSH_TOKEN_UNREGISTER:
        return PushTokenUnregisterRequestPayload(
            platform=payload.get("platform", ""),
            token=payload.get("token", ""),
        )
    if message_type == MessageType.PUSH_TOKEN_LIST_REQUEST:
        return {}
    if message_type in (MessageType.PHOTO_ALBUM_FORWARD_REQUEST, MessageType.MEDIA_ALBUM_FORWARD_REQUEST):
        required = {"source_conversation_id", "source_message_ids", "target_conversation_id", "request_id"}
        allowed = required | {"drop_author", "drop_media_captions", "silent", "scheduled_at_ms"}
        if (not isinstance(payload, dict) or required - set(payload) or set(payload) - allowed
                or any(not isinstance(payload.get(name), str) or not payload[name]
                       for name in ("source_conversation_id", "target_conversation_id", "request_id"))
                or not isinstance(payload.get("source_message_ids"), list)
                or type(payload.get("drop_author", False)) is not bool
                or type(payload.get("drop_media_captions", False)) is not bool
                or type(payload.get("silent", False)) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return PhotoAlbumForwardRequestPayload(**payload)
    if message_type in (MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                        MessageType.PHOTO_ALBUM_UPLOAD_COMPLETE_REQUEST,
                        MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST,
                        MessageType.MEDIA_ALBUM_UPLOAD_COMPLETE_REQUEST):
        if not isinstance(payload, dict):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if message_type in (MessageType.PHOTO_ALBUM_UPLOAD_INIT_REQUEST,
                            MessageType.MEDIA_ALBUM_UPLOAD_INIT_REQUEST):
            required = {"conversation_id", "request_id", "files"}
            allowed = required | {"options"}
            valid = (isinstance(payload.get("conversation_id"), str)
                     and isinstance(payload.get("files"), list)
                     and isinstance(payload.get("options", {}), dict))
            model = PhotoAlbumUploadInitRequestPayload
        else:
            required = allowed = {"upload_id", "request_id"}
            valid = isinstance(payload.get("upload_id"), str)
            model = PhotoAlbumUploadCompleteRequestPayload
        if (not valid or required - set(payload) or set(payload) - allowed
                or not isinstance(payload.get("request_id"), str) or not payload["request_id"]):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return model(**payload)
    if message_type in (
        MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST,
        MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST,
        MessageType.ATTACHMENT_UPLOAD_COMPLETE_ONCE_REQUEST,
    ):
        if not isinstance(payload, dict):
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        if message_type == MessageType.ATTACHMENT_UPLOAD_INIT_ONCE_REQUEST:
            required = {"conversation_id", "filename", "mime_type", "total_size_bytes", "request_id"}
            allowed = required | {"options"}
            valid = (
                all(isinstance(payload.get(key), str) for key in (
                    "conversation_id", "filename", "mime_type", "request_id",
                ))
                and type(payload.get("total_size_bytes")) is int
                and isinstance(payload.get("options", {}), dict)
            )
            model = AttachmentUploadInitOnceRequestPayload
        elif message_type == MessageType.ATTACHMENT_UPLOAD_CHUNK_ONCE_REQUEST:
            required = allowed = {"upload_id", "request_id", "sequence", "content_b64"}
            valid = (
                all(isinstance(payload.get(key), str) for key in (
                    "upload_id", "request_id", "content_b64",
                ))
                and type(payload.get("sequence")) is int
                and payload["sequence"] >= 0
            )
            model = AttachmentUploadChunkOnceRequestPayload
        else:
            required = {"upload_id", "request_id"}
            allowed = required | {"caption"}
            valid = (
                all(isinstance(payload.get(key), str) for key in ("upload_id", "request_id"))
                and isinstance(payload.get("caption", ""), str)
            )
            model = AttachmentUploadCompleteOnceRequestPayload
        if not valid or set(payload) - allowed or required - set(payload) or not payload["request_id"]:
            raise ServiceError(ErrorCode.INVALID_ATTACHMENT_PAYLOAD)
        return model(**payload)
    if message_type in (MessageType.ATTACHMENT_UPLOAD_INIT_REQUEST, MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST):
        return AttachmentUploadInitRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            filename=payload.get("filename", ""),
            mime_type=payload.get("mime_type", ""),
            total_size_bytes=payload.get("total_size_bytes", 0),
            options=payload.get("options") if message_type == MessageType.ATTACHMENT_UPLOAD_INIT_CONFIGURED_REQUEST else None,
        )
    if message_type == MessageType.ATTACHMENT_UPLOAD_CHUNK_REQUEST:
        return AttachmentUploadChunkRequestPayload(
            upload_id=payload.get("upload_id", ""),
            sequence=int(payload.get("sequence", 0)),
            content_b64=payload.get("content_b64", ""),
        )
    if message_type == MessageType.ATTACHMENT_UPLOAD_COMPLETE_REQUEST:
        return AttachmentUploadCompleteRequestPayload(
            upload_id=payload.get("upload_id", ""),
            caption=payload.get("caption", ""),
        )
    if message_type == MessageType.PHONE_OTP_REQUEST:
        return PhoneOtpRequestPayload(
            phone_number=payload.get("phone_number", ""),
        )
    if message_type == MessageType.PHONE_OTP_VERIFY_REQUEST:
        return PhoneOtpVerifyRequestPayload(
            phone_number=payload.get("phone_number", ""),
            code=payload.get("code", ""),
            device_id=payload.get("device_id", ""),
            display_name=payload.get("display_name", ""),
            two_fa_code=payload.get("two_fa_code", ""),
            require_signup=payload.get("require_signup", False),
            first_name=payload.get("first_name"),
            last_name=payload.get("last_name"),
        )
    if message_type in (MessageType.TWO_FA_STATUS_REQUEST, MessageType.TWO_FA_ENABLE_REQUEST):
        return {}
    if message_type == MessageType.TWO_FA_VERIFY_REQUEST:
        return TwoFaVerifyRequestPayload(code=payload.get("code", ""))
    if message_type == MessageType.TWO_FA_DISABLE_REQUEST:
        return TwoFaDisableRequestPayload(code=payload.get("code", ""))
    if message_type == MessageType.ACCOUNT_EXPORT_REQUEST:
        return {}
    if message_type == MessageType.ACCOUNT_ARCHIVE_INDEX_REQUEST:
        return AccountArchiveIndexRequestPayload(
            after_chat_id=payload.get("after_chat_id", ""),
            include_chats=payload.get("include_chats", True),
            sections=payload.get("sections", []),
        )
    if message_type == MessageType.ACCOUNT_DELETE_REQUEST:
        return AccountDeleteRequestPayload(
            password=payload.get("password", ""),
            two_fa_code=payload.get("two_fa_code", ""),
        )
    if message_type == MessageType.ACCOUNT_INACTIVITY_REQUEST:
        if not payload:
            return AccountInactivityRequestPayload()
        if (payload.keys() - {"days", "revision", "scope"}
                or type(payload.get("days")) is not int or type(payload.get("revision")) is not int):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        scope = payload.get("scope")
        if "scope" in payload and (not isinstance(scope, str) or len(scope) != 64):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return AccountInactivityRequestPayload(days=payload["days"], revision=payload["revision"], scope=scope)
    if message_type in (MessageType.BLOCK_USER_REQUEST, MessageType.UNBLOCK_USER_REQUEST):
        return BlockUserRequestPayload(target_user_id=payload.get("target_user_id", ""))
    if message_type == MessageType.BLOCKED_USERS_LIST_REQUEST:
        return {}
    if message_type == MessageType.CONVERSATION_MUTE_UPDATE_REQUEST:
        value = payload.get("muted_until_ms", 0)
        if type(value) is not int or not -9007199254740991 <= value <= 9007199254740991:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return ConversationMuteUpdateRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            muted_until_ms=value,
        )
    if message_type in (MessageType.DRAFT_SAVE_REQUEST, MessageType.FORMATTED_DRAFT_SAVE_REQUEST):
        return DraftSaveRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            text=payload.get("text", ""),
            reply_to_message_id=payload.get("reply_to_message_id", ""),
            formatting=payload["formatting"] if message_type == MessageType.FORMATTED_DRAFT_SAVE_REQUEST else None,
        )
    if message_type == MessageType.DRAFT_LIST_REQUEST:
        return {}
    if message_type == MessageType.DRAFT_CLEAR_REQUEST:
        return DraftClearRequestPayload(conversation_id=payload.get("conversation_id", ""))
    if message_type == MessageType.CONVERSATION_UNREAD_MARK_UPDATE_REQUEST:
        if (not isinstance(payload, dict) or not isinstance(payload.get("conversation_id"), str)
                or not payload["conversation_id"] or type(payload.get("unread_mark")) is not bool):
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return ConversationUnreadMarkUpdateRequestPayload(
            conversation_id=payload["conversation_id"], unread_mark=payload["unread_mark"],
        )
    if message_type == MessageType.CONVERSATION_PIN_TOGGLE_REQUEST:
        value = payload.get("pinned", False)
        if type(value) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return ConversationPinToggleRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            pinned=value,
        )
    if message_type == MessageType.CONVERSATION_ARCHIVE_TOGGLE_REQUEST:
        value = payload.get("archived", False)
        if type(value) is not bool:
            raise ServiceError(ErrorCode.INVALID_INPUT_PAYLOAD)
        return ConversationArchiveToggleRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            archived=value,
        )
    if message_type == MessageType.PROFILE_AVATAR_UPDATE_REQUEST:
        return ProfileAvatarUpdateRequestPayload(
            avatar_attachment_id=payload.get("avatar_attachment_id", ""),
        )
    if message_type in (MessageType.PROFILE_PHOTOS_GET_REQUEST, MessageType.PROFILE_PHOTO_DELETE_REQUEST):
        return ProfilePhotosRequestPayload(photo_id=payload.get("photo_id", ""), revision=payload.get("revision"))
    if message_type == MessageType.GIF_CATALOG_REQUEST:
        return GifCatalogRequestPayload(
            actor=payload.get("actor", ""), query=payload.get("query", ""), offset=payload.get("offset", ""),
        )
    if message_type == MessageType.STICKER_CATALOG_REQUEST:
        return StickerCatalogRequestPayload(
            actor=payload.get("actor", ""), query=payload.get("query", ""),
            set_id=payload.get("set_id", ""), offset=payload.get("offset", ""),
            set_kind=payload.get("set_kind", "regular"),
        )
    if message_type in (MessageType.STICKER_CATALOG_ITEM_REQUEST, MessageType.STICKER_LIBRARY_UPDATE_REQUEST):
        return StickerLibraryRequestPayload(
            actor=payload.get("actor", ""), scope=payload.get("scope", ""), revision=payload.get("revision"),
            id=payload.get("id", ""), operation=payload.get("operation", ""), enabled=payload.get("enabled"),
        )
    if message_type in (MessageType.STICKER_SET_PUBLISH_REQUEST, MessageType.STICKER_SET_WITHDRAW_REQUEST):
        return StickerSetRequestPayload(
            actor=payload.get("actor", ""), title=payload.get("title", ""),
            short_name=payload.get("short_name", ""), attachment_ids=payload.get("attachment_ids", []),
            set_id=payload.get("set_id", ""), revision=payload.get("revision"),
        )
    if message_type in (MessageType.GIF_CATALOG_ITEM_REQUEST, MessageType.GIF_LIBRARY_UPDATE_REQUEST):
        return GifCatalogItemRequestPayload(
            actor=payload.get("actor", ""), scope=payload.get("scope", ""),
            revision=payload.get("revision"), id=payload.get("id", ""), saved=payload.get("saved"),
        )
    if message_type in (MessageType.PERSONAL_CHANNEL_GET_REQUEST, MessageType.PERSONAL_CHANNEL_UPDATE_REQUEST):
        return PersonalChannelRequestPayload(
            conversation_id=payload.get("conversation_id", ""), revision=payload.get("revision"),
        )
    if message_type == MessageType.AVATAR_UPLOAD_REQUEST:
        return AvatarUploadRequestPayload(content_b64=payload["content_b64"], conversation_id=payload.get("conversation_id", ""))
    if message_type == MessageType.USER_AVATAR_GET_REQUEST:
        return UserAvatarGetRequestPayload(user_id=payload.get("user_id", ""))
    if message_type == MessageType.CONVERSATION_AVATAR_UPDATE_REQUEST:
        return ConversationAvatarUpdateRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            avatar_attachment_id=payload.get("avatar_attachment_id", ""),
        )
    if message_type in (MessageType.POLL_CREATE_REQUEST, MessageType.POLL_CREATE_CONFIGURED_REQUEST):
        return PollCreateRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            question=payload.get("question", ""),
            options=payload.get("options", []),
            multiple_choice=payload.get("multiple_choice", False),
            settings=payload.get("settings") if message_type == MessageType.POLL_CREATE_CONFIGURED_REQUEST else None,
            photo_b64=payload.get("photo_b64", "") if message_type == MessageType.POLL_CREATE_CONFIGURED_REQUEST else "",
        )
    if message_type == MessageType.POLL_VOTE_REQUEST:
        return PollVoteRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            message_id=payload.get("message_id", ""),
            option_indices=payload.get("option_indices", []),
        )
    if message_type in (MessageType.POLL_CLOSE_REQUEST, MessageType.POLL_GET_REQUEST):
        return PollCloseRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            message_id=payload.get("message_id", ""),
        )
    if message_type == MessageType.CHECKLIST_CREATE_REQUEST:
        return ChecklistCreateRequestPayload(
            payload.get("conversation_id", ""), payload.get("title", ""), payload.get("tasks", []),
            payload.get("allow_add", True), payload.get("allow_mark", True),
            payload.get("silent", False), payload.get("scheduled_at_ms", 0),
        )
    if message_type in (MessageType.CHECKLIST_GET_REQUEST, MessageType.CHECKLIST_UPDATE_REQUEST):
        return ChecklistUpdateRequestPayload(
            payload.get("conversation_id", ""), payload.get("message_id", ""), payload.get("revision", 0),
            payload.get("task_id", 0), payload.get("done"), payload.get("new_task", ""),
        )
    if message_type == MessageType.CONVERSATION_CALLS_REQUEST:
        return ConversationCallsRequestPayload(payload.get("before", ""))
    if message_type == MessageType.CONVERSATION_CALL_REQUEST:
        return ConversationCallRequestPayload(
            payload.get("conversation_id", ""), payload.get("operation", "get"),
            payload.get("conference_id", ""), payload.get("revision", 0), payload.get("send_key", ""),
        )
    if message_type == MessageType.STORY_READ_REQUEST:
        return StoryReadRequestPayload(payload.get("story_id", ""), payload.get("record_view", True))
    if message_type == MessageType.STORY_PUBLISH_REQUEST:
        return StoryPublishRequestPayload(
            payload.get("caption", ""), payload.get("audience", "contacts"),
            payload.get("selected_user_ids", []), payload.get("duration_hours", 24),
            payload.get("on_profile", True), payload.get("content_b64", ""),
            payload.get("mime_type", "image/png"),
        )
    if message_type == MessageType.STORY_LIST_REQUEST:
        return StoryListRequestPayload(payload.get("owner_user_id", ""), payload.get("section", "active"), payload.get("before", ""))
    if message_type in (MessageType.STORY_PHOTO_REQUEST, MessageType.STORY_MEDIA_REQUEST, MessageType.STORY_DETAILS_REQUEST):
        return StoryPhotoRequestPayload(payload.get("story_id", ""), payload.get("mark_viewed", False))
    if message_type == MessageType.STORY_REPLY_REQUEST:
        return StoryReplyRequestPayload(payload.get("story_id", ""), payload.get("text", ""),
                                        payload.get("send_key", ""), payload.get("formatting"))
    if message_type in (MessageType.STORY_ALBUMS_REQUEST, MessageType.STORY_ALBUM_MUTATE_REQUEST):
        return StoryAlbumRequestPayload(payload.get("owner_user_id", ""), payload.get("album_id", ""),
                                        payload.get("operation", ""), payload.get("revision", -1),
                                        payload.get("title", ""), payload.get("story_ids", []))
    if message_type == MessageType.STORY_ALBUM_LINK_REQUEST:
        return StoryAlbumLinkRequestPayload(payload.get("owner_user_id", ""), payload.get("album_id", ""))
    if message_type == MessageType.STORY_ALBUM_RESOLVE_REQUEST:
        return StoryAlbumResolveRequestPayload(payload.get("url", ""))
    if message_type == MessageType.STORY_ALBUMS_REORDER_REQUEST:
        return StoryAlbumsReorderRequestPayload(
            payload.get("owner_user_id", ""), payload.get("revision", -1),
            payload.get("album_ids", []),
        )
    if message_type == MessageType.STORY_VIEWERS_REQUEST:
        return StoryViewersRequestPayload(payload.get("story_id", ""), payload.get("liked_only", False),
                                          payload.get("before", ""))
    if message_type == MessageType.STORY_LIKE_REQUEST:
        return StoryLikeRequestPayload(payload.get("story_id", ""), payload.get("liked"))
    if message_type == MessageType.STORY_MANAGE_REQUEST:
        return StoryManageRequestPayload(payload.get("story_id", ""), payload.get("operation", ""))
    if message_type == MessageType.STORY_MANAGE_BATCH_REQUEST:
        return StoryManageBatchRequestPayload(
            payload.get("story_ids", []), payload.get("operation", ""), payload.get("request_id", ""),
        )
    if message_type == MessageType.CONVERSATION_ROLE_UPDATE_REQUEST:
        return ConversationRoleUpdateRequestPayload(
            conversation_id=payload.get("conversation_id", ""),
            target_user_id=payload.get("target_user_id", ""),
            role=payload.get("role", ""),
        )
    return payload


def make_response(
    message_type: MessageType,
    *,
    correlation_id: str,
    session_id: str = "",
    actor_user_id: str = "",
    sequence: int = 1,
    payload: dict[str, Any] | None = None,
    unread_state: ConversationUnreadStatePayload | None = None,
    preferences_state: ConversationPreferencesStatePayload | None = None,
) -> ResponseMessage:
    return ResponseMessage(
        envelope=Envelope(
            type=message_type,
            correlation_id=correlation_id,
            session_id=session_id,
            actor_user_id=actor_user_id,
            sequence=sequence,
        ),
        payload={} if payload is None else payload,
        unread_state=unread_state,
        preferences_state=preferences_state,
    )
