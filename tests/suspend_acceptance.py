#!/usr/bin/env python3
"""Two-phase suspend/wake acceptance checklist and recovery verifier.

--prepare records operator-required steps and starts only BloodDrive's own
 isolated daemon and recording worker. It DOES NOT suspend the machine. Leave
that worker running, suspend/wake using the desktop UI, reconnect audio devices,
then invoke --verify with the same --state-dir after the desktop is unlocked.

Verification requires the original daemon and IPC, an advancing recording,
GNOME portal capture, and physical microphone/speaker recovery. Missing hardware
or a stopped worker is a failure, never a synthetic pass. No system service is
started or stopped by this script.
"""
import argparse
import base64
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import dbus


BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
STATE_VERSION = 1


class AcceptanceError(RuntimeError):
    pass


def run(env, args, timeout=30, check=True):
    result = subprocess.run(args, env=env, text=True, capture_output=True, timeout=timeout)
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


def inventory():
    missing = [tool for tool in ("arecord", "aplay") if shutil.which(tool) is None]
    if missing:
        raise AcceptanceError(f"missing ALSA tools: {', '.join(missing)}")
    virtual = {"null", "default", "pipewire", "sysdefault", "front", "dsnoop", "dmix"}
    inputs = parse_listing(run(None, ["arecord", "-L"]).stdout)
    outputs = parse_listing(run(None, ["aplay", "-L"]).stdout)
    physical = lambda devices: [
        device for device in devices
        if device["id"].split(":", 1)[0] not in virtual
        and not device["id"].split(":", 1)[0].startswith("surround")
    ]
    return {"inputs": physical(inputs), "outputs": physical(outputs)}


def require_inventory(actual, expected, label):
    missing_inputs = [item["id"] for item in expected["inputs"] if item["id"] not in {d["id"] for d in actual["inputs"]}]
    missing_outputs = [item["id"] for item in expected["outputs"] if item["id"] not in {d["id"] for d in actual["outputs"]}]
    if missing_inputs or missing_outputs:
        raise AcceptanceError(
            f"{label}: missing microphone(s)={missing_inputs}, speaker(s)={missing_outputs}; "
            f"reconnect hardware and rerun verification. actual={actual}"
        )
    return {"inputs": actual["inputs"], "outputs": actual["outputs"]}


def portal_capabilities(env):
    if shutil.which("gdbus") is None:
        raise AcceptanceError("gdbus is required for portal verification")
    try:
        bus = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
        portal = bus.get_object("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop")
        props = dbus.Interface(portal, "org.freedesktop.DBus.Properties")
        sources = int(props.Get("org.freedesktop.portal.ScreenCast", "AvailableSourceTypes"))
        devices = int(props.Get("org.freedesktop.portal.RemoteDesktop", "AvailableDeviceTypes"))
        capabilities = {"screen_cast": bool(sources & 1), "remote_desktop": bool(devices & 3)}
    except Exception as error:
        raise AcceptanceError(f"GNOME portal unavailable after wake: {error}") from error
    if not all(capabilities.values()):
        raise AcceptanceError(f"GNOME portal interfaces unavailable after wake: {capabilities}")
    return capabilities


def make_environment(state):
    env = os.environ.copy()
    env.update(state["environment"])
    if not env.get("WAYLAND_DISPLAY") or not env.get("DBUS_SESSION_BUS_ADDRESS"):
        raise AcceptanceError("live GNOME Wayland/session-bus environment is required after wake")
    os.chmod(env["XDG_RUNTIME_DIR"], 0o700)
    return env


def daemon_status(env):
    result = run(env, [BIN, "daemon", "status"], timeout=15, check=False)
    output = f"{result.stdout}\n{result.stderr}"
    if result.returncode != 0 or "running" not in output.lower() or "not running" in output.lower() or "dead" in output.lower():
        raise AcceptanceError(f"pre-suspend BloodDrive daemon is not running after wake: {output}")
    return output


