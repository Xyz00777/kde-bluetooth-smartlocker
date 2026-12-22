# PROJECT KNOWLEDGE BASE

**Generated:** 2026-10-07T12:09:13Z
**Commit:** 59ec353
**Branch:** main

## OVERVIEW
Lock-only Bluetooth presence daemon for KDE Plasma 6 and DankMaterialShell (DMS). Watches BlueZ devices over system D-Bus; when every configured device is absent for the away duration, it requests a session lock via `loginctl lock-session`. **Bluetooth presence never unlocks.** Stack: C++20, Qt6 (Core/DBus/Qml), CMake, Nix.

## STRUCTURE
```
kde-bluetooth-smartlocker/
├── src/            # C++ impl: main, daemon, config, bluez_monitor, state_machine, qml_plugin
├── include/smartlocker/  # public headers, 1:1 with src/
├── plasmoid/       # Plasma 6 package: QML UI + native QML plugin module
├── dms-plugin/     # DankMaterialShell plugin: pure QML over D-Bus (busctl), no native module
├── examples/quickshell/ # runnable Quickshell config reusing the same QML plugin
├── docs/           # integration guides (quickshell.md, dms.md)
├── tests/          # single custom-harness test executable
├── systemd/        # user-service template (CMake-configured)
├── scripts/        # version, documentation, release, and packaging checks
├── flake.nix       # Nix package + dev shell + inline NixOS module
└── CMakeLists.txt  # sole build definition (no per-dir CMake)
```

## WHERE TO LOOK
| Task | Location | Notes |
|------|----------|-------|
| Daemon entry / CLI | `src/main.cpp` | `QCoreApplication`, arg parsing, D-Bus registration |
| Lock policy logic | `src/state_machine.cpp` | pure C++20, no Qt; simple N-of-M + advanced named-group AND/OR expressions; unit-tested |
| Layered configuration | `include/smartlocker/config.hpp`, `src/config.cpp` | typed JSON system/user layers, strict enforcement, validation, user-layer persistence |
| D-Bus service + lock exec | `src/daemon.cpp` | `org.kde.SmartLocker1`, config/API surface, QSettings runtime overrides, generation-marker reset, lock retry/verify, session revalidation |
| Device specs | `include/smartlocker/device_spec.hpp`, `src/device_spec.cpp` | pure MAC/path normalization and auto-selection predicate |
| BlueZ monitoring | `src/bluez_monitor.cpp` | ObjectManager enumeration, adapter filter/inventory, MAC mapping, RSSI caching, InterfacesRemoved, bounded active probing, resume reinit |
| Plasma UI | `plasmoid/contents/ui/` | `main.qml`, `DevicePolicyRow.qml`, `ConfigOverview.qml` |
| DMS plugin | `dms-plugin/` | pure QML widget + `plugin.json`; state/controls over D-Bus via `busctl`, no native module |
| DMS install / enable | `flake.nix` (`installDmsPlugin`), `CMakeLists.txt` | installed at `share/kde-bluetooth-smartlocker/dms-plugin`; module links it to `/etc/xdg/quickshell/dms-plugins/bluetoothSmartLocker` |
| Quickshell UI | `examples/quickshell/shell.qml` | standalone `FloatingWindow`; reuses the same `org.kde.smartlocker` plugin, no extra C++ |
| QML↔daemon bridge | `src/qml_plugin.cpp` | `SmartLockerClient` D-Bus client |
| Tests | `tests/state_machine_test.cpp` | custom harness, not QTest |
| Packaging / NixOS module | `flake.nix` | inline module, hardened user unit |

## CODE MAP
| Symbol | Type | Location | Refs | Role |
|--------|------|----------|------|------|
| `StateMachine` | class | `include/smartlocker/state_machine.hpp` | 16 | pure policy engine; simple + advanced policy, `advanceTo()` returns `Action::Lock` |
| `ConfigStore` | class | `include/smartlocker/config.hpp` | — | typed layered JSON config merge/validation/persistence |
| `Daemon` | class | `include/smartlocker/daemon.hpp` | — | D-Bus service object; owns machine, monitor, timers, lock process |
| `BluezMonitor` | class | `include/smartlocker/bluez_monitor.hpp` | — | BlueZ presence/RSSI observer, adapter inventory, active probing |
| `SmartLockerClient` | class | `src/qml_plugin.cpp` | — | QML-facing D-Bus client |
| `SmartLockerPlugin` | class | `src/qml_plugin.cpp` | — | registers `SmartLockerClient` QML type |
| `main()` | func | `src/main.cpp` | — | boot: parse → Daemon → register D-Bus → exec |

