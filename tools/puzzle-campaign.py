#!/usr/bin/env python3
"""Join the tested campaign legs into one input scenario. Only the first leg starts a chapter."""
import json
from pathlib import Path
import sys


# Both recordings play from the fire. The pillar-first path continues across the hall.
NIFLHEIM = {
    "campaign_yacht": ("hall", "climb", "jammed_switch", "heal", "drop", "pillar"),
    "ch03_southern_return": ("hall", "climb", "jammed_switch", "drop", "pillar", "south_return", "return_climb",
                             "working_switch", "crossing", "east_gear", "statue", "reverse_chains", "pool", "stairs"),
    "ch03_west_walkway": ("hall", "approach", "pillar", "return", "climb", "working_switch",
                          "crossing", "east_gear", "statue", "chains", "pool", "stairs"),
}


def streamed_steps(steps, x, y, z=None):
    """Use a fixed origin for multi-room paths, local probes for single rooms."""
    offset = {"x": x, "y": y, "z": z}
    for step in steps:
        for i, command in enumerate(step.get("plan", [])):
            if command.startswith("go "):
                _, u, v, args = command.split(maxsplit=3)
                step["plan"][i] = f"go {x + float(u):.15g} {y + float(v):.15g} {args}"
            elif command.startswith("swim ") and z is not None:
                _, u, v, w, args = command.split(maxsplit=4)
                step["plan"][i] = f"swim {x + float(u):.15g} {y + float(v):.15g} {z + float(w):.15g} {args}"
        until = step.get("until", [])
        for check in [*step["expect"], *(until if isinstance(until, list) else [until])]:
            probe = check.get("probe", "")
            if z is not None and (probe.startswith("player.pos.") or probe == "object.2794.feature.z"):
                for bound in ("min", "max", "near", "eq"):
                    if bound in check:
                        check[bound] += offset[probe[-1]]
            elif probe.startswith("player.pos."):
                check["probe"] = probe.replace("player.pos.", "player.unit_pos.")
            elif probe in ("object.220.pos.x", "object.218.pos.x"):
                check["min"] += x
    return steps


def norse_connection(scenarios):
    def room(name):
        return json.loads((scenarios / f"ch04_{name}.json").read_text())["steps"]

    path = json.loads((scenarios.parent / "routes/norse_connection.json").read_text())
    # Cinematic 160 already took us through the entrance. On the return trip
    # break the urn across the pool before going around the pile to the kit.
    entry, *gate = room("gate_room")
    swing = room("kraken_swing")
    if (entry["step"] != "enter_the_tomb" or gate[-1]["step"] != "to_the_gauntlet"
            or swing[-1]["step"] != "first_aid_kit"):
        raise ValueError("missing Norse Connection recording boundary")
    # Rest at the last dry ledge before swimming back to the moving yacht.
    landing = next(s for s in path["backtrack"] if s["step"] == "jump_the_last_break")
    landing["plan"][-1] = "wait 13.67"
    landing["duration"] = 24
    # Surface at the stern as the moving yacht comes around, before the cut.
    stern = next(s for s in path["backtrack"] if s["step"] == "approach_the_stern")
    stern["plan"].insert(0, "wait .083")
    # Room origins in the streamed Mediterranean coordinate frame.
    return [
        *streamed_steps(gate, 36927.832, -62019.769),
        *path["blast"],
        *streamed_steps(room("column_hall_perches"), 41983.992, -71193.218),
        *path["tunnel"],
        *streamed_steps(swing[:-1], 34716.367, -35164.984),
        *path["treasure"],
        *path["relic"],
        *path["backtrack"],
    ]


def ship_route(scenarios):
    """Continue on yacht 1552 after the ship-approach cinematic, without a new spawn."""
    ship = json.loads((scenarios / "ch05_boarding.json").read_text())
    steps = ship["steps"]
    if (ship.get("level") != "l1_ship_exterior" or steps[0]["step"] != "onto_the_yacht"
            or not any(step["step"] == "through_the_smoke_door" for step in steps)
            or steps[-1]["step"] != "jump_out_of_the_ship" or any("fixtures" in step for step in steps)):
        raise ValueError("missing ship recording from the yacht through the smoke door to Thailand")
    # Use one of the five kits brought back from the tomb. The vent guard
    # takes longer to reach the landing on the streamed approach.
    # Marker 13 faces across the deck. Yacht 1552 keeps rotating during the
    # approach movie; the isolated boarding spawn's world yaw is not invariant.
    heading = next(c for c in steps[0]["expect"] if c.get("probe") == "player.yaw")
    heading.update(probe="object.1552.lara.yaw", near=90)
    steps[0]["input"] = ["0.3 heal 1", "0.4 heal 0"]
    steps[0]["expect"].extend([
        {"probe": "player.health", "min": 950},
        {"probe": "world.treasures", "eq": 26},
        {"probe": "world.relics", "eq": 1},
    ])
    vents = next(step for step in steps if step["step"] == "past_the_vents")
    vents["plan"][-1] = "wait 6"

    # The streamed leap catches the right wheel of the pair (214), not the
    # left one (208). The same left input crosses to 208 before ladder 236.
    leap = next(step for step in steps if step["step"] == "step_right_and_leap_to_the_high_valves")
    leap["expect"][0]["clips"][-1] = "DICE_L_air_attach_mid"
    ladder = next(step for step in steps if step["step"] == "move_left_to_the_upper_ladder")
    ladder["expect"][0]["clips"].insert(0, "DICE_L_to_B_Left")

    # Below decks the recording crosses several rooms. Its distances still
    # refer to the ship exterior, not each hallway's own local origin.
    x, y, z = -327558.46875, 10419.7578125, 1495.2421875
    streamed_steps(steps, x, y)
    aft = next(i for i, step in enumerate(steps) if step["step"] == "through_the_aft_door_and_down")
    for step in steps[aft:]:
        until = step.get("until", [])
        for check in [*step["expect"], *(until if isinstance(until, list) else [until])]:
            probe = check.get("probe", "")
            if probe.startswith("player.unit_pos."):
                check["probe"] = probe.replace("player.unit_pos.", "player.pos.")
                for bound in ("min", "max", "near"):
                    if bound in check:
                        check[bound] += {"x": x, "y": y, "z": z}[probe[-1]]
            elif probe == "enemy.1537.pos.x":
                check["max"] += x
    return steps


