#!/bin/sh
# Installation must be on-demand by default, including reinstall/upgrade passes.
set -eu
repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
root=$(mktemp -d "${TMPDIR:-/tmp}/blooddrive-install-on-demand.XXXXXX")
trap 'rm -rf "$root"' EXIT HUP INT TERM
mkdir -p "$root/home" "$root/config" "$root/data" "$root/bin"
cat >"$root/bin/systemctl" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >>"$SYSTEMCTL_LOG"
case "$*" in
  *is-active*|*is-enabled*) exit 3 ;;
  *) exit 0 ;;
esac
EOF
chmod +x "$root/bin/systemctl"
export HOME="$root/home"
export XDG_CONFIG_HOME="$root/config"
export XDG_DATA_HOME="$root/data"
export PREFIX="$root/prefix"
export SYSTEMCTL_LOG="$root/systemctl.log"
export PATH="$root/bin:$PATH"
: >"$SYSTEMCTL_LOG"
cd "$repo"
./install.sh install >/dev/null 2>&1
./install.sh install >/dev/null 2>&1
[ "$(grep -c -- '--user disable --now blooddrive.service' "$SYSTEMCTL_LOG" || true)" -eq 2 ]
[ "$(grep -c -- '--user enable --now blooddrive.service' "$SYSTEMCTL_LOG" || true)" -eq 0 ]
./install.sh install --enable-service >/dev/null 2>&1
[ "$(grep -c -- '--user enable --now blooddrive.service' "$SYSTEMCTL_LOG" || true)" -eq 1 ]
# No other unit is enabled, started, restarted, or stopped by these installs.
if grep -v -e 'blooddrive.service' -e 'daemon-reload' "$SYSTEMCTL_LOG" | grep -q .; then
  echo 'unexpected unrelated systemctl operation' >&2
  exit 1
fi
printf '%s\n' 'PASS fresh/reinstall default on-demand; explicit --enable-service opt-in'
