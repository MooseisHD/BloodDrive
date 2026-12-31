#!/usr/bin/env python3
"""Disposable-X11 emergency-stop stress for the current BloodDrive binary."""
import hashlib
import json
import math
import os
import statistics
import subprocess
import sys
import tempfile
import time
import shutil

BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
CYCLES = int(os.environ.get("BLOODDRIVE_STOP_CYCLES", "100"))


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


def main():
    root = tempfile.mkdtemp(prefix="blooddrive-stop-stress-")
    display, reservation = free_display()
    xvfb = subprocess.Popen(
        ["Xvfb", display, "-screen", "0", "1280x720x24", "-noreset"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
    )
    env = os.environ.copy()
    env["DISPLAY"] = display
    env["XDG_SESSION_TYPE"] = "x11"
    env["HOME"] = os.path.join(root, "home")
    env["XDG_DATA_HOME"] = os.path.join(root, "data")
    env["XDG_CONFIG_HOME"] = os.path.join(root, "config")
    env["XDG_RUNTIME_DIR"] = os.path.join(root, "runtime")
    for directory in (env["HOME"], env["XDG_DATA_HOME"], env["XDG_CONFIG_HOME"], env["XDG_RUNTIME_DIR"]):
        os.makedirs(directory, exist_ok=True)
    os.chmod(env["XDG_RUNTIME_DIR"], 0o700)
    try:
        socket = f"/tmp/.X11-unix/X{display[1:]}"
        for _ in range(100):
            if os.path.exists(socket):
                break
            if xvfb.poll() is not None:
                detail = xvfb.stderr.read().decode(errors="replace")
                raise RuntimeError(f"Xvfb exited before creating its socket: {detail}")
            time.sleep(0.02)
        else:
            raise RuntimeError("Xvfb socket did not appear")

        debug = os.environ.get("BLOODDRIVE_STOP_DEBUG") == "1"
        proc = subprocess.Popen(
            [BIN, "mcp"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE if debug else subprocess.DEVNULL,
            text=True,
            bufsize=1,
            env=env,
        )
        next_id = 0

        def request(method, params=None):
            nonlocal next_id
            next_id += 1
            request_id = next_id
            message = {"jsonrpc": "2.0", "id": request_id, "method": method}
            if params is not None:
                message["params"] = params
            proc.stdin.write(json.dumps(message) + "\n")
            proc.stdin.flush()
            while True:
                line = proc.stdout.readline()
                if not line:
                    detail = proc.stderr.read() if debug else ""
                    raise RuntimeError(f"MCP exited while waiting for {request_id}: {detail}")
                response = json.loads(line)
                if response.get("id") == request_id:
                    return response

        def call(name, arguments=None):
            response = request(
                "tools/call",
                {"name": name, "arguments": arguments or {}},
            )
            if "error" in response:
                return response["error"]
            result = response.get("result", {})
            text = " ".join(
                item.get("text", "") for item in result.get("content", [])
            )
            return {
                "isError": bool(result.get("isError")),
                "text": text,
                "raw": result,
            }

        request(
            "initialize",
            {
                "protocolVersion": "2024-11-05",
                "capabilities": {},
                "clientInfo": {"name": "blooddrive-stop-stress", "version": "1"},
            },
        )
        proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
        proc.stdin.flush()

        latencies = []
        refused = 0
        capture_cancel = os.environ.get("BLOODDRIVE_CAPTURE_CANCEL") == "1"
        for cycle in range(1, CYCLES + 1):
            if capture_cancel:
                # Queue a real observation immediately before Stop. The MCP
                # server handles it synchronously, so Stop arrives while this
                # capture is in flight from the client's perspective.
                next_id += 1
                proc.stdin.write(json.dumps({
                    "jsonrpc": "2.0", "id": next_id, "method": "tools/call",
                    "params": {"name": "desktop_observe", "arguments": {"include_image": False}},
                }) + "\n")
                proc.stdin.flush()
            began = time.perf_counter_ns()
            stopped = call("session_stop", {"command_id": f"stop-stress-{cycle}"})
            latencies.append((time.perf_counter_ns() - began) / 1_000_000)
            if isinstance(stopped, dict) and "code" in stopped:
                raise RuntimeError(f"cycle {cycle}: session_stop RPC error: {stopped}")
            if stopped.get("isError"):
                raise RuntimeError(f"cycle {cycle}: session_stop refused: {stopped}")

            attempts = [
                ("click", {"x": 0.5, "y": 0.5, "button": "left", "count": 1}),
                ("move_cursor", {"x": 0.25, "y": 0.25}),
                ("type_text", {"text": "disposable stop stress"}),
                ("desktop_act", {"type": "drag", "from": {"x": 0.1, "y": 0.1}, "to": {"x": 0.2, "y": 0.2}, "button": "left"}),
                ("scroll", {"x": 0.5, "y": 0.5, "delta": 1}),
            ]
            for name, arguments in attempts:
                outcome = call(name, arguments)
                if isinstance(outcome, dict) and "code" in outcome:
                    refused += 1
                    continue
                if not outcome.get("isError"):
                    raise RuntimeError(
                        f"cycle {cycle}: {name} executed while stopped: {outcome}"
                    )
                refused += 1

            if os.environ.get("BLOODDRIVE_FAST_RESUME") == "1":
                control_path = os.path.join(env["XDG_DATA_HOME"], "blooddrive", "run", "control")
                with open(control_path, "w", encoding="utf-8") as control:
                    control.write("resume")
            else:
                resumed = subprocess.run(
                    [BIN, "session", "resume"],
                    env=env,
                    stdout=subprocess.PIPE,
                    stderr=subprocess.PIPE,
                    text=True,
                    timeout=10,
                )
                if resumed.returncode != 0:
                    raise RuntimeError(
                        f"cycle {cycle}: local resume failed: {resumed.stdout} {resumed.stderr}"
                    )

        proc.stdin.close()
        proc.wait(timeout=10)
        ordered = sorted(latencies)
        p95 = ordered[min(len(ordered) - 1, math.ceil(len(ordered) * 0.95) - 1)]
        report_path = os.environ.get("BLOODDRIVE_STOP_REPORT")
        if report_path:
            revision = subprocess.check_output(
                ["git", "rev-parse", "HEAD"],
                cwd=os.path.abspath(os.path.join(os.path.dirname(__file__), "..")),
                text=True,
            ).strip()
            report = {
                "revision": revision,
                "binary_sha256": hashlib.sha256(open(BIN, "rb").read()).hexdigest(),
                "cycles": CYCLES,
                "refused": refused,
                "capture_cancel": capture_cancel,
                "samples_ms": latencies,
                "p50_ms": statistics.median(latencies),
                "p95_ms": p95,
                "max_ms": max(latencies),
                "mean_ms": statistics.mean(latencies),
            }
            with open(report_path, "w", encoding="utf-8") as report_file:
                json.dump(report, report_file, indent=2)
        print(
            f"PASS {CYCLES}/{CYCLES} stop/resume cycles; {refused}/{CYCLES * 5} mutations refused"
        )
        if capture_cancel:
            print(f"PASS {CYCLES}/{CYCLES} capture cancellation cycles")
        print(
            f"session_stop ms: p50={statistics.median(latencies):.3f} "
            f"p95~={p95:.3f} max={max(latencies):.3f}"
        )
        print(f"disposable Xvfb display={display}; no real desktop mutation expected")
        p95_limit = float(os.environ.get("BLOODDRIVE_STOP_P95_MAX_MS", "0"))
        max_limit = float(os.environ.get("BLOODDRIVE_STOP_MAX_MS", "0"))
        if p95_limit > 0 and p95 > p95_limit:
            raise RuntimeError(f"stop p95 {p95:.3f} ms exceeds {p95_limit:.3f} ms")
        if max_limit > 0 and max(latencies) > max_limit:
            raise RuntimeError(f"stop maximum {max(latencies):.3f} ms exceeds {max_limit:.3f} ms")
    finally:
        if "proc" in locals() and proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=5)
        xvfb.terminate()
        xvfb.wait(timeout=5)
        if os.path.exists(reservation):
            os.unlink(reservation)
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise
