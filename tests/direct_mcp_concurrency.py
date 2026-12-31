#!/usr/bin/env python3
"""Concurrent direct-MCP initialization and transactional state regression.

Run with the repository release binary. The script creates its own disposable
X11 server and temporary HOME; it never writes the real emergency-stop latch.
"""
import json
import os
import shutil
import subprocess
import tempfile
import time

BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive"))
)


def free_display():
    for number in range(97, 1000):
        reservation = f"/tmp/.blooddrive-xvfb-{number}.lock"
        try:
            fd = os.open(reservation, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            continue
        os.close(fd)
        if not os.path.exists(f"/tmp/.X11-unix/X{number}") and not os.path.exists(f"/tmp/.X{number}-lock"):
            return f":{number}", reservation
        os.unlink(reservation)
    raise RuntimeError("no free Xvfb display")


def messages(request_id):
    return [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
            "protocolVersion": "2025-11-25", "capabilities": {},
            "clientInfo": {"name": "direct-concurrent", "version": "1"}}},
        {"jsonrpc": "2.0", "method": "notifications/initialized"},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": "desktop_observe", "arguments": {
                "include_image": False, "full_desktop": False, "request_id": request_id}}},
    ]


def start(env, request_id):
    process = subprocess.Popen(
        [BIN, "--session", "x11", "mcp", "--headless"],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, env=env,
    )
    process.stdin.write("".join(json.dumps(message) + "\n" for message in messages(request_id)))
    process.stdin.flush()
    return process


def main():
    root = tempfile.mkdtemp(prefix="blooddrive-direct-concurrent-", dir=os.environ.get("TMPDIR"))
    display, reservation = free_display()
    xvfb = subprocess.Popen(
        ["Xvfb", display, "-screen", "0", "1280x720x24", "-noreset"],
        stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
    )
    env = os.environ.copy()
    env.pop("BLOODDRIVE_MCP_STATE_PATH", None)
    env.pop("WAYLAND_DISPLAY", None)
    env.update({
        "DISPLAY": display, "XDG_SESSION_TYPE": "x11",
        "HOME": os.path.join(root, "home"),
        "XDG_DATA_HOME": os.path.join(root, "data"),
        "XDG_CONFIG_HOME": os.path.join(root, "config"),
        "XDG_RUNTIME_DIR": os.path.join(root, "runtime"),
    })
    for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
        os.makedirs(env[key], exist_ok=True)
    os.chmod(env["XDG_RUNTIME_DIR"], 0o700)
    first = second = None
    try:
        socket = f"/tmp/.X11-unix/X{display[1:]}"
        for _ in range(100):
            if os.path.exists(socket):
                break
            if xvfb.poll() is not None:
                raise RuntimeError("Xvfb exited before creating its socket")
            time.sleep(0.02)
        else:
            raise RuntimeError("Xvfb socket did not appear")

        first = start(env, "state-A")
        time.sleep(0.05)
        second = start(env, "state-B")
        second.stdin.close()
        started = time.monotonic()
        second_out, second_err = second.communicate(timeout=45)
        elapsed = time.monotonic() - started
        first_running = first.poll() is None
        first.stdin.close()
        first_out, first_err = first.communicate(timeout=45)

        state = os.path.join(env["HOME"], ".local", "share", "blooddrive", "run", "mcp-server-state.json")
        with open(state, encoding="utf-8") as handle:
            data = json.load(handle)
        request_ids = [row.get("request_id") for row in data.get("delivered_observations", [])]
        report = {
            "second_init_and_call_seconds": elapsed,
            "first_running_after_second_exit": first_running,
            "first_rc": first.returncode,
            "second_rc": second.returncode,
            "request_ids": request_ids,
            "first_stderr": first_err,
            "second_stderr": second_err,
        }
        print(json.dumps(report, indent=2))
        if first.returncode or second.returncode or not first_running or not {"state-A", "state-B"}.issubset(set(request_ids)):
            raise SystemExit(1)
    finally:
        for process in (first, second):
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
        subprocess.run([BIN, "daemon", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=15)
        xvfb.terminate()
        try:
            xvfb.wait(timeout=5)
        except subprocess.TimeoutExpired:
            xvfb.kill()
        try:
            os.unlink(reservation)
        except FileNotFoundError:
            pass
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    main()
