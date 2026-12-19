"""自定义统计：采集只看对象与原始表达式，视图只读已保存的同址数据。"""
import ast
from functools import lru_cache
import heapq
import math
import operator
import re
import subprocess

from discovery_store import signature

# 方案可携带完整地图口径。扫描区间和线程仍由接收方选择，避免分享时意外启动大任务。
MAP_OPTIONS = {
    'script': ('地图类型', ()), 'size': ('地图尺寸', ('决斗', '极小', '小', '标准', '大', '巨大')),
    'temperature': ('气温', ('', '炎热', '标准', '寒冷')), 'world_age': ('世界年龄', ('', '新世界', '标准', '古老')),
    'rainfall': ('降雨量', ('', '干旱', '标准', '潮湿', '随机')), 'sea': ('海平面', ('', '低', '标准', '高')),
    'resources': ('资源丰富度', ('', '稀少', '标准', '丰富')), 'start': ('起始位置', ('', '平衡', '标准', '传奇')),
    'ley': ('地脉', ('关闭', '开启')),
}


@lru_cache(maxsize=32)
def check_header(probe, modified, header):
    # 缓存键包含探针文件的修改时间；只改统计视图时不反复启动进程。
    result = subprocess.run([probe, '--check-metrics'], input=header.encode(), capture_output=True, timeout=10)
    if result.returncode:
        raise ValueError(result.stderr.decode(errors='replace').strip() or '请更新统计探针')


EXAMPLES = {
    '奇观受益区 · 已有数据': '''名称 = 帕依提提受益区
对象 = 奇观受益区
主奇观 = 帕依提提
指标.香料数 = 受益格.计数(格.香料)
指标.林丘数 = 受益格.计数(格.林丘)
指标.双邻接 = 受益格.计数(格.邻接数 >= 2)
指标.最高产 = 受益格.最大值(格.总产出)
排行榜 = 香料数, 最高产
分布 = 林丘数
分母 = 有对象地图
概率.香料林丘 = 香料数 >= 1 && 林丘数 >= 2
前沿.林丘与产出 = 林丘数, 最高产''',
    '孤品与奇观 · 已有数据': '''名称 = 全图陆地孤品
对象 = 地图摘要
指标.孤品 = 陆地孤品数
指标.城址 = 可坐城数
指标.距离 = 最近双奇观距离
排行榜 = 孤品, 距离↓
分布 = 孤品
概率.至少三种孤品 = 孤品 >= 3
分组榜.每档最多城址 = 孤品, 城址
前沿.孤品与距离 = 孤品, 距离↓''',
    '沿海城址 · 采集': '''名称 = 沿海城址
对象 = 全部可坐城格
对象条件 = 中心.沿海
水上资源 = 计入
指标.海资 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.有资源)
指标.海奢 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.奢侈)
指标.礁石奢侈 = 中心.三环.计数(格.礁石 && 格.奢侈 && !格.湖泊)
指标.林丘 = 中心.三环.计数(格.林丘)
指标.前三粮锤 = 中心.一环.前N求和(3,格.可见粮锤)
排行榜 = 海资, 礁石奢侈
分布 = 海奢
分母 = 全部地图
概率.海洋组合 = 海资 >= 10 && 海奢 >= 4
分组榜.同海奢最多林丘 = 海奢, 林丘
前沿.海陆均衡 = 海奢, 林丘, 前三粮锤''',
    '指定奇观 · 采集': '''名称 = 百内国家公园
对象 = 指定奇观
主奇观 = 百内国家公园
指标.林丘 = 主奇观.一环.计数(格.林丘)
指标.淡水城址 = 主奇观.二环.计数(格.可坐城 && 格.淡水)
指标.最高粮锤 = 主奇观.一环.最大值(格.可见粮锤)
派生.综合 = 林丘 * 2 + 淡水城址
排行榜 = 林丘, 综合
分布 = 林丘
分母 = 有对象地图
概率.全林丘 = 林丘 == 8
前沿.综合开局 = 林丘, 最高粮锤'''
}

# 使用语法树识别算术和比较，不执行用户代码，也不接受调用、索引、成员或任意 SQL。
OPS = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul,
       ast.Div: operator.truediv, ast.Lt: operator.lt, ast.LtE: operator.le,
       ast.Gt: operator.gt, ast.GtE: operator.ge, ast.Eq: operator.eq, ast.NotEq: operator.ne,
       ast.USub: operator.neg, ast.Not: operator.not_}


