# Account identity fields

The project service uses verified email as the primary private sign-in identity.
Edit profile presents the existing owner-scoped Email field separately from the
discoverable public Username. The project profile contract has no phone field,
so its editor omits the additional empty Phone number placeholder. This selection
depends on provider identity, including while disconnected, and does not interpret
phone-login capability as phone profile/edit permission.

Telegram Desktop7.4.4 still displays its self phone with its existing desktop
change restriction (`settings/sections/settings_information.cpp`). The reference
preview keeps that presentation and sample phone. This project-specific email
adaptation does not claim that official Telegram removed Phone or that an
official provider/phone API has been implemented.

The existing verified binding/change form and service-side password, email-code
and 2FA checks remain authoritative. The UI checks the current actor, provider
and generation before presenting the owner Email response. A private sign-in
address must not become a discoverable public username. SMTP delivery requires
its configured transport; local acceptance uses owned delivery fixtures.

The native registration workflow checks the actual owner Email/public Username
fields and absence of the phone placeholder, captures the editor, then continues
existing public-username privacy checks. Recovery/address-change retains its
same-owner assertions; reference preview explicitly retains Phone. The overall
driver strictly exports the actual editor capture when requested. These bounded
desktop/service checks do not accept whole UI, mobile, official connector or Wallet.

The project Save Bio action uses the existing34px native box-button height.
Its label is painted at top7; relying on the zero-padding QPushButton size hint
cropped the text. Native owner registration and real bio save workflows check
the visible action's font bounds, and editor captures are inspected separately.
This caller-specific repair preserves loading, unchanged/over-limit enablement,
service-owned limits and durable save/reload. It does not accept the whole page.

Settings Search includes a project-only Email result using static labels and
scoped recent entry IDs. It opens the existing authenticated owner editor and
locates the Email row without changing it. No private email value is indexed or
stored in search recents. Reference preview retains Phone and has no project
Email result. The actual registration workflow searches, activates and checks
the owner field, captures search/editor, then continues public username checks.
The driver requires both result-activation evidence and both PNGs. The complete
frontend dependency set is published together; preview gift/Stars data remains
separate from real service acceptance. Whole search registry/FAQ/deep-link and
whole-page pixel acceptance still require their own source/runtime audit.
