#!/usr/bin/env bash
# Install or remove the BloodDrive user binary and systemd user service.
# The source tree remains the build/check workspace; no system paths are used.

set -Eeuo pipefail
umask 077

PROGRAM=${0##*/}
SOURCE_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
SOURCE_BINARY=$SOURCE_DIR/blooddrive
SOURCE_SERVICE=$SOURCE_DIR/blooddrive.service
SOURCE_DESKTOP=$SOURCE_DIR/blooddrive.desktop
SOURCE_ICON=$SOURCE_DIR/blooddrive.svg

usage() {
    cat <<EOF
Usage:
  $PROGRAM install [--build] [--no-systemd] [--enable-service]
  $PROGRAM uninstall [--no-systemd]
  $PROGRAM build
  $PROGRAM check
  $PROGRAM dist [OUTPUT_DIR]
  $PROGRAM checksums [OUTPUT_DIR|ARCHIVE ...]
  $PROGRAM verify ARCHIVE [SHA256SUMS]
  $PROGRAM download URL [SHA256SUMS]
  $PROGRAM --help

Actions:
  install     Install the existing release binary and user service (default).
  uninstall   Stop/disable the service and remove only installed files.
  build       Run compiler checks, uncached tests, lint, and a release build.
  check       Run compiler checks, uncached tests, and lint in the source tree.
  dist        Create versioned source and binary .tar.gz and .zip archives.
  checksums   Generate SHA256SUMS for archives in OUTPUT_DIR or for ARCHIVE(s).
  verify      Verify ARCHIVE against SHA256SUMS beside it or at the given path.
  download    Download and verify an archive, then atomically install blooddrive.

Distribution details:
  dist uses the existing executable release binary; it never runs a build.
  BLOODDRIVE_DIST_DIR sets the default output directory (default: ./dist).
  checksums writes OUTPUT_DIR/SHA256SUMS using archive basenames. With archive
  arguments, it writes SHA256SUMS beside those archives (which must share a directory).
  verify and download accept an optional local manifest path or manifest URL.
  download accepts local archive paths, file:// URLs, HTTP(S) URLs, and zip/tar.gz.
  It installs only the executable, replacing it atomically after verification.
  A mismatch, invalid archive, or failed download preserves the previous executable
  and removes all partial download and extraction files.

Options:
  --build         Build a release binary before installing it.
  --no-systemd    Install files without contacting systemctl --user.
  --enable-service Explicitly enable and start the optional resident service.
                   Without this flag installation leaves BloodDrive disabled and on-demand.

Paths can be overridden with PREFIX, BLOODDRIVE_BIN_DIR,
BLOODDRIVE_SERVICE_DIR, BLOODDRIVE_DESKTOP_DIR, and BLOODDRIVE_ICON_DIR.
XDG_CONFIG_HOME and XDG_DATA_HOME are honored. Configuration, credentials,
data, voice models, and backups are preserved. Uninstall also preserves archives
and SHA256SUMS in the source and distribution directories.
EOF
}

log() {
    printf '%s: %s\n' "$PROGRAM" "$*"
}

warn() {
    printf '%s: warning: %s\n' "$PROGRAM" "$*" >&2
}

die() {
    printf '%s: error: %s\n' "$PROGRAM" "$*" >&2
    exit 1
}

have() {
    command -v "$1" >/dev/null 2>&1
}

require_home() {
    [[ -n ${HOME:-} && $HOME == /* && $HOME != / ]] ||
        die "HOME must be set to a non-root absolute directory"
}

require_blood() {
    have blood || die "the Blood toolchain is missing; install a version compatible with package.blood"
}

check_build_dependencies() {
    require_blood
    have pkg-config || die "pkg-config is required for the native C shims"
    if ! have cc && ! have gcc && ! have clang; then
        die "a C11 compiler (cc, gcc, or clang) is required"
    fi

    local module
    local -a missing=()
    for module in x11 xrandr xtst xext wayland-client dbus-1 libdrm; do
        if ! pkg-config --exists "$module"; then
            missing+=("$module")
        fi
    done
    if ((${#missing[@]})); then
        die "missing native development packages for: ${missing[*]} (Debian/Ubuntu: libx11-dev libxrandr-dev libxtst-dev libxext-dev libwayland-dev libdbus-1-dev libdrm-dev)"
    fi
}

check_project() {
    require_blood
    (
        cd "$SOURCE_DIR"
        blood check --all-errors
        BLOOD_NO_VERDICT_CACHE=1 blood test
        blood lint
    )
}

build_release() {
    check_build_dependencies
    (
        cd "$SOURCE_DIR"
        blood check --all-errors
        BLOOD_NO_VERDICT_CACHE=1 blood test
        blood lint
        blood build blooddrive.main --release -o "$SOURCE_BINARY"
    )
}

report_optional_dependencies() {
    local tool
    for tool in gst-launch-1.0 xdg-desktop-portal-gnome pipewire; do
        if ! have "$tool"; then
            warn "optional GNOME runtime tool not found: $tool"
        fi
    done
    if ! have python3; then
        warn "offline voice requires python3 and python3-venv; see README.md"
    elif [[ ! -x $DATA_HOME/blooddrive/voice-venv/bin/python ]]; then
        warn "offline voice virtual environment is missing; see README.md"
    fi
    if [[ ! -f $SOURCE_DIR/requirements-voice.txt ]]; then
        warn "voice requirements are missing: $SOURCE_DIR/requirements-voice.txt"
    fi
    if [[ ! -x $DATA_HOME/blooddrive/voice-venv/bin/piper ]]; then
        warn "offline voice is not installed; see README.md (requirements-voice.txt and local models)"
    fi
    local model
    local -a missing_models=()
    for model in en_US-lessac-medium.onnx en_US-lessac-medium.onnx.json; do
        if [[ ! -f $DATA_HOME/blooddrive/models/$model ]]; then
            missing_models+=("$model")
        fi
    done
    if ((${#missing_models[@]})); then
        warn "missing offline Piper model file(s): ${missing_models[*]}"
    fi
}

backup_config() {
    [[ -d $CONFIG_DIR ]] || return 0

    have cp || die "cp is required to back up the configuration"
    local backup_root=$CONFIG_HOME/backups/blooddrive
    local stamp backup
    stamp=$(date -u +%Y%m%dT%H%M%SZ)
    backup=$backup_root/$stamp-$$
    mkdir -p -- "$backup_root"
    mkdir -m 700 -- "$backup"
    cp -a -- "$CONFIG_DIR/." "$backup/"
    chmod -R go-rwx -- "$backup"
    log "configuration backup: $backup"
}

install_files() {
    [[ -f $SOURCE_BINARY && -x $SOURCE_BINARY ]] ||
        die "release binary is missing or not executable: $SOURCE_BINARY (run $PROGRAM build or $PROGRAM install --build)"
    [[ -f $SOURCE_SERVICE ]] || die "service template is missing: $SOURCE_SERVICE"
    [[ -f $SOURCE_DESKTOP ]] || die "desktop entry is missing: $SOURCE_DESKTOP"
    [[ -f $SOURCE_ICON ]] || die "application icon is missing: $SOURCE_ICON"
    [[ $INSTALLED_BINARY == /* ]] || die "BLOODDRIVE_BIN_DIR/PREFIX must be absolute"
    [[ $INSTALLED_SERVICE == /* ]] || die "BLOODDRIVE_SERVICE_DIR must be absolute"
    [[ $INSTALLED_DESKTOP == /* ]] || die "BLOODDRIVE_DESKTOP_DIR must be absolute"
    [[ $INSTALLED_ICON == /* ]] || die "BLOODDRIVE_ICON_DIR must be absolute"

    [[ $INSTALLED_BINARY != "$SOURCE_BINARY" ]] || die "refusing to overwrite the source binary"
    [[ $INSTALLED_SERVICE != "$SOURCE_SERVICE" ]] || die "refusing to overwrite the source service template"
    [[ $INSTALLED_DESKTOP != "$SOURCE_DESKTOP" ]] || die "refusing to overwrite the source desktop entry"
    [[ $INSTALLED_ICON != "$SOURCE_ICON" ]] || die "refusing to overwrite the source icon"

    mkdir -p -- "$BIN_DIR" "$SERVICE_DIR" "$DESKTOP_DIR" "$ICON_DIR"
    local tmp_binary='' tmp_service='' tmp_desktop='' tmp_icon='' unit desktop_entry exec_line
    tmp_binary=$(mktemp "$BIN_DIR/.blooddrive.XXXXXX")
    # Remove partial temporaries if a copy or generation step fails.
    trap 'rm -f -- "$tmp_binary" "$tmp_service" "$tmp_desktop" "$tmp_icon"' EXIT
    tmp_service=$(mktemp "$SERVICE_DIR/.blooddrive.service.XXXXXX")
    tmp_desktop=$(mktemp "$DESKTOP_DIR/.blooddrive.desktop.XXXXXX")
    tmp_icon=$(mktemp "$ICON_DIR/.blooddrive.svg.XXXXXX")

    cp -- "$SOURCE_BINARY" "$tmp_binary"
    chmod 0755 -- "$tmp_binary"

    # The shipped unit uses the default user path. Replace only the executable
    # path when a caller selects a non-default PREFIX/BLOODDRIVE_BIN_DIR.
    unit=$(<"$SOURCE_SERVICE")
    unit=${unit//'%h/.local/bin/blooddrive'/"$INSTALLED_BINARY"}
    unit=${unit//'%h/.local/share/blooddrive/voice-venv/bin'/"$DATA_HOME/blooddrive/voice-venv/bin"}
    if [[ $INSTALLED_BINARY == *[[:space:]]* ]]; then
        unit=${unit//"ExecStart=$INSTALLED_BINARY daemon run"/"ExecStart=\"$INSTALLED_BINARY\" daemon run"}
    fi
    printf '%s\n' "$unit" >"$tmp_service"
    chmod 0644 -- "$tmp_service"

    # Launch the floating controller, not a bare command with no subcommand.
    # Quote the executable when a custom PREFIX contains whitespace.
    desktop_entry=$(<"$SOURCE_DESKTOP")
    exec_line="Exec=$INSTALLED_BINARY hud"
    if [[ $INSTALLED_BINARY == *[[:space:]]* ]]; then
        exec_line="Exec=\"$INSTALLED_BINARY\" hud"
    fi
    desktop_entry=${desktop_entry//Exec=blooddrive hud/$exec_line}
    printf '%s\n' "$desktop_entry" >"$tmp_desktop"
    chmod 0644 -- "$tmp_desktop"
    cp -- "$SOURCE_ICON" "$tmp_icon"
    chmod 0644 -- "$tmp_icon"

    backup_config
    mv -f -- "$tmp_binary" "$INSTALLED_BINARY"
    mv -f -- "$tmp_service" "$INSTALLED_SERVICE"
    mv -f -- "$tmp_desktop" "$INSTALLED_DESKTOP"
    mv -f -- "$tmp_icon" "$INSTALLED_ICON"
    trap - EXIT

    refresh_desktop_metadata

    log "installed binary: $INSTALLED_BINARY"
    log "installed user service: $INSTALLED_SERVICE"
    log "installed desktop launcher: $INSTALLED_DESKTOP"
    log "installed application icon: $INSTALLED_ICON"
}

refresh_desktop_metadata() {
    if have update-desktop-database; then
        update-desktop-database "$DESKTOP_DIR" >/dev/null 2>&1 ||
            warn "could not refresh the desktop entry database"
    fi
    if have gtk-update-icon-cache && [[ -f $DATA_HOME/icons/hicolor/index.theme ]]; then
        gtk-update-icon-cache -q -f "$DATA_HOME/icons/hicolor" >/dev/null 2>&1 ||
            warn "could not refresh the icon cache"
    fi
}

enable_service() {
    have systemctl || {
        warn "systemctl is unavailable; run 'systemctl --user enable --now blooddrive.service' manually"
        return 0
    }
    if ! systemctl --user daemon-reload; then
        warn "the systemd user manager is unavailable; run 'systemctl --user daemon-reload' when it is available"
        return 0
    fi
    if ! systemctl --user enable --now blooddrive.service; then
        warn "could not enable and start blooddrive.service; inspect 'systemctl --user status blooddrive.service'"
        return 0
    fi
}

disable_service() {
    have systemctl || {
        warn "systemctl is unavailable; run 'systemctl --user disable --now blooddrive.service' manually"
        return 0
    }
    if ! systemctl --user disable --now blooddrive.service; then
        warn "could not disable and stop blooddrive.service; inspect 'systemctl --user status blooddrive.service'"
        return 0
    fi
    systemctl --user daemon-reload ||
        warn "could not reload the systemd user manager; run 'systemctl --user daemon-reload'"
}

uninstall_files() {
    if [[ $USE_SYSTEMD == true ]] && have systemctl; then
        if ! systemctl --user disable --now blooddrive.service; then
            warn "could not disable/stop the user service; it may still be running"
        else
            systemctl --user daemon-reload || warn "could not reload the systemd user manager"
        fi
    fi

    rm -f -- "$INSTALLED_BINARY" "$INSTALLED_SERVICE" "$INSTALLED_DESKTOP" "$INSTALLED_ICON"
    refresh_desktop_metadata
    log "removed installed binary, user service, desktop launcher, and icon"
    log "preserved configuration: $CONFIG_DIR"
    log "preserved data and voice models: $DATA_HOME/blooddrive"
}

distribution_version() {
    [[ -f $SOURCE_DIR/package.blood ]] || die "package manifest is missing: $SOURCE_DIR/package.blood"
    local line
    while IFS= read -r line || [[ -n $line ]]; do
        if [[ $line =~ ^[[:space:]]*version:[[:space:]]*\"([^\"]+)\"[[:space:]]*$ ]]; then
            printf '%s\n' "${BASH_REMATCH[1]}"
            return 0
        fi
    done <"$SOURCE_DIR/package.blood"
    die "could not read the package version from $SOURCE_DIR/package.blood"
}

create_distributions() {
    have tar || die "tar is required to create distribution archives"
    have zip || die "zip is required to create distribution archives"
    have sha256sum || die "sha256sum is required for distribution checksums"

    local output_dir=${1:-${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}}
    [[ -n $output_dir ]] || die "the distribution output directory cannot be empty"
    mkdir -p -- "$output_dir"
    output_dir=$(CDPATH='' cd -- "$output_dir" && pwd -P)

    local version archive_root relative_output=''
    version=$(distribution_version)
    [[ $version != */* && $version != '.' && $version != '..' ]] ||
        die "package version is not a safe archive name component: $version"
    archive_root=blooddrive-$version
    case $output_dir in
        "$SOURCE_DIR"/*) relative_output=${output_dir#"$SOURCE_DIR"/} ;;
    esac

    [[ -f $SOURCE_BINARY && -x $SOURCE_BINARY ]] ||
        die "release binary is missing or not executable: $SOURCE_BINARY (dist never runs a build)"

    local work stage_parent file_list path asset archive
    work=$(mktemp -d "$output_dir/.dist.XXXXXX")
    trap 'rm -rf -- "$work"' EXIT

    stage_parent=$work/source-stage
    mkdir -p -- "$stage_parent/$archive_root" || die "could not create source archive staging directory"
    if git -C "$SOURCE_DIR" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        file_list=$work/source-files
        : >"$file_list"
        while IFS= read -r -d '' path; do
            if [[ $path == blooddrive || $path == SHA256SUMS || $path == dist ||
                $path == dist/* || $path == .dist.* ]]; then
                continue
            fi
            if [[ -n $relative_output ]]; then
                case $path in
                    "$relative_output"|"$relative_output"/*) continue ;;
                esac
            fi
            printf '%s\0' "$path" >>"$file_list"
        done < <(git -C "$SOURCE_DIR" ls-files --cached --others --exclude-standard -z)
        if [[ -s $file_list ]]; then
            tar -C "$SOURCE_DIR" --null --files-from="$file_list" -cf - |
                tar -C "$stage_parent/$archive_root" -xf - ||
                die "could not stage source files for distribution archives"
        fi
    else
        local -a excludes=(
            --exclude='./.git'
            --exclude='./.blood'
            --exclude='./blooddrive'
            --exclude='./SHA256SUMS'
            --exclude='./dist'
            --exclude='./.dist.*'
            --exclude='./__pycache__'
            --exclude='*.pyc'
        )
        if [[ -n $relative_output ]]; then
            excludes+=(--exclude="./$relative_output")
        fi
        tar -C "$SOURCE_DIR" "${excludes[@]}" -cf - . |
            tar -C "$stage_parent/$archive_root" -xf - ||
            die "could not stage source files for distribution archives"
    fi

    stage_parent=$work/binary-stage
    mkdir -p -- "$stage_parent/$archive_root" || die "could not create binary archive staging directory"
    for asset in blooddrive install.sh blooddrive.service blooddrive.desktop blooddrive.svg \
        LICENSE-APACHE LICENSE-MIT NOTICE README.md; do
        if [[ -f $SOURCE_DIR/$asset ]]; then
            cp -a -- "$SOURCE_DIR/$asset" "$stage_parent/$archive_root/$asset" ||
                die "could not stage distribution asset: $asset"
        fi
    done
    [[ -x $stage_parent/$archive_root/blooddrive ]] ||
        die "could not stage the executable release binary"

    local kind
    for kind in source binary; do
        stage_parent=$work/$kind-stage
        tar -C "$work/$kind-stage" -czf "$work/$archive_root-$kind.tar.gz" "$archive_root" ||
            die "could not create $kind tar.gz distribution archive"
        (
            cd "$work/$kind-stage"
            zip -q -y -r "$work/$archive_root-$kind.zip" "$archive_root"
        ) || die "could not create $kind zip distribution archive"
    done

    for archive in "$work"/*.tar.gz "$work"/*.zip; do
        [[ -f $archive ]] || continue
        chmod 0644 -- "$archive" || die "could not set archive permissions: $archive"
        mv -f -- "$archive" "$output_dir/" || die "could not publish distribution archive: $archive"
        log "created distribution archive: $output_dir/${archive##*/}"
    done
    rm -rf -- "$work" || die "could not remove distribution staging directory"
    trap - EXIT
}

