"""按需采集和多路结果的真实探针对照。只使用临时库，不访问现有任务或节点。"""
import json
import math
import sqlite3
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

from custom_statistics import finish
import discovery_results as reduced
from dashboard_http import serving
from discovery_metrics import EXAMPLES
from discovery_store import Job
from discovery_web import Dashboard, DEFAULT, read_only


RANKS = '''名称 = 海岸对照
对象 = 全部可坐城格
对象条件 = 中心.沿海
指标.奢侈 = 中心.三环.计数(格.奢侈)
指标.林丘 = 中心.三环.计数(格.林丘)
指标.淡水 = 中心.淡水
派生.和 = max(奢侈,林丘) + min(奢侈,林丘) + abs(淡水) + sqrt(4) + log10(100)
结果.有水榜 = 排行榜(和)
条件.有水榜 = 淡水 == 1
保留.有水榜 = 4
结果.极小值 = 排行榜(奢侈↓)
每图.极小值 = 全部
保留.极小值 = 3
结果.按水分组 = 分组榜(淡水,林丘)
保留.按水分组 = 2
结果.双维 = 前沿(奢侈,林丘)
结果.三维 = 前沿(奢侈,林丘,淡水)
结果.分档 = 分布(奢侈)
条件.分档 = 淡水 == 1
结果.汇总 = 汇总(和)
累计.位置数 = 1
累计.总值 = 和
累计.平方和 = 和 * 和
累计.水源 = 淡水 == 1
计算.平均值 = 总值 / 位置数
计算.总体标准差 = sqrt(max(0, 平方和 / 位置数 - 平均值 * 平均值))
计算.水源占比 = 水源 / 位置数
概率.有水 = 淡水 == 1
概率.联合 = 奢侈 >= 5 && 林丘 >= 2'''
SHORT = RANKS + '\n存储 = 仅结果'
STOP = SHORT + '\n结果.全部位置 = 命中\n条件.全部位置 = 奢侈 >= 0\n停止 = 全部位置, 13'
SPEC = dict(DEFAULT, script=11, first=2**31-8, size=0, count=27, threads=2)


def compare(a,b):
    # 浮点均值允许不同分块的最后舍入位不同；其余结果必须逐项相同。
    for left,right in zip(a['views'],b['views']):
        if left.get('summary'):
            assert math.isclose(left['summary']['mean'],right['summary']['mean'],rel_tol=1e-12)
            left['summary']['mean'] = right['summary']['mean']
    assert a == b


def native(app):
    def run(text, jobs):
        plan = app.metrics.parse(text) if text else None
        args = [app.probe,'3','4','4'] + (['--metrics'] if plan else [])
        raw = subprocess.check_output(args,input=(plan.header.encode() if plan else b'')+jobs)
        data = list(map(json.loads,raw.splitlines()))
        return data[:-1],data[-1]['resources']
    jobs = b''.join(Job(i,12345+i,(i,0,2,1,3,1,3,3,1)).line() for i in range(len(app.scripts)))
    old,_ = run(None,jobs)
    presence = EXAMPLES['奇观出现率 · 仅汇总']
    lean,n = run(presence,jobs)
    assert not n and len(lean)==17
    facts,n = run(presence.replace('存储 = 仅结果','附存 = 地图摘要, 奇观受益区'),jobs)
    assert n==17
    for a,b,c in zip(old,lean,facts):
        assert set(b)=={'seq','width','rng','wonderOrigins','custom'} and b['rng']==a['rng'][:2]
        assert b['custom']==c['custom'] and c['rng']==a['rng']
        assert a['centers']==c['centers'] and a['pairs']==c['pairs']
        assert a['singles'].get('origins',[])==c['singles']['origins']
        assert [w[:3] for w in a['wonders']]==[w[:3] for w in c['wonders']]
    early = '对象 = 地图\n对象条件 = 帕依提提.存在\n指标.数量 = 全图.奢侈\n分布 = 数量'
    rows,n = run(early,jobs)
    assert n == sum(bool(r['custom'][1]) for r in rows) < len(rows)
    assert [r['custom'] for r in rows]==[r['custom'] for r in run(early+'\n附存 = 地图摘要',jobs)[0]]
    hill = EXAMPLES['林丘奇观 · 命中即停']
    jobs = Job(0,392215087,(0,5,3,1,3,2,3,3,1)).line() + jobs
    fast,n = run(hill,jobs)
    assert not n and fast[0]['custom'][1][0][1]==7
    forced,_ = run(hill.replace('存储 = 仅结果','附存 = 地图摘要').split('结果.')[0]+'分布 = 林丘',jobs)
    assert [r['custom'] for r in fast]==[r['custom'] for r in forced]


