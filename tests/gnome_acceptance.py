#!/usr/bin/env python3
"""Live GNOME three-monitor capture, pointer, drag and editor acceptance test.

Connectors and geometry are discovered from Mutter; DP-5 is reported as present
or absent but is never assumed. Use --require-monitor DP-5 when DP-5 is required
hardware. The current DP-2/DP-3/HDMI-2 topology needs no hard-coded output list.

The script mutates only the live pointer and disposable editor files. It starts
and stops only its own BloodDrive daemon. Set BLOODDRIVE_TEST_BINARY to a binary
built from the sources under test. This script is intentionally not run by the
packaging checks because it requires an unlocked GNOME Wayland session.
"""
import argparse
import base64
import concurrent.futures
from io import BytesIO
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time

import dbus
from PIL import Image, ImageChops


BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
DISPLAY_CONFIG = "org.gnome.Mutter.DisplayConfig"
DISPLAY_CONFIG_PATH = "/org/gnome/Mutter/DisplayConfig"
CURRENT_TIMEOUT = 120.0


class AcceptanceError(RuntimeError):
    pass


def run(env, args, timeout=30, check=True):
    result = subprocess.run(args, env=env, text=True, capture_output=True, timeout=timeout)
    if check and result.returncode != 0:
        raise AcceptanceError(
            f"command failed ({result.returncode}): {' '.join(args)}\n{result.stdout}\n{result.stderr}"
        )
    return result


def isolated_environment(root):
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
    # Operator approval can take longer than the production 30 s observation
    # TTL. Keep this isolated acceptance profile valid for the whole run.
    config_dir = Path(env["XDG_CONFIG_HOME"]) / "blooddrive"
    config_dir.mkdir(parents=True, exist_ok=True)
    (config_dir / "blooddrive.toml").write_text(
        "[control]\nobservation_ttl_ns = 600000000000\n", encoding="utf-8"
    )
    # Reuse the user's existing authorization when available. This keeps the
    # acceptance run isolated without forcing another consent dialog.
    original_config = Path(os.environ.get("XDG_CONFIG_HOME", str(Path.home() / ".config")))
    restore_token = original_config / "blooddrive" / "portal_restore_token"
    if restore_token.is_file():
        shutil.copy2(restore_token, config_dir / "portal_restore_token")
    if original_wayland and not os.path.isabs(original_wayland):
        env["WAYLAND_DISPLAY"] = str(Path(original_runtime) / original_wayland)
    if not env.get("WAYLAND_DISPLAY"):
        raise AcceptanceError("WAYLAND_DISPLAY is unset; live GNOME Wayland hardware is required")
    if not env.get("DBUS_SESSION_BUS_ADDRESS"):
        raise AcceptanceError("the GNOME session bus is unavailable")
    return env


def current_mode(properties):
    for _name, width, height, _refresh, _scale, _scales, props in properties:
        if bool(props.get("is-current", False)):
            return int(width), int(height)
    raise AcceptanceError("Mutter returned a connector without a current mode")


def discover_topology(env):
    try:
        bus = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
        display = bus.get_object(DISPLAY_CONFIG, DISPLAY_CONFIG_PATH)
        method = dbus.Interface(display, DISPLAY_CONFIG)
        _serial, physical, logical, layout = method.GetCurrentState()
    except Exception as error:
        raise AcceptanceError(f"cannot read GNOME DisplayConfig: {error}") from error
    # Current Mutter: 1=logical (divide by scale), 2=physical (native mode
    # dimensions). Older versions used different numbering; unknown modes fail
    # honestly instead of silently applying the wrong coordinate contract.
    layout_mode = int(layout.get("layout-mode", 1))
    if layout_mode not in (1, 2):
        raise AcceptanceError(f"unsupported Mutter layout-mode {layout_mode}")

    monitors = []
    for entry in logical:
        # GNOME 49 appends a properties dictionary after these six fields.
        x, y, scale, transform, primary, physical_entries = entry[:6]
        if not physical_entries:
            continue
        connector = str(physical_entries[0][0])
        physical_entry = next((item for item in physical if str(item[0][0]) == connector), None)
        if physical_entry is None:
            raise AcceptanceError(f"logical monitor {connector} has no physical connector record")
        width, height = current_mode(physical_entry[1])
        transform = int(transform)
        rotation = (transform & 3) * 90
        logical_width = height if rotation in (90, 270) else width
        logical_height = width if rotation in (90, 270) else height
        scale = float(scale)
        if layout_mode == 1:
            logical_width = max(1, round(logical_width / scale))
            logical_height = max(1, round(logical_height / scale))
        monitors.append({
            "id": connector,
            "vendor": str(physical_entry[0][1]),
            "model": str(physical_entry[0][2]),
            "serial": str(physical_entry[0][3]),
            "display_name": str(physical_entry[2].get("display-name", "")),
            "physical_width": width,
            "physical_height": height,
            "scale": scale,
            "transform": transform,
            "rotation_degrees": rotation,
            "flipped": bool(transform >= 4),
            "primary": bool(primary),
            "x": int(x),
            "y": int(y),
            "logical_width": logical_width,
            "logical_height": logical_height,
            "layout_mode": layout_mode,
        })
    if not monitors:
        raise AcceptanceError("GNOME reported no active outputs; missing-monitor acceptance cannot pass")
    monitors.sort(key=lambda monitor: (monitor["y"], monitor["x"], monitor["id"]))
    return monitors


