#!/bin/sh
# Installation must be on-demand by default, including reinstall/upgrade passes.
set -eu
repo=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
root=$(mktemp -d "${TMPDIR:-/tmp}/blooddrive-install-on-demand.XXXXXX")
trap 'rm -rf "$root"' EXIT HUP INT TERM

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_failure() {
  if "$@" >/dev/null 2>&1; then
    fail "command unexpectedly succeeded: $*"
  fi
}

assert_no_download_temps() {
  if find "$1" -name '.blooddrive-download.*' -print | grep -q .; then
    fail "partial download directory remains in $1"
  fi
}

make_fixture_binary() {
  cat >"$1" <<EOF
#!/bin/sh
printf '%s\\n' '$2'
EOF
  chmod +x "$1"
}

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
  fail 'unexpected unrelated systemctl operation'
fi
printf '%s\n' 'PASS fresh/reinstall default on-demand; explicit --enable-service opt-in'

# Build archives from a tiny fixture executable. No Blood release build is needed.
fixture=$root/fixture
dist=$root/dist
download_bin=$root/download-bin
mkdir -p "$fixture" "$dist" "$download_bin"
for file in install.sh package.blood blooddrive.service blooddrive.desktop blooddrive.svg \
  LICENSE-APACHE LICENSE-MIT NOTICE README.md; do
  if [ -f "$repo/$file" ]; then
    cp "$repo/$file" "$fixture/$file"
  fi
done
chmod +x "$fixture/install.sh"
make_fixture_binary "$fixture/blooddrive" fixture-one
cp "$fixture/blooddrive" "$root/fixture-one"
export BLOODDRIVE_BIN_DIR="$download_bin"
"$fixture/install.sh" install --no-systemd >/dev/null 2>&1
cp "$download_bin/blooddrive" "$root/installed-one"

"$fixture/install.sh" dist "$dist" >/dev/null
"$fixture/install.sh" checksums "$dist" >/dev/null
base=blooddrive-0.1.0
for archive in \
  "$dist/$base-source.tar.gz" "$dist/$base-source.zip" \
  "$dist/$base-binary.tar.gz" "$dist/$base-binary.zip"; do
  [ -f "$archive" ] || fail "missing distribution archive: $archive"
  "$fixture/install.sh" verify "$archive" >/dev/null
done
(cd "$dist" && sha256sum -c SHA256SUMS >/dev/null)

# Round-trip both formats and ensure source archives never smuggle in a binary.
mkdir -p "$root/roundtrip/tar-source" "$root/roundtrip/zip-source" \
  "$root/roundtrip/tar-binary" "$root/roundtrip/zip-binary"
tar -xzf "$dist/$base-source.tar.gz" -C "$root/roundtrip/tar-source"
unzip -qq "$dist/$base-source.zip" -d "$root/roundtrip/zip-source"
tar -xzf "$dist/$base-binary.tar.gz" -C "$root/roundtrip/tar-binary"
unzip -qq "$dist/$base-binary.zip" -d "$root/roundtrip/zip-binary"
tar_source=$root/roundtrip/tar-source/$base
zip_source=$root/roundtrip/zip-source/$base
tar_binary=$root/roundtrip/tar-binary/$base
zip_binary=$root/roundtrip/zip-binary/$base
[ -f "$tar_source/install.sh" ] || fail 'source tar.gz is missing install.sh'
[ -f "$zip_source/package.blood" ] || fail 'source zip is missing package.blood'
[ ! -e "$tar_source/blooddrive" ] || fail 'source tar.gz contains the release binary'
[ ! -e "$zip_source/blooddrive" ] || fail 'source zip contains the release binary'
cmp "$root/fixture-one" "$tar_binary/blooddrive"
cmp "$root/fixture-one" "$zip_binary/blooddrive"
diff -r "$tar_source" "$zip_source" >/dev/null
diff -r "$tar_binary" "$zip_binary" >/dev/null
printf '%s\n' 'PASS tar.gz/zip source and binary round-trip; SHA256SUMS match'

# Replace the fixture and regenerate every archive and the basename manifest.
make_fixture_binary "$fixture/blooddrive" fixture-two
cp "$fixture/blooddrive" "$root/fixture-two"
"$fixture/install.sh" dist "$dist" >/dev/null
"$fixture/install.sh" checksums \
  "$dist/$base-source.tar.gz" "$dist/$base-source.zip" \
  "$dist/$base-binary.tar.gz" "$dist/$base-binary.zip" >/dev/null
