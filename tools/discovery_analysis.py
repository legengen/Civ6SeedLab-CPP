"""开发看板的只读分析层：每张纳入分布的地图恰好输入一次，不请求探针或改变随机数。"""
from collections import Counter, defaultdict
from hashlib import blake2s
from heapq import heappush, heapreplace
from math import exp, lgamma, log10

from discovery_store import BOARDS, WONDER_BOARDS, add as add_bin

ANALYSIS_VERSION = 2
LIMIT = 20
EXAMPLES = 5


def rarity(hits, total):
    """未观察到或无分母时不给分，不把零次包装成无限稀有。"""
    return log10(total / hits) if 0 < hits <= total else None


def split(seed):
    # 分层只取决于种子。多种配置、负种子及跨进程恢复都使用同一分组。
    r = int.from_bytes(blake2s(str(seed).encode('ascii'), digest_size=4).digest(), 'little') % 10
    return 0 if r < 6 else 1 if r < 8 else 2


def fisher_greater(n, a, b, both):
    """给定边际计数，计算单侧 Fisher 超几何右尾。先求众数较远一侧，再按相邻项比值求和。"""
    if not 0 <= a <= n or not 0 <= b <= n or not max(0, a+b-n) <= both <= min(a, b):
        raise ValueError('关联计数不合法')
    if both == max(0, a+b-n):
        return 1.0

    def choose(x, y):
        return lgamma(x+1) - lgamma(y+1) - lgamma(x-y+1)

    lower = both * (n+2) <= (a+1) * (b+1)
    i = both - 1 if lower else both
    prob = exp(choose(b, i) + choose(n-b, a-i) - choose(n, a))
    tail = prob
    while prob > 1e-15 * tail:
        if lower:
            if i <= max(0, a+b-n):
                break
            prob *= i * (n-b-a+i) / ((b-i+1) * (a-i+1))
            i -= 1
        else:
            if i >= min(a, b):
                break
            prob *= (b-i) * (a-i) / ((i+1) * (n-b-a+i+1))
            i += 1
        tail += prob
    return min(1.0, max(0.0, 1-tail if lower else tail))


def holm(probs):
    """同一配置同一快照内，所有通过验证集筛选的规则一起校正。"""
    adjusted = [1.0] * len(probs)
    running = 0.0
    for j, i in enumerate(sorted(range(len(probs)), key=probs.__getitem__)):
        running = max(running, (len(probs) - j) * probs[i])
        adjusted[i] = min(1.0, running)
    return adjusted


def pareto(points, depth=3):
    """在互异向量上逐层剥离；各维均取大。相同坐标的多个种子共用一个点。"""
    remain = sorted(set(points), reverse=True)
    result = []
    for _ in range(depth):
        if not remain:
            break
        front, other = [], []
        # 先按第一维降序；二维只需比较已见的最大第二维。三维只在小型奇观向量集合上用。
        for p in remain:
            if len(p) == 2:
                dominated = bool(front and front[-1][1] >= p[1])
            else:
                dominated = any(q[1] >= p[1] and q[2] >= p[2] for q in front)
            (other if dominated else front).append(p)
        result.append(front)
        remain = other
    return result


