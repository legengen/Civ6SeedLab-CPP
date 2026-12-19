"""神图探索开发入口：默认 dev-full，先验证再批测，所有输入与输出独立于网页任务库。"""
import argparse
from contextlib import closing
from datetime import datetime
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import sqlite3
from statistics import median
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
import native_validation as native
from discovery_store import (BOARDS, FIELDS, VERSION, Job, check_probe, checkpoint, compact,
                             database, run, signature)
from discovery_profiles import SCRIPTS, jobs, matrix_size, plan, probe_scripts, settings, total
from discovery_report import analyze, write_report

ROOT = Path(__file__).resolve().parents[1]
SNAPSHOTS = {'lakes': 'regression-lakes', 'pangaea': 'regression-pangaea',
             'small-sizes': 'verified', 'small-limits': 'bounds',
             'highlands': 'ref-highlands', 'wetlands': 'ref-wetlands', 'expansion-extra': 'ref-extra'}
TESTS = {'engine', 'cli', 'plan', 'reverse', 'server', 'persistence', 'native_compare',
         'discovery_metrics', 'discovery_pipeline', 'discovery_web', 'unified_web'}


def binary(build, name):
    return build / (name + ('.exe' if os.name == 'nt' else ''))


def tool_version(probe):
    sources = [probe, Path(__file__), Path(__file__).with_name('discovery_store.py'),
               Path(__file__).with_name('discovery_profiles.py')]
    return {p.name: sha256(p.read_bytes()).hexdigest() for p in sources}


def manifest(build, spec, threads, block):
    try:
        revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, stderr=subprocess.DEVNULL).decode().strip()
    except (OSError, subprocess.CalledProcessError):
        revision = 'unknown'
    cache = build / 'CMakeCache.txt'
    flags = ('CMAKE_BUILD_TYPE:', 'CMAKE_CXX_COMPILER:', 'CMAKE_CXX_FLAGS:', 'CMAKE_CXX_FLAGS_RELEASE:')
    build_info = [line for line in cache.read_text(encoding='utf-8').splitlines() if line.startswith(flags)] if cache.exists() else []
    core = {'plan': spec, 'tools': tool_version(binary(build, 'discovery_probe')), 'version': VERSION}
    return {**core, 'digest': signature(core), 'level': 'dev-full', 'revision': revision,
            'build': build_info, 'system': platform.platform(), 'cpu': platform.processor(),
            'logicalCores': os.cpu_count(), 'threads': threads, 'block': block,
            'fields': FIELDS, 'boards': BOARDS, 'planned': total(spec)}


def regression(build, out, failures):
    # 不是只看 ctest 进程成功；没有找到 Node/Python 造成的未注册项也必须报告。
    cmd = ['ctest', '--test-dir', str(build), '-C', 'Release']
    listing = json.loads(subprocess.check_output(cmd + ['--show-only=json-v1']))
    present = {test['name'] for test in listing['tests']}
    missing = sorted(TESTS - present)
    proc = subprocess.run(cmd + ['--output-on-failure', '--no-tests=error', '-j', '2'],
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out/'ctest.log').write_bytes(proc.stdout)
    if missing:
        failures.append({'stage': 'ctest', 'missing': missing})
    if proc.returncode:
        failures.append({'stage': 'ctest', 'code': proc.returncode, 'log': 'ctest.log'})
    state = '失败' if proc.returncode else '缺失' if missing else '通过'
    return {'status': state, 'detail': f'已注册 {len(present & TESTS)}/{len(TESTS)} 项，详见 ctest.log',
            'missing': missing, 'independentMaps': 6 * len(SCRIPTS) + 2 if state == '通过' else None}


