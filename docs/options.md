# Options and integration reference

This page describes the options currently implemented by the daemon, its packaged
user service, NixOS module, QML client, and DankMaterialShell (DMS) widget. The
daemon is lock-only: Bluetooth presence never unlocks a session.

## Command-line options

The compiled daemon accepts the following options (also shown by
`kde-bluetooth-smartlocker --help`). Numeric defaults are supplied by
`src/main.cpp`; invalid values exit with status 2.

| Option | Default | Type / constraint | Description |
| --- | --- | --- | --- |
| `--help` | `off` | flag | Show help and exit. |
| `--version` | `off` | flag | Show application version and exit. |
| `--device` `DEVICE` | `none` | repeatable string | Bluetooth address or legacy BlueZ device object path. With no configured devices, dynamically watch every BlueZ `Device1` marked paired or trusted. |
| `--away-seconds SECONDS` | `30` | integer, >= 0 | Absence duration before locking. |
| `--snooze-seconds SECONDS` | `30` | integer, > 0 | Maximum snooze duration. |
| `--resume-grace-seconds SECONDS` | `30` | integer, >= 0 | Grace duration after resume. |
| `--minimum-present COUNT` | `1` | integer, > 0 | Number of configured devices that must be present for the simple policy. Cannot exceed an explicitly configured device count. |
| `--rssi-threshold DBM` | `-70` | integer, -100..0 | Default per-device BLE RSSI threshold. |
| `--rssi-hysteresis DB` | `5` | integer, > 0 | Default per-device RSSI hysteresis in dB. |
| `--rssi-samples COUNT` | `3` | integer, > 0 | Default per-device RSSI averaging window size. |
| `--prelock-notify` | `off` | flag | Send a pre-lock notification when the lead time is reached. |
| `--prelock-lead-seconds SECONDS` | `0` | integer, >= 0 | Lead time before locking; `0` notifies when the away countdown starts. |
| `--prelock-snooze-action` | `off` | flag | Include a Snooze action in the pre-lock notification (information-only by default). |
| `--startup-mode MODE` | `wait` | string, wait|immediate | Startup policy: wait for the first device observation, or begin the absence countdown immediately once Bluetooth is available. |
| `--adapter ADAPTER` | `auto` | string, adapter id or auto | Select a specific BlueZ adapter such as `hci0`; `auto` accepts any powered adapter. |
| `--log-level LEVEL` | `warning` | string, debug|info|warning|critical | Structured Qt logging verbosity (journald/stderr). |
| `--system-config PATH` | `/etc/kde-bluetooth-smartlocker/config.json` | path | System/default declarative JSON configuration layer. |
| `--user-config PATH` | `~/.config/kde-bluetooth-smartlocker/config.json` | path | User declarative JSON configuration layer edited through the daemon's validated API. |
| `--nixos-marker PATH` | `/etc/kde-bluetooth-smartlocker/generation` | path | NixOS generation marker; a changed marker clears runtime device overrides. |
| `--lock-command COMMAND` | `loginctl` | command string | Command used to request a session lock. The lock action invokes the command with `lock-session` and the revalidated active graphical session identifier. |
| `--lock-when-bluetooth-off` | `off` | flag | Fail-secure opt-in: treat an unavailable adapter as absence even during startup. After a healthy observation, runtime adapter failure uses the normal away duration by default. |

Device addresses may be colon-separated, hyphen-separated, or unseparated; the
legacy BlueZ object path form remains accepted. CLI devices and environment
devices are combined. Duplicate canonical addresses are rejected.

## Environment, settings, and user service

`SMARTLOCKER_DEVICES` is an optional semicolon-separated list of Bluetooth
addresses or legacy BlueZ object paths. Empty entries are ignored. It supplements
repeatable `--device` arguments. With neither source configured, the daemon
dynamically follows paired or trusted BlueZ devices.

Persistent daemon settings use `QSettings` beneath
`$XDG_CONFIG_HOME/kde-bluetooth-smartlocker` (Qt's normal per-user config
location). The installed user service reads optional environment assignments
from `%h/.config/kde-bluetooth-smartlocker/service.conf`, for example:

