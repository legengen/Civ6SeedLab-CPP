"""用独立六邻、陆块、城距与覆盖计算检查开局统计。只在临时目录操作数据库。"""
from collections import Counter, deque
from io import BytesIO
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from custom_statistics import finish
from dashboard_http import serving
from discovery_metrics import EXAMPLES, QIN_EXAMPLE, Plan
from discovery_profiles import SCRIPTS, probe_scripts
from discovery_store import Job
from discovery_web import Dashboard, DEFAULT


PLAN = '''对象 = 文明开局
领袖 = 彼得
游戏种子 = -123
随机AI = 2
城邦数 = 3
分城条件 = 格.陆海可达 && 格.陆海步数 <= 10 && (!格.对手陆海可达 || 格.对手陆海步数 > 格.陆海步数)
分城优先 = -格.陆海步数
指标.陆路面积 = 地块.计数(格.陆路可达)
指标.席位 = 文明.计数(格.陆海可达)
指标.第二近 = 文明.第N小(2,格.陆海步数,格.陆海可达)
指标.城邦 = 城邦.计数(true)
指标.候选数 = 候选.计数(true)
指标.城市数 = 布局.计数(true)
指标.异地 = 分城.计数(格.异大陆)
指标.跨海 = 分城.计数(!格.同陆块)
指标.有水 = 布局.计数(格.淡水)
指标.奢侈 = 覆盖区.去重计数(格.资源编号,格.奢侈)
指标.奇观 = 覆盖区.去重计数(格.奇观编号,格.奇观)
指标.孤品 = 覆盖区.计数(格.孤品)
指标.领地 = 覆盖区.计数(true)
指标.封锁 = 分城.计数(格.对手陆路可达 && !格.联合闭境对手陆路可达)
指标.淡水邻格 = 布局.求和(格.一环.计数(邻格.淡水))
指标.陆海步数 = 分城.求和(格.陆海步数)
结果.城市 = 排行榜(城市数)
结果.联合 = 前沿(席位, 城市数, 奢侈)
概率.有异地 = 异地 > 0'''


def probe_rows(probe, plan, jobs, threads=2):
    data = plan.header.encode() + b''.join(job.line() for job in jobs)
    raw = subprocess.check_output([probe, str(threads), '2', '4', '--metrics'], input=data)
    rows = [json.loads(s) for s in raw.splitlines()]
    assert len(rows) == len(jobs)+1 and not rows[-1]['failures']
    return rows[:-1], rows[-1]


def check_starts(probe, job, plan, data):
    # 直接读取已有的独立出生探针，验证真实传入了当前方案参数，不是另一套默认席位。
    leader, seed, ai, minors, _, _ = plan.opening[0].split()
    args = [*job.config[1:], job.seed, seed, leader, ai, minors]
    raw = BytesIO(subprocess.check_output([probe.with_name('starts_probe'+probe.suffix), SCRIPTS[job.config[0]]],
                                         input=(' '.join(map(str, args))+'\n').encode()))
    def word():
        return struct.unpack('<I', raw.read(4))[0]
    def layer(t='i'):
        n = word()
        return list(struct.unpack(f'<{n}{t}', raw.read(n*struct.calcsize(t))))
    for kind in 'ibHhii':
        layer(kind)
    word(); layer('b'); word(); word()
    assert layer() == data['opening']['seats']
    word()
    assert [word(), word()] == data['startRef'][:2]
    layer('H'); layer('h')
    assert layer() == data['opening']['minors']
    layer()
    assert layer('b')[:len(data['tiles'])] == [t[6] for t in data['tiles']]