class Formula:
    def __init__(self, text, allowed, boolean=False):
        self.deps = set()
        def parse(node):
            if isinstance(node, ast.Name):
                if node.id not in allowed:
                    raise ValueError('未知指标或字段：' + node.id)
                self.deps.add(node.id)
                return operator.itemgetter(node.id)
            if isinstance(node, ast.Constant) and type(node.value) in (int, float) and abs(node.value) <= 1e15:
                return lambda row: node.value
            if isinstance(node, ast.BoolOp):
                reduce = all if isinstance(node.op, ast.And) else any
                args = [parse(arg) for arg in node.values]
                return lambda row: reduce(arg(row) for arg in args)
            if isinstance(node, ast.Compare) and len(node.ops) == 1:
                op = OPS.get(type(node.ops[0]))
                lhs, rhs = parse(node.left), parse(node.comparators[0])
            elif isinstance(node, ast.BinOp):
                op = OPS.get(type(node.op))
                lhs, rhs = parse(node.left), parse(node.right)
            elif isinstance(node, ast.UnaryOp) and type(node.op) in OPS:
                op, arg = OPS[type(node.op)], parse(node.operand)
                return lambda row: op(arg(row))
            else:
                raise ValueError('只支持指标名、数值、四则运算、比较与逻辑运算')
            if not op:
                raise ValueError('此运算符不可用')
            return lambda row: op(lhs(row), rhs(row))
        try:
            expression = re.sub('!(?!=)', ' not ', text.replace('&&', ' and ').replace('||', ' or '))
            tree = ast.parse(expression.strip(), mode='eval')
        except (SyntaxError, ValueError) as exc:
            raise ValueError('无法解析表达式：' + text) from exc
        if sum(1 for _ in ast.walk(tree)) > 128:
            raise ValueError('表达式过长')
        if boolean and not (isinstance(tree.body, (ast.BoolOp, ast.Compare)) or
                            isinstance(tree.body, ast.UnaryOp) and isinstance(tree.body.op, ast.Not)):
            raise ValueError('概率或筛选条件必须是比较式或逻辑式')
        self.fn = parse(tree.body)

    def __call__(self, row):
        if any(row[name] is None for name in self.deps):
            return None
        try:
            value = self.fn(row)
            if type(value) is bool:
                return int(value)
            return value if math.isfinite(value) else None
        except ArithmeticError:
            return None


BIOMES = ('海洋', '海岸', '草原', '平原', '沙漠', '冻土', '雪地')
FEATURES = ('无地貌', '火山', '泛滥平原', '冰', '沼泽', '雨林', '森林', '礁石', '绿洲', '地热裂缝')
YIELDS = ('粮食', '生产力', '金币', '科技', '文化', '信仰')
MAP_FIELDS = ('陆地孤品数', '可坐城数', '奇观数', '最近双奇观距离')
TILE_FIELDS = (*BIOMES, *FEATURES, *YIELDS, '丘陵', '林丘', '邻接数', '粮锤', '总产出', '净增产出', '有可见资源')


def fields(text):
    if not isinstance(text, str) or not text.strip() or len(text.encode()) > 16384 or '\0' in text:
        raise ValueError('请填写统计方案（最多 16 KiB）')
    result = {}
    for n, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        key, _, value = (s.strip() for s in line.partition('='))
        if not key or not value or key in result:
            raise ValueError(f'第 {n} 行缺少字段、值或字段重复：{key}')
        result[key] = value
    return result


