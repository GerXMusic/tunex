"""Check C1's real REAPER traces, including the positive and negative deliveries."""

import argparse
import re
from pathlib import Path


def fields(line):
    return dict(re.findall(r"(\w+)=([^\s]*)", line.replace("userdata: ", "")))


def read(path):
    return path.read_text(encoding="utf-8").splitlines()


def check(main, copy):
    fixture = read(main / "fixture.txt")
    assert "fixture-done" in fixture and not any(line.startswith("FAIL") for line in fixture)
    references = {
        fields(line)["guid"]: fields(line)
        for line in fixture if line.startswith("B-reopened ")
    }
    assert len(references) == 4 and {row["name"] for row in references.values()} == {"Coros"}
    source = {
        row["marker"]: row["guid"] for row in references.values() if row["source"] == "1"
    }
    assert source.keys() == {"A", "B"}
    trace = [fields(line) for line in read(main / "probe.txt") if " context " in line]
    assert trace and len({row["pid"] for row in trace}) == 1
    a_pid = trace[0]["pid"]
    for row in trace:
        if row["verified"] == "1":
            assert row["marker"] == references[row["guid"]]["marker"], row

    deliveries = {marker: [] for marker in source}
    for row in trace:
        if row.get("received", "none") == "none":
            continue
        marker, guid, instance = row["received"].split(":")
        assert row["marker"] == marker and source[marker] == guid, row
        assert any(sent.get("delivered") == row["session"] and sent["instance"] == instance
                   and sent["project"] == row["project"] and sent["guid"] == guid
                   and sent["role"] == "none"
                   for sent in trace), row
        deliveries[marker].append(row)

    a, b = deliveries["A"], deliveries["B"]
    assert a and b and {row["session"] for row in a}.isdisjoint(row["session"] for row in b)
    assert {row["doc"] for row in a}.isdisjoint(row["doc"] for row in b)
    for rows in (a, b):
        assert any(row["project"] != row["active"] for row in rows), rows
        assert any(row["role"] == "playback" and row["verified"] == "1"
                   and row.get("sequence") for row in rows), rows
    sessions_b = list(dict.fromkeys(row["session"] for row in b))
    assert len(sessions_b) >= 2, b
    assert any(row.get("session") == sessions_b[-1] and row["received"] == "none"
               for row in trace), b

    copy_fixture = read(main / "copy.txt")
    assert any(line.startswith("copy ") for line in copy_fixture)
    assert not any(line.startswith("FAIL") for line in copy_fixture)
    copy_trace = [fields(line) for line in read(copy / "probe.txt") if " context " in line]
    copy_ara = [row for row in copy_trace if "received" in row]
    assert copy_ara and all(row["pid"] != a_pid and row["marker"] == "B"
                            and row["received"] == "none" for row in copy_ara)
    assert all(row["session"] not in sessions_b for row in copy_ara)

    for marker, rows in deliveries.items():
        print(f'{marker}: {len(rows)} receipts for {source[marker]}; '
              f'{len({row["session"] for row in rows})} sessions, '
              f'{len({row["doc"] for row in rows})} ARA controllers')
    print(f'Different process: {len(copy_ara)} ARA samples, no delivery')
    print("C1 host identity controls passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("main", type=Path, help="directory with fixture.txt, copy.txt and probe.txt")
    parser.add_argument("copy", type=Path, help="second process trace directory")
    args = parser.parse_args()
    check(args.main, args.copy)
