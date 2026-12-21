"""隔离测试：真实探针 + 回环 HTTP；不要求有 Mac，不读取用户任务。"""
from contextlib import closing, contextmanager
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading
import time
from unittest.mock import patch
import zlib
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'extensions' / 'distributed'))
from worker import Client, serve, compute, BLOCK, Cancelled
from custom_statistics import COAST, EXTRA, finish as metric_report
from program_statistics import SPEC, STOP, RANKS, SHORT, compare
from coordinator import StreamDashboard, ingress, OFFLINE
from discovery_web import Dashboard, DEFAULT, read_only, server
from discovery_profiles import SCRIPTS
from discovery_metrics import EXAMPLES
import connect
import insights
from launch import distributed


@contextmanager
def listening(http):
    with http:
        thread = threading.Thread(target=http.serve_forever, args=(.02,))
        thread.start()
        try:
            yield http.server_port
        finally:
            http.shutdown()
            thread.join()


def request(port, path, data=None, expected=200):
    with closing(HTTPConnection('127.0.0.1', port, timeout=10)) as conn:
        conn.request('GET' if data is None else 'POST', '/api/' + path,
                     None if data is None else json.dumps(data), {'Content-Type': 'application/json'})
        response = conn.getresponse()
        result = json.loads(response.read())
        assert response.status == expected, result.get('error')
        return result


def wait_for(check, timeout=20):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if check():
            return
        time.sleep(.05)
    raise AssertionError('等待分布式服务超时')


def finish(app, port):
    stop = threading.Event()
    agent = Client(port, app.token, app.engine)
    # 注入真实客户端发送前的断线：后一块即使已经压缩完毕，也不能跳过本块。
    original = agent.send
    attempts = []

    def unstable(run, offset, n, packed):
        attempts.append(offset)
        if len(attempts) == 1:
            raise ConnectionResetError('测试断线')
        original(run, offset, n, packed)

    agent.send = unstable
    t = threading.Thread(target=serve, args=(app.probe, agent, stop))
    t.start()
    try:
        until = time.monotonic() + 15
        while app.active and time.monotonic() < until:
            time.sleep(.03)
        assert not app.active and not app.errors, app.errors
        assert attempts == [BLOCK, BLOCK, 2*BLOCK], attempts
    finally:
        stop.set()
        t.join(10)
        assert not t.is_alive()


