#!/usr/bin/env python3
"""Real FFmpeg rotated-recording/A-V synchronization smoke test.

Runs only against a disposable Xvfb display and isolated XDG directories. The
source WAV has a different waveform in each 1/30-second frame range, so distinct
segment audio hashes prove that rotation did not replay the first samples.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
import wave

BIN = os.environ.get(
    "BLOODDRIVE_TEST_BINARY",
    "/home/gumbyj/.local/bin/blooddrive"
    if os.path.exists("/home/gumbyj/.local/bin/blooddrive")
    else os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "blooddrive")),
)
ROOT = tempfile.mkdtemp(prefix="blooddrive-recording-sync-", dir="/tmp/opencode")
ENV = os.environ.copy()
ENV.update({
    "HOME": os.path.join(ROOT, "home"),
    "XDG_DATA_HOME": os.path.join(ROOT, "data"),
    "XDG_CONFIG_HOME": os.path.join(ROOT, "config"),
    "XDG_RUNTIME_DIR": os.path.join(ROOT, "runtime"),
    "XDG_SESSION_TYPE": "x11",
    "BLOODDRIVE_IDLE_TIMEOUT_MS": "60000",
})
for key in ("HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_RUNTIME_DIR"):
    os.makedirs(ENV[key], exist_ok=True)
os.chmod(ENV["XDG_RUNTIME_DIR"], 0o700)


def run(args, **kwargs):
    kwargs.setdefault("text", True)
    return subprocess.run(args, env=ENV, capture_output=True, timeout=45, **kwargs)


def make_wav(path):
    rate = 48000
    with wave.open(path, "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(rate)
        frames = bytearray()
        for i in range(rate):
            # A different ramp/sine mixture in every 1/30-second segment.
            segment = i * 30 // rate
            value = int(12000 * ((i % 1600) / 1600 - 0.5) + 3000 * ((segment % 3) - 1))
            frames += int(max(-32768, min(32767, value))).to_bytes(2, "little", signed=True)
        output.writeframes(frames)


def main():
    config_dir = os.path.join(ENV["XDG_CONFIG_HOME"], "blooddrive")
    os.makedirs(config_dir, exist_ok=True)
    source_wav = os.path.join(ROOT, "source.wav")
    make_wav(source_wav)
    config = os.path.join(config_dir, "blooddrive.toml")
    with open(config, "w", encoding="utf-8") as output:
        output.write(f"version = 2\n[recording]\nsegment_frames = 2\naudio_path = '{source_wav}'\n")

    daemon = run([BIN, "daemon", "start"])
    if daemon.returncode != 0:
        raise RuntimeError(f"daemon start failed: {daemon.stdout} {daemon.stderr}")
    started = run([BIN, "--config", config, "record", "start"])
    if started.returncode != 0:
        raise RuntimeError(f"record start failed: {started.stdout} {started.stderr}")
    deadline = time.monotonic() + 15
    while True:
        status = run([BIN, "--config", config, "record", "status"])
        match = re.search(r"frames:\s*(\d+)", status.stdout)
        if match and int(match.group(1)) >= 3:
            break
        if time.monotonic() >= deadline:
            logs = run([BIN, "daemon", "logs"])
            worker_log = os.path.join(ENV["XDG_DATA_HOME"], "blooddrive", "logs", "recording-worker.log")
            worker_text = open(worker_log, encoding="utf-8", errors="replace").read() if os.path.exists(worker_log) else ""
            raise RuntimeError(f"recording did not capture three frames: {status.stdout} {status.stderr}\n{logs.stdout} {logs.stderr}\n{worker_text}")
        time.sleep(0.1)
    stopped = run([BIN, "--config", config, "record", "stop"])
    if stopped.returncode != 0:
        raise RuntimeError(f"record stop failed: {stopped.stdout} {stopped.stderr}")

    recording_dir = os.path.join(ENV["XDG_DATA_HOME"], "blooddrive", "recordings")
    segments = sorted(
        os.path.join(recording_dir, name)
        for name in os.listdir(recording_dir)
        if name.endswith(".mp4")
    )
    if len(segments) < 2:
        raise RuntimeError(f"expected rotated MP4 segments, found {segments}")

    hashes = []
    durations = []
    for segment in segments:
        probe = run(["ffprobe", "-v", "error", "-show_streams", "-show_format", "-of", "json", segment])
        if probe.returncode != 0:
            raise RuntimeError(f"ffprobe failed for {segment}: {probe.stderr}")
        metadata = json.loads(probe.stdout)
        audio = [stream for stream in metadata["streams"] if stream["codec_type"] == "audio"]
        if not audio:
            raise RuntimeError(f"segment has no audio stream: {segment}")
        duration = float(metadata["format"]["duration"])
        if duration <= 0:
            raise RuntimeError(f"segment has zero duration: {segment}")
        durations.append(duration)
        pcm = run(["ffmpeg", "-v", "error", "-i", segment, "-map", "0:a:0", "-f", "s16le", "-ac", "1", "-ar", "48000", "-"], text=False)
        if pcm.returncode != 0 or not pcm.stdout:
            raise RuntimeError(f"cannot decode segment audio: {segment}: {pcm.stderr}")
        hashes.append(hashlib.sha256(pcm.stdout).hexdigest())
    if len(set(hashes)) < 2:
        raise RuntimeError("rotated segments replay identical audio instead of their own ranges")
    print(json.dumps({"segments": len(segments), "durations_sec": durations, "distinct_audio_hashes": len(set(hashes))}, indent=2))


try:
    main()
finally:
    run([BIN, "record", "stop"])
    run([BIN, "daemon", "stop"])
    if os.environ.get("BD_KEEP") != "1":
        shutil.rmtree(ROOT, ignore_errors=True)
    else:
        print(f"preserved test directory: {ROOT}")
