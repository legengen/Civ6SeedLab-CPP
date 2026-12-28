"""标准十马端到端基准：交替运行两版、隔离缓存、逐字节对照 CSV，拒绝静默回退。"""
import argparse
import csv
import hashlib
import io
import json
import os
import platform
from datetime import datetime, timezone
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
from tempfile import TemporaryDirectory
from time import perf_counter, sleep
from urllib.parse import urlencode
from urllib.request import build_opener, ProxyHandler


def cli(exe, backend, params, folder, env):
    target = folder / 'hits.csv'
    command = [exe, 'scan']
    if backend == 'gpu':  # 老 CPU 包没有 --backend 参数
        command += ['--backend', 'gpu']
    for key, value in params.items():
        command.extend(['--' + key, str(value)])
    begin = perf_counter()
    process = subprocess.run([*command, '--csv', target], capture_output=True, env=env, timeout=900)
    elapsed = perf_counter() - begin
    log = process.stderr.decode('utf-8', errors='replace')
    name = re.search(r'(CUDA|Metal): ([^\r\n]+)', log)
    if process.returncode or (backend == 'gpu') != bool(name):
        raise RuntimeError(f'后端与 {backend} 不符或扫描失败：{log}')
    complete = re.search(r'完成，扫描 (\d+)/(\d+)，命中 (\d+)，([0-9.eE+\-]+) 张/秒', log)
    if not complete or any(int(complete[i]) != params['count'] for i in (1, 2)):
        raise RuntimeError(f'未完成整个区间：{log}')
    cache = re.search(r'CUDA cache: (\w+)', log)
    return elapsed, target.read_bytes(), dict(device=name[0] if name else 'cpu',
        program_cache=cache[1] if cache else 'unreported', scan_rate=float(complete[4]),
        reported_hits=int(complete[3]))


def web(exe, backend, params, folder, env):
    # 每轮独立进程和任务库。记录从启动、SQLite 持久化到全量 CSV 下载完成的时间。
    env = dict(env, SEEDLAB_DATA_DIR=str(folder))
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
            if (state['backend'] != backend or state['backendRequested'] != backend or
                    state['checkpoint'] != params['count'] or state['total'] != params['count'] or
                    state['safeRows'] != state['rowTotal']):
                raise RuntimeError(f'后端或断点不符：{state["backend"]}，{state.get("backendDetail")}')
            payload = request('download')
            return perf_counter() - begin, payload, dict(device=state.get('backendDetail') or backend,
                                                        reported_hits=state['hits'])
        finally:
            if app.poll() is None:
                app.terminate()
                try:
                    app.wait(5)
                except subprocess.TimeoutExpired:
                    app.kill()


# 公开基准统一种子、档位、目标和输出；单图自定义区间不得混进标准六图表。
# Windows 实验机的进阶目标（张/秒）只用于显式验收，不作为跨电脑的通用下限。
WINDOWS_TARGETS = dict(lakes=15000, pangaea=15000, islandplates=16000,
                       inlandsea=17000, continents=10000, terra=7000)
SUITE = tuple(WINDOWS_TARGETS)
REFERENCE = Path(__file__).resolve().parents[1] / 'docs' / 'benchmark-gpu-maps.json'
TASK = 'tomyris-horses-v1'


def schedule(rounds, separate_first, check_cpu):
    if check_cpu:
        yield 'baseline', 'verify', 0
    pair = ('baseline', 'candidate')
    if separate_first:
        for side in pair:
            yield side, 'first', 0
    for i in range(rounds):
        for side in (pair if i % 2 == 0 else reversed(pair)):
            yield side, 'measure', i + 1


def parameters(name, size, first, count, threads):
    return dict(map=name, size=size, first=first, count=count, threads=threads,
                temperature=3, age=1, rainfall=3, sea=2, resources=3, start=3, ley=1,
                wonder=45, leader='TOMYRIS', game=93300000, ai=(1, 3, 5, 7, 9, 11)[size],
                minors=(3, 6, 9, 12, 15, 18)[size], around='start', horses=10, radius=10,
                **{'max-distance': 6})