def logical_bounds(monitor):
    return {
        "x": monitor["x"], "y": monitor["y"],
        "width": monitor["logical_width"], "height": monitor["logical_height"],
    }


def native_dimensions(monitor):
    if monitor["rotation_degrees"] in (90, 270):
        return monitor["physical_height"], monitor["physical_width"]
    return monitor["physical_width"], monitor["physical_height"]


def observed_bounds(observation, label):
    bounds = observation.get("source_bounds")
    if not isinstance(bounds, dict):
        raise AcceptanceError(f"{label}: observation omitted source_bounds")
    try:
        result = {key: int(bounds[key]) for key in ("x", "y", "width", "height")}
    except (KeyError, TypeError, ValueError) as error:
        raise AcceptanceError(f"{label}: malformed source_bounds {bounds}") from error
    if result["width"] <= 0 or result["height"] <= 0:
        raise AcceptanceError(f"{label}: empty source_bounds {result}")
    return result


def union_bounds(monitors, key):
    rects = [monitor[key] for monitor in monitors]
    left = min(rect["x"] for rect in rects)
    top = min(rect["y"] for rect in rects)
    right = max(rect["x"] + rect["width"] for rect in rects)
    bottom = max(rect["y"] + rect["height"] for rect in rects)
    return {"x": left, "y": top, "width": right - left, "height": bottom - top}


def point_in_bounds(point, bounds):
    return (bounds["x"] <= point[0] < bounds["x"] + bounds["width"]
            and bounds["y"] <= point[1] < bounds["y"] + bounds["height"])


def logical_to_physical(monitor, point):
    logical = logical_bounds(monitor)
    physical = monitor["physical_bounds"]
    return (
        physical["x"] + (point[0] - logical["x"]) * physical["width"] / logical["width"],
        physical["y"] + (point[1] - logical["y"]) * physical["height"] / logical["height"],
    )


def monitor_at(monitors, point, key):
    for monitor in monitors:
        bounds = logical_bounds(monitor) if key == "logical" else monitor["physical_bounds"]
        if point_in_bounds(point, bounds):
            return monitor
    return None


def decode_reply(reply, returncode=0, stderr=""):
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
                    pass
    return {
        "ok": returncode == 0 and not result.get("isError", False),
        "text": text or stderr.strip(),
        "payload": payload,
        "result": result,
        "returncode": returncode,
    }


