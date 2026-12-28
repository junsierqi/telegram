# Desktop device cache protection

The desktop account-storage library owns device cache protection. `client_core`
has no Qt, native keyring or platform UI dependency. Account permissions and
authoritative durable service data remain under the Python service.

Windows keeps its existing DPAPI implementation. Linux and macOS use the
existing public cache functions with OpenSSL 3 authenticated encryption and
native user credential storage. Linux requires libsecret and an unlocked Secret
Service, such as GNOME Keyring or a compatible desktop service. macOS uses the
user Keychain through the Security framework. No raw-key file or plaintext cache
fallback is provided. An unavailable, locked or denied credential store prevents
publishing a device key record; existing records are retained for later recovery.

The POSIX device record contains a versioned type prefix and a cache-key
identifier. The actual key is stored only in the native credential item under
`org.telegramlike.desktop.CacheKey`. Existing identical keys reuse that item.
The cache record has its own versioned type prefix, a fresh nonce, ciphertext
and authentication tag. These records are distinct from Windows DPAPI and local
passcode records. Copying an account cache without its native user credential
does not provide a portable credential backup.

Linux credential operations have cancellable five-second deadlines. They do not
unlock the user's keyring automatically. The cache API remains synchronous;
first-time access to an unavailable credential service can wait for that deadline.
POSIX local-passcode UI and device-idle handling remain unsupported by this
change and require their own implementation and acceptance.

Normal startup reads and restores an existing device-cache key record independently
of local-passcode UI support. If the native credential store is unavailable, the
original record is retained and a replacement key is refused. Unlock the native
credential store and restart to retry recovery; the cache is not silently reset.

`desktop_cache_protection_test` exercises real public cache APIs, a new process
restoring the same device record, binary data, wrong-key/record/integrity rejection
and exact owned credential cleanup. Linux additionally starts a child with a
genuinely unavailable DBus address and requires failure without publishing a
replacement. These are functional correctness checks using established libraries,
not a cryptographic security audit.

Linux CI starts a disposable private DBus and GNOME Keyring session before native
acceptance. `scripts/desktop_keyring_session.py` records kernel start identities
and stops only those exact owned processes. The generated keyring password is
sent through a private pipe and is not written to logs, artifacts or the CI
environment. Native user keyrings are not unlocked or deleted. Actual Linux and
macOS builds and affected forwarding/outbox workflows must pass independently;
Windows checks and source inspection do not establish foreign-platform acceptance.

API references:

- [OpenSSL EVP authenticated encryption](https://docs.openssl.org/3.0/man3/EVP_EncryptInit/)
- [libsecret password storage](https://gnome.pages.gitlab.gnome.org/libsecret/func.password_store_sync.html)
- [Apple generic-password Keychain items](https://developer.apple.com/documentation/security/ksecclassgenericpassword)

The compiled native-cache capability is separate from password-lock support.
Saved-account availability, recovery protection, inactive-account saves and cache
clearing use the cache capability on Windows, Linux and macOS. A missing native
key on these platforms blocks a protected write or clear; it does not select a
plaintext fallback. Password-lock UI, idle handling and their tests keep the
original password capability and remain unavailable on POSIX.

Native cold-start account acceptance reuses
`scripts/validate_desktop_account_recovery.py --case success` and
`--case cached-pending` on Linux and macOS. These explicit cases exercise the
existing saved-account and protected pending-cache recovery paths against the
real Python service. Windows retains the complete default suite. POSIX default
`all` and password-lock cases are rejected because password and idle support
remain separate unfinished work. CI retains each case under
`artifacts/platform-account-recovery`; actual target execution is required.

The dedicated acceptance branch uses a commit-specific CI concurrency group so
a later verified head can build while earlier feedback finishes. Ordinary
branches retain branch-level cancellation. Repeating the same acceptance head
still shares its group; preserve its original feedback before any rerun.