def sparse_matches(app):
    # 空图、同图多处、失败图和两路命中都不能改变主停止计数。末图后留一张预读图。
    text = """对象 = 全部可坐城格
存储 = 仅结果
指标.数值 = 中心.X
结果.达标 = 命中
条件.达标 = 数值 >= 5
结果.全部 = 命中
条件.全部 = 数值 >= 0
概率.比例 = 数值 >= 5
停止 = 达标, 2"""
    p = app.metrics.parse(text)
    items = [dict(seq=i, width=44, rng=[1, 2], wonderOrigins=[], custom=[p.key, [[x, x] for x in values]])
             for i, values in enumerate(([1], [5, 6], [], [], [2, 7, 8], [9]))]
    items[3] = {'seq': 3, 'error': '测试失败图'}
    part = reduced.batch(p, -20, 0, items, 2)
    assert part['n'] == 5 and part['failed'] == 1 and part['result']['tests']['比例'] == [2, 4]
    assert set(part['matchRefs']) == {'0', '1', '4'}
    assert all('ref' not in row for v in part['result']['views'] for row in v['rows'])
    db = sqlite3.connect(':memory:')
    try:
        db.executescript("""CREATE TABLE checkpoint(offset INTEGER); INSERT INTO checkpoint VALUES(0);
                          CREATE TABLE live(indexed INTEGER, seconds REAL, error TEXT);
                          INSERT INTO live VALUES(0,0,'');""")
        reduced.initialize(db, p)
        db.commit()
        # 前一路命中行已写入后，后一路的错误仍须撤销整个块。
        part['result']['views'][1]['count'] += 1
        try:
            reduced.commit(db, p, -20, 0, len(items), part)
            raise AssertionError('错误统计不应提交')
        except ValueError as exc:
            assert '计数不符' in str(exc)
        assert not db.execute('SELECT 1 FROM matches').fetchone()
        assert reduced.remaining(db, p) == 2
        part['result']['views'][1]['count'] -= 1
        assert reduced.commit(db, p, -20, 0, len(items), part) == (5, True)
        assert db.execute('SELECT count(*) FROM match_maps').fetchone() == (3,)
        assert db.execute('SELECT count(*) FROM matches').fetchone() == (10,)
        assert reduced.lookup(db, {'first': -20}, 4)[0] == -16
        assert reduced.lookup(db, {'first': -20}, 5) is None
    finally:
        db.close()


