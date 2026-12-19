"""开发看板端到端校验：真实探针 + 临时任务库 + 本机随机端口。"""
from collections import Counter
from contextlib import closing, contextmanager
from http.client import HTTPConnection
import json
from pathlib import Path
import sqlite3
import sys
from tempfile import TemporaryDirectory
import threading
import time
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from discovery_archive import export
from discovery_report import analyze
from discovery_web import BATCH, BOARDS, DEFAULT, TOP, Dashboard, empty_index, read_only, server, signed


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


@contextmanager
def serving(app):
    with server(app, 0) as http:
        loop = threading.Thread(target=http.serve_forever, kwargs={'poll_interval': .03})
        loop.start()

        def request(path='state', body=None, expected=200, **headers):
            conn = HTTPConnection('127.0.0.1', http.server_port, timeout=10)
            try:
                headers.setdefault('Content-Type', 'application/json')
                conn.request('GET' if body is None else 'POST', '/api/' + path,
                             None if body is None else json.dumps(body), headers)
                response = conn.getresponse()
                data = json.loads(response.read())
                check(response.status == expected, f'{path} 返回 {response.status}：{data.get("error")}')
                return data
            finally:
                conn.close()

        try:
            yield request
        finally:
            http.shutdown()
            loop.join()
            app.pause.set()
            if app.worker:
                app.worker.join(15)
                check(not app.worker.is_alive(), '后台线程未退出')


def wait(request, ready):
    until = time.monotonic() + 20
    while time.monotonic() < until:
        state = request()
        check(not state['error'], state['error'])
        stats = state['stats']
        check(state['done'] == stats['valid'] + stats['failed'] + stats['duplicates'], '断点与直方图不同步')
        if ready(state):
            return state
        time.sleep(.02)
    raise RuntimeError('超时，最后状态为 ' + state['status'])


def compare(request, path, key):
    with read_only(path) as db:
        report = analyze(db, TOP)
        group, = report['groups'].values()
        result = request('analysis?id=' + key)
        while not result['ready']:
            before = result['processed']
            result = request('analysis?id=' + key)
            check(result['ready'] or result['processed'] > before, '增量分析停在同一断点')
        check(result['data']['singles']['valid'] == group['stats']['valid'], '缺失孤品数据或有效分母不符')
        check(result['data'] == group['analysis'], '稀有度、前沿或自动发现和离线报告不一致')
        check(result == request('analysis?id=' + key), '重复读取同一断点改变了分析结果')
        for board, ref in enumerate(group['boards']):
            state = request(f'state?id={key}&board={board}')
            check(group['stats'] == state['stats'], '同址联合分布或全量统计不一致')
            rows = [{k: v for k, v in row.items() if k not in ('width', 'detail')} for row in state['top']]
            check(rows == ref['top'], f'{BOARDS[board]} 增量榜与离线结果不一致')
        for name, b in request('config')['wonderBoards'].items():
            scoped = request(f'state?id={key}&board={b}&wonder=-1')
            if not scoped['wonder']:
                continue
            ref = group['byWonder'][str(scoped['wonder'])][name]
            check(scoped['stats']['maps'][b] == ref['maps'] and scoped['stats']['candidates'][b] == ref['candidates']
                  and [row['seq'] for row in scoped['top']] == [row['seq'] for row in ref['top']],
                  '分奇观索引与离线报告不一致')
        seeds = [s for s, in db.execute('SELECT seed FROM maps ORDER BY seq')]
        check(seeds == [signed(state['spec']['first'] + i) for i in range(state['done'])], '断点前后种子不连续')


