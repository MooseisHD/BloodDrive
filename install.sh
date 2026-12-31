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
  $PROGRAM --help

Actions:
  install     Install the existing release binary and user service (default).
  uninstall   Stop/disable the service and remove only installed files.
  build       Run compiler checks, uncached tests, lint, and a release build.
  check       Run compiler checks, uncached tests, and lint in the source tree.

Options:
  --build         Build a release binary before installing it.
  --no-systemd    Install files without contacting systemctl --user.
  --enable-service Explicitly enable and start the optional resident service.
                   Without this flag installation leaves BloodDrive disabled and on-demand.

Paths can be overridden with PREFIX, BLOODDRIVE_BIN_DIR,
BLOODDRIVE_SERVICE_DIR, BLOODDRIVE_DESKTOP_DIR, and BLOODDRIVE_ICON_DIR.
XDG_CONFIG_HOME and XDG_DATA_HOME are honored. Configuration, credentials,
data, voice models, and backups are preserved.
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

ACTION=install
BUILD=false
USE_SYSTEMD=true
ENABLE_SERVICE=false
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
        --enable-service) ENABLE_SERVICE=true ;;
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
if [[ $ENABLE_SERVICE == true && ( $ACTION != install || $USE_SYSTEMD != true ) ]]; then
    die "--enable-service applies only to install with systemd enabled"
fi

if [[ $ACTION == install || $ACTION == uninstall ]]; then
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
