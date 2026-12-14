#!/usr/bin/env python3
"""Compare native replay reports or stream puzzle logs to the first differing tick."""
import argparse
import json
from itertools import zip_longest
from pathlib import Path


def read_report(path):
    data = json.loads(path.read_text())
    if "results" in data:
        rows = data["results"]
        if data["planned"] != len(rows) or data["executed"] != len(rows) or data["not_run"] or not rows:
            raise ValueError("incomplete suite")
    else:
        rows = [data]
    cases = {}
    for row in rows:
        name = row["scenario"]
        if not name or row.get("puzzle_id", name) != name or name in cases:
            raise ValueError(f"invalid or duplicate scenario {name!r}")
        if (row["passed"] is not True or row["script_failures"] or not row["steps"]
                or row.get("exit_code", 0) or row.get("failure_reason")):
            raise ValueError(f"{name} failed {row.get('failure_reason', '')}")
        timing = row["timing"]
        if (timing["simulation_hz"] != 60 or timing["render_hz"] != data.get("render_hz", timing["render_hz"])
                or not row["sim"] or row["ticks"] <= 0):
            raise ValueError(f"{name} has invalid simulation or timing data")
        if data.get("rt_requested") in ("full", "shadows") and not row["rt_active"]:
            raise ValueError(f"{name} did not trace rays as requested")
        for step in row["steps"]:
            if (step["passed"] is not True or not step["expectations"]
                    or any(e["passed"] is not True or "actual" not in e or "expected" not in e
                           for e in step["expectations"])):
                raise ValueError(f"{name} has an unchecked or failed step {step['step']}")
        cases[name] = row
    if data["passed"] is not True or data.get("failed", 0):
        raise ValueError("run did not pass")
    return cases


def first_change(a, b, path=""):
    if isinstance(a, dict) and isinstance(b, dict):
        for key in sorted(a.keys() | b.keys()):
            if key not in a or key not in b:
                return {"field": f"{path}.{key}", "missing_from": "baseline" if key not in a else "run"}
            if a[key] != b[key]:
                return first_change(a[key], b[key], f"{path}.{key}")
    if isinstance(a, list) and isinstance(b, list):
        for index, (left, right) in enumerate(zip(a, b)):
            if left != right:
                return first_change(left, right, f"{path}[{index}]")
        if len(a) != len(b):
            return first_change(len(a), len(b), path + ".length")
    return {"field": path, "baseline": a, "observed": b}


def compare(baseline, run):
    differences = []
    for name in sorted(baseline.keys() | run.keys()):
        if name not in baseline or name not in run:
            differences.append({"scenario": name, "missing_from": "baseline" if name not in baseline else "run"})
            continue
        a, b = baseline[name], run[name]
        for field in ("chapter", "entry", "fixtures", "evidence", "cinematics", "steps", "ticks", "sim"):
            if a.get(field) != b.get(field):
                differences.append({"scenario": name, **first_change(a.get(field), b.get(field), field)})
                break
    return differences


def compare_traces(baseline, run):
    count = 0
    with baseline.open() as expected, run.open() as observed:
        for count, (left, right) in enumerate(zip_longest(expected, observed), 1):
            if left is None or right is None:
                raise ValueError(f"trace lengths differ at line {count}")
            a, b = json.loads(left), json.loads(right)
            for record in (a, b):
                if not {"tick", "player", "objects", "sounds"} <= record.keys():
                    raise ValueError(f"missing puzzle data at line {count}")
            if a != b:
                return dict(matched=False, line=count, tick=a["tick"], **first_change(a, b, "event"))
    if not count:
        raise ValueError("empty trace")
    return {"matched": True, "ticks": count}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("runs", type=Path, nargs="+")
    args = parser.parse_args()
    failed = False
    try:
        baseline = None if args.baseline.suffix == ".jsonl" else read_report(args.baseline)
    except (OSError, KeyError, ValueError, TypeError, AttributeError) as error:
        parser.error(f"{args.baseline}: {error}")
    for path in args.runs:
        result = {"file": str(path), "matched": False}
        try:
            if baseline is None:
                result.update(compare_traces(args.baseline, path))
            else:
                cases = read_report(path)
                changes = compare(baseline, cases)
                result.update(matched=not changes, cases=len(cases), changes=changes,
                              render_hz=sorted({c["timing"]["render_hz"] for c in cases.values()}),
                              drawn=sum(c["timing"]["drawn"] for c in cases.values()),
                              dropped_frames=sum(c["timing"]["dropped_frames"] for c in cases.values()))
                del cases
        except (OSError, KeyError, ValueError, TypeError, AttributeError) as error:
            result["error"] = str(error)
        print(json.dumps(result))
        failed |= not result["matched"]
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