def test(build, folder):
    spec = dict(DEFAULT, script=1, size=0, first=2**31 - 200, count=BLOCK * 2 + 17, threads=3)
    local = Dashboard(build, folder)
    ref = local.start(spec)
    local.worker.join(30)
    assert not local.active and not local.errors
    with read_only(local.path(ref)) as db:
        lines = [row[0].encode() + b'\n' for row in db.execute('SELECT raw FROM maps ORDER BY seq')]
    body = zlib.compress(b''.join(lines[:BLOCK]), 1)
    remote = StreamDashboard(build, folder, 0)
    assert not remote.tasks and not remote.online()
    with listening(ingress(remote, 0)) as port, listening(server(remote, 0)) as ui:
        request(ui, 'start', spec, 400)
        with closing(HTTPConnection('127.0.0.1', port, timeout=5)) as conn:
            conn.request('POST', '/pull', b'')
            assert conn.getresponse().status == 403
        c = Client(port, remote.token, remote.engine)
        assert not c.post('/pull')
        key = request(ui, 'start', spec)['id']
        run = c.post('/pull')['run']
        # 假设已落盘但响应丢失。重发和再次拉取都不应重复计数。
        c.send(run, 0, BLOCK, body)
        c.send(run, 0, BLOCK, body)
        assert c.post('/pull')['offset'] == BLOCK
        c.http.close()
        remote.last_seen -= OFFLINE + 1
        state = request(ui, 'state')
        assert state['status'] == 'waiting' and state['done'] == state['stats']['valid'] == BLOCK
        assert request(ui, f'minimap?id={key}&seq=200')['seed'] == -2**31
        stale = c.post('/pull')['run']
        remote.disconnected()
        assert not remote.online() and not c.post('/block', body, stale, BLOCK)['running']
        assert c.post('/pull')['offset'] == BLOCK
        request(ui, 'pause', {'id': key})
        assert request(ui, 'state')['status'] == 'paused'
        request(ui, 'resume', {'id': key})
        again = c.post('/pull')
        assert again['run'] != run and again['offset'] == BLOCK
        assert not c.post('/block', body, run, BLOCK)['running']
        # 错序、截断、重复但内容不同的包不能污染有效前缀。
        for offset, payload in [(2*BLOCK, body), (BLOCK, body[:-5]), (0, body + b'x'), (BLOCK, body)]:
            try:
                c.send(again['run'], offset, BLOCK, payload)
                raise AssertionError('异常数据被接收')
            except Cancelled:
                pass
            state = request(ui, 'state')
            assert state['done'] == BLOCK and state['status'] == 'paused' and state['error']
            request(ui, 'resume', {'id': key})
            again = c.post('/pull')
        with patch.object(remote, 'reserve', 2**62):
            try:
                c.send(again['run'], BLOCK, BLOCK, zlib.compress(b''.join(lines[BLOCK:2*BLOCK]), 1))
            except Cancelled:
                pass
            state = request(ui, 'state')
            assert state['done'] == BLOCK and not state['active'] and '空间' in state['error']
            request(ui, 'resume', {'id': key}, 400)
        c.http.close()
    # 模拟 Windows 重启，全量数据和断点只从压缩库装载。
    saved = StreamDashboard(build, folder, 0)
    assert saved.state()['done'] == BLOCK and not saved.online()
    with listening(ingress(saved, 0)) as port:
        saved.pull()
        with patch.object(saved, 'engine', '不同版本'):
            try:
                saved.start(resume=key)
                raise AssertionError('不能混用引擎')
            except ValueError:
                pass
        saved.start(resume=key)
        finish(saved, port)
    # Mac 不在时，仍能从压缩块重建全部榜单、分析数据和任意一张小地图。
    saved = StreamDashboard(build, folder, 0)
    assert not saved.online() and saved.state()['status'] == 'complete'
    with read_only(saved.path(key)) as db:
        assert db.execute('PRAGMA quick_check').fetchone()[0] == 'ok'
        assert db.execute('SELECT count(*),sum(n) FROM chunks').fetchone() == (3, spec['count'])
        assert [raw + b'\n' for _, _, raw in saved.records(db, key, 0, len(lines), len(lines))] == lines
    assert saved.minimap(key, 200) == local.minimap(ref, 200)
    for b in range(18):
        a, z = saved.state(key, b), local.state(ref, b)
        for k in ('done', 'next', 'stats', 'top', 'wonderChoices'):
            assert a[k] == z[k], (b, k)
        if a['wonderChoices']:
            w = next(iter(a['wonderChoices']))
            assert saved.state(key, b, w)['top'] == local.state(ref, b, w)['top']
    with patch('discovery_web.ANALYSIS_BATCH', 307):
        while True:
            left, right = saved.analysis(key), local.analysis(ref)
            assert left == right
            if left['ready']:
                break
    # 从中间断点恢复计数器、元组键和前沿，再加入新样本，必须与整批分析完全一致。
    index = insights.Index()
    with read_only(saved.path(key)) as db:
        for seq, seed, raw in saved.records(db, key, 0, BLOCK, BLOCK):
            index.add(seed, json.loads(raw))
        cache = folder/'temp-index.z'
        insights.publish(cache, [BLOCK, insights.encode(index)])
        offset, index = insights.restore(cache, len(lines))
        assert offset == BLOCK
        for seq, seed, raw in saved.records(db, key, offset, len(lines), len(lines)):
            index.add(seed, json.loads(raw))
        assert index.snapshot() == index.snapshot(saved.state(key)['stats']) == left['data']
        cache.write_bytes(b'bad')
        assert insights.restore(cache, len(lines))[0] == 0
    with closing(sqlite3.connect(saved.path(key))) as db, db:
        db.execute('UPDATE chunks SET checksum=zeroblob(32) WHERE start=0')
    try:
        StreamDashboard(build, folder, 0).minimap(key, 1)
        raise AssertionError('损坏数据未被发现')
    except ValueError as exc:
        assert '校验' in str(exc)
    print('压缩块、传输鉴权、跨界、重发、断连恢复、磁盘保护、十八榜、分析及小地图验证通过')


