#!/usr/bin/env python3
"""Operator-driven GNOME portal lifecycle acceptance test.

This script never starts or stops system services. It starts and stops only the
BloodDrive daemon belonging to its isolated XDG directories. The operator must
Deny/Allow each GNOME authorization popup when prompted. Set
BLOODDRIVE_TEST_BINARY to a binary built from the sources under test.

Popup counting uses a read-only GNOME Shell Eval probe. If GNOME does not expose
that probe, or no portal windows are visible, the report says so instead of
inventing a count.
"""
import argparse
import concurrent.futures
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import threading
import time

import dbus


BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
PORTAL = "org.freedesktop.portal.Desktop"
PORTAL_PATH = "/org/freedesktop/portal/desktop"
PROPERTIES = "org.freedesktop.DBus.Properties"
CURRENT_TIMEOUT = 120.0


class AcceptanceError(RuntimeError):
    pass


def command(env, args, timeout=30, check=True):
    result = subprocess.run(
        args, env=env, text=True, capture_output=True, timeout=timeout
    )
    if check and result.returncode != 0:
        raise AcceptanceError(
            f"command failed ({result.returncode}): {' '.join(args)}\n"
            f"{result.stdout}\n{result.stderr}"
        )
    return result


def make_environment(root):
    env = os.environ.copy()
    original_runtime = env.get("XDG_RUNTIME_DIR", "")
    original_wayland = env.get("WAYLAND_DISPLAY", "")
    env.update({
        "HOME": str(root / "home"),
        "XDG_DATA_HOME": str(root / "data"),
        "XDG_CONFIG_HOME": str(root / "config"),
        "XDG_RUNTIME_DIR": str(root / "runtime"),
        "XDG_SESSION_TYPE": "wayland",
        "XDG_CURRENT_DESKTOP": "GNOME",
        "BLOODDRIVE_IDLE_TIMEOUT_MS": "3600000",
    })
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
        Path(env[key]).mkdir(parents=True, exist_ok=True)
    os.chmod(env["XDG_RUNTIME_DIR"], 0o700)
    if original_wayland and not os.path.isabs(original_wayland):
        env["WAYLAND_DISPLAY"] = str(Path(original_runtime) / original_wayland)
    if not env.get("WAYLAND_DISPLAY"):
        raise AcceptanceError("WAYLAND_DISPLAY is unset; a live GNOME Wayland session is required")
    if not env.get("DBUS_SESSION_BUS_ADDRESS"):
        raise AcceptanceError("DBUS_SESSION_BUS_ADDRESS is unset; the session bus is required")
    return env


def daemon(env, action):
    return command(env, [BIN, "daemon", action], timeout=20)


def start_daemon(env):
    """Start only after clearing daemon-stop's persistent control latch."""
    control = Path(env["XDG_DATA_HOME"]) / "blooddrive" / "run" / "control"
    if control.exists() and control.read_text(encoding="utf-8").strip() == "stop":
        command(env, [BIN, "session", "resume"], timeout=10)
        # Older session implementations may leave the latch untouched when no
        # session state exists. Explicit reconnect is the retry boundary.
        if control.exists() and control.read_text(encoding="utf-8").strip() == "stop":
            control.unlink()
    return daemon(env, "start")


def initialize():
    return {
        "jsonrpc": "2.0", "id": 1, "method": "initialize",
        "params": {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "blooddrive-portal-lifecycle", "version": "1"},
        },
    }


def call_tool(name, arguments=None):
    return {
        "jsonrpc": "2.0", "id": 2, "method": "tools/call",
        "params": {"name": name, "arguments": arguments or {}},
    }


def messages(name, arguments=None):
    return [
        initialize(),
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        call_tool(name, arguments),
    ]


def decode_tool_reply(reply, returncode=0, stderr=""):
    if "error" in reply:
        raise AcceptanceError(f"MCP RPC error: {reply['error']}")
    result = reply.get("result", {})
    text = "\n".join(
        item.get("text", "") for item in result.get("content", [])
        if item.get("type") == "text"
    )
    payload = None
    if text.strip():
        try:
            payload = json.loads(text)
        except json.JSONDecodeError:
            start, end = text.find("{"), text.rfind("}")
            if start >= 0 and end > start:
                try:
                    payload = json.loads(text[start:end + 1])
                except json.JSONDecodeError:
                    payload = None
    ok = returncode == 0 and not result.get("isError", False)
    public_result = dict(result)
    public_result["content"] = [
        {
            "type": "image",
            "mimeType": item.get("mimeType", ""),
            "base64_characters": len(item.get("data", "")),
        } if item.get("type") == "image" else item
        for item in result.get("content", [])
    ]
    return {
        "ok": ok,
        "returncode": returncode,
        "text": text or stderr.strip(),
        "payload": payload,
        "result": public_result,
    }


