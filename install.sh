#!/usr/bin/env bash
# Install or remove the BloodDrive user binary and systemd user service.
# The source tree remains the build/check workspace; no system paths are used.

set -Eeuo pipefail
umask 077

PROGRAM=${0##*/}
SOURCE_DIR=$(CDPATH='' cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
SOURCE_BINARY=$SOURCE_DIR/blooddrive
SOURCE_SERVICE=$SOURCE_DIR/blooddrive.service

usage() {
    cat <<EOF
Usage:
  $PROGRAM install [--build] [--no-systemd]
  $PROGRAM uninstall [--no-systemd]
  $PROGRAM build
  $PROGRAM check
  $PROGRAM --help

Actions:
  install     Install the existing release binary and user service (default).
  uninstall   Stop/disable the service and remove only installed files.
  build       Run blood check, blood test, and a release build in the source tree.
  check       Run blood check --all-errors and blood test in the source tree.

Options:
  --build         Build a release binary before installing it.
  --no-systemd    Install files without contacting systemctl --user.

Paths can be overridden with PREFIX, BLOODDRIVE_BIN_DIR, and
BLOODDRIVE_SERVICE_DIR. XDG_CONFIG_HOME and XDG_DATA_HOME are honored.
Configuration, credentials, data, voice models, and backups are preserved.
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
    for module in x11 xtst xext wayland-client dbus-1 libdrm; do
        if ! pkg-config --exists "$module"; then
            missing+=("$module")
        fi
    done
    if ((${#missing[@]})); then
        die "missing native development packages for: ${missing[*]} (Debian/Ubuntu: libx11-dev libxtst-dev libxext-dev libwayland-dev libdbus-1-dev libdrm-dev)"
    fi
}

check_project() {
    require_blood
    (
        cd "$SOURCE_DIR"
        blood check --all-errors
        blood test
    )
}

build_release() {
    check_build_dependencies
    (
        cd "$SOURCE_DIR"
        blood check --all-errors
        blood test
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
    [[ $INSTALLED_BINARY == /* ]] || die "BLOODDRIVE_BIN_DIR/PREFIX must be absolute"
    [[ $INSTALLED_SERVICE == /* ]] || die "BLOODDRIVE_SERVICE_DIR must be absolute"

    [[ $INSTALLED_BINARY != "$SOURCE_BINARY" ]] || die "refusing to overwrite the source binary"
    [[ $INSTALLED_SERVICE != "$SOURCE_SERVICE" ]] || die "refusing to overwrite the source service template"

    mkdir -p -- "$BIN_DIR" "$SERVICE_DIR"
    local tmp_binary='' tmp_service='' unit
    tmp_binary=$(mktemp "$BIN_DIR/.blooddrive.XXXXXX")
    # Remove partial temporaries if a copy or generation step fails.
    trap 'rm -f -- "$tmp_binary" "$tmp_service"' EXIT
    tmp_service=$(mktemp "$SERVICE_DIR/.blooddrive.service.XXXXXX")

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

    backup_config
    mv -f -- "$tmp_binary" "$INSTALLED_BINARY"
    mv -f -- "$tmp_service" "$INSTALLED_SERVICE"
    trap - EXIT

    log "installed binary: $INSTALLED_BINARY"
    log "installed user service: $INSTALLED_SERVICE"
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
    if ! systemctl --user enable blooddrive.service; then
        warn "could not enable blooddrive.service; start it manually with 'systemctl --user enable --now blooddrive.service'"
        return 0
    fi
    if systemctl --user is-active --quiet blooddrive.service; then
        systemctl --user restart blooddrive.service ||
            warn "the service was active but could not be restarted; inspect 'systemctl --user status blooddrive.service'"
    fi
}

uninstall_files() {
    if [[ $USE_SYSTEMD == true ]] && have systemctl; then
        if ! systemctl --user disable --now blooddrive.service; then
            warn "could not disable/stop the user service; it may still be running"
        else
            systemctl --user daemon-reload || warn "could not reload the systemd user manager"
        fi
    fi

    rm -f -- "$INSTALLED_BINARY" "$INSTALLED_SERVICE"
    log "removed installed binary and user service"
    log "preserved configuration: $CONFIG_DIR"
    log "preserved data and voice models: $DATA_HOME/blooddrive"
}

ACTION=install
BUILD=false
USE_SYSTEMD=true
ACTION_SET=false
if (($#)); then
    case $1 in
        install|--install) ACTION=install ;;
        uninstall|--uninstall) ACTION=uninstall ;;
        build) ACTION=build ;;
        check) ACTION=check ;;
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
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument: $1 (use --help for usage)" ;;
    esac
    shift
done

if [[ $ACTION_SET == true && $ACTION != install && $ACTION != uninstall ]]; then
    [[ $BUILD == false && $USE_SYSTEMD == true ]] ||
        die "--build and --no-systemd apply only to install/uninstall"
fi
if [[ $ACTION == uninstall && $BUILD == true ]]; then
    die "--build cannot be combined with uninstall"
fi

if [[ $ACTION == install || $ACTION == uninstall ]]; then
    require_home
    CONFIG_HOME=${XDG_CONFIG_HOME:-$HOME/.config}
    DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}
    PREFIX=${PREFIX:-$HOME/.local}
    BIN_DIR=${BLOODDRIVE_BIN_DIR:-$PREFIX/bin}
    SERVICE_DIR=${BLOODDRIVE_SERVICE_DIR:-$CONFIG_HOME/systemd/user}
    [[ $CONFIG_HOME == /* && $DATA_HOME == /* && $BIN_DIR == /* && $SERVICE_DIR == /* ]] ||
        die "XDG_CONFIG_HOME, XDG_DATA_HOME, PREFIX/BLOODDRIVE_BIN_DIR, and BLOODDRIVE_SERVICE_DIR must be absolute"
    have realpath || die "realpath is required to validate install destinations"
    CONFIG_HOME=$(realpath -m -- "$CONFIG_HOME")
    DATA_HOME=$(realpath -m -- "$DATA_HOME")
    BIN_DIR=$(realpath -m -- "$BIN_DIR")
    SERVICE_DIR=$(realpath -m -- "$SERVICE_DIR")
    INSTALLED_BINARY=$BIN_DIR/blooddrive
    INSTALLED_SERVICE=$SERVICE_DIR/blooddrive.service
    CONFIG_DIR=$CONFIG_HOME/blooddrive
    [[ $INSTALLED_BINARY != "$SOURCE_BINARY" ]] || die "refusing to use the source binary as an install destination"
    [[ $INSTALLED_SERVICE != "$SOURCE_SERVICE" ]] || die "refusing to use the source service template as an install destination"
fi

case $ACTION in
    check)
        check_project
        ;;
    build)
        build_release
        log "release binary built: $SOURCE_BINARY"
        ;;
    install)
        if [[ $BUILD == true ]]; then
            build_release
        fi
        install_files
        if [[ $USE_SYSTEMD == true ]]; then
            enable_service
        else
            warn "systemd was skipped; enable the unit manually with 'systemctl --user enable --now blooddrive.service'"
        fi
        report_optional_dependencies
        log "installation complete; BloodDrive is not yet production ready"
        ;;
    uninstall)
        uninstall_files
        ;;
esac