```ini
SMARTLOCKER_DEVICES=C0:1C:6A:75:9C:31;40:92:1A:53:8F:23
```

The leading `-` on systemd's `EnvironmentFile=-...` makes a missing file
non-fatal. The service sandbox only grants writes to
`%h/.config/kde-bluetooth-smartlocker`. If `XDG_CONFIG_HOME` is customized to a
different location, settings may be read-only under the sandbox and fail to
persist; keep the QSettings directory within the allowed path or adjust the
service policy locally. This service runs in the graphical user session and
needs access to the session D-Bus, host BlueZ system D-Bus, and logind lock
operation. Bluetooth presence is never an unlock signal.

The packaged user unit has these directives/settings:

| Directive | Value | Purpose |
| --- | --- | --- |
| `[Unit] Description` | `KDE Bluetooth SmartLocker` | Unit description. |
| `[Unit] After` | `graphical-session.target` | Start after the graphical session target. |
| `[Unit] PartOf` | `graphical-session.target` | Follow the graphical session lifecycle. |
| `[Unit] StartLimitIntervalSec` | `10min` | Restart limit interval. |
| `[Unit] StartLimitBurst` | `10` | Maximum starts in the interval. |
| `[Service] Type` | `simple` | Foreground daemon process. |
| `[Service] ExecStart` | installed `kde-bluetooth-smartlocker` | Start the daemon. |
| `[Service] EnvironmentFile` | `-%h/.config/kde-bluetooth-smartlocker/service.conf` | Optional user environment file. |
| `[Service] Restart` | `on-failure` | Restart after failure. |
| `[Service] RestartSec` | `2` | Delay before restart. |
| `[Service] NoNewPrivileges` | `yes` | Prevent privilege gain through exec. |
| `[Service] CapabilityBoundingSet` | empty | Grant no additional capabilities. |
| `[Service] ProtectSystem` | `strict` | Make system filesystems read-only. |
| `[Service] ProtectHome` | `read-only` | Make home read-only except declared writes. |
| `[Service] ProtectKernelTunables` | `yes` | Protect kernel tunables. |
| `[Service] ProtectControlGroups` | `yes` | Protect control groups. |
| `[Service] RestrictSUIDSGID` | `yes` | Disallow SUID/SGID execution. |
| `[Service] RestrictRealtime` | `yes` | Disallow realtime scheduling. |
| `[Service] LockPersonality` | `yes` | Restrict process personality changes. |
| `[Service] MemoryDenyWriteExecute` | `yes` | Disallow writable-and-executable memory. |
| `[Service] RestrictAddressFamilies` | `AF_UNIX AF_NETLINK` | Limit address families to local IPC and netlink. |
| `[Service] ReadWritePaths` | `%h/.config/kde-bluetooth-smartlocker` | Writable settings directory. |
| `[Install] WantedBy` | `graphical-session.target` | Enable with the graphical user session. |

## NixOS module

Import `inputs.kde-bluetooth-smartlocker.nixosModules.default` and configure
`services.kdeBluetoothSmartlocker`. The module enables a user service and adds
the package to system packages when `enable = true`.

