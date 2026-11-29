# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# Guard for D-392: the modularity work must not silently undo itself.
#
#   python tools/check-modularity.py          # exit 0 (ok) / 1 (violation)
#
# Three checks, all cheap enough to run on every CI shard:
#
# 1. Size ratchet. No file of Source may pass 1.000 physical lines unless it
#    is listed in RATCHET below; a listed file may shrink but not grow. A new
#    file over the limit, or a listed file one line above its recorded size,
#    fails. Lowering an entry after a split is a normal commit; raising one is
#    a decision, not a fix.
# 2. Layer rules. An include that resolves inside Source is classified by its
#    top-level module and must respect dependency direction. V8 (D-408) extends
#    the guard from the three original rules to the whole documented matrix in
#    Source/ARQUITECTURA.md:
#       UI             -> may not include Plugin (one pure-logic exception)
#       App/Interfaces -> may not include UI
#       Plugin         -> may not include UI (same exception)
#       Audio          -> may not include UI or Plugin
#       Undo           -> may not include UI, Audio or Plugin
#       Models         -> may not include Audio, UI, Plugin or Undo
#       Domain         -> may not include Audio, UI, Plugin or Undo
#       Utils/Core     -> may not include App, Audio, Domain, Models, Plugin,
#                         UI or Undo (it is the leaf)
#       Utils/Settings -> may not include App, UI, Plugin or Undo
#    Models <-> Domain is left alone on purpose: the two still include each
#    other and ARQUITECTURA.md accepts it until a separate decision moves the
#    rules that know Models. This guard does not grow into that rewrite.
# 3. Exception list. A rule may allow one destination file by name; the only
#    one today is the pure-logic CursorFollowPolicy.h that Plugin reads from UI.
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
RATCHET = {
    "UI/MainComponent.cpp": 2567,
    "Audio/Synthesis/IncrementalSynthesizer.cpp": 2796,
    "UI/PianoRollComponent.cpp": 2315,
    "Plugin/PluginEditor.cpp": 1713,
    "Audio/EditorController.cpp": 1387,
    "UI/ParameterPanel.cpp": 1474,
    "UI/SettingsComponent.cpp": 1448,
    "UI/PianoRoll/States/SelectHandler.cpp": 1415,
    "Audio/Vocoder.cpp": 1373,
    "Models/ProjectSerializer.cpp": 1361,
    "UI/PianoRoll/NoteRenderer.cpp": 1153,
    "Domain/PitchCurveProcessor.cpp": 1084,
}

# (module directory, modules it must not include)
LAYER_RULES = (
    ("UI", ("Plugin",)),
    ("App", ("UI",)),
    ("Plugin", ("UI",)),
    ("Audio", ("UI", "Plugin")),
    ("Undo", ("UI", "Audio", "Plugin")),
    ("Models", ("Audio", "UI", "Plugin", "Undo")),
    ("Domain", ("Audio", "UI", "Plugin", "Undo")),
    ("Utils/Core", ("App", "Audio", "Domain", "Models", "Plugin", "UI", "Undo")),
    ("Utils/Settings", ("App", "UI", "Plugin", "Undo")),
)

# (source module, destination file relative to Source) that its rule allows.
# CursorFollowPolicy.h is pure logic (no widgets, no JUCE UI), and the plug-in
# reads it directly; see Source/ARQUITECTURA.md.
LAYER_EXCEPTIONS = (
    ("Plugin", "UI/CursorFollowPolicy.h"),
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
        allowed_files = {target for module, target in LAYER_EXCEPTIONS
                         if module == src_module}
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
            dst_rel = relative(resolved)
            if dst_rel in allowed_files:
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
        "OK: %d files, %d over %d lines (all in the ratchet), %d layer rules "
        "and %d exception(s) respected"
        % (sum(1 for _ in iter_sources()), len(RATCHET), SIZE_LIMIT,
           len(LAYER_RULES), len(LAYER_EXCEPTIONS))
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
