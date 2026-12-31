#!/usr/bin/env python3
"""On-demand MCP/daemon smoke tests using a disposable X11 display."""
import concurrent.futures
import json
import os
import shutil
import subprocess
import tempfile
import time

BIN = os.environ.get("BLOODDRIVE_TEST_BINARY", os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")))
ROOT = tempfile.mkdtemp(prefix="blooddrive-on-demand-smoke-", dir="/tmp/opencode")
ENV = os.environ.copy()
ENV.update({
    "HOME": os.path.join(ROOT, "home"),
    "XDG_DATA_HOME": os.path.join(ROOT, "data"),
    "XDG_CONFIG_HOME": os.path.join(ROOT, "config"),
    "XDG_RUNTIME_DIR": os.path.join(ROOT, "runtime"),
    "XDG_SESSION_TYPE": "x11",
    "BLOODDRIVE_IDLE_TIMEOUT_MS": "200",
})
ENV.pop("WAYLAND_DISPLAY", None)
for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
    os.makedirs(ENV[key], exist_ok=True)
os.chmod(ENV["XDG_RUNTIME_DIR"], 0o700)
MARKER = os.path.join(ENV["XDG_DATA_HOME"], "blooddrive", "run", "daemon.json")
BASELINE_FULL_MCP = set()


def initialize(request_id=1):
    return {"jsonrpc": "2.0", "id": request_id, "method": "initialize", "params": {
        "protocolVersion": "2025-11-25", "capabilities": {},
        "clientInfo": {"name": "on-demand-smoke", "version": "1"},
    }}


def call(request_id, name, arguments=None):
    return {"jsonrpc": "2.0", "id": request_id, "method": "tools/call",
            "params": {"name": name, "arguments": arguments or {}}}


def dispatch(messages, allow_error_ids=()):
    payload = "".join(json.dumps(message) + "\n" for message in messages)
    result = subprocess.run([BIN, "mcp-dispatch"], input=payload, text=True,
                            capture_output=True, timeout=90, env=ENV)
    if result.returncode != 0:
        raise RuntimeError(result.stderr)
    frames = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    replies = {frame.get("id"): frame for frame in frames if "id" in frame}
    for request_id in (2, 3, 4):
        if request_id in replies and request_id not in allow_error_ids and "error" in replies[request_id]:
            raise RuntimeError(replies[request_id]["error"])
    return replies


def wait_for_daemon_exit():
    deadline = time.time() + 8
    while os.path.exists(MARKER) and time.time() < deadline:
        time.sleep(0.1)
    if os.path.exists(MARKER):
        raise RuntimeError("on-demand daemon did not exit after idle timeout")


def full_mcp_processes():
    found = []
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            parts = open(f"/proc/{name}/cmdline", "rb").read().split(b"\0")
        except (FileNotFoundError, PermissionError):
            continue
        if len(parts) >= 2 and parts[0] == BIN.encode() and parts[1] == b"mcp":
            try:
                status = open(f"/proc/{name}/status").read()
                ppid = next(line.split()[1] for line in status.splitlines() if line.startswith("PPid:"))
                parent_cmd = open(f"/proc/{ppid}/cmdline", "rb").read()
                if b"mcp-dispatch" in parent_cmd:
                    continue
            except (FileNotFoundError, PermissionError, StopIteration):
                continue
            found.append(int(name))
    return set(found)


def main():
    global BASELINE_FULL_MCP
    BASELINE_FULL_MCP = full_mcp_processes()
    try:
        # Catalog discovery is lightweight and creates no resident daemon.
        replies = dispatch([
            initialize(), {"jsonrpc": "2.0", "id": 2, "method": "tools/list", "params": {}}
        ])
        tools = replies[2]["result"]["tools"]
        assert len(tools) == 21
        assert not os.path.exists(MARKER)
        assert not (full_mcp_processes() - BASELINE_FULL_MCP)

        # A real desktop operation starts and reaps one full server.
        replies = dispatch([initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                            call(2, "get_active_window")])
        assert "result" in replies[2]
        assert not (full_mcp_processes() - BASELINE_FULL_MCP)

        # Deliberate Watch work starts on demand and stops cleanly at idle.
        dispatch([initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                  call(2, "watch_start"), call(3, "watch_status"), call(4, "watch_stop")])
        wait_for_daemon_exit()
        # Idle cleanup releases the latch so the next explicit operation works.
        dispatch([initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                  call(2, "move_cursor", {"x": 0.5, "y": 0.5})])

        # Emergency Stop does not replay Watch or reopen the daemon afterward.
        dispatch([initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                  call(2, "watch_start"), call(3, "session_stop")])
        wait_for_daemon_exit()
        dispatch([initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                  call(2, "watch_status")], allow_error_ids=(2,))
        assert not os.path.exists(MARKER)
        control_path = os.path.join(ENV["XDG_DATA_HOME"], "blooddrive", "run", "control")
        assert open(control_path, encoding="utf-8").read().strip() == "stop"

        # Concurrent dispatchers serialize full-server execution and both finish.
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            futures = [pool.submit(dispatch, [initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                                               call(2, "get_active_window")]) for _ in range(2)]
            for future in futures:
                assert "result" in future.result()[2]
        assert not (full_mcp_processes() - BASELINE_FULL_MCP)
        print("PASS catalog-only startup, real on-demand calls, Watch idle cleanup, Stop non-respawn, concurrent dispatch")
    finally:
        subprocess.run([BIN, "daemon", "stop"], env=ENV, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        shutil.rmtree(ROOT, ignore_errors=True)


if __name__ == "__main__":
    main()