class Plan:
    """只将版本化的采集头发到计算端。指标名、派生公式、概率、榜单均留在 Windows。"""
    def __init__(self, text, catalog, probe=None, scripts=()):
        self.text = text
        raw = fields(text)
        def choice(key, choices):
            value = raw.pop(key, choices[0])
            if value not in choices:
                raise ValueError(key + ' 可选：' + '、'.join(choices))
            return value
        def section(prefix):
            return {k[len(prefix)+1:]: raw.pop(k) for k in list(raw) if k.startswith(prefix + '.')}
        self.settings = {}
        if any(label in raw for label,_ in MAP_OPTIONS.values()):
            for key,(label, names) in MAP_OPTIONS.items():
                choices = scripts if key == 'script' else names
                if raw.get(label) not in choices:
                    raise ValueError(f'方案带地图设置时必须填写完整。{label} 可选：' + '、'.join(filter(bool, choices)))
                self.settings[key] = choices.index(raw.pop(label))
        self.kind = choice('对象', ('地图摘要', '奇观受益区', '地图', '指定奇观', '全部可坐城格'))
        self.name = raw.pop('名称', self.kind)
        self.denominator = choice('分母', ('全部地图', '有对象地图', '全部对象'))
        self.unique = choice('每图', ('最佳', '全部')) == '最佳'
        top = raw.pop('每榜', '10')
        if not top.isascii() or not top.isdigit() or len(top) > 3 or not 1 <= int(top) <= 100:
            raise ValueError('每榜必须是 1 到 100 的整数')
        self.limit = int(top)
        self.wonder = 0
        if self.kind in ('指定奇观', '奇观受益区'):
            target = raw.pop('主奇观', '')
            self.wonder = next((int(k) for k, v in catalog.get('wonders', {}).items() if v == target), 0)
            if not self.wonder and (target or self.kind == '指定奇观'):
                raise ValueError('请填写主奇观的完整官方名称，并确保已构建 seedlab')
        self.columns = section('指标')
        self.derived = {}
        if not 1 <= len(self.columns) <= 16:
            raise ValueError('请定义 1–16 项「指标.名称 = 表达式」')
        self.names = list(self.columns)
        self.header = self.schema = None
        self.saved = []
        if self.kind == '地图摘要':
            self.saved = [Formula(expr, MAP_FIELDS) for expr in self.columns.values()]
        elif self.kind == '奇观受益区':
            self.goods = catalog.get('resources', {})
            for expr in self.columns.values():
                m = re.fullmatch(r'受益格\.(计数|求和|最大值|最小值)\((.+)\)', expr)
                if not m:
                    raise ValueError('请使用 受益格.计数/求和/最大值/最小值(格.字段)')
                self.saved.append((m[1], Formula(m[2].replace('格.', ''), (*TILE_FIELDS, *self.goods.values()))))
            self.needed = set().union(*(f.deps for _, f in self.saved))
        else:
            choice('资源层', ('天然',))
            water = int(choice('水上资源', ('计入', '排除')) == '计入')
            condition = raw.pop('对象条件', 'true')
            self.schema = [[self.kind, self.wonder, water, condition], list(self.columns.values())]
            self.key = signature(self.schema)
            self.header = '\n'.join([f'{self.key} {int(self.kind == "全部可坐城格")} {self.wonder} {water} {len(self.columns)}',
                                    condition, *self.columns.values()]) + '\n'
            if probe:
                check_header(probe, probe.stat().st_mtime_ns, self.header)
        for name, expr in section('派生').items():
            self.derived[name] = Formula(expr, self.names)
            self.names.append(name)
        if (len(self.names) > 24 or len(set(self.names)) != len(self.names) or
                any(not re.fullmatch(r'[^\W\d]\w{0,23}', n) for n in self.names)):
            raise ValueError('最多 24 个不重复的指标与派生列，列名不能以数字开头或含标点')
        self.where = Formula(raw.pop('筛选'), self.names, True) if '筛选' in raw else None
        self.tests = {k: Formula(expr, self.names, True) for k, expr in section('概率').items()}
        if not all(self.tests):
            raise ValueError('请为概率条件命名')
        def axes(expr):
            result = []
            for item in re.split('[,，]', expr):
                item = item.strip()
                name = item.rstrip('↑↓').strip()
                if name not in self.names or name in [k for k, _ in result]:
                    raise ValueError('请检查指标名是否存在或重复：' + name)
                result.append((name, -1 if item.endswith('↓') else 1))
            return result
        self.views = []
        for key in ['排行榜', '分布', '汇总']:
            if key in raw:
                self.views.extend((key, n, [(n, d)]) for n, d in axes(raw.pop(key)))
        for key, limits in [('分组榜', (2, 2)), ('前沿', (2, 3))]:
            for name, expr in section(key).items():
                if not name:
                    raise ValueError('请为统计视图命名')
                dims = axes(expr)
                if not limits[0] <= len(dims) <= limits[1]:
                    raise ValueError(f'{key}需要 {limits[0]} 至 {limits[1]} 个不同指标')
                self.views.append((key, name, dims))
        if not self.views and not self.tests:
            self.views.append(('排行榜', self.names[0], [(self.names[0], 1)]))
        if len(self.views) + len(self.tests) > 20:
            raise ValueError('每份方案最多 20 个统计视图或概率条件')
        if raw:
            raise ValueError('未知或不适用于该对象的字段：' + next(iter(raw)))

    def check_settings(self, spec):
        if any(spec.get(k) != v for k,v in self.settings.items()):
            raise ValueError('方案与地图参数不一致。请载入方案设置后新建任务，不能混入当前任务。')

    def history(self, data):
        if self.kind == '地图摘要':
            env = dict(陆地孤品数=len(data['singles'].get('origins', [])) if 'singles' in data else None,
                       可坐城数=data['centers'], 奇观数=len(data['wonders']),
                       最近双奇观距离=min((p[2] for p in data['pairs']), default=None))
            yield -1, 0, [f(env) for f in self.saved]
            return
        for wid, center, tiles, _ in data['wonders']:
            if not tiles or (self.wonder and wid != self.wonder):
                continue
            rows = []
            for _, n, biome, hill, feature, resource, y, bonus in tiles:
                env = dict.fromkeys(self.needed, 0)
                env.update(zip(YIELDS, y))
                env.update(邻接数=n, 丘陵=hill == 1, 林丘=hill == 1 and feature in (5, 6),
                           有可见资源=resource >= 0, 粮锤=y[0]+y[1], 总产出=sum(y), 净增产出=sum(bonus))
                env[BIOMES[biome]] = env[FEATURES[feature]] = 1
                if resource >= 0:
                    env[self.goods.get(str(resource))] = 1
                rows.append(env)
            values = []
            for op, fn in self.saved:
                seq = [fn(r) for r in rows]
                values.append(None if None in seq else sum(map(bool, seq)) if op == '计数' else
                              {'求和': sum, '最大值': max, '最小值': min}[op](seq))
            yield center, wid, values


    def projection(self, schema):
        if self.schema and schema and schema[0] == self.schema[0]:
            columns = schema[1]
            return [columns.index(c)+1 if c in columns else None for c in self.schema[1]]
        return None


