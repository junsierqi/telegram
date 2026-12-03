# Interface scale settings

The Settings hub and General page share one desktop-local scale controller.
Reference: Telegram Desktop 7.4.4, `settings/sections/settings_main.cpp`,
`SetupInterfaceScale` (1058–1207 in the pinned reference checkout).

A completed mouse or keyboard interaction proposes a scale. A changed effective
scale opens the reference restart confirmation with Restart and Cancel actions.
Only Restart saves the new selection and starts a replacement application.
Cancel and Escape restore the currently configured controls without writing.
Changing automatic/custom mode at the same effective scale saves that mode
without a restart. Programmatic rendering does not constitute confirmation.

The controller rejects covered, closed, superseded-account and stale-preference
confirmations. Save or process-launch failure restores the previous settings;
the confirmation remains available for retry. A successful launch retains the
original command-line arguments and removes inherited QT_SCALE_FACTOR so that
the child applies its saved configuration at startup.

The keys remain `appearance/default_interface_scale` and
`appearance/interface_scale`. These are device-local preferences, requiring no
Python API, account permission or shared-core UI policy.

## Verification boundaries

`scripts/validate_desktop_interface_scale.py` exercises both actual Qt surfaces
against an owned local service and isolated QSettings. It checks mouse/keyboard
completion, unchanged values, programmatic updates, Cancel/Escape, default and
custom modes, controlled launch failure/retry, newer preferences and inactive
page/account guards. Process-launch success/failure uses the existing workflow
fixture; this does not attest an actual operating-system application restart.
The original implementation fails the same workflow because it saves before
confirmation. Light/dark captures cover the affected modal states.

The scale preview bubble, native physical-DPI range/automatic-scale behavior,
and full-page pixel comparison remain part of the visual acceptance round.
This transaction fix does not complete Settings or whole-desktop acceptance.