def reference(data, water, radius):
    tiles, opening = data['tiles'], data['opening']
    player, *rivals = opening['seats']
    minors = opening['minors']
    w, h = data['width'], data['height']
    cells = range(w*h)
    def adjacent(i):
        y, x = divmod(i, w)
        for r in range(max(0, y-1), min(h, y+2)):
            for c in ((x-1, x+1) if r == y else (x-1+(y&1), x+(y&1))):
                if data.get('wrapX', True) or 0 <= c < w:
                    yield r*w + c%w
    links = [set(adjacent(i)) for i in cells]
    def disk(i, n):
        result = {i}
        for _ in range(n):
            result |= set().union(*(links[k] for k in result))
        return result
    land = {i for i in cells if tiles[i][0] >= 2}
    settle = {i for i in cells if tiles[i][8] & 16}
    blocked = {10,11,12,14,15,16,17,19,20,21,22,23,26,27,29,37,39,40,41,45}
    basic = {i for i,t in enumerate(tiles) if t[1]!=2 and t[2] not in (1,3) and t[5] not in blocked}
    mixed = {i for i in basic if i in land or tiles[i][0] == 1 or tiles[i][3]}
    minor_wall = set().union(*(disk(i,1) for i in minors if i in settle))
    capital_wall = disk(player,1) if player in settle else set()
    layers = {}
    for key in (0,1,2,3,4,5,6,7,10,11,14,15):
        allowed = mixed.copy() if key&1 else basic & land
        if key&4:
            allowed -= minor_wall
        if key&8:
            allowed -= capital_wall
        q = deque(allowed.intersection(rivals if key&2 else [player]))
        d = [-1]*len(tiles)
        for i in q:
            d[i] = 0
        while q:
            i = q.popleft()
            for j in links[i] & allowed:
                if d[j] == -1:
                    q.append(j)
                    d[j] = d[i] + 1
        assert d == opening['routes'][str(key)], (data['seed'], key)
        layers[key] = d
    local, ours, other = layers[0], layers[1], layers[3]
    distances = sorted(ours[i] for i in rivals if ours[i] >= 0)
    result = [player, sum(i>=0 and (water or j in land) for j,i in enumerate(local)),
              len(distances), distances[1] if len(distances)>1 else None, len(minors)]
    if player not in settle:
        assert not opening['cities'] and not opening['candidates']
        return result + [None]*12
    # 全陆地连通分量包含山地；城距禁建在地理三环内检查，绝不参与路径扩散。
    island = {}
    for i in sorted(land):
        if i in island:
            continue
        q = [i]
        island[i] = i
        for k in q:
            for j in links[k] & land:
                if j not in island:
                    q.append(j)
                    island[j] = i
    def conflicts(i):
        return disk(i,2) | {j for j in disk(i,3) if island.get(j) == island[i]}
    reserved = conflicts(player)
    for i in rivals+minors:
        for j in ([i] if i in settle else links[i]&settle if i in land else []):
            reserved |= conflicts(j)
    candidates = sorted((i for i in settle-reserved if 0 <= ours[i] <= 10 and
                         (other[i]<0 or ours[i]<other[i])), key=lambda i: (ours[i],i))
    cities = [player]
    for i in candidates:
        if i not in reserved:
            cities.append(i)
            reserved |= conflicts(i)
    assert candidates == opening['candidates'] and cities == opening['cities']
    coverage = set().union(*(disk(i,radius) for i in cities))
    if not water:
        coverage &= land
    cont = opening['continents']
    luxury = {int(r) for r,(_,group) in data['resources'].items() if group == 'L'}
    ids = {tiles[i][6] for i in coverage} & luxury
    counts = Counter(t[6] for t in tiles)
    neighbors = sum(bool(tiles[i][8]&1) for j in cities for i in links[j]
                    if (i in land or water) and i in basic and not tiles[i][5])
    return result + [len(candidates), len(cities), sum(cont[i]!=cont[player] for i in cities),
                     sum(island[i]!=island[player] for i in cities), sum(tiles[i][8]&1 for i in cities),
                     len(ids), len({tiles[i][5] for i in coverage}-{0}), sum(counts[r]==1 for r in ids),
                     len(coverage), sum(layers[2][i]>=0 and layers[14][i]<0 for i in cities[1:]),
                     neighbors, sum(ours[i] for i in cities)]


def spatial(probe):
    cases = [(Job(i, 338721+i, (i,1,2,1,3,1,3,3,1)), PLAN + f'\n覆盖半径 = {i%4}' +
              ('\n水上资源 = 排除' if i%2 else '')) for i in range(len(SCRIPTS))]
    cases += [(Job(0, 1372878078, (16,5,2,1,3,3,3,3,1)), PLAN.replace('彼得','若昂三世').replace(
        '-123','1372878077').replace('AI = 2','AI = 11').replace('城邦数 = 3','城邦数 = 14')),
        (Job(0, 9452, (11,3,2,2,2,2,2,2,0)), PLAN.replace('彼得','库佩').replace('城邦数 = 3','城邦数 = 0'))]
    wrap, ocean, straits, barrier = set(), False, False, False
    for job,text in cases:
        p = Plan(text, {}, probe)
        (row,),stats = probe_rows(probe,p,[job])
        assert p.stage == '出生预测' and stats['resources']==1
        payload = job.line()+ ('\n'.join([str(p.schema[0][2]), *p.opening])+'\n').encode()
        data = json.loads(subprocess.check_output([probe.with_name('discovery_map'+probe.suffix),'--opening'],input=payload))
        assert data['rng'] == row['rng'] and data['startRef'] == row['startRef']
        check_starts(probe,job,p,data)
        values = reference(data, p.schema[0][2], int(p.opening[0].split()[-2]))
        assert row['custom'] == [p.key,[values]], (job,row['custom'],values)
        wrap.add(data.get('wrapX', True))
        ocean |= values[6] is None
        straits |= bool(values[8])
        barrier |= data['opening']['routes']['3'] != data['opening']['routes']['7']
    assert wrap=={False,True} and ocean and straits and barrier
    print('17 种地图、开局探针、12 个路径层、城距、同址布局及覆盖逐项一致')


