from __future__ import annotations

import argparse
import os
import time
from contextlib import AbstractContextManager, nullcontext
from pathlib import Path
from typing import Callable

from .server.app import create_app
from .server.control_plane import serve_tcp
from .server.media_plane import CALL_MEDIA_PREFIX, serve_udp_in_thread
from .server.screen_source import make_test_pattern_source
from .server.services.phone_otp import configured_sender
from .server.services.email_registration import configured_email_sender
from .server.services.emoji_status import EmojiStatusCatalogConfig
from .server.services.emoji_status_collectibles import read_collectible_grants
from .server.services.business_bots import read_business_bot_registrations
from .server.services.language_packs import LanguagePacksService, read_language_packs
from .server.services.conference import conference_media_grant
from .server.services.call_session import call_sessions_active
from .server.protocol import ServiceError
from .server.state import InMemoryState, SessionRecord
from .server.web_bridge import serve_web_bridge_in_thread


_ACTIVE_REMOTE_STATES = {"approved", "negotiating", "connecting", "streaming", "controlling"}
def _resolve_media_session(
    state: InMemoryState,
    session_id: str,
    session_resolver: Callable[[str], SessionRecord] | None,
) -> SessionRecord | None:
    try:
        return session_resolver(session_id) if session_resolver else state.sessions.get(session_id)
    except ServiceError:
        return None


def _build_session_authorizer(
    state: InMemoryState, *,
    session_resolver: Callable[[str], SessionRecord] | None = None,
    state_access: Callable[[], AbstractContextManager] = nullcontext,
) -> Callable[[str], bool]:
    """Authorize remote media using the configured control-plane authority."""

    def authorize(session_id: str) -> bool:
        with state_access():
            record = _resolve_media_session(state, session_id, session_resolver)
            if record is None:
                return False
            for remote in state.remote_sessions.values():
                if remote.state not in _ACTIVE_REMOTE_STATES:
                    continue
                if record.user_id in (remote.requester_user_id, remote.target_user_id):
                    return True
            return False

    return authorize


def _build_call_media_grant(
    state: InMemoryState, *,
    membership_clock: Callable[[], float] = time.monotonic,
    session_resolver: Callable[[str], SessionRecord] | None = None,
    state_access: Callable[[], AbstractContextManager] = nullcontext,
) -> Callable[[str], tuple[str, str] | None]:
    def grant(sender: str) -> tuple[str, str] | None:
        if not sender.startswith(CALL_MEDIA_PREFIX):
            return None
        call_id, _, side = sender.removeprefix(CALL_MEDIA_PREFIX).rpartition("-")
        if side not in ("a", "b"):
            return None
        # Permission writers use this same outer guard before domain locks.
        # A relay must wait for a revocation to commit or roll back as well.
        with state_access(), state.calls_lock:
            if call_id.startswith("conference_"):
                route = state.conference_media_routes.get(call_id)
                if route is None:
                    return None
                for member in (route.first, route.second):
                    if _resolve_media_session(state, member.session_id, session_resolver) is None:
                        return None
                return conference_media_grant(state, call_id, side,
                    now_ms=int(membership_clock() * 1000))
            call = state.calls.get(call_id)
            if call is None or call.state != "accepted":
                return None
            for session_id in (call.caller_session_id, call.callee_session_id):
                if _resolve_media_session(state, session_id, session_resolver) is None:
                    return None
            if not call_sessions_active(state, call, now_ms=int(membership_clock() * 1000)):
                return None
            if side == "a":
                return f"{CALL_MEDIA_PREFIX}{call_id}-b", call.caller_media_registration
            return f"{CALL_MEDIA_PREFIX}{call_id}-a", call.callee_media_registration

    return grant


def main() -> None:
    parser = argparse.ArgumentParser(description="telegram_like server entry point")
    parser.add_argument(
        "--tcp-server",
        action="store_true",
        help="run the line-delimited JSON TCP control plane server",
    )
    parser.add_argument("--host", default=os.getenv("TELEGRAM_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.getenv("TELEGRAM_PORT", "8787")))
    parser.add_argument(
        "--state-file",
        default=os.getenv(
            "TELEGRAM_STATE_FILE",
            str(Path(__file__).resolve().parent / "data" / "runtime_state.json"),
        ),
        help="path to the JSON runtime state file used for lightweight persistence",
    )
    parser.add_argument(
        "--db-file",
        default=os.getenv("TELEGRAM_DB_FILE", ""),
        help="Optional SQLite durable state database. When set, it supersedes --state-file.",
    )
    parser.add_argument(
        "--pg-dsn",
        default=os.getenv("TELEGRAM_PG_DSN", ""),
        help=(
            "Optional PostgreSQL DSN for the first repository-backed persistence path. "
            "When set, it supersedes --db-file and --state-file."
        ),
    )
    parser.add_argument(
        "--attachment-dir",
        default=os.getenv("TELEGRAM_ATTACHMENT_DIR", ""),
        help=(
            "Directory for attachment blob content. Empty = '<state-file>.attachments'. "
            "Metadata stays in the runtime state JSON."
        ),
    )
    parser.add_argument(
        "--session-ttl-seconds",
        type=float,
        default=float(os.getenv("TELEGRAM_SESSION_TTL_SECONDS", "0")),
        help="Optional login session max age in seconds. 0 disables expiry.",
    )
    parser.add_argument(
        "--no-seed-data",
        action="store_true",
        default=os.getenv("TELEGRAM_NO_SEED_DATA", "0") == "1",
        help=(
            "Start with no built-in Alice/Bob/dev conversation seed data. "
            "Use this for production-like local runs; validators keep the default seeds."
        ),
    )
    parser.add_argument(
        "--tls-cert-file",
        default=os.getenv("TELEGRAM_TLS_CERT_FILE", ""),
        help="Optional PEM certificate file for native TLS on the TCP control plane.",
    )
    parser.add_argument(
        "--tls-key-file",
        default=os.getenv("TELEGRAM_TLS_KEY_FILE", ""),
        help="Optional PEM private key file for native TLS on the TCP control plane.",
    )
    parser.add_argument(
        "--udp-port",
        type=int,
        default=int(os.getenv("TELEGRAM_UDP_PORT", "0")),
        help="Optional UDP media-plane echo port. 0 = disabled.",
    )
    parser.add_argument(
        "--notification-audio-decoder",
        default=os.getenv("TELEGRAM_NOTIFICATION_AUDIO_DECODER", ""),
        help="Trusted FFmpeg executable for validating short notification audio; empty searches PATH.",
    )
    parser.add_argument(
        "--support-user-id",
        default=os.getenv("TELEGRAM_SUPPORT_USER_ID", ""),
        help="Existing service user ID for Settings support; empty disables support chat.",
    )
    parser.add_argument(
        "--emoji-status-catalog-owner-user-id",
        default=os.getenv("TELEGRAM_EMOJI_STATUS_CATALOG_OWNER_USER_ID", ""),
        help="Trusted service user ID owning public default, colored and generic status effect packs.",
    )
    parser.add_argument(
        "--emoji-status-default-set-short-name",
        default=os.getenv("TELEGRAM_EMOJI_STATUS_DEFAULT_SET_SHORT_NAME", ""),
        help="Existing public custom emoji set short name owned by the configured status curator.",
    )
    parser.add_argument(
        "--emoji-status-colored-set-short-name",
        default=os.getenv("TELEGRAM_EMOJI_STATUS_COLORED_SET_SHORT_NAME", ""),
        help="Existing public custom emoji set short name for the status first row.",
    )
    parser.add_argument(
        "--emoji-status-generic-set-short-name",
        default=os.getenv("TELEGRAM_EMOJI_STATUS_GENERIC_SET_SHORT_NAME", ""),
        help="Existing public regular sticker set for generic status effects; empty uses custom-frame copies.",
    )
    parser.add_argument(
        "--emoji-status-collectibles-file",
        default=os.getenv("TELEGRAM_EMOJI_STATUS_COLLECTIBLES_FILE", ""),
        help="Trusted version1 JSON collectible ownership grants; empty imports no inventory.",
    )
    parser.add_argument(
        "--business-bots-file",
        default=os.getenv("TELEGRAM_BUSINESS_BOTS_FILE", ""),
        help="Trusted version1 JSON registrations bound to service users; empty exposes no bots.",
    )
    parser.add_argument(
        "--language-packs-file",
        default=os.getenv("TELEGRAM_LANGUAGE_PACKS_FILE", ""),
        help="Trusted version1 JSON language publications; empty publishes no language packs.",
    )
    parser.add_argument(
        "--public-language-code", action="append", default=[],
        help="Explicitly publish this existing language before login; repeat for every base. Default: none.",
    )
    parser.add_argument(
        "--suggested-language-code",
        default=os.getenv("TELEGRAM_SUGGESTED_LANGUAGE_CODE", ""),
        help="Optional published language offered at login; public access still requires the allowlist.",
    )
    parser.add_argument(
        "--business-bots-execution", action="store_true",
        default=os.getenv("TELEGRAM_BUSINESS_BOTS_EXECUTION", "") == "1",
        help="Enable registered-bot plaintext events/replies after owner configuration; other actions unavailable.",
    )
    parser.add_argument(
        "--call-relay-endpoint",
        default=os.getenv("TELEGRAM_CALL_RELAY_ENDPOINT", ""),
        help="Reachable host:port to advertise to callers when binding UDP to a wildcard address.",
    )
    parser.add_argument(
        "--screen-source",
        default="",
        help=(
            "Optional test-pattern source for the UDP frame stream. "
            "Format: '<pattern>[:<width>x<height>]' e.g. 'gradient:24x16'. "
            "Empty = legacy _fake_frame_payload."
        ),
    )
    parser.add_argument(
        "--web-port",
        type=int,
        default=int(os.getenv("TELEGRAM_WEB_PORT", "0")),
        help=(
            "Optional HTTP + WebSocket bridge port for the browser client (M110). "
            "0 = disabled. Serves server/web/index.html + app.js at / and exposes "
            "the same dispatch surface as --tcp-server over a WS upgrade at /ws."
        ),
    )
    parser.add_argument(
        "--metrics-port",
        type=int,
        default=int(os.getenv("TELEGRAM_METRICS_PORT", "0")),
        help=(
            "Optional sidecar /metrics + /healthz HTTP port (M92 observability). "
            "0 = disabled. Bind 0.0.0.0 so Prometheus scrapers in another "
            "container can reach it; use 127.0.0.1 if scraped locally."
        ),
    )
    parser.add_argument(
        "--metrics-host",
        default=os.getenv("TELEGRAM_METRICS_HOST", "127.0.0.1"),
        help="Bind address for --metrics-port (default 127.0.0.1; set 0.0.0.0 for cross-container scraping).",
    )
    parser.add_argument(
        "--redis-url",
        default=os.getenv("TELEGRAM_REDIS_URL", ""),
        help=(
            "Optional Redis REST gateway endpoint (M111+M116). When set with "
            "--redis-token, PresenceService reads/writes a hot-state cache "
            "before scanning the in-memory sessions table."
        ),
    )
    parser.add_argument(
        "--redis-token",
        default=os.getenv("TELEGRAM_REDIS_TOKEN", ""),
        help="Bearer token for the Redis REST gateway (PA-011).",
    )
    parser.add_argument(
        "--redis-fake",
        action="store_true",
        help=(
            "Bind an in-memory FakeRedisTransport instead of Redis. Useful "
            "for single-process dev to exercise the cache code path; not "
            "useful in multi-replica production (each replica gets its own)."
        ),
    )
    args = parser.parse_args()
    relay_endpoint = args.call_relay_endpoint
    if not relay_endpoint and args.udp_port and args.host not in ("", "0.0.0.0", "::"):
        relay_endpoint = f"{args.host}:{args.udp_port}"
    try:
        phone_otp_sender = configured_sender()
        email_sender = configured_email_sender()
        password_reset_sender = configured_email_sender(purpose="password_reset")
        email_update_sender = configured_email_sender(purpose="address_update")
    except ValueError as exc:
        parser.error(str(exc))

    persistence_anchor = args.db_file or args.state_file
    attachment_dir = args.attachment_dir or f"{persistence_anchor}.attachments"

    # M116: build the optional Redis hot-state cache before app construction
    # so PresenceService picks it up at __init__.
    redis_cache = None
    if args.redis_url:
        from .server.redis_cache import RedisCacheBridge, RedisHttpTransport
        transport = RedisHttpTransport(
            endpoint_url=args.redis_url,
            token=args.redis_token,
            dry_run=False,
        )
        redis_cache = RedisCacheBridge(transport)
        print(f"[server] Redis cache wired to {args.redis_url}")
    elif args.redis_fake:
        from .server.redis_cache import RedisCacheBridge
        redis_cache = RedisCacheBridge()  # FakeRedisTransport default
        print("[server] Redis cache wired to in-memory FakeRedisTransport (dev only)")

    try:
        collectible_grants = (read_collectible_grants(Path(args.emoji_status_collectibles_file))
                              if args.emoji_status_collectibles_file else ())
        bot_registrations = (read_business_bot_registrations(Path(args.business_bots_file))
                             if args.business_bots_file else ())
        language_packs = (read_language_packs(Path(args.language_packs_file))
                          if args.language_packs_file else ())
        LanguagePacksService(
            language_packs, suggested_language_code=args.suggested_language_code,
        ).public_subset(tuple(args.public_language_code))
    except (OSError, ValueError) as error:
        parser.error(str(error))

    app = create_app(
        state_file=None if (args.pg_dsn or args.db_file) else args.state_file,
        db_file=None if args.pg_dsn else (args.db_file or None),
        pg_dsn=args.pg_dsn or None,
        attachment_dir=attachment_dir,
        session_ttl_seconds=args.session_ttl_seconds,
        redis_cache=redis_cache,
        seed_defaults=not args.no_seed_data,
        phone_otp_sender=phone_otp_sender,
        email_sender=email_sender,
        password_reset_sender=password_reset_sender,
        email_update_sender=email_update_sender,
        call_relay_endpoint=relay_endpoint if args.udp_port else "",
        support_user_id=args.support_user_id,
        notification_audio_decoder=args.notification_audio_decoder,
        emoji_status_catalog=EmojiStatusCatalogConfig(args.emoji_status_catalog_owner_user_id,
            args.emoji_status_default_set_short_name, args.emoji_status_colored_set_short_name,
            args.emoji_status_generic_set_short_name),
        emoji_status_collectible_grants=collectible_grants,
        business_bot_registrations=bot_registrations,
        business_bot_execution_enabled=args.business_bots_execution,
        language_packs=language_packs,
        public_language_codes=tuple(args.public_language_code),
        suggested_language_code=args.suggested_language_code,
    )

    screen_source = None
    if args.screen_source:
        pattern, _, dims = args.screen_source.partition(":")
        width, height = 24, 16
        if dims:
            w_str, _, h_str = dims.partition("x")
            if w_str and h_str:
                width, height = int(w_str), int(h_str)
        screen_source = make_test_pattern_source(width=width, height=height, pattern=pattern or "gradient")

    if args.udp_port:
        serve_udp_in_thread(
            args.host,
            args.udp_port,
            call_grant=_build_call_media_grant(app.state,
                session_resolver=app.auth_service.resolve_session, state_access=app._access_state),
            authorizer=_build_session_authorizer(app.state,
                session_resolver=app.auth_service.resolve_session, state_access=app._access_state),
            screen_source=screen_source,
        )

    if args.web_port:
        serve_web_bridge_in_thread(args.host, args.web_port, app)
        print(f"[server] web bridge listening on http://{args.host}:{args.web_port}/")

    if args.metrics_port:
        bound = app.observability.start_http(host=args.metrics_host, port=args.metrics_port)
        print(f"[server] /metrics + /healthz on http://{args.metrics_host}:{bound}/")

    if args.tcp_server:
        serve_tcp(
            args.host,
            args.port,
            state_file=args.state_file,
            app=app,
            db_file=None if args.pg_dsn else (args.db_file or None),
            pg_dsn=args.pg_dsn or None,
            attachment_dir=attachment_dir,
            tls_cert_file=args.tls_cert_file or None,
            tls_key_file=args.tls_key_file or None,
        )
        return

    # If only sidecar threads (--web-port / --metrics-port) are set without
    # --tcp-server, block on the main thread so the process stays alive.
    if args.web_port or args.metrics_port:
        import threading
        threading.Event().wait()
        return

    app.run()


if __name__ == "__main__":
    main()
