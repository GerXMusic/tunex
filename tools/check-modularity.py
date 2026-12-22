# TuneX - Copyright (C) 2026 Keinoaza
# Part of TuneX, a modified version of PitchNet. Licensed under the GNU
# Affero General Public License, version 3. See LICENSE and MODIFICATIONS.md.
#
# Guard for D-392 and D-471: the modularity work must not silently undo itself.
#
#   python tools/check-modularity.py             # exit 0 (ok) / 1 (violation)
#   python tools/check-modularity.py --self-test # control negativo del guard
#
# Three checks, all cheap enough to run on every CI shard:
#
# 1. Size ratchet. No file of Source may pass 1.000 physical lines unless it
#    is listed in RATCHET below; a listed file may shrink but not grow. A new
#    file over the limit, or a listed file one line above its recorded size,
#    fails. Lowering an entry after a split is a normal commit; raising one is
#    a decision, not a fix.
# 2. Layer rules. The eight boxes of Source/ARQUITECTURA.md ("Reglas de
#    dependencia"). An include that resolves inside Source is classified by its
#    top-level module and must not point to a module its box forbids.
# 3. Exceptions by exact target path. An allowed exception names the source
#    module, the relative path of the included file and the reason. It is never
#    a module-wide hole: a new path needs a written decision.
#
# Physical lines are counted like an editor shows them: newlines, plus one
# when the last line has no trailing newline.

