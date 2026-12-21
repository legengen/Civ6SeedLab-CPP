"""原生统计执行与历史重排。仅结果任务按整图分块，快照、命中行和断点原子提交。"""
from array import array
import ast
from itertools import chain, islice
import json
import math
import sys
import subprocess
import tempfile
import zlib

from discovery_metrics import Collector, MAP_FIELDS, TILE_FIELDS
from discovery_store import FIELDS, checkpoint, compact, signature, signed


# 修改归约协议或统计语义时同步升级。本机和分布式任务签名都包含此值。
FORMAT = 1
PAGE = 25


def collector(plan):
    return Collector(plan, {plan.key: plan.schema} if plan.schema else {})


def initialize(db, plan):
    # 仅结果任务的程序不可变，和状态一起保存在主库。不写逐图表或另一个版本库。
    db.execute('''CREATE TABLE reduction(id INTEGER PRIMARY KEY CHECK(id=1), text TEXT, end_seq INTEGER,
                last_start INTEGER, checksum BLOB, stopped INTEGER, valid INTEGER, remaining INTEGER, body BLOB)''')
    db.execute('''CREATE TABLE matches(view INTEGER, ordinal INTEGER, seq INTEGER, body BLOB,
                PRIMARY KEY(view,ordinal)) WITHOUT ROWID''')
    db.execute('CREATE TABLE match_maps(seq INTEGER PRIMARY KEY, ref BLOB NOT NULL)')
    if plan.matrix:
        # 固定列顺序，数值与重建依据分存，重排时完全不读随机终态和奇观坐标。
        db.execute('''CREATE TABLE metric_blocks(start INTEGER PRIMARY KEY, n INTEGER NOT NULL,
                   objects INTEGER NOT NULL, body BLOB NOT NULL, refs BLOB NOT NULL)''')
    db.execute('INSERT INTO reduction VALUES(1,?,0,-1,NULL,0,0,?,?)',
               (plan.text, plan.stop_after, encode(collector(plan).report())))