def recording_status(env):
    result = run(env, [BIN, "record", "status"], timeout=20, check=False)
    output = f"{result.stdout}\n{result.stderr}"
    if result.returncode != 0:
        raise AcceptanceError(f"recording IPC/status failed: {output}")
    state_line = next((line for line in result.stdout.splitlines() if line.startswith("recording:")), "")
    frames_line = next((line for line in result.stdout.splitlines() if line.startswith("frames:")), "")
    try:
        frames = int(frames_line.split(":", 1)[1].strip())
    except (IndexError, ValueError) as error:
        raise AcceptanceError(f"recording status omitted frames: {output}") from error
    state = state_line.split(":", 1)[1].strip().lower() if ":" in state_line else "unknown"
    return {"state": state, "frames": frames, "raw": output}


def wait_recording(env, minimum_frames, timeout, require_advance=False):
    required_frames = minimum_frames + (1 if require_advance else 0)
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = recording_status(env)
        if last["state"] != "recording":
            raise AcceptanceError(f"recording did not recover as active: {last}")
        if last["frames"] >= required_frames:
            return last
        time.sleep(0.5)
    raise AcceptanceError(f"recording did not reach required frame count {required_frames}: {last}")


def decode_dispatch(stdout, stderr, returncode):
    frames = [json.loads(line) for line in stdout.splitlines() if line.strip()]
    reply = next((frame for frame in frames if frame.get("id") == 2), None)
    if reply is None:
        raise AcceptanceError(f"MCP returned no reply: {stderr}")
    if "error" in reply:
        raise AcceptanceError(f"MCP RPC error: {reply['error']}")
    result = reply.get("result", {})
    text = "\n".join(item.get("text", "") for item in result.get("content", []) if item.get("type") == "text")
    try:
        payload = json.loads(text) if text.strip() else None
    except json.JSONDecodeError:
        payload = None
    return {
        "ok": returncode == 0 and not result.get("isError", False),
        "text": text or stderr.strip(), "payload": payload, "result": result,
    }


def dispatch(env, name, arguments=None, timeout=120):
    messages = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "blooddrive-suspend-acceptance", "version": "1"},
        }},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": name, "arguments": arguments or {},
        }},
    ]
    payload = "".join(json.dumps(message) + "\n" for message in messages)
    result = subprocess.run(
        [BIN, "mcp-dispatch"], input=payload, env=env, text=True,
        capture_output=True, timeout=timeout,
    )
    return decode_dispatch(result.stdout, result.stderr, result.returncode)


def require_tool_success(outcome, label):
    if not outcome["ok"] or not isinstance(outcome["payload"], dict):
        raise AcceptanceError(f"{label} failed: {outcome['text']}")
    return outcome


def verify_ipc(env):
    daemon_status(env)
    outcome = dispatch(env, "watch_status", timeout=20)
    require_tool_success(outcome, "pre-suspend daemon IPC watch_status")
    return outcome