def snapshots(build, folder, failures):
    probe = binary(build, 'native_probe')
    ok = missing = bad = 0
    # 旧参考目录不要求补齐扩展包。显式放入新版样本目录后，该组必须完整通过。
    groups = SNAPSHOTS.copy()
    for group in ('atlas', 'atlas-extra', 'atlas-random', 'atlas-holdout'):
        if (folder/group).is_dir() or (folder/f'ref-{group}').is_dir():
            groups[group] = f'ref-{group}'
    for group, legacy in groups.items():
        for case in json.loads((ROOT/'tests/native'/f'{group}.json').read_bytes()):
            name = native.validate(case)+'.json'
            candidates = [folder / parent / name for parent in (group, legacy, '')]
            source = next((f for f in candidates if f.is_file()), None)
            record = {'stage': 'native', 'group': group, 'case': case, 'snapshot': name}
            if not source or not probe.is_file():
                missing += 1
                failures.append(dict(record, missing='参考快照' if not source else 'native_probe'))
                continue
            try:
                ref = json.loads(source.read_bytes())
                native.check_snapshot(case, ref)
                cpp = native.execute([probe], native.probe_input(case))
                diff = native.compare(case, ref['layers'], cpp)
                if diff['ok']:
                    ok += 1
                    continue
                failures.append(dict(record, **diff))
            except (KeyError, TypeError, ValueError, OSError, RuntimeError, subprocess.SubprocessError) as exc:
                failures.append(dict(record, error=str(exc)))
            bad += 1
    return {'status': '失败' if bad else '缺失' if missing else '通过', 'ok': ok, 'missing': missing, 'bad': bad,
            'detail': f'历史参考重放 {ok}/{ok+bad+missing}，缺失 {missing}，差异或异常 {bad}'}


def performance(probe, threads, block):
    # 同一批固定输入，重复三轮；每轮先在独立目录中预热，性能行绝不进入主样本库。
    labels = ('地形与奇观', '天然资源', '全图指标', '候选直方图', '校验、传输与 SQLite')
    cfg = (0, 5, 3, 1, 3, 2, 3, 3, 1)
    def work():
        return (Job(i, 20000+i, cfg) for i in range(128))
    results = []
    checksums = []
    for stage, name in enumerate(labels):
        samples = []
        for repeat in range(4):
            with tempfile.TemporaryDirectory(prefix='discovery-bench-') as tmp:
                if stage < 4:
                    stats = run(probe, work, threads, block, stage=stage)
                    stats['dbBytes'] = 0
                else:
                    path = Path(tmp)/'bench.db'
                    with closing(database(path, 'bench')) as db:
                        stats = run(probe, work, threads, block, db)
                    stats['dbBytes'] = path.stat().st_size
                if stats['failures'] or not stats['peakBytes']:
                    raise RuntimeError(f'{name} 性能对照失败或峰值内存不可用')
                if stage >= 2:
                    checksums.append(stats['checksum'])
                if repeat:
                    samples.append(stats)
        seconds = [x['seconds'] for x in samples]
        results.append({'name': name, 'warmups': 1, 'samples': samples, 'seconds': median(seconds),
                        'spreadSeconds': max(seconds)-min(seconds), 'rate': samples[0]['inputs']/median(seconds),
                        'centersPerSecond': samples[0]['centers']/median(seconds),
                        'peakBytes': max(x['peakBytes'] for x in samples), 'dbBytes': samples[-1]['dbBytes']})
    if len(set(checksums)) != 1:
        raise RuntimeError('性能对照切换统计或持久化后指标校验和不同')
    return results


def report_data(db, result, failures, top, spec):
    result['completed'] = checkpoint(db)
    result['discovery'] = data = analyze(db, top)
    for seq, profile, seed, error in db.execute('SELECT seq,profile,seed,error FROM maps WHERE error IS NOT NULL ORDER BY seq'):
        failures.append({'stage': 'metrics', 'seq': seq, 'seed': seed, 'settings': settings(profile),
                         'error': error, 'replay': f'--replay-seq {seq}'})
    complete = result['completed'] == result['planned']
    matrix = matrix_size(spec)
    if complete and (data['matrixProfiles'] != matrix or data['matrixInputs'] != matrix or
                     len(data['groups']) != len(spec['fixed']) or any(
                         sum(g['stats'][f] for f in ('valid','failed','duplicates')) != spec['count']
                         for g in data['groups'].values())):
        raise RuntimeError('配置矩阵或连续批测缺项')
    return {'status': '失败' if data['failed'] else '通过' if complete else '未完成',
            'detail': f'有效 {data["valid"]}，故意重复 {data["duplicates"]}，失败 {data["failed"]}，'
                      f'矩阵配置 {data["matrixProfiles"]}/{matrix}'}