generate_checksums() {
    have sha256sum || die "sha256sum is required to generate SHA256SUMS"

    local output_dir archive archive_dir
    local -a archives=() names=()
    if (($# == 0)) || [[ -d ${1:-} ]]; then
        output_dir=${1:-${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}}
        [[ -d $output_dir ]] || die "distribution directory does not exist: $output_dir"
        output_dir=$(CDPATH='' cd -- "$output_dir" && pwd -P)
        for archive in "$output_dir"/blooddrive-*-source.tar.gz \
            "$output_dir"/blooddrive-*-source.zip \
            "$output_dir"/blooddrive-*-binary.tar.gz \
            "$output_dir"/blooddrive-*-binary.zip; do
            if [[ -f $archive ]]; then
                archives+=("$archive")
                names+=("${archive##*/}")
            fi
        done
    else
        (($#)) || die "at least one distribution archive is required"
        output_dir=$(CDPATH='' cd -- "$(dirname -- "$1")" && pwd -P)
        for archive in "$@"; do
            [[ -f $archive ]] || die "distribution archive does not exist: $archive"
            archive_dir=$(CDPATH='' cd -- "$(dirname -- "$archive")" && pwd -P)
            [[ $archive_dir == "$output_dir" ]] ||
                die "checksums accepts archives from only one directory"
            archives+=("$output_dir/${archive##*/}")
            names+=("${archive##*/}")
        done
    fi
    ((${#archives[@]})) || die "no distribution archives found in $output_dir"

    local tmp_manifest
    tmp_manifest=$(mktemp "$output_dir/.SHA256SUMS.XXXXXX")
    trap 'rm -f -- "$tmp_manifest"' EXIT
    (
        cd "$output_dir"
        sha256sum -- "${names[@]}"
    ) >"$tmp_manifest" || die "could not generate distribution checksums"
    chmod 0644 -- "$tmp_manifest" || die "could not set SHA256SUMS permissions"
    mv -f -- "$tmp_manifest" "$output_dir/SHA256SUMS" || die "could not publish SHA256SUMS"
    trap - EXIT
    log "wrote checksums for ${#archives[@]} archive(s): $output_dir/SHA256SUMS"
}

verify_archive() {
    have sha256sum || die "sha256sum is required to verify archives"
    have realpath || die "realpath is required to verify archives"
    (($# >= 1 && $# <= 2)) || die "verify requires ARCHIVE and optional SHA256SUMS"
    [[ -f $1 ]] || die "archive does not exist: $1"
    local archive archive_name manifest manifest_dir
    archive=$(realpath -e -- "$1")
    archive_name=${archive##*/}

    if (($# == 1)) || [[ -z ${2:-} ]]; then
        manifest_dir=$(dirname -- "$archive")
        if [[ -f $manifest_dir/SHA256SUMS ]]; then
            manifest=$manifest_dir/SHA256SUMS
        elif [[ -f ${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}/SHA256SUMS ]]; then
            manifest=${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}/SHA256SUMS
        else
            die "SHA256SUMS is missing beside $archive and in the distribution directory"
        fi
    else
        manifest=$2
    fi
    [[ -f $manifest ]] || die "checksum manifest does not exist: $manifest"
    manifest=$(realpath -e -- "$manifest")
    manifest_dir=$(dirname -- "$manifest")

    local actual expected='' line separator name candidate found=false matched
    actual=$(sha256sum -- "$archive")
    actual=${actual%% *}
    while IFS= read -r line || [[ -n $line ]]; do
        line=${line%$'\r'}
        [[ -z $line || $line == \#* ]] && continue
        ((${#line} >= 67)) || die "malformed SHA256SUMS line in $manifest"
        expected=${line:0:64}
        [[ $expected =~ ^[0-9a-fA-F]{64}$ ]] || die "malformed SHA256SUMS line in $manifest"
        separator=${line:64:2}
        [[ $separator == '  ' || $separator == ' *' ]] ||
            die "malformed SHA256SUMS line in $manifest"
        name=${line:66}
        matched=false
        if [[ $name == "$archive_name" || $name == "$archive" ]]; then
            matched=true
        else
            if [[ $name == /* ]]; then
                candidate=$(realpath -m -- "$name")
            else
                candidate=$(realpath -m -- "$manifest_dir/$name")
            fi
            [[ $candidate == "$archive" ]] && matched=true
            if [[ $name != /* ]]; then
                candidate=$(realpath -m -- "$PWD/$name")
                [[ $candidate == "$archive" ]] && matched=true
            fi
        fi
        if [[ $matched == true ]]; then
            found=true
            break
        fi
    done <"$manifest"
    [[ $found == true ]] || die "no checksum entry for $archive_name in $manifest"
    [[ ${expected,,} == "${actual,,}" ]] ||
        die "checksum mismatch for $archive_name; previous executable was not changed"
    log "verified $archive_name against $manifest"
}

fetch_distribution() {
    local url=$1 destination=$2
    case $url in
        http://*|https://*|file://*)
            if have curl; then
                if ! curl -fsSL -o "$destination" -- "$url"; then
                    die "download failed: $url"
                fi
            elif have wget; then
                if ! wget -q -O "$destination" -- "$url"; then
                    die "download failed: $url"
                fi
            else
                die "curl or wget is required to download $url"
            fi
            ;;
        *)
            [[ -f $url ]] || die "download source does not exist: $url"
            if ! cp -- "$url" "$destination"; then
                die "could not copy download source: $url"
            fi
            ;;
    esac
}

validate_archive_entries() {
    local entries=$1 entry
    while IFS= read -r entry || [[ -n $entry ]]; do
        [[ -z $entry ]] && continue
        case $entry in
            /*|..|../*|*/..|*/../*)
                die "archive contains an unsafe path: $entry"
                ;;
        esac
    done <"$entries"
}

download_archive() {
    (($# >= 1 && $# <= 2)) || die "download requires URL and optional SHA256SUMS"
    local archive_url=$1 archive_location archive_name archive_dir
    archive_location=${archive_url%%\?*}
    archive_location=${archive_location%%\#*}
    archive_name=${archive_location##*/}
    [[ -n $archive_name && $archive_name != '.' && $archive_name != '..' ]] ||
        die "download URL does not name an archive: $archive_url"

    mkdir -p -- "$BIN_DIR"
    local download_tmp
    download_tmp=$(mktemp -d "$BIN_DIR/.blooddrive-download.XXXXXX")
    DOWNLOAD_TMP=$download_tmp
    trap 'rm -rf -- "$DOWNLOAD_TMP"' EXIT
    local archive_tmp=$download_tmp/$archive_name
    fetch_distribution "$archive_url" "$archive_tmp"

    local manifest=''
    if (($# == 2)) && [[ -n $2 ]]; then
        if [[ -d $2 ]]; then
            manifest=$2/SHA256SUMS
        elif [[ $2 == http://* || $2 == https://* || $2 == file://* ]]; then
            manifest=$download_tmp/SHA256SUMS.remote
            fetch_distribution "$2" "$manifest"
        else
            manifest=$2
        fi
    else
        archive_dir=${archive_location%/*}
        [[ $archive_dir != "$archive_location" ]] || archive_dir=.
        if [[ $archive_location == file://* ]]; then
            archive_location=${archive_location#file://}
            archive_dir=${archive_location%/*}
            [[ $archive_dir != "$archive_location" ]] || archive_dir=.
        fi
        if [[ -f $archive_dir/SHA256SUMS ]]; then
            manifest=$archive_dir/SHA256SUMS
        elif [[ -f ${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}/SHA256SUMS ]]; then
            manifest=${BLOODDRIVE_DIST_DIR:-$SOURCE_DIR/dist}/SHA256SUMS
        else
            archive_location=${archive_url%%\?*}
            archive_location=${archive_location%%\#*}
            if [[ $archive_location == */* ]]; then
                manifest=$download_tmp/SHA256SUMS.remote
                fetch_distribution "${archive_location%/*}/SHA256SUMS" "$manifest"
            else
                manifest=$download_tmp/SHA256SUMS.remote
                fetch_distribution ./SHA256SUMS "$manifest"
            fi
        fi
    fi
    verify_archive "$archive_tmp" "$manifest"

    local extract_dir=$download_tmp/extract entries=$download_tmp/entries
    mkdir -p -- "$extract_dir" || die "could not create download extraction directory"
    case $archive_name in
        *.tar.gz|*.tgz)
            have tar || die "tar is required to extract $archive_name"
            tar -tzf "$archive_tmp" >"$entries" || die "could not read archive: $archive_name"
            validate_archive_entries "$entries"
            tar -xzf "$archive_tmp" -C "$extract_dir" || die "could not extract archive: $archive_name"
            ;;
        *.zip)
            have unzip || die "unzip is required to extract $archive_name"
            unzip -Z1 "$archive_tmp" >"$entries" || die "could not read archive: $archive_name"
            validate_archive_entries "$entries"
            unzip -qq "$archive_tmp" -d "$extract_dir" || die "could not extract archive: $archive_name"
            ;;
        *) die "unsupported archive format: $archive_name (expected .tar.gz or .zip)" ;;
    esac

    local candidate
    local -a binaries=()
    while IFS= read -r -d '' candidate; do
        binaries+=("$candidate")
    done < <(find "$extract_dir" -type f -name blooddrive -print0)
    ((${#binaries[@]} == 1)) ||
        die "archive must contain exactly one regular blooddrive executable; previous executable was not changed"
    cp -- "${binaries[0]}" "$download_tmp/blooddrive.new" ||
        die "could not stage the verified executable"
    chmod 0755 -- "$download_tmp/blooddrive.new" || die "could not make the verified executable runnable"
    mv -f -- "$download_tmp/blooddrive.new" "$INSTALLED_BINARY" ||
        die "could not replace the installed executable; previous executable was not changed"
    rm -rf -- "$download_tmp"
    DOWNLOAD_TMP=''
    trap - EXIT
    log "installed verified executable: $INSTALLED_BINARY"
}

DOWNLOAD_TMP=''
ACTION=install
BUILD=false
USE_SYSTEMD=true
ENABLE_SERVICE=false
ACTION_SET=false
POSITIONAL_ARGS=()
if (($#)); then
    case $1 in
        install|--install) ACTION=install ;;
        uninstall|--uninstall) ACTION=uninstall ;;
        build) ACTION=build ;;
        check) ACTION=check ;;
        dist|archive|make-dist) ACTION=dist ;;
        checksums|sha256sums|manifest|sums) ACTION=checksums ;;
        verify|verify-archive) ACTION=verify ;;
        download|fetch) ACTION=download ;;
        --build) BUILD=true ;;
        -h|--help) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
    ACTION_SET=true
    shift
fi

while (($#)); do
    case $1 in
        --build) BUILD=true ;;
        --no-systemd) USE_SYSTEMD=false ;;
        --enable-service) ENABLE_SERVICE=true ;;
        -h|--help) usage; exit 0 ;;
        --)
            shift
            while (($#)); do
                POSITIONAL_ARGS+=("$1")
                shift
            done
            ;;
        -*) die "unknown argument: $1 (use --help for usage)" ;;
        *) POSITIONAL_ARGS+=("$1") ;;
    esac
    shift
done

case $ACTION in
    install|uninstall|build|check)
        ((${#POSITIONAL_ARGS[@]} == 0)) || die "unexpected argument: ${POSITIONAL_ARGS[0]}"
        ;;
    dist)
        ((${#POSITIONAL_ARGS[@]} <= 1)) || die "dist accepts at most one OUTPUT_DIR"
        ;;
    checksums)
        ;;
    verify)
        ((${#POSITIONAL_ARGS[@]} >= 1 && ${#POSITIONAL_ARGS[@]} <= 2)) ||
            die "verify requires ARCHIVE and optional SHA256SUMS"
        ;;
    download)
        ((${#POSITIONAL_ARGS[@]} >= 1 && ${#POSITIONAL_ARGS[@]} <= 2)) ||
            die "download requires URL and optional SHA256SUMS"
        ;;
esac

if [[ $ACTION_SET == true && $ACTION != install && $ACTION != uninstall ]]; then
    [[ $BUILD == false && $USE_SYSTEMD == true ]] ||
        die "--build and --no-systemd apply only to install/uninstall"
fi
if [[ $ACTION == uninstall && $BUILD == true ]]; then
    die "--build cannot be combined with uninstall"
fi
if [[ $ENABLE_SERVICE == true && ( $ACTION != install || $USE_SYSTEMD != true ) ]]; then
    die "--enable-service applies only to install with systemd enabled"
fi

if [[ $ACTION == install || $ACTION == uninstall || $ACTION == download ]]; then
    require_home
    CONFIG_HOME=${XDG_CONFIG_HOME:-$HOME/.config}
    DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}
    PREFIX=${PREFIX:-$HOME/.local}
    BIN_DIR=${BLOODDRIVE_BIN_DIR:-$PREFIX/bin}
    SERVICE_DIR=${BLOODDRIVE_SERVICE_DIR:-$CONFIG_HOME/systemd/user}
    DESKTOP_DIR=${BLOODDRIVE_DESKTOP_DIR:-$DATA_HOME/applications}
    ICON_DIR=${BLOODDRIVE_ICON_DIR:-$DATA_HOME/icons/hicolor/scalable/apps}
    [[ $CONFIG_HOME == /* && $DATA_HOME == /* && $BIN_DIR == /* && $SERVICE_DIR == /* && $DESKTOP_DIR == /* && $ICON_DIR == /* ]] ||
        die "XDG_CONFIG_HOME, XDG_DATA_HOME, PREFIX/BLOODDRIVE_BIN_DIR, BLOODDRIVE_SERVICE_DIR, BLOODDRIVE_DESKTOP_DIR, and BLOODDRIVE_ICON_DIR must be absolute"
    have realpath || die "realpath is required to validate install destinations"
    CONFIG_HOME=$(realpath -m -- "$CONFIG_HOME")
    DATA_HOME=$(realpath -m -- "$DATA_HOME")
    BIN_DIR=$(realpath -m -- "$BIN_DIR")
    SERVICE_DIR=$(realpath -m -- "$SERVICE_DIR")
    DESKTOP_DIR=$(realpath -m -- "$DESKTOP_DIR")
    ICON_DIR=$(realpath -m -- "$ICON_DIR")
    INSTALLED_BINARY=$BIN_DIR/blooddrive
    INSTALLED_SERVICE=$SERVICE_DIR/blooddrive.service
    INSTALLED_DESKTOP=$DESKTOP_DIR/blooddrive.desktop
    INSTALLED_ICON=$ICON_DIR/blooddrive.svg
    CONFIG_DIR=$CONFIG_HOME/blooddrive
    [[ $INSTALLED_BINARY != "$SOURCE_BINARY" ]] || die "refusing to use the source binary as an install destination"
    [[ $INSTALLED_SERVICE != "$SOURCE_SERVICE" ]] || die "refusing to use the source service template as an install destination"
    [[ $INSTALLED_DESKTOP != "$SOURCE_DESKTOP" ]] || die "refusing to use the source desktop entry as an install destination"
    [[ $INSTALLED_ICON != "$SOURCE_ICON" ]] || die "refusing to use the source icon as an install destination"
fi

case $ACTION in
    check)
        check_project
        ;;
    build)
        build_release
        log "release binary built: $SOURCE_BINARY"
        ;;
    dist)
        create_distributions "${POSITIONAL_ARGS[@]}"
        ;;
    checksums)
        generate_checksums "${POSITIONAL_ARGS[@]}"
        ;;
    verify)
        verify_archive "${POSITIONAL_ARGS[@]}"
        ;;
    download)
        download_archive "${POSITIONAL_ARGS[@]}"
        ;;
    install)
        if [[ $BUILD == true ]]; then
            build_release
        fi
        install_files
        if [[ $USE_SYSTEMD == true ]]; then
            if [[ $ENABLE_SERVICE == true ]]; then
                enable_service
            else
                disable_service
            fi
        else
            warn "systemd was skipped; BloodDrive remains on-demand. Run 'systemctl --user disable --now blooddrive.service' if it was previously enabled"
        fi
        report_optional_dependencies
        log "installation complete; BloodDrive is not yet production ready"
        ;;
    uninstall)
        uninstall_files
        ;;
esac
