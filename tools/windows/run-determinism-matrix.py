# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
"""D-473 determinism harness: one clean REAPER launch per run.

For each run it starts an isolated REAPER with
tools/reaper/start-reaper-test.ps1 -KeepOpen, builds the same scene
(delete tracks, insert the long take, add TuneX, open the editor), waits until
`project_notes` and `render_phase` stay unchanged for --stable-seconds, then
captures the full note list, the F0 curve (dump_curve), the time to the first
note and REAPER's private memory. It quits the test instance at the end.

It never touches the user's REAPER: the profile lives under %TEMP% and the
launcher refuses anything else (D-445).

Usage:
  python tools/windows/run-determinism-matrix.py ^
      --cell E0 --env-value 0 --repeats 5 ^
      --bundle "%TEMP%\\opencode\\tunex-nube\\extraido" ^
      --media "C:\\...\\Renders\\Clase A\\2-Original.wav" ^
      --out "%TEMP%\\opencode\\det\\E0.json"

`--env-value` is written to TUNEX_ONNX_INTRA_OP for the REAPER process:
0/absent = auto, N = both detectors, or FCPE:GAME (0 = auto in that slot).
"""

import argparse
import base64
import hashlib
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

POLL_SECONDS = 0.25
CONTROL_DIR = Path(tempfile.gettempdir()) / "tunex-mcp"
START_SCRIPT = Path(__file__).resolve().parents[1] / "reaper" / "start-reaper-test.ps1"
POWERSHELL_BASE = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass"]
POWERSHELL_FILE = POWERSHELL_BASE + ["-File"]


def write_bridge_request(bridge_dir: Path, code: str) -> str:
    token = f"p{int(time.time() * 1e7):019d}{os.getpid() % 1000:03d}"
    req = bridge_dir / f"{token}.req"
    payload = base64.b64encode(code.encode("utf-8")).decode("ascii")
    tmp = req.with_suffix(".tmp")
    tmp.write_text(f"EXEC {payload}", encoding="utf-8")
    os.replace(tmp, req)
    return token


def read_bridge_response(bridge_dir: Path, token: str, timeout: float) -> str:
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
        time.sleep(POLL_SECONDS / 2)
    raise TimeoutError(f"no bridge response for {token} in {timeout:.0f} s")


def bridge_exec(bridge_dir: Path, code: str, timeout: float = 180.0):
    token = write_bridge_request(bridge_dir, code)
    text = read_bridge_response(bridge_dir, token, timeout)
    status, _, payload = text.strip().partition(" ")
    if status != "OK":
        raise RuntimeError(text)
    return json.loads(base64.b64decode(payload).decode("utf-8", errors="replace"))


def instance_files():
    if not CONTROL_DIR.is_dir():
        return {}
    out = {}
    for path in CONTROL_DIR.glob("instance_*.json"):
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


def tunex_call(instance_id: str, command: str, extra: dict | None = None,
               timeout: float = 120.0) -> dict:
    CONTROL_DIR.mkdir(parents=True, exist_ok=True)
    request_id = hashlib.md5(f"{time.time_ns()}{command}".encode()).hexdigest()
    request_path = CONTROL_DIR / f"request_{request_id}.json"
    response_path = CONTROL_DIR / f"response_{request_id}.json"
    request = {"request_id": request_id, "target_instance": instance_id,
               "command": command}
    if extra:
        request.update(extra)
    tmp = request_path.with_suffix(".tmp")
    tmp.write_text(json.dumps(request), encoding="utf-8")
    os.replace(tmp, request_path)
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if response_path.exists():
            result = json.loads(response_path.read_text(encoding="utf-8",
                                                         errors="replace"))
            try:
                response_path.unlink()
            except OSError:
                pass
            return result
        time.sleep(0.02)
    raise TimeoutError(f"no TuneX response for {command}")


def reaper_memory_mb(pid: int):
    try:
        command = (f"$p=Get-Process -Id {pid} -ErrorAction Stop;"
                   "$p.PrivateMemorySize64/1MB")
        out = subprocess.run(POWERSHELL_BASE + ["-Command", command],
                             capture_output=True, text=True, timeout=20)
        return round(float(out.stdout.strip().replace(",", ".")), 1)
    except Exception:
        return None