def integrated(build, folder):
    # 以临时 HOME 和预编译探针模拟 Mac 上已命中的编译缓存；不需要网络、密钥或用户数据。
    spec = dict(DEFAULT, script=SCRIPTS.index('islandplates'), rainfall=4, size=0, first=-9, count=24, threads=2)
    with distributed(build, folder, defaults=spec, reserve=0) as (url, http, child, port):
        app, ui = http.app, http.server_port
        assert request(urlsplit(url).port, 'catalog')['discoveryPort'] == ui
        config = request(ui, 'config')
        assert config['uiOrigin'] == url.rstrip('/') and config['defaults'] == spec
        assert config['scriptKeys'] == list(SCRIPTS) and config['randomRain']
        assert not request(ui, 'state')['stream']['online']
        try:
            with distributed(build, folder):
                raise AssertionError('共用目录的两个调度器都拿到了写锁')
        except ValueError as exc:
            assert '已被占用' in str(exc)
        home = folder/'mac'
        remote = home/'Civ6SeedLab-CPP-Bridge'/('distributed-' + app.engine[:16])
        remote.mkdir(parents=True)
        shutil.copyfile(app.probe, remote/app.probe.name)
        (remote/app.probe.name).chmod(0o700)
        env = {**os.environ, 'HOME': str(home), 'USERPROFILE': str(home)}
        packet = connect.packet(app, port)
        args = connect.command('192.168.1.100', 'mac', None, port, True)
        assert 'StrictHostKeyChecking=yes' in args and 'BatchMode=yes' in args
        assert f'127.0.0.1:{port}:127.0.0.1:{port}' in args and app.token not in ' '.join(args)
        with subprocess.Popen([sys.executable, '-B', '-X', 'utf8', connect.HERE/'install.py'],
                              env=env, stdin=subprocess.PIPE) as agent:
            try:
                agent.stdin.write(packet)
                agent.stdin.flush()
                wait_for(app.online)
                key = request(ui, 'start', spec)['id']
                wait_for(lambda: not app.active)
                state = request(ui, 'state')
                assert state['status'] == 'complete' and state['stats']['valid'] == spec['count'], state.get('error')
                # install.py 真正落下统计运行库。子进程不依赖仓库 tools 路径。
                reduced = request(ui,'metrics/start',dict(text=STOP,spec=SPEC))['id']
                wait_for(lambda: not app.active)
                assert request(ui,'state?id='+reduced)['done']==13,app.errors
            finally:
                agent.stdin.close()
                assert agent.wait(timeout=10) == 0
        assert list(remote.iterdir()) == [remote/app.probe.name]
        local = Dashboard(build, folder/'local')
        ref = local.start(spec)
        local.worker.join(20)
        assert state['stats'] == local.state(ref)['stats']
        assert request(ui, f'minimap?id={key}&seq=2') == json.loads(json.dumps(local.minimap(ref, 2)))
        wait_for(lambda: request(ui, f'analysis?id={key}')['ready'])
        report = request(ui, f'analysis?id={key}')
        assert report['data'] == json.loads(json.dumps(local.analysis(ref)['data']))
        path = app.path(key)
    assert child.poll() is not None
    with distributed(build, folder, reserve=0) as (_, http, _, _):
        # 重启后离线打开，不启动后台重建。
        assert http.app.analysis(key) == report and not http.app.insights.jobs
        assert not http.app.online()
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("UPDATE checkpoint SET digest='legacy'")
    old = StreamDashboard(build, folder, 0)
    assert old.state(key)['stream']['readOnly'] and old.state(key)['done'] == spec['count']
    old.pull()
    try:
        old.start(resume=key)
        raise AssertionError('旧版历史库不能恢复写入')
    except ValueError as exc:
        assert '历史引擎' in str(exc)
    print('统一启动、计算包部署、全脚本自检、岛屿板块、随机降雨、索引持久化与旧库隔离通过')