def read_manifest(out):
    meta = json.loads((out/'manifest.json').read_bytes())
    if meta['version'] != VERSION:
        raise ValueError('指标版本不同，请使用原版工具查看旧报告或创建新报告')
    if (signature({key: meta[key] for key in ('plan','tools','version')}) != meta['digest'] or
            meta['planned'] != total(meta['plan'])):
        raise ValueError('测试清单签名或输入数量不匹配')
    return meta


def existing(args, out, build, meta):
    if args.replay_seq is not None:
        seq = args.replay_seq
        if not 0 <= seq < meta['planned']:
            raise ValueError('重放序号超出清单')
        # 如果差异发生于矩阵中部，从该地形的首个资源层开始还原缓存上下文。
        job = next(jobs(meta['plan'], seq-seq%18 if seq < matrix_size(meta['plan']) else seq))
        probe = binary(build, 'discovery_probe')
        prefix = seq - job.seq
        lines = subprocess.check_output([probe, '1', '1', '4'], input=job.line()).splitlines()
        actual = json.loads(lines[prefix])
        print(compact({'seq': seq, 'settings': settings(job.key(prefix)), 'seed': job.seed, 'result': actual}))
        return int('error' in actual)
    with closing(sqlite3.connect((out/'discovery.db').as_uri()+'?mode=ro',uri=True)) as db:
        if db.execute('SELECT digest FROM checkpoint').fetchone()[0] != meta['digest']:
            raise ValueError('清单与报告库不匹配')
        result = json.loads((out/'summary.json').read_bytes())
        if result['completed'] != checkpoint(db) or result['digest'] != meta['digest']:
            raise ValueError('上次报告不对应当前断点，请先完成续跑')
        failures = [json.loads(line) for line in (out/'failures.jsonl').read_bytes().splitlines()]
        result['discovery'] = analyze(db, args.top)
    dest = out / f'top-{args.top}'
    dest.mkdir(exist_ok=True)
    write_report(dest, result, failures)
    print(f'已重排：{dest / "summary.md"}')
    return result['exit']


