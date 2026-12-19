"""通过已配对的系统 OpenSSH 部署计算端，两个方向只绑定回环地址。"""
from contextlib import contextmanager
import gzip
from ipaddress import IPv4Address, IPv4Network
import json
import os
from pathlib import Path
import re
import shlex
import subprocess

from worker import proof

HERE = Path(__file__).resolve().parent
NETWORKS = tuple(map(IPv4Network, ('10.0.0.0/8', '172.16.0.0/12', '192.168.0.0/16')))


def command(host, user, alias, port, reconnect=False):
    addr = IPv4Address(host)
    if not any(addr in net for net in NETWORKS):
        raise ValueError('请填写已配对的 Mac 的局域网 IPv4 地址')
    if not all(re.fullmatch(r'[a-zA-Z0-9_][a-zA-Z0-9_.-]*', s) for s in (user, alias or host)):
        raise ValueError('Mac 用户名或主机指纹别名无效')
    # 连接失败时不自动信任新主机。自动重连只用已有的 SSH 密钥，不循环询问密码。
    args = ['ssh', '-T', '-F', os.devnull, '-o', 'HostKeyAlias=' + (alias or host),
            '-o', 'StrictHostKeyChecking=yes', '-o', 'UpdateHostKeys=no', '-o', 'ExitOnForwardFailure=yes',
            '-o', 'NumberOfPasswordPrompts=1', '-o', 'ConnectTimeout=8', '-o', 'ServerAliveInterval=10',
            '-o', 'ServerAliveCountMax=3']
    if reconnect:
        args += ['-o', 'BatchMode=yes']
    install = (HERE/'install.py').read_text('utf8')
    return args + ['-R', f'127.0.0.1:{port}:127.0.0.1:{port}', f'{user}@{addr}',
                   'caffeinate -i python3 -B -u -c ' + shlex.quote(install)]


def packet(app, port):
    # 令牌只进入当前 SSH 管道，不写入命令行、环境变量、日志或安装目录。
    # 固定的可信运行库随工作端一起部署，统计方案本身始终是受限文本。
    libs = {name: (HERE.parents[1]/'tools'/name).read_text('utf8') for name in
            ('discovery_metrics.py','discovery_store.py','discovery_results.py')}
    data = dict(app.package, worker=(HERE/'worker.py').read_text('utf8'), libraries=libs)
    body = gzip.compress(json.dumps(data, ensure_ascii=False).encode())
    cfg = dict(port=port, engine=app.engine, token=app.token, proof=proof(app.probe))
    return f'{len(body)}\n'.encode() + body + json.dumps(cfg).encode() + b'\n'


@contextmanager
def tunnel(args, payload):
    with subprocess.Popen(args, stdin=subprocess.PIPE) as ssh:
        try:
            ssh.stdin.write(payload)
            ssh.stdin.flush()
            # 保持管道打开，断开时 Mac 端收到 EOF 主动退出。
            yield ssh
        finally:
            try:
                ssh.stdin.close()
                ssh.wait(timeout=3)
            except (OSError, subprocess.TimeoutExpired):
                if ssh.poll() is None:
                    ssh.terminate()
