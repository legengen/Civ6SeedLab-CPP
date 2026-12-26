"""对首回合样本做城邦单变量实验。变体是离线反事实，不是对应的新存档。"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path

import native_validation as nv
from variant_catalog import MAX_CITY_COUNT


def study(probe, samples):
    totals = Counter()

    def run(case):
        data = nv.execute([probe], nv.probe_input(case))
        nv.check_layers(case, data)
        return data

    for sample in samples:
        case = dict(sample['case'], exclude_city_states=[])
        base = run(case)
        records = zip(base['minor_keys'], base['minor_seats'], strict=True)
        digest = sha256(''.join(f'{key}:{i}\n' for key, i in records).encode()).hexdigest()
        if digest != sample['sha256']:
            raise ValueError(f"城邦存档基准不符：{case['seed']} / {case['game_seed']}")
        count = case['minors']
        max_count = MAX_CITY_COUNT[case['size']]
        defaults = 2 * (case['size'] + 1)
        # 用实际陆地名额，海洋领袖单列时不能用 AI 数加一代替。
        threshold = (defaults * 5 + 3) // 4 + defaults * 3 // 2 - base['land_majors']
        totals.update(baselines=1, city_seats=count)
        if count:
            changed = run(dict(case, exclude_city_states=[base['minor_keys'][0]]))
            totals.update(pool_removed=1, pool_same_map_and_starts=all(
                base[k] == changed[k] for k in nv.MAP + nv.START))
        for n in (count - 1, count + 1):
            if not 0 <= n <= max_count or (n < threshold) != (count < threshold):
                continue
            variant = run(dict(case, minors=n))
            kept = len(set(base['minors']) & set(variant['minors']))
            totals.update(within=1, within_major_changed=variant['seats'] != base['seats'],
                          within_locations_reshaped=kept < min(n, count))
        if 1 <= threshold <= max_count:
            below, above = (run(dict(case, minors=n)) for n in (threshold - 1, threshold))
            totals.update(across=1, across_major_changed=below['seats'] != above['seats'],
                          across_player_changed=below['seats'][0] != above['seats'][0])
    return totals


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--probe', type=Path, required=True)
    args = parser.parse_args()
    fixture = Path(__file__).resolve().parents[1] / 'tests/city_state_saves.json'
    print(json.dumps(study(args.probe.resolve(), json.loads(fixture.read_bytes())), indent=2))