def execute(args):
    build = args.build.resolve()
    out = args.out.resolve() if args.out else build / datetime.now().strftime('dev-full-%Y%m%d-%H%M%S-%f')
    probe = binary(build, 'discovery_probe')
    if not args.report_only:
        check_probe(probe)
    if args.resume or args.report_only or args.replay_seq is not None:
        meta = read_manifest(out)
        if not args.resume:
            return existing(args, out, build, meta)
        if meta['tools'] != tool_version(probe):
            raise ValueError('测试程序或指标版本已变化，请另建测试目录')
        if not (out/'discovery.db').is_file():
            raise ValueError('缺少恢复所需的独立测试库')
    else:
        if len(probe_scripts(probe)) != len(SCRIPTS):
            raise ValueError(f'完整测试需要支持 {len(SCRIPTS)} 种地图的探针，请重新构建')
        spec = plan(args.first or 0, args.count or 1024, args.seed_list)
        meta = manifest(build, spec, args.threads, args.block)
        out.mkdir(parents=True, exist_ok=False)
        (out/'manifest.json').write_text(json.dumps(meta,ensure_ascii=False,indent=2)+'\n',encoding='utf-8')
    spec = meta['plan']
    result = {'level':'dev-full', 'digest':meta['digest'], 'planned':meta['planned'], 'completed':0,
              'checks':{}, 'threads':args.threads, 'block':args.block}
    failures = []
    print(f'dev-full：{meta["planned"]:,} 个输入，独立目录 {out}', flush=True)
    stage = '初始化'
    try:
        with closing(database(out/'discovery.db', meta['digest'])) as db:
            result['completed'] = offset = checkpoint(db)
            stage = '回归与独立复算'
            result['checks'][stage] = regression(build, out, failures)
            # 缓存一致性等基础验证失败时不能继续当作有效基准。
            if result['checks'][stage]['status'] == '失败':
                raise RuntimeError('基础回归失败，停止批测，请检查 ctest.log')
            stage = '参考快照'
            result['checks'][stage] = snapshots(build, args.references.resolve(), failures)
            print(result['checks'][stage]['detail'], flush=True)
            stage = '全量计算'
            last = time.monotonic()
            def progress(n):
                nonlocal last
                if time.monotonic()-last >= 2:
                    print(f'已提交 {n:,} / {meta["planned"]:,}', flush=True)
                    last = time.monotonic()
            try:
                result['scan'] = run(probe, lambda: jobs(spec, offset), args.threads, args.block, db, progress=progress)
            finally:
                result['completed'] = checkpoint(db)
            result['checks'][stage] = report_data(db, result, failures, args.top, spec)
            stage = '性能对照'
            result['benchmark'] = performance(probe, args.threads, args.block)
            result['checks'][stage] = {'status':'通过', 'detail':'同批 128 张，5 个终点，各预热 1 轮、计时 3 轮'}
    except KeyboardInterrupt:
        result['checks'][stage] = {'status':'未完成', 'detail':'主动中断，使用 --out 原目录 --resume 恢复'}
    except Exception as exc:
        failures.append({'stage':stage,'error':str(exc)})
        result['checks'][stage] = {'status':'失败','detail':str(exc)}
    for name in ('回归与独立复算','参考快照','全量计算','性能对照'):
        result['checks'].setdefault(name, {'status':'未完成', 'detail':'前置步骤未完成'})
    states = {s['status'] for s in result['checks'].values()}
    result['exit'] = 1 if '失败' in states else 0 if states == {'通过'} else 2
    write_report(out, result, failures)
    print(f'退出码 {result["exit"]}，报告 {out / "summary.md"}', flush=True)
    return result['exit']


def parse():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', type=Path, default=ROOT/'build-discovery')
    p.add_argument('--references', type=Path, default=ROOT/'build-small', help='七组基础原生参考快照的父目录，可另含 atlas 系列样本')
    p.add_argument('--out', type=Path, help='新建独立目录；恢复或重排时指定原目录')
    p.add_argument('--first', type=int, help='每个固定配置的首个种子，默认 0')
    p.add_argument('--count', type=int, help='每个固定配置的张数，默认 1024')
    p.add_argument('--seed-list', type=lambda s:[int(i) for i in s.split(',')], help='逗号分隔的种子清单')
    p.add_argument('--threads', type=int, default=min(16,os.cpu_count() or 1))
    p.add_argument('--block', type=int, default=4, help='每线程领取的地形组数')
    p.add_argument('--top', type=int, default=20, help='每榜展示数，不影响采集')
    action = p.add_mutually_exclusive_group()
    action.add_argument('--resume',action='store_true')
    action.add_argument('--report-only',action='store_true')
    action.add_argument('--replay-seq',type=int,help='按零基输入序号重放单例')
    a = p.parse_args()
    interval = a.first is not None or a.count is not None
    if (a.resume or a.report_only or a.replay_seq is not None) and (not a.out or interval or a.seed_list):
        p.error('恢复、重放或重排必须指定 --out，沿用原始清单')
    if a.seed_list and interval:
        p.error('清单与区间不能混用')
    if any(not -2**31 <= i < 2**31 for i in (a.seed_list or [a.first or 0])):
        p.error('地图种子应为 32 位有符号整数')
    if a.count is not None and not 1 <= a.count <= 2**32:
        p.error('区间长度必须在 1 至 2³² 之间')
    if not 1 <= a.threads <= 128 or not 1 <= a.block <= 256 or not 1 <= a.top <= 10000:
        p.error('线程数、块大小或排名上限无效')
    return a


if __name__ == '__main__':
    try:
        sys.exit(execute(parse()))
    except (OSError, ValueError, KeyError, sqlite3.Error, subprocess.SubprocessError) as error:
        print(f'无法启动：{error}', file=sys.stderr)
        sys.exit(1)
