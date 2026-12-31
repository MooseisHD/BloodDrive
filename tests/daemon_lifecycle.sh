#!/bin/sh
# Real resident-daemon acceptance for acceptance item 29.
# Builds a temporary binary from this workspace unless BLOODDRIVE_TEST_BINARY
# explicitly names a freshly built executable. All state is isolated.
set -eu
if [ -n "${BLOODDRIVE_ACCEPTANCE_LOG:-}" ]; then
    exec 2>>"$BLOODDRIVE_ACCEPTANCE_LOG"
    set -x
fi

repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
cd "$repo"
root=$(mktemp -d "${TMPDIR:-/tmp}/blooddrive-daemon-acceptance.XXXXXX")
bin=${BLOODDRIVE_TEST_BINARY:-}
if [ -z "$bin" ] && [ -x "$repo/blooddrive" ]; then
    bin="$repo/blooddrive"
fi

cleanup() {
    if [ -n "$bin" ] && [ -x "$bin" ]; then
        "$bin" daemon stop >/dev/null 2>&1 || true
    fi
    rm -rf "$root"
}
trap cleanup EXIT HUP INT TERM

if [ -z "$bin" ]; then
    bin="$root/blooddrive"
    blood_bin=${BLOOD:-blood}
    "$blood_bin" build blooddrive.main --release -o "$bin"
fi

mkdir -p "$root/home" "$root/data" "$root/config" "$root/runtime"
chmod 700 "$root/runtime"
export HOME="$root/home"
export XDG_DATA_HOME="$root/data"
export XDG_CONFIG_HOME="$root/config"
export XDG_RUNTIME_DIR="$root/runtime"

start_output=$("$bin" daemon start)
printf '%s\n' "$start_output" | grep -q 'daemon started'
status_output=$("$bin" daemon status)
printf '%s\n' "$status_output" | grep -q 'daemon: running (pid '
logs_output=$("$bin" daemon logs 20)
printf '%s\n' "$logs_output" | grep -q 'daemon started'
stop_output=$("$bin" daemon stop)
printf '%s\n' "$stop_output" | grep -q 'daemon stopped'
"$bin" daemon status | grep -q 'daemon: not running'
printf '%s\n' 'PASS daemon start/status/logs/stop'

# An explicit stop remains latched until the local operator resumes.
printf 'resume' > "$XDG_DATA_HOME/blooddrive/run/control"
"$bin" daemon start >/dev/null
marker="$XDG_DATA_HOME/blooddrive/run/daemon.json"
first_pid=$(sed -n 's/.*"pid":\([0-9][0-9]*\).*/\1/p' "$marker")
test -n "$first_pid"
kill -9 "$first_pid"
sleep 1
"$bin" daemon start >/dev/null
second_status=$("$bin" daemon status)
printf '%s\n' "$second_status" | grep -q 'daemon: running (pid '
second_pid=$(sed -n 's/.*"pid":\([0-9][0-9]*\).*/\1/p' "$marker")
test -n "$second_pid"
test "$first_pid" != "$second_pid"
"$bin" daemon logs 20 | grep -q 'daemon started'
"$bin" daemon stop >/dev/null
"$bin" daemon status | grep -q 'daemon: not running'
wait=0
while kill -0 "$second_pid" 2>/dev/null; do
    wait=$((wait + 1))
    if [ "$wait" -gt 100 ]; then
        printf '%s\n' "daemon pid $second_pid survived shutdown" >&2
        exit 1
    fi
    sleep 0.02
done
printf '%s\n' 'PASS daemon SIGKILL recovery/restart/cleanup'
