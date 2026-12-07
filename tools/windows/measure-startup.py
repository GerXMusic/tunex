# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
"""Startup measurement harness for 0.5.x (D-466).

Measures, against a run started by tools/reaper/start-reaper-test.ps1:

  insert  -> plugin instantiated (TrackFX_AddByName)
  open    -> the editor window exists and the message thread is free
  notes   -> the first note of the analysis is visible
  reopen  -> closing and reopening the editor with the analysis already done

The timings are taken from two clocks: REAPER's own time_precise() around the
Lua calls (insert/open) and wall time in this process polling the editor's
control channel (%TEMP%\\tunex-mcp\\instance_*.json), which the editor writes
on every tick. The poll interval is 20 ms; treat wall numbers as +/-50 ms.

The harness always runs on an isolated REAPER profile (D-445): it deletes every
track in the current project before each repeat and never saves it. It does not
install anything.

Usage:
  python tools/windows/measure-startup.py ^
      --launch-json "%TEMP%\\opencode\\reaper-050-base\\launch.json" ^
      --media "%TEMP%\\opencode\\reaper-050-base\\Media\\1-Original.wav" ^
      --repeats 3 --out "%TEMP%\\opencode\\startup-0.4.18.json"

The media must exist: the audio source is what ARA analyses, so a long take
makes the analysis phase visible. The item length does not matter.
"""

import argparse
import base64
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

POLL_SECONDS = 0.02


def write_request(bridge_dir: Path, code: str) -> str:
    token = f"p{int(time.time() * 1e7):019d}{os.getpid() % 1000:03d}"
    req = bridge_dir / f"{token}.req"
    payload = base64.b64encode(code.encode("utf-8")).decode("ascii")
    tmp = req.with_suffix(".tmp")
    tmp.write_text(f"EXEC {payload}", encoding="utf-8")
    os.replace(tmp, req)
    return token


def read_response(bridge_dir: Path, token: str, timeout: float):
    resp = bridge_dir / f"{token}.resp"
    deadline = time.perf_counter() + timeout
    while time.perf_counter() < deadline:
        if resp.exists():
            text = resp.read_text(encoding="utf-8", errors="replace")
            try:
                resp.unlink()
            except OSError:
                pass
            return text
        time.sleep(POLL_SECONDS)
    raise TimeoutError(f"no response for {token} in {timeout:.0f} s")


def parse_ok(text: str):
    """Bridge wire format: '<status> <base64 payload>'."""
    status, _, payload = text.strip().partition(" ")
    if status != "OK":
        raise RuntimeError(text)
    raw = base64.b64decode(payload).decode("utf-8", errors="replace")
    try:
        return json.loads(raw)
    except ValueError as exc:
        raise RuntimeError(f"bad JSON payload: {raw[:200]}") from exc


def exec_lua(bridge_dir: Path, code: str, timeout: float = 180.0):
    token = write_request(bridge_dir, code)
    return parse_ok(read_response(bridge_dir, token, timeout))


def tunex_dir() -> Path:
    return Path(tempfile.gettempdir()) / "tunex-mcp"


def instance_files():
    folder = tunex_dir()
    if not folder.is_dir():
        return {}
    out = {}
    for path in folder.glob("instance_*.json"):
        try:
            out[path.name] = path
        except OSError:
            pass
    return out


def read_instance(path: Path):
    try:
        return json.loads(path.read_text(encoding="utf-8", errors="replace"))
    except (OSError, ValueError):
        return {}


def reaper_memory_mb(pid: int):
    try:
        command = (
            f"$p=Get-Process -Id {pid} -ErrorAction Stop;"
            "$p.PrivateMemorySize64/1MB"
        )
        out = subprocess.run(
            ["powershell", "-NoProfile", "-Command", command],
            capture_output=True, text=True, timeout=20)
        return round(float(out.stdout.strip().replace(",", ".")), 1)
    except Exception:
        return None