## CONVENTIONS
- **C++20**, `-Wall -Wextra -Wpedantic -Werror` on every target. No `.clang-format`/`.editorconfig`/`.clang-tidy` — warnings-as-errors is the only style gate.
- **No KDE Frameworks / ECM / KConfig / i18n.** Plain Qt6 Core/DBus/Qml. Persistence via `QSettings` (`kde-bluetooth-smartlocker/daemon`).
- **Flat `src/`** — no per-module subdirs; headers under `include/smartlocker/` mirror `src/` 1:1.
- **Three frontends over one daemon**, not one GUI app: headless daemon (`main.cpp`, systemd) + Plasma QML frontend (`main.qml` via `SmartLockerClient`) + pure-QML DMS plugin (`dms-plugin/`, D-Bus via `busctl`, no native module).
- **Configuration** is layered JSON: system/default (`--system-config`, NixOS-generated) plus user (`--user-config`, edited via daemon D-Bus); strict mode enforces system fields; runtime device activation/RSSI settings live in `QSettings` and reset on NixOS generation-marker change. Policy supports simple N-of-M and advanced named groups with nested AND/OR expressions.
- **Version defined in 5 places** that must stay in sync: `CMakeLists.txt`, `flake.nix`, `src/main.cpp`, `plasmoid/metadata.json`, `dms-plugin/plugin.json`. Checked by `scripts/check-version.sh`, wired as `.githooks/pre-commit` (opt-in per clone via `git config core.hooksPath .githooks`); CI runs the same checker on every push and pull request.
- **Release policy** — software/package changes require a strictly higher SemVer version and a `CHANGELOG.md` entry headed `## <version>`; update all 5 version sources together. Docs/Markdown, CI, tests, hooks, and checker-only changes are exempt when they are the only changes. Mixed software plus docs/CI changes require both the version increase and changelog entry. Keep changelog headings as `## 0.19.0` and put the release summary beneath that heading.
- **AppImage platform boundary** — the daemon's bundled runtime is Qt 6.12; the only supported host Plasma native plugin is Qt 6.11.1. DMS uses a pure-QML plugin. The AppImage relies on host BlueZ, D-Bus, logind/`loginctl`, systemd user services, and a supported graphical shell/lock screen.
- **Required CI check** — branch protection must require `CI / required-checks`. A GitHub Actions workflow cannot configure branch protection; a repository administrator must enable the rule in GitHub settings. Real Bluetooth hardware and real desktop/session lock verification remain deployment-only checks.
- `Q_LOGGING_CATEGORY` under `org.kde.smartlocker` for daemon, `org.kde.smartlocker.main` for main.

## ANTI-PATTERNS (THIS PROJECT)
- **Never implement automatic unlock.** Lock-only is a hard invariant.
- **Never trust stale RSSI** after a previously-connected device disconnects (BlueZ retains last RSSI).
- **Never lock on startup/controller failure** — wait/retry, don't lock; after a healthy observation runtime adapter failure uses the normal away duration (Q22-RUNTIME).
- **Device lists always extend across config layers; declarative devices cannot be deleted through the UI.**
- **Invalid advanced policy/config is rejected with an error while the last valid configuration stays active.**
- **Never use Plasma-private APIs to lock** — always `loginctl lock-session`.
- **Never delete declarative devices through the UI** — device lists only extend.
- **Never convert unexpected errors into absence.**
- **Never ship a duplicate in-process runtime** — QML uses a thin D-Bus client only.
- **Never add a manual lock-screen button** to the UI.

## UNIQUE STYLES
- State machine is **pure C++20** (no Qt) for testability; `TimePoint = steady_clock`.
- `sessionLocked()` treats both logind `locking` and `locked` as mutation-blocked.
- Lock command is verified post-run; failure to actually lock triggers retry.
- Device specs and D-Bus IDs use canonical uppercase colon-separated Bluetooth MAC addresses; legacy object paths are accepted only as config input.
- Empty device config dynamically watches every BlueZ Device1 marked paired or trusted.
- `InterfacesRemoved` from BlueZ = device absence.
- Startup/controller failure waits and retries without locking. After a previously healthy observation, an unavailable adapter reports Error and uses the normal away duration before locking (Q22-RUNTIME); `--lock-when-bluetooth-off` additionally opts into fail-secure startup absence.

## COMMANDS
```bash
# Build + test (CMake)
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure

# Nix (CI runs this)
nix build .# --no-link

# Dev shell (sets QML_IMPORT_PATH, QT_PLUGIN_PATH)
nix develop

# Version consistency check
./scripts/check-version.sh

# Documentation inventory and policy checks
bash scripts/check-documentation.sh build/kde-bluetooth-smartlocker
bash scripts/test-documentation-checker.sh build/kde-bluetooth-smartlocker
```

## NOTES
- `qmllint` cannot auto-discover QML import paths (nixpkgs #31725); pass `-I` explicitly. Known diagnostics (`SmartLockerClient was not found`, `Unused import`, `org.kde.smartlocker`) are filtered; genuine `Failed to import` fails the build.
- `qmlimportscanner` moved to `libexec/` in qtdeclarative 6.11.1; add it to `PATH` in the dev shell.
- If `PrepareForSleep` subscription fails, resume grace does not apply (logged warning).
- Persisted RSSI thresholds are range-checked and repaired on load.
- The DMS plugin is pure QML and uses `busctl`, so it does not import `org.kde.smartlocker` and is not coupled to the native plugin's Qt minor version. The NixOS module installs it with `environment.etc` because DMS hardcodes `/etc/xdg/quickshell/dms-plugins` and does not search `XDG_CONFIG_DIRS`.
- Real Plasma-session lock test and rendered Plasma visual QA are deployment checks, not automated tests.
- `result` is a dangling Nix symlink; `.codegraph/`, `.omo/`, `ses_*` are agent artifacts — ignore for structure.
