"""校验探针、差分器和首回合存档摘要，不需要游戏或外部依赖。"""
import copy
from hashlib import sha256
import json
from pathlib import Path
import sys
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import native_validation as nv
import seed_variants as sv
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

    def test_variant_inputs(self):
        cases = json.loads((ROOT / 'tests/native/variants.json').read_bytes())
        self.assertEqual(len(set(map(nv.validate, cases))), len(cases))
        self.assertEqual({c['map'] for c in cases}, {'lakes', 'pangaea', 'wetlands', 'highlands'})
        for invalid in (dict(exclude_wonders=[15, 15]), dict(exclude_wonders=[34]),
                        dict(exclude_wonders=[True]), dict(exclude_city_states=['CIVILIZATION_FAKE']),
                        dict(minors=19, exclude_city_states=[]), dict(exclude_city_states=list(nv.CITY_STATES))):
            with self.assertRaises(ValueError):
                nv.validate({**self.case, **invalid})

    def test_saved_city_bias(self):
        # 千湖首回合存档。纳斯卡和拉帕努伊都有偏好，不能将抽签名单直接与落点顺序配对。
        case = dict(self.case, seed=61001349, game_seed=61001348, leader='LEADER_JAYAVARMAN',
                    exclude_city_states=[])
        data = nv.execute([PROBE], nv.probe_input(case))
        cities = dict(zip(data['minor_keys'], data['minor_seats'], strict=True))
        self.assertEqual(cities['CIVILIZATION_RAPA_NUI'], 1963)
        self.assertEqual(cities['CIVILIZATION_NAZCA'], 2785)
        swapped = copy.deepcopy(data)
        swapped['minor_seats'].reverse()
        self.assertEqual(set(nv.compare(case, data, swapped)['diff']), {'minor_seats'})
        swapped['minor_keys'][1] = swapped['minor_keys'][0]
        with self.assertRaises(ValueError):
            nv.compare(case, data, swapped)

    def test_saved_city_rosters(self):
        # 由存档内各城邦活动席位的文明键、开拓者格号计算，不能用探针输出更新摘要。
        samples = json.loads((ROOT / 'tests/city_state_saves.json').read_bytes())
        observed = set()
        for sample in samples:
            case = dict(sample['case'], exclude_city_states=[])
            with self.subTest(case=case):
                data = nv.execute([PROBE], nv.probe_input(case))
                nv.check_layers(case, data)
                pairs = zip(data['minor_keys'], data['minor_seats'], strict=True)
                text = ''.join(f'{key}:{tile}\n' for key, tile in pairs)
                self.assertEqual(sha256(text.encode()).hexdigest(), sample['sha256'])
                observed.update(data['minor_keys'])
        self.assertEqual(observed, set(nv.CITY_STATES))

    def test_pool_names_and_log(self):
        self.assertEqual(sv.city_key('摩加迪沙'), 'CIVILIZATION_LISBON')
        self.assertEqual(sv.city_key('taruga'), sv.city_key('塔鲁加'))
        # RandCalls.csv 在 15 个随机对手及两轮 48 项洗牌结束后的第一条同步种子。
        case = dict(self.case, map='pangaea', seed=48871899, game_seed=93300007, size=5,
                    world_age=1, rainfall=3, sea_level=3, resources=1, start=1,
                    leader='LEADER_QIN', ai=15, minors=8, exclude_city_states=[])
        self.assertEqual(nv.execute([PROBE], nv.probe_input(case))['game_state'], 1460188609)

    def test_restricted_wonder_save(self):
        # 极小盘古首回合存档只留三种自然奇观，仅对照实际六个占格，不验证预设 AI 的出生点。
        case = dict(self.case, map='pangaea', seed=46015349, game_seed=20261214, size=1,
                    temperature=3, world_age=1, rainfall=3, resources=1, start=3,
                    leader='LEADER_JAYAVARMAN', ai=2, minors=6, exclude_wonders=sorted(nv.WONDERS - {12, 19, 45}))
        for sea, expected in ((2, {280: 19, 281: 19, 1280: 45, 1281: 45, 1341: 45, 1421: 12}),
                              (3, {1172: 12, 1283: 45, 1284: 45, 1344: 45, 1891: 19, 1892: 19})):
            data = nv.execute([PROBE], nv.probe_input(dict(case, sea_level=sea)))
            self.assertEqual({i: f for i, f in enumerate(data['feature']) if f in nv.WONDERS}, expected)

    def test_controlled_changes(self):
        case = json.loads((ROOT / 'tests/native/lakes.json').read_bytes())[2]
        base, renamed, fewer, missing, zero = sv.analyze(PROBE, case, [
            ('换池', {'exclude_city_states': ['CIVILIZATION_TARUGA']}), ('减二', {'minors': 16}),
            ('删奇观', {'exclude_wonders': [15]}), ('无城邦', {'minors': 0})], 15)
        self.assertEqual(base['player'], [15, 38])
        self.assertEqual(base['nearest_city_state'], {'key': 'CIVILIZATION_TARUGA', 'xy': [2, 55], 'distance': 8})
        self.assertEqual(renamed['nearest_city_state']['key'], 'CIVILIZATION_HUNZA')
        self.assertEqual(renamed['removed_locations'], [])
        self.assertFalse(any(renamed['changed'].values()))
        self.assertEqual(fewer['nearest_city_state']['distance'], 21)
        self.assertEqual(fewer['changed']['seats'], 0)
        self.assertNotIn(15, missing['wonders'])
        self.assertIsNone(missing['nearest_city_state'])
        self.assertIn(15, zero['wonders'])
        self.assertIsNone(zero['nearest_city_state'])
        self.assertEqual(zero['city_states'], {})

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

    def test_atlas_cases(self):
        from audit_lakes import MAP_SCRIPTS
        # 用正式程序的实际名录校验脚本及顺序，不依赖开发版统计配置。
        cli = Path(PROBE).with_name('seedlab' + Path(PROBE).suffix)
        listing = subprocess.check_output([cli, 'list']).decode('utf8')
        scripts = tuple(line.split()[0] for line in listing.split('地图尺寸')[0].splitlines()[1:] if line)
        self.assertEqual(tuple(MAP_SCRIPTS), scripts)
        names = ('atlas.json', 'atlas-extra.json', 'atlas-random.json', 'atlas-holdout.json')
        first, extra, weather, holdout = [json.loads((ROOT / 'tests/native' / name).read_bytes()) for name in names]
        all_cases = first + extra + weather + holdout
        self.assertEqual(len(set(map(nv.validate, all_cases))), 173)
        for key in scripts[4:]:
            self.assertEqual({c['size'] for c in first if c['map'] == key}, set(range(6)))
            self.assertEqual(len({c['seed'] for c in extra if c['map'] == key}), 4)
        self.assertEqual({c['map'] for c in weather if c['rainfall'] == 4}, set(scripts))
        for key in ('inlandsea', 'tiltedaxis'):
            case = next(c for c in first if c['map'] == key)
            source = {'native_draws': 1, 'sha256': {'iteration': nv.ITERATION_HASH}}
            snapshot = {'case': case, 'source': source}
            with self.assertRaisesRegex(ValueError, '环绕'):
                nv.check_snapshot(case, snapshot)
            source['wrap_x'] = False
            nv.check_snapshot(case, snapshot)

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

    def test_variant_boundary(self):
        data = dict(self.data, minor_keys=[], minor_seats=[], seats=[0], leaders=['RANDOM'],
                    land_majors=1, before_wonders=0, after_wonders=0)
        base = dict(data, seats=[data['width']-1])
        for script in ('lakes', 'inlandsea', 'tiltedaxis'):
            result = sv.summarize(dict(self.case, map=script), data, base, 15)
            self.assertEqual(result['player_shift'], 1 if script == 'lakes' else data['width']-1)

    def test_overlapping_starts(self):
        data = copy.deepcopy(self.data)
        data["minors"][0] = data["seats"][0]
        with self.assertRaises(nv.SeatOverlap):
            nv.check_layers(self.case, data)
        row = nv.compare(self.case, data, data)
        self.assertTrue(row["map_ok"])
        self.assertFalse(row["ok"])
        self.assertEqual(row["diff"], {})
        self.assertIn("同格", row["invalid"])
        self.assertIn("minors", nv.compare(self.case, data, self.data)["diff"])
        data["minors"][1] = data["minors"][0]
        with self.assertRaisesRegex(ValueError, "位置重复"):
            nv.compare(self.case, data, data)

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