def lua_scene(media: str, tracks: int, open_editors: bool):
    media = media.replace("\\", "\\\\")
    return f"""
local r = reaper
r.Undo_BeginBlock()
local t0 = r.time_precise()
while r.CountTracks(0) > 0 do
  r.DeleteTrack(r.GetTrack(0, 0))
end
r.Undo_EndBlock("measure: reset", -1)
local reset = r.time_precise() - t0
local added, shown = {{}}, {{}}
for i = 1, {tracks} do
  local idx = r.CountTracks(0)
  r.InsertTrackAtIndex(idx, true)
  local tr = r.GetTrack(0, idx)
  r.GetSetMediaTrackInfo_String(tr, "P_NAME", "Startup " .. i, true)
  r.SetOnlyTrackSelected(tr)
  r.InsertMedia([[{media}]], 0)
  local item = r.GetTrackMediaItem(tr, 0)
  if item then
    local srcLen = r.GetMediaItemInfo_Value(item, "D_LENGTH")
    if srcLen and srcLen > 0 then
      r.SetMediaItemInfo_Value(item, "LENGTH", math.min(srcLen, 600.0))
    end
  end
  local a = r.time_precise()
  local fx = r.TrackFX_AddByName(tr, "TuneX (GerX)", false, 1)
  local b = r.time_precise()
  added[#added + 1] = b - a
  if fx < 0 then
    added[#added] = -1
    shown[#shown + 1] = -1
  elseif {str(open_editors).lower()} then
    local c = r.time_precise()
    r.TrackFX_Show(tr, fx, 3)
    local d = r.time_precise()
    shown[#shown + 1] = d - c
  else
    shown[#shown + 1] = 0
  end
end
r.UpdateArrange()
return {{ reset = reset, add = added, show = shown, tracks = {tracks} }}
"""


def poll_instances(known, seen, start):
    """Record the first editor and first note of every new instance."""
    for name, path in instance_files().items():
        if name in known:
            continue
        data = read_instance(path)
        if not data or not data.get("plugin_editor_open"):
            continue
        entry = seen.setdefault(name, {
            "instance_id": data.get("instance_id", ""),
            "editor_s": None,
            "notes_s": None,
            "notes": 0,
            "engine": data.get("synthesis_engine", ""),
        })
        elapsed = time.perf_counter() - start
        if entry["editor_s"] is None:
            entry["editor_s"] = round(elapsed, 3)
        notes = int(data.get("project_notes") or 0)
        if notes > entry["notes"]:
            entry["notes"] = notes
        if notes > 0 and entry["notes_s"] is None:
            entry["notes_s"] = round(elapsed, 3)


def wait_for_notes(bridge_dir, pid, known, timeout, start, token, seen):
    """Wait for the EXEC response and for the notes, all timed from `start`."""
    resp = bridge_dir / f"{token}.resp"
    response = None
    response_s = None
    deadline = start + timeout
    while time.perf_counter() < deadline:
        poll_instances(known, seen, start)
        if response is None and resp.exists():
            text = resp.read_text(encoding="utf-8", errors="replace")
            try:
                resp.unlink()
            except OSError:
                pass
            response = text
            response_s = round(time.perf_counter() - start, 3)
        if response is not None and seen and all(
                e["notes_s"] is not None for e in seen.values()):
            break
        if (response is not None and not seen and response_s is not None
                and time.perf_counter() - start > response_s + 5.0):
            # No editor ever appeared: stop waiting for notes.
            break
        time.sleep(POLL_SECONDS)
    if response is None:
        raise TimeoutError("the EXEC scene never answered")
    memory = reaper_memory_mb(pid) if pid else None
    return parse_ok(response), {"instances": list(seen.values()),
                                "memory_mb": memory,
                                "response_s": response_s}


