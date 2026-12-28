#!/bin/sh
set -eu

daemon=$1
fake_services=$2
work=$(mktemp -d "${TMPDIR:-/tmp}/smartlocker-config.XXXXXX")
bus_pid=""
session_pid=""
system_pid=""
fake_pid=""
daemon_pid=""
cleanup() {
    for pid in "$daemon_pid" "$fake_pid" "$bus_pid" "$session_pid" "$system_pid"; do
        if [ -n "$pid" ]; then
            kill "$pid" 2>/dev/null || true
            wait "$pid" 2>/dev/null || true
        fi
    done
    rm -rf "$work"
}
trap cleanup EXIT HUP INT TERM

start_bus() {
    name=$1
    address=""
    cat > "$work/$name.conf" <<CONF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth><allow_anonymous/>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>
CONF
    : > "$work/$name.addr"
    dbus-daemon --config-file="$work/$name.conf" --nofork --print-address >"$work/$name.addr" 2>"$work/$name.err" &
    bus_pid=$!
    attempt=0
    while [ "$attempt" -lt 100 ]; do
        IFS= read -r address < "$work/$name.addr" || true
        [ -n "${address:-}" ] && return
        if ! kill -0 "$bus_pid" 2>/dev/null; then cat "$work/$name.err" >&2; exit 1; fi
        attempt=$((attempt + 1))
        sleep 0.05
    done
    echo "private $name bus did not publish an address" >&2
    exit 1
}

mkdir -p "$work/home" "$work/system" "$work/user" "$work/config"
: > "$work/locks"
start_bus session
session_address=$address
session_pid=$bus_pid
start_bus system
system_address=$address
system_pid=$bus_pid
bus_pid=""

DBUS_SYSTEM_BUS_ADDRESS="$system_address" "$fake_services" "$work" >"$work/fakes.log" 2>&1 &
fake_pid=$!
attempt=0
while [ "$attempt" -lt 100 ]; do
    names=$(timeout 1 busctl --address="$system_address" call org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus ListNames 2>/dev/null || true)
    case "$names" in *org.freedesktop.login1*org.bluez*|*org.bluez*org.freedesktop.login1*) break ;; esac
    kill -0 "$fake_pid" 2>/dev/null || { cat "$work/fakes.log" >&2; exit 1; }
    attempt=$((attempt + 1)); sleep 0.05
done
[ "$attempt" -lt 100 ] || { echo "fake system services did not start" >&2; exit 1; }

export DBUS_SESSION_BUS_ADDRESS="$session_address"
export DBUS_SYSTEM_BUS_ADDRESS="$system_address"
export HOME="$work/home"
export XDG_CONFIG_HOME="$work/config"
export XDG_DATA_HOME="$work/data"
export XDG_STATE_HOME="$work/state"
export SMARTLOCKER_LOCK_RECORD="$work/locks"

system_config="$work/system/config.json"
user_config="$work/user/config.json"
marker="$work/marker"
printf 'generation-1\n' > "$marker"
cat > "$system_config" <<'JSON'
{
  "strict": false,
  "awaySeconds": 42,
  "snoozeSeconds": 25,
  "resumeGraceSeconds": 15,
  "policy": {
    "mode": "advanced",
    "groups": {"wearables": ["AA:BB:CC:DD:EE:FF"]},
    "expression": {"or": [{"group": "wearables"}, {"device": "AA:BB:CC:DD:EE:FF"}]}
  },
  "notifications": {"enabled": true, "leadSeconds": 5, "snoozeAction": true},
  "startup": {"mode": "immediate"},
  "adapter": "hci0",
  "logLevel": "debug",
  "devices": ["AA:BB:CC:DD:EE:FF"],
  "deviceSettings": {
    "AA:BB:CC:DD:EE:FF": {
      "rssiThreshold": -55,
      "rssiHysteresis": 7,
      "rssiSamples": 4
    }
  }
}
JSON
cat > "$user_config" <<'JSON'
{"awaySeconds": 40}
JSON
cat > "$work/record-lock" <<'LOCK'
#!/bin/sh
printf 'lock %s\n' "$*" >> "$SMARTLOCKER_LOCK_RECORD"
LOCK
chmod +x "$work/record-lock"