| Option | Type | Default | Meaning |
| --- | --- | --- | --- |
| `enable` | `bool` | `false` | Enable the SmartLocker user service. |
| `package` | `lib.types.package` | `mkPackage pkgs` | Package built against the consuming system's nixpkgs / Qt. |
| `installDmsPlugin` | `lib.types.bool` | `true` | Install plugin under `/etc/xdg/quickshell/dms-plugins/bluetoothSmartLocker`. Set false if installed by another DMS integration. |
| `devices` | `lib.types.listOf lib.types.str` | `[ ]` | Bluetooth addresses or legacy BlueZ object paths to watch. |
| `awaySeconds` | `lib.types.ints.unsigned` | `30` | Absence duration before lock request. |
| `snoozeSeconds` | `lib.types.ints.positive` | `30` | Maximum snooze duration. |
| `resumeGraceSeconds` | `lib.types.ints.unsigned` | `30` | Post-resume grace duration. |
| `minimumPresent` | `lib.types.ints.positive` | `1` | Required present-device count for the simple policy. |
| `rssiThreshold` | `lib.types.ints.between (-100) 0` | `-70` | Default per-device RSSI threshold in dBm. |
| `rssiHysteresis` | `lib.types.ints.positive` | `5` | Default per-device RSSI hysteresis in dB. |
| `rssiSamples` | `lib.types.ints.positive` | `3` | Default per-device RSSI averaging window size. |
| `prelockNotify` | `lib.types.bool` | `false` | Send notification when the pre-lock lead time is reached. |
| `strict` | `lib.types.bool` | `false` | Make system/NixOS fields authoritative and block user overrides for enforced fields. |
| `policyMode` | `lib.types.enum [ "simple" "advanced" ]` | `"simple"` | Presence policy mode: simple N-of-M threshold or advanced named-group boolean expression. |
| `policyExpression` | `lib.types.nullOr lib.types.anything` | `null` | Advanced policy expression value: `device`, `group`, and nested `and`/`or` nodes. |
| `policyGroups` | `lib.types.attrsOf (lib.types.listOf lib.types.str)` | `{ }` | Named device groups for the advanced policy mode. |
| `prelockLeadSeconds` | `lib.types.ints.unsigned` | `0` | Pre-lock lead time; `0` notifies at the start of the away countdown. |
| `prelockSnoozeAction` | `lib.types.bool` | `false` | Include an actionable Snooze button in pre-lock notifications. |
| `startupMode` | `lib.types.enum [ "wait" "immediate" ]` | `"wait"` | Startup policy: wait for first observation or immediate absence countdown. |
| `adapter` | `lib.types.str` | `""` | Bluetooth adapter identifier such as `hci0`, or empty for automatic selection. |
| `logLevel` | `lib.types.enum [ "debug" "info" "warning" "critical" ]` | `"warning"` | Structured logging verbosity. |
| `lockWhenBluetoothOff` | `lib.types.bool` | `false` | Treat an unavailable adapter as absence even during startup (fail-secure opt-in). |
| `deviceOverrides` | `lib.types.attrsOf lib.types.anything` | `{ }` | Per-device declarative settings keyed by address (`enabled`, `bleEnabled`, `connectionEnabled`, `rssiThreshold`, `connectionRssiThreshold`, `rssiHysteresis`, `rssiSamples`). |

`devices` accepts colon/hyphen/unseparated Bluetooth addresses and legacy
`/org/bluez/hciN/dev_XX_XX_XX_XX_XX_XX` paths; module assertions reject other
values. The module writes a typed system configuration layer to
`/etc/kde-bluetooth-smartlocker/config.json`, writes the current NixOS
generation to `/etc/kde-bluetooth-smartlocker/generation` so the daemon can
clear runtime device overrides after activation, and installs the DMS plugin by
default. Its user service uses the same restart and hardening settings listed
above.

## Configuration layers and policy

The daemon merges two typed JSON layers over CLI defaults:

- System/default layer: `--system-config` (NixOS writes this file; it is the
  baseline and may set `"strict": true`).
- User layer: `--user-config`, edited through the daemon's validated D-Bus API
  so invalid input is rejected with a warning while the last valid
  configuration stays active.

In normal mode user fields override system fields. In strict mode any field
present in the system layer is enforced and user overrides are refused.
Device lists always extend across layers; declarative devices can be disabled
at runtime (persisted in `QSettings` until the NixOS generation marker changes)
but cannot be removed through the UI. Per-device runtime activation and RSSI
thresholds/hysteresis/averaging are persisted in `QSettings`.

Configuration object keys:

- Scalars: `awaySeconds`, `snoozeSeconds`, `resumeGraceSeconds`, `strict`,
  `adapter`, `logLevel`, `lockWhenBluetoothOff`.