def thailand_exit(scenarios):
    shrine = json.loads((scenarios / "ch09_shrine_shaft_descent.json").read_text())
    bridge = json.loads((scenarios / "ch09_maproom_gauntlet_door.json").read_text())
    if (shrine.get("level") != "l2_shrineroom" or bridge.get("level") != "l2_maproom"
            or shrine["steps"][0]["step"] != "pull_the_statue"
            or bridge["steps"][0]["step"] != "cutscene_and_gauntlet"
            or bridge["steps"][-1]["step"] != "return_to_the_yacht"
            or any("fixtures" in step for leg in (shrine, bridge) for step in leg["steps"])):
        raise ValueError("missing playable route through the shaft and map room")
    # The swing and the swim change units before the next position probe.
    shaft = streamed_steps(shrine["steps"], -8156.2578125, 8103.2578125, 579.1689453125)
    path = streamed_steps(bridge["steps"], -8156.125, 8103.4375, 41.2705078125)
    for step in path:
        # The streamed dismount lands slightly off the room intro's approach line.
        if step["step"] == "step_onto_the_wall":
            step["plan"] = ["run 145 1.5"]
        elif step["step"] == "run_toward_the_hub":
            # A shorter rope slows down before the hub clears the wall. Stay on the
            # wall through the last few units of the upswing before jumping left.
            next(c for c in step["until"] if c["probe"] == "player.speed")["max"] = 265
            step["until"].append({"probe": "player.pos.z", "min": -11566.5})
        for check in step["expect"]:
            if check.get("probe") == "world.treasures":
                check["eq"] += 2  # the lift and rune hall jars
    path[-1]["expect"].extend([{"probe": "world.treasures", "eq": 6}, {"probe": "world.relics", "eq": 0}])
    return shaft + path


def coastal_thailand(scenarios, *, from_ship=False):
    route = json.loads((scenarios / "ch07_thailand_route.json").read_text())
    room = json.loads((scenarios / "ch08_bhogavati_lift_route.json").read_text())
    descent = json.loads((scenarios.parent / "routes/bhogavati.json").read_text())["descent"]
    placed = {"load", "spawn", "chart_state", "chart_spawn", "fixtures"}
    if (route.get("start_chapter") != 2 or "level" in route or not route.get("cinematics")
            or room.get("level") != "l2_puzzleroom" or placed.intersection(route) or placed.intersection(room)
            or any("fixtures" in step for steps in (route["steps"], room["steps"], descent) for step in steps)):
        raise ValueError("Thailand must play from the yacht without fixtures")
    arrival = route["steps"][-1]
    lift = room["steps"]
    if (arrival["step"] != "approach_bhogavati" or lift[0]["step"] != "to_the_switch"
            or lift[-1]["step"] != "pull_the_repaired_switch" or descent[-1]["step"] != "enter_the_naga_courtyard"):
        raise ValueError("missing Bhogavati recording boundary")
    arrival["expect"].extend([
        {"probe": "world.unit", "eq": "l2_puzzleroom"},
        # With the film playing, 2817 can fire during the camera move; with it skipped, just after.
        {"probe": "step.events", "seq": ["cross:2943>2943", "activate:2943>2936", "checkpoint:2817>2817",
                                        "checkpoint:2936>2936", "autosave:2936>2936"]},
        {"probe": "step.events", "seq": ["activate:2943>2936", "cinematicend:2936>2936", "checkpoint:2936>2936"]},
    ])
    # The cinematic ends beside the switch, not at the room's player intro.
    lift[0]["plan"] = ["go -20729 35450 30 walk", "face 90"]
    next(c for c in lift[0]["expect"] if c.get("probe") == "world.checkpoint")["eq"] = 2936
    # The yacht route arrives hurt. Use the potion picked up before crossing to the bats.
    potion = next(s for s in lift if s["step"] == "collect_the_west_health_potion")
    potion["plan"].extend(["press heal", "wait .4"])
    potion["expect"].append({"probe": "weapon.health_packs_used", "eq": 1})
    route["steps"].extend(streamed_steps(lift, 1541.951171875, 39303.27734375))
    by_name = {step["step"]: step for step in descent}
    if not from_ship:
        # Keep moving down the stairs while the green naga is in pursuit.
        by_name["descend_the_west_passage"]["plan"][-3:] = ["run -90 2.25 jump .24", "go -22890 68200 145"]
        # Let health regenerate on the rim before using the potion.
        by_name["fend_off_the_bats"]["duration"] = 16
        # Jump onto the scale before the lip triggers a step down.
        by_name["raise_the_right_arm_to_light_the_courtyard"]["plan"][0] = "run 90 1.45 jump .7"
    by_name["mount_shivas_right_hand"]["plan"][3] = "run 2 .81 jump .16"
    weight = by_name["push_the_weight_beside_the_pan"]
    # The uninterrupted approach faces 1.63 degrees farther east. Steer
    # right of the stick's straight-ahead dead zone to clear the corner.
    if from_ship:
        weight["input"] = ["0 interact 1", "0 forward 0.84231", "0 right 0.539",
                           "4.1 forward 0", "4.1 right 0", "4.1 interact 0"]
    else:
        weight["input"] = ["0 interact 1", "0 forward 1", "4.1 forward 0", "4.1 interact 0"]
    weight["duration"] = 6.25
    route["steps"].extend(descent)
    route["steps"].extend(thailand_exit(scenarios))
    room_steps = {s["step"]: s for s in route["steps"]}
    # The fifth drop already brings Lara within range of 2601. Its +96
    # sound fires on approach, before the long wait and the actual pickup.
    treasure = room_steps["treasure_27"]["expect"]
    chime = next(c for c in treasure if c.get("probe") == "step.sounds")
    treasure.remove(chime)
    room_steps["drop_5"]["expect"].append(chime)
    # Wait for both ambient sounds on the ledge. Only the joint sound
    # belongs to the panel; the other two follow the room's random timers.
    ledge = room_steps["onto_the_ring_ledge"]
    ambient = {"probe": "step.sounds", "has": ["script:2714:160", "script:2714:152"]}
    ledge.update(duration=120, until=[{"probe": "player.state", "eq": "idle"}, ambient])
    ledge["expect"].append(ambient)
    panel = room_steps["walk_the_panel_round"]
    sounds = next(c for c in panel["expect"] if c.get("probe") == "step.sounds")
    sounds["has"] = ["joint:2667:1", "joint:2667:3"]
    # The power-down movie outlasts the timer on plane 2638. The calls
    # and removal happen during playback, not after control returns.
    crossing = room_steps["through_the_exit_to_the_broken_bridge"]
    fade = room_steps["the_gauntlet_fades"]["expect"]
    removal = next(c for c in fade if "calls" in c)
    fade.remove(removal)
    crossing["expect"].extend([removal, {"probe": "inventory.has.g_gauntletleft", "eq": False}])
    route["chapter"] = "07 The Remnants to 10 A Puppet No Longer"
    route["note"] = ("From the yacht through the temple and the Shiva/Kali cinematic. Release both restraints, "
                     "ride the lift down crouched, rappel from the naga and cross the beams into the ruins. "
                     "Retrieve both gems and cross the pits. Lower both hands, insert the gems, "
                     "align both mirrors, pull down the naga, swing through the shaft, rotate the map bridge "
                     "and swim through the gates to the yacht and the Manor transition.")
    return route