def decode_dispatch_output(stdout, stderr, returncode):
    frames = [json.loads(line) for line in stdout.splitlines() if line.strip()]
    reply = next((frame for frame in frames if frame.get("id") == 2), None)
    if reply is None:
        raise AcceptanceError(
            f"dispatcher returned no tool reply (exit {returncode}): {stderr.strip()}"
        )
    return decode_tool_reply(reply, returncode, stderr)


def dispatch(env, name="desktop_observe", arguments=None, timeout=None):
    timeout = timeout or CURRENT_TIMEOUT
    payload = "".join(json.dumps(message) + "\n" for message in messages(name, arguments))
    try:
        result = subprocess.run(
            [BIN, "mcp-dispatch"], input=payload, env=env, text=True,
            capture_output=True, timeout=timeout,
        )
    except subprocess.TimeoutExpired as error:
        raise AcceptanceError(f"dispatcher timed out after {timeout}s: {error}") from error
    return decode_dispatch_output(result.stdout, result.stderr, result.returncode)


def require_success(outcome, label):
    if not outcome["ok"]:
        raise AcceptanceError(f"{label} failed honestly: {outcome['text']}")
    return outcome


def require_portal_failure(outcome, label):
    if outcome["ok"]:
        raise AcceptanceError(f"{label} unexpectedly succeeded: {outcome['text']}")
    detail = outcome["text"].lower()
    if not any(word in detail for word in ("portal", "authorization", "denied", "cancelled", "canceled", "stop")):
        raise AcceptanceError(f"{label} failed for an unrelated reason: {outcome['text']}")
    return outcome


def portal_capabilities(env):
    try:
        bus = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
        remote = bus.get_object(PORTAL, PORTAL_PATH)
        props = dbus.Interface(remote, PROPERTIES)
        sources = int(props.Get("org.freedesktop.portal.ScreenCast", "AvailableSourceTypes"))
        devices = int(props.Get("org.freedesktop.portal.RemoteDesktop", "AvailableDeviceTypes"))
        return {"screen_cast": bool(sources & 1), "remote_desktop": bool(devices & 3)}
    except Exception as error:
        raise AcceptanceError(f"GNOME ScreenCast/RemoteDesktop portal is unavailable: {error}") from error


def token_path(env):
    return Path(env["XDG_CONFIG_HOME"]) / "blooddrive" / "portal_restore_token"


def write_stale_token(env, value):
    path = token_path(env)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value, encoding="utf-8")
    os.chmod(path, 0o600)


class PopupCounter:
    """Best-effort count of visible GNOME Shell authorization windows."""

    def __init__(self, env):
        self.env = env
        self.samples = []
        self.limitation = None
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, daemon=True)

    def _run(self):
        try:
            bus = dbus.bus.BusConnection(self.env["DBUS_SESSION_BUS_ADDRESS"])
            shell = bus.get_object("org.gnome.Shell", "/org/gnome/Shell")
            evaluate = dbus.Interface(shell, "org.gnome.Shell")
            # Read-only window metadata; no Shell state is changed.
            script = r"""
JSON.stringify(global.get_window_actors().map(function(actor) {
    return actor.meta_window;
}).filter(function(window) {
    return window && window.is_visible();
}).map(function(window) {
    return {title: window.get_title() || '', cls: window.get_wm_class() || ''};
}).filter(function(window) {
    return /portal|screencast|remotedesktop|authoriz|blooddrive/i.test(window.cls + ' ' + window.title);
}));
"""
            while not self._stop.is_set():
                try:
                    try:
                        reply = evaluate.Eval(script)
                    except Exception:
                        # Newer Shell versions accept a second options dictionary.
                        reply = evaluate.Eval(script, dbus.Dictionary(signature="sv"))
                    if not bool(reply[0]):
                        detail = str(reply[1]).strip() or "Eval refused the read-only window query"
                        raise RuntimeError(detail)
                    windows = json.loads(str(reply[1]))
                    self.samples.append({"time": time.monotonic(), "windows": windows})
                except Exception as error:
                    self.limitation = f"GNOME Shell popup inspection unavailable: {error}"
                    return
                self._stop.wait(0.2)
        except Exception as error:
            self.limitation = f"GNOME Shell popup inspection unavailable: {error}"

    def __enter__(self):
        self._thread.start()
        return self

    def __exit__(self, *_):
        self._stop.set()
        self._thread.join(timeout=3)

    def report(self):
        visible = [len(sample["windows"]) for sample in self.samples]
        return {
            "supported": self.limitation is None,
            "samples": len(self.samples),
            "max_visible": max(visible, default=0),
            "limitation": self.limitation or (
                "no authorization popup was observed; operator action may have preceded polling"
                if not self.samples else None
            ),
            "windows": [sample["windows"] for sample in self.samples],
        }