class McpClient:
    def __init__(self, env):
        self.env = env
        self.proc = subprocess.Popen(
            [BIN, "mcp"], env=env, text=True, bufsize=1,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        self.replies = queue.Queue()
        self.stderr = []
        self.next_id = 0
        self.reader = threading.Thread(target=self._read_stdout, daemon=True)
        self.error_reader = threading.Thread(target=self._read_stderr, daemon=True)
        self.reader.start()
        self.error_reader.start()
        self.request("initialize", {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "blooddrive-gnome-acceptance", "version": "1"},
        })
        self.notify("notifications/initialized")

    def _read_stdout(self):
        try:
            for line in self.proc.stdout:
                if line.strip():
                    self.replies.put(json.loads(line))
            if self.proc.poll() is not None:
                self.replies.put({"reader_error": f"MCP stdout closed with exit {self.proc.returncode}"})
        except Exception as error:
            self.replies.put({"reader_error": str(error)})

    def _read_stderr(self):
        for line in self.proc.stderr:
            self.stderr.append(line)

    def send(self, message):
        self.proc.stdin.write(json.dumps(message) + "\n")
        self.proc.stdin.flush()

    def notify(self, method):
        self.send({"jsonrpc": "2.0", "method": method})

    def request(self, method, params=None):
        self.next_id += 1
        request_id = self.next_id
        message = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            message["params"] = params
        self.send(message)
        deadline = time.monotonic() + CURRENT_TIMEOUT
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise AcceptanceError(f"MCP request {method} timed out")
            try:
                reply = self.replies.get(timeout=remaining)
            except queue.Empty as error:
                raise AcceptanceError(f"MCP request {method} timed out") from error
            if "reader_error" in reply:
                raise AcceptanceError(f"MCP reader failed: {reply['reader_error']}")
            if reply.get("id") == request_id:
                if "error" in reply:
                    raise AcceptanceError(f"MCP {method} error: {reply['error']}")
                return reply

    def call(self, name, arguments=None):
        reply = self.request("tools/call", {"name": name, "arguments": arguments or {}})
        return decode_reply(reply, self.proc.poll() or 0, "".join(self.stderr))

    def close(self):
        if self.proc.poll() is None:
            try:
                self.proc.stdin.close()
                self.proc.wait(timeout=5)
            except (BrokenPipeError, subprocess.TimeoutExpired):
                self.proc.terminate()
                self.proc.wait(timeout=5)


def require_success(outcome, label):
    if not outcome["ok"] or not isinstance(outcome["payload"], dict):
        raise AcceptanceError(f"{label} failed honestly: {outcome['text']}")
    return outcome["payload"]


def close_enough(actual, expected, tolerance=3):
    return abs(int(actual) - int(expected)) <= tolerance


def bounds_match(actual, expected, label):
    if not isinstance(actual, dict):
        raise AcceptanceError(f"{label}: observation omitted source_bounds")
    for key in ("x", "y", "width", "height"):
        if not close_enough(actual.get(key, -999999), expected[key], 4):
            raise AcceptanceError(
                f"{label}: {key}={actual.get(key)!r}, expected {expected[key]}; bounds={actual}"
            )


def save_and_check_images(outcome, destination):
    destination.mkdir(parents=True, exist_ok=True)
    images = []
    for item in outcome["result"].get("content", []):
        if item.get("type") != "image":
            continue
        data = base64.b64decode(item["data"])
        path = destination / f"image-{len(images)}.{ 'png' if 'png' in item.get('mimeType', '') else 'jpg' }"
        path.write_bytes(data)
        with Image.open(BytesIO(data)) as image:
            image.load()
            rgb = image.convert("RGB")
            nonblack = ImageChops.difference(rgb, Image.new("RGB", rgb.size, (0, 0, 0))).getbbox() is not None
            images.append({
                "path": str(path), "width": image.width, "height": image.height,
                "format": image.format, "nonblack": nonblack,
            })
    if not images:
        raise AcceptanceError("capture succeeded without an image payload; raster verification was not performed")
    if any(not image["nonblack"] for image in images):
        raise AcceptanceError(f"capture returned an all-black image: {images}")
    return images


