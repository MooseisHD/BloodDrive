#!/usr/bin/env python3
"""Supervised disposable-X11 mixed-workload soak for the current release."""
import concurrent.futures
import json
import os
import shutil
import subprocess
import tempfile
import time

BIN = os.environ.get("BLOODDRIVE_TEST_BINARY", os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")))
DURATION = float(os.environ.get("BLOODDRIVE_SOAK_SECONDS", "120"))
ROOT = tempfile.mkdtemp(prefix="blooddrive-mixed-soak-", dir="/tmp/opencode")
ENV = os.environ.copy()
ENV.update({
    "HOME": os.path.join(ROOT, "home"), "XDG_DATA_HOME": os.path.join(ROOT, "data"),
    "XDG_CONFIG_HOME": os.path.join(ROOT, "config"), "XDG_RUNTIME_DIR": os.path.join(ROOT, "runtime"),
    "XDG_SESSION_TYPE": "x11", "BLOODDRIVE_IDLE_TIMEOUT_MS": "200",
})
ENV.pop("WAYLAND_DISPLAY", None)
for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
    os.makedirs(ENV[key], exist_ok=True)
os.chmod(ENV["XDG_RUNTIME_DIR"], 0o700)
EVIDENCE = f"/tmp/opencode/blooddrive-mixed-soak-{os.getpid()}.jsonl"


def message(request_id, name, arguments=None):
    return {"jsonrpc": "2.0", "id": request_id, "method": "tools/call",
            "params": {"name": name, "arguments": arguments or {}}}


def initialize():
    return {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {
        "protocolVersion": "2025-11-25", "capabilities": {},
        "clientInfo": {"name": "mixed-soak", "version": "1"}}}


def dispatch(name, arguments=None):
    messages = [initialize(), {"jsonrpc": "2.0", "method": "notifications/initialized"},
                message(2, name, arguments)]
    result = subprocess.run([BIN, "mcp-dispatch"], input="".join(json.dumps(m) + "\n" for m in messages),
                            text=True, capture_output=True, timeout=90, env=ENV)
    if result.returncode != 0:
        raise RuntimeError(result.stderr)
    frames = [json.loads(line) for line in result.stdout.splitlines() if line.strip()]
    reply = next(frame for frame in frames if frame.get("id") == 2)
    if "error" in reply:
        raise RuntimeError(reply["error"])
    result = reply.get("result", {})
    if result.get("isError"):
        raise RuntimeError(result)
    return result


def resource_sample():
    """Sample only processes carrying this soak's isolated runtime directory."""
    rss = 0
    fds = 0
    workers = 0
    processes = []
    runtime_marker = f"XDG_RUNTIME_DIR={ENV['XDG_RUNTIME_DIR']}".encode()
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            cmd = open(f"/proc/{name}/cmdline", "rb").read().replace(b"\0", b" ")
            if b"blooddrive" not in cmd:
                continue
            environ = open(f"/proc/{name}/environ", "rb").read().split(b"\0")
            if runtime_marker not in environ:
                continue
            status = open(f"/proc/{name}/status").read()
            process_rss = 0
            for line in status.splitlines():
                if line.startswith("VmRSS:"):
                    process_rss = int(line.split()[1])
                    break
            process_fds = len(os.listdir(f"/proc/{name}/fd"))
            is_worker = any(token in cmd for token in (b"daemon run", b"watch-worker", b"record-worker", b"voice-watch"))
            rss += process_rss
            fds += process_fds
            if is_worker:
                workers += 1
            processes.append({
                "pid": int(name),
                "rss_kib": process_rss,
                "fds": process_fds,
                "worker": is_worker,
                "cmd": cmd.decode("utf-8", "replace").strip(),
            })
        except (FileNotFoundError, PermissionError, ProcessLookupError):
            continue
    return {"rss_kib": rss, "fds": fds, "workers": workers, "processes": processes}


def main():
    failures = []
    samples = []
    baseline = resource_sample()
    deadline = time.monotonic() + DURATION
    cycle = 0
    try:
        while time.monotonic() < deadline:
            cycle += 1
            try:
                dispatch("desktop_observe", {"include_image": False})
                dispatch("screen_capture", {"full_desktop": True})
                dispatch("get_active_window")
                dispatch("move_cursor", {"x": 0.5, "y": 0.5})
                if cycle % 5 == 0:
                    dispatch("watch_start")
                    dispatch("watch_status")
                    dispatch("watch_stop")
                if cycle % 7 == 0:
                    dispatch("recording_start")
                    time.sleep(0.65)
                    dispatch("recording_status")
                    dispatch("recording_stop")
                if cycle % 11 == 0:
                    dispatch("session_stop")
                    resumed = subprocess.run([BIN, "session", "resume"], env=ENV,
                                             stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                             text=True, timeout=10)
                    if resumed.returncode != 0:
                        raise RuntimeError(f"local resume failed: {resumed.stdout} {resumed.stderr}")
                if cycle % 13 == 0:
                    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                        list(pool.map(lambda _: dispatch("get_active_window"), range(2)))
                if cycle % 17 == 0:
                    hud = subprocess.Popen([BIN, "hud"], env=ENV, stdout=subprocess.DEVNULL,
                                           stderr=subprocess.DEVNULL)
                    time.sleep(0.25)
                    hud.terminate()
                    hud.wait(timeout=5)
                samples.append({"cycle": cycle, "time": time.monotonic(), **resource_sample()})
            except Exception as error:  # keep the soak supervised and report every failure
                failures.append({"cycle": cycle, "error": str(error)})
            time.sleep(0.05)
    finally:
        subprocess.run([BIN, "record", "stop"], env=ENV, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=15)
        subprocess.run([BIN, "daemon", "stop"], env=ENV, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=15)
        final = resource_sample()
        with open(EVIDENCE, "w", encoding="utf-8") as output:
            for sample in samples:
                output.write(json.dumps(sample) + "\n")
        summary = {"cycles": cycle, "failures": failures, "samples": len(samples),
                   "max_rss_kib": max((s["rss_kib"] for s in samples), default=0),
                   "max_fds": max((s["fds"] for s in samples), default=0),
                   "max_workers": max((s["workers"] for s in samples), default=0),
                   "baseline": baseline,
                   "final": final,
                   "returned_to_baseline": final["rss_kib"] == baseline["rss_kib"] and
                                           final["fds"] == baseline["fds"] and
                                           final["workers"] == baseline["workers"],
                   "evidence": EVIDENCE}
        with open(EVIDENCE + ".summary.json", "w", encoding="utf-8") as output:
            json.dump(summary, output, indent=2)
        shutil.rmtree(ROOT, ignore_errors=True)
    print(json.dumps(summary, indent=2))
    if failures:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