def identify(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def machine():
    cpu = platform.processor()
    if os.name == 'nt':
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as key:
            cpu = winreg.QueryValueEx(key, 'ProcessorNameString')[0].strip()
    return dict(os=platform.platform(), cpu=cpu, logical_cpu=os.cpu_count(), arch=platform.machine())


def gpu_snapshot():
    # 只在计时区间外采样。显卡忙时不丢弃慢轮；不支持的字段保留为空。
    def number(field):
        return int(field) if field.isdecimal() else None
    try:
        fields = 'name,driver_version,memory.total,temperature.gpu,utilization.gpu'
        proc = subprocess.run(['nvidia-smi', '--query-gpu=' + fields, '--format=csv,noheader,nounits'],
                              capture_output=True, timeout=5, check=True)
        return [dict(name=name, driver=driver, memory_mib=number(size), temperature_c=number(temp),
                     utilization_pct=number(load)) for name, driver, size, temp, load in
                csv.reader(proc.stdout.decode('utf-8').splitlines(), skipinitialspace=True)]
    except (OSError, ValueError, subprocess.SubprocessError, csv.Error):
        return []


def quiet(snapshot):
    # 保守处理多显卡：不能确定实际设备前，要求所有可见卡均有读数且不高于 10%。
    return bool(snapshot) and all(g['utilization_pct'] is not None and g['utilization_pct'] <= 10
                                  for g in snapshot)


def windows_acceptance(cases):
    checks = {}
    for name, goal in WINDOWS_TARGETS.items():
        case = cases[name]
        actual = case['summary']['candidate']['median']
        checks[name] = dict(target=goal, measured=actual, reached=actual >= goal,
                            quiet=quiet(case['gpu_before']))
    return dict(passed=all(c['reached'] and c['quiet'] for c in checks.values()), cases=checks)


def summarize(rows):
    measured = [row for row in rows if row['phase'] == 'measure']
    rates = [row['maps_per_second'] for row in measured]
    mid = median(rates)
    summary = dict(median=mid, minimum=min(rates), maximum=max(rates),
                   mad=round(median(abs(x - mid) for x in rates), 2))
    if all('scan_rate' in row for row in measured):
        summary['median_scan_rate'] = median(row['scan_rate'] for row in measured)
    first = next((r for r in rows if r['phase'] == 'first'), None)
    if first:
        summary.update(first_seconds=first['seconds'], first_rate=first['maps_per_second'])
    return summary


def check_reference(name, case, reference):
    # 两个程序有可能同时出错；正式 CLI 组还必须与已归档的游戏参数、命中及字节摘要吻合。
    expected = reference[name]
    if (any(case[key] != expected[key] for key in ('hits', 'bytes', 'sha256')) or
            any(case['params'][key] != value for key, value in expected['params'].items())):
        raise RuntimeError(f'{name} 与 v1 归档不同，请先检查参数与 CSV 差异')


def print_summary(cases):
    print('脚本  命中  对照中位  待测中位  待测MAD  倍率  待测首次秒  待测扫描中位（张/秒）', file=sys.stderr)
    for name, case in cases.items():
        a, b = case['summary']['baseline'], case['summary']['candidate']
        print(name, case['hits'], round(a['median'], 2), round(b['median'], 2), b['mad'], case['speedup'],
              b.get('first_seconds', '-'), b.get('median_scan_rate', '-'), file=sys.stderr)


def benchmark(params, paths, modes, run, rounds, separate_first, check_cpu):
    rows = []
    reference = None
    with TemporaryDirectory(prefix='seedlab-pair-') as tmp:
        root = Path(tmp)
        # 保持两版缓存物理隔离。首轮从空应用缓存开始，不清空系统驱动缓存。
        def sample(side, phase, number):
            nonlocal reference
            mode = 'cpu' if phase == 'verify' else modes[side]
            env = dict(os.environ, SEEDLAB_CUDA_CACHE_DIR=str(root / side))
            with TemporaryDirectory(dir=root) as work:
                seconds, payload, extra = run(paths[side], mode, params, Path(work), env)
            hits = sum(1 for _ in csv.reader(io.StringIO(payload.decode('utf-8-sig')))) - 1
            if hits < 1 or hits > params['count'] or hits != extra['reported_hits']:
                raise RuntimeError(f'{params["map"]} 无有效命中或 CSV 行数与报告不符：{hits}')
            if reference is None:
                reference = payload
            if reference != payload:
                raise RuntimeError(f'{params["map"]} {side}/{mode} 第 {number} 轮 CSV 与对照不符')
            # 保留原始精度，避免 14999.999 这类临界读数在验收前被四舍五入成达标。
            row = dict(phase=phase, round=number, side=side, backend=mode, seconds=seconds,
                       maps_per_second=params['count'] / seconds, **extra)
            rows.append(row)
            print(params['map'], row, file=sys.stderr, flush=True)

        for side, phase, number in schedule(rounds, separate_first, check_cpu):
            sample(side, phase, number)
    summary = {side: summarize([r for r in rows if r['side'] == side]) for side in paths}
    return dict(params=params, hits=rows[0]['reported_hits'], bytes=len(reference),
                sha256=hashlib.sha256(reference).hexdigest(), identical=True, runs=rows, summary=summary,
                speedup=round(summary['candidate']['median'] / summary['baseline']['median'], 4))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path, help='对照程序，默认纯 CPU')
    parser.add_argument('candidate', type=Path, help='待测程序，默认强制 GPU')
    parser.add_argument('--baseline-backend', choices=('cpu', 'gpu'), default='cpu')
    parser.add_argument('--candidate-backend', choices=('cpu', 'gpu'), default='gpu')
    parser.add_argument('--baseline-id', default='', help='对照版本，例如提交短号')
    parser.add_argument('--candidate-id', default='', help='待测版本，例如提交短号')
    parser.add_argument('--out', type=Path, help='另存 JSON，不覆盖已有文件')
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--map', default='lakes', help='单图脚本键')
    group.add_argument('--suite', action='store_true', help='六图标准组，强制单独记录首次启动与 CPU 校验')
    parser.add_argument('--size', type=int, choices=range(6), default=5)
    parser.add_argument('--web', action='store_true', help='改测真实服务和任务库')
    parser.add_argument('--windows-gate', action='store_true',
                        help='配合 --suite 验收 Windows CUDA 六图目标；测前显卡忙时不启动')
    parser.add_argument('--first', type=int, default=190000)
    parser.add_argument('--count', type=int, default=32768)
    standard_threads = 16 if os.name == 'nt' else 10
    parser.add_argument('--threads', type=int, default=standard_threads)
    parser.add_argument('--rounds', type=int, default=3)
    parser.add_argument('--split-startup', action='store_true', help='首对独立于中位数统计')
    parser.add_argument('--verify-cpu', action='store_true', help='另用旧版纯 CPU 对照，不参与计时汇总')
    args = parser.parse_args()
    if min(args.count, args.threads, args.rounds) < 1:
        parser.error('张数、线程和轮数必须为正')
    if args.suite and ((args.size, args.first, args.count) != (5, 190000, 32768) or
                       args.rounds < 3 or args.threads != standard_threads):
        parser.error(f'标准组固定巨大、190000 起 32768 张、{standard_threads} 线程，至少 3 对测量')
    if args.windows_gate and (not args.suite or args.web or os.name != 'nt' or args.candidate_backend != 'gpu'):
        parser.error('--windows-gate 仅适用于 Windows CLI 的 --suite 且待测端必须为 GPU')
    if args.out and args.out.exists():
        parser.error('输出已存在')
    run = web if args.web else cli
    paths = {s: getattr(args, s).resolve(strict=True) for s in ('baseline', 'candidate')}
    modes = {s: getattr(args, s + '_backend') for s in paths}
    binaries = {s: dict(id=getattr(args, s + '_id'), sha256=identify(path), backend=modes[s])
                for s, path in paths.items()}
    result = dict(schema=2, task=TASK, mode=run.__name__, suite=args.suite,
                  utc=datetime.now(timezone.utc).isoformat(), machine=machine(), binaries=binaries,
                  timing='service_to_download_seconds' if args.web else 'process_wall_seconds',
                  rounds=args.rounds, cases={})
    watch_gpu = os.name == 'nt' and 'gpu' in modes.values()
    if args.suite and not args.web:
        reference = json.loads(REFERENCE.read_text(encoding='utf-8'))['cases']
        result['reference'] = REFERENCE.name
    for name in (SUITE if args.suite else [args.map]):
        if watch_gpu:
            # 上一个进程刚退出时，驱动统计窗口仍可能含有它的负载。各图等待相同时间。
            if args.suite:
                sleep(1.2)
            before = gpu_snapshot()
            print(name, '测前显卡快照', before, file=sys.stderr, flush=True)
            if args.windows_gate and not result['cases'] and not quiet(before):
                parser.error('显卡占用率超过 10% 或无法读取，未启动测速。仅观察可去掉 --windows-gate')
        params = parameters(name, args.size, args.first, args.count, args.threads)
        result['cases'][name] = benchmark(params, paths, modes, run, args.rounds,
                                          args.suite or args.split_startup, args.suite or args.verify_cpu)
        if watch_gpu:
            result['cases'][name]['gpu_before'] = before
        if args.suite and not args.web:
            check_reference(name, result['cases'][name], reference)
    if any(identify(path) != binaries[s]['sha256'] for s, path in paths.items()):
        raise RuntimeError('测试期间程序已变化，本轮无效')
    if args.windows_gate:
        result['acceptance'] = windows_acceptance(result['cases'])
    text = json.dumps(result, ensure_ascii=False, indent=2)
    if args.out:
        with args.out.open('x', encoding='utf-8', newline='\n') as out:
            out.write(text + '\n')
    print_summary(result['cases'])
    print(text)
    if args.windows_gate and not result['acceptance']['passed']:
        raise SystemExit('验收未通过：存在未达到端到端目标或测前显卡非空闲的地图，完整数据已保留')


if __name__ == '__main__':
    main()