def thailand_from_ship(scenarios):
    """Continue the west walkway run, keeping its relic, pickups, damage and combat history."""
    steps = coastal_thailand(scenarios, from_ship=True)["steps"]
    by_name = {s["step"]: s for s in steps}
    # Release fire when the walkway clears. The earlier ship fights affect
    # where the naga and bats are when Lara reaches the shrine.
    by_name["shoot_the_naga_in_the_walkway"].update(
        input=["0 aim 1", ".12 fire 1", "10.35 fire 0", "11.8 aim 0"], duration=12.2)
    by_name["lower_the_right_arm"]["plan"][-1] = "wait 17.4"
    by_name["treasure_28"]["plan"][-1] = "wait 1.95"
    by_name["ch10_treasure_29"]["plan"][-1] = "wait 2.2"
    by_name["turn_the_wheel"]["plan"][-1] = "wait 5.516667"
    # 2562 was checked at the end of the ship escape, before the boat settles.
    boat = by_name["on_the_boat"]
    boat["expect"] = [c for c in boat["expect"] if c.get("probe") != "step.events"]
    boat["expect"].extend([{"probe": "world.treasures", "eq": 0}, {"probe": "world.relics", "eq": 0},
                           {"probe": "weapon.health_packs_used", "eq": 0}])
    for step in steps:
        for check in step["expect"]:
            probe = check.get("probe")
            if probe in ("world.treasures", "world.relics", "weapon.health_packs_used"):
                check["eq" if "eq" in check else "min"] += {
                    "world.treasures": 26, "world.relics": 1, "weapon.health_packs_used": 2
                }[probe]
    heal = next(c for c in by_name["recover_under_the_walkway"]["expect"] if c.get("probe") == "player.health")
    heal["near"], heal["tol"] = heal.pop("eq") * 7 / 6, 0.1
    # Fight the extra pursuer at the head of the steps, before jumping down.
    stairs = by_name["descend_the_west_passage"]
    stairs["plan"][2:2] = ["fight 5600 26", "wait .5", "go -19700 76500 115"]
    stairs["duration"] = 65
    stairs["expect"].append({"probe": "step.health_min", "min": 1})
    # The extra fight can kill the green naga before Lara reaches the lions.
    by_name["between_the_lions"]["expect"] = [
        c for c in by_name["between_the_lions"]["expect"] if c.get("probe") != "enemies.nearest_uid"
    ]
    by_name["shoot_the_pursuer"]["expect"].extend([
        {"probe": "enemy.2049.alive", "eq": False}, {"probe": "enemy.2050.exists", "eq": False}
    ])
    # Get clear of the shrine once the gate shot has released control. Staying
    # against the lotus leaves a bat above the muzzle, inside biting range.
    by_name["open_the_first_pair_of_grates"]["plan"] = ["wait 7", "go -25375 34332 55", "fight 3600 21", "wait .6"]
    return steps


def manor_to_mexico(scenarios, *, from_thailand=False):
    route = json.loads((scenarios / "ch11_crypt_to_chapel.json").read_text())
    mexico = json.loads((scenarios / "ch12_trailstart_ride_in.json").read_text())
    placed = {"load", "spawn", "chart_state", "chart_spawn", "fixtures"}
    if (route.get("start_chapter") != 3 or "level" in route
            or mexico.get("start_chapter") != 4 or "level" in mexico
            or placed.intersection(route) or placed.intersection(mexico)
            or any("fixtures" in step for leg in (route, mexico) for step in leg["steps"])):
        raise ValueError("Croft Manor must lead into Mexico without fixtures")
    exit_room = route["steps"][-1]
    ride = mexico["steps"][0]
    if (exit_room["step"] != "drop_into_the_tech_room_and_depart_for_mexico"
            or ride["step"] != "chapter_ride"):
        raise ValueError("missing Croft Manor to Mexico recording boundary")
    # Hand off before the opening movie mounts Lara and before checkpoint 5485.
    exit_room["until"] = {"probe": "world.chapter", "eq": 4}
    # The rolling head, patrols, timed jets and ambushes differ by entry route.
    # Record just those controls, sharing every puzzle and collision assertion.
    by_name = {s["step"]: s for s in mexico["steps"]}
    controls = json.loads((scenarios.parent / "routes/mexico_approaches.json").read_text())
    for group in ("both", "prologue" if from_thailand else "manor"):
        for name, inputs in controls[group].items():
            if inputs.keys() - {"plan", "input", "duration", "until"}:
                raise ValueError(f"expected ordinary controls for {name}")
            for key, value in inputs.items():
                if key == "until" and value is None:
                    # The slower joined bike uses the full duration on the skull stairs.
                    del by_name[name][key]
                else:
                    by_name[name][key] = value
    # The extra relic raises the health restored on this bank. Check the measured total.
    health = next(c for c in by_name["tranquilize_the_jaguar"]["expect"] if c.get("probe") == "player.health")
    if from_thailand:
        del health["eq"]
        health.update(near=673.333, tol=0.1)
        by_name["tranquilize_the_jaguar"]["expect"].append({"probe": "step.health_lost", "eq": 0})
    else:
        health["eq"] = 631.6666259765625
    for step in mexico["steps"]:
        for check in step["expect"]:
            if check.get("probe") == "world.treasures":
                check["eq"] += 13
            elif check.get("probe") == "world.relics":
                check["eq"] += 1
            elif check.get("probe") == "weapon.health_packs_used":
                check["eq"] += 15 if from_thailand else 5
    ride["expect"].extend([
        {"probe": "world.treasures", "eq": 13},
        {"probe": "world.relics", "eq": 1},
        {"probe": "step.teleports", "eq": 1},
    ])
    by_name["remount_at_the_throne_room"]["expect"].append({"probe": "world.relics", "eq": 1})
    mexico["steps"][-1]["expect"].extend([{"probe": "world.treasures", "eq": 23},
                                            {"probe": "world.relics", "eq": 2}])
    route["steps"].extend(mexico["steps"])
    route["chapter"] = "11 Protected by the Dead to 15 Land of the Dead"
    route["note"] += " " + mexico["note"]
    return route


