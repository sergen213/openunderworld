"""Check the campaign input and replay comparison tools without game data."""
import json
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile
import unittest


class PuzzleComparison(unittest.TestCase):
    def test_campaign_retains_the_transition_and_rejects_placed_starts(self):
        root = Path(__file__).resolve().parents[1]
        campaign = runpy.run_path(str(root / "tools/puzzle-campaign.py"))["campaign"]
        route = campaign(root / "tests/selftests")
        self.assertEqual(route["start_chapter"], 0)
        self.assertTrue(route["cinematics"])
        names = [step["step"] for step in route["steps"]]
        self.assertEqual(names[names.index("c01_level_end") + 1], "c02_on_deck")
        self.assertEqual(names[names.index("c02_pool_treasure") + 1], "c02_swim_to_the_stone_ramp")
        self.assertEqual(names[names.index("c02_beyond_the_gate") + 1], "c03_kraken_stairs")
        self.assertEqual(names[names.index("c03_alcove_treasure") + 1], "c03_return_from_the_alcove")
        self.assertLess(names.index("c03_low_tunnel"), names.index("c03_rim_treasure"))
        self.assertLess(names.index("c03_rim_treasure"), names.index("c03_top_of_stairs"))
        self.assertEqual(len(names), len(set(names)))
        with tempfile.TemporaryDirectory() as work:
            files = Path(work) / "selftests"
            files.mkdir()
            tail = files.parent / "routes/avalon_exit.json"
            tail.parent.mkdir()
            continuation = (root / "tests/routes/avalon_exit.json").read_text()
            tail.write_text(continuation)
            stairs = tail.with_name("niflheim.json")
            stairs.write_bytes((root / "tests/routes/niflheim.json").read_bytes())
            for name in ("ch01_prologue_to_avalon.json", "ch02_avalon_eyes_and_treasures.json"):
                (files / name).write_bytes((root / "tests/selftests" / name).read_bytes())
            second = files / "ch02_avalon_eyes_and_treasures.json"
            original = second.read_text()
            for where in ("entry", "step"):
                leg = json.loads(original)
                subject = leg if where == "entry" else leg["steps"][-1]
                subject["fixtures"] = [{"teleport": [0, 1, 2, 3]}]
                second.write_text(json.dumps(leg))
                with self.subTest(where=where), self.assertRaises(ValueError):
                    campaign(files)
            second.write_text(original)
            steps = json.loads(continuation)
            steps[-1]["fixtures"] = [{"teleport": [0, 1, 2, 3]}]
            tail.write_text(json.dumps(steps))
            with self.assertRaisesRegex(ValueError, "without fixtures"):
                campaign(files)
            tail.write_text(continuation)
            first = files / "ch01_prologue_to_avalon.json"
            leg = json.loads(first.read_text())
            del leg["steps"][-1]["until"]
            first.write_text(json.dumps(leg))
            with self.assertRaisesRegex(ValueError, "transition"):
                campaign(files)
            first.write_bytes((root / "tests/selftests/ch01_prologue_to_avalon.json").read_bytes())
            branches = json.loads(stairs.read_text())
            branches["working_switch"][0]["fixtures"] = [{"teleport": [0, 1, 2, 3]}]
            stairs.write_text(json.dumps(branches))
            with self.assertRaisesRegex(ValueError, "without fixtures"):
                campaign(files, "ch03_west_walkway")
            branches["climb"] = []
            stairs.write_text(json.dumps(branches))
            with self.assertRaisesRegex(ValueError, "missing Niflheim segment"):
                campaign(files)

    def compare(self, before, after, suffix=".json", success=False):
        with tempfile.TemporaryDirectory() as work:
            paths = [Path(work) / (name + suffix) for name in ("before", "after")]
            for path, data in zip(paths, (before, after)):
                if suffix == ".jsonl":
                    path.write_text("".join(json.dumps(row) + "\n" for row in data))
                else:
                    path.write_text(json.dumps(data))
            tool = Path(__file__).resolve().parents[1] / "tools" / "puzzle-compare.py"
            run = subprocess.run([sys.executable, tool, *paths], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0 if success else 1, run.stderr)
            result = json.loads(run.stdout)
            self.assertIs(result["matched"], success)
            return result

    def test_reports(self):
        timing = dict(simulation_hz=60, render_hz="30", drawn=1, dropped_frames=0)
        step = dict(passed=True, step="turn", expectations=[dict(expected=True, actual=True, passed=True)])
        case = dict(passed=True, scenario="door", script_failures=[], ticks=1, sim="abc", timing=timing, steps=[step])
        self.compare(case, dict(case, timing=dict(timing, render_hz="144")), success=True)
        result = self.compare(case, dict(case, steps=[dict(step, events=["unexpected"])]))
        self.assertEqual(result["changes"][0]["field"], "steps[0].events")
        self.assertIn("error", self.compare(case, dict(case, script_failures=[{"uid": 1}])))
        suite = dict(planned=1, executed=1, not_run=0, passed=True, failed=0, results=[case])
        self.assertIn("error", self.compare(suite, dict(suite, not_run=1)))
        self.assertIn("error", self.compare(suite, dict(suite, planned=2, executed=2, results=[case, case])))

    def test_same_final_state_different_sound_tick(self):
        a = dict(tick=1, player={}, objects={}, sounds=[])
        b = dict(a, tick=2, sounds=["turn"])
        c = dict(a, tick=3)
        self.compare([a, b, c], [a, b, c], ".jsonl", success=True)
        result = self.compare([a, b, c], [dict(a, sounds=["turn"]), dict(b, sounds=[]), c], ".jsonl")
        self.assertEqual((result["tick"], result["field"]), (1, "event.sounds.length"))
        self.assertIn("error", self.compare([a, b, c], [a, b], ".jsonl"))


