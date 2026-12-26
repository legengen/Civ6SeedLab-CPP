"""固定两颗种子，每次只改一个参数组，比较 C++ 研究探针的开局。"""
import argparse
import json
from pathlib import Path
import subprocess

import native_validation as nv
from variant_catalog import CITIES


def city_key(token):
    for key, (name, _) in CITIES.items():
        if token == name or token.upper() in (key, key[13:]):
            return key
    raise argparse.ArgumentTypeError(f'未知城邦：{token}')


def summarize(case, result, base, target):
    w = result['width']

    def xy(i):
        return [i % w, i // w]

    def distance(i, j):
        x, y = xy(i)
        u, v = xy(j)
        dx, dy = x - y // 2 - u + v // 2, y - v
        offsets = (dx,) if case['map'] in nv.OPEN_MAPS else (dx, dx - w, dx + w)
        return min(max(abs(q), abs(dy), abs(q + dy)) for q in offsets)

    def cities(data):
        return dict(zip(data['minor_keys'], data['minor_seats'], strict=True))

    def changes(layer):
        return sum(x != y for x, y in zip(base[layer], result[layer], strict=True))

    wonders = {}
    for tile, feature in enumerate(result['feature']):
        if feature in nv.WONDERS:
            wonders.setdefault(feature, []).append(tile)
    before, after = cities(base), cities(result)
    old_tiles, new_tiles = set(before.values()), set(after.values())
    player = result['seats'][0]

    def to_target(tile):
        return min((distance(tile, i) for i in wonders.get(target, [])), default=None)

    # 不把奇观未生成或零城邦误记为 0 格。多格奇观计算最近一格，不仅是锚点。
    nearest = None
    if target in wonders and after:
        gap, key = min((to_target(i), k) for k, i in after.items())
        nearest = {'key': key, 'xy': xy(after[key]), 'distance': gap}
    return {
        'case': case, 'player': xy(player), 'player_shift': distance(base['seats'][0], player),
        'changed': {k: changes(k) for k in ('terrain', 'feature', 'resource', 'start_resource', 'seats')},
        'major_seats': [{'leader': k, 'xy': xy(i)} for k, i in zip(result['leaders'], result['seats'], strict=True)],
        'city_states': {k: {'name': CITIES[k][0], 'type': CITIES[k][1], 'xy': xy(i),
                            'to_player': distance(player, i), 'to_target': to_target(i)} for k, i in after.items()},
        'removed_locations': [xy(i) for i in sorted(old_tiles - new_tiles)],
        'added_locations': [xy(i) for i in sorted(new_tiles - old_tiles)],
        'same_identity_at_location': sum(before.get(k) == i for k, i in after.items()),
        'wonders': {k: [xy(i) for i in cells] for k, cells in wonders.items()},
        'target_wonder': target, 'player_to_target': to_target(player), 'nearest_city_state': nearest,
        'land_majors': result['land_majors'],
        'wonder_draws': result['after_wonders'] - result['before_wonders'],
    }


def analyze(probe, case, variants, target=None):
    # 显式空列表也启用逐席城邦核验。每个变体都从相同基线完整重算，不继承上一项改动。
    case = {'exclude_city_states': [], **case}
    plans = [('基准', case)] + [(label, {**case, **change}) for label, change in variants]
    for _, config in plans:
        nv.validate(config)
    rows = []
    for label, config in plans:
        result = nv.execute([probe], nv.probe_input(config))
        nv.check_layers(config, result)
        if not rows:
            base = result
        rows.append({'label': label, **summarize(config, result, base, target)})
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cases', type=Path, help='原生对照配置 JSON 数组')
    parser.add_argument('--case', type=int, default=1, help='基准序号，第一组为 1')
    parser.add_argument('--probe', type=Path, required=True, help='本分支的 native_probe')
    parser.add_argument('--minors', nargs='+', type=int, default=[], help='分别尝试这些城邦数量')
    parser.add_argument('--exclude-city', action='append', type=city_key, nargs='+', default=[], help='每组替换整个城邦排除列表，支持中文名')
    parser.add_argument('--exclude-wonder', action='append', type=int, choices=sorted(nv.WONDERS), nargs='+', default=[], help='每组替换整个奇观排除列表')
    parser.add_argument('--only-wonder', action='append', type=int, choices=sorted(nv.WONDERS), nargs='+', default=[], help='只留指定的自然奇观作为候选')
    parser.add_argument('--only-city', action='append', type=city_key, nargs='+', default=[], help='只留指定的城邦作为候选')
    parser.add_argument('--target', type=int, choices=sorted(nv.WONDERS), help='显示距该奇观最近的城邦')
    parser.add_argument('--out', type=Path, help='导出详细坐标和配置 JSON')
    args = parser.parse_args()
    try:
        cases = json.loads(args.cases.read_bytes())
        if not isinstance(cases, list) or not 1 <= args.case <= len(cases):
            parser.error('基准序号不在配置数组内')
        case = cases[args.case - 1]
        nv.validate(case)
        variants = [(f'城邦数 {n}', {'minors': n}) for n in args.minors]
        for allow, groups in ((False, args.exclude_city), (True, args.only_city)):
            for keys in groups:
                label = ('只留城邦 ' if allow else '禁用城邦 ') + ','.join(CITIES[k][0] for k in keys)
                variants.append((label, {'exclude_city_states': sorted(set(CITIES) - set(keys)) if allow else keys}))
        for allow, groups in ((False, args.exclude_wonder), (True, args.only_wonder)):
            for ids in groups:
                label = ('只留奇观 ' if allow else '禁用奇观 ') + ','.join(map(str, ids))
                variants.append((label, {'exclude_wonders': sorted(nv.WONDERS - set(ids)) if allow else ids}))
        rows = analyze(args.probe.resolve(), case, variants, args.target)
        if args.out:
            args.out.write_text(json.dumps(rows, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    except (OSError, TypeError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))
    print(f"{case['map']}  地图 {case['seed']}  游戏 {case['game_seed']}")
    print('对照组\t玩家\t移位主文明\t城邦格减少/新增\t原城邦原位\t天然/开局资源差异\t目标最近城邦')
    for r in rows:
        nearest = r['nearest_city_state']
        gap = '未指定' if args.target is None else '奇观未生成' if args.target not in r['wonders'] else '无城邦'
        if nearest:
            name, category = CITIES[nearest['key']]
            gap = f"{name}（{category}）{nearest['distance']}格"
        d = r['changed']
        print(r['label'], r['player'], d['seats'], f"{len(r['removed_locations'])}/{len(r['added_locations'])}",
              r['same_identity_at_location'], f"{d['resource']}/{d['start_resource']}", gap, sep='\t')


if __name__ == '__main__':
    main()
