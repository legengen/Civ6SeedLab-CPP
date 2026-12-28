"""用系统解压器验证正式 ZIP。隔离用户目录、不打开浏览器，也不调用开发探针。"""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
from select import select
import signal
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
from urllib.parse import urlencode
from urllib.request import ProxyHandler, build_opener
from zipfile import ZipFile


LAUNCH = '启动网页筛选器.command'
FILES = {LAUNCH, 'seedlab', '使用说明.txt', 'LICENSE', 'THIRD_PARTY_NOTICES.md'}


@contextmanager
def service(folder, home, data=None):
    # 以不同的工作目录启动，路径含中文、空格。不给启动器提供 Homebrew 或开发工具路径。
    env = dict(HOME=str(home), PATH='/usr/bin:/bin', LANG='en_US.UTF-8')
    if data:
        env['SEEDLAB_DATA_DIR'] = str(data)
    with subprocess.Popen([folder / LAUNCH, '--no-open'], cwd=home, env=env, stdout=subprocess.PIPE) as app:
        try:
            deadline = time.monotonic() + 10
            log = b''
            while not (match := re.search(rb'http://127\.0\.0\.1:\d+/', log)):
                if not select([app.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
                    raise TimeoutError(f'未收到服务地址：{log!r}')
                chunk = os.read(app.stdout.fileno(), 4096)
                if not chunk:
                    raise RuntimeError(f'启动器提前退出：{log!r}')
                log += chunk
            url = match[0].decode('ascii')
            opener = build_opener(ProxyHandler({}))

            def api(name, params=None):
                body = None if params is None else urlencode(params).encode()
                with opener.open(url + 'api/' + name, body, timeout=10) as response:
                    return json.load(response)

            with opener.open(url, timeout=10) as page:
                assert b'id="mapsPage"' in page.read()
            yield api
        finally:
            if app.poll() is None:
                app.send_signal(signal.SIGINT)
                try:
                    app.wait(5)
                except subprocess.TimeoutExpired:
                    app.kill()
                    raise


def complete(api, prefix, options):
    job = api(prefix + 'scan', options)['jobId']
    for _ in range(200):
        state = api(prefix + 'status')
        assert state['jobId'] == job and not state['error'], state
        if state['finished']:
            return state
        time.sleep(0.05)
    raise TimeoutError(f'任务未完成：{job}')


def test(archive, root):
    folder = root / 'Civ6SeedLab-macOS-arm64'
    with ZipFile(archive) as z:
        assert sorted(z.namelist()) == sorted(f'{folder.name}/{f}' for f in FILES)
    subprocess.run(['/usr/bin/ditto', '-x', '-k', archive, root], check=True)
    for name in (LAUNCH, 'seedlab'):
        assert os.access(folder / name, os.X_OK), f'{name} 缺少执行权限'
    subprocess.run(['/usr/bin/codesign', '--verify', '--strict', folder / 'seedlab'], check=True)
    home = root / '模拟用户 A'
    home.mkdir()
    data = home / 'Library/Application Support/Civ6SeedLab/seedlab-results'
    with service(folder, home) as api:
        catalog = api('catalog')
        assert len(catalog['maps']) == 17 and catalog.get('discoveryPort', 0) == 0
        base = dict(temperature=1, sea=3, resources=2, start=1, wonder=15, leader='T_ROOSEVELT', game=93300004)
        sample = dict(base, first=923783730, count=1)
        preview = api('preview', sample)
        assert preview['player'] == 4043 and len(preview['tiles']) == 6996
        assert len(preview['opponents']) == 11 and len(preview['cities']) == 18
        scan = complete(api, '', sample)
        assert scan['checkpoint'] == scan['hits'] == 1
        lookup = dict(base, games=3, keep='all', **{'seed-list': '923783730'})
        reverse = complete(api, 'reverse/', lookup)
        assert reverse['rowTotal'] == 3
    assert (data / 'seedlab.db').is_file() and {p.name for p in folder.iterdir()} == FILES
    # 模拟升级换目录：显式指定旧数据库，两种任务都要可恢复。
    moved = folder.rename(root / '新版本 2')
    with service(moved, root, data) as api:
        assert api('status')['jobId'] == scan['jobId']
        assert api('reverse/status')['jobId'] == reverse['jobId']
        assert len(api('reverse/results')['rows']) == 3
    print('通过：ZIP 文件清单、执行权限、签名、离线网页、开局预览、筛图、反查与升级恢复。')


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('打包验证不能关闭断言')
    with TemporaryDirectory(prefix='种子筛选器 测试-') as folder:
        test(Path(sys.argv[1]).resolve(), Path(folder))
