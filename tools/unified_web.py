"""统一开发入口：正式 C++ 服务和可选的统计服务共用一个浏览器页面。"""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import re
import subprocess
import threading
import webbrowser

from discovery_web import Dashboard, ROOT, server


@contextmanager
def unified(build, port, data=None, report=None, *, dashboard=None, stats_port=0, normal_data=None):
    build = build.resolve()
    cli = build / ('seedlab.exe' if os.name == 'nt' else 'seedlab')
    app = dashboard if dashboard is not None else Dashboard(build, data or build/'live', report or build/'dev-full-check')
    # 默认由系统分配统计端口。先等待本次 C++ 实例绑定成功，不能把旧进程认作自己的前端。
    with server(app, stats_port) as http:
        command = [cli, 'serve', '--port', str(port), '--discovery-port', str(http.server_port)]
        # 测试版不与正式版共享写入目录；用户显式指定时仍沿用原设置。
        env = os.environ.copy()
        if not env.get('SEEDLAB_DATA_DIR'):
            env['SEEDLAB_DATA_DIR'] = str(normal_data or ROOT/'seedlab-results'/'unified-dev')
        with subprocess.Popen(command, stdout=subprocess.PIPE, env=env) as child:
            thread = None
            try:
                match = re.search(rb'http://127\.0\.0\.1:\d+/', child.stdout.readline(2048))
                if not match:
                    raise RuntimeError('主服务启动失败，请检查端口、任务目录和构建版本')
                url = match.group().decode('ascii')
                http.ui_origin = url.rstrip('/')
                thread = threading.Thread(target=http.serve_forever, daemon=True)
                thread.start()
                yield url, http, child
            finally:
                if child.poll() is None:
                    child.terminate()
                if thread is not None:
                    http.shutdown()
                    thread.join()
                app.pause.set()
                if app.worker:
                    app.worker.join()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT/'build-unified')
    parser.add_argument('--port', default='auto', help='主页面端口，默认自动分配')
    parser.add_argument('--data', type=Path, help='统计任务目录，不要与其他进程共用写入')
    parser.add_argument('--report', type=Path, help='只读加载已完成的 dev-full 报告')
    parser.add_argument('--open', action='store_true')
    args = parser.parse_args()
    try:
        with unified(args.build, args.port, args.data, args.report) as (url, http, child):
            print(f'统一筛选：{url}  统计库：{http.app.data}  Ctrl+C 退出', flush=True)
            if args.open:
                webbrowser.open(url)
            while child.poll() is None:
                try:
                    child.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    pass
    except KeyboardInterrupt:
        pass
    except (OSError, RuntimeError, ValueError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