- `devices`: array of Bluetooth addresses; `deviceSettings`: map of address to
  `enabled`, `bleEnabled`, `connectionEnabled`, `rssiThreshold`,
  `connectionRssiThreshold`, `rssiHysteresis`, `rssiSamples`.
- `notifications`: `enabled`, `leadSeconds` (`0` means start of countdown), and
  `snoozeAction` (false = information-only default).
- `startup`: `mode` = `wait` (safe default; wait until the policy is observed
  once) or `immediate` (strict startup absence countdown once Bluetooth is
  available; startup controller failure still never locks).
- `policy`: `mode` = `simple` (default any-of / N-of-M via `minimumPresent`)
  or `advanced` with `groups` (`name -> [addresses]`) and `expression`
  (`{"device":"MAC"}`, `{"group":"name"}`, or nested `{"and":[...]}` /
  `{"or":[...]}`). A group is present when any member is present. Empty
  groups, unknown devices/groups, and empty AND/OR nodes are rejected while
  the last valid policy remains active.

## D-Bus service API

`org.kde.SmartLocker1` on `/SmartLocker` exposes the QML client surface and
configuration API: `State`, `Devices`, `AwaySeconds`, `SnoozeSeconds`,
`ResumeGraceSeconds`, `MinimumPresent`, `PolicyJson`, `StrictMode`,
`PrelockNotificationsEnabled`, `PrelockLeadSeconds`, `PrelockSnoozeAction`,
`StartupMode`, `Adapter`, `AvailableAdapters`, `AvailableDevices`,
`AvailableDevicesJson`, `LogLevel`, `LastError`, `DeviceSettings`, the
per-device getters/setters for enabled state, BLE/connection sources, RSSI
thresholds, hysteresis, and averaging, plus `SetAwaySeconds`,
`SetSnoozeSeconds`, `SetResumeGraceSeconds`, `SetMinimumPresent`,
`SetPolicyJson`, `SetPrelockNotifications`, `SetPrelockLeadSeconds`,
`SetPrelockSnoozeAction`, `SetStartupMode`, `SetAdapter`, `SetLogLevel`,
`ReloadConfig`, `AddDevice`, `RemoveDevice`, `SetEnabled`, and `Snooze`.
Mutating calls are refused while the session is locking or locked. The daemon
revalidates the active graphical session for its user immediately before
locking and passes that session identifier to `loginctl lock-session`.

## DMS preferences

The pure-QML DMS plugin exposes only widget preferences here; daemon policy and
per-device settings are controlled by the daemon/CLI/NixOS module.

| Preference | Type | Default | Range / meaning |
| --- | --- | --- | --- |
| `showLabel` | bool | `true` | Show the short state label next to the icon in the bar. |
| `showThresholds` | bool | `true` | Show the per-device BLE range and connection strength controls in the popout. |
| `refreshIntervalSec` | integer seconds | `2` | Poll interval, minimum `2`, maximum `30` seconds. |

## Native QML `SmartLockerClient` API

Import `org.kde.smartlocker 1.0`. This native plugin is built against a specific
Qt minor release and must be loaded by a Qt-compatible host.

Properties: `state` (string), `devices` (string list), `snoozeSeconds` (integer),
`lastError` (string), `awaySeconds` (integer), `resumeGraceSeconds` (integer),
`minimumPresent` (integer), `policyJson` (string), `prelockNotify` (boolean),
`prelockLeadSeconds` (integer), `prelockSnoozeAction` (boolean), `startupMode`
(string), `adapter` (string), `logLevel` (string), `strictMode` (boolean),
`availableAdapters` (string list), and `availableDevices` (variant list).
Signals: `stateChanged`, `devicesChanged`, `settingsChanged`,
`errorOccurred`, and `availableDevicesChanged`. The client methods are:

| Method | Parameters | Result / behavior |
| --- | --- | --- |
| `clearError()` | — | Clear the displayed error. |
| `refresh()` | — | Refresh daemon state, configuration, availability, and device settings asynchronously. |
| `refreshDevices()` | — | Refresh the device list asynchronously. |
| `setEnabled(enabled)` | bool | Enable or disable locking. |
| `snooze(seconds)` | integer | Snooze for the requested duration. |
| `setAwaySeconds(seconds)` | integer | Change the away duration through the validated user layer. |
| `setSnoozeSeconds(seconds)` | integer | Change the snooze duration cap. |
| `setResumeGraceSeconds(seconds)` | integer | Change the post-resume grace period. |
| `setMinimumPresent(count)` | integer | Change the simple policy N-of-M threshold. |
| `setPolicyJson(json)` | string | Apply a validated simple or advanced policy object. |
| `setPrelockNotify(enabled)` | bool | Enable or disable pre-lock notifications. |
| `setPrelockLeadSeconds(seconds)` | integer | Change notification lead time. |
| `setPrelockSnoozeAction(enabled)` | bool | Toggle the notification Snooze action. |
| `setStartupMode(mode)` | string | Set `wait` or `immediate` startup behavior. |
| `setAdapter(adapter)` | string | Select an adapter (`hciN`) or empty for automatic. |
| `setLogLevel(level)` | string | Set structured logging verbosity. |
| `reloadConfig()` | — | Re-read configuration layers, retaining the last valid configuration on error. |
| `addDevice(path)` | string | Add a user-layer device address or legacy BlueZ path. |
| `removeDevice(path)` | string | Remove a user-added device; declarative devices cannot be removed. |
| `setDeviceEnabled(path, enabled)` | string, bool | Enable/disable a device. |
| `setDeviceBleEnabled(path, enabled)` | string, bool | Enable/disable BLE presence for a device. |
| `setDeviceConnectionEnabled(path, enabled)` | string, bool | Enable/disable connection presence for a device. |
| `setDeviceRssiThreshold(path, thresholdDbm)` | string, integer | Set BLE RSSI threshold. |
| `setDeviceConnectionRssiThreshold(path, thresholdDbm)` | string, integer | Set connection RSSI threshold. |
| `setDeviceRssiHysteresis(path, hysteresisDb)` | string, integer | Set per-device RSSI hysteresis. |
| `setDeviceRssiSamples(path, sampleCount)` | string, integer | Set per-device RSSI averaging window. |
| `deviceEnabled(path)` | string | Read device enabled state; initial fallback `true`. |
| `deviceBleEnabled(path)` | string | Read BLE enabled state; initial fallback `true`. |
| `deviceConnectionEnabled(path)` | string | Read connection enabled state; initial fallback `true`. |
| `deviceRssiThreshold(path)` | string | Read BLE RSSI threshold; initial fallback `-70` dBm. |
| `deviceConnectionRssiThreshold(path)` | string | Read connection RSSI threshold; initial fallback `-70` dBm. |
| `deviceRssiHysteresis(path)` | string | Read per-device RSSI hysteresis; initial fallback `5` dB. |
| `deviceRssiSamples(path)` | string | Read per-device RSSI averaging window; initial fallback `3`. |
| `deviceBleRssiAvailable(path)` | string | Whether a fresh BLE RSSI value is available; initial fallback `false`. |
| `deviceBleRssiDbm(path)` | string | BLE RSSI in dBm; initial fallback `0`. |
| `deviceConnectionRssiAvailable(path)` | string | Whether a connection RSSI value is available; initial fallback `false`. |
| `deviceConnectionRssiDbm(path)` | string | Connection RSSI in dBm; initial fallback `0`. |
| `deviceName(path)` | string | Cached device name; initial fallback empty string. |
| `deviceDeclarative(path)` | string | Whether the device comes from the declarative device list. |

Getters are cache-only and safe in QML bindings; `refresh()` populates them
asynchronously and emits `settingsChanged`. Client-side `unavailable` indicates
the daemon is missing/unreachable. It never provides an unlock operation.

## AppImage and host requirements