class PcSave(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pc = runpy.run_path(str(Path(__file__).resolve().parents[1] / "tools/puzzle-pc-save.py"))

    def test_non_reward_bits_and_corrupt_category(self):
        state = bytearray(0x41028)
        for i in (0, 58, 59, 78, 79, 205, 1034):
            state[0x3ED90 + i // 8] |= 1 << (i % 8)
        struct.pack_into("<III", state, 0x3EED0, 2, 1, 1)
        struct.pack_into("<III", state, 0x3EF10, 1, 0, 1)
        struct.pack_into("<III", state, 0x3EF50, 3, 1, 2)
        self.assertEqual(self.pc["checkpoint"](state)["reward_indices"], [58, 79, 205])
        struct.pack_into("<III", state, 0x3EF50, 3, 2, 1)
        with self.assertRaisesRegex(ValueError, "category totals"):
            self.pc["checkpoint"](state)

    def test_pose_offsets_are_relative_to_the_matching_intro(self):
        block = bytearray(64)
        struct.pack_into("<I16xi", block, 0, 16 << 8 | 4, 21)
        struct.pack_into("<3f4x4f", block, 29, 1, 2, -3, 0, 0, 0, -1)
        other = bytearray(block)
        struct.pack_into("<i", other, 20, 20)
        struct.pack_into("<3f4x4f", other, 29, 0, 0, 0, 0, 0, 0, 1)
        pose = self.pc["section"]
        start, end = pose(other + block, 20, 29), pose(other + block, 21, 29)
        self.assertEqual(self.pc["motion"](start, end), dict(delta=[1, 2, -3], shortest_angle_deg=0))
        with self.assertRaisesRegex(ValueError, "outside intro"):
            pose(other + block, 20, 33)
        with self.assertRaisesRegex(ValueError, "block size"):
            pose(other + block[:-1], 21, 29)

    def test_corrupt_save_container(self):
        crc = self.pc["checksum"]
        self.assertEqual(crc(b"123456789"), 0xFC891918)
        payload = bytearray(0x140000)
        struct.pack_into("<I6xH", payload, 0, 0x1040A06, 0xC2C)
        struct.pack_into("<I", payload, 0x1357F4, 0x41028)
        table = struct.pack("<III", len(payload), 40, crc(payload))
        info = struct.pack("<4sI4sII", b"PCUD", 0x100, b"SURT", 0x100, 1) + struct.pack("<I", crc(table))
        data = bytearray(info + struct.pack("<I", crc(info)) + table + payload)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "slot.TRUSave"
            path.write_bytes(data)
            self.assertEqual(len(self.pc["save_buffer"](path)), 0x41028)
            for byte in (24, 36, -1):
                data[byte] ^= 1
                path.write_bytes(data)
                with self.subTest(byte=byte), self.assertRaisesRegex(ValueError, "damaged"):
                    self.pc["save_buffer"](path)
                data[byte] ^= 1


class WineComparison(unittest.TestCase):
    def test_alignment_and_ownership(self):
        with tempfile.TemporaryDirectory() as work:
            pc, native = Path(work) / "fit.tsv", Path(work) / "play.jsonl"
            tool = Path(__file__).resolve().parents[1] / "tools" / "puzzle-wine.py"
            header = "tick state parent request stateTicks px py pz vx vy vz yaw inputs\n"
            capture, records = [], []
            for i in range(7):
                fitting = 2 <= i < 4
                capture.append(f"{i} {1303 if fitting else 154} 0 0 0 1 2 3 0 0 0 180 0 "
                               f"var_l1a4={float(i < 2)} var_carried={int(i < 3)} var_held={'3ca' if i < 3 else '0'}\n")
                records.append(dict(tick=i+80, clip="insert" if fitting else "swim", player=[16, 22, 33],
                                    unit_origin=[10, 20, 30], yaw=-3.141592653589793,
                                    upper_weight=float(i < 2), held=970 if i < 3 else 0))
            pc.write_text(header + "".join(capture))

            def check(rows, expected):
                native.write_text("".join(json.dumps(r) + "\n" for r in rows))
                run = subprocess.run([sys.executable, tool, native, "--window", "1303", "insert", pc],
                                     capture_output=True, text=True)
                self.assertEqual(run.returncode, int(not expected), run.stderr)
                result = json.loads(run.stdout)
                self.assertEqual(result["timing_matched"], expected)
                return result

            window = check(records, True)["windows"][0]
            self.assertEqual((window["exit_delta"], window["max_yaw_error_deg"]), ([5, 0, 0], 0))
            self.assertTrue(window["held"]["matched"])
            original = pc.read_text()
            pc.write_text(original.replace("var_held=3ca", "var_held=3ca var_keyx=20 var_keyy=10 var_keyz=1 "
                                           "var_b55x=23 var_b55y=14 var_b55z=1 var_b71x=20 var_b71y=11 var_b71z=1"))
            self.assertIn("error", check(records, False))
            records[2].update(objects={"970": {"position": [0, 0, 0]}},
                              contact_bones={"55": [3, 4, 0], "71": [0, 0, 2]})
            grip = check(records, True)["windows"][0]["grip"]
            self.assertEqual(grip["samples"], 1)
            self.assertEqual(grip["55"]["max_error"], 0)
            self.assertEqual(grip["71"], dict(delta_tick=0, max_error=1, pc=1, native=2))
            pc.write_text(original)
            self.assertIn("error", check(records[:-1], False))
            self.assertIn("error", check(records[2:], False))
            self.assertIn("error", check(records[:3] + records[4:], False))
            records[3]["held"] = 970
            self.assertEqual(check(records, False)["windows"][0]["held"]["first_delta_tick"], 1)
            records[3]["held"] = 0
            records[4]["upper_weight"] = 0.5
            self.assertEqual(check(records, False)["windows"][0]["weight"]["first_delta_tick"], 2)
            records[4]["upper_weight"] = 0
            records[3]["clip"] = "swim"
            self.assertEqual(check(records, False)["windows"][0]["duration_delta"], -1)


if __name__ == "__main__":
    unittest.main()
