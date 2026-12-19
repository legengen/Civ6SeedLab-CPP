"""从主工程启动分布式统计：Windows 提供统一网页并保存结果，一台 Mac 负责计算。"""
import argparse
from contextlib import closing, contextmanager
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import threading
import time
import webbrowser

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT/'tools'))

import connect
from coordinator import StreamDashboard, ingress
from insights import Cache
from unified_web import unified


@contextmanager
def distributed(build, data, *, port='auto', stats_port=0, worker_port=0, reserve=20 * 2**30, defaults=None):
    data = data.resolve()
    data.mkdir(parents=True, exist_ok=True)
    # 不依赖端口互斥；即便使用了不同端口，两个调度器也不能共用一个任务目录。
    with closing(sqlite3.connect(data/'coordinator.lock', timeout=0)) as guard:
        try:
            guard.execute('BEGIN EXCLUSIVE')
        except sqlite3.OperationalError as exc:
            raise ValueError('统计目录已被占用，请关闭另一实例或更换 --data') from exc
        app = StreamDashboard(build.resolve(), data, reserve, defaults)
        app.insights = Cache(data/'analysis')
        with ingress(app, worker_port) as receiver:
            thread = threading.Thread(target=receiver.serve_forever, daemon=True)
            thread.start()
            try:
                with unified(build, port, dashboard=app, stats_port=stats_port, normal_data=data/'normal') as ui:
                    yield (*ui, receiver.server_port)
            finally:
                receiver.shutdown()
                thread.join()
                with app.lock:
                    if app.active:
                        app._finish()
                app.insights.close()


def supervise(child, app, worker_port, node):
    if node:
        args = connect.command(node['host'], node['user'], node.get('alias'), worker_port, node['reconnect'])
        payload = connect.packet(app, worker_port)
        while child.poll() is None:
            print('正在连接 Mac，请核对 SSH 提示…', flush=True)
            try:
                with connect.tunnel(args, payload) as ssh:
                    while child.poll() is None and ssh.poll() is None:
                        time.sleep(.5)
            except OSError as exc:
                print(f'SSH 连接失败：{exc}', file=sys.stderr)
            finally:
                app.disconnected()
            if child.poll() is not None:
                return
            if not node['reconnect']:
                print('Mac 已断开，网页仍可查询。重新启动分布式入口后可继续统计。', flush=True)
                break
            print('Mac 已断开，15 秒后使用 SSH 密钥重连。', flush=True)
            for _ in range(15):
                if child.poll() is not None:
                    return
                time.sleep(1)
    while child.poll() is None:
        time.sleep(.5)


def settings(args):
    if args.server_only:
        return None
    path = args.config or HERE/'config.local.json'
    local = json.loads(path.read_text('utf-8-sig')) if args.config or path.is_file() else {}
    if not isinstance(local, dict) or local.keys() - {'host', 'user', 'alias', 'reconnect'}:
        raise ValueError('连接配置只接受 host、user、alias、reconnect，不要填写密码或令牌')
    node = dict({'user': 'mac', 'reconnect': False}, **local)
    for key in ('host', 'user', 'alias', 'reconnect'):
        if getattr(args, key) is not None:
            node[key] = getattr(args, key)
    if not node.get('host'):
        raise ValueError('请设置 --host 或 config.local.json；仅查看历史记录可使用 --server-only')
    if not all(isinstance(node.get(k, ''), str) for k in ('host', 'user', 'alias')) or type(node['reconnect']) is not bool:
        raise ValueError('host、user、alias 应为字符串，reconnect 应为布尔值')
    return node


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT/'build-distributed', help='包含探针和计算包的构建目录')
    parser.add_argument('--data', type=Path, default=ROOT/'seedlab-results'/'distributed', help='Windows 统计库目录')
    parser.add_argument('--defaults', type=Path, help='可选的新建任务默认配置 JSON')
    parser.add_argument('--port', default='17247', help='主页面端口或 auto')
    parser.add_argument('--stats-port', type=int, default=17248, help='统计页面端口，0 表示自动分配')
    parser.add_argument('--worker-port', type=int, default=17249, help='两端隧道端口，0 表示由 Windows 自动分配')
    parser.add_argument('--reserve-gib', type=int, default=20, help='Windows 磁盘保护阈值，至少 2 GiB')
    parser.add_argument('--config', type=Path, help='Mac 连接配置，默认读取同目录的 config.local.json')
    parser.add_argument('--host', help='已配对的 Mac 局域网 IPv4 地址')
    parser.add_argument('--user', help='Mac 用户名，默认 mac')
    parser.add_argument('--alias', help='已核验并记录在 known_hosts 中的 SSH 主机别名')
    parser.add_argument('--reconnect', action=argparse.BooleanOptionalAction, help='仅使用 SSH 密钥，断线后自动重连')
    parser.add_argument('--server-only', action='store_true', help='仅查看已保存的统计，不连接 Mac')
    parser.add_argument('--open', action='store_true', help='打开统一网页')
    args = parser.parse_args()
    try:
        if args.reserve_gib < 2 or not all(0 <= p <= 65535 for p in (args.stats_port, args.worker_port)):
            raise ValueError('磁盘保护阈值至少 2 GiB；统计和隧道端口范围为 0 到 65535')
        node = settings(args)
        defaults = json.loads(args.defaults.read_text('utf-8-sig')) if args.defaults else None
        with distributed(args.build, args.data, port=args.port, stats_port=args.stats_port,
                         worker_port=args.worker_port, reserve=args.reserve_gib * 2**30,
                         defaults=defaults) as (url, http, child, worker_port):
            print(f'统一筛选：{url}  统计：http://127.0.0.1:{http.server_port}/\n'
                  f'Windows 统计库：{http.app.data}  引擎：{http.app.engine[:10]}  Ctrl+C 退出', flush=True)
            if args.open:
                webbrowser.open(url)
            supervise(child, http.app, worker_port, node)
            if child.returncode:
                raise RuntimeError(f'主页面服务异常退出：{child.returncode}')
    except KeyboardInterrupt:
        pass
    except (OSError, ValueError, RuntimeError, sqlite3.Error, subprocess.SubprocessError) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
