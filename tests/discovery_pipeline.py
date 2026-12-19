"""小而固定的回归集。独立目录，覆盖完整层组被断点拆开、重放及展示重排。"""
from contextlib import closing
from itertools import islice
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import discovery_store as legacy
from discovery_store import Job, checkpoint, commit, database, instances, run, signature
from discovery_profiles import SCRIPTS, jobs, matrix_size, plan, settings, total
from discovery_report import analyze, write_report
from check_discovery_analysis import check_analysis


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def sample(offset=0, end=26):
    # 第一组在层内暂停，第二组跨正负边界、重复和换脚本。
    if offset < 18:
        yield next(jobs(plan(), offset))
    for i, seed in enumerate((2**31-1, -2**31, 0, -1, 0, 50, 923783730, 392215087), 18):
        if offset <= i < end:
            cfg = ((1, 0, 3, 1, 3, 2, 3, 3, 1) if i < 23 else
                   (0, 5, 1, 1, 3, 3, 2, 1, 1) if i == 24 else (0, 5, 3, 1, 3, 2, 3, 3, 1))
            yield Job(i, seed, cfg)


def interrupted(probe, path):
    # 用单独进程留下一个未提交事务；不能在测试进程里模拟正常关闭。
    db = database(path, 'fixed')
    def stop(seq):
        if seq == 7:
            raise InterruptedError
    try:
        run(probe, sample, 2, 1, db, batch=7, progress=stop)
    except InterruptedError:
        db.execute('BEGIN IMMEDIATE')
        db.execute('DELETE FROM maps')
        db.execute('UPDATE checkpoint SET offset=999')
        os._exit(77)
    raise RuntimeError('未能注入中断')


def digest(db):
    return signature([db.execute('SELECT * FROM maps ORDER BY seq').fetchall(),
                      db.execute('SELECT * FROM distributions ORDER BY profile').fetchall()])