class Collector:
    """流式累加，不保留整个任务的城址表；只在同一对象上做联合判断。"""
    def __init__(self, plan, schemas):
        self.plan = plan
        self.projections = {}
        for key, schema in schemas.items():
            if mapping := plan.projection(schema):
                self.projections[key] = mapping
        self.valid = self.covered = self.objects = self.selected = 0
        self.coverage = dict.fromkeys(plan.columns, 0)
        self.saved_keys = [key for key, mapping in self.projections.items() if any(mapping)]
        self.results = [{} for _ in plan.views]
        self.dominated = [set() for _ in plan.views]
        self.view_maps = [0 for _ in plan.views]
        self.tests = {name: [0, 0] for name in plan.tests}

    def combine(self, obj, source):
        # 补算过的历史列也能参与新方案。只合并对象域完全相同，并且格号逐一相同的记录。
        key, other = source
        extra = self.projections.get(key)
        if not extra or not any(extra):
            return
        old_key, rows = obj.get('custom', [None, []])
        old = self.projections.get(old_key)
        if not old or None not in extra:
            obj['custom'] = source
            return
        if not any(j and not i for i,j in zip(old, extra)):
            return
        if len(rows) != len(other) or any(a[0] != b[0] for a,b in zip(rows, other)):
            raise ValueError('补算明细与原有对象格号不一致，未合并')
        mapping = tuple(k if i or j else None for k, (i,j) in enumerate(zip(old, extra), 1))
        token = ('合并', mapping)
        self.projections[token] = mapping
        obj['custom'] = [token, [[a[0]] + [a[i] if i else b[j] if j else None for i,j in zip(old, extra)]
                                 for a,b in zip(rows, other)]]

    def includes(self, obj):
        if self.plan.schema is None:
            return True
        key = obj.get('custom', [None])[0]
        return key in self.projections and None not in self.projections[key]

    def add(self, seq, seed, obj):
        self.valid += 1
        plan = self.plan
        if plan.schema:
            key, rows = obj.get('custom', [None, []])
            projection = self.projections.get(key)
            if not projection:
                return
            for column, index in zip(plan.columns, projection):
                if index is not None:
                    self.coverage[column] += 1
            absent = {k for k,i in zip(plan.columns, projection) if i is None}
            records = ((r[0], plan.wonder, [r[i] if i else None for i in projection]) for r in rows)
        else:
            absent = set()
            if plan.kind == '地图摘要' and 'singles' not in obj:
                absent.update(k for k,f in zip(plan.columns, plan.saved) if '陆地孤品数' in f.deps)
            records = plan.history(obj)
        if not absent:
            self.covered += 1
        # 新列尚未覆盖旧批次时，原有的单项榜与概率继续使用它们自己的有效样本。
        for name, fn in plan.derived.items():
            if fn.deps & absent:
                absent.add(name)
        if plan.where and plan.where.deps & absent:
            return
        active = []
        for i, (kind, name, axes) in enumerate(plan.views):
            if all(col not in absent for col,_ in axes):
                self.view_maps[i] += 1
                active.append((i, kind, name, axes, self.results[i]))
        # 每图只保留每个榜、每个分组的最佳对象，不先按单项裁掉联合极值。
        winners = {}
        hits, unknown = set(), set()
        filter_unknown = False
        seen = False
        for tile, wid, values in records:
            self.objects += 1
            row = dict(zip(plan.columns, values))
            for name, fn in plan.derived.items():
                row[name] = fn(row)
            if plan.where:
                ok = plan.where(row)
                if not ok:
                    filter_unknown |= ok is None
                    continue
            seen = True
            self.selected += 1
            for name, fn in plan.tests.items():
                value = fn(row)
                if value is None:
                    unknown.add(name)
                    continue
                if plan.denominator == '全部对象':
                    self.tests[name][0] += bool(value)
                    self.tests[name][1] += 1
                elif value:
                    hits.add(name)
            for i, kind, name, axes, bucket in active:
                x = row[axes[-1][0]]
                if x is None:
                    continue
                if kind == '汇总':
                    if not bucket:
                        bucket.update(count=1, low=x, high=x, mean=x)
                    else:
                        bucket['count'] += 1
                        bucket['low'] = min(x, bucket['low'])
                        bucket['high'] = max(x, bucket['high'])
                        n = bucket['count']
                        bucket['mean'] = bucket['mean'] * ((n-1)/n) + x/n
                    continue
                if kind == '分布':
                    bucket[x] = bucket.get(x, 0) + 1
                    if len(bucket) > 10000:
                        raise ValueError('分布超过 10000 个不同值，请换用离散指标')
                    continue
                if kind == '前沿':
                    if any(row[col] is None for col,_ in axes):
                        continue
                    point = tuple(row[col]*d for col,d in axes)
                    # 只要一个点被支配，后续新增样本不会令它重返前沿。对高频离散点做有界缓存。
                    rejected = self.dominated[i]
                    if point in rejected:
                        continue
                    if point in bucket:
                        bucket[point][0] += 1
                    elif not any(all(a >= b for a,b in zip(other,point)) for other in bucket):
                        for other in [p for p in bucket if all(a >= b for a,b in zip(point,p))]:
                            del bucket[other]
                        bucket[point] = [1, (point[-1], -seq, -tile, seed, wid, obj['width'], row)]
                        if len(bucket) > 4096:
                            raise ValueError('前沿点过多，请缩小统计范围或减少维度')
                    elif len(rejected) < 16384:
                        rejected.add(point)
                    continue
                group = row[axes[0][0]] if kind == '分组榜' else None
                if kind == '分组榜' and group is None:
                    continue
                entry = (x*axes[-1][1], -seq, -tile, seed, wid, obj['width'], row)
                if plan.unique:
                    if (i,group) not in winners or winners[i,group] < entry:
                        winners[i,group] = entry
                else:
                    self.rank(i, group, entry)
        for (i, group), entry in winners.items():
            self.rank(i, group, entry)
        if plan.denominator != '全部对象':
            for name, fn in plan.tests.items():
                if fn.deps & absent or (not seen and plan.denominator == '有对象地图'):
                    continue
                if name not in hits and (name in unknown or filter_unknown):
                    continue
                self.tests[name][0] += name in hits
                self.tests[name][1] += 1

    def rank(self, i, group, entry):
        bucket = self.results[i]
        heap = bucket.setdefault(group, [])
        if len(bucket) > 250:
            raise ValueError('分组超过 250 档，请使用离散指标')
        if len(heap) < self.plan.limit:
            heapq.heappush(heap, entry)
        elif entry > heap[0]:
            heapq.heapreplace(heap, entry)

    def report(self):
        def item(entry, **kw):
            _, negseq, pos, seed, wonder, width, values = entry
            return dict(seq=-negseq, seed=seed, tile=-pos, width=width, wonder=wonder, values=values, **kw)
        views = []
        for (kind, name, axes), bucket in zip(self.plan.views, self.results):
            view = dict(kind=kind, name=name, axes=axes, coverage=self.view_maps[len(views)])
            if kind == '分布':
                view['hist'] = sorted(bucket.items())
            elif kind == '汇总':
                view['summary'] = dict(bucket)
            elif kind == '前沿':
                view['rows'] = [item(bucket[p][1], ties=bucket[p][0]) for p in sorted(bucket, reverse=True)]
            else:
                view['rows'] = [item(e, group=g) for g in sorted(bucket, reverse=axes[0][1]>0)
                                for e in sorted(bucket[g], reverse=True)]
            views.append(view)
        return dict(valid=self.valid, covered=self.covered, objects=self.objects, selected=self.selected,
                    coverage=self.coverage if self.plan.schema else {}, denominator=self.plan.denominator,
                    tests={k: list(v) for k,v in self.tests.items()}, views=views, names=self.plan.names)