class Acceptance:
    def __init__(self, env, root, timeout):
        self.env = env
        self.root = root
        self.timeout = timeout
        self.request_counter = 100
        self.action_counter = 0
        self.client = McpClient(env)
        self.editors = []

    def request_id(self):
        self.request_counter += 1
        return str(self.request_counter)

    def observe(self, monitor=None, full=False, image=True):
        arguments = {
            "include_image": image,
            "full_desktop": full,
            "request_id": self.request_id(),
        }
        if monitor:
            arguments["monitor_id"] = monitor
        outcome = self.client.call("desktop_observe", arguments)
        return require_success(outcome, f"desktop_observe monitor={monitor} full={full}"), outcome

    def act(self, observation, arguments):
        self.action_counter += 1
        arguments = dict(arguments)
        arguments.update({
            "observation_id": observation["observation_id"],
            "source_observation_id": observation["observation_id"],
            "request_id": observation.get("request_id") or self.request_id(),
            "command_id": f"gnome-acceptance-{self.action_counter}",
            "return_observation": False,
        })
        outcome = self.client.call("desktop_act", arguments)
        if not outcome["ok"]:
            raise AcceptanceError(f"desktop_act {arguments['type']} failed: {outcome['text']}")
        return outcome

    def point(self, bounds, x, y):
        return {
            "x": (x - bounds["x"]) / bounds["width"],
            "y": (y - bounds["y"]) / bounds["height"],
        }

    def verify_pointer(self, monitor, target):
        deadline = time.monotonic() + self.timeout
        last = None
        physical = monitor["physical_bounds"]
        while time.monotonic() < deadline:
            observation, _outcome = self.observe(monitor["id"], image=False)
            last = observation
            px, py = observation.get("pointer_x"), observation.get("pointer_y")
            if px is not None and py is not None:
                tolerance = max(4, round(2 * monitor["scale"]))
                if (abs(px - target[0]) <= tolerance and abs(py - target[1]) <= tolerance
                        and point_in_bounds((px, py), physical)):
                    return {
                        "monitor": monitor["id"], "coordinate_space": "observed-physical",
                        "target": target, "pointer": [px, py],
                    }
            time.sleep(0.2)
        raise AcceptanceError(f"pointer did not reach {target} on {monitor['id']}: {last}")

    def move_and_drag(self, monitor, full_observation):
        bounds = observed_bounds(full_observation, "full input observation")
        physical = monitor["physical_bounds"]
        start = (physical["x"] + physical["width"] * 0.3,
                 physical["y"] + physical["height"] * 0.4)
        end = (physical["x"] + physical["width"] * 0.7,
               physical["y"] + physical["height"] * 0.6)
        self.act(full_observation, {"type": "move", **self.point(bounds, *start)})
        self.act(full_observation, {
            "type": "drag", "button": "left",
            "from": self.point(bounds, *start), "to": self.point(bounds, *end),
        })
        pointer = self.verify_pointer(monitor, end)
        return {"start": start, "end": end, "coordinate_space": "observed-physical", "pointer": pointer}

    def active_window(self):
        outcome = self.client.call("get_active_window")
        return require_success(outcome, "get_active_window")

    def wait_window(self, required_text, timeout=15):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            last = self.active_window()
            identity = f"{last.get('title', '')} {last.get('app') or ''}".lower()
            if last.get("bounds") and required_text.lower() in identity:
                return last
            time.sleep(0.2)
        raise AcceptanceError(f"editor window '{required_text}' was not exposed: {last}")

    def fresh_full_metadata(self):
        observation, _outcome = self.observe(full=True, image=False)
        actual = observed_bounds(observation, "fresh full observation")
        bounds_match(actual, self.expected_full, "fresh full observation")
        return observation

    def window_coordinate_space(self, bounds):
        center = (bounds["x"] + bounds["width"] / 2, bounds["y"] + bounds["height"] / 2)
        # AT-SPI normally supplies logical coordinates. If that contract does
        # not intersect any Mutter output, accept an explicitly physical grid.
        if monitor_at(self.monitors, center, "logical") is not None:
            return "logical-atspi"
        if monitor_at(self.monitors, center, "physical") is not None:
            return "physical"
        raise AcceptanceError(f"AT-SPI window bounds match neither topology: {bounds}")

    def window_monitor(self, bounds, space):
        center = (bounds["x"] + bounds["width"] / 2, bounds["y"] + bounds["height"] / 2)
        key = "logical" if space == "logical-atspi" else "physical"
        monitor = monitor_at(self.monitors, center, key)
        if monitor is None:
            raise AcceptanceError(f"window center is outside every {key} monitor: {bounds}")
        return monitor

    def window_point(self, monitor, point, space):
        if space == "logical-atspi":
            return logical_to_physical(monitor, point)
        return point

    def window_center_on_monitor(self, bounds, monitor, space):
        center = (bounds["x"] + bounds["width"] / 2, bounds["y"] + bounds["height"] / 2)
        target = logical_bounds(monitor) if space == "logical-atspi" else monitor["physical_bounds"]
        return point_in_bounds(center, target)

    def editor_on_monitor(self, monitor):
        if shutil.which("gnome-text-editor") is None:
            return {"status": "SKIP", "reason": "gnome-text-editor is not installed"}
        marker = f"blooddrive-{monitor['id']}-{time.time_ns()}"
        path = self.root / "editors" / f"{monitor['id']}.txt"
        path.parent.mkdir(parents=True, exist_ok=True)
        proc = subprocess.Popen(
            ["gnome-text-editor", "--new-window", str(path)], env=self.env,
            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        )
        self.editors.append(proc)
        window = self.wait_window(monitor["id"])
        before = window["bounds"]
        space = self.window_coordinate_space(before)
        source_monitor = self.window_monitor(before, space)
        full = self.fresh_full_metadata()
        bounds = observed_bounds(full, "editor drag observation")
        # AT-SPI title-bar coordinates are translated to the observed capture
        # grid before normalized desktop_act coordinates are computed.
        logical_start = (before["x"] + before["width"] / 2, before["y"] + min(20, before["height"] / 4))
        start = self.window_point(source_monitor, logical_start, space)
        target_bounds = monitor["physical_bounds"]
        target = (target_bounds["x"] + target_bounds["width"] / 2,
                  target_bounds["y"] + target_bounds["height"] / 2)
        self.act(full, {
            "type": "drag", "button": "left",
            "from": self.point(bounds, *start), "to": self.point(bounds, *target),
        })
        deadline = time.monotonic() + 15
        moved = None
        while time.monotonic() < deadline:
            moved = self.active_window().get("bounds")
            if moved and self.window_center_on_monitor(moved, monitor, space):
                break
            time.sleep(0.2)
        else:
            raise AcceptanceError(f"editor drag did not place window on {monitor['id']}: {moved}")

        full = self.fresh_full_metadata()
        bounds = observed_bounds(full, "editor content observation")
        logical_content = (moved["x"] + moved["width"] / 2, moved["y"] + moved["height"] / 2)
        content = self.window_point(monitor, logical_content, space)
        self.act(full, {"type": "click", "button": "left", "count": 1, **self.point(bounds, *content)})
        self.act(full, {"type": "text", "text": marker})
        self.act(full, {"type": "key", "keys": ["ctrl", "s"]})
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline:
            if path.exists() and marker in path.read_text(encoding="utf-8", errors="replace"):
                break
            time.sleep(0.2)
        else:
            raise AcceptanceError(f"editor did not save the typed marker on {monitor['id']}: {path}")
        self.act(self.fresh_full_metadata(), {"type": "key", "keys": ["ctrl", "q"]})
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait(timeout=5)
        return {
            "status": "PASS", "monitor": monitor["id"], "marker": marker,
            "file": str(path), "window_coordinate_space": space,
            "window_before": before, "window_after": moved,
        }

    def close(self):
        for proc in self.editors:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
        self.client.close()