def contracts(probe):
    p = Plan(PLAN,{},probe)
    for a,b in [('彼得','随机文明'),('-123','0'),('AI = 2','AI = 3'),('城邦数 = 3','城邦数 = 0'),
                ('<= 10','<= 7'),('-格.陆海步数','格.陆海步数'),('对象 = 文明开局','对象 = 文明开局\n覆盖半径 = 0')]:
        assert p.projection(Plan(PLAN.replace(a,b),{},probe).schema) is None
    assert p.key == Plan(PLAN+'\n每榜 = 6',{},probe).key
    for a,b in [('领袖 = 彼得',''), ('彼得','未知领袖'), ('-123','2147483648'),('AI = 2','AI = 0'),
                ('城邦数 = 3','城邦数 = 25'), ('-格.陆海步数','格.沿海'), ('-格.陆海步数','布局.计数(true)'),
                ('格.陆路可达','格.首都闭境陆路可达'),('第N小(2','第N小(0'),('格.同陆块','格.假字段')]:
        try:
            Plan(PLAN.replace(a,b),{},probe)
            raise AssertionError('未拒绝非法方案：'+b)
        except ValueError:
            pass
    jobs = [Job(i,i,(11,1,1,1,3,2,1,3,0)) for i in range(10)]
    assert probe_rows(probe,p,jobs,1)[0] == probe_rows(probe,p,jobs,4)[0]
    capped = Plan(PLAN+'\n分城上限 = 2',{},probe)
    assert p.projection(capped.schema) is None
    for original,limited in zip(probe_rows(probe,p,jobs)[0],probe_rows(probe,capped,jobs)[0]):
        a,b = original['custom'][1][0], limited['custom'][1][0]
        assert a[:6] == b[:6] and b[6] == min(a[6],3)
    # 只换布局顺序，候选不变。同一布局的联合列与列顺序无关。
    new_order = PLAN.replace('-格.陆海步数','格.一环.前N求和(3,邻格.可见粮锤)')
    plan = Plan(new_order,{},probe)
    shuffled = Plan('\n'.join(reversed(new_order.splitlines())),{},probe)
    cases = [probe_rows(probe,task,jobs)[0] for task in (p,plan,shuffled)]
    for original,ordered,reverse in zip(*cases):
        assert original['startRef'] == ordered['startRef'] == reverse['startRef']
        a,b,c = [obj['custom'][1][0] for obj in (original,ordered,reverse)]
        assert a[:6] == b[:6] and b[1:] == c[:0:-1]
    named = Plan('对象 = 地图\n指标.甲 = 地块.存在(格.奇观 == 伊卡-吉尔地下水坑)\n'
                 '指标.乙 = 伊卡-吉尔地下水坑.存在\n指标.丙 = 地块.存在(格.奇观 == 帕依提提)\n指标.丁 = 帕依提提.存在',{},probe)
    for obj in probe_rows(probe,named,jobs)[0]:
        _,a,b,c,d = obj['custom'][1][0]
        assert a == b and c == d
    lean = Plan('对象 = 地图\n指标.出现 = 帕依提提.存在',{},probe)
    for task in [lean, Plan(PLAN+'\n对象条件 = false',{},probe)]:
        rows,stats = probe_rows(probe,task,jobs)
        assert not stats['resources'] and not any('startRef' in row for row in rows)
    # 只统计全图地块时不隐式选文明；第 N 小不足 N 个值时缺失。
    land = Plan('对象 = 地图\n指标.孤 = 地块.计数(格.孤品)\n指标.全 = 全图.孤品\n'
                '指标.缺 = 地块.第N小(2,格.X,false)',{},probe)
    for row in probe_rows(probe,land,jobs)[0]:
        (_,a,b,c), = row['custom'][1]
        assert a == b and c is None and 'startRef' not in row