def test(build,folder):
    app=Dashboard(build,folder)
    native(app)
    sparse_matches(app)
    with serving(app) as req:
        req('start',SPEC,400)
        for text in ['对象 = 地图\n指标.值 = 全图.奢侈', RANKS+'\n保留.三维 = 5', SHORT+'\n附存 = 地图摘要',
                     SHORT+'\n结果.不限制 = 命中', STOP.replace('全部位置, 13','有水榜, 1'),
                     SHORT+'\n派生.非法 = min.__class__(奢侈)', SHORT+'\n条件.没有此榜 = 1 == 1']:
            req('metrics/start',dict(text=text,spec=SPEC),400)
        assert not app.tasks
        assert req('metrics/check',dict(text=EXAMPLES['奇观出现率 · 仅汇总']))['stage']=='地形与奇观'
        assert req('metrics/check',dict(text=SHORT))['storage']=='仅结果'
        def start(text):
            key=req('metrics/start',dict(text=text,spec=SPEC))['id']
            app.worker.join(15)
            state=req('state?id='+key)
            assert not app.errors and state['status']=='complete',state['error']
            assert set(state['stats']) == {'valid','failed','duplicates','centers'}
            return key,finish(req,key)['result']
        full,baseline=start(RANKS)
        key,compact=start(SHORT)
        compare(compact,baseline)
        assert baseline['name'] == req('state?id='+key)['titles'][key] == '海岸对照'
        with read_only(app.path(full)) as db:
            for raw, in db.execute('SELECT raw FROM maps'):
                assert not {'hist','best','singles','wonders','pairs'} & json.loads(raw).keys()
        with read_only(app.path(key)) as db:
            assert not db.execute('SELECT 1 FROM maps').fetchone()
            assert not db.execute('SELECT 1 FROM matches').fetchone()
        top,small,group=compact['views'][:3]
        assert compact['sumCount']==compact['objects']==compact['sums']['位置数']
        assert 0 < compact['scalars']['水源占比'] < 1 and compact['scalars']['总体标准差']>0
        assert math.isclose(compact['scalars']['平均值'],compact['views'][6]['summary']['mean'])
        assert len(top['rows'])==4 and all(x['values']['淡水']==1 for x in top['rows'])
        assert len({r['seq'] for r in top['rows']})==4 and len(small['rows'])==3 and len(group['rows'])==4
        assert len({r['seq'] for r in small['rows']})==1
        assert app.minimap(key,top['rows'][0]['seq'])==app.minimap(full,top['rows'][0]['seq'])
        req('metrics/apply',dict(id=key,text=RANKS),400)
        req('metrics/apply',dict(id=full,text=SHORT),400)
        missed=req('metrics/apply',dict(id=full,text=EXAMPLES['孤品与奇观 · 按需采集']))
        assert finish(req,full,missed['version'])['result']['covered']==0
        for label in ('孤品与奇观 · 按需采集','奇观受益区 · 按需采集'):
            body = dict(id=full,text=EXAMPLES[label],mode='all')
            rev = req('metrics/apply',body)['version']
            restored = finish(req,full,rev)
            assert restored['result']['covered']==restored['replayed']==SPEC['count']
            with patch('subprocess.run',side_effect=AssertionError('应复用已补算事实')):
                again = req('metrics/apply',body)['version']
                assert finish(req,full,again)['result']==restored['result']
        req('analysis?id='+key,None,400)
        stopped,candidates=start(STOP)
        state=req('state?id='+stopped)
        assert state['stopped'] and state['done']==13 and state['next']==-2**31+5
        assert candidates['valid']==13 and candidates['views'][-1]['hitMaps']==13
        assert candidates['views'][-1]['count']==candidates['objects']>50
        req('resume',dict(id=stopped),400)
        only,summary=start(EXAMPLES['奇观出现率 · 仅汇总'])
        assert not summary['views'] and summary['tests']['有帕依提提'][1]==27
        req(f'minimap?id={only}&seq=0',None,400)
    app=Dashboard(build,folder)
    with serving(app) as req:
        with patch('subprocess.run',side_effect=AssertionError('读取结果不得重新生成')):
            again=finish(req,stopped)
            assert again['stopped'] and again['result']==candidates
            i=len(candidates['views'])-1
            page=req(f'metrics?id={stopped}&view={i}&page=1')['result']['views'][i]
            assert len(page['rows'])==25 and page['rows'][0]['tile']!=candidates['views'][i]['rows'][0]['tile']
        assert app.minimap(stopped,page['rows'][0]['seq'])['seed']==page['rows'][0]['seed']
        # 对照模式制造旧版库，重启默认服务后可读但不能混用新旧记录。
        with patch.object(app,'legacy',True):
            old=app.start(dict(SPEC,count=1))
            app.worker.join(10)
    # 统计版本不同仍能浏览已有列，禁止重启历史补算或写入新方案。
    with patch('discovery_results.FORMAT', 999):
        other = Dashboard(build,folder)
        assert other.state(full)['readOnly']
        with serving(other) as req:
            assert not finish(req,full)['replay']
            req('metrics/apply',dict(id=full,text=RANKS),400)
    app=Dashboard(build,folder)
    assert app.state(stopped)['titles'][stopped] == '海岸对照'
    assert app.state(old)['status']=='history' and app.minimap(old,0)['seed']==SPEC['first']
    with serving(app) as req:
        req('metrics/apply',dict(id=old,text=RANKS),400)
        req('resume',dict(id=old),400)


if __name__=='__main__':
    with TemporaryDirectory(prefix='seedlab-program-') as tmp:
        test(Path(sys.argv[1]).resolve().parent,Path(tmp))
    print('按需终点、独立输出、精确命中停止、历史兼容、快照重启和预览通过')