def portal_capabilities(env):
    try:
        bus = dbus.bus.BusConnection(env["DBUS_SESSION_BUS_ADDRESS"])
        portal = bus.get_object("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop")
        props = dbus.Interface(portal, "org.freedesktop.DBus.Properties")
        sources = int(props.Get("org.freedesktop.portal.ScreenCast", "AvailableSourceTypes"))
        devices = int(props.Get("org.freedesktop.portal.RemoteDesktop", "AvailableDeviceTypes"))
        return {"screen_cast": bool(sources & 1), "remote_desktop": bool(devices & 3)}
    except Exception as error:
        raise AcceptanceError(f"GNOME portal interfaces unavailable: {error}") from error


def main():
    global CURRENT_TIMEOUT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--require-monitor", action="append", default=[], help="connector that must be connected; repeatable")
    parser.add_argument("--min-monitors", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--no-editors", action="store_true")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    CURRENT_TIMEOUT = args.timeout
    root = Path(tempfile.mkdtemp(prefix="blooddrive-gnome-acceptance-", dir="/tmp/opencode"))
    env = isolated_environment(root)
    report = {
        "binary": BIN, "status": "RUNNING", "topology": [], "checks": {},
        "skips": [], "dp5": "not inspected",
    }
    acceptance = None
    try:
        monitors = discover_topology(env)
        report["topology"] = monitors
        present = {monitor["id"] for monitor in monitors}
        report["dp5"] = "present" if "DP-5" in present else "absent; not assumed or fabricated"
        missing = [name for name in args.require_monitor if name not in present]
        if missing:
            raise AcceptanceError(f"required monitor(s) not connected: {', '.join(missing)}; actual={sorted(present)}")
        if len(monitors) < args.min_monitors:
            raise AcceptanceError(f"expected at least {args.min_monitors} outputs, discovered {len(monitors)}: {sorted(present)}")
        report["checks"]["portal"] = portal_capabilities(env)
        if not all(report["checks"]["portal"].values()):
            raise AcceptanceError(f"required GNOME portal interfaces unavailable: {report['checks']['portal']}")

        run(env, [BIN, "daemon", "start"], timeout=20)
        acceptance = Acceptance(env, root, args.timeout)
        acceptance.monitors = monitors
        report["layout_mode"] = monitors[0]["layout_mode"]

        print("OPERATOR: allow the GNOME authorization popup for the first full-desktop capture.", flush=True)
        with concurrent.futures.ThreadPoolExecutor(max_workers=1) as pool:
            future = pool.submit(acceptance.observe, None, True, True)
            full, full_outcome = future.result(timeout=args.timeout + 5)
        observed_bounds(full, "authorization full desktop")
        report["checks"]["authorization_capture"] = {
            "observation": full,
            "images": save_and_check_images(full_outcome, root / "captures" / "authorization"),
        }

        for monitor in monitors:
            observation, outcome = acceptance.observe(monitor["id"], image=True)
            if observation.get("monitor") != monitor["id"]:
                raise AcceptanceError(
                    f"monitor {monitor['id']} observation selected {observation.get('monitor')!r}"
                )
            physical = observed_bounds(observation, f"monitor {monitor['id']}")
            native_width, native_height = native_dimensions(monitor)
            if abs(physical["width"] - native_width) > 4 or abs(physical["height"] - native_height) > 4:
                raise AcceptanceError(
                    f"monitor {monitor['id']} capture bounds {physical} do not match native "
                    f"dimensions {native_width}x{native_height}; coordinate contract mismatch"
                )
            monitor["physical_bounds"] = physical
            monitor["mutter_logical_bounds"] = logical_bounds(monitor)
            images = save_and_check_images(outcome, root / "captures" / monitor["id"])
            report["checks"].setdefault("monitors", {})[monitor["id"]] = {
                "coordinate_space": "observed-physical",
                "expected_physical_bounds": physical,
                "mutter_logical_bounds": monitor["mutter_logical_bounds"],
                "observation": observation, "images": images,
            }

        # The backend's physical grid, not Mutter's logical union, is the
        # authoritative full-desktop capture and normalized-action space.
        expected_full = union_bounds(monitors, "physical_bounds")
        full, full_outcome = acceptance.observe(full=True, image=True)
        full_bounds = observed_bounds(full, "full desktop")
        bounds_match(full_bounds, expected_full, "full desktop")
        acceptance.expected_full = full_bounds
        report["checks"]["full_desktop"] = {
            "coordinate_space": "observed-physical",
            "observation": full,
            "images": save_and_check_images(full_outcome, root / "captures" / "full-desktop"),
        }

        for monitor in monitors:
            full = acceptance.fresh_full_metadata()
            report["checks"].setdefault("input", {})[monitor["id"]] = acceptance.move_and_drag(monitor, full)

        if not args.no_editors:
            report["checks"]["editors"] = {
                monitor["id"]: acceptance.editor_on_monitor(monitor) for monitor in monitors
            }
        else:
            report["skips"].append("editor typing/save verification disabled by --no-editors")

        mixed = [m["id"] for m in monitors if abs(m["scale"] - 1.0) > 0.001]
        rotated = [m["id"] for m in monitors if m["rotation_degrees"] != 0 or m["flipped"]]
        report["checks"]["mixed_scale_endpoints"] = mixed
        report["checks"]["rotated_endpoints"] = rotated
        if not mixed:
            report["skips"].append("no non-1.0 scale was connected; mixed-scale check not applicable")
        if not rotated:
            report["skips"].append("no rotated/flipped output was connected; rotation check not applicable")
        report["status"] = "PASS"
        print(json.dumps(report, indent=2))
    except Exception as error:
        report["status"] = "FAIL"
        report["error"] = str(error)
        print(json.dumps(report, indent=2), file=sys.stderr)
        raise
    finally:
        if acceptance:
            acceptance.close()
        subprocess.run([BIN, "record", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        subprocess.run([BIN, "daemon", "stop"], env=env, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=10)
        evidence = Path("/tmp/opencode") / f"blooddrive-gnome-acceptance-{os.getpid()}.json"
        evidence.write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(f"evidence: {evidence}", file=sys.stderr)
        if args.keep:
            print(f"preserved captures/editors: {root}", file=sys.stderr)
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    try:
        main()
    except (AcceptanceError, subprocess.SubprocessError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
