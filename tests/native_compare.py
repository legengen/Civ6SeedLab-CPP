"""普通构建只校验探针格式和差分器，不需要游戏或外部依赖。"""
import copy
import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import native_validation as nv
from scout_reference import check_map_trace


class NativeComparison(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.case = json.loads((ROOT / "tests/native/lakes.json").read_bytes())[0]
        line = " ".join(str(cls.case[k]) for k in nv.INPUT)
        cls.data = nv.execute([PROBE], line + "\n")

    def test_reference_host(self):
        source = {"native_draws": 42, "sha256": {"iteration": nv.ITERATION_HASH}}
        data = {"case": self.case, "source": source}
        nv.check_snapshot(self.case, data)
        with self.assertRaises(ValueError):
            nv.check_snapshot(dict(self.case, start=1), data)
        del source["sha256"]["iteration"]
        with self.assertRaisesRegex(ValueError, "遍历规则"):
            nv.check_snapshot(self.case, data)

    def test_trace(self):
        trace = [("map", 0, 0, None, 0, s) for s in (12345, 3554416254, 2802067423)]
        check_map_trace(0, trace, 3)
        with self.assertRaisesRegex(RuntimeError, "不连续"):
            check_map_trace(0, trace[::2], 2)

    def test_size_matrix(self):
        cases = json.loads((ROOT / "tests/native/small-sizes.json").read_bytes())
        self.assertEqual(len({nv.validate(c) for c in cases}), 60)
        for script in ("lakes", "pangaea"):
            for size in range(3):
                group = [c for c in cases if c["map"] == script and c["size"] == size]
                self.assertEqual(len(group), 10)
                self.assertEqual(len({(c["resources"], c["start"]) for c in group}), 9)
        limits = json.loads((ROOT / "tests/native/small-limits.json").read_bytes())
        self.assertEqual(len({nv.validate(c) for c in limits}), 12)
        for script in ("lakes", "pangaea"):
            for size, maximum in enumerate(((3, 6), (5, 10), (9, 14))):
                pairs = [(c["ai"], c["minors"]) for c in limits if c["map"] == script and c["size"] == size]
                self.assertIn(maximum, pairs)
                self.assertTrue(any(minors == 0 for _, minors in pairs))
        for size in (-1, 6):
            with self.assertRaises(ValueError):
                nv.validate(dict(self.case, size=size))

    def test_expansion_cases(self):
        samples = ROOT / "tests/native"
        extra = json.loads((samples / "expansion-extra.json").read_bytes())
        for key in ("highlands", "wetlands"):
            first = json.loads((samples / (key + ".json")).read_bytes())
            second = [c for c in extra if c["map"] == key]
            self.assertTrue(all(c["map"] == key for c in first))
            self.assertEqual(len({nv.validate(c) for c in first + second}), 24)
            self.assertTrue({c["seed"] for c in first}.isdisjoint(c["seed"] for c in second))
            for group in (first, second):
                self.assertEqual({c["size"] for c in group}, set(range(6)))
                for field in ("start", "resources", "rainfall", "temperature", "world_age", "sea_level"):
                    self.assertEqual({c[field] for c in group}, {1, 2, 3})

    def test_layers(self):
        data = copy.deepcopy(self.data)
        data["minors"].reverse()
        self.assertTrue(nv.compare(self.case, self.data, data)["ok"])
        data["river_ne_flow"][85] += 1
        data["state"] ^= 1
        data["seats"].reverse()
        row = nv.compare(self.case, self.data, data)
        self.assertFalse(row["map_ok"])
        self.assertEqual(set(row["diff"]), {"river_ne_flow", "state", "seats"})
        self.assertEqual(row["diff"]["river_ne_flow"]["xy"], [1, 1])

    def test_start(self):
        data = copy.deepcopy(self.data)
        data["minors"][0] = 0
        data["start_resource"][2] += 1
        row = nv.compare(self.case, self.data, data)
        self.assertTrue(row["map_ok"])
        self.assertFalse(row["ok"])
        self.assertEqual(row["diff"]["minors"]["count"], 1)
        self.assertEqual(row["diff"]["start_resource"]["xy"], [2, 0])

    def test_reject_incomplete_data(self):
        for key in ("feature", "minors", "seats"):
            data = copy.deepcopy(self.data)
            data[key].pop()
            with self.assertRaises(ValueError):
                nv.compare(self.case, data, data)
        self.assertNotEqual(nv.validate(self.case), nv.validate(dict(self.case, game_seed=1)))
        with self.assertRaises(ValueError):
            nv.validate(dict(self.case, seed=2**31))


if __name__ == "__main__":
    PROBE = sys.argv.pop()
    unittest.main()
