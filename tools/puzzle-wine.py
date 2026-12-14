#!/usr/bin/env python3
"""Compare PC state intervals with native puzzle clips, including the first three ticks after each exit."""
import argparse
import json
import math
from pathlib import Path
from typing import NamedTuple


class Sample(NamedTuple):
    tick: int
    label: str
    position: tuple
    yaw: float | None
    weight: float | None
    held: int | None
    grip: tuple = ()


def grip_distances(key, bones):
    """Use positions from one frame of one engine. The two room origins need not coincide."""
    if len(key) != 3:
        raise ValueError("missing grip coordinates")
    return tuple(math.dist(key, bones[bone]) for bone in ("55", "71"))


def windows(samples, labels):
    """Keep only the active interval, plus exit samples for the delayed grip blend."""
    active, end, last = [], None, None
    for sample in samples:
        if sample.label in labels and last is None:
            raise ValueError(f"missing entry sample before {sample.tick}")
        if (active or sample.label in labels) and sample.tick != last + 1:
            raise ValueError(f"missing tick after {last}")
        for value in (*sample.position, sample.yaw, sample.weight, *sample.grip):
            if value is not None and not math.isfinite(value):
                raise ValueError(f"nonfinite measurement at {sample.tick}")
        last = sample.tick
        if active and sample.label != active[0].label and end is None:
            end = len(active)
        if end is not None and (len(active) == end + 3 or sample.label in labels):
            if len(active) < end + 3:
                raise ValueError(f"overlapping windows at {sample.tick}")
            yield active, end
            active, end = [], None
        if active or sample.label in labels:
            active.append(sample)
    if active:
        if end is None or len(active) != end + 3:
            raise ValueError(f"truncated interval at {active[0].tick}")
        yield active, end


def pc_samples(path):
    with path.open() as stream:
        header = next(stream, "").split()
        if header[:2] != ["tick", "state"] or header[5:8] != ["px", "py", "pz"] or header[11:13] != ["yaw", "inputs"]:
            raise ValueError(f"{path} needs a Wine chart trace")
        for line in stream:
            row = line.split()
            extra = dict(x.split("=", 1) for x in row[13:] if x.startswith("var_"))
            # Earlier captures used the inventory pointer for var_held. Require the independent carried pointer.
            uid = int(extra["var_held"], 16) if "var_carried" in extra else None
            if uid is not None and bool(uid) != bool(int(extra["var_carried"], 16)):
                raise ValueError(f"{path} inconsistent held UID at {row[0]}")
            weight = float(extra["var_l1a4"]) if "var_l1a4" in extra else None
            grip = ()
            if uid and "var_keyx" in extra and "var_b55x" in extra:
                def point(label):
                    return [float(extra["var_" + label + axis]) for axis in "xyz"]
                grip = grip_distances(point("key"), {"55": point("b55"), "71": point("b71")})
            yield Sample(int(row[0]), row[1], tuple(map(float, row[5:8])), float(row[11]), weight, uid, grip)


def native_samples(stream, origin):
    for line in stream:
        row = json.loads(line)
        shift = row.get("unit_origin", origin)
        if shift is None or len(shift) != 3 or len(row["player"]) != 3:
            raise ValueError("missing room coordinates, supply --origin for an older single-room trace")
        position = tuple(x - d for x, d in zip(row["player"], shift))
        yaw = math.degrees(row["yaw"]) if "yaw" in row else None
        grip = ()
        if row["held"] and "contact_bones" in row:
            key = row.get("objects", {}).get(str(row["held"]), {}).get("position")
            if key is not None:
                grip = grip_distances(key, row["contact_bones"])
        yield Sample(row["tick"], row["clip"], position, yaw, row["upper_weight"], row["held"], grip)


def measure(pair, native):
    state, clip, filename = pair
    (pc, count), = windows(pc_samples(Path(filename)), {state})
    actual, size = native
    if clip != actual[0].label:
        raise ValueError(f"expected clip {clip}, saw {actual[0].label} at {actual[0].tick}")
    positions = [math.dist(a.position, b.position) for a, b in zip(pc[:count], actual[:size])]
    angles = [abs(math.remainder(a.yaw - b.yaw, 360)) for a, b in zip(pc[:count], actual[:size]) if b.yaw is not None]
    result = dict(capture=filename, state=int(state), clip=clip, pc_tick=pc[0].tick, native_tick=actual[0].tick,
                  pc_duration=count, native_duration=size, duration_delta=size - count,
                  max_position_delta_tick=positions.index(max(positions)),
                  max_position_error=max(positions), exit_position_error=math.dist(pc[count].position, actual[size].position),
                  exit_delta=[b - a for a, b in zip(pc[count].position, actual[size].position)],
                  max_yaw_error_deg=max(angles, default=None))
    held = [(i, a, b) for i, (a, b) in enumerate(zip(pc[:count], actual[:size])) if a.grip and a.held == b.held]
    if held:
        if any(not b.grip for _, _, b in held):
            raise ValueError("missing native contact bones or carried object, check --report-objects")
        result["grip"] = {"samples": len(held)}
        for j, bone in enumerate(("55", "71")):
            i, a, b = max(held, key=lambda row: abs(row[1].grip[j] - row[2].grip[j]))
            result["grip"][bone] = dict(delta_tick=i, max_error=abs(a.grip[j] - b.grip[j]),
                                        pc=a.grip[j], native=b.grip[j])
    for key in ("held", "weight"):
        if all(getattr(a, key) is None for a in pc):
            result[key] = None
            continue
        if any(getattr(a, key) is None for a in pc):
            raise ValueError(f"incomplete {key} record in {filename}")
        mismatch = next((i for i, (a, b) in enumerate(zip(pc, actual))
                         if not math.isclose(getattr(a, key), getattr(b, key), abs_tol=0.00002)), None)
        result[key] = {"matched": mismatch is None and size == count, "first_delta_tick": mismatch}
        if mismatch is not None:
            result[key].update(pc=getattr(pc[mismatch], key), native=getattr(actual[mismatch], key))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("--window", nargs=3, action="append", required=True, metavar=("STATE", "CLIP", "PC_TSV"))
    parser.add_argument("--origin", type=float, nargs=3, metavar=("X", "Y", "Z"))
    args = parser.parse_args()
    try:
        with args.native.open() as stream:
            runs = windows(native_samples(stream, args.origin), {pair[1] for pair in args.window})
            results = [measure(pair, sample) for pair, sample in zip(args.window, runs, strict=True)]
        ok = all(r["duration_delta"] == 0 and all(r[k] is None or r[k]["matched"] for k in ("held", "weight"))
                 for r in results)
        print(json.dumps({"timing_matched": ok, "windows": results}, allow_nan=False))
        return int(not ok)
    except (OSError, ValueError, KeyError, TypeError, IndexError, AttributeError, OverflowError) as error:
        print(json.dumps({"timing_matched": False, "error": str(error)}))
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
