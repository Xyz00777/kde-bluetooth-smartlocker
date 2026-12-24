# Changelog

## 0.20.5

Make Bluetooth adapter unavailability stop lock attempts by default, including after a healthy observation. Preserve an in-progress away countdown for recovery; `--lock-when-bluetooth-off` now opts into fail-secure locking while the adapter is unavailable. Include the lock command's stderr in failure logs and runtime errors to make rejected session-lock requests diagnosable.

## 0.20.3

Include `systemd` (`busctl`) and `python3` in `mkPackage`'s `nativeBuildInputs` in `flake.nix` so the isolated D-Bus CTest suites (`daemon-device-settings-api` and `daemon-config-api`) do not fail when building against a `nixpkgs` that does not propagate them.

## 0.20.2

Fix Nix `checkPhase` QML linting with Qt 6.12.1+: filter the expected `Failed to import org.kde.smartlocker` diagnostic for the plugin-only native QML module (while still failing on genuine unresolved imports), and reword the top comment in `examples/quickshell/shell.qml` so `qmllint` does not parse it as an invalid lint directive.

## 0.20.1

Fix an infinite recursion in the NixOS module when evaluating the generation marker: derive it from the NixOS label and a hash of the declarative module configuration instead of referencing `config.system.build.toplevel`.

## 0.20.0

Polish the Plasma and DMS widgets: clearer presence-policy status, compact device signal tuning, and a scrollable DMS configuration view.

Implement the remaining grill-me design decisions across the daemon, configuration, BlueZ monitoring, and both frontends:

- Layered typed JSON configuration with system/default and user layers, strict system-enforced fields, validated user edits, and NixOS generation-marker reset of runtime overrides.
- Advanced opt-in multi-device policy with named device groups and nested AND/OR expressions; simple any-of/all-of/N-of-M remains the default; invalid policies are rejected while the last valid policy stays active.
- Per-device RSSI hysteresis and averaging controls in the daemon, D-Bus API, QML client, Plasma, and DMS.
- Configurable pre-lock notification lead time with information-only default and optional Snooze action.
- Configurable startup mode (wait for first observation or immediate absence countdown), configurable log verbosity, and explicit Bluetooth adapter selection.
- Graphical device picker for paired/trusted BlueZ devices, manual address entry, and removal of user-added devices (declarative devices remain undeletable).
- Bounded active presence probing fallback, monitor reinitialization after resume, and BlueZ device/adapter inventory APIs.
- Active graphical session revalidation before locking with the session identifier passed to `loginctl lock-session`.
- Full configuration overview in the Plasma plasmoid and DMS widget, RSSI-dominant/fallback indicators, and daemon error propagation.
- NixOS module now exposes the full policy, notification, startup, adapter, logging, strict-mode, and per-device option model and writes the system configuration layer.

## 0.19.0

Extend the lock-only Bluetooth presence daemon with a portable x86_64 AppImage and user-scoped desktop integration. The AppImage includes the daemon, Qt/QML runtime, DMS plugin, and Qt-matched Plasma integrations, with a per-user installer for the application and systemd user service.

The host remains responsible for BlueZ, D-Bus, logind/`loginctl`, and the desktop shell. Plasma native QML plugins must match the host's Qt minor version; the DMS plugin remains pure QML. Bluetooth presence continues to request locking only; it never unlocks a session.
