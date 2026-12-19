"""自定义统计：检查同址、原生采集、版本切换、断点、历史补算和无生成器的换榜。"""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import json
import subprocess
import sys
import threading
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from dashboard_http import serving
from discovery_metrics import EXAMPLES, MAP_OPTIONS, Collector, Plan
from discovery_store import Job
from discovery_web import Dashboard, DEFAULT, read_only

# 此夹具还要跨对象读历史，显式声明附存，不依赖探针暗中计算旧版固定榜。
COAST = EXAMPLES['沿海城址 · 采集'] + '\n附存 = 地图摘要, 奇观受益区'
SUMMARY = EXAMPLES['孤品与奇观 · 按需采集']
PAINE = EXAMPLES['指定奇观 · 采集']
EXTRA = COAST + '\n指标.淡水 = 中心.二环.计数(格.淡水)\n概率.淡水组合 = 海奢 >= 1 && 淡水 >= 1'


def finish(request, key, version=0):
    until = time.monotonic() + 30
    while time.monotonic() < until:
        r = request(f'metrics?id={key}&version={version}')
        assert not r['error'], r['error']
        if not r['running'] and r['processed'] == r['total']:
            return r
        time.sleep(.03)
    raise AssertionError('自定义统计超时')


def same_site():
    text = '''对象 = 全部可坐城格
指标.甲 = 中心.X
指标.乙 = 中心.Y
派生.总数 = 甲 + 乙
排行榜 = 总数, 乙↓
汇总 = 总数
分组榜.按甲看乙 = 甲, 乙
前沿.双指标 = 甲, 乙
概率.联合 = 甲 >= 5 && 乙 >= 5'''
    for denom, expected in [('全部地图', [1, 3]), ('有对象地图', [1, 2]), ('全部对象', [2, 4])]:
        p = Plan(text + '\n分母 = ' + denom, {})
        agg = Collector(p, {p.key:p.schema})
        for i, group in enumerate([[[1,9,0], [2,0,9]], [[3,6,6], [4,6,6]], [], [[5,None,6]]]):
            agg.add(i, i+100, {'width':44, 'custom':[p.key, group]})
        result = agg.report()
        assert result['tests']['联合'] == expected, result
        rank, lower, summary, group, front = result['views']
        assert summary['summary'] == dict(count=4, low=9, high=12, mean=10.5)
        assert rank['rows'][0]['tile'] == 3 and len(rank['rows']) == 2
        assert lower['rows'][0]['tile'] == 1
        assert [r['group'] for r in group['rows']] == [9, 6, 0]
        assert [(r['tile'], r['ties']) for r in front['rows']] == [(1,1), (3,2), (2,1)]


def merged_columns():
    a = Plan('对象 = 全部可坐城格\n指标.甲 = 中心.X', {})
    b = Plan('对象 = 全部可坐城格\n指标.乙 = 中心.Y', {})
    c = Plan(a.text+'\n指标.乙 = 中心.Y\n概率.同址 = 甲 >= 5 && 乙 >= 5', {})
    collector = Collector(c, {p.key:p.schema for p in (a,b,c)})
    data = {'width':44, 'custom':[a.key, [[1,8],[2,1]]]}
    collector.combine(data, [b.key, [[1,0],[2,8]]])
    assert collector.includes(data)
    collector.add(0,100,data)
    assert collector.report()['tests']['同址'] == [0,1]
    old = Collector(Plan(SUMMARY, {}), {})
    old.add(0, 100, {'width':44, 'centers':100, 'pairs':[], 'wonders':[]})
    assert old.report()['covered'] == 0 and old.report()['tests']['至少三种孤品'] == [0,0]
    # 对象域一致，但两个格号没有一一对应，不能按行拼接。
    try:
        collector.combine({'custom':[a.key, [[1,8]]]}, [b.key, [[2,8]]])
    except ValueError:
        pass
    else:
        raise AssertionError('不同格号不应合并')


