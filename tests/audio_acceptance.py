#!/usr/bin/env python3
"""Physical ALSA microphone/speaker hotplug and spoken-Stop acceptance test.

Use --list-only for a read-only device/dependency inventory. A full run requires
--microphone and --speaker ALSA IDs, plus --config for the spoken-Stop phase.
The default --stop-mode=raw uses an isolated config with wake words disabled,
so a spoken lowercase "stop" reaches the emergency path. --stop-mode=wake
instead tests a configured wake-word-only "Stop" (and fails honestly if stripped).
The operator physically unplugs/reconnects both devices and confirms the tone.

No system service is started or stopped. BloodDrive run processes belong to this
script and are terminated during cleanup. Set BLOODDRIVE_TEST_BINARY to a binary
built from the sources under test.
"""
import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib


BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
VIRTUAL = {"null", "default", "pipewire", "sysdefault", "front", "dsnoop", "dmix"}
VIRTUAL_PREFIXES = ("surround",)


class AcceptanceError(RuntimeError):
    pass


def run(args, env=None, timeout=30, check=True, **kwargs):
    result = subprocess.run(
        args, env=env, text=True, capture_output=True, timeout=timeout, **kwargs
    )
    if check and result.returncode != 0:
        raise AcceptanceError(
            f"command failed ({result.returncode}): {' '.join(args)}\n{result.stdout}\n{result.stderr}"
        )
    return result


def parse_listing(text):
    devices = []
    current = None
    for line in text.splitlines():
        if not line.strip():
            continue
        if line[0].isspace() and current is not None:
            current["name"] = line.strip()
        else:
            current = {"id": line.strip(), "name": line.strip()}
            devices.append(current)
    return devices


def physical(devices):
    return [
        device for device in devices
        if device["id"].split(":", 1)[0] not in VIRTUAL
        and not device["id"].split(":", 1)[0].startswith(VIRTUAL_PREFIXES)
    ]


def inventory():
    missing = [tool for tool in ("arecord", "aplay") if shutil.which(tool) is None]
    if missing:
        raise AcceptanceError(f"required ALSA tool(s) missing: {', '.join(missing)}")
    inputs_result = run(["arecord", "-L"])
    outputs_result = run(["aplay", "-L"])
    inputs = parse_listing(inputs_result.stdout)
    outputs = parse_listing(outputs_result.stdout)
    return {
        "inputs": inputs,
        "outputs": outputs,
        "physical_inputs": physical(inputs),
        "physical_outputs": physical(outputs),
    }


def require_device(listing, device_id, role):
    if not any(device["id"] == device_id for device in listing):
        actual = [device["id"] for device in listing]
        raise AcceptanceError(f"selected {role} '{device_id}' is not connected; actual IDs: {actual}")


def wait_for_devices(device_id, role, present, timeout):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = inventory()
        listing = last["physical_inputs" if role == "microphone" else "physical_outputs"]
        found = any(device["id"] == device_id for device in listing)
        if found == present:
            return last
        time.sleep(0.5)
    state = "present" if present else "absent"
    actual = {
        "inputs": [device["id"] for device in (last or {}).get("physical_inputs", [])],
        "outputs": [device["id"] for device in (last or {}).get("physical_outputs", [])],
    }
    raise AcceptanceError(f"{role} '{device_id}' did not become {state}; actual={actual}")


def doctor_microphone(env, device_id):
    # X11 avoids an unrelated GNOME portal popup during doctor's desktop probe.
    # main.blood persists every explicit --session, so restore the prior choice
    # immediately; later voice/daemon/recording phases must remain on Wayland.
    session_file = Path(env["XDG_DATA_HOME"]) / "blooddrive" / "session"
    previous = session_file.read_text(encoding="utf-8") if session_file.exists() else None
    try:
        result = run(
            [BIN, "--session", "x11", "--json", "doctor", "--test-microphone", device_id],
            env=env, timeout=45, check=False,
        )
    finally:
        if previous is None:
            session_file.unlink(missing_ok=True)
        else:
            session_file.write_text(previous, encoding="utf-8")
    try:
        report = json.loads(result.stdout.strip().splitlines()[-1])
    except (IndexError, json.JSONDecodeError) as error:
        raise AcceptanceError(
            f"doctor returned no JSON report for '{device_id}' (exit {result.returncode}): "
            f"{result.stdout}\n{result.stderr}"
        ) from error
    audio = report.get("audio") or {}
    mic_test = audio.get("mic_test")
    notes = report.get("notes") or []
    if mic_test:
        return {"ok": True, "report": report}
    detail = "\n".join(notes) or result.stderr
    return {"ok": False, "detail": detail, "report": report, "returncode": result.returncode}