def wonder_openings(probe):
    # 从小地图按六邻独立求距离和完整山脚，避免把多格奇观最前面的两格当成两座。
    p = Plan(EXAMPLES[QIN_EXAMPLE], {}, probe, probe_scripts(probe))
    seeds = [177092698, 176736148, 177877332, 177240267, 177587025, 179996246, 179568882, 181771908, 181802480, 181974922, 182032514, 124]
    jobs = [Job(i,seed,(0,5,2,1,3,2,3,3,1)) for i,seed in enumerate(seeds)]
    rows, _ = probe_rows(probe,p,jobs)
    near = next(p.filters[i] for i,v in enumerate(p.views) if v[1]=='奇观贴脸')
    assert rows == probe_rows(probe,p,jobs,1)[0]
    results = {}
    for job,row in zip(jobs,rows):
        payload = job.line()+ ('1\n'+'\n'.join(p.opening)+'\n').encode()
        data = json.loads(subprocess.check_output([probe.with_name('discovery_map'+probe.suffix),'--opening'],input=payload))
        t, w = data['tiles'], data['width']
        player, *v = row['custom'][1][0]
        assert len(v)==len(p.names)==32 and player==data['opening']['seats'][0]
        assert row['startRef']==data['startRef'] and row['rng']==data['rng']
        r = results[job.seed] = dict(zip(p.names,v))
        def adj(i):
            y,x = divmod(i,w)
            for z in range(max(0,y-1),min(data['height'],y+2)):
                for c in ((x-1,x+1) if z==y else (x-1+(y&1), x+(y&1))):
                    yield z*w+c%w
        d = {player:0}
        q = [player]
        for i in q:
            for j in adj(i):
                if j not in d:
                    d[j] = d[i]+1
                    q.append(j)
        bodies = {}
        for j,cell in enumerate(t):
            if cell[5]:
                bodies.setdefault(cell[5],set()).add(j)
        by_dist = sorted((min(d[j] for j in body),k) for k,body in bodies.items())
        # 从原始几何位置重建九格，不能先删山、水再计算满圈比例。读取可见层，排除未揭示资源加成。
        gold = bodies.get(45,set())
        ring = set().union(*(adj(i) for i in gold)) - gold
        if gold:
            assert len(ring)==9
        plain = {i for i in d if 1<=d[i]<=3 and not t[i][5] and t[i][:3]==[4,0,0] and t[i][6]<0}
        assert r['平沙']==len(plain) and r['圈外平沙']==len(plain-ring)
        yields = [sum(t[i][-1][:2]) for i in ring if d[i]<=3 and t[i][0]>=2 and t[i][:2]!=[4,0]
                  and t[i][1]!=2 and not t[i][5] and t[i][2] not in (1,3)]
        assert r['满吃黄金国']==sum(y>=3 for y in yields) and r['黄金国粮锤']==sum(yields)
        assert (r['次奇距离']<=10)==(sum(dist<=10 for dist,_ in by_dist)>=2)
        for name,(dist,k) in zip(('首奇','次奇'),by_dist):
            assert r[name+'距离']==dist
            rim = set().union(*(adj(i) for i in bodies[k]))
            pairs = [sum(t[i][-1][:2]) for i in rim if t[i][0]>=2 and not t[i][5]
                     and t[i][1]!=2 and t[i][2] not in (1,3)]
            assert r[name+'双格']==(sum(sorted(pairs,reverse=True)[:2]) if dist<=10 else 0)
        assert r['优质分城']==len(data['opening']['cities'])-1
        assert r['单格粮锤'] <= r['双格粮锤'] <= r['粮锤']
        assert bool(near(r)) == (job.seed!=124)
    gates = {v[1]:p.filters[i] for i,v in enumerate(p.views) if i in p.filters}
    assert results[181771908]['满吃黄金国']==4 and results[181771908]['圈外平沙']==1
    assert results[177587025]['平沙']==2 and not gates['黄金国金字塔'](results[177587025])
    assert not gates['金字塔备选'](results[177587025]) and not gates['满吃黄金国'](results[177587025])
    assert gates['满吃黄金国'](results[182032514]) and not gates['黄金国金字塔'](results[182032514])
    assert gates['黄金国金字塔'](results[181802480]) and gates['满吃黄金国'](results[181802480])
    assert results[181974922]['黄金国粮锤']==28 and results[181974922]['满吃黄金国']==9
    assert results[177092698]['双格粮锤']==12 and results[177092698]['平沙']==5
    assert results[177877332]['森林数']==12 and results[177877332]['林丘数']==2
    assert results[177240267]['奇观科技']==4 and results[177587025]['四文格粮锤']==4
    assert results[179568882]['次奇双格']==10 and results[179568882]['次奇距离']==10
    assert not any(fn(results[124]) for fn in p.tests.values())
    for expr in ('文明.计数(格.奇观次序 == 1)', '自然奇观.求和(格.一环.求和(邻格.奇观次序))'):
        try:
            Plan('对象 = 文明开局\n领袖 = 彼得\n指标.越界 = '+expr,{},probe)
            raise AssertionError('奇观次序只属于外层奇观游标')
        except ValueError:
            pass