def check_minimap(request, key):
    # 固定已完成的条目，重建不能依赖当前表单、排名或实时扫描进度。
    route = f'minimap?id={key}&seq='
    request('minimap?id=../x&seq=0', expected=400)
    for seq in ('-1', '67', 'x', '9223372036854775808'):
        request(route + seq, expected=400)
    data = request(route + '0')
    tiles = data['tiles']
    check(data['seed'] == 923783730 and len(tiles) == data['width'] * data['height'] == 6996,
          '地块图未使用原任务的地图种子和尺寸')
    check(data['wonders']['15'] == '百内国家公园' and any(t[5] == 15 for t in tiles), '奇观地块或名录不符')
    # 保留种子、尺寸和随机数状态，模拟跨版本重建时奇观写回发生变化。
    changed = dict(data, tiles=[t[:5] + [0] + t[6:] for t in tiles])
    with patch('discovery_web.subprocess.run') as rebuild:
        rebuild.return_value.stdout = json.dumps(changed)
        request(route + '0', expected=400)
    check(all(len(t[10]) == 6 and (t[6] < 0 or str(t[6]) in data['resources']) for t in tiles),
          '地块产出或资源名录缺失')
    check(any(len(t) == 12 and t[10] != t[11] for t in tiles), '未区分战略资源揭示前后的产出')
    best = request(f'state?id={key}&board=8')['top'][0]
    tile = request(route + str(best['seq']))['tiles'][best['position'][0]]
    singles = request(f'analysis?id={key}')['data']['singles']
    check(singles['withAny'] and singles['boards']['direct']['top'], '固定样本中没有可直坐的孤品')
    for board in ('local', 'world', 'direct'):
        row = singles['boards'][board]['top'][0]
        preview = request(route + str(row['seq']))
        layer = preview['tiles']
        counts = Counter(t[6] for t in layer)
        origins = sorted([t[6], i, int(bool(t[8] & 16))] for i,t in enumerate(layer)
                         if t[6] >= 0 and preview['resources'][str(t[6])][1] == 'L' and counts[t[6]] == 1
                         and t[0] >= 2 and t[1] != 2 and t[2] not in (1,3) and not t[5])
        check(preview['singles'] == origins and all([r,i,a] in origins for r,i,_,a in row['goods']),
              '孤品代表样例和小地图全量资源不一致')
        if board == 'direct':
            check(row['goods'][0][1:] == [row['position'][0],0,1] and
                  sum(sum(layer[i][-1][:2]) for i in row['position'][1:]) == row['value'],
                  '压城坐标或可见粮锤与小地图不符')
    check(tile[-1] == best['detail'] and sum(tile[-1]) == best['value'], '地块可见产出与榜单不符')


def check_archive(build, folder, task, archives):
    # 从临时任务复制一份旧结构，不使用玩家历史文件，也不覆盖原任务。
    dbfile = folder/'legacy.db'
    with read_only(task) as src, closing(sqlite3.connect(dbfile)) as db, db:
        src.backup(db)
        stats = json.loads(db.execute('SELECT data FROM distributions').fetchone()[0])
        for k in ('maps', 'candidates', 'missing'):
            stats[k] = stats[k][:15]
        db.execute('UPDATE distributions SET data=?', (json.dumps(stats),))
        for seq, raw in db.execute('SELECT seq,raw FROM maps').fetchall():
            obj = json.loads(raw)
            obj.pop('singles', None)
            obj['wonders'] = [w[:2] for w in obj['wonders']]
            for k in ('best', 'near', 'hist'):
                obj[k] = obj[k][:15]
            db.execute('UPDATE maps SET raw=? WHERE seq=?', (json.dumps(obj), seq))
    with read_only(dbfile) as db:
        snapshot = export(db)
        check(not db.total_changes, '导出修改了原库')
    archives.mkdir()
    (archives/'legacy.json').write_text(json.dumps(snapshot), encoding='utf-8')
    app = Dashboard(build, folder, archives=archives)
    with serving(app) as request:
        key = 'archive-legacy'
        state = request(f'state?id={key}&board=15&wonder=15')
        check(state['archive'] and state['board']==9 and not state['wonder'] and state['status']=='history',
              '归档冒充新版受益格榜或可写任务')
        results = request('analysis?id=' + key)['data']
        check(results.get('singles') is None, '旧归档不能冒充已统计孤品')
        check(results == snapshot['analysis'] and not results['wonders'], '归档与原始快照不一致')
        sample = results['sites'][0]['examples'][0]
        route = f"minimap?id={key}&seq={sample['seq']}"
        check(request(route)['seed'] == sample['seed'], '归档前沿未按原序号重建小地图')
        preview = app.archives[key]['previews'][str(sample['seq'])]
        preview['wonderOrigins'] = [[99, 0]]
        request(route, expected=400)
        del preview['wonderOrigins']
        check(request(route)['seed'] == sample['seed'], '旧归档缺少奇观坐标时应保留原校验')
        preview['rng'] = []
        request(route, expected=400)
        del app.archives[key]['previews'][str(sample['seq'])]
        request(route, expected=400)
        request('resume', {'id':key}, 400)
        request('pause', {'id':key}, 400)
    with closing(sqlite3.connect(dbfile)) as db, db:
        stats['maps'][9][0] += 1
        db.execute('UPDATE distributions SET data=?', (json.dumps(stats),))
        try:
            export(db)
        except ValueError:
            pass
        else:
            raise RuntimeError('直方图损坏却仍能导出归档')