def lua_scene(media: str):
    media = media.replace("\\", "\\\\")
    return f"""
local r = reaper
r.Undo_BeginBlock()
while r.CountTracks(0) > 0 do
  r.DeleteTrack(r.GetTrack(0, 0))
end
r.Undo_EndBlock("determinism: reset", -1)
local idx = r.CountTracks(0)
r.InsertTrackAtIndex(idx, true)
local tr = r.GetTrack(0, idx)
r.GetSetMediaTrackInfo_String(tr, "P_NAME", "Determinism", true)
r.SetOnlyTrackSelected(tr)
r.InsertMedia([[{media}]], 0)
local item = r.GetTrackMediaItem(tr, 0)
if item then
  local srcLen = r.GetMediaItemInfo_Value(item, "D_LENGTH")
  if srcLen and srcLen > 0 then
    r.SetMediaItemInfo_Value(item, "LENGTH", math.min(srcLen, 600.0))
  end
end
local fx = r.TrackFX_AddByName(tr, "TuneX (GerX)", false, 1)
if fx < 0 then return {{ ok = false, error = "TuneX no se pudo insertar" }} end
r.TrackFX_Show(tr, fx, 3)
r.UpdateArrange()
return {{ ok = true, fx = fx }}
"""


def wait_for_instance(before: set[str], timeout: float):
    deadline = time.perf_counter() + timeout
    while time.perf_counter() < deadline:
        for name, path in instance_files().items():
            if name in before:
                continue
            data = read_instance(path)
            if data.get("plugin_editor_open"):
                return name, path, data
        time.sleep(POLL_SECONDS)
    raise TimeoutError("no new TuneX editor instance appeared")


def wait_stable(path: Path, stable_seconds: float, timeout: float):
    """Poll until project_notes and render_phase are unchanged and quiet."""
    deadline = time.perf_counter() + timeout
    first_note_at = None
    last_key = None
    last_change = time.perf_counter()
    data = {}
    while time.perf_counter() < deadline:
        data = read_instance(path)
        notes = int(data.get("project_notes") or 0)
        phase = str(data.get("render_phase") or "")
        if notes > 0 and first_note_at is None:
            first_note_at = time.perf_counter()
        key = (notes, phase, bool(data.get("render_pending")),
               bool(data.get("quiescent")))
        now = time.perf_counter()
        if key != last_key:
            last_key = key
            last_change = now
        quiet = (notes > 0 and phase.lower() in ("idle", "")
                 and not data.get("render_pending")
                 and (now - last_change) >= stable_seconds)
        if quiet:
            return data, first_note_at
        time.sleep(POLL_SECONDS)
    raise TimeoutError(
        f"notes not stable for {stable_seconds} s (last: {last_key})")