The x86_64 AppImage bundles the daemon's **Qt 6.12 runtime**. This is separate
from the only supported host Plasma integration: its native QML plugin is built
for **host Plasma/Qt 6.11.1 only**. Do not load the Qt 6.11.1 native plugin into
the AppImage's Qt 6.12 runtime or into a different host Qt version. The DMS
plugin is pure QML and uses host `busctl` over D-Bus, so it is not coupled to
the native plugin's Qt minor version.

### Host requirements

The AppImage is not a replacement for host services or a desktop session. The
host must provide:

- BlueZ on the system D-Bus and the host's Bluetooth controller.
- A working session D-Bus and systemd user manager (`systemctl --user`).
- logind support and a usable `loginctl lock-session` operation for the active
  session.
- A supported graphical session/lock screen. The host must provide a desktop
  shell; DMS installs require the DMS runtime, while the Plasma session must
  use Qt 6.11.1.
- `busctl` for the DMS pure-QML widget.

The AppImage does not bundle BlueZ, the controller, the D-Bus daemon, logind,
`loginctl`, the Plasma session, or the DMS runtime. CI tests cannot establish that real hardware, a desktop shell,
or a real session lock works; verifying those behaviors is deployment-only.

### Install and uninstall

Run the downloaded AppImage explicitly; `auto` detects DMS or Plasma:

```sh
./kde-bluetooth-smartlocker-*.AppImage --install [--desktop auto|dms|plasma]
./kde-bluetooth-smartlocker-*.AppImage --uninstall
```

Installation is per-user and uses stable paths:

| Item | Path (XDG default) | Purpose |
| --- | --- | --- |
| AppImage | `$XDG_DATA_HOME/kde-bluetooth-smartlocker/kde-bluetooth-smartlocker.AppImage` (`~/.local/share`) | Installed executable used by the service. |
| systemd user unit | `$XDG_CONFIG_HOME/systemd/user/kde-bluetooth-smartlocker.service` (`~/.config/systemd/user`) | Starts the daemon with the graphical session. |
| service environment | `%h/.config/kde-bluetooth-smartlocker/service.conf` | Optional environment file; set `SMARTLOCKER_DEVICES` here. |
| DMS plugin | `$XDG_DATA_HOME/quickshell/dms-plugins/bluetoothSmartLocker` | Pure-QML widget files. |
| Plasma plasmoid | `$XDG_DATA_HOME/plasma/plasmoids/org.kde.smartlocker` | Plasma widget files. |
| Plasma QML module | `$XDG_DATA_HOME/qt6/qml/org/kde/smartlocker` | Qt 6.11.1 native plugin and `qmldir`. |

The installer enables and starts `kde-bluetooth-smartlocker.service` in the
user manager. Service environment assignments belong in `service.conf`, for
example `SMARTLOCKER_DEVICES=AA:BB:CC:DD:EE:FF`. The installer records owned
paths; uninstall removes those paths and its unit/plugin enablement but retains
`service.conf` and daemon settings in `~/.config/kde-bluetooth-smartlocker/`.
Plasma's QML import environment is supplied by
`~/.config/plasma-workspace/env/smartlocker-qml.sh`; restart Plasma or log out
and back in after installation for the import path to take effect.

## Versioning, changelog, and required checks

Changes to software or package inputs require a strictly higher SemVer version
and a corresponding `CHANGELOG.md` entry headed `## <new-version>` (for
example, `## 0.19.0`). The release entry follows the heading and summarizes the
software change. Documentation-only and CI-only changes (as well as test-only
and checker-script-only changes) are exempt from the application
version/changelog requirement; a mixed
software plus documentation/CI change still requires both the higher version
and changelog entry. Keep the five application version declarations in sync as
described in the README.

For repository branch protection, configure **`CI / required-checks`** as a
required status check on the protected branch. GitHub Actions workflows cannot
enable branch protection or make a check required; a repository administrator
must set this in the branch protection/ruleset settings. The CI job does not
replace real deployment verification: hardware presence and actual desktop
session locking must be checked on a supported host.
