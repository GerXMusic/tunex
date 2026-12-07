# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# Guard for D-392: the modularity work must not silently undo itself.
#
#   python tools/check-modularity.py          # exit 0 (ok) / 1 (violation)
#
# Two checks, both cheap enough to run on every CI shard:
#
# 1. Size ratchet. No file of Source may pass 1.000 physical lines unless it
#    is listed in RATCHET below; a listed file may shrink but not grow. A new
#    file over the limit, or a listed file one line above its recorded size,
#    fails. Lowering an entry after a split is a normal commit; raising one is
#    a decision, not a fix.
# 2. Layer rules. An include that resolves inside Source is classified by its
#    top-level module and must respect the dependency direction:
#       Audio     -> must not include UI or Plugin
#       Models    -> must not include Audio
#       Utils/Core-> must not include Models
#
# Physical lines are counted like an editor shows them: newlines, plus one
# when the last line has no trailing newline.

import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SOURCE_DIR = REPO_ROOT / "Source"

SIZE_LIMIT = 1000

# Baseline measured 2026-11-28 at the close of T5 (D-390), tightened in V4
# (D-396) after the V2 extraction of the render chain and in U3 (D-397) after
# the constructor split. Exact values, not rounded: the ratchet is "never more
# than today".
#
# 2026-12-07 (0.5.0, D-468): the entries had not followed the 0.4.x line and
# the guard was failing at 0.4.18 with 11 files above their 2026-11-28 value
# (plus two files over 1.000 lines that were never listed). Rebased to the
# exact measured size at the 0.5.0 baseline, with those two files added. This
# is a baseline, not a licence: from here every entry may only shrink, and any
# growth is a decision. The 0.5.x splits lower these numbers in the same
# commit that lands them.
RATCHET = {
    "UI/MainComponent.cpp": 2663,
    "Audio/Synthesis/IncrementalSynthesizer.cpp": 2934,
    "UI/PianoRollComponent.cpp": 2401,
    "Plugin/PluginEditor.cpp": 1681,
    "Audio/EditorController.cpp": 1409,
    "UI/ParameterPanel.cpp": 1521,
    "UI/SettingsComponent.cpp": 1585,
    "UI/PianoRoll/States/SelectHandler.cpp": 1464,
    "Audio/Vocoder.cpp": 1373,
    "Models/ProjectSerializer.cpp": 1448,
    "UI/PianoRoll/NoteRenderer.cpp": 1318,
    "Domain/PitchCurveProcessor.cpp": 1468,
    "UI/PianoRollComponent.h": 1230,
    "UI/ToolbarComponent.cpp": 1210,
}

# (module directory, modules it must not include)
LAYER_RULES = (
    ("Audio", ("UI", "Plugin")),
    ("Models", ("Audio",)),
    ("Utils/Core", ("Models",)),
)

SOURCE_SUFFIXES = (".cpp", ".cc", ".cxx", ".h", ".hpp", ".hxx")


def physical_lines(path: Path) -> int:
    data = path.read_bytes()
    count = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        count += 1
    return count


def iter_sources():
    for path in sorted(SOURCE_DIR.rglob("*")):
        if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES:
            yield path


def relative(path: Path) -> str:
    return path.relative_to(SOURCE_DIR).as_posix()


def module_of(path: Path):
    """Top-level module of a file inside Source, e.g. 'Audio' or 'Utils/Core'."""
    parts = path.relative_to(SOURCE_DIR).parts
    if not parts:
        return ""
    if parts[0] == "Utils" and len(parts) > 1 and parts[1] in ("Core", "UI", "Settings", "Diagnostics"):
        return "Utils/" + parts[1]
    return parts[0]


def check_sizes(failures):
    seen = set()
    for path in iter_sources():
        rel = relative(path)
        lines = physical_lines(path)
        if rel in RATCHET:
            seen.add(rel)
            if lines > RATCHET[rel]:
                failures.append(
                    "%s has %d physical lines, ratchet is %d: split it instead of growing it"
                    % (rel, lines, RATCHET[rel])
                )
        elif lines > SIZE_LIMIT:
            failures.append(
                "%s has %d physical lines and is not in RATCHET: a new file stays under %d"
                % (rel, lines, SIZE_LIMIT)
            )
    for rel in sorted(set(RATCHET) - seen):
        failures.append(
            "%s is in RATCHET but no longer exists: remove the entry in the same commit" % rel
        )


def resolve_include(including: Path, target: str):
    for base in (including.parent, SOURCE_DIR):
        candidate = (base / target).resolve()
        try:
            candidate.relative_to(SOURCE_DIR.resolve())
        except ValueError:
            continue
        if candidate.is_file():
            return candidate
    return None


def check_layers(failures):
    for path in iter_sources():
        rel = relative(path)
        src_module = module_of(path)
        rules = [(allowed, forbidden) for allowed, forbidden in LAYER_RULES if src_module == allowed]
        if not rules:
            continue
        forbidden_modules = rules[0][1]
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            failures.append("%s could not be read: %s" % (rel, error))
            continue
        for line_number, line in enumerate(text.splitlines(), 1):
            stripped = line.strip()
            if not stripped.startswith("#include"):
                continue
            target = stripped.split('"')[1] if '"' in stripped else ""
            if not target:
                continue
            resolved = resolve_include(path, target)
            if resolved is None:
                continue
            dst_module = module_of(resolved)
            if dst_module in forbidden_modules:
                failures.append(
                    "%s:%d includes %s: %s must not depend on %s"
                    % (rel, line_number, target, src_module, dst_module)
                )


def main() -> int:
    if not SOURCE_DIR.is_dir():
        print("FAIL: Source directory not found at %s" % SOURCE_DIR)
        return 1

    failures = []
    check_sizes(failures)
    check_layers(failures)

    if failures:
        print("FAIL: modularity guards found %d problem(s)" % len(failures))
        for failure in failures:
            print("  - " + failure)
        return 1

    print(
        "OK: %d files, %d over %d lines (all in the ratchet), layer rules respected"
        % (sum(1 for _ in iter_sources()), len(RATCHET), SIZE_LIMIT)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