def manor_from_thailand(scenarios):
    """Continue from the yacht trigger with the actual prologue visit still in the save."""
    steps = manor_to_mexico(scenarios, from_thailand=True)["steps"]
    by_name = {s["step"]: s for s in steps}
    # The tomb relic save and reload were recorded in this same test, before the six in the Manor.
    # The crew and Thailand wildlife account for 793 shots on this approach.
    # Both crypt urns must still break by melee, without spending another round.
    carried = {"world.treasures": 32, "world.relics": 1, "weapon.shots_fired": 793,
               "save.saves": 1, "save.loads": 1}
    for step in steps:
        for check in step["expect"]:
            probe = check.get("probe")
            if probe in carried:
                check["eq" if "eq" in check else "min"] += carried[probe]
    # The earlier bat attacks leave Lara below the healing threshold. She uses
    # kit 4756 fighting at the lower bar; 4755 is the only kit left by the pad.
    for name, count in (("reload_near_bar", 0), ("lower_corridor_first_aid", 1)):
        checks = by_name[name]["expect"]
        next(c for c in checks if c.get("probe") == "world.health_packs")["eq"] = count
        checks.append({"probe": "weapon.health_packs_used", "eq": 11})
    health = next(c for c in by_name["collect_chapel_relic"]["expect"] if c.get("probe") == "player.health")
    del health["eq"]
    # After the pad fight Lara has 571.67 HP. The relic adds 300, not a full refill.
    health.update(near=871.667, tol=0.1)
    by_name["collect_chapel_relic"]["expect"].extend([
        {"probe": "step.health_delta", "near": 300, "tol": 0.1},
        {"probe": "player.health_max", "near": 1000 * 8 / 6, "tol": 0.1},
    ])
    by_name["up_and_round_the_pit"]["plan"][0] = "go -15000 1900 100"
    by_name["first_crypt_urn"]["plan"][0] = "wait .133333"
    by_name["catch_wall_pole"]["plan"][0] = "wait 1.3"
    by_name["mount_relocated_pole_and_jump_to_band"]["plan"][4] = "wait 1.4"
    by_name["return_through_relic_corridor_to_octagon"]["duration"] += 15
    by_name["race_to_right_handholds"]["plan"][2] = "go -4700 1180 90"
    # On the return visit, regrip the pillar off the stair lip and nudge it
    # against the broken column after the long push.
    by_name["slide_pillar_between_stair_columns"]["plan"] = ["face -78", "wait 0.35", "push 0 -1 2.2", "wait 1.8"]
    pillar = by_name["push_pillar_between_cage_and_broken_column"]
    pillar["plan"][9] = "push 0 -1 1.5"
    pillar["plan"][-1:-1] = ["push 0 -1 .9", "wait 1"]
    pillar["duration"] = 25
    beam = by_name["traverse_around_beam_and_column"]
    beam["plan"].append("wait 0.5")
    beam["duration"] = 10
    by_name["meet_zip_and_winston_in_the_main_hall"]["plan"] = ["wait 1.616667"]
    pillar["expect"].extend([
        {"probe": "object.4674.uberslide.1.x", "near": -2853, "tol": 5},
        {"probe": "object.4674.uberslide.1.y", "near": 2734, "tol": 5},
    ])
    by_name["drop_into_the_tech_room_and_depart_for_mexico"]["expect"].extend([
        {"probe": "weapon.health_packs_used", "eq": 15},
        {"probe": "world.health_packs", "eq": 0},
    ])
    by_name["reach_the_temple_stairs"]["expect"].append({"probe": "world.relics", "eq": 2})
    for name in ("descend_between_the_serpents", "the_cinematic_parks_the_bike_before_the_pit"):
        by_name[name]["expect"].append({"probe": "step.health_lost", "eq": 0})
    by_name["ride_on_from_the_serpent_pit"]["expect"].append({"probe": "world.treasures", "eq": 47})
    return steps


