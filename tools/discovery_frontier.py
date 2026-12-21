"""只读重排：固定方案版本与查询起点的已提交序号，不更改扫描、补算或原来的榜单。"""
from array import array
from contextlib import closing
from copy import copy
import json
import sqlite3
import subprocess
import sys
import time
import zlib

from discovery_results import matrix_number
from discovery_store import checkpoint, signature, signed
from discovery_workbench import View


def header(names, axes, bounds):
    if not isinstance(axes, list) or not 2 <= len(axes) <= 8:
        raise ValueError('自由前沿需要 2–8 个指标')
    if not isinstance(bounds, list) or len(bounds) > len(names):
        raise ValueError('范围条件数量不正确')
    head = ['F1', len(names), len(axes), len(bounds)]
    used = set()
    for axis in axes:
        if (not isinstance(axis, list) or len(axis) != 2 or axis[0] not in names or axis[0] in used
                or type(axis[1]) is not int or axis[1] not in (-1, 1)):
            raise ValueError('指标不存在、重复或缺少升降方向')
        used.add(axis[0])
        head.append((names.index(axis[0])+1)*axis[1])
    used.clear()
    for rule in bounds:
        if (not isinstance(rule, list) or len(rule) != 3 or rule[0] not in names or rule[0] in used
                or all(x is None for x in rule[1:]) or any(x is not None and
                (type(x) not in (int, float) or not -2**53 < x < 2**53) for x in rule[1:])):
            raise ValueError('范围条件需为有效的指标和有限数值')
        key, low, high = rule
        if low is not None and high is not None and low > high:
            raise ValueError(key+' 的下限不能大于上限')
        used.add(key)
        head.extend((names.index(key), -2**53 if low is None else low, 2**53 if high is None else high))
    return (' '.join(map(str, head))+'\n').encode()


def matrix_blocks(db, end, cols):
    # 按主键分段，避免用整个分析过程的长读事务拖住正在扫描的 WAL。
    seq = 0
    while seq < end:
        rows = db.execute('SELECT start,n,objects,body FROM metric_blocks WHERE start>=? AND start<? '
                          'ORDER BY start LIMIT 16', (seq, end)).fetchall()
        if not rows:
            raise ValueError('矩阵末块缺失，不能当作完整样本')
        for start, n, count, body in rows:
            if start != seq or n <= 0 or start+n > end:
                raise ValueError('矩阵断点不连续')
            raw = zlib.decompress(body)
            if len(raw) != (4+cols)*8*count:
                raise ValueError('矩阵块长度不符')
            seq += n
            if sys.byteorder != 'little':
                raw = array('d', raw)
                raw.byteswap()
            yield raw


def details(bench, key, plan, end, info):
    # 沿用明细模式的版本投影、补算列和缺失语义。不触发补算，也不更新原有视图缓存。
    plan = copy(plan)
    plan.views, plan.tests, plan.totals, plan.scalars = [], {}, {}, {}
    with closing(sqlite3.connect(bench.path(key).as_uri()+'?mode=ro', uri=True)) as db:
        schemas = [json.loads(r[0]) for r in db.execute('SELECT DISTINCT schema FROM plans WHERE schema IS NOT NULL')]
    view = View(bench, key, plan, {signature(s):s for s in schemas}, 'future', set(), 0)
    buf = array('d')
    def emit(seq, tile, wid, width, row, ref):
        buf.extend((seq, tile, wid, width))
        buf.extend(map(matrix_number, row.values()))
    step = 8 if plan.kind == '全部可坐城格' else 512
    with closing(sqlite3.connect(bench.app.path(key).as_uri()+'?mode=ro', uri=True)) as db:
        for start in range(0, end, step):
            rows = [(seq, seed, json.loads(raw)) for seq, seed, raw in
                    bench.app.records(db, key, start, min(start+step, end), step)]
            view.supplement(rows)
            for seq, seed, obj in rows:
                view.collector.add(seq, seed, obj, emit)
            yield buf
            buf = array('d')
    info.update(valid=view.collector.valid, covered=view.collector.covered)


def run(binary, definition, blocks):
    # 单向流，内存只与块大小和前沿长度有关。查询器不会读配置、种子或文件路径。
    if not binary.is_file():
        raise ValueError('请构建本机 discovery_frontier 查询器')
    with subprocess.Popen([binary], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc:
        try:
            try:
                proc.stdin.write(definition)
                for block in blocks:
                    proc.stdin.write(block)
            except BrokenPipeError:
                # 超出前沿上限时子进程可以提前结束，统一读取退出码。
                pass
            output, _ = proc.communicate(timeout=15)
        except BaseException:
            proc.kill()
            raise
        if proc.returncode == 2:
            raise ValueError('中间前沿超过 4096 点，请减少维度或收紧范围，未截断返回')
        if proc.returncode:
            raise ValueError('查询器无法读取该矩阵')
        return json.loads(output)


def query(bench, data):
    if not isinstance(data, dict):
        raise ValueError('请提交自由前沿参数')
    key, rev = data.get('id'), data.get('version')
    axes, bounds = data.get('axes'), data.get('bounds', [])
    if not isinstance(key, str) or key not in bench.app.tasks or type(rev) is not int or not 1 <= rev < 2**63:
        raise ValueError('请选择已保存的任务与方案版本')
    storage = bench.programs.get(key)
    if storage not in ('指标矩阵','完整明细'):
        raise ValueError('没有逐对象数据，仅结果任务只可在已保留的候选中试算')
    if not bench.frontier_slot.acquire(blocking=False):
        raise ValueError('另一个前沿正在计算，请稍后再试')
    try:
        start = time.monotonic()
        app = bench.app
        plan = bench.map_plan(key, rev)
        if not plan or plan.storage != storage:
            raise ValueError('方案版本与任务不匹配')
        definition = header(plan.names, axes, bounds)
        binary = app.probe.with_name('discovery_frontier' + app.probe.suffix)
        with closing(sqlite3.connect(app.path(key).as_uri()+'?mode=ro', uri=True)) as db:
            snapshot = dict(id=key, version=rev, storage=storage)
            if plan.matrix:
                end, valid, body = db.execute('SELECT end_seq,valid,body FROM reduction').fetchone()
                expected = json.loads(zlib.decompress(body))['selected']
                snapshot.update(valid=valid, covered=valid)
                source = matrix_blocks(db, end, len(plan.names))
            else:
                end = checkpoint(db)
                source = details(bench, key, plan, end, snapshot)
            with closing(source):
                result = run(binary, definition, source)
            if plan.matrix and result['total'] != expected:
                raise ValueError('矩阵行数与统计快照不匹配')
        rows = []
        first = app.tasks[key]['first']
        for ties, seq, tile, wid, width, *values in result.pop('points'):
            rows.append(dict(seq=int(seq), seed=signed(first+int(seq)), tile=int(tile), wonder=int(wid),
                             width=int(width), ties=ties, values=dict(zip(plan.names, values))))
        return dict(**snapshot, **result, end=end, axes=axes, bounds=bounds, rows=rows,
                    seconds=round(time.monotonic()-start, 3))
    except (zlib.error, subprocess.TimeoutExpired) as exc:
        raise ValueError('矩阵损坏或查询器没有正常结束') from exc
    finally:
        bench.frontier_slot.release()
