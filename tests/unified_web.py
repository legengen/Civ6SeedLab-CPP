"""统一入口集成检查：绑定两个回环端口，用独立任务库提交并核对逐图目标。"""
import csv
from http.client import HTTPConnection
import io
import json
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import time
from urllib.parse import parse_qs, urlencode, urlsplit
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from unified_web import unified


def request(port, path, params=None, status=200):
    conn = HTTPConnection('127.0.0.1', port, timeout=10)
    try:
        if params is None:
            conn.request('GET', path)
        else:
            conn.request('POST', path, urlencode(params), {'Content-Type': 'application/x-www-form-urlencoded'})
        response = conn.getresponse()
        text = response.read().decode('utf8')
        if response.status != status:
            raise RuntimeError(f'{path} 返回 {response.status}：{text[:200]}')
        return text, response.getheader('Content-Security-Policy')
    finally:
        conn.close()


def check(build, root):
    with unified(build, 'auto', root/'live', root/'report') as (url, http, child):
        port = urlsplit(url).port
        stats = http.server_port
        assert port != stats
        assert json.loads(request(port, '/api/catalog')[0])['discoveryPort'] == stats
        config, csp = request(stats, '/api/config')
        assert json.loads(config)['uiOrigin'] == url.rstrip('/')
        assert f"frame-ancestors {url.rstrip('/')}" in csp.split('; ')
        assert 'seedlab:candidates' in request(port, '/workspace.js')[0]
        assert 'seedlab:candidates' in request(stats, '/discovery-bridge.js')[0]
        # 两个入口共用同一套外观资源，检查 C++ 内嵌版本与统计服务的静态文件一致。
        for asset in ('/theme.css', '/theme.js'):
            assert asset in request(port, '/')[0] and asset in request(stats, '/')[0]
            assert request(port, asset)[0].splitlines() == request(stats, asset)[0].splitlines()
        # 打开统计不自动运行计算。反查不依赖统计任务，也不会启动普通筛选。
        assert not json.loads(request(stats, '/api/state')[0])['active']
        params = {'map': 'wetlands', 'seed-list': '806,122', 'targets': '0:48,89:27', 'games': 1,
                  'leaders': 'RANDOM', 'threads': 2, 'keep': 1}
        request(port, '/api/reverse/scan', params, 202)
        until = time.monotonic() + 15
        while True:
            result = json.loads(request(port, '/api/reverse/status')[0])
            if result['finished']:
                break
            if time.monotonic() > until:
                raise RuntimeError('等待出生点查询超时')
            time.sleep(.03)
        assert not result.get('error') and result['completed'] == 2, result
        form = parse_qs(json.loads(request(port, '/api/reverse/conditions')[0])['form'])
        assert form['targets'] == [params['targets']]
        text = request(port, '/api/reverse/download')[0].lstrip('\ufeff')
        rows = csv.DictReader(io.StringIO(text))
        assert {r['地图种子']: r['目标坐标'] for r in rows} == {'806': '0:48', '122': '89:27'}
        # 统计单局核对可以回填人数，但不能替换当前批量任务、修改断点或下载内容。
        fixed = dict(map='islandplates', size=5, temperature=2, age=1, rainfall=3, sea=1,
                     resources=3, start=3, ley=1, first=110065502, count=1, leader='LEADER_JOAO_III',
                     game=93300000, ai=11, minors=18, water=1, around='start', radius=3)
        for leader, minors in [('LEADER_JOAO_III',18),('RANDOM',0)]:
            data = request(port, '/api/starts', dict(fixed, leader=leader, minors=minors))[0]
            row, = csv.DictReader(io.StringIO(data.lstrip('\ufeff')))
            replay = json.loads(request(port, '/api/preview', dict(fixed, leader=leader, minors=minors))[0])
            opening = replay['opening']
            assert replay['player'] == int(row['出生X']) + int(row['出生Y'])*replay['width']
            for field, key in [('seed','地图种子'),('game','游戏种子'),('leader','领袖键'),('name','领袖'),
                               ('civilization','文明'),('ai','随机AI'),('minors','城邦数'),('fallback','玩家回退'),
                               ('total','资源总数'),('lux','奢侈数'),('horses','马数'),('detail','资源明细')]:
                assert str(opening[field]) == row[key], (field,opening,row)
            assert (row['地图种子'],row['游戏种子'],row['领袖键'],row['随机AI'],row['城邦数']) == (
                '110065502','93300000',leader,'11',str(minors))
            if leader != 'RANDOM':
                assert (row['出生X'],row['出生Y']) == ('5','48')
        after = json.loads(request(port, '/api/reverse/status')[0])
        assert all(after[k] == result[k] for k in ('jobId','revision','checkpoint','rowTotal'))
        assert request(port, '/api/reverse/download')[0].lstrip('\ufeff') == text
        assert not json.loads(request(port, '/api/status')[0]).get('jobId')
        assert not json.loads(request(stats, '/api/state')[0])['active']
    assert child.poll() is not None


if __name__ == '__main__':
    with TemporaryDirectory() as tmp, patch.dict(os.environ, {'SEEDLAB_DATA_DIR': str(Path(tmp)/'main')}):
        check(Path(sys.argv[1]).resolve().parent, Path(tmp))