def hash_values(values):
    payload = json.dumps(values, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(payload).hexdigest()


def quit_reaper(bridge_dir: Path, pid: int):
    try:
        token = write_bridge_request(
            bridge_dir, "reaper.Main_OnCommand(40004, 0); return {ok=true}")
        read_bridge_response(bridge_dir, token, 4.0)
    except Exception:
        pass
    deadline = time.time() + 15
    while time.time() < deadline:
        check = subprocess.run(
            POWERSHELL_BASE + ["-Command",
                               f"if (Get-Process -Id {pid} -ErrorAction SilentlyContinue) "
                               "{ exit 1 } else { exit 0 }"],
            capture_output=True)
        if check.returncode == 0:
            return
        time.sleep(0.5)
    # Test instance only; the launcher would have done the same (D-445).
    subprocess.run(POWERSHELL_BASE + ["-Command",
                                      f"Stop-Process -Id {pid} -Force "
                                      "-ErrorAction SilentlyContinue"],
                   capture_output=True)


def run_one(cell: str, env_value: str, repeat: int, args, out_dir: Path):
    root = out_dir / f"{cell}-r{repeat}"
    if root.exists():
        import shutil
        shutil.rmtree(root, ignore_errors=True)
    env = os.environ.copy()
    if env_value:
        env["TUNEX_ONNX_INTRA_OP"] = env_value
    else:
        env.pop("TUNEX_ONNX_INTRA_OP", None)

    command = POWERSHELL_FILE + [str(START_SCRIPT),
                            "-BundleDir", args.bundle,
                            "-Root", str(root),
                            "-KeepOpen"]
    if args.project:
        command += ["-Project", args.project]
    if args.expect_sha:
        command += ["-ExpectSha", args.expect_sha]
    launch_proc = subprocess.run(command, env=env, capture_output=True,
                                 text=True, timeout=args.timeout)
    if launch_proc.returncode != 0:
        raise RuntimeError(f"launcher failed: {launch_proc.stdout}\n{launch_proc.stderr}")
    launch = json.loads((root / "launch.json").read_text(encoding="utf-8-sig"))
    if launch.get("BridgePing") is not True:
        raise RuntimeError(f"BridgePing is not true: {launch}")
    bridge_dir = Path(launch["Ini"]).parent / "mcp_bridge"
    pid = int(launch["Pid"])
    # D-475: baseline private memory right after launch, before the scene. The
    # delta isolates the analysis' retained memory (same-session starts make the
    # absolute figure depend on the previous repeat).
    memory_before_mb = reaper_memory_mb(pid)

    before = set(instance_files().keys())
    start = time.perf_counter()
    scene = bridge_exec(bridge_dir, lua_scene(args.media), timeout=args.timeout)
    if not scene.get("ok"):
        raise RuntimeError(f"scene failed: {scene}")
    name, instance_path, _ = wait_for_instance(before, args.timeout)
    data, first_note_at = wait_stable(instance_path, args.stable_seconds,
                                      args.timeout)
    instance_id = data.get("instance_id") or name[len("instance_"):-len(".json")]
    notes_response = tunex_call(instance_id, "list_notes", timeout=60.0)
    note_list = (notes_response.get("notes")
                 if isinstance(notes_response, dict) else notes_response) or []
    boundaries = [[n.get("start_frame"), n.get("end_frame"), n.get("midi")]
                  for n in note_list]
    # The handler treats a missing end_frame as "to the end"; -1 is clamped
    # to start_frame and returns empty arrays.
    curve = tunex_call(instance_id, "dump_curve",
                       {"start_frame": 0}, timeout=180.0)
    memory_mb = reaper_memory_mb(pid)
    first_note_s = round(first_note_at - start, 3) if first_note_at else None
    row = {
        "cell": cell,
        "env_value": env_value,
        "repeat": repeat,
        "module_sha256": launch.get("ModuleSha256", ""),
        "count": int(data.get("project_notes") or 0),
        "first_note_s": first_note_s,
        "memory_before_mb": memory_before_mb,
        "memory_mb": memory_mb,
        "memory_delta_mb": (round(memory_mb - memory_before_mb, 1)
                            if memory_mb and memory_before_mb else None),
        "notes": note_list,
        "boundaries": boundaries,
        "boundary_hash": hash_values(boundaries),
        "curve_source_hash": hash_values(curve.get("source_hz", [])),
        "curve_target_hash": hash_values(curve.get("target_hz", [])),
        "curve_frames": len(curve.get("source_hz", [])),
        "notes_stable_s": args.stable_seconds,
    }
    quit_reaper(bridge_dir, pid)
    print(json.dumps({k: row[k] for k in
                      ("cell", "env_value", "repeat", "count",
                       "first_note_s", "memory_mb", "curve_source_hash")},
                     ensure_ascii=False))
    return row


def main() -> int:
    parser = argparse.ArgumentParser(description="D-473 determinism matrix over clean REAPER launches")
    parser.add_argument("--cell", required=True, help="E0/E1/E2/E3 label")
    parser.add_argument("--env-value", default="", help="TUNEX_ONNX_INTRA_OP value; empty/0 = auto")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--bundle", required=True, help="folder that contains TuneX.vst3")
    parser.add_argument("--expect-sha", default="", help="expected inner TuneX.vst3 SHA-256")
    parser.add_argument("--media", required=True, help="long take that ARA analyses")
    parser.add_argument("--project", default=str(
        Path(__file__).resolve().parents[1] / "reaper" /
        "empty-tunex-fixture.rpp"),
        help="project opened by the launcher (default: empty TuneX fixture)")
    parser.add_argument("--stable-seconds", type=float, default=30.0)
    parser.add_argument("--timeout", type=float, default=300.0)
    parser.add_argument("--out", required=True, help="raw JSON report")
    args = parser.parse_args()

    out_path = Path(args.out)
    out_dir = out_path.parent / (out_path.stem + "-runs")
    out_dir.mkdir(parents=True, exist_ok=True)
    report = {"cell": args.cell, "env_value": args.env_value,
              "module_sha256": "", "stable_seconds": args.stable_seconds,
              "runs": []}
    for repeat in range(1, args.repeats + 1):
        row = run_one(args.cell, args.env_value, repeat, args, out_dir)
        report["module_sha256"] = row["module_sha256"] or report["module_sha256"]
        report["runs"].append(row)
    counts = [r["count"] for r in report["runs"]]
    times = [r["first_note_s"] for r in report["runs"] if r["first_note_s"]]
    memories = [r["memory_mb"] for r in report["runs"] if r["memory_mb"]]
    deltas = [r["memory_delta_mb"] for r in report["runs"]
              if r["memory_delta_mb"] is not None]
    report["summary"] = {
        "counts": counts,
        "count_median": statistics.median(counts) if counts else None,
        "count_range": [min(counts), max(counts)] if counts else None,
        "first_note_median_s": round(statistics.median(times), 3) if times else None,
        "memory_median_mb": round(statistics.median(memories), 1) if memories else None,
        "memory_delta_median_mb": round(statistics.median(deltas), 1) if deltas else None,
        "memory_delta_range_mb": [min(deltas), max(deltas)] if deltas else None,
        "identical_count": len(set(counts)) == 1,
        "identical_notes": len({r["boundary_hash"]
                                for r in report["runs"]}) == 1,
        "identical_source": len({r["curve_source_hash"]
                                 for r in report["runs"]}) == 1,
        "identical_target": len({r["curve_target_hash"]
                                 for r in report["runs"]}) == 1,
    }
    out_path.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"summary": report["summary"]}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
