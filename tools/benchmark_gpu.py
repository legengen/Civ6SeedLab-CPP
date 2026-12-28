"""交替运行旧 CPU 包和新 GPU 包；按进程墙钟计时，逐字节核对 CSV，拒绝静默回退。"""
import argparse
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter, sleep
from urllib.parse import urlencode
from urllib.request import build_opener, ProxyHandler


def cli(exe, backend, params, folder):
    target = folder / 'hits.csv'
    command = [exe, 'scan']
    if backend == 'gpu':  # 老 CPU 包没有 --backend 参数
        command += ['--backend', 'gpu']
    for key, value in params.items():
        command.extend(['--' + key, str(value)])
    begin = perf_counter()
    process = subprocess.run([*command, '--csv', target], capture_output=True)
    elapsed = perf_counter() - begin
    log = process.stderr.decode('utf-8', errors='replace')
    if process.returncode or (backend == 'gpu' and not re.search(r'(?:CUDA|Metal): ', log)):
        raise RuntimeError(f'后端启动或扫描失败：{log}')
    return elapsed, target.read_bytes()


def web(exe, backend, params, folder):
    # 每轮独立进程和任务库。记录从启动、SQLite 持久化到全量 CSV 下载完成的时间。
    env = dict(os.environ, SEEDLAB_DATA_DIR=str(folder))
    client = build_opener(ProxyHandler({}))
    begin = perf_counter()
    with subprocess.Popen([exe, 'serve', '--port', 'auto'], cwd=folder, env=env,
                          stdout=subprocess.PIPE, stderr=sys.stderr) as app:
        try:
            for line in app.stdout:
                found = re.search(rb'http://127\.0\.0\.1:\d+/', line)
                if found:
                    break
            else:
                raise RuntimeError('本机服务启动失败')
            url = found[0].decode('ascii') + 'api/'

            def request(route, body=None):
                with client.open(url + route, data=body, timeout=30) as response:
                    return response.read()

            job = json.loads(request('scan?backend=' + backend, urlencode(params).encode()))
            while True:
                state = json.loads(request('status'))
                if state.get('error') or state['jobId'] != job['jobId']:
                    raise RuntimeError(f'扫描异常：{state.get("error")}')
                if state['finished']:
                    break
                if perf_counter() - begin > 600:
                    raise TimeoutError('网页扫描超时')
                sleep(0.01)
            if state['backend'] != backend or state['checkpoint'] != params['count']:
                raise RuntimeError(f'后端或断点不符：{state["backend"]}，{state.get("backendDetail")}')
            payload = request('download')
            return perf_counter() - begin, payload
        finally:
            if app.poll() is None:
                app.terminate()
                try:
                    app.wait(5)
                except subprocess.TimeoutExpired:
                    app.kill()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cpu', type=Path, help='对照版 seedlab')
    parser.add_argument('gpu', type=Path, help='实验版 seedlab，不是开发探针')
    parser.add_argument('--map', default='lakes', help='地图脚本键')
    parser.add_argument('--size', type=int, choices=range(6), default=5, help='地图尺寸编号')
    parser.add_argument('--web', action='store_true', help='改测真实服务和任务库')
    parser.add_argument('--first', type=int, default=190000)
    parser.add_argument('--count', type=int, default=32768)
    parser.add_argument('--threads', type=int, default=10)
    parser.add_argument('--rounds', type=int, default=3)
    args = parser.parse_args()
    if min(args.count, args.threads, args.rounds) < 1:
        parser.error('张数、线程和轮数必须为正')
    params = dict(map=args.map, size=args.size, first=args.first, count=args.count, threads=args.threads,
                  wonder=45, leader='TOMYRIS', game=93300000, ai=(1, 3, 5, 7, 9, 11)[args.size],
                  minors=(3, 6, 9, 12, 15, 18)[args.size],
                  around='start', horses=10, radius=10, **{'max-distance': 6})
    run = web if args.web else cli
    reference = None
    rows = []
    for i in range(args.rounds):
        for backend in (('cpu', 'gpu') if i % 2 == 0 else ('gpu', 'cpu')):
            with TemporaryDirectory(prefix='seedlab-bench-') as tmp:
                elapsed, payload = run(getattr(args, backend).resolve(strict=True), backend, params, Path(tmp))
            if reference is None:
                reference = payload
                hits = sum(1 for _ in csv.reader(io.StringIO(payload.decode('utf-8-sig')))) - 1
                if hits < 1:
                    raise RuntimeError('本次没有命中，无法核对命中行')
            if payload != reference:
                raise RuntimeError(f'第 {i+1} 轮 {backend} 输出与基线逐字节不一致')
            row = dict(round=i + 1, backend=backend, seconds=round(elapsed, 6),
                       maps_per_second=round(args.count / elapsed, 2))
            rows.append(row)
            print(row, file=sys.stderr, flush=True)
    rates = {key: median(row['maps_per_second'] for row in rows if row['backend'] == key)
             for key in ('cpu', 'gpu')}
    print(json.dumps(dict(mode=run.__name__, params=params, hits=hits, bytes=len(reference),
                          sha256=hashlib.sha256(reference).hexdigest(), identical=True,
                          runs=rows, median=rates, speedup=round(rates['gpu']/rates['cpu'], 4)), indent=2))


if __name__ == '__main__':
    main()