def rings(app):
    # 同一表达式加 0 后走通用路径，对照缓存；覆盖非环绕地图、极地、不同场址和地貌。
    expr = ['中心.三环.计数(!格.陆地 && !格.湖泊 && 格.有资源)', '中心.第2环.计数(格.林丘)',
            '中心.四环.计数(格.一环.存在(邻格.可坐城 && 邻格.淡水))', '中心.一环.计数(格.X > 中心.X)']
    p = app.metrics.parse('对象 = 全部可坐城格\n' + '\n'.join(f'指标.列{i} = {e}\n指标.参考{i} = {e} + 0'
                                                      for i,e in enumerate(expr)))
    jobs = b''.join(Job(i, 10+i, (i,0,2,1,3,1,3,3,1)).line() for i in range(len(app.scripts)))
    data = subprocess.check_output([app.probe, '4','4','4','--metrics'], input=p.header.encode()+jobs)
    for raw in data.splitlines()[:-1]:
        item = json.loads(raw)
        assert len(item['custom'][1]) == item['centers']
        assert all(row[1::2] == row[2::2] for row in item['custom'][1])


def test(build, folder):
    app = Dashboard(build, folder)
    rings(app)
    spec = dict(DEFAULT, size=0, script=11, first=-4, count=16, threads=2)
    with serving(app) as request:
        for text in EXAMPLES.values():
            request('metrics/check', dict(text=text))
        request('metrics/check', dict(text=COAST+'\n指标.靠河 = 中心.沿河\n指标.加权 = 中心.可见粮锤 * 1.25'))
        request('metrics/check', dict(text='对象 = 地图\n指标.全图奢侈 = 全图.奢侈'))
        for text in ('', '指标.x = 可坐城数\n派生.y = open(1)', COAST+'\n对象 = 地图',
                     '对象 = 地图\n指标.错误 = 出生点.X', COAST+'\n指标.错误 = 中心.不存在',
                     COAST+'\n派生.无效 = 未定义 + 1'):
            request('metrics/start', dict(text=text, spec=spec), 400)
        preset = ''.join(f'{label} = {(options or app.scripts)[spec[key]]}\n'
                         for key, (label,options) in MAP_OPTIONS.items()) + COAST
        parsed = request('metrics/check', dict(text=preset))
        assert parsed['settings'] == {k:spec[k] for k in MAP_OPTIONS}
        request('metrics/start', dict(text=preset, spec=dict(spec, temperature=1)), 400)
        request('metrics/check', dict(text='地图类型 = 千湖\n'+COAST), 400)
        assert not app.tasks
        k = request('metrics/start', dict(text=COAST, spec=spec))['id']
        app.worker.join(20)
        assert not app.active and not app.errors
        a = finish(request,k)['result']
        assert request('metrics/check', dict(id=k,text=EXTRA))['newColumns'] == ['淡水']
        changed_map = preset.replace('地图尺寸 = 决斗', '地图尺寸 = 巨大')
        assert request('metrics/check', dict(id=k,text=changed_map))['differentMap']
        request('metrics/apply', dict(id=k,text=changed_map), 400)
        assert a['covered'] == spec['count'] and a['objects'] > 0
        row = a['views'][0]['rows'][0]
        assert request(f'minimap?id={k}&seq={row["seq"]}')['seed'] == row['seed']
        with patch('subprocess.run', side_effect=AssertionError('不能调用地图生成器')):
            request('metrics/apply', dict(id=k, text=SUMMARY))
            assert finish(request,k)['result']['valid'] == spec['count']
            request('metrics/apply', dict(id=k, text=EXAMPLES['奇观受益区 · 按需采集']))
            assert finish(request,k)['result']['covered'] == spec['count']
        with patch('subprocess.run', side_effect=AssertionError('改榜不应重新生成地图')):
            change = request('metrics/apply', dict(id=k, text=COAST.replace('海资 >= 10','海资 >= 0')))
            assert change['changed']  # 从受益区切回城址，只改后续采集头，不重刷。
            again = request('metrics/apply', dict(id=k, text=COAST.replace('海资 >= 10','海资 >= 0')))
            assert not again['changed']
            b = finish(request,k)['result']
            assert a['views'] == b['views'] and b['tests']['海洋组合'][0] >= a['tests']['海洋组合'][0]
        request('metrics/apply', dict(id=k, text=EXTRA, mode='selected', seeds=[-5]), 400)
        request('metrics/apply', dict(id=k, text=EXTRA, mode='future'))
        b = finish(request,k)['result']
        assert b['covered'] == 0 and b['coverage']['海资'] == 16 and b['coverage']['淡水'] == 0
        assert b['tests']['海洋组合'] == a['tests']['海洋组合'] and b['tests']['淡水组合'] == [0,0]
        request('metrics/apply', dict(id=k, text=EXTRA, mode='selected', seeds=[-3, 4]))
        partial = finish(request,k)
        assert partial['replayed'] == partial['result']['covered'] == 2
        rev = request('metrics/apply', dict(id=k, text=EXTRA, mode='all'))['version']
        request('metrics/pause', dict(id=k, version=rev, paused=True))
        with patch('subprocess.run', side_effect=AssertionError('暂停和查看旧版不能触发补算')):
            paused = finish(request,k)
            assert paused['paused'] and paused['result']['covered'] == 2
            request('metrics/apply', dict(id=k, text=EXTRA, mode='future'))
            assert finish(request,k,rev)['result']['covered'] == 2
            request('metrics/pause', dict(id=k, version=rev, paused=False), 400)
        rev = request('metrics/apply', dict(id=k, text=EXTRA, mode='all'))['version']
        request('metrics/pause', dict(id=k, version=rev, paused=True))
        request('metrics/pause', dict(id=k, version=rev, paused=False))
        full = finish(request,k)
        assert full['replayed'] == 14 and full['result']['covered'] == 16
        assert request(f'state?id={k}')['done'] == 16
        direct = request('metrics/start', dict(text=EXTRA, spec=spec))['id']
        app.worker.join(20)
        assert finish(request,direct)['result'] == full['result']
        p = request('metrics/start', dict(text=PAINE, spec=dict(DEFAULT, first=392215087, count=1)))['id']
        app.worker.join(20)
        paine = finish(request,p)['result']['views'][0]['rows'][0]
        assert paine['wonder'] == 15 and paine['values']['林丘'] == 7
    with serving(Dashboard(build, folder)) as request, patch('subprocess.run', side_effect=AssertionError('已持久化')):
        assert finish(request,k)['result'] == full['result']
        assert finish(request,k,1)['result'] == a


