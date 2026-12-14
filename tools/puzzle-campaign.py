#!/usr/bin/env python3
"""Join the tested campaign legs into one input scenario. Only the first leg starts a chapter."""
import json
from pathlib import Path


def campaign(scenarios):
    route = None
    for chapter, name in enumerate(("ch01_prologue_to_avalon", "ch02_avalon_eyes_and_treasures")):
        leg = json.loads((scenarios / f"{name}.json").read_text())
        if chapter == 1:
            exit_steps = json.loads((scenarios.parent / "routes/avalon_exit.json").read_text())
            if not exit_steps or not leg["steps"] or leg["steps"][-1]["step"] != "pool_treasure":
                raise ValueError("missing continuation at the Avalon pool")
            leg["steps"].extend(exit_steps)
        placed = {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"} & leg.keys()
        if (leg.get("start_chapter") != chapter or placed or not leg["steps"]
                or any("fixtures" in step for step in leg["steps"])):
            raise ValueError(f"{name} must be a chapter input recording without fixtures")
        if route is None:
            route = dict(version=leg["version"], name="campaign_yacht", chapter="01 No Illusions to 02 The Path to Avalon",
                         walkthrough=leg["walkthrough"], start_chapter=0, cinematics=True,
                         note="Start in the burning manor and follow the yacht transition. Collect the first ten treasures and cross the serpent gate to the Kraken stairs.", steps=[])
        else:
            boundary = route["steps"][-1].get("until", {})
            if boundary.get("probe") != "world.chapter" or boundary.get("eq") != chapter:
                raise ValueError(f"missing in-game transition to chapter {chapter}")
        for step in leg["steps"]:
            route["steps"].append({**step, "step": f"c{chapter + 1:02d}_{step['step']}"})
    return route


if __name__ == "__main__":
    print(json.dumps(campaign(Path(__file__).resolve().parents[1] / "tests/selftests"), indent=2))