def custom_statistics(build, folder):
    # 首块提交时换采集列：原在途块不能提交。随后重连、断点恢复、补算与本机一次跑逐项对照。
    app = StreamDashboard(build, folder, 0)
    spec = dict(DEFAULT, script=SCRIPTS.index('islandplates'), first=-20, size=0, count=27, threads=2)
    with listening(ingress(app, 0)) as port, listening(server(app, 0)) as ui:
        client = Client(port, app.token, app.engine)
        assert not client.post('/pull')
        key = request(ui, 'metrics/start', dict(text=COAST, spec=spec))['id']
        job = client.post('/pull')
        send = client.send

        def switch(run, offset, n, body):
            send(run, offset, n, body)
            if not offset:
                assert request(ui, 'metrics/apply', dict(id=key, text=EXTRA, mode='all'))['changed']

        client.send = switch
        try:
            compute(app.probe, job, client, threading.Event())
            raise AssertionError('过期批次不应通过')
        except Cancelled:
            pass
        assert app.state(key)['done'] == app.state(key)['stream']['block'] == 8
        request(ui, 'pause', {'id':key})
        client.http.close()
    app = StreamDashboard(build, folder, 0)
    with listening(ingress(app, 0)) as port, listening(server(app, 0)) as ui:
        client = Client(port, app.token, app.engine)
        assert not client.post('/pull')
        request(ui, 'resume', {'id':key})
        job = client.post('/pull')
        assert job['offset'] == 8
        compute(app.probe, job, client, threading.Event())
        client.http.close()
        assert app.state(key)['status'] == 'complete'
        with read_only(app.path(key)) as db:
            assert [r[0] for r in app.records(db,key,6,27,30)] == list(range(6,27))
        observed = metric_report(lambda path:request(ui,path), key)
        assert observed['replayed'] == 8
        assert observed['result']['covered'] == spec['count']
    local = Dashboard(build, folder/'local')
    ref = local.start(spec, collection=local.metrics.parse(EXTRA))
    local.worker.join(20)
    with listening(server(local,0)) as ui:
        expected = metric_report(lambda path:request(ui,path), ref)
        assert observed['result'] == expected['result']
    print('分布式自定义列、在途失效、断点恢复、压缩块读取与本机对照通过')


def reduced_statistics(build, folder):
    # 截断前的完整明细是独立对照；重放首块、暂停并重新加载压缩库，再归并剩余部分。
    local = Dashboard(build,folder/'local')
    ref = local.start(SPEC,collection=local.metrics.parse(RANKS))
    local.worker.join(15)
    with listening(server(local,0)) as ui:
        expected = metric_report(lambda path:request(ui,path),ref)['result']
    app = StreamDashboard(build,folder,0)
    with listening(ingress(app,0)) as port, listening(server(app,0)) as ui:
        client = Client(port,app.token,app.engine)
        client.post('/pull')
        request(ui,'start',SPEC,400)
        key = request(ui,'metrics/start',dict(text=SHORT,spec=SPEC))['id']
        job = client.post('/pull')
        send = client.send
        def first(run,offset,n,body):
            assert not offset and n==8
            block = json.loads(zlib.decompress(body))
            assert block['result']['objects']>n and 'custom' not in block and block['n']==n
            send(run,offset,n,body)
            send(run,offset,n,body)
            assert app.state(key)['done']==n
            request(ui,'pause',dict(id=key))
            raise Cancelled()
        client.send = first
        try:
            compute(app.probe,job,client,threading.Event())
            raise AssertionError('预期在首块后暂停')
        except Cancelled:
            pass
        client.http.close()
    app = StreamDashboard(build,folder,0)
    with listening(ingress(app,0)) as port, listening(server(app,0)) as ui:
        client = Client(port,app.token,app.engine)
        client.post('/pull')
        request(ui,'resume',dict(id=key))
        job = client.post('/pull')
        assert job['offset']==8
        compute(app.probe,job,client,threading.Event())
        report = metric_report(lambda path:request(ui,path),key)['result']
        compare(report,expected)
        with read_only(app.path(key)) as db:
            assert not db.execute('SELECT 1 FROM chunks').fetchone()
        sample = report['views'][0]['rows'][0]
        assert app.minimap(key,sample['seq'])['seed']==sample['seed']
        stop = request(ui,'metrics/start',dict(text=STOP,spec=SPEC))['id']
        compute(app.probe,client.post('/pull'),client,threading.Event())
        assert not app.active and app.state(stop)['done']==13
        assert request(ui,'metrics?id='+stop)['result']['views'][-1]['hitMaps']==13
        request(ui,'resume',dict(id=stop),400)
        # 复用同一工作端，校验新开局采集头、传输、归约、布局重建与本机的逐项一致性。
        text = EXAMPLES['开局 · 同一套分城'].replace('随机文明','彼得')
        opening = request(ui,'metrics/start',dict(text=text,spec=SPEC))['id']
        compute(app.probe,client.post('/pull'),client,threading.Event())
        actual = metric_report(lambda path:request(ui,path),opening)['result']
        local_key = local.start(SPEC,collection=local.metrics.parse(text))
        local.worker.join(15)
        with listening(server(local,0)) as loopback:
            want = metric_report(lambda path:request(loopback,path),local_key)['result']
        compare(actual,want)
        sample = actual['views'][0]['rows'][0]
        data = app.minimap(opening,sample['seq'])
        assert data == local.minimap(local_key,sample['seq'])
        assert len(data['opening']['cities']) == sample['values']['城市数']
        client.http.close()
    print('计算端归约、重传幂等、跨重启合并、精确停止和本机全量对照通过')


