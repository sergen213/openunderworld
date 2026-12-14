#!/usr/bin/env python3
"""Join the tested campaign legs into one input scenario. Only the first leg starts a chapter."""
import json
from pathlib import Path


def campaign(scenarios):
    route = None
    for chapter, name in enumerate(("ch01_prologue_to_avalon", "ch02_avalon_eyes_and_treasures")):
        leg = json.loads((scenarios / f"{name}.json").read_text())
        if chapter == 1:
            for section, boundary in (("avalon_exit", "pool_treasure"), ("niflheim", "beyond_the_gate")):
                steps = json.loads((scenarios.parent / "routes" / f"{section}.json").read_text())
                if not steps or not leg["steps"] or leg["steps"][-1]["step"] != boundary:
                    raise ValueError(f"missing continuation after {boundary}")
                leg["steps"].extend(steps)
        placed = {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"} & leg.keys()
        if (leg.get("start_chapter") != chapter or placed or not leg["steps"]
                or any("fixtures" in step for step in leg["steps"])):
            raise ValueError(f"{name} must be a chapter input recording without fixtures")
        if route is None:
            route = dict(version=leg["version"], name="campaign_yacht", chapter="01 No Illusions to 03 Niflheim",
                         walkthrough=leg["walkthrough"], start_chapter=0, cinematics=True,
                         note="Start in the burning manor and follow the yacht transition. Cross the serpent gate and collect the first eleven treasures.", steps=[])
        else:
            boundary = route["steps"][-1].get("until", {})
            if boundary.get("probe") != "world.chapter" or boundary.get("eq") != chapter:
                raise ValueError(f"missing in-game transition to chapter {chapter}")
        # The walkthrough splits the Mediterranean into sections within one game chapter.
        section = chapter + 1
        for step in leg["steps"]:
            route["steps"].append({**step, "step": f"c{section:02d}_{step['step']}"})
            if step["step"] == "beyond_the_gate":
                section = 3
    return route


if __name__ == "__main__":
    print(json.dumps(campaign(Path(__file__).resolve().parents[1] / "tests/selftests"), indent=2))
