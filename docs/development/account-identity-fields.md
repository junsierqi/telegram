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

The newer Settings Search implementation and several callback dependencies remain
in inherited working-tree changes. Exact candidate isolation detected that they
are absent from the current committed base. Completing and publishing that full
dependency set, including Email discoverability, is immediate subsequent work;
this field correction does not claim search alignment is complete.