def require_microphone(env, device_id):
    outcome = doctor_microphone(env, device_id)
    if not outcome["ok"]:
        raise AcceptanceError(f"microphone '{device_id}' capture failed: {outcome['detail']}")
    return outcome


def require_microphone_failure(env, device_id):
    outcome = doctor_microphone(env, device_id)
    if outcome["ok"]:
        raise AcceptanceError(f"disconnected microphone '{device_id}' unexpectedly captured audio")
    if "not connected" not in outcome["detail"].lower() and "device error" not in outcome["detail"].lower():
        raise AcceptanceError(f"microphone failure was not an honest device error: {outcome['detail']}")
    return outcome


def speaker_tone(env, speaker_id):
    rate = 48000
    pcm = bytearray()
    for index in range(rate // 2):
        sample = int(7000 * math.sin(2 * math.pi * 440 * index / rate))
        pcm.extend(sample.to_bytes(2, "little", signed=True))
    result = subprocess.run(
        ["aplay", "-D", speaker_id, "-f", "S16_LE", "-r", str(rate), "-c", "1", "-t", "raw"],
        input=bytes(pcm), capture_output=True, env=env, timeout=15,
    )
    if result.returncode != 0:
        raise AcceptanceError(
            f"speaker '{speaker_id}' playback failed: {result.stderr.decode(errors='replace')}"
        )


def require_speaker_failure(env, speaker_id):
    rate = 48000
    result = subprocess.run(
        ["aplay", "-D", speaker_id, "-f", "S16_LE", "-r", str(rate), "-c", "1", "-t", "raw"],
        input=b"\0\0" * 480, capture_output=True, env=env, timeout=15,
    )
    if result.returncode == 0:
        raise AcceptanceError(f"disconnected speaker '{speaker_id}' unexpectedly accepted playback")


def isolated_environment(root):
    env = os.environ.copy()
    original_runtime = env.get("XDG_RUNTIME_DIR", "")
    original_wayland = env.get("WAYLAND_DISPLAY", "")
    original_data = Path(env.get("XDG_DATA_HOME", Path(env["HOME"]) / ".local/share")) / "blooddrive"
    original_config = Path(env.get("XDG_CONFIG_HOME", Path(env["HOME"]) / ".config")) / "blooddrive"
    env.update({
        "HOME": str(root / "home"),
        "XDG_DATA_HOME": str(root / "data"),
        "XDG_CONFIG_HOME": str(root / "config"),
        "XDG_RUNTIME_DIR": str(root / "runtime"),
        "BLOODDRIVE_IDLE_TIMEOUT_MS": "3600000",
    })
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    os.chmod(env["XDG_RUNTIME_DIR"], 0o700)
    if original_wayland and not os.path.isabs(original_wayland):
        env["WAYLAND_DISPLAY"] = str(Path(original_runtime) / original_wayland)
    # Reuse read-only local voice assets without sharing run/control state.
    isolated_data = Path(env["XDG_DATA_HOME"]) / "blooddrive"
    isolated_data.mkdir(parents=True, exist_ok=True)
    for name in ("models", "voice-venv", "hexgrad"):
        source = original_data / name
        if source.exists():
            (isolated_data / name).symlink_to(source, target_is_directory=True)
    return env, original_config


def link_credentials(env, original_config, config_path):
    destination = Path(env["XDG_CONFIG_HOME"]) / "blooddrive"
    destination.mkdir(parents=True, exist_ok=True)
    candidates = [original_config / "credentials", config_path.parent / "credentials"]
    for source in candidates:
        if source.exists() and not (destination / "credentials").exists():
            (destination / "credentials").symlink_to(source)
            break


def prepare_stop_config(env, config_path, mode):
    """Return a config for raw emergency Stop or wake-word-only Stop."""
    try:
        text = config_path.read_text(encoding="utf-8")
        config = tomllib.loads(text)
    except (OSError, tomllib.TOMLDecodeError) as error:
        raise AcceptanceError(f"cannot read voice config '{config_path}': {error}") from error
    control = config.get("control", {})
    words = control.get("wake_words", [])
    if mode == "wake":
        if control.get("wake_enabled") is not True:
            raise AcceptanceError("wake Stop mode requires [control] wake_enabled = true")
        if not any(str(word).strip().lower() == "stop" for word in words):
            raise AcceptanceError("wake Stop mode requires 'Stop' in [control] wake_words")
        return config_path
    if control.get("wake_enabled") is not True:
        return config_path
    # Wake-word stripping removes an exact wake word before the emergency
    # check. Raw mode disables only that setting in an isolated copy.
    lines = []
    replaced = False
    for line in text.splitlines(keepends=True):
        if re.match(r"^\s*wake_enabled\s*=\s*true\b", line):
            line = re.sub(r"(\bwake_enabled\s*=\s*)true\b", r"\1false", line, count=1)
            replaced = True
        lines.append(line)
    if not replaced:
        raise AcceptanceError("could not disable wake_enabled in the isolated raw-Stop config")
    destination = Path(env["XDG_CONFIG_HOME"]) / "blooddrive" / "blooddrive-raw-stop.toml"
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_text("".join(lines), encoding="utf-8")
    return destination


def spoken_stop(env, config_path, timeout, microphone=None, stop_mode="raw"):
    if microphone:
        print(
            f"OPERATOR: make '{microphone}' the active/default input in Sound settings. "
            "Press Enter when the spoken-Stop microphone is ready.", flush=True,
        )
        try:
            input()
        except EOFError as error:
            raise AcceptanceError("default-microphone confirmation is required") from error
    stdout_path = Path(env["XDG_RUNTIME_DIR"]) / "spoken-stop.stdout"
    stderr_path = Path(env["XDG_RUNTIME_DIR"]) / "spoken-stop.stderr"
    with stdout_path.open("w+", encoding="utf-8") as stdout, stderr_path.open("w+", encoding="utf-8") as stderr:
        proc = subprocess.Popen(
            [BIN, "--config", str(config_path), "run", "--voice", "--transcript",
             "Keep this automation active. Speak Stop to interrupt it."],
            env=env, stdout=stdout, stderr=stderr, text=True,
        )
        try:
            time.sleep(3)
            if proc.poll() is not None:
                stdout.flush(); stderr.flush()
                raise AcceptanceError(
                    f"automation exited before spoken Stop ({proc.returncode}): "
                    f"{stdout_path.read_text()}\n{stderr_path.read_text()}"
                )
            phrase = "stop" if stop_mode == "raw" else "Stop"
            print(
                f"OPERATOR: speak '{phrase}' now while the automation and microphone are active. "
                "Do not click Stop.", flush=True,
            )
            try:
                returncode = proc.wait(timeout=timeout)
            except subprocess.TimeoutExpired as error:
                raise AcceptanceError("spoken Stop did not finish the active automation") from error
            stdout.flush(); stderr.flush()
            transcript = stderr_path.read_text(encoding="utf-8", errors="replace")
            standard_output = stdout_path.read_text(encoding="utf-8", errors="replace")
            combined = f"{standard_output}\n{transcript}"
            stopped_status = returncode == 5 or (
                returncode == 0 and re.search(
                    r"status:\s*stopped|\"status\"\s*:\s*\"stopped\"|stopped_by_user:\s*yes|\"stopped_by_user\"\s*:\s*true",
                    combined,
                )
            )
            if not stopped_status:
                raise AcceptanceError(
                    f"spoken Stop did not produce a stopped disposition (exit {returncode}): {combined}"
                )
            if not re.search(r"emergency stop|stop_command|user_stop|spoken stop", combined, re.IGNORECASE):
                raise AcceptanceError(f"stopped disposition lacked spoken-Stop evidence: {combined}")
            return {
                "returncode": returncode,
                "stopped_disposition": True,
                "transcript": combined[-12000:],
            }
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()


def hotplug(env, microphone, speaker, timeout):
    listing = inventory()
    require_device(listing["physical_inputs"], microphone, "microphone")
    require_device(listing["physical_outputs"], speaker, "speaker")
    require_microphone(env, microphone)
    report = {"baseline": "capture and device listing passed", "phases": {}}

    print(
        f"OPERATOR: physically unplug microphone '{microphone}' and speaker '{speaker}'. "
        "Press Enter after both are disconnected.", flush=True,
    )
    try:
        input()
    except EOFError as error:
        raise AcceptanceError("operator hotplug confirmation is required") from error
    report["phases"]["unplugged_listing"] = wait_for_devices(microphone, "microphone", False, timeout)
    wait_for_devices(speaker, "speaker", False, timeout)
    report["phases"]["disconnected_microphone"] = require_microphone_failure(env, microphone)
    require_speaker_failure(env, speaker)
    report["phases"]["disconnected"] = "microphone capture and speaker playback both failed honestly"

    print(
        f"OPERATOR: reconnect microphone '{microphone}' and speaker '{speaker}'. "
        "Press Enter after both are connected.", flush=True,
    )
    try:
        input()
    except EOFError as error:
        raise AcceptanceError("operator reconnect confirmation is required") from error
    report["phases"]["reconnected_listing"] = wait_for_devices(microphone, "microphone", True, timeout)
    wait_for_devices(speaker, "speaker", True, timeout)
    report["phases"]["reconnected_microphone"] = require_microphone(env, microphone)
    speaker_tone(env, speaker)
    print("OPERATOR: did you hear the 440 Hz tone? Type 'yes' to confirm audible playback.", flush=True)
    try:
        answer = input().strip().lower()
    except EOFError as error:
        raise AcceptanceError("audible speaker confirmation is required") from error
    if answer != "yes":
        raise AcceptanceError(f"speaker tone was not confirmed audible (answer={answer!r})")
    report["phases"]["reconnected"] = "microphone capture, device listing and audible speaker playback passed"
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--list-only", action="store_true", help="read-only ALSA inventory; no capture/playback")
    parser.add_argument("--microphone", help="exact arecord ID, for example hw:CARD=Mini,DEV=0")
    parser.add_argument("--speaker", help="exact aplay ID")
    parser.add_argument("--config", help="voice config used for the spoken-Stop phase")
    parser.add_argument("--stop-mode", choices=("raw", "wake"), default="raw",
                        help="raw emergency path (default) or wake-word-only Stop")
    parser.add_argument("--hotplug-only", action="store_true")
    parser.add_argument("--stop-only", action="store_true")
    parser.add_argument("--timeout", type=float, default=90)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    if args.list_only:
        print(json.dumps(inventory(), indent=2))
        return
    if args.hotplug_only and args.stop_only:
        raise AcceptanceError("choose only one of --hotplug-only and --stop-only")
    if not args.hotplug_only and not args.stop_only:
        if not args.microphone or not args.speaker or not args.config:
            raise AcceptanceError("full acceptance requires --microphone, --speaker and --config; use --list-only to discover IDs")
    if (not args.stop_only) and (not args.microphone or not args.speaker):
        raise AcceptanceError("hotplug acceptance requires both --microphone and --speaker")
    if not args.hotplug_only and not args.config:
        raise AcceptanceError("spoken Stop requires --config")

    root = Path(tempfile.mkdtemp(prefix="blooddrive-audio-acceptance-", dir="/tmp/opencode"))
    env, original_config = isolated_environment(root)
    config_path = Path(args.config).resolve() if args.config else None
    report = {"binary": BIN, "status": "RUNNING", "phases": {}, "stop_mode": args.stop_mode}
    try:
        stop_config_path = config_path
        if config_path:
            link_credentials(env, original_config, config_path)
            stop_config_path = prepare_stop_config(env, config_path, args.stop_mode)
        if not args.stop_only:
            report["phases"]["hotplug"] = hotplug(env, args.microphone, args.speaker, args.timeout)
        if not args.hotplug_only:
            report["phases"]["spoken_stop"] = spoken_stop(
                env, stop_config_path, args.timeout, args.microphone, args.stop_mode
            )
        report["status"] = "PASS"
        print(json.dumps(report, indent=2))
    except Exception as error:
        report["status"] = "FAIL"
        report["error"] = str(error)
        print(json.dumps(report, indent=2), file=sys.stderr)
        raise
    finally:
        subprocess.run([BIN, "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        subprocess.run([BIN, "record", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        subprocess.run([BIN, "daemon", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        if args.keep:
            print(f"preserved audio evidence: {root}", file=sys.stderr)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except (AcceptanceError, subprocess.SubprocessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
