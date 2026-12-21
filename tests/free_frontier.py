"""自由前沿：独立穷举、真实采集与只读 HTTP。只用临时库，不连接用户的任务。"""
from array import array
from collections import defaultdict
from contextlib import closing
from pathlib import Path
from tempfile import TemporaryDirectory
from random import Random
import math
import sqlite3
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from dashboard_http import serving
from discovery_frontier import header, run
from discovery_metrics import EXAMPLES
from discovery_web import Dashboard, read_only
from discovery_store import signed
from program_statistics import RANKS, SPEC, STOP
from native_statistics import compare
import discovery_results as reduced


def exhaustive(binary):
    # 逐对比较，不复用流式更新算法。打乱行序并制造同值，代表必须取最早序号而非最先到达者。
    rng = Random(309)
    names = list('甲乙丙丁戊己庚辛壬')
    raw = [[i, i%4, 0, 44, *(rng.randrange(-4, 5)/2 for _ in names)] for i in range(170)]
    raw += [[i+200, 9, *row[2:]] for i,row in enumerate(raw[:30])]
    rng.shuffle(raw)
    raw[0][5] = raw[1][12] = raw[2][11] = math.nan
    for dims in range(2, 9):
        axes = [[k, 1 if i%2 else -1] for i,k in enumerate(names[:dims])]
        definition = header(names, axes, [['壬',-1.5,1],['甲',None,1]])
        groups = defaultdict(list)
        missing = 0
        for row in raw:
            if not all(map(math.isfinite, row[4:4+dims]+[row[-1]])):
                missing += 1
            elif -1.5 <= row[-1] <= 1 and row[4] <= 1:
                groups[tuple(row[4+i]*d for i,(_,d) in enumerate(axes))].append(row)
        front = [p for p in groups if not any(q != p and all(y>=x for x,y in zip(p,q)) for q in groups)]
        expect = [[len(groups[p]), *(x if math.isfinite(x) else None for x in min(groups[p]))]
                  for p in sorted(front, reverse=True)]
        result = run(binary, definition, (array('d',row) for row in raw))
        assert result == dict(points=expect, missing=missing, total=len(raw), selected=sum(map(len,groups.values()))), dims
    try:
        run(binary,header(['甲','乙'],[['甲',1],['乙',1]],[]),
            [array('d',(x for i in range(12000) for x in [i,1,0,42,i,-i]))])
        raise AssertionError('不应静默截断超限结果')
    except ValueError as exc:
        assert '4096' in str(exc), exc


def verify(build, root):
    app = Dashboard(build,root)
    matrix = EXAMPLES['开局 · 自由帕累托矩阵']
    # 对照 R1 原生采集与 Python 回退。涵盖多对象、无对象、缺值、停止、派生列。
    for text in [matrix, matrix.replace('中心.可坐城','false'), STOP.replace('仅结果','指标矩阵'),
                 '存储 = 指标矩阵\n对象 = 地图摘要\n指标.数量 = 奇观数\n派生.缺失 = 数量 / 0',
                 '存储 = 指标矩阵\n对象 = 奇观受益区\n指标.甲 = 受益格.计数(格.林丘)\n指标.乙 = 受益格.求和(格.粮锤)']:
        plan = app.metrics.parse(text)
        args = app.probe, plan, SPEC, 0, 17, 8, plan.stop_after
        compare(list(reduced.blocks(*args)),list(reduced.blocks(*args,native=False)))
    with serving(app) as req:
        assert req('config')['freeFrontier']
        def scan(text):
            key = req('metrics/start',dict(text=text,spec=SPEC))['id']
            app.worker.join(15)
            assert not app.active and not app.errors, app.errors
            return key
        def analyze(key,axes,bounds=None,expected=200,version=1):
            return req('metrics/frontier',dict(id=key,version=version,axes=axes,bounds=bounds or []),expected)
        key = scan(matrix)
        assert req('state?id='+key)['storage']=='指标矩阵'
        assert not req('metrics?id='+key)['result']['views']
        axes = [['城市数',1],['附近文明',1],['受竞争',-1],['孤品',1],['自然奇观',1]]
        full = scan(matrix.replace('指标矩阵','完整明细')+'\n汇总 = 异大陆')
        stats = analyze(key,axes,[['淡水',1,None]])
        detail = analyze(full,axes,[['淡水',1,None]])
        assert stats['rows'] and stats['rows']==detail['rows'] and stats['total']==detail['total']
        assert stats['end']==SPEC['count'] and not stats['missing']
        for row in stats['rows'][:2]:
            assert row['seed']==signed(SPEC['first']+row['seq'])
            preview=req(f"minimap?id={key}&seq={row['seq']}&version=1")
            assert preview['seed']==row['seed'] and len(preview['opening']['cities'])==row['values']['城市数']
        bad = [axes[:1],axes+[axes[0]],[[1,1],axes[0]],[['无此列',1],axes[0]], [[axes[0][0],True],axes[1]]]
        for invalid in bad:
            analyze(key, invalid, expected=400)
        analyze(key,axes,[['淡水',2,1]],400)
        analyze(key,axes,version=2,expected=400)
        assert not analyze(key,axes,[['淡水',1000000,None]])['rows']
        old = scan(matrix.replace('指标矩阵','仅结果')+'\n汇总 = 城市数')
        analyze(old,axes,expected=400)
        boards = scan(RANKS+'\n存储 = 指标矩阵\n筛选 = 林丘 >= 1')
        report = req('metrics?id='+boards)['result']
        for v in report['views']:
            if v['kind']=='前沿':
                f=analyze(boards,v['axes'])
                assert f['total']==report['selected'] and f['total']>SPEC['count']
                assert f['rows']==v['rows']
        only = scan('对象 = 地图摘要\n存储 = 指标矩阵\n指标.甲 = 奇观数\n指标.乙 = 1 / 0\n指标.丙 = 100')
        assert analyze(only,[['甲',1],['乙',1]])['missing']==SPEC['count']
        assert analyze(only,[['甲',1],['丙',1]])['selected']==SPEC['count']
        stopped = scan(STOP.replace('仅结果','指标矩阵'))
        assert analyze(stopped,[['林丘',1],['奢侈',-1]])['end']==13
    # 重启不依赖内存中的任务描述。数据截断必须拒绝展示，不允许用剩余的矩阵冒充全量。
    app = Dashboard(build,root)
    with serving(app) as req:
        assert analyze(key,axes,[['淡水',1,None]])['rows']==stats['rows']
        with closing(sqlite3.connect(app.path(boards))) as db, db:
            db.execute('DELETE FROM metric_blocks WHERE start=8')
        analyze(boards,[['林丘',1],['淡水',-1]],expected=400)
    with read_only(app.path(key)) as db:
        assert db.execute('SELECT sum(n),sum(objects) FROM metric_blocks').fetchone()==(SPEC['count'],stats['total'])


if __name__=='__main__':
    probe=Path(sys.argv[1]).resolve()
    exhaustive(probe.with_name('discovery_frontier'+probe.suffix))
    with TemporaryDirectory(prefix='seedlab-frontier-') as tmp:
        verify(probe.parent,Path(tmp))
    print('多维前沿穷举、矩阵与明细、原生与参考、重建和断点验证通过')