def helheim_retry(scenarios):
    route = json.loads((scenarios / "ch19_arctic_sea_from_ice.json").read_text())
    retry = json.loads((scenarios.parent / "routes/helheim_retry.json").read_text())
    steps = route["steps"]
    names = [step["step"] for step in steps]
    del steps[names.index("reload_with_treasure_26_and_the_relic") + 1:]
    steps[names.index("pull_up_and_claim_the_arctic_relic") + 1:
          names.index("enter_the_open_door_and_reach_the_yggdrasil_passage")] = retry["steps"]
    if (route.get("start_chapter") != 7 or {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"} & route.keys()
            or any("fixtures" in step for step in steps)):
        raise ValueError("the Helheim retry must play from the ice without fixtures")
    by_name = {step["step"]: step for step in steps}
    for name, checks in retry["expect"].items():
        by_name[name]["expect"].extend(checks)
    route.update(name="ch19_relic_death_to_portal", chapter="19 Helheim · Relic and checkpoint retry",
                 note="Start on the ice. Collect the relic and drop into Eitr before saving. "
                      "Respawn at the portal, cross into the passage and reload there with the relic.")
    return route


def arctic_sea(scenarios):
    route = json.loads((scenarios / "ch19_arctic_sea_from_ice.json").read_text())
    arena = json.loads((scenarios / "ch21_platform_ride.json").read_text())
    placed = {"load", "spawn", "chart_state", "chart_spawn", "fixtures"}
    if (route.get("start_chapter") != 7 or "level" in route or arena.get("level") != "l7_yggdrasil_end"
            or placed.intersection(route) or placed.intersection(arena)
            or any("fixtures" in step for leg in (route, arena) for step in leg["steps"])):
        raise ValueError("Arctic Sea must play from the ice without fixtures")
    # The chapter recording already dropped off the entry walkway and finished cinematic 8261.
    _, _, *steps = arena["steps"]
    if (route["steps"][-1].get("until") != {"probe": "world.checkpoint", "eq": 8261}
            or steps[0]["step"] != "first_phase_starts"
            or steps[-1].get("until") != {"probe": "world.checkpoint", "eq": 8138}):
        raise ValueError("missing Midgard Serpent recording boundary")
    by_name = {s["step"]: s for s in steps}
    # Arrive injured, with Mjolnir already selected from fighting the yeti in the hall.
    steps[0]["plan"] = ["press heal", "wait 21"]
    steps[0]["expect"].append({"probe": "player.health", "min": 950})
    fight = by_name["draw_the_hammer_and_fight_the_waterfall_thrall"]["plan"]
    if fight[4:8] != ["press weapon", "wait .35", "press weapon", "wait .35"]:
        raise ValueError("missing local hammer selection")
    fight[4:8] = ["wait 1.15"]
    # Wait for the leading corner from the streamed walkway rather than jumping on arrival.
    by_name["wait_for_a_stone"]["until"][0]["max"] = 25704
    # After the second cinematic leave the hub on the inside of the broken lip.
    by_name["return_to_the_front_and_drink_a_potion_before_the_long_drop"]["plan"][0] = "go -6660 6420 95"
    # Each band consists of twelve separate grips. The streamed route reaches
    # different sections of both rotating bands, then the same fixed grips.
    for name in ("jump_from_the_highest_stone_to_the_turning_cylinder", "jump_up_as_the_opposite_ring_passes_overhead"):
        for check in by_name[name]["expect"]:
            if check.get("probe") == "player.ledge":
                check["eq"] = {1998: 1995, 1993: 1983}[check["eq"]]
    leap = by_name["jump_from_the_highest_stone_to_the_turning_cylinder"]
    leap["plan"].pop(0)  # the streamed stone is already in phase
    leap["duration"] = 4
    del leap["note"]
    by_name["jump_up_as_the_opposite_ring_passes_overhead"]["plan"] = ["wait 2.35", "press jump", "wait 1.85"]
    by_name["jump_from_the_turning_ring_to_the_fixed_panel"]["plan"].insert(0, "wait 1")
    catch = by_name["jump_back_up_and_catch_the_top_ring"]
    catch["plan"] = ["press jump", "wait 3.6", "press jump", "wait 2"]
    catch["duration"] = 8
    del catch["note"]
    by_name["drop_onto_the_buttress_and_slide_to_the_final_support"]["plan"] = ["press drop", "wait 10"]
    for name in ("save_on_the_orbit", "restore_on_the_orbit"):
        for check in by_name[name]["expect"]:
            if check.get("probe") in ("save.saves", "save.loads"):
                check["eq"] += 3  # three manual saves and loads before entering the arena
    route["steps"].extend(streamed_steps(steps, 59121.484375, -178559.890625))
    route["chapter"] = "19 Helheim to 21 Out of Time"
    route["note"] += " Ride the moving stones, expose all three supports and break them to reach the monastery end save."
    return route


def andaman_wall_kicks(scenarios):
    route = json.loads((scenarios / "ch18_container_climb.json").read_text())
    steps = route["steps"]
    names = [s["step"] for s in steps]
    detour = json.loads((scenarios.parent / "routes/andaman.json").read_text())["wall_kicks"]
    # The guard can hit Lara during the landing on the long stack on this approach.
    steps[names.index("jump_to_long_stack")]["plan"].append("wait .45")
    steps[names.index("to_the_lone_container"):names.index("onto_the_double_stack")] = detour
    route["name"] = "ch18_wall_kicks"
    route["chapter"] = "18 Rituals Old: wall jumps between the double stacks"
    route["note"] = ("Kick off both walls, pull up on the west stack, jump across for the kit "
                     "and rejoin the route to Natla's cell and the Arctic Sea.")
    return route


def andaman_to_monastery(scenarios):
    route = json.loads((scenarios / "ch18_container_climb.json").read_text())
    arctic = arctic_sea(scenarios)
    placed = {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"}
    if (route.get("start_chapter") != 6 or placed.intersection(route)
            or any("fixtures" in step for step in route["steps"])):
        raise ValueError("Andaman Sea must play from the bow without fixtures")
    exit_room = route["steps"][-1]
    ice = arctic["steps"][0]
    if (exit_room.get("until") != {"probe": "world.chapter", "eq": 7} or ice["step"] != "under_the_ice"):
        raise ValueError("missing Andaman Sea to Arctic Sea recording boundary")
    exit_room["expect"].append({"probe": "step.events", "has": ["cinematicend:1387>1387"]})
    # The chapter load resets health and supplies but not the running combat counters.
    ship_shots = 49
    ice["expect"].extend([
        {"probe": "step.events", "seq": ["activate:l7_thin_ice/19597>9071", "cinematicend:9071>9071"]},
        {"probe": "world.chapter", "eq": 7},
        {"probe": "inventory.health_packs", "eq": 0},
        {"probe": "player.health", "eq": 1000},
        {"probe": "weapon.shots_fired", "eq": ship_shots},
        {"probe": "weapon.health_packs_used", "eq": 1},
    ])
    for step in arctic["steps"][1:]:
        for check in step["expect"]:
            probe = check.get("probe")
            if probe == "weapon.health_packs_used":
                check["eq"] += 1
            elif probe == "weapon.shots_fired":
                check["min"] += ship_shots
    arctic["steps"][-1]["expect"].extend([
        {"probe": "world.treasures", "eq": 18},
        {"probe": "world.relics", "eq": 1},
    ])
    route["steps"].extend(arctic["steps"])
    route["chapter"] = "18 Rituals Old to 21 Out of Time"
    route["note"] += " " + arctic["note"]
    return route


def mexico_alternative(scenarios, recording):
    route = json.loads((scenarios / "ch12_trailstart_ride_in.json").read_text())
    steps = route["steps"]
    names = [s["step"] for s in steps]
    routes = scenarios.parent / "routes"
    route["name"] = recording
    if recording == "ch13_calendar_retry":
        steps[names.index("turn_toward_the_ball_court"):] = json.loads((routes / "xibalba_retry.json").read_text())
        route["chapter"] = "12 The Unnamed Days to 13 Xibalba"
        route["note"] = "Miss the gate. Ride back across both pits, adjust just the first outer ring and retry."
    else:
        # Leaving with the lower outlet active triggers its effect, not the upper outlet's.
        leave = steps[names.index("leave_the_pool_by_the_entrance_stairs")]
        calls = next(c["calls"] for c in leave["expect"] if "calls" in c)
        calls[calls.index("5594:54")] = "5593:54"
        steps[names.index("push_the_rune_pillar_into_the_hollow"):names.index("jump_down_to_the_rocks")] = json.loads(
            (routes / "pool_chin.json").read_text())
        # The lower climb rejoins with the shorter stone pull and the prologue's ramp line.
        controls = json.loads((routes / "mexico_approaches.json").read_text())
        by_name = {s["step"]: s for s in steps}
        for group, name in (("manor", "pull_the_stone_away_from_the_wall"),
                            ("prologue", "cross_the_first_pit_on_the_raised_ramp")):
            by_name[name]["plan"] = controls[group][name]["plan"]
        route["note"] = ("Climb the lower chin rope without pumping. Cross the broken beams, reach the relic "
                         "via the moved pillar, catch the upper chin from the hammer and ride out of Xibalba.")
    return route


def reveal_recovery(scenarios):
    route = json.loads((scenarios / "ch16_tunnel_door.json").read_text())
    steps = route["steps"]
    names = [s["step"] for s in steps]
    recovery = json.loads((scenarios.parent / "routes/valgrind_reveal.json").read_text())
    steps[names.index("watch_the_fourth_beam_unlock_the_gate") + 1:] = recovery[2:]
    steps[names.index("save_at_top_of_spiral"):names.index("ride_past_the_first_thrall")] = recovery[:2]
    route.update(name="ch16_reveal_recovery", chapter="16 Gate of the Dead",
                 note="Fall from the crown after the fourth beam. Walk away after respawn without a manual reload.")
    return route


def timed_vaults(scenarios):
    route = json.loads((scenarios / "ch16_tunnel_door.json").read_text())
    steps = route["steps"]
    gate = next(i for i, step in enumerate(steps) if step["step"] == "slide_the_valgrind_gate_apart")
    steps[gate + 1:] = json.loads((scenarios.parent / "routes/valhalla_vaults.json").read_text())
    if (route.get("start_chapter") != 5 or steps[-1]["step"] != "enter_the_hammer_hall_and_break_the_reward_jar"
            or {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"}.intersection(route)
            or any("fixtures" in step for step in steps)):
        raise ValueError("both timed vaults must be reachable from the tunnel without fixtures")
    route.update(name="ch17_timed_vaults", chapter="16 Gate of the Dead to 17 Valhalla",
                 note="Let the first timed door close. Ride the north loop for the relic, then retry the "
                      "treasure door. Operate both inside releases and reach the hammer hall.")
    return route


def spiral_recovery(scenarios):
    route = json.loads((scenarios / "ch16_tunnel_door.json").read_text())
    steps = route["steps"]
    descent = next(i for i, step in enumerate(steps) if step["step"] == "ride_past_the_first_thrall")
    del steps[descent + 1:]
    retry = dict(steps[-1], step="ride_past_the_first_thrall_again")
    steps.extend(json.loads((scenarios.parent / "routes/spiral_fall.json").read_text()))
    steps.append(retry)
    route.update(name="ch16_spiral_recovery", chapter="16 Gate of the Dead",
                 note="Park on the lower road and jump into the central shaft. After the fall, "
                      "remount at the top and descend again without losing the first treasure.")
    return route


def gate_to_monastery(scenarios):
    route = json.loads((scenarios / "ch16_tunnel_door.json").read_text())
    steps = route["steps"]
    if (route.get("start_chapter") != 5 or steps[-1]["step"] != "mjolnir"
            or {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"}.intersection(route)
            or any("fixtures" in step for step in steps)):
        raise ValueError("Jan Mayen must play from the tunnel to the ship without fixtures")
    ship = andaman_to_monastery(scenarios)
    # We have the hammer equipped. Switch back to pistols, then allow a hit on the long stack.
    bow = {step["step"]: step for step in ship["steps"]}
    bow["on_the_bow"].update(input=["0.1 weapon 1", "0.3 weapon 0"], duration=1.75)
    bow["jump_to_long_stack"]["plan"].append("wait .5")
    # Jan Mayen contributes 18 finds, 9 heals, 221 shots and one save/restore pair.
    # The fight from this approach takes one more round than the direct ship start.
    carry = {"world.treasures": 18, "weapon.health_packs_used": 9, "weapon.shots_fired": 221,
             "save.saves": 1, "save.loads": 1}
    for step in ship["steps"]:
        if step["step"] == "under_the_ice":
            carry["weapon.shots_fired"] += 1
        for check in step["expect"]:
            probe = check.get("probe")
            if probe in carry:
                check["eq" if "eq" in check else "min"] += carry[probe]
    steps.extend(ship["steps"])
    route["chapter"] = "16 Gate of the Dead to 21 Out of Time"
    route["note"] += " " + ship["note"]
    return route


def northern_continuation(scenarios):
    """Same puzzles as the chapter start, with the inventory and moving platforms reached from Mexico."""
    steps = gate_to_monastery(scenarios)["steps"]
    by_name = {s["step"]: s for s in steps}
    controls = json.loads((scenarios.parent / "routes/northern_approach.json").read_text())
    for name, plan in controls.items():
        by_name[name]["plan"] = plan

    # The spiders can delay the climb. Start timing the leap from the rising
    # weight crossing the lip, not from the end of combat.
    band = by_name["jump_to_the_middle_iron_band_and_up_to_the_upper_band"]
    band["plan"].pop()  # Replace the chapter's fixed wait.
    band["until"] = [{"probe": "player.ledge", "eq": 1585},
                     {"probe": "player.pos.z", "min": -40400},
                     {"probe": "player.state", "eq": "hang"}]

    # Fight before the thrall can knock Lara away from the gap.
    by_name["fight_at_the_gap_and_hook_the_red_wall"]["plan"].pop(0)

    # The three stones advance independently during the second support movie.
    # Wait on solid ground for each transfer; this brings a different set of
    # rotating grips to the same fixed panel.
    waits = json.loads((scenarios.parent / "routes/stone_transfers.json").read_text())
    for name, wait in waits.items():
        steps.insert(steps.index(by_name[name]), wait)
    grips = {1591: 1594, 1995: 2000, 1983: 1991, 1971: 1979}
    release = by_name["ride_the_top_ring_until_it_passes_over_the_slope"]
    next(c for c in release["until"] if c["probe"] == "player.unit_pos.y")["max"] = -1080

    # The joined approach spends 223 rounds in Jan Mayen, versus 221 from the chapter start.
    # The additional encounters in earlier chapters also advance the spawned soldier IDs.
    mexico_shots = 1544
    chamber_shots = mexico_shots + 223
    carry = {"world.treasures": 55, "world.relics": 3, "save.saves": 7, "save.loads": 7,
             "weapon.shots_fired": chamber_shots - 221, "weapon.health_packs_used": 19}
    spawns = {"enemy.1073741824.alive": "enemy.1073741902.alive",
              "enemy.1073741825.alive": "enemy.1073741903.alive"}
    for step in steps:
        for check in step["expect"]:
            probe = check.get("probe")
            if probe in carry:
                check["eq" if "eq" in check else "min"] += carry[probe]
            elif probe in spawns:
                check["probe"] = spawns[probe]
            elif probe == "player.ledge" and check.get("eq") in grips:
                check["eq"] = grips[check["eq"]]
            elif probe == "player.health" and check.get("eq") == 1000:
                check["eq"] = 1500
    landing = by_name["jump_down_to_the_second_symbol_and_light_it"]
    damage = next(c for c in landing["expect"] if c.get("probe") == "step.health_lost")
    damage.update(min=418, max=419, note="The same hard landing costs 27.8722% of 1500 HP with three earned relics.")
    for name, treasures in (("on_the_bike", 55), ("up_into_the_chamber", 73), ("under_the_ice", 73)):
        checks = by_name[name]["expect"]
        checks.extend([{"probe": "world.treasures", "eq": treasures}, {"probe": "world.relics", "eq": 3}])
        if name != "under_the_ice":
            checks.extend([{"probe": "world.health_packs", "eq": 0},
                           {"probe": "weapon.shots_fired", "eq": mexico_shots if name == "on_the_bike" else chamber_shots},
                           {"probe": "weapon.health_packs_used", "eq": 19 if name == "on_the_bike" else 28},
                           {"probe": "player.health", "eq": 1500}])
        checks.append({"probe": "weapon.current", "eq": "pistols"})
    return steps


def campaign(scenarios, recording="campaign_yacht"):
    if recording == "ch02_avalon_shelf_swim_recovery":
        route = json.loads((scenarios / "ch02_avalon_eyes_and_treasures.json").read_text())
        route.update(name=recording, chapter="02 The Path to Avalon, back into the pool",
                     note="After the potion shelf, enter the pool again. Climb the rock by the ramp and reach treasure ten.")
        path = scenarios.parent / "routes"
        exit_steps = json.loads((path / "avalon_exit.json").read_text())
        names = [step["step"] for step in exit_steps]
        route["steps"].extend(exit_steps[:names.index("cross_to_the_corner")])
        route["steps"].extend(json.loads((path / "shelf_swim.json").read_text()))
        route["steps"].extend(exit_steps[names.index("lowest_corner_ledge"):names.index("treasure_ten") + 1])
        return route
    if recording in ("ch13_calendar_retry", "ch15_lower_chin"):
        return mexico_alternative(scenarios, recording)
    if recording == "ch16_reveal_recovery":
        return reveal_recovery(scenarios)
    if recording == "ch17_timed_vaults":
        return timed_vaults(scenarios)
    if recording == "ch16_spiral_recovery":
        return spiral_recovery(scenarios)
    if recording == "ch16_tunnel_door":
        return gate_to_monastery(scenarios)
    if recording == "campaign_ending":
        route = campaign(scenarios, "campaign_xibalba")
        if route["steps"][-1].get("until") != {"probe": "world.chapter", "eq": 5}:
            raise ValueError("missing transition from Mexico to Jan Mayen")
        route["name"] = recording
        route["chapter"] = "01 No Illusions to 21 Out of Time"
        route["note"] += " Continue through Jan Mayen, the second ship and the Arctic to the monastery ending save."
        earlier = {s["step"] for s in route["steps"]}
        for step in northern_continuation(scenarios):
            if step["step"] in earlier:
                step["step"] = "north_" + step["step"]
            route["steps"].append(step)
        return route
    if recording == "campaign_xibalba":
        route = campaign(scenarios, "campaign_thailand")
        if route["steps"][-1].get("until") != {"probe": "world.chapter", "eq": 3}:
            raise ValueError("missing transition from the yacht to the crypt")
        route["name"] = recording
        route["chapter"] = "01 No Illusions to 15 Land of the Dead"
        route["note"] += " Revisit the burning rooms, solve both calendars, descend through the pit with 47 treasures and two relics. Finish the trials and leave Mexico with 55 treasures and three relics."
        route["steps"].extend(manor_from_thailand(scenarios))
        return route
    if recording == "campaign_thailand":
        route = campaign(scenarios, "ch03_west_walkway")
        route["name"] = recording
        route["chapter"] = "01 No Illusions to 10 A Puppet No Longer"
        route["note"] += " Continue through Bhogavati and the map room to the Manor with 32 treasures and one relic."
        route["steps"].extend({**s, "step": "tha_" + s["step"]} for s in thailand_from_ship(scenarios))
        return route
    if recording == "ch07_thailand_route":
        return coastal_thailand(scenarios)
    if recording == "ch11_chapel_opposite_first":
        route = json.loads((scenarios / "ch11_crypt_to_chapel.json").read_text())
        steps = route["steps"]
        names = [step["step"] for step in steps]
        branch = json.loads((scenarios.parent / "routes/chapel_opposite.json").read_text())
        if not branch or any("fixtures" in step for step in branch):
            raise ValueError("expected input for the opposite chapel switch")
        route["steps"] = (steps[:names.index("turn_front_right_switch_twice")] + branch +
                          steps[names.index("round_the_column_and_pull_up"):names.index("first_spider")])
        route["name"] = recording
        route["note"] = ("Light the right angel first. Save during the third pull and reload it. "
                         "Use the front switch and swing through the closing doors to the stairs.")
        return route
    if recording == "ch11_crypt_to_chapel":
        return manor_to_mexico(scenarios)
    if recording == "ch18_wall_kicks":
        return andaman_wall_kicks(scenarios)
    if recording == "ch18_container_climb":
        return andaman_to_monastery(scenarios)
    if recording == "ch19_relic_death_to_portal":
        return helheim_retry(scenarios)
    if recording == "ch19_arctic_sea_from_ice":
        return arctic_sea(scenarios)
    route = None
    for chapter, name in enumerate(("ch01_prologue_to_avalon", "ch02_avalon_eyes_and_treasures")):
        leg = json.loads((scenarios / f"{name}.json").read_text())
        if chapter == 1:
            for section, boundary in (("avalon_exit", "pool_treasure"), ("niflheim", "beyond_the_gate")):
                steps = json.loads((scenarios.parent / "routes" / f"{section}.json").read_text())
                if not steps or not leg["steps"] or leg["steps"][-1]["step"] != boundary:
                    raise ValueError(f"missing continuation after {boundary}")
                if section == "niflheim":
                    for part in NIFLHEIM[recording]:
                        if part == "return_climb":
                            leg["steps"].extend({**s, "step": "return_" + s["step"]} for s in steps["climb"])
                            continue
                        if not steps.get(part):
                            raise ValueError(f"missing Niflheim segment: {part}")
                        leg["steps"].extend(steps[part])
                        if part == "pillar" and recording == "ch03_southern_return":
                            # Let the drop recover without spending a pack before the return.
                            reaction = leg["steps"][-1]
                            reaction["duration"] += 5
                            reaction["expect"].extend([{"probe": "world.health_packs", "eq": 3},
                                                       {"probe": "step.health_lost", "eq": 0},
                                                       {"probe": "player.health", "eq": 250}])
                        if part == "east_gear" and recording == "ch03_southern_return":
                            # The longer return puts the first gear cue before the switch.
                            lock, switch = steps[part][-2:]
                            lock["expect"].append({"probe": "step.sounds", "has": ["script:33:48"]})
                            sounds = next(c for c in switch["expect"] if c.get("probe") == "step.sounds")
                            sounds["seq"] = ["script:33:80", "script:33:48"]
                else:
                    leg["steps"].extend(steps)
        placed = {"level", "load", "spawn", "chart_state", "chart_spawn", "fixtures"} & leg.keys()
        if (leg.get("start_chapter") != chapter or placed or not leg["steps"]
                or any("fixtures" in step for step in leg["steps"])):
            raise ValueError(f"{name} must be a chapter input recording without fixtures")
        if chapter == 1 and recording == "ch03_southern_return":
            route["note"] = ("Try 57 before pulling the pillar. Take the southern return without using a pack, "
                             "then break 62 before 61 and reach the tomb.")
        if chapter == 1 and recording == "ch03_west_walkway":
            if leg["steps"][-1]["step"] != "statue_chamber":
                raise ValueError("missing transition to the tomb")
            continuation = norse_connection(scenarios)
            if continuation[-1]["step"] != "on_the_second_yacht":
                raise ValueError("missing ship approach from the tomb")
            continuation.extend(ship_route(scenarios))
            if any("fixtures" in step for step in continuation):
                raise ValueError("the tomb and ship must continue without fixtures")
            leg["steps"].extend(continuation)
            route["chapter"] = "01 No Illusions to 06 Realm of the Dead"
            route["note"] = ("From the burning manor through the tomb. Save and reload with 26 treasures and the relic, "
                             "return through the eye door and board the ship from the second yacht. Reach Natla, "
                             "escape through the two shafts and arrive on the yacht in Thailand.")
        if route is None:
            route = dict(version=leg["version"], name=recording, chapter="01 No Illusions to 03 Niflheim",
                         walkthrough=leg["walkthrough"], start_chapter=0, cinematics=True,
                         note="Start in the burning manor. Follow the yacht transition, cross the serpent gate and climb through the Niflheim pits.", steps=[])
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
            elif step["step"] == "statue_chamber":
                section = 4
            elif step["step"] == "on_the_second_yacht":
                section = 5
            elif step["step"] == "natla_cinematic":
                section = 6
    return route


if __name__ == "__main__":
    print(json.dumps(campaign(Path(__file__).resolve().parents[1] / "tests/selftests", *sys.argv[1:]), indent=2))