def main() -> int:
    parser = argparse.ArgumentParser(description="Measure TuneX startup in an isolated REAPER")
    parser.add_argument("--launch-json", required=True, help="launch.json written by start-reaper-test.ps1")
    parser.add_argument("--media", required=True, help="audio file ARA will analyse")
    parser.add_argument("--tracks", type=int, default=1, help="number of TuneX instances (default 1)")
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--reopen", action="store_true", help="also close+reopen each editor (cached analysis)")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--out", help="write the raw JSON report here")
    args = parser.parse_args()

    launch = json.loads(Path(args.launch_json).read_text(encoding="utf-8-sig"))
    resource = Path(launch["Ini"]).parent
    bridge_dir = resource / "mcp_bridge"
    pid = int(launch.get("Pid") or 0)
    media = str(Path(args.media).resolve())

    if not bridge_dir.is_dir():
        print(f"no bridge at {bridge_dir}; start REAPER with start-reaper-test.ps1", file=sys.stderr)
        return 2
    # This tool deletes every track of the open project. It must only run on
    # the isolated profile created by start-reaper-test.ps1 (D-445), never on
    # the user's REAPER.
    resource_text = str(resource).lower()
    if "\\temp\\" not in resource_text and "/temp/" not in resource_text:
        print(f"refusing to touch a non-test profile: {resource}", file=sys.stderr)
        return 2

    print(f"REAPER pid={pid} resource={resource}")
    print(f"media={media} tracks={args.tracks} repeats={args.repeats} reopen={args.reopen}")

    report = {"sha": launch.get("ModuleSha256", ""), "media": media,
              "tracks": args.tracks, "repeats": []}

    for repeat in range(args.repeats):
        # A clean project per repeat, and a snapshot so only new editors count.
        exec_lua(bridge_dir, lua_scene(media, 0, False), timeout=args.timeout)
        time.sleep(0.6)
        memory_before = reaper_memory_mb(pid) if pid else None
        known = set(instance_files().keys())

        seen = {}
        start = time.perf_counter()
        token = write_request(bridge_dir, lua_scene(media, args.tracks, True))
        scene, measured = wait_for_notes(bridge_dir, pid, known, args.timeout,
                                         start, token, seen)

        row = {
            "repeat": repeat + 1,
            "reset_ms": round(scene.get("reset", 0) * 1000, 1),
            "add_ms": [round(v * 1000, 1) for v in scene.get("add", [])],
            "show_ms": [round(v * 1000, 1) for v in scene.get("show", [])],
            "scene_s": measured.get("response_s"),
            "instances": measured["instances"],
            "memory_mb": measured["memory_mb"],
            "memory_before_mb": memory_before,
            "memory_delta_mb": round(measured["memory_mb"] - memory_before, 1)
            if measured["memory_mb"] and memory_before else None,
        }
        if args.reopen:
            reopen = exec_lua(bridge_dir, f"""
local r = reaper
local out = {{}}
for i = 0, r.CountTracks(0) - 1 do
  local tr = r.GetTrack(0, i)
  local fx = r.TrackFX_GetByName(tr, "TuneX (GerX)", false)
  if fx >= 0 then
    r.TrackFX_Show(tr, fx, 2)
    local a = r.time_precise()
    r.TrackFX_Show(tr, fx, 3)
    out[#out + 1] = r.time_precise() - a
  end
end
return {{ show = out }}
""", timeout=args.timeout)
            # The channel keeps the same instance files: wait until notes are
            # reported again after the reopen (project stays cached).
            row["reopen_show_ms"] = [round(v * 1000, 1) for v in reopen.get("show", [])]
        report["repeats"].append(row)
        print(json.dumps(row, ensure_ascii=False))

    def median_of(key):
        values = []
        for row in report["repeats"]:
            for value in row.get(key, []):
                if value is not None and value >= 0:
                    values.append(value)
        return round(statistics.median(values), 1) if values else None

    wall = [row["instances"][0]["notes_s"] for row in report["repeats"]
            if row["instances"] and row["instances"][0]["notes_s"] is not None]
    summary = {
        "insert_median_ms": median_of("add_ms"),
        "open_median_ms": median_of("show_ms"),
        "notes_median_s": round(statistics.median(wall), 3) if wall else None,
        "memory_median_mb": round(statistics.median(
            [r["memory_mb"] for r in report["repeats"] if r["memory_mb"]]), 1)
        if any(r["memory_mb"] for r in report["repeats"]) else None,
    }
    report["summary"] = summary
    print(json.dumps({"summary": summary}, ensure_ascii=False))

    if args.out:
        Path(args.out).write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(f"report: {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
