"""从完整逐图摘要生成报告；改变展示 K 不需要重跑任何地图。"""
import heapq
import json

from discovery_analysis import Collector
from discovery_store import BOARDS, WONDER_BOARDS, add
from discovery_profiles import settings


def tail(hist, board, value):
    return sum(hist[:value+1] if board == 1 else hist[value:])


def cutoff(hist, board, k):
    order = range(len(hist)) if board == 1 else reversed(range(len(hist)))
    last = None
    for value in order:
        if hist[value]:
            last = value
            k -= hist[value]
            if k <= 0:
                break
    return last


def sample(row):
    _, neg, seed, width, peak = row
    return {'seq': -neg, 'seed': seed, 'value': peak[0], 'ties': peak[1],
            'xy': [peak[2] % width, peak[2] // width], 'position': peak[2:]}


def index_wonders(groups, data, k, seed=None):
    """使用每座奇观自己的极值建榜，不按全图名次或全图最佳奇观预筛。"""
    for wid, _, tiles, peaks in data['wonders']:
        if not tiles:
            continue
        group = groups.setdefault(str(wid), {})
        for name, peak in peaks.items():
            if peak is None:
                continue
            if name not in group:
                group[name] = {'maps': [], 'candidates': [], 'top': []}
            stats = group[name]
            add(stats['maps'], peak[0])
            # 同种奇观每图最多一座。林丘、三格按座计数，单格指标逐个受益格计数。
            if name in ('wood', 'three'):
                add(stats['candidates'], peak[0])
            heap = stats['top']
            entry = [peak[0], -data['seq']]
            if seed is not None:  # 离线报告单独携带坐标；看板索引只需序号。
                entry.extend((seed, data['width'], peak))
            if len(heap) < k:
                heapq.heappush(heap, entry)
            elif entry > heap[0]:
                heapq.heapreplace(heap, entry)
        for tile in tiles:
            visible = tile[6]
            add(group['total']['candidates'], sum(visible))
            add(group['food']['candidates'], visible[0] + visible[1])


def ranking(db, key, stats, k):
    # 同值优先保留清单靠前者。对照分别重排，不能拿全图冠军的坐标代替局部最佳值。
    names = ('full', 'paine', 'near')
    heaps = {name: [[] for _ in BOARDS] for name in names}
    restricted = [[] for _ in BOARDS]
    by_wonder = {}
    collector = Collector()
    small_k = max(1, k//4)

    def rows():
        for seq, seed, text in db.execute('SELECT seq,seed,raw FROM maps WHERE profile=? AND included=1 ORDER BY seq', (key,)):
            obj = json.loads(text)
            yield seq, seed, obj, any(w[0] == 15 for w in obj['wonders'])

    for seq, seed, obj, paine in rows():
        index_wonders(by_wonder, obj, k, seed)
        collector.add(seed, obj)
        for name in names:
            if name == 'paine' and not paine:
                continue
            for b, peak in enumerate(obj['near' if name == 'near' else 'best']):
                if peak is None:
                    continue
                if name == 'near':
                    hist = restricted[b]
                    if len(hist) <= peak[0]:
                        hist.extend([0]*(peak[0]+1-len(hist)))
                    hist[peak[0]] += 1
                heap = heaps[name][b]
                row = (-peak[0] if b == 1 else peak[0], -seq, seed, obj['width'], peak)
                if len(heap) < k:
                    heapq.heappush(heap, row)
                elif row > heap[0]:
                    heapq.heapreplace(heap, row)
    boards = []
    for b, title in enumerate(BOARDS):
        full = sorted(heaps['full'][b], reverse=True)
        hist = stats['maps'][b]
        if len(full) != min(sum(hist), k):
            raise ValueError(f'{key} {title} 入榜分母不一致')
        top = [dict(sample(v), atLeastAsGood=tail(hist, b, v[-1][0])) for v in full]
        board = {'name': title, 'valid': sum(hist), 'missing': stats['missing'][b], 'top': top,
                 'cutoff': cutoff(hist, b, k), 'includingTies': 0, 'loss': {}}
        for name in ('paine', 'near', 'smallerK'):
            selected = full[:small_k] if name == 'smallerK' else heaps[name][b]
            selected_ids = {x[1] for x in selected}
            lost = [x for x in full if x[1] not in selected_ids]
            board['loss'][name] = {'lost': len(lost), 'recovered': len(full)-len(lost),
                                   'rate': len(lost)/len(full) if full else None,
                                   'bestLost': sample(lost[0]) if lost else None, 'lostIncludingTies': 0}
        boards.append(board)

    # 另报放开并列边界时的找回量。指定奇观条件不会改变保留地图的原指标。
    near_cut = [cutoff(h, b, k) for b, h in enumerate(restricted)]
    small_cut = [cutoff(h, b, small_k) for b, h in enumerate(stats['maps'])]
    def passes(b, value, threshold):
        return value is not None and threshold is not None and (
            value[0] <= threshold if b == 1 else value[0] >= threshold)

    for _, _, obj, paine in rows():
        for b, peak in enumerate(obj['best']):
            board = boards[b]
            if not passes(b, peak, board['cutoff']):
                continue
            board['includingTies'] += 1
            loss = board['loss']
            loss['paine']['lostIncludingTies'] += not paine
            loss['near']['lostIncludingTies'] += not passes(b, obj['near'][b], near_cut[b])
            loss['smallerK']['lostIncludingTies'] += not passes(b, peak, small_cut[b])
    for name, b in WONDER_BOARDS.items():
        combined = []
        for group in by_wonder.values():
            if name not in group:
                continue
            local = group[name]
            for v, count in enumerate(local['candidates']):
                add(combined, v, count)
            local['top'] = [sample(row) for row in sorted(local['top'], reverse=True)]
        if combined != stats['candidates'][b]:
            raise ValueError(f'{key} {BOARDS[b]} 分奇观与全图候选分布不一致')
    return {'settings': settings(key), 'stats': stats, 'boards': boards, 'byWonder': by_wonder,
            'analysis': collector.report(stats)}


def analyze(db, k):
    summary = {'inputs': 0, 'valid': 0, 'failed': 0, 'duplicates': 0, 'centers': 0,
               'matrixProfiles': 0, 'matrixInputs': 0, 'groups': {}, 'k': k, 'smallK': max(1, k//4)}
    for key, raw in db.execute('SELECT profile,data FROM distributions ORDER BY profile'):
        data = json.loads(raw)
        for name in ('valid', 'failed', 'duplicates', 'centers'):
            summary[name] += data[name]
        n = data['valid']+data['failed']+data['duplicates']
        summary['inputs'] += n
        for b in range(len(BOARDS)):
            if data['missing'][b] + sum(data['maps'][b]) != data['valid']:
                raise ValueError(f'{key} {BOARDS[b]} 有效图数不守恒')
        if sum(data['candidates'][10]) != data['centers']:
            raise ValueError(f'{key} 候选城址数量不守恒')
        if key.startswith('matrix/'):
            # 每个矩阵配置只有一个固定种子，保留独立分布但不据此估计概率。
            summary['matrixProfiles'] += 1
            summary['matrixInputs'] += n
        else:
            summary['groups'][key] = ranking(db, key, data, k)
    if summary['inputs'] != db.execute('SELECT count(*) FROM maps').fetchone()[0]:
        raise ValueError('逐图摘要总量与直方图分母不一致')
    return summary


def write_report(out, result, failures):
    state = {0: '完整通过', 1: '发现差异或执行失败', 2: '未完成或参考缺失'}[result['exit']]
    lines = ['# 神图探索 · dev-full', '', f'**{state}** · 已提交 {result["completed"]:,} / {result["planned"]:,} 个输入。', '',
             '矩阵只用于配置验证。下列频次按同一配置的独立有效样本计算，重复清单不增加分母。', '',
             '## 检查项', '']
    for name, details in result['checks'].items():
        lines.append(f'- {name}：{details["status"]} · {details["detail"]}')
    if failures:
        lines += ['', f'共 {len(failures)} 条异常，见 `failures.jsonl`。']
    if 'benchmark' in result:
        lines += ['', '## 同输入性能对照', '', '中位数含探针启动时间；峰值仅计 C++ 进程。', '',
                  '| 终点 | 张/秒 | 城址/秒 | 峰值 MiB | 数据库增长 KiB |', '|---|---:|---:|---:|---:|']
        for item in result['benchmark']:
            lines.append(f'| {item["name"]} | {item["rate"]:.1f} | {item["centersPerSecond"]:.0f} | '
                         f'{item["peakBytes"]/1048576:.1f} | {item["dbBytes"]/1024:.1f} |')
    if 'discovery' in result:
        data = result['discovery']
        lines += ['', '## 分榜与漏失分析', '',
                  f'取每榜前 {data["k"]} 张，三列漏失数依次为：限定出现百内国家公园、仅限任意奇观三环、仅留前 {data["smallK"]} 张。'
                  '按地图种子找回，不要求受限榜的代表位置与原图相同。并列边界与最佳漏失案例见 JSON。']
        for key, group in data['groups'].items():
            cfg = group['settings']
            lines += ['', f'### {cfg["script"]} · 尺寸 {cfg["size"]} · {key}', '',
                      '| 榜 | 最高表现 | 种子 | 位置 | 达到或更好 / 有效 | 漏失（百内 / 附近 / 缩榜） |',
                      '|---|---:|---:|---|---:|---:|']
            for board in group['boards']:
                name = board['name']
                if not board['top']:
                    lines.append(f'| {name} | 不适用 | — | — | — | — |')
                    continue
                x = board['top'][0]
                lost = ' / '.join(str(board['loss'][s]['lost']) for s in ('paine','near','smallerK'))
                lines.append(f'| {name} | {x["value"]} | {x["seed"]} | {tuple(x["xy"])} | '
                             f'{x["atLeastAsGood"]} / {board["valid"]} | {lost} |')
            analysis = group['analysis']
            first = [p for p in analysis['sites'] if p['layer'] == 1]
            confirmed = sum(r['verdict'] == 'passed' for r in analysis['rules'])
            lines += ['', f"分样本量（发现 / 验证 / 留出）：{' / '.join(map(str, analysis['folds']))}。"
                      f"同址第一层 {len(first)} 个组合；{confirmed} 条关联通过本快照留出检验。",
                      '', '| 粮锤 / 奢侈 | 达标图数 | 代表种子 | 坐标 |', '|---|---:|---:|---|']
            for point in first:
                f, l = point['values']
                item = point['examples'][0]
                lines.append(f"| {f} / {l} | {point['count']} | {item['seed']} | {tuple(item['xy'])} |")
            singles = analysis['singles']
            if singles:
                boards = singles['boards']
                lines += ['', f"陆地孤品：{singles['withAny']} / {singles['valid']} 张，"
                          f"可直接坐城 {singles['settleable']} 张。全图 / 一至三环 / 含中心三环最多种数："
                          + ' / '.join(str(len(boards[b]['hist'])-1) if boards[b]['eligible'] else '—'
                                       for b in ('world', 'ring', 'local')) + '。']
                if boards['direct']['top']:
                    row = boards['direct']['top'][0]
                    lines.append(f"直接坐在孤品上：二环前三格最高 {row['value']} 粮锤，"
                                 f"地图种子 {row['seed']}，城址 {tuple(row['xy'])}。")
            else:
                lines += ['', '陆地孤品：未统计。']
            lines += ['', '稀有度、三层前沿和完整关联计数见同配置 JSON 的 `analysis`。稀有不等于适合开局。']
    payloads = {'summary.md': '\n'.join(lines)+'\n',
                'summary.json': json.dumps(result, ensure_ascii=False, indent=2)+'\n',
                'failures.jsonl': ''.join(json.dumps(f, ensure_ascii=False)+'\n' for f in failures)}
    for name, text in payloads.items():
        tmp = out / (name + '.tmp')
        tmp.write_text(text, encoding='utf-8')
        tmp.replace(out / name)
