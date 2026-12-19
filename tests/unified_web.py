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
        assert not json.loads(request(port, '/api/status')[0]).get('jobId')
        assert not json.loads(request(stats, '/api/state')[0])['active']
    assert child.poll() is not None


if __name__ == '__main__':
    with TemporaryDirectory() as tmp, patch.dict(os.environ, {'SEEDLAB_DATA_DIR': str(Path(tmp)/'main')}):
        check(Path(sys.argv[1]).resolve().parent, Path(tmp))