def dashboard(build, folder):
    app = Dashboard(build,folder)
    spec = dict(DEFAULT, script=11, size=1, count=8, threads=2, first=42)
    with serving(app) as req:
        config = req('config')
        assert '分城优先' in config['openingGuide'] and '若昂三世' in config['leaders']
        assert req('metrics/check', dict(text=PLAN))['stage'] == '出生预测'
        def run(text):
            key = req('metrics/start',dict(text=text,spec=spec))['id']
            app.worker.join(15)
            assert not app.errors and app.state(key)['status']=='complete'
            return key,finish(req,key)['result']
        full,report = run(PLAN)
        only,saved = run(PLAN+'\n存储 = 仅结果')
        assert report == saved
        sample = report['views'][0]['rows'][0]
        seq = sample['seq']
        original = req(f'minimap?id={full}&seq={seq}&version=1')
        assert original == req(f'minimap?id={only}&seq={seq}&version=1')
        assert original['opening']['seats'][0] == sample['tile']
        # 模拟临时换规则后回看旧榜，重建必须用实际选中的方案版本。
        next_text = PLAN.replace('彼得','若昂三世').replace('-123','-124')
        version = req('metrics/apply',dict(id=full,text=next_text,mode='all'))['version']
        assert finish(req,full,version)['replayed'] == spec['count']
        assert req(f'minimap?id={full}&seq={seq}&version={version}')['opening']['gameSeed'] == -124
        assert original == req(f'minimap?id={full}&seq={seq}&version=1')
        req(f'minimap?id={full}&seq={seq}&version=999',None,400)
        # 用小范围核对葡萄牙预设：入围条件只约束对应前沿，不能从其他榜的代表点筛选。
        preset = config['metricExamples']['开局 · 葡萄牙制图前帕累托']
        spec.update(req('metrics/check',dict(text=preset))['settings'],first=110065502,count=16)
        _,pt = run(preset)
        two = [v for v in pt['views'] if len(v['axes'])==2]
        assert len(two)==12 and len(pt['views'])==17 and len(pt['tests'])==3
        assert [a[0] for a in two[0]['axes']]==['近海八步','奇观数']
        hits = pt['tests']['近海八城'][0]
        assert 0 < hits < spec['count']
        assert any(row['values']['近海八步']<8 for view in two[:6] for row in view['rows'])
        for view in two[6:]:
            # coverage 是筛选前能计算该榜的地图数，不是门槛命中数。
            assert view['coverage']==spec['count'] and view['rows']
            assert sum(row['ties'] for row in view['rows'])<=hits
            assert all(row['values']['近海八步']>=8 for row in view['rows'])
        # 在有目标奇观和无目标奇观混合的窗口中检查整图分母、命中、32 列自由重排。
        qin = config['metricExamples'][QIN_EXAMPLE]
        assert config['metricLimit']==32
        req('metrics/check',dict(text=qin+'\n指标.多余 = 中心.森林'),400)
        req('metrics/check',dict(text=qin+'\n派生.多余 = 粮锤'),400)
        spec.update(req('metrics/check',dict(text=qin))['settings'],first=177092698,count=12)
        key,report = run(qin)
        assert all(n==spec['count'] for hits,n in report['tests'].values())
        hits = report['tests']['四选一贴脸'][0]
        assert 0 < hits < spec['count']
        views = {v['name']:v for v in report['views']}
        assert views['奇观贴脸']['hitMaps']==hits
        assert 177092698 in [r['seed'] for r in views['黄金国金字塔']['rows']]
        front = views['低争扩张']
        q = req('metrics/frontier',dict(id=key,version=1,axes=front['axes']))
        assert q['rows']==front['rows'] and q['total']==report['selected']
        spec.update(first=181802480,count=1)
        _,one = run(qin)
        assert one['scalars']['满吃黄金国张数']==1
        boards = {v['name']:v['rows'] for v in one['views']}
        for name in ('满吃黄金国','黄金国金字塔'):
            assert boards[name][0]['values']['满吃黄金国']==9
    print('参数隔离、仅结果与完整明细、历史补算和跨版本小地图通过')


if __name__ == '__main__':
    probe = Path(sys.argv[1]).resolve()
    contracts(probe)
    spatial(probe)
    wonder_openings(probe)
    with TemporaryDirectory(prefix='seedlab-spatial-') as folder:
        dashboard(probe.parent,Path(folder))