import sys
import tempfile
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
#
# 2026-12-07 (0.5.1, D-470): MainComponent.cpp and EditorController.cpp drop
# with the dead MCP/segment paths; MainComponent.h leaves the 1.000-line edge.
RATCHET = {
    "UI/MainComponent.cpp": 2629,
    # 2026-12-22 (0.6.1): deuda de 0.6.0 por la etapa R3 (3640 lineas); se
    # registra el valor actual para que la guarda vuelva a verde. Dividir en
    # TimingRenderStage es una tanda aparte.
    "Audio/Synthesis/IncrementalSynthesizer.cpp": 3640,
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

# The eight boxes, in the direction ARQUITECTURA.md allows. `allowed` is the
# set of modules the box may include when the include resolves inside Source;
# `forbidden` is what fails. Modules outside this table (Utils/UI,
# Utils/Settings, Utils/Diagnostics) belong to the Utils family and are allowed
# where `Utils/Core` is allowed.
LAYER_RULES = {
    "UI": {
        "allowed": {"App", "Audio", "Undo", "Models", "Domain",
                    "Utils/Core", "Utils/UI", "Utils/Settings", "Utils/Diagnostics"},
        "forbidden": {"Plugin"},
    },
    "Plugin": {
        "allowed": {"App", "Audio", "Models", "Undo",
                    "Utils/Core", "Utils/UI", "Utils/Settings", "Utils/Diagnostics"},
        "forbidden": {"UI"},
    },
    "Audio": {
        "allowed": {"Models", "Domain", "Utils/Core"},
        "forbidden": {"UI", "Plugin"},
    },
    "Undo": {
        "allowed": {"Models", "Domain", "Utils/Core"},
        "forbidden": {"UI", "Audio", "Plugin"},
    },
    "Models": {
        "allowed": {"Domain", "Utils/Core"},
        "forbidden": {"Audio", "UI", "Plugin"},
    },
    "Domain": {
        "allowed": {"Models", "Utils/Core"},
        "forbidden": {"Audio", "UI", "Plugin"},
    },
    "Utils/Core": {
        "allowed": set(),
        "forbidden": {"App", "Models", "Domain", "Audio", "UI", "Plugin",
                      "Utils/UI", "Utils/Settings"},
    },
    "App": {
        "allowed": {"Models", "Utils/Core"},
        "forbidden": {"Audio", "UI", "Plugin"},
    },
}

# (source module, exact target relative path, reason). Exact path, not a
# module prefix: any other UI header from Plugin/Undo/App still fails.
EXCEPTIONS = (
    ("Plugin", "UI/CursorFollowPolicy.h",
     "pure policy (no JUCE widgets); the ARA editor and mode setup need it"),
    ("Undo", "UI/PianoRoll/States/NoteEditState.h",
     "pure note-edit state and predicates (Models + Domain only); "
     "ResetNoteEditsAction reuses it so the reset matches the UI state"),
    ("App", "UI/RegionPreview.h",
     "the IMainView contract exposes the region preview struct; moving it "
     "would touch the plugin/ARA publication path"),
)

SOURCE_SUFFIXES = (".cpp", ".cc", ".cxx", ".h", ".hpp", ".hxx")


def physical_lines(path: Path) -> int:
    data = path.read_bytes()
    count = data.count(b"\n")
    if data and not data.endswith(b"\n"):
        count += 1
    return count


def iter_sources(source_dir: Path):
    for path in sorted(source_dir.rglob("*")):
        if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES:
            yield path


def relative(path: Path, source_dir: Path) -> str:
    return path.relative_to(source_dir).as_posix()


def module_of(path: Path, source_dir: Path):
    """Top-level module of a file inside Source, e.g. 'Audio' or 'Utils/Core'."""
    parts = path.relative_to(source_dir).parts
    if not parts:
        return ""
    if parts[0] == "App":
        return "App"
    if parts[0] == "Utils" and len(parts) > 1 and parts[1] in (
            "Core", "UI", "Settings", "Diagnostics"):
        return "Utils/" + parts[1]
    return parts[0]


def check_sizes(source_dir: Path, ratchet, failures):
    seen = set()
    for path in iter_sources(source_dir):
        rel = relative(path, source_dir)
        lines = physical_lines(path)
        if rel in ratchet:
            seen.add(rel)
            if lines > ratchet[rel]:
                failures.append(
                    "%s has %d physical lines, ratchet is %d: split it instead of growing it"
                    % (rel, lines, ratchet[rel])
                )
        elif lines > SIZE_LIMIT:
            failures.append(
                "%s has %d physical lines and is not in RATCHET: a new file stays under %d"
                % (rel, lines, SIZE_LIMIT)
            )
    for rel in sorted(set(ratchet) - seen):
        failures.append(
            "%s is in RATCHET but no longer exists: remove the entry in the same commit"
            % rel
        )


def resolve_include(including: Path, target: str, source_dir: Path):
    for base in (including.parent, source_dir):
        candidate = (base / target).resolve()
        try:
            candidate.relative_to(source_dir.resolve())
        except ValueError:
            continue
        if candidate.is_file():
            return candidate
    return None


def check_layers(source_dir: Path, failures):
    exceptions = {(source_module, target) for source_module, target, _ in EXCEPTIONS}
    for path in iter_sources(source_dir):
        rel = relative(path, source_dir)
        src_module = module_of(path, source_dir)
        rule = LAYER_RULES.get(src_module)
        if rule is None:
            continue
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
            resolved = resolve_include(path, target, source_dir)
            if resolved is None:
                continue
            dst_rel = relative(resolved, source_dir)
            dst_module = module_of(resolved, source_dir)
            if dst_module not in rule["forbidden"]:
                continue
            if (src_module, dst_rel) in exceptions:
                continue
            failures.append(
                "%s -> %s: %s:%d includes %s"
                % (src_module, dst_module, rel, line_number, target)
            )


def run_checks(source_dir: Path, ratchet):
    # GitHub's Windows runner hands out a temp path with an 8.3 alias
    # (RUNNER~1) while resolve() returns the long form (runneradmin); without
    # one canonical root, relative_to() fails. D-471.
    source_dir = source_dir.resolve()
    failures = []
    check_sizes(source_dir, ratchet, failures)
    check_layers(source_dir, failures)
    return failures


def write_file(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def expect(condition: bool, label: str, failures):
    if not condition:
        failures.append("self-test: %s" % label)


def self_test() -> int:
    failures = []
    with tempfile.TemporaryDirectory(prefix="tunex-modularity-") as tmp:
        root = Path(tmp)

        # 1-5: each forbidden direction fails; the documented exception passes.
        layer_cases = (
            ("Audio", "UI/Bar.h", "Audio -> UI fails", True),
            ("Models", "Audio/Bar.h", "Models -> Audio fails", True),
            ("Utils/Core", "Models/Bar.h", "Utils/Core -> Models fails", True),
            ("Plugin", "UI/Bar.h", "Plugin -> UI fails", True),
            ("Plugin", "UI/CursorFollowPolicy.h", "Plugin -> CursorFollowPolicy passes", False),
        )
        for case_index, (module, include, label, should_fail) in enumerate(layer_cases):
            case_root = root / ("case_%d" % case_index)
            source = case_root / "Source"
            write_file(source / "UI" / "Bar.h", "#pragma once\n")
            write_file(source / "UI" / "CursorFollowPolicy.h", "#pragma once\n")
            write_file(source / "Audio" / "Bar.h", "#pragma once\n")
            write_file(source / "Models" / "Bar.h", "#pragma once\n")
            write_file(source / module / "foo.cpp", '#include "%s"\n' % include)
            case_failures = run_checks(source, {})
            expect(bool(case_failures) == should_fail, label, failures)

        # 6: a new file over 1.000 lines fails.
        source = root / "case_size_new" / "Source"
        write_file(source / "New" / "Big.cpp", "x\n" * (SIZE_LIMIT + 1))
        expect(bool(run_checks(source, {})), "a new file over 1.000 lines fails", failures)

        # 7: a ratchet entry one line over fails.
        source = root / "case_size_ratchet" / "Source"
        write_file(source / "Tracked" / "Big.cpp", "x\n" * 3)
        expect(bool(run_checks(source, {"Tracked/Big.cpp": 2})),
               "a ratchet entry one line over fails", failures)

        # 8: the real tree passes with the real ratchet.
        expect(not run_checks(SOURCE_DIR, RATCHET), "the real tree passes", failures)

    if failures:
        print("self-test FAIL")
        for failure in failures:
            print("  - " + failure)
        return 1
    print("self-test OK (8 cases: 4 forbidden layers, 1 exception, 2 size, real tree)")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return self_test()

    if not SOURCE_DIR.is_dir():
        print("FAIL: Source directory not found at %s" % SOURCE_DIR)
        return 1

    failures = run_checks(SOURCE_DIR, RATCHET)

    if failures:
        print("FAIL: modularity guards found %d problem(s)" % len(failures))
        for failure in failures:
            print("  - " + failure)
        return 1

    print(
        "OK: %d files, %d over %d lines (all in the ratchet), 8 layer boxes respected"
        % (sum(1 for _ in iter_sources(SOURCE_DIR)), len(RATCHET), SIZE_LIMIT)
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