call() {
    busctl --address="$session_address" --json=short call org.kde.SmartLocker1 /SmartLocker org.kde.SmartLocker1 "$@"
}
call_value() {
    call "$@" | python3 -c 'import json,sys
d=json.load(sys.stdin)
v=d.get("data")
if isinstance(v,list) and len(v)==1: v=v[0]
print("true" if v is True else ("false" if v is False else v))'
}
expect_value() {
    method=$1
    label=$2
    expected=$3
    actual=$(call_value "$method")
    [ "$actual" = "$expected" ] || { echo "$label expected '$expected', got '$actual'" >&2; exit 1; }
}

expect_device_value() {
    method=$1
    label=$2
    expected=$3
    actual=$(call_value "$method" s AA:BB:CC:DD:EE:FF)
    [ "$actual" = "$expected" ] || { echo "$label expected '$expected', got '$actual'" >&2; exit 1; }
}

daemon_alive() {
    kill -0 "$daemon_pid" 2>/dev/null || return 1
    [ -r "/proc/$daemon_pid/stat" ] || return 0
    [ "$(cut -d' ' -f3 < "/proc/$daemon_pid/stat" 2>/dev/null)" != Z ]
}

start_daemon() {
    "$daemon" --system-config "$system_config" --user-config "$user_config" --nixos-marker "$marker" \
        --lock-command "$work/record-lock" >"$work/daemon.log" 2>&1 &
    daemon_pid=$!
    deadline=$(( $(date +%s) + 30 ))
    while [ "$(date +%s)" -lt "$deadline" ]; do
        busctl --address="$session_address" list 2>/dev/null | grep -q org.kde.SmartLocker1 && return
        if ! daemon_alive; then
            wait "$daemon_pid" 2>/dev/null || true
            cat "$work/daemon.log" >&2
            echo "daemon exited before registering on isolated session bus" >&2
            exit 1
        fi
        sleep 0.05
    done
    cat "$work/daemon.log" >&2
    echo "daemon did not register on isolated session bus within 30s" >&2
    exit 1
}
stop_daemon() {
    kill "$daemon_pid" 2>/dev/null || true
    wait "$daemon_pid" 2>/dev/null || true
    daemon_pid=""
}

set_session() {
    busctl --address="$system_address" call org.freedesktop.login1 /org/kde/SmartLockerTest org.kde.SmartLockerTest SetSessionState sb "$1" "$2" >/dev/null
}

set_session active true
start_daemon

expect_value AwaySeconds "away override" 40
expect_value SnoozeSeconds "snooze seconds" 25
expect_value ResumeGraceSeconds "resume grace" 15
expect_value MinimumPresent "minimum present" 1
expect_value StartupMode "startup mode" immediate
expect_value Adapter "adapter" hci0
expect_value LogLevel "log level" debug
expect_value StrictMode "strict mode" false
expect_value PrelockNotificationsEnabled "prelock notifications" true
expect_value PrelockLeadSeconds "prelock lead" 5
expect_value PrelockSnoozeAction "prelock snooze action" true

policy=$(call_value PolicyJson)
case "$policy" in *'"mode":"advanced"'*) ;; *) echo "missing advanced policy: $policy" >&2; exit 1 ;; esac
case "$policy" in *'"wearables"'*) ;; *) echo "missing policy group: $policy" >&2; exit 1 ;; esac
settings=$(call DeviceSettings)
for expected in '"hysteresis":{"type":"i","data":7}' '"samples":{"type":"i","data":4}' '"rssiThreshold":{"type":"i","data":-55}'; do
    case "$settings" in *"$expected"*) ;; *) echo "declarative device setting missing ($expected): $settings" >&2; exit 1 ;; esac
done
available=$(call_value AvailableDevicesJson)
case "$available" in *'AA:BB:CC:DD:EE:FF'*'"watched":true'*) ;; *) echo "available devices missing watched phone: $available" >&2; exit 1 ;; esac