def audit_boards(db, key, result, k):
    # 固定样本用全排序分别重建每个条件下的入选集合，避免仅检查堆顶分数。
    rows = [(seq, json.loads(text)) for seq, text in db.execute(
        'SELECT seq,raw FROM maps WHERE profile=? AND included=1 ORDER BY seq', (key,))]
    # 不依赖全图冠军或 C++ 分榜，从逐格明细重建每座奇观的独立极值和排序。
    per_wonder = {}
    for seq, data in rows:
        for wid, origin, tiles, peaks in data['wonders']:
            if not tiles:
                check(not peaks, '无受益格的奇观进入了分榜')
                continue
            by_food = sorted((-(t[6][0]+t[6][1]), t[0]) for t in tiles)
            by_total = sorted((-sum(t[6]), t[0]) for t in tiles)
            wooded = sum(t[3] == 1 and t[4] in (5, 6) for t in tiles)
            expected = {'wood': [wooded, 1, origin, wid, -1, -1], 'three': None}
            for name, ordered in [('food', by_food), ('total', by_total)]:
                v, i = ordered[0]
                expected[name] = [-v, sum(a == v for a, _ in ordered), i, wid, -1, -1]
            if len(tiles) >= 3:
                a, b, c = by_food[:3]
                expected['three'] = [-a[0]-b[0]-c[0], 1, a[1], wid, b[1], c[1]]
            check(peaks == expected, '奇观局部极值、同分或三格组合有误')
            for name, peak in expected.items():
                if peak:
                    per_wonder.setdefault((str(wid), name), []).append((seq, peak[0]))
    for (wid, name), entries in per_wonder.items():
        scoped = result['byWonder'][wid][name]
        entries.sort(key=lambda a: -a[1])
        check([(s['seq'], s['value']) for s in scoped['top']] == entries[:k] and
              sum(scoped['maps']) == len(entries), '分奇观样本、排序或榜长有误')
    for b, board in enumerate(result['boards']):
        def rank(field, paine=False):
            items = [(data[field][b][0], seq) for seq, data in rows if data[field][b] is not None
                     and (not paine or any(w[0] == 15 for w in data['wonders']))]
            return sorted(items, key=lambda item: item[0], reverse=b != 1)

        def selected(items, limit, ties=False):
            if not items:
                return set()
            value = items[min(len(items), limit)-1][0]
            return {seq for i, (v, seq) in enumerate(items) if i < limit or (ties and v == value)}

        full = rank('best')
        check([(p['value'], p['seq']) for p in board['top']] == full[:k], '完整排序或同分对照失败')
        check(board['includingTies'] == len(selected(full, k, True)), '并列边界对照失败')
        for name, items, limit in [('paine', rank('best', True), k), ('near', rank('near'), k),
                                   ('smallerK', full, max(1, k//4))]:
            for ties, column in [(False, 'lost'), (True, 'lostIncludingTies')]:
                lost = selected(full, k, ties) - selected(items, limit, ties)
                check(board['loss'][name][column] == len(lost), f'{name} {column} 漏失数不一致')
    # 不复用后缀最大算法，直接穷举 l、f 两个下限是否在同一图上共同达标。
    for l, hist in enumerate(result['stats']['joint']):
        for f in range(len(hist)+1):
            expected = sum(any(p is not None and p[0] >= f for p in data['joint'][l:]) for _, data in rows)
            check(sum(hist[f:]) == expected, '同址联合分布不一致')


def main(probe):
    check_analysis()
    spec = plan()
    check(matrix_size(spec) == 148716 and total(spec) == 253164, '十七图清单规模错误')
    prior = dict(spec, scripts=spec['scripts'][:4], fixed=spec['fixed'][:24])
    check(matrix_size(prior) == 34992 and total(prior) == 59568 and
          next(jobs(prior, 34992)).key(0) == 'seeds/003132331', '四图清单断点不兼容')
    from discovery_analysis import nearby
    check(nearby([[12,43,1]], 0, 44, 'local') and not nearby([[12,43,1]], 0, 44, 'local', False),
          '开放边界不能隔着地图统计孤品')
    old = legacy.plan()
    check(total(old) == 29784 and next(instances(jobs(old, 17497))) == (17497, 'seeds/003132331', 1),
          '旧清单的连续样本被当成了新图矩阵')
    matrix = list(instances(islice(jobs(spec), matrix_size(spec)//18)))
    check(len(matrix) == matrix_size(spec) == len({item[1] for item in matrix}), '矩阵未完整覆盖')
    for offset in (0, 1, 7, 17, 18, 17495, 17496, 17497, 26244, 87479, 87480, 87481, len(matrix)-1):
        check(next(instances(jobs(spec, offset))) == matrix[offset], '配置后缀错误')
    for i, name in enumerate(SCRIPTS):
        sample_seq = len(matrix) + i*6*1024
        check(settings(matrix[i*8748][1])['script'] == name and
              settings(next(jobs(spec, sample_seq)).key(0))['script'] == name, '固定批与矩阵脚本不一致')
    edge = list(islice(instances(jobs(plan(2**31-1, 2), len(matrix))), 2))
    check([i[2] for i in edge]==[2**31-1, -2**31], '种子回绕错误')
    with tempfile.TemporaryDirectory(prefix='seedlab-check-') as name:
        root = Path(name)
        with closing(database(root/'one.db', 'fixed')) as db:
            status = run(probe, sample, 1, 3, db, batch=4)
            check(status['terrains']==9 and status['resources']==26 and not status['failures'], '阶段调用次数错误')
            expected = digest(db)
            all_rows = analyze(db, 20)
            check(all_rows['inputs']==26 and all_rows['duplicates']==1 and all_rows['valid']==25, '重复输入计数错误')
            for key, result in all_rows['groups'].items():
                audit_boards(db, key, result, 20)
            write_report(root, {'exit': 0, 'completed': 26, 'planned': 26, 'checks': {},
                                'discovery': all_rows}, [])
            check(json.loads((root/'summary.json').read_bytes())['discovery']==all_rows, '报告无法无损读取')
            check(digest(db)==expected, '报告改变原始结果')
        path = root/'resume.db'
        result = subprocess.run([sys.executable, '-B', __file__, probe, path], timeout=30)
        check(result.returncode==77, '异常退出注入失败')
        with closing(database(path, 'fixed')) as db:
            check(checkpoint(db)==7, '未提交的修改进入断点')
            run(probe, lambda: sample(7, 23), 3, 1, db, batch=5)
            check(checkpoint(db)==23, '暂停断点错误')
            run(probe, lambda: sample(23), 2, 2, db, batch=2)
            check(digest(db)==expected, '线程、块大小、异常恢复或追加导致结果改变')
            small = analyze(db, 1)
            for key, group in small['groups'].items():
                audit_boards(db, key, group, 1)
                check(group['analysis'] == all_rows['groups'][key]['analysis'], 'K 或断点影响了独立分析')
                for a, b in zip(group['boards'], all_rows['groups'][key]['boards'], strict=True):
                    check(a['top']==b['top'][:1], 'K 影响共同前缀')
            db.execute('PRAGMA query_only=ON')
            try:
                commit(db, [(26, 'seeds/000000000', 1, {'seq':26,'error':'模拟写入'}, '{}')])
            except sqlite3.OperationalError:
                check(checkpoint(db)==26 and digest(db)==expected, '提交失败时断点前移')
            else:
                raise RuntimeError('写入故障没有传递')
        try:
            database(path, 'incompatible')
        except ValueError:
            pass
        else:
            raise RuntimeError('版本不兼容却允许继续')
    print('完整清单、并行、真实进程中断、分层续跑、追加、排名和写入失败回归通过')


if __name__ == '__main__':
    if len(sys.argv) == 3:
        interrupted(Path(sys.argv[1]), Path(sys.argv[2]))
    else:
        main(Path(sys.argv[1]).resolve())