def matrix_statistics(build,folder):
    # 同一块重复上传、暂停、关闭服务、恢复后重排。全量明细只作对照，不预先定义四维榜。
    local=Dashboard(build,folder/'local')
    ref=local.start(SPEC,collection=local.metrics.parse(RANKS))
    local.worker.join(15)
    axes=[['淡水',1],['林丘',-1],['和',1],['奢侈',1]]
    with listening(server(local,0)) as ui:
        want=request(ui,'metrics/frontier',dict(id=ref,version=1,axes=axes))
    app=StreamDashboard(build,folder,0)
    with listening(ingress(app,0)) as port, listening(server(app,0)) as ui:
        client=Client(port,app.token,app.engine)
        client.post('/pull')
        key=request(ui,'metrics/start',dict(text=RANKS+'\n存储 = 指标矩阵',spec=SPEC))['id']
        send=client.send
        def interrupt(run, offset, n, body):
            assert offset==0 and n==8
            send(run,offset,n,body)
            send(run,offset,n,body)
            partial=request(ui,'metrics/frontier',dict(id=key,version=1,axes=axes))
            assert partial['end']==8 and partial['total']>8
            request(ui,'pause',dict(id=key))
            raise Cancelled()
        client.send=interrupt
        try:
            compute(app.probe,client.post('/pull'),client,threading.Event())
            raise AssertionError('没有在首块暂停')
        except Cancelled:
            pass
        client.http.close()
    app=StreamDashboard(build,folder,0)
    with listening(ingress(app,0)) as port, listening(server(app,0)) as ui:
        client=Client(port,app.token,app.engine)
        client.post('/pull')
        request(ui,'resume',dict(id=key))
        job=client.post('/pull')
        assert job['offset']==8
        compute(app.probe,job,client,threading.Event())
        actual=request(ui,'metrics/frontier',dict(id=key,version=1,axes=axes))
        for field in ['rows','total','missing','selected','end']:
            assert actual[field]==want[field],field
        seq=actual['rows'][0]['seq']
        assert app.minimap(key,seq)==local.minimap(ref,seq)
        client.http.close()
    print('矩阵回环传输、重发、扫描中查询与断点重启通过')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='seedlab-remote-') as tmp, patch.dict(os.environ, {'SEEDLAB_DATA_DIR': ''}):
        build = Path(sys.argv[1]).resolve().parent
        # 历史固定榜的兼容性夹具；自定义方案与归约测试走产品默认配置。
        with patch.object(Dashboard,'legacy',True):
            test(build, Path(tmp))
            integrated(build, Path(tmp)/'unified')
        custom_statistics(build, Path(tmp)/'metrics')
        reduced_statistics(build, Path(tmp)/'reduce')
        matrix_statistics(build, Path(tmp)/'matrix')