class Frontier:
    def __init__(self):
        self.counts = Counter()
        self.examples = defaultdict(list)

    def offer(self, point, seq, seed, width, peak, origins=None, wrap=True):
        self.counts[point] += 1
        if self.counts[point] <= EXAMPLES:
            i = peak[2]
            row = dict(seq=seq, seed=seed, width=width, position=peak[2:], xy=[i % width, i // width], ties=peak[1])
            if origins is not None:
                row['goods'] = nearby(origins, i, width, 'local', wrap)
                if len(row['goods']) != point[1]:
                    raise ValueError('孤品前沿与同址明细不符')
            self.examples[point].append(row)

    def rows(self, joint=None):
        result = []
        for layer, points in enumerate(pareto(self.counts), 1):
            for p in points:
                row = dict(values=list(p), layer=layer, count=self.counts[p], examples=self.examples[p][:])
                if joint is not None:
                    # 原始联合分布的 l 是最低份数，而本处 l 是精确份数。只有第一层必相等。
                    f, l = p
                    row['reached'] = sum(joint[l][f:])
                    if (layer == 1 and row['reached'] != row['count']) or row['reached'] < row['count']:
                        raise ValueError('同址前沿和联合分布不符')
                result.append(row)
        return result


class Leaders:
    """按指标保留完整经验分布和前 K。同序去重后，前 K 个不同种子一定在各指标前 K 的并集中。"""
    def __init__(self):
        self.hist = Counter()
        self.best = []

    def add(self, value, seq, seed, peak, width, origins=None, wrap=True):
        self.hist[value] += 1
        if len(self.best) == LIMIT and value <= self.best[0][0]:
            return  # 严格按序输入，后到的同值不可能替换堆顶。
        entry = (value, -seq, seed, peak[2:], width, origins, wrap)
        if len(self.best) < LIMIT:
            heappush(self.best, entry)
        elif entry > self.best[0]:
            heapreplace(self.best, entry)

    def rows(self, wid, board, valid):
        total = self.hist.total()
        hits = 0
        tails = {}
        for value in sorted(self.hist, reverse=True):
            hits += self.hist[value]
            tails[value] = hits
        for value, neg, seed, position, width, origins, wrap in self.best:
            i = position[0]
            n = tails[value]
            row = dict(seed=seed, seq=-neg, xy=[i % width, i // width], width=width, position=position,
                       wonder=wid, board=board, value=abs(value), hits=n, eligible=total,
                       score=rarity(n, total), globalScore=rarity(n, valid))
            if origins is not None:
                row['goods'] = nearby(origins, i, width, board, wrap)
                if board == 'direct':
                    if not row['goods'] or row['goods'][0][2:] != [0, 1]:
                        raise ValueError('孤品直坐样例与中心格不符')
                elif len(row['goods']) != value:
                    raise ValueError('孤品种数与样例范围不符')
            yield row


def nearby(origins, center, width, board, wrap=True):
    """只为保留的样例还原范围。与 Map::distance 一致，按地图决定横向环绕，南北不连通。"""
    result = []
    a, x = divmod(center, width)
    for res, tile, settle in origins:
        b, y = divmod(tile, width)
        u, v = x - (a >> 1) - y + (b >> 1), a - b
        d = min(max(abs(t), abs(v), abs(t+v)) for t in ((u, u-width, u+width) if wrap else (u,)))
        if board == 'world' or int(board == 'ring') <= d <= 3:
            result.append([res, tile, None if board == 'world' else d, settle])
    return sorted(result, key=lambda r: (r[2], r[0]))


class SingletonStats:
    """按图计数，不将同图的多个产地、多个城址当成多张图。"""
    def __init__(self):
        self.resources, self.settle = Counter(), Counter()
        self.settleable = 0
        self.boards = {name: Leaders() for name in ('world', 'ring', 'local', 'direct')}
        self.sites = Frontier()
        self.joint = []

    def add(self, seed, data):
        s, seq, width = data['singles'], data['seq'], data['width']
        origins = s['origins'] if s else []
        wrap = data.get('wrapX', True)
        if origins:
            self.settleable += any(o[2] for o in origins)
            for res, _, settle in origins:
                self.resources[res] += 1
                self.settle[res] += settle
            # 全图榜只指定一个代表产地，局部榜坐标始终来自实际入榜城址。
            self.boards['world'].add(len(origins), seq, seed, [0, 0, origins[0][1]], width, origins, wrap)
            for key in ('ring', 'local', 'direct'):
                peak = s[key]
                if peak and (peak[0] > 0 or key == 'direct'):
                    self.boards[key].add(peak[0], seq, seed, peak, width, origins, wrap)
                elif peak:
                    self.boards[key].hist[0] += 1
            peaks = s['joint']
        else:
            # 新版空对象是实测零，不入样例堆；缺少 singles 字段的旧版不进入本类。
            self.boards['world'].hist[0] += 1
            if data['centers']:
                for key in ('ring', 'local'):
                    self.boards[key].hist[0] += 1
            peaks = [data['best'][9]]
        # 精确种数形成前沿；后缀最大保证每图对同一个双下限最多贡献一次。
        while len(self.joint) < len(peaks):
            self.joint.append([])
        score = -1
        for n in reversed(range(len(peaks))):
            peak = peaks[n]
            if peak:
                self.sites.offer((peak[0], n), seq, seed, width, peak, origins, wrap)
                score = max(score, peak[0])
            if score >= 0:
                add_bin(self.joint[n], score)

    def report(self, valid):
        boards = {}
        for name, leaders in self.boards.items():
            hist = leaders.hist
            top = sorted(leaders.rows(0, name, valid), key=lambda r: (-r['value'], r['seq']))
            boards[name] = dict(eligible=hist.total(), hist=[hist[i] for i in range(max(hist, default=-1)+1)], top=top)
        world = self.boards['world'].hist
        if world.total() != valid or sum(n*v for n, v in world.items()) != self.resources.total():
            raise ValueError('孤品全图分布与分资源统计不一致')
        resources = [dict(id=i, count=self.resources[i], settleable=self.settle[i])
                     for i in sorted(self.resources, key=lambda k: (-self.resources[k], k))]
        return dict(valid=valid, withAny=valid-world[0], settleable=self.settleable, resources=resources,
                    boards=boards, sites=self.sites.rows(self.joint))


def rarest(rows, key):
    best = {}
    for r in sorted(rows, key=lambda r: (-r[key], r['seq'], r['wonder'], r['board'])):
        best.setdefault(r['seed'], r)
        if len(best) == LIMIT:
            break
    return list(best.values())


def evidence(n, a, b, hits):
    return dict(n=n, selected=a, target=b, hits=hits, missed=b-hits,
                lift=hits*n/(a*b) if a and b else None)


class Relations:
    """同图或同种奇观内的阈值搜索。只存离散频数表，不保留所有城址或所有地图。"""
    def __init__(self):
        self.outcomes = [Counter() for _ in range(3)]
        self.features = {}

    def add(self, fold, outcome, features):
        self.outcomes[fold][outcome] += 1
        # 未出现的特征视作 0，所有待测条件的阈值均为正数。
        for name, value in features.items():
            if value:
                if name not in self.features:
                    self.features[name] = [Counter() for _ in range(3)]
                self.features[name][fold][value, outcome] += 1

    def discover(self, wid, board):
        # 只在发现集挑目标阈值；离散并列不拆分。找不到有意义的高尾时不强出规则。
        n = self.outcomes[0].total()
        hits, options = 0, []
        for y, count in sorted(self.outcomes[0].items(), reverse=True):
            hits += count
            if 3 <= hits <= n * .30:
                options.append((abs(hits - .10*n), -y))
        if not options:
            return
        target = -min(options)[1]
        totals = [(h.total(), sum(v for y, v in h.items() if y >= target)) for h in self.outcomes]
        for name, tables in self.features.items():
            # 每个特征只让发现集里最能区分目标的一个阈值进入验证集。
            chosen = None
            for cutoff in sorted({x for x, _ in tables[0]}):
                train = self.measure(tables[0], totals[0], cutoff, target)
                a, b, h = train['selected'], train['target'], train['hits']
                if not (5 <= a < n and h >= 3 and h*n > a*b):
                    continue
                # 固定目标时相当于比较正向 phi 相关系数；不按最大 Lift 偏爱极小样本。
                rank = (h*n-a*b)**2 / (a*(n-a))
                if chosen is None or rank > chosen[0]:
                    chosen = rank, cutoff, train
            if not chosen:
                continue
            _, cutoff, train = chosen
            check = self.measure(tables[1], totals[1], cutoff, target)
            qualified = check['selected'] >= 3 and check['hits'] >= 2 and check['lift'] > 1
            test = self.measure(tables[2], totals[2], cutoff, target) if qualified else None
            row = dict(wonder=wid, board=board, feature=name, cutoff=cutoff, threshold=target,
                       train=train, validation=check, holdout=test, p=None, adjusted=None,
                       verdict='weak' if check['target'] and check['selected'] >= 3 else 'small')
            if qualified:
                row['p'] = fisher_greater(test['n'], test['selected'], test['target'], test['hits'])
            yield row

    @staticmethod
    def measure(table, totals, cutoff, target):
        selected = hits = 0
        for (x, y), count in table.items():
            if x >= cutoff:
                selected += count
                if y >= target:
                    hits += count
        return evidence(totals[0], selected, totals[1], hits)


def verify_rules(rows):
    family = [r for r in rows if r['p'] is not None]
    for row, adj in zip(family, holm([r['p'] for r in family]), strict=True):
        row['adjusted'] = adj
        test = row['holdout']
        if test['selected'] < 5 or test['target'] < 3:
            row['verdict'] = 'small'
        elif test['lift'] <= 1:
            row['verdict'] = 'weak'
        else:
            row['verdict'] = 'passed' if adj <= .05 and test['hits'] >= 3 else 'hint'
    order = ('passed', 'hint', 'small', 'weak')
    return sorted(rows, key=lambda r: (order.index(r['verdict']), r['adjusted'] if r['p'] is not None else 1,
                                      -r['train']['hits'], r['wonder'], r['board'], str(r['feature'])))


def wonder_features(tiles, peaks):
    # 自动发现和查看命中样本必须使用相同的特征口径。
    features = {'wood': peaks['wood'][0], 'land': len(tiles), 'hills': 0, 'trees': 0,
                'double': 0, 'resources': 0, 'doubleResource': 0, 'woodResource': 0}
    for _, contacts, _, hill, feature, resource, *_ in tiles:
        trees = feature in (5, 6)
        features['hills'] += hill == 1
        features['trees'] += trees
        features['double'] += contacts >= 2
        features['resources'] += resource >= 0
        features['doubleResource'] += contacts >= 2 and resource >= 0
        features['woodResource'] += hill == 1 and trees and resource >= 0
    return features


def rule_peak(data, wonder, board, feature, cutoff, threshold):
    """只还原同时命中前提和目标的样本，不把同图出现当作同址。"""
    if wonder:
        name = next((k for k, b in WONDER_BOARDS.items() if b == board and k != 'wood'), None)
        if not name or len(data['best']) == 15:
            return None
        for wid, _, tiles, peaks in data['wonders']:
            if wid == wonder and tiles and wonder_features(tiles, peaks).get(feature, 0) >= cutoff:
                peak = peaks[name]
                return peak if peak and peak[0] >= threshold else None
    elif board in (9, 10) and cutoff == 1 and any(w[0] == feature for w in data['wonders']):
        peak = data['best'][board]
        if peak and peak[0] >= threshold:
            return peak
    return None


class Collector:
    """按 (版本, 任务, 配置) 隔离；输入必须按原始序号递增，且先排除失败与重复。"""
    def __init__(self):
        self.folds = [0, 0, 0]
        self.leaders = defaultdict(Leaders)
        self.sites = Frontier()
        self.wonders = defaultdict(Frontier)
        self.links = defaultdict(Relations)
        self.singles = None
        self.size = None
        self.last_seq = -1

    def add(self, seed, data):
        seq, width, best = data['seq'], data['width'], data['best']
        if len(best) not in (15, len(BOARDS)) or self.size not in (None, len(best)):
            raise ValueError('不能混合不同版本的地图摘要')
        if seq <= self.last_seq:
            raise ValueError('地图摘要必须按原序号严格递增')
        if self.size is None and 'singles' in data:
            self.singles = SingletonStats()
        if ('singles' in data) != (self.singles is not None):
            raise ValueError('不能混合已统计和未统计孤品的地图摘要')
        if self.singles is not None:
            self.singles.add(seed, data)
        self.last_seq = seq
        self.size = len(best)
        fold = split(seed)
        self.folds[fold] += 1
        # 旧林丘与新版分奇观林丘均不跨奇观混排。双奇观间距反向比较。
        for board in range(1, 15):
            p = best[board]
            if p:
                self.leaders[0, board].add(-p[0] if board == 1 else p[0], seq, seed, p, width)
        for l, peak in enumerate(data['joint']):
            if peak:
                self.sites.offer((peak[0], l), seq, seed, width, peak)
        present = {w[0]: 1 for w in data['wonders']}
        for board in (9, 10):
            if best[board]:
                self.links[0, board].add(fold, best[board][0], present)
        if self.size == 15:
            return
        for wid, _, tiles, peaks in data['wonders']:
            if not tiles:
                continue
            features = wonder_features(tiles, peaks)
            for key, board in WONDER_BOARDS.items():
                p = peaks[key]
                if p:
                    self.leaders[wid, board].add(p[0], seq, seed, p, width)
                    if key != 'wood':
                        self.links[wid, board].add(fold, p[0], features)
            if peaks['three']:
                point = (peaks['three'][0], peaks['wood'][0], peaks['total'][0])
                self.wonders[wid].offer(point, seq, seed, width, peaks['three'])

    def report(self, stats):
        valid = stats['valid']
        if sum(self.folds) != valid:
            raise ValueError('分析摘要数量和有效地图分母不一致')
        groups = defaultdict(list)
        for (wid, board), leaders in self.leaders.items():
            groups[wid].extend(leaders.rows(wid, board, valid))
        rules = verify_rules([r for (w, b), rel in self.links.items() for r in rel.discover(w, b)])
        return dict(version=ANALYSIS_VERSION, valid=valid, folds=self.folds[:],
                    rare={str(w): rarest(rows, 'score') for w, rows in groups.items()},
                    overall=rarest((r for rows in groups.values() for r in rows), 'globalScore'),
                    singles=self.singles.report(valid) if self.singles else None,
                    sites=self.sites.rows(stats['joint']),
                    wonders={str(w): v.rows() for w, v in self.wonders.items()}, rules=rules)