def encode(obj):
    raw = json.dumps(obj, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode()
    return zlib.compress(raw, 1)


def decode(blob):
    return json.loads(zlib.decompress(blob))


def remaining(db, plan):
    if plan.stop_index is not None:
        return db.execute('SELECT remaining FROM reduction').fetchone()[0]


def batch(plan, first, offset, items, left):
    """Python 对照及精度回退。命中以地图为单位，保留末图的全部命中对象。"""
    agg = collector(plan)
    n = failed = 0
    matrix, proofs = [], {}
    def emit(seq, tile, wid, width, row, ref):
        matrix.append([seq, tile, wid, width, *row.values()])
        proofs[str(seq)] = ref
    for obj in items:
        seq = offset + n
        if obj['seq'] != seq:
            raise ValueError('归约输入的序号不连续')
        n += 1
        if 'error' in obj:
            failed += 1
            continue
        if plan.schema and obj.get('custom', [None])[0] != plan.key:
            raise ValueError('收到的统计列与方案不一致')
        agg.add(seq, signed(first + seq), obj, emit if plan.matrix else None)
        if left is not None and agg.matched[plan.stop_index] >= left:
            break
    result = agg.report()
    part = dict(format=FORMAT, program=signature(plan.text), offset=offset, n=n, failed=failed, result=result)
    if plan.matrix:
        part.update(matrix=matrix, matrixRefs=proofs)
    # 一图可能命中数千个城址或多路条件。重建校验信息只随首个命中传一次。
    refs = {}
    for view in result['views']:
        if view['kind'] == '命中':
            for row in view['rows']:
                refs.setdefault(str(row['seq']), row.pop('ref'))
    if refs:
        part['matchRefs'] = refs
    return part


# 紧凑前缀指令只使用内部列号，不在 C++ 里解析方案文本或执行外部代码。
_OP = {ast.Add:'add', ast.Sub:'sub', ast.Mult:'mul', ast.Div:'div', ast.USub:'neg', ast.Not:'not',
       ast.Eq:'eq', ast.NotEq:'ne', ast.Lt:'lt', ast.LtE:'le', ast.Gt:'gt', ast.GtE:'ge',
       ast.And:'and', ast.Or:'or'}
_KINDS = ('排行榜', '分组榜', '分布', '汇总', '前沿', '命中')


def _instructions(node, columns):
    if isinstance(node, ast.Name):
        yield 'v'
        yield columns[node.id]
        return
    if isinstance(node, ast.Constant):
        yield 'n'
        yield node.value
        return
    if isinstance(node, ast.UnaryOp):
        op, args = _OP[type(node.op)], [node.operand]
    elif isinstance(node, ast.BinOp):
        op, args = _OP[type(node.op)], [node.left, node.right]
    elif isinstance(node, ast.Compare):
        op, args = _OP[type(node.ops[0])], [node.left, *node.comparators]
    elif isinstance(node, ast.BoolOp):
        op, args = _OP[type(node.op)], node.values
    elif isinstance(node, ast.Call):
        op, args = node.func.id, node.args
    else:
        raise ValueError('原生统计不支持该公式节点')
    # 三项以上的逻辑和 min/max 左结合，保留原有求值顺序和短路行为。
    yield from [op] * max(1, len(args) - 1)
    for arg in args:
        yield from _instructions(arg, columns)


def _program(plan, step, left):
    source = 0 if plan.schema else 1 if plan.kind == '地图摘要' else 2
    columns = {name:i for i, name in enumerate(plan.names)}
    denom = ('全部地图', '有对象地图', '全部对象').index(plan.denominator)
    tokens = ['R1', step, source, plan.wonder, len(plan.columns), len(columns), denom,
              len(plan.tests), len(plan.totals), len(plan.views) + int(plan.matrix),
              -1 if plan.stop_index is None else plan.stop_index, left or 0]
    if source == 1:
        labels = {name:i for i, name in enumerate(MAP_FIELDS)}
        for fn in plan.saved:
            tokens.extend(_instructions(fn.tree, labels))
    elif source == 2:
        labels = {name:i for i, name in enumerate(TILE_FIELDS)}
        labels.update((name, len(TILE_FIELDS)+int(k)) for k, name in plan.goods.items())
        for op, fn in plan.saved:
            tokens.append(('计数', '求和', '最大值', '最小值').index(op))
            tokens.extend(_instructions(fn.tree, labels))

    def condition(fn):
        tokens.append(int(fn is not None))
        if fn:
            tokens.extend(_instructions(fn.tree, columns))

    for fn in plan.derived.values():
        tokens.extend(_instructions(fn.tree, columns))
    condition(plan.where)
    for fn in (*plan.tests.values(), *plan.totals.values()):
        tokens.extend(_instructions(fn.tree, columns))
    for i, (kind, _, axes) in enumerate(plan.views):
        tokens.extend((_KINDS.index(kind), plan.limits.get(i, plan.limit),
                       int(plan.unique_by.get(i, plan.unique)), len(axes)))
        tokens.extend((columns[name]+1)*direction for name, direction in axes)
        condition(plan.filters.get(i))
    if plan.matrix:
        # 复用 R1 的逐对象输出。附加通道在所有用户视图之后，不能影响用户命中停止点。
        tokens.extend((_KINDS.index('命中'), 1, 0, 0, 0))
    return ' '.join(map(str, tokens)) + '\n'


def native_header(plan, step, left):
    return plan.header + _program(plan, step, left)


def expand(plan, first, packet):
    """仅为入选的候选补回列名与地图引用，保持旧的跨端结果协议。"""
    offset, n, refs = packet['offset'], packet['n'], packet['refs']
    if (len(packet['views']) != len(plan.views) + int(plan.matrix) or len(packet['tests']) != len(plan.tests)
            or len(packet['sums']) != len(plan.totals)):
        raise ValueError('原生归约输出与统计方案不符')
    sums = dict(zip(plan.totals, packet['sums']))
    facts = dict(sums)
    for name, fn in plan.scalars.items():
        facts[name] = fn(facts) if packet['sumCount'] else None
    report = dict(name=plan.name, valid=n, covered=n, objects=packet['objects'], selected=packet['selected'],
                  sums=sums, sumCount=packet['sumCount'], scalars={k:facts[k] for k in plan.scalars},
                  coverage=dict.fromkeys(plan.columns, n) if plan.schema else {}, denominator=plan.denominator,
                  tests=dict(zip(plan.tests, packet['tests'])), views=[], names=plan.names)
    part = dict(format=FORMAT, program=signature(plan.text), offset=offset, n=n, failed=0, result=report)
    if plan.matrix:
        hits = packet['views'][-1]
        part['matrix'] = [[seq, tile, wid, refs[str(seq)]['width'], *values]
                          for seq, tile, wid, _, *values in islice(hits, 1, None)]
        part['matrixRefs'] = refs
        if hits[0] != len(refs):
            raise ValueError('矩阵与重建引用数量不符')
    match_refs = {}
    for (kind, name, axes), data in zip(plan.views, packet['views']):
        view = dict(kind=kind, name=name, axes=axes, coverage=n)
        report['views'].append(view)
        if kind == '分布':
            view['hist'] = list(map(tuple, data))
            continue
        if kind == '汇总':
            view['summary'] = dict(zip(('count','low','high','mean'), data))
            continue
        rows = []
        view['rows'] = rows
        if kind == '命中':
            view.update(hitMaps=data[0], count=len(data)-1)
            data = islice(data, 1, None)
        for record in data:
            seq, tile, wid, ties, *values = record
            if len(values) != len(plan.names) or not offset <= seq < offset+n:
                raise ValueError('原生归约候选列或序号错误')
            key = str(seq)
            ref = refs[key]
            row = dict(seq=seq, seed=signed(first+seq), tile=tile, wonder=wid, width=ref['width'],
                       values=dict(zip(plan.names, values)))
            if kind == '命中':
                match_refs[key] = ref
            else:
                row['ref'] = ref
                if kind == '前沿':
                    row['ties'] = ties
                else:
                    row['group'] = row['values'][axes[0][0]] if kind == '分组榜' else None
            rows.append(row)
    if match_refs:
        part['matchRefs'] = match_refs
    return part


def replay(probe, collector, rows):
    """整批列已齐时批量重排。小批次、失败图空洞、缺列和大整数保留原解释器语义。"""
    plan = collector.plan
    if plan.kind != '全部可坐城格' or plan.reduced or not rows or len(rows) > 64:
        return False
    if sum(len(data.get('custom', (None, []))[1]) for _, _, data in rows) < 4096:
        return False
    first = rows[0][1] - rows[0][0]
    inputs = bytearray((str(len(plan.columns))+'\n'+_program(plan, len(rows), None)).encode())
    for i, (seq, seed, data) in enumerate(rows):
        if seq != rows[0][0]+i or seed != signed(first+seq) or not collector.includes(data):
            return False
        key, sites = data['custom']
        projection = collector.projections[key]
        stride = len(sites[0]) if sites else max(projection)+1
        if sites and any(len(site) != stride for site in sites):
            raise ValueError('城址明细列宽不一致')
        inputs.extend((' '.join(map(str, (seq, data['width'], stride, len(sites), *projection)))+'\n').encode())
        try:
            values = array('d', chain.from_iterable(sites))
        except TypeError:
            values = array('d', (x if x is not None else float('nan') for x in chain.from_iterable(sites)))
        inputs.extend(memoryview(values).cast('B'))
    # 只发送已投影的列号和本机数值矩阵；本模式不接收任何地图参数或生成指令。
    with subprocess.Popen([probe, '--reduce-rows'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as proc:
        try:
            body, error = proc.communicate(inputs, timeout=120)
        except BaseException:
            proc.kill()
            raise
        if proc.returncode:
            raise ValueError('历史明细归约失败：' + error.decode(errors='replace')[-1200:])
    packet = json.loads(body)
    if packet.get('reference'):
        return False
    if packet['offset'] != rows[0][0] or packet['n'] != len(rows):
        raise ValueError('历史明细与归约区间不一致')
    collector.merge(expand(plan, first, packet)['result'])
    return True


def blocks(probe, plan, spec, start, end, step, left, *, native=True):
    """本机和 Mac 共用有序数据流。调用者提前退出时必须关闭迭代器，释放子进程。"""
    first = spec['first']
    config = ' '.join(str(spec[k]) for k in FIELDS)
    while start < end:
        last = min(start+16384, end)
        header = native_header(plan, step, left) if native else plan.header
        args = [str(probe), str(spec['threads']), '4', '4', '--reduce' if native else '--metrics']
        with tempfile.TemporaryFile() as jobs, tempfile.TemporaryFile() as errors:
            jobs.write(header.encode())
            for seq in range(start, last):
                jobs.write(f'{seq} {signed(first+seq)} {config} 1\n'.encode())
            jobs.seek(0)
            with subprocess.Popen(args, stdin=jobs, stdout=subprocess.PIPE, stderr=errors) as proc:
                def read():
                    raw = proc.stdout.readline()
                    if not raw:
                        errors.seek(0)
                        raise ValueError('归约探针提前退出：' + errors.read().decode(errors='replace')[-1200:])
                    return json.loads(raw)
                try:
                    offset = start
                    while offset < last:
                        size = min(step, last-offset)
                        if native:
                            packet = read()
                            if packet.get('reference'):
                                # 遇到无法精确表示的大整数时，仅重放尚未交付的后缀，不混入近似名次。
                                native = False
                                break
                            part = expand(plan, first, packet)
                        else:
                            part = batch(plan, first, offset, (read() for _ in range(size)), left)
                        if left is not None:
                            left -= part['result']['views'][plan.stop_index]['hitMaps']
                        n = part['n']
                        if (part['offset'] != offset or not 0 < n <= size or (n != size and left != 0)
                                or (left is not None and left < 0)):
                            raise ValueError('归约探针的输出区间不符')
                        offset += n
                        if offset == last and left != 0:
                            stats = read()
                            if (stats.get('inputs') != last-start or proc.wait(timeout=10)
                                    or stats['failures'] != 0):
                                raise ValueError('归约探针结束标记不匹配')
                        yield part
                        if left == 0:
                            return
                    start = offset
                finally:
                    if proc.poll() is None:
                        proc.kill()


def matrix_number(x):
    if x is None:
        return math.nan
    if type(x) not in (int, float, bool) or not -2**53 < x < 2**53:
        raise ValueError('矩阵需要有限且绝对值小于 2^53 的数值，不能舍入后比较')
    return x


def store_matrix(db, plan, offset, n, part):
    rows, refs = part.get('matrix'), part.get('matrixRefs')
    if (not isinstance(rows, list) or not isinstance(refs, dict)
            or len(rows) != part['result']['selected']):
        raise ValueError('缺少完整的指标矩阵批次')
    used, seen = set(), set()
    buf = array('d')
    for line in rows:
        if not isinstance(line, list) or len(line) != 4 + len(plan.names):
            raise ValueError('矩阵行列数不符')
        seq, tile, wid, width, *values = line
        ref = refs.get(str(seq))
        if (not all(type(i) is int for i in line[:4]) or not offset <= seq < offset+n
                or not -1 <= tile <= 65535 or not 0 <= wid <= 45 or not 0 < width <= 1024
                or not isinstance(ref, dict) or ref.get('width') != width or (seq,tile,wid) in seen
                or not isinstance(ref.get('rng'), list) or len(ref['rng']) not in (2, 4)
                or (plan.opening and 'startRef' not in ref)):
            raise ValueError('矩阵对象序号、格号或重建信息不符')
        used.add(str(seq))
        seen.add((seq, tile, wid))
        buf.extend(line[:4])
        buf.extend(map(matrix_number, values))
    if used != refs.keys():
        raise ValueError('矩阵存在多余引用')
    if sys.byteorder != 'little':
        buf.byteswap()
    db.execute('INSERT INTO metric_blocks VALUES(?,?,?,?,?)',
               (offset, n, len(rows), zlib.compress(buf, 1), encode(refs)))


def commit(db, plan, first, offset, size, part, checksum=None, seconds=0):
    """确认过的块不可再计入；不在 Python 进程里保留领先于 SQLite 的聚合状态。"""
    with db:
        db.execute('BEGIN IMMEDIATE')
        done = checkpoint(db)
        text, end, start, old, stopped, body = db.execute(
            'SELECT text,end_seq,last_start,checksum,stopped,body FROM reduction').fetchone()
        if end != done or text != plan.text:
            raise ValueError('统计方案与已保存断点不一致')
        if checksum and offset == start and checksum == old:
            return done, bool(stopped)
        n, failed, result = part['n'], part['failed'], part['result']
        if (stopped or part['format'] != FORMAT or part['program'] != signature(plan.text) or
                part['offset'] != offset or offset != done or type(n) is not int or not 0 < n <= size or
                type(failed) is not int or not 0 <= failed <= n or result['valid'] != n - failed or
                result['covered'] != result['valid'] or result['names'] != plan.names or
                set(result['tests']) != set(plan.tests) or set(result['sums']) != set(plan.totals) or
                not 0 <= result['sumCount'] <= result['selected'] <= result['objects']):
            raise ValueError('统计批次、有效地图数或程序版本不符')
        agg = collector(plan)
        previous = decode(body)
        agg.merge(previous, snapshot=True)
        agg.merge(result)
        refs = part.get('matchRefs', {})
        used = set()
        for i, view in enumerate(result['views']):
            matches = view['kind'] == '命中'
            for row in view.get('rows', []):
                seq = row['seq']
                ref = refs[str(seq)] if matches else row['ref']
                if (type(seq) is not int or not offset <= seq < offset + n or
                        row['seed'] != signed(first + seq) or row['width'] != ref['width']):
                    raise ValueError('统计候选越过提交区间')
                if matches:
                    used.add(str(seq))
            if matches:
                rows = view['rows']
                if len(rows) != view['count'] or len({r['seq'] for r in rows}) != view['hitMaps']:
                    raise ValueError('命中对象或命中地图计数不符')
                base = previous['views'][i]['count']
                db.executemany('INSERT INTO matches VALUES(?,?,?,?)',
                               ((i, base + j, r['seq'], encode(r)) for j, r in enumerate(rows)))
        if used != refs.keys():
            raise ValueError('命中地图与重建信息不一致')
        if refs:
            db.executemany('INSERT INTO match_maps VALUES(?,?)', ((int(k), encode(v)) for k, v in refs.items()))
        reached, left = False, None
        if plan.stop_index is not None:
            hits = agg.matched[plan.stop_index]
            reached = hits == plan.stop_after
            left = plan.stop_after - hits
            hits_in_block = result['views'][plan.stop_index]['rows']
            if hits > plan.stop_after or (reached and max(r['seq'] for r in hits_in_block) != offset + n - 1):
                raise ValueError('命中停止点不正确')
        if n != size and not reached:
            raise ValueError('非末尾统计批次不完整')
        if plan.matrix:
            store_matrix(db, plan, offset, n, part)
        done += n
        db.execute('UPDATE reduction SET end_seq=?,last_start=?,checksum=?,stopped=?,valid=?,remaining=?,body=?',
                   (done, offset, checksum, reached, agg.valid, left, encode(agg.report())))
        db.execute('UPDATE live SET indexed=?,seconds=seconds+?,error=\'\'', (done, seconds))
        db.execute('UPDATE checkpoint SET offset=?', (done,))
        return done, reached


def lookup(db, spec, seq, matrix=False):
    if matrix:
        found = db.execute('SELECT start,n,refs FROM metric_blocks WHERE start<=? ORDER BY start DESC LIMIT 1',
                           (seq,)).fetchone()
        if found and seq < found[0]+found[1]:
            ref = decode(found[2]).get(str(seq))
            if ref is not None:
                return signed(spec['first'] + seq), None, compact(ref)
        return None
    # 摘要类任务没有原始地图；只允许预览真正留在当前结果中的候选。
    match = db.execute('SELECT ref FROM match_maps WHERE seq=?', (seq,)).fetchone()
    if match:
        return signed(spec['first'] + seq), None, compact(decode(match[0]))
    report = decode(db.execute('SELECT body FROM reduction').fetchone()[0])
    for view in report['views']:
        for row in view.get('rows', []):
            if row['seq'] == seq:
                return row['seed'], None, compact(row['ref'])


def fetch(db, index=-1, page=0):
    text, end, stopped, body = db.execute('SELECT text,end_seq,stopped,body FROM reduction').fetchone()
    result = decode(body)
    if not -1 <= index < len(result['views']) or not 0 <= page < 2**40:
        raise ValueError('结果页码或序号不正确')
    for i, view in enumerate(result['views']):
        if view['kind'] == '命中':
            view['page'] = page if index == i else 0
            records = db.execute('SELECT body FROM matches WHERE view=? AND ordinal>=? ORDER BY ordinal LIMIT ?',
                                 (i, view['page'] * PAGE, PAGE))
            view['rows'] = [decode(row[0]) for row in records]
        for row in view.get('rows', []):
            row.pop('ref', None)
    return dict(versions=[1], version=1, text=text, mode='future', stop=0, replayed=0, replay=False,
                total=end, processed=end, running=False, error='', result=result, reduced=True, stopped=bool(stopped))