def switch(build, folder):
    app = Dashboard(build, folder)
    # 精确地在第二次提交前修改方案，此时旧探针已经产出了在途行。
    import discovery_web as web
    saved, release = threading.Event(), threading.Event()
    original = web.advance
    def advance(db, indexed, heaps):
        if not indexed and not saved.is_set():
            saved.set()
            assert release.wait(10)
        original(db, indexed, heaps)
    spec = dict(DEFAULT, size=0, script=11, first=12, count=130, threads=2)
    with serving(app) as req, patch.object(web,'advance',advance):
        k = req('metrics/start',dict(text=COAST,spec=spec))['id']
        assert saved.wait(15)
        try:
            assert finish(req,k,1)['result']['covered'] == 64
            assert req('metrics/apply',dict(id=k,text=EXTRA,mode='all'))['changed']
        finally:
            release.set()
        app.worker.join(20)
        assert not app.errors and not app.active
        with read_only(app.path(k)) as db:
            keys = [json.loads(line)['custom'][0] for line, in db.execute('SELECT raw FROM maps ORDER BY seq')]
        assert keys == [Plan(COAST,{}).key]*64 + [Plan(EXTRA,{}).key]*66
        r = finish(req,k)
        assert r['stop'] == r['replayed'] == 64 and r['result']['covered'] == 130
        assert finish(req,k,1)['result']['covered'] == 130


if __name__ == '__main__':
    same_site()
    merged_columns()
    with TemporaryDirectory(prefix='seedlab-custom-') as tmp:
        build = Path(sys.argv[1]).resolve().parent
        test(build, Path(tmp))
        switch(build, Path(tmp)/'live')
    print('自定义统计、同址比较、17 种地图、历史查询、在线换列、补算、方案恢复通过')