def doctor_microphone(env, microphone):
    # Do not leak main.blood's persistent --session=x11 choice into the
    # pre-suspend Wayland daemon or post-wake recording processes.
    session_file = Path(env["XDG_DATA_HOME"]) / "blooddrive" / "session"
    previous = session_file.read_text(encoding="utf-8") if session_file.exists() else None
    try:
        result = run(
            [BIN, "--session", "x11", "--json", "doctor", "--test-microphone", microphone],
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
        raise AcceptanceError(f"doctor returned no microphone report: {result.stdout}\n{result.stderr}") from error
    if not (report.get("audio") or {}).get("mic_test"):
        raise AcceptanceError(f"microphone '{microphone}' did not recover: {report.get('notes')}")
    return report


def speaker_tone(env, speaker, audible_confirmation=True):
    rate = 48000
    pcm = bytearray()
    for index in range(rate // 2):
        sample = int(6000 * math.sin(2 * math.pi * 440 * index / rate))
        pcm.extend(sample.to_bytes(2, "little", signed=True))
    result = subprocess.run(
        ["aplay", "-D", speaker, "-f", "S16_LE", "-r", str(rate), "-c", "1", "-t", "raw"],
        input=bytes(pcm), capture_output=True, env=env, timeout=15,
    )
    if result.returncode != 0:
        raise AcceptanceError(f"speaker '{speaker}' did not recover: {result.stderr.decode(errors='replace')}")
    if audible_confirmation:
        print("OPERATOR: did you hear the post-wake 440 Hz tone? Type 'yes' to confirm.", flush=True)
        try:
            answer = input().strip().lower()
        except EOFError as error:
            raise AcceptanceError("audible post-wake speaker confirmation is required") from error
        if answer != "yes":
            raise AcceptanceError(f"post-wake speaker tone was not confirmed audible: {answer!r}")
    return {"device": speaker, "audible_confirmation": audible_confirmation}


def portal_capture(env):
    print("OPERATOR: allow the GNOME portal authorization popup for post-wake capture.", flush=True)
    outcome = dispatch(env, "desktop_observe", {"include_image": True, "full_desktop": True})
    require_tool_success(outcome, "post-wake GNOME portal capture")
    images = [item for item in outcome["result"].get("content", []) if item.get("type") == "image"]
    if not images:
        raise AcceptanceError("post-wake portal capture returned no image")
    for item in images:
        if not base64.b64decode(item["data"]):
            raise AcceptanceError("post-wake portal capture returned an empty image")
    return {"observation": outcome["payload"], "image_count": len(images)}


def cleanup(env):
    subprocess.run([BIN, "record", "stop"], env=env, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=10)
    subprocess.run([BIN, "daemon", "stop"], env=env, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL, timeout=10)


def write_state(path, state):
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps(state, indent=2), encoding="utf-8")
    os.replace(temporary, path)


def prepare(args):
    state_dir = Path(args.state_dir).resolve()
    if state_dir.exists():
        raise AcceptanceError(f"state directory already exists; choose a new one: {state_dir}")
    state_dir.mkdir(parents=True)
    for name in ("home", "data", "config", "runtime", "recordings"):
        (state_dir / name).mkdir(exist_ok=True)
    os.chmod(state_dir / "runtime", 0o700)
    env = os.environ.copy()
    original_runtime = env.get("XDG_RUNTIME_DIR", "")
    original_wayland = env.get("WAYLAND_DISPLAY", "")
    if original_wayland and not os.path.isabs(original_wayland):
        env["WAYLAND_DISPLAY"] = str(Path(original_runtime) / original_wayland)
    env.update({
        "HOME": str(state_dir / "home"),
        "XDG_DATA_HOME": str(state_dir / "data"),
        "XDG_CONFIG_HOME": str(state_dir / "config"),
        "XDG_RUNTIME_DIR": str(state_dir / "runtime"),
        "BLOODDRIVE_IDLE_TIMEOUT_MS": "3600000",
    })
    if not env.get("WAYLAND_DISPLAY") or not env.get("DBUS_SESSION_BUS_ADDRESS"):
        raise AcceptanceError("prepare requires a live GNOME Wayland session")
    audio = inventory()
    if not audio["inputs"] or not audio["outputs"]:
        raise AcceptanceError(f"physical microphone/speaker hardware is missing: {audio}")
    microphone = args.microphone or audio["inputs"][0]["id"]
    speaker = args.speaker or audio["outputs"][0]["id"]
    if microphone not in {device["id"] for device in audio["inputs"]}:
        raise AcceptanceError(f"selected microphone '{microphone}' is not connected")
    if speaker not in {device["id"] for device in audio["outputs"]}:
        raise AcceptanceError(f"selected speaker '{speaker}' is not connected")
    state = {
        "version": STATE_VERSION,
        "binary": BIN,
        "state_dir": str(state_dir),
        "environment": {
            "HOME": env["HOME"], "XDG_DATA_HOME": env["XDG_DATA_HOME"],
            "XDG_CONFIG_HOME": env["XDG_CONFIG_HOME"], "XDG_RUNTIME_DIR": env["XDG_RUNTIME_DIR"],
            "XDG_SESSION_TYPE": env.get("XDG_SESSION_TYPE", "wayland"),
            "XDG_CURRENT_DESKTOP": env.get("XDG_CURRENT_DESKTOP", "GNOME"),
            "WAYLAND_DISPLAY": env["WAYLAND_DISPLAY"],
            "DBUS_SESSION_BUS_ADDRESS": env["DBUS_SESSION_BUS_ADDRESS"],
            "BLOODDRIVE_IDLE_TIMEOUT_MS": "3600000",
        },
        "audio": audio, "microphone": microphone, "speaker": speaker,
        "operator_required": [
            "Confirm the baseline 440 Hz speaker tone when prompted during prepare.",
            "Keep this BloodDrive daemon and recording worker running.",
            "Suspend and wake the machine using the desktop UI; this script never does so.",
            "Reconnect every disconnected USB microphone/speaker before verification.",
            "Unlock the desktop, then invoke the printed --verify command.",
        ],
        "status": "PREPARED",
    }
    state_path = state_dir / "state.json"
    report_path = state_dir / "report.json"
    try:
        state["portal_before"] = portal_capabilities(env)
        state["microphone_before"] = doctor_microphone(env, microphone)
        state["speaker_before"] = speaker_tone(env, speaker, audible_confirmation=True)
        run(env, [BIN, "daemon", "start"], timeout=20)
        state["daemon_before"] = daemon_status(env)
        run(env, [BIN, "record", "start"], timeout=20)
        state["recording_before"] = wait_recording(env, 2, args.timeout)
        state["ipc_before"] = verify_ipc(env)
        state["status"] = "PREPARED"
        state["verify_command"] = (
            f"python3 {Path(__file__).resolve()} --verify --state-dir {state_dir} --timeout {args.timeout}"
        )
        write_state(state_path, state)
        write_state(report_path, state)
        print(json.dumps(state, indent=2))
        print("\nOPERATOR CHECKLIST:", file=sys.stderr)
        for step in state["operator_required"]:
            print(f"- {step}", file=sys.stderr)
        print(f"AFTER WAKE: {state['verify_command']}", file=sys.stderr)
    except Exception:
        state["status"] = "FAIL"
        state["error"] = "prepare failed; see stderr"
        write_state(report_path, state)
        cleanup(env)
        raise


def verify(args):
    state_dir = Path(args.state_dir).resolve()
    state_path = state_dir / "state.json"
    if not state_path.exists():
        raise AcceptanceError(f"prepare state is missing: {state_path}")
    state = json.loads(state_path.read_text(encoding="utf-8"))
    if state.get("version") != STATE_VERSION or state.get("binary") != BIN:
        raise AcceptanceError("prepare/verify binary or state version differs; rerun prepare with the same binary")
    if state.get("status") not in ("PREPARED", "VERIFY_FAILED"):
        raise AcceptanceError(f"prepare state is not reusable: {state.get('status')}")
    env = make_environment(state)
    report = {"status": "RUNNING", "state_dir": str(state_dir), "checks": {}}
    try:
        report["checks"]["audio_inventory"] = require_inventory(inventory(), state["audio"], "post-wake audio recovery")
        report["checks"]["ipc"] = verify_ipc(env)
        report["checks"]["recording"] = wait_recording(
            env, state["recording_before"]["frames"], args.timeout, require_advance=True,
        )
        report["checks"]["portal"] = portal_capabilities(env)
        report["checks"]["portal_capture"] = portal_capture(env)
        report["checks"]["microphone"] = doctor_microphone(env, state["microphone"])
        report["checks"]["speaker"] = speaker_tone(env, state["speaker"])
        report["status"] = "PASS"
        state["status"] = "VERIFIED"
        state["verification"] = report
        write_state(state_path, state)
        write_state(state_dir / "report.json", report)
        print(json.dumps(report, indent=2))
    except Exception as error:
        report["status"] = "FAIL"
        report["error"] = str(error)
        state["status"] = "VERIFY_FAILED"
        state["verification"] = report
        write_state(state_path, state)
        write_state(state_dir / "report.json", report)
        print(json.dumps(report, indent=2), file=sys.stderr)
        print("Reconnect hardware/authorize as needed, then rerun the same --verify command; the worker was left running.", file=sys.stderr)
        raise
    finally:
        # A failed check leaves the worker available for an operator retry after
        # reconnecting hardware or authorizing the portal. Success cleans up.
        if report["status"] == "PASS":
            cleanup(env)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--prepare", action="store_true")
    mode.add_argument("--verify", action="store_true")
    parser.add_argument("--state-dir", default="/tmp/opencode/blooddrive-suspend-acceptance")
    parser.add_argument("--microphone", help="ALSA input ID to retain across suspend")
    parser.add_argument("--speaker", help="ALSA output ID to retain across suspend")
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    if args.prepare:
        prepare(args)
    else:
        verify(args)


if __name__ == "__main__":
    try:
        main()
    except (AcceptanceError, subprocess.SubprocessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