printf '%064d  %s\n' 0 "$base-binary.tar.gz" >"$root/bad-SHA256SUMS"
expect_failure "$fixture/install.sh" verify \
  "$dist/$base-binary.tar.gz" "$root/bad-SHA256SUMS"
expect_failure "$fixture/install.sh" download \
  "$dist/$base-binary.tar.gz" "$root/bad-SHA256SUMS"
cmp "$root/installed-one" "$download_bin/blooddrive" ||
  fail 'checksum mismatch changed the previous executable'
assert_no_download_temps "$download_bin"

# A missing source and a curl that leaves a partial file must both be atomic no-ops.
expect_failure "$fixture/install.sh" download \
  "$root/missing.tar.gz" "$dist/SHA256SUMS"
cmp "$root/installed-one" "$download_bin/blooddrive" ||
  fail 'missing download changed the previous executable'
assert_no_download_temps "$download_bin"
cat >"$root/bin/curl" <<'EOF'
#!/bin/sh
destination=
while [ "$#" -gt 0 ]; do
  if [ "$1" = '-o' ]; then
    destination=$2
    shift 2
  else
    shift
  fi
done
printf 'partial archive' >"$destination"
exit 22
EOF
chmod +x "$root/bin/curl"
expect_failure "$fixture/install.sh" download \
  "file://$dist/$base-binary.tar.gz" "$dist/SHA256SUMS"
rm "$root/bin/curl"
cmp "$root/installed-one" "$download_bin/blooddrive" ||
  fail 'partial failed download changed the previous executable'
assert_no_download_temps "$download_bin"

# A valid source archive has no executable and must not replace the installed one.
expect_failure "$fixture/install.sh" download \
  "$dist/$base-source.tar.gz" "$dist/SHA256SUMS"
cmp "$root/installed-one" "$download_bin/blooddrive" ||
  fail 'archive without an executable changed the previous executable'
assert_no_download_temps "$download_bin"

mkdir "$root/empty-bin"
expect_failure env BLOODDRIVE_BIN_DIR="$root/empty-bin" \
  "$fixture/install.sh" download "$dist/$base-binary.tar.gz" "$root/bad-SHA256SUMS"
[ ! -e "$root/empty-bin/blooddrive" ] || fail 'mismatch created a new partial executable'
assert_no_download_temps "$root/empty-bin"

# Verified binary archives replace the executable atomically in either format.
"$fixture/install.sh" download "$dist/$base-binary.tar.gz" >/dev/null
cmp "$root/fixture-two" "$download_bin/blooddrive"
"$fixture/install.sh" download "file://$dist/$base-binary.zip" >/dev/null
cmp "$root/fixture-two" "$download_bin/blooddrive"
assert_no_download_temps "$download_bin"
printf '%s\n' 'PASS checksum mismatch/failed download/atomic replacement preservation'

# Uninstall removes only installed files, never configuration, data, source, or dist.
mkdir -p "$XDG_CONFIG_HOME/blooddrive" "$XDG_DATA_HOME/blooddrive/models"
printf 'version = 2\n' >"$XDG_CONFIG_HOME/blooddrive/blooddrive.toml"
printf 'preserved model\n' >"$XDG_DATA_HOME/blooddrive/models/fixture-model"
cp "$XDG_CONFIG_HOME/blooddrive/blooddrive.toml" "$root/config-before"
cp "$XDG_DATA_HOME/blooddrive/models/fixture-model" "$root/model-before"
cp "$dist/SHA256SUMS" "$root/manifest-before"
cp "$dist/$base-binary.tar.gz" "$root/archive-before"
"$fixture/install.sh" uninstall --no-systemd >/dev/null 2>&1
[ ! -e "$download_bin/blooddrive" ] || fail 'uninstall left the installed executable'
cmp "$root/config-before" "$XDG_CONFIG_HOME/blooddrive/blooddrive.toml"
cmp "$root/model-before" "$XDG_DATA_HOME/blooddrive/models/fixture-model"
cmp "$root/manifest-before" "$dist/SHA256SUMS"
cmp "$root/archive-before" "$dist/$base-binary.tar.gz"
[ -x "$fixture/blooddrive" ] || fail 'uninstall removed the source fixture binary'
assert_no_download_temps "$download_bin"
printf '%s\n' 'PASS uninstall preserves config, data, source, archives, and checksums'