def main(build, folder):
    archives = folder/'archives'
    app = Dashboard(build, folder, archives=archives)
    with serving(app) as request:
        check(request()['status'] == 'idle', '空库不应自动跑图')
        config = request('config')
        boards = config['wonderBoards']
        check(config['singletons'], '探针未声明支持孤品统计')
        check(len(config['boards']) == 18 and boards == {'wood': 0, 'total': 15, 'food': 16, 'three': 17},
              '缺少奇观产出榜或编号不符')
        request('state?board=-1', expected=400)
        request('state?board=1&wonder=15', expected=400)
        request('state?id=../x', expected=400)
        request('analysis?id=../x', expected=400)
        request('analysis', expected=400)
        request('start', DEFAULT, 403, Origin='http://example.invalid')
        request('start', DEFAULT, 403, Host='example.invalid')
        for invalid in (dict(threads=0), dict(ley=True), dict(first=2**31), dict(count=-1), dict(size=6), dict(script=-1), dict(script=17)):
            request('start', {**DEFAULT, **invalid}, 400)
        with patch('discovery_web.RESERVE', 2**63):
            request('start', DEFAULT, 400)
        fixed = dict(DEFAULT, first=923783730, temperature=1, sea=3, resources=2, start=1, count=67, threads=2)
        old = request('start', fixed)['id']
        result = wait(request, lambda s: not s['active'])
        check(result['status'] == 'complete' and result['done'] == 67, '非整批任务未完成')
        best = result['top'][0]
        check(best['seed'] == 923783730 and best['value'] == 8 and best['detail']['wonder'] == 15, '百内八林丘案例不符')
        rim = best['detail']['tiles']
        check(len(rim) == 8 and len({t['index'] for t in rim}) == 8 and
              all(t['visible'] == [4,3,0,0,0,0] and t['bonus'] == [2,1,0,0,0,0] for t in rim),
              '林丘榜应提供全部受益格的实际产出和奇观净增量')
        route = f'examples?id={old}&wonder=15&board=17&feature=wood&cutoff=8&threshold=21'
        matches = request(route)
        check(matches['rows'][0]['seed'] == 923783730 and matches['rows'][0]['value'] == 21,
              '同座奇观的命中样本应使用真实林丘和三格粮锤')
        check(not request(route.replace('cutoff=8', 'cutoff=9'))['rows'], '未同时命中两项的地图混入样本')
        route = f'examples?id={old}&wonder=0&board=9&feature=15&cutoff=1&threshold=1'
        examples = request(route)
        check(examples['rows'][0]['seed'] == 923783730 and examples['rows'][0]['wonder'] == 0,
              '同图关联应定位城址，不是奇观')
        if examples['next'] is not None:
            later = request(route + '&offset=' + str(examples['next']))
            check(all(r['seq'] >= examples['next'] for r in later['rows']), '样本分页有重复')
        request(route + '&offset=-1', expected=400)
        request(route.replace('board=9', 'board=2'), expected=400)
        auto = request('state?board=0&wonder=-1')
        check(auto['wonder'] == 15 and '29' not in auto['wonderChoices'] and
              auto['top'][0]['detail']['wood'] == 8, '默认分榜或无加成奇观过滤错误')
        for w, n in auto['wonderChoices'].items():
            scoped = request(f'state?board=0&wonder={w}')
            check(sum(scoped['stats']['maps'][0]) == n == sum(scoped['stats']['candidates'][0]) and
                  n + scoped['stats']['missing'][0] == 67 and len(scoped['top']) == min(n, TOP),
                  '分奇观漏掉非全图冠军或分母不符')
            for row in scoped['top']:
                check(row['detail']['wonder'] == int(w) and row['value'] == sum(
                    t['hill'] and t['feature'] in (5,6) for t in row['detail']['tiles']), '林丘串榜或去重错误')
        for name in ('total', 'food', 'three'):
            state = request(f"state?id={old}&board={boards[name]}")
            check(state['top'], '奇观产出榜缺少样本')
            for row in state['top']:
                detail = row['detail']
                first, wonder, second, third = row['position']
                selected = [first, second, third] if name == 'three' else [first]
                tiles = {t['index']: t for t in detail['tiles']}
                check(detail['wonder'] == wonder and all(sum(t['bonus']) > 0 for t in tiles.values()),
                      '入榜奇观或所附受益格不符')
                check(sum(sum(tiles[i]['visible'][:6 if name == 'total' else 2]) for i in selected) == row['value'],
                      '代表格实际产出与统计值不一致')
        with patch('discovery_web.ANALYSIS_BATCH', 16):
            part = request('analysis?id=' + old)
            check(part == dict(ready=False, processed=16, total=67), '未按批次返回索引重建进度')
            compare(request, app.path(old), old)
        check_minimap(request, old)
        front = request('analysis?id=' + old)['data']['wonders']['15'][0]
        row = front['examples'][0]
        preview = request(f"minimap?id={old}&seq={row['seq']}")
        indices = {t['index'] for t in preview['benefits']['15']}
        check(preview['seed'] == row['seed'] and set(row['position'][::2]+row['position'][3:]) <= indices,
              '奇观前沿样例没有定位到原奇观的三个受益格')
        request('resume', {'id':old}, 400)
        key = request('start', dict(DEFAULT, script=1, size=1, first=2**31-1, threads=1))['id']
        request('start', DEFAULT, 400)
        request('pause', {'id': old}, 400)
        wait(request, lambda s: s['done'] >= BATCH)
        check(request('state?id=' + old)['done'] == 67, '切换任务污染了历史记录')
        request('pause', {'id': key})
        state = wait(request, lambda s: not s['active'])
        check(request(f'minimap?id={key}&seq=1')['seed'] == -2**31, '盘古跨界地块图种子错误')
        check(request(f'minimap?id={old}&seq=0')['seed'] == 923783730, '切换任务后预览发生串图')
        done = state['done']
        check(state['status'] == 'paused' and done % BATCH == 0 and state['next'] == signed(2**31-1 + done),
              '暂停或有符号回绕错误')

    # 模拟地图事务已完成、增量榜缓存还没有写回时进程中断。
    db = sqlite3.connect(app.path(key))
    with db:
        db.execute('UPDATE live SET indexed=0,heaps=?', (json.dumps(empty_index()),))
    db.close()
    restarted = Dashboard(build, folder, archives=archives)
    with serving(restarted) as request:
        state = request()
        check(state['status'] == 'paused' and state['done'] == done and len(state['tasks']) == 2, '重启丢失断点')
        compare(request, app.path(key), key)
        request('resume', {'id':key})
        wait(request, lambda s: s['done'] > done)
        request('pause', {'id':key})
        wait(request, lambda s: not s['active'])
        compare(request, app.path(key), key)
        with patch.object(restarted, 'digest', return_value='不同版本'):
            request('resume', {'id': key}, 400)
        check(request('config')['scripts'] == ['千湖', '盘古大陆', '高地', '湿地', '七大汪洋', '大陆', '大陆和岛屿',
                                             '小型大陆', '分形体', '原始', '内海', '岛屿板块', '分裂碎片',
                                             '特拉', '倾斜轴线', '随机', '群岛'], '探针地图名录或顺序错误')
        with patch.object(restarted, 'scripts', ['千湖', '盘古大陆']):
            request('start', dict(DEFAULT, script=2, count=1), 400)
        # 断点来自原生参考，防止统计与重建同时误走盘古而彼此“验证通过”。
        high = dict(DEFAULT, script=2, size=1, first=12345, temperature=2, world_age=2, rainfall=2,
                    resources=2, start=2, count=3, threads=1)
        wet = dict(DEFAULT, script=3, size=0, first=-1143593355, count=3, threads=1)
        for spec, rng in [(high, 1058506215), (wet, 2612818277), (dict(wet, script=10), 974568075),
                          (dict(wet, script=14), 3272950868), (dict(wet, script=16), 3548163422)]:
            task = request('start', spec)['id']
            result = wait(request, lambda s: not s['active'])
            check(result['id'] == task and result['spec'] == spec and result['stats']['valid'] == 3,
                  '扩展地图未完整统计')
            preview = request(f'minimap?id={task}&seq=0')
            check(preview.get('wrapX', True) == (spec['script'] not in (10, 14)), '小地图环绕与脚本不符')
            check(preview['rng'][2] == rng, '扩展地图天然资源状态与原生参考不一致')
            compare(request, restarted.path(task), task)
    check_archive(build, folder, app.path(old), archives)
    print('本机接口、任务隔离、十八榜、分析快照、小地图、归档和断点续跑校验通过')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='discovery-web-') as out:
        main(Path(sys.argv[1]).resolve().parent, Path(out))
