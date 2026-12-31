#!/bin/sh
set -eu
repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
bin=${BLOODDRIVE_TEST_BINARY:-$repo/blooddrive}
cycles=${BLOODDRIVE_RECOVERY_CYCLES:-50}
root=$(mktemp -d "${TMPDIR:-/tmp}/blooddrive-recovery-stress.XXXXXX")
cleanup() {
    HOME="$root/home" XDG_DATA_HOME="$root/data" XDG_CONFIG_HOME="$root/config" XDG_RUNTIME_DIR="$root/runtime" "$bin" daemon stop >/dev/null 2>&1 || true
    rm -rf "$root"
}
trap cleanup EXIT HUP INT TERM
mkdir -p "$root/home" "$root/data" "$root/config" "$root/runtime"
chmod 700 "$root/runtime"
export HOME="$root/home" XDG_DATA_HOME="$root/data" XDG_CONFIG_HOME="$root/config" XDG_RUNTIME_DIR="$root/runtime"
marker="$XDG_DATA_HOME/blooddrive/run/daemon.json"
i=1
while [ "$i" -le "$cycles" ]; do
    "$bin" daemon start >/dev/null
    old_pid=$(sed -n 's/.*"pid":\([0-9][0-9]*\).*/\1/p' "$marker")
    test -n "$old_pid"
    kill -9 "$old_pid"
    wait=0
    while kill -0 "$old_pid" 2>/dev/null; do
        wait=$((wait + 1))
        if [ "$wait" -gt 100 ]; then
            printf 'cycle %s: old pid %s did not disappear\n' "$i" "$old_pid" >&2
            exit 1
        fi
        sleep 0.02
    done
    "$bin" daemon start >/dev/null
    new_pid=$(sed -n 's/.*"pid":\([0-9][0-9]*\).*/\1/p' "$marker")
    test -n "$new_pid"
    test "$old_pid" != "$new_pid"
    "$bin" daemon status | grep -q "daemon: running (pid $new_pid)"
    "$bin" daemon stop >/dev/null
    "$bin" daemon status | grep -q 'daemon: not running'
    printf 'resume' > "$XDG_DATA_HOME/blooddrive/run/control"
    test ! -e "$marker"
    wait=0
    while kill -0 "$new_pid" 2>/dev/null; do
        wait=$((wait + 1))
        if [ "$wait" -gt 100 ]; then
            printf 'cycle %s: pid %s survived\n' "$i" "$new_pid" >&2
            exit 1
        fi
        sleep 0.02
    done
    i=$((i + 1))
done
printf 'PASS %s/%s SIGKILL daemon recovery cycles; no stale marker or surviving worker\n' "$cycles" "$cycles"