[ "$(call_value SetAwaySeconds i 21)" = "true" ] || { echo "SetAwaySeconds failed" >&2; exit 1; }
expect_value AwaySeconds "updated away" 21
[ "$(call_value SetDeviceRssiHysteresis si AA:BB:CC:DD:EE:FF 9)" = "true" ] || { echo "SetDeviceRssiHysteresis failed" >&2; exit 1; }
[ "$(call_value SetDeviceRssiSamples si AA:BB:CC:DD:EE:FF 5)" = "true" ] || { echo "SetDeviceRssiSamples failed" >&2; exit 1; }
[ "$(call_value SetDeviceRssiThreshold si AA:BB:CC:DD:EE:FF -- -45)" = "true" ] || { echo "SetDeviceRssiThreshold failed" >&2; exit 1; }

# Invalid advanced policy is rejected, retains the last valid policy, and reports an error.
[ "$(call_value SetPolicyJson s '{"mode":"advanced","expression":{"or":[]}}')" = "false" ] || { echo "invalid policy was accepted" >&2; exit 1; }
policy=$(call_value PolicyJson)
case "$policy" in *'"mode":"advanced"'*) ;; *) echo "last valid policy was not retained: $policy" >&2; exit 1 ;; esac
last_error=$(call_value LastError)
[ -n "$last_error" ] || { echo "LastError was empty after rejected policy" >&2; exit 1; }

[ "$(call_value SetPolicyJson s '{"mode":"simple","minimumPresent":1}')" = "true" ] || { echo "simple policy failed" >&2; exit 1; }
[ "$(call_value AddDevice s 11:22:33:44:55:66)" = "true" ] || { echo "AddDevice failed" >&2; exit 1; }
devices=$(call Devices)
case "$devices" in *'11:22:33:44:55:66'*) ;; *) echo "user device missing: $devices" >&2; exit 1 ;; esac

# External user-layer edit + ReloadConfig.
python3 - "$user_config" <<'PY'
import json, sys
p = sys.argv[1]
data = json.load(open(p))
data["awaySeconds"] = 33
json.dump(data, open(p, "w"))
PY
[ "$(call_value ReloadConfig)" = "true" ] || { echo "ReloadConfig failed" >&2; exit 1; }
expect_value AwaySeconds "reloaded away" 33

stop_daemon
set_session active true
start_daemon
expect_value AwaySeconds "persisted away" 33
expect_device_value DeviceRssiHysteresis "persisted hysteresis" 9
expect_device_value DeviceRssiSamples "persisted samples" 5
expect_device_value DeviceRssiThreshold "persisted threshold" -45
devices=$(call Devices)
case "$devices" in *'11:22:33:44:55:66'*) ;; *) echo "persisted user device missing: $devices" >&2; exit 1 ;; esac

# A changed NixOS marker clears runtime overrides but keeps declarative config.
printf 'generation-2\n' > "$marker"
stop_daemon
set_session active true
start_daemon
expect_device_value DeviceRssiHysteresis "reset hysteresis" 7
expect_device_value DeviceRssiSamples "reset samples" 4
expect_device_value DeviceRssiThreshold "reset threshold" -55
expect_value AwaySeconds "declarative user away retained" 33

# Strict system configuration wins and rejects user overrides.
cat > "$system_config" <<'JSON'
{
  "strict": true,
  "awaySeconds": 55,
  "devices": ["AA:BB:CC:DD:EE:FF"]
}
JSON
printf 'generation-3\n' > "$marker"
stop_daemon
set_session active true
start_daemon
expect_value AwaySeconds "strict away" 55
expect_value StrictMode "strict flag" true
[ "$(call_value SetAwaySeconds i 10)" = "false" ] || { echo "strict mode accepted user override" >&2; exit 1; }
expect_value AwaySeconds "strict away unchanged" 55

[ "$(wc -l < "$work/locks")" -eq 0 ] || { echo "lock recorder was unexpectedly invoked" >&2; exit 1; }
echo "config layering, policy validation, adapter/API settings, persistence, marker reset, and strict mode verified"