def start_capture(env):
    proc = subprocess.Popen(
        [BIN, "mcp-dispatch"], env=env, text=True,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    payload = "".join(json.dumps(message) + "\n" for message in messages("desktop_observe", {"include_image": True}))
    proc.stdin.write(payload)
    proc.stdin.close()
    proc.stdin = None
    # communicate() drains stdout and stderr concurrently with process exit.
    # A full-desktop image can be much larger than either OS pipe buffer.
    drained = {}

    def drain():
        try:
            drained["stdout"], drained["stderr"] = proc.communicate()
        except Exception as error:  # surfaced by finish_capture/abort_capture
            drained["error"] = error

    thread = threading.Thread(target=drain, daemon=True)
    thread.start()
    proc._acceptance_drain = (thread, drained)
    return proc


def abort_capture(proc):
    proc.kill()
    thread, _drained = proc._acceptance_drain
    thread.join(timeout=5)


def finish_capture(proc, counter):
    thread, drained = proc._acceptance_drain
    try:
        thread.join(timeout=5)
        if thread.is_alive():
            proc.kill()
            thread.join(timeout=5)
            raise AcceptanceError("capture process did not exit after authorization")
        if "error" in drained:
            raise AcceptanceError(f"capture output drain failed: {drained['error']}")
        return decode_dispatch_output(
            drained.get("stdout", ""), drained.get("stderr", ""), proc.returncode
        ), counter.report()
    finally:
        # Always take the popup snapshot, including drain/timeout failures.
        counter.report()


def operator_capture(env, decision):
    proc = start_capture(env)
    deadline = time.monotonic() + CURRENT_TIMEOUT
    next_prompt = time.monotonic()
    with PopupCounter(env) as counter:
        while proc.poll() is None:
            if time.monotonic() >= deadline:
                abort_capture(proc)
                raise AcceptanceError(f"operator {decision.lower()} capture timed out")
            if time.monotonic() >= next_prompt:
                print(
                    f"OPERATOR: {decision} every authorization popup that appears. "
                    "Return to this terminal and press Enter when the popups are dismissed.",
                    flush=True,
                )
                try:
                    input()
                except EOFError as error:
                    abort_capture(proc)
                    raise AcceptanceError("operator input is required for portal authorization") from error
                next_prompt = time.monotonic() + 20
            try:
                proc.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                pass
        outcome, popup = finish_capture(proc, counter)
    return {"outcome": outcome, "popup_count": popup}


def blocked_stop(env):
    # A stale token forces a fresh authorization handshake. Leave its popup open
    # while the local Stop command writes the cancellation latch.
    daemon(env, "stop")
    write_stale_token(env, "blocked-stop-stale-token")
    control = Path(env["XDG_DATA_HOME"]) / "blooddrive" / "run" / "control"
    if control.exists():
        control.unlink()
    start_daemon(env)
    proc = start_capture(env)
    with PopupCounter(env) as counter:
        time.sleep(2)
        print(
            "OPERATOR: leave the authorization popup open. Press Enter when it is visible; "
            "BloodDrive will then issue Stop without dismissing it.", flush=True,
        )
        try:
            input()
        except EOFError:
            abort_capture(proc)
            raise AcceptanceError("operator input is required for blocked-capture Stop")
        if proc.poll() is not None:
            outcome, popup = finish_capture(proc, counter)
            raise AcceptanceError(
                f"capture was not blocked for Stop; it exited first: {outcome['text']}; popups={popup}"
            )
        command(env, [BIN, "stop"], timeout=10)
        try:
            proc.wait(timeout=CURRENT_TIMEOUT)
        except subprocess.TimeoutExpired as error:
            abort_capture(proc)
            raise AcceptanceError("Stop did not cancel the blocked portal capture") from error
        outcome, popup = finish_capture(proc, counter)
    require_portal_failure(outcome, "blocked-capture Stop")
    return {"outcome": outcome, "popup_count": popup}


def main():
    global CURRENT_TIMEOUT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=float, default=120, help="seconds per operator interaction")
    parser.add_argument("--keep", action="store_true", help="preserve isolated XDG directories")
    args = parser.parse_args()
    CURRENT_TIMEOUT = args.timeout
    if shutil.which("gdbus") is None:
        raise AcceptanceError("gdbus is required for portal capability diagnostics")
    root = Path(tempfile.mkdtemp(prefix="blooddrive-portal-lifecycle-", dir="/tmp/opencode"))
    env = make_environment(root)
    report = {
        "binary": BIN,
        "environment": {key: env[key] for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR")},
        "portal": None,
        "phases": {},
        "popup_limitations": [],
    }
    try:
        report["portal"] = portal_capabilities(env)
        start_daemon(env)

        denied = operator_capture(env, "Deny")
        require_portal_failure(denied["outcome"], "portal denial")
        report["phases"]["denial"] = denied

        latched = dispatch(env, timeout=min(CURRENT_TIMEOUT, 20))
        require_portal_failure(latched, "denial latch before explicit reconnect")
        report["phases"]["denial_latch"] = latched

        daemon(env, "stop")
        start_daemon(env)
        reconnected = operator_capture(env, "Allow")
        require_success(reconnected["outcome"], "explicit close/reconnect")
        report["phases"]["close_reconnect"] = reconnected

        daemon(env, "stop")
        stale_value = "deliberately-stale-restore-token"
        write_stale_token(env, stale_value)
        start_daemon(env)
        stale = operator_capture(env, "Allow")
        require_success(stale["outcome"], "stale restore-token recovery")
        saved = token_path(env).read_text(encoding="utf-8").strip() if token_path(env).exists() else ""
        mode = stat.S_IMODE(token_path(env).stat().st_mode) if token_path(env).exists() else None
        if saved == stale_value:
            raise AcceptanceError("stale restore token was not replaced after recovery")
        report["phases"]["stale_restore_token"] = {
            **stale, "token_replaced": True, "token_mode": mode,
        }
        if mode is not None and mode != 0o600:
            raise AcceptanceError(f"restore token mode is {mode:o}, expected 600")

        print(
            "OPERATOR: allow any authorization popup needed by the two concurrent dispatchers.",
            flush=True,
        )
        with PopupCounter(env) as counter:
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                futures = [
                    pool.submit(dispatch, env, "desktop_observe", {"include_image": True})
                    for _ in range(2)
                ]
                outcomes = [future.result() for future in futures]
            popup = counter.report()
        for index, outcome in enumerate(outcomes, 1):
            require_success(outcome, f"concurrent dispatch {index}")
        if popup["supported"] and popup["max_visible"] > 1:
            raise AcceptanceError(f"concurrent dispatch exposed {popup['max_visible']} simultaneous authorization popups")
        report["phases"]["concurrent_dispatch"] = {
            "outcomes": outcomes, "popup_count": popup,
        }

        stopped = blocked_stop(env)
        report["phases"]["blocked_capture_stop"] = stopped

        for phase in report["phases"].values():
            popup = phase.get("popup_count") if isinstance(phase, dict) else None
            if popup and popup.get("limitation"):
                report["popup_limitations"].append(popup["limitation"])
            outcomes = phase.get("outcomes", []) if isinstance(phase, dict) else []
            for outcome in outcomes:
                popup = outcome.get("popup_count")
                if popup and popup.get("limitation"):
                    report["popup_limitations"].append(popup["limitation"])
        report["status"] = "PASS"
        print(json.dumps(report, indent=2))
    except Exception:
        report["status"] = "FAIL"
        report["error"] = traceback_format()
        print(json.dumps(report, indent=2), file=sys.stderr)
        raise
    finally:
        subprocess.run([BIN, "record", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        subprocess.run([BIN, "daemon", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        if args.keep:
            print(f"preserved isolated directories: {root}", file=sys.stderr)
        else:
            shutil.rmtree(root, ignore_errors=True)


def traceback_format():
    import traceback
    return traceback.format_exc()


if __name__ == "__main__":
    try:
        main()
    except (AcceptanceError, subprocess.SubprocessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
