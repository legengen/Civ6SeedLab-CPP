"""交替运行两个本地 Release 构建。只读 CLI 输出，不启服务，不写任务库。"""

import argparse
import csv
import io
import json
import re
import statistics
import subprocess
from pathlib import Path


WONDER = '--wonder 15 --from 1 --radius 3 --max-improvements 2'
# 每项指定新版明细模式。旧版均不传 --report，模拟原网页请求。
CASES = [
    ('百内林丘至少 7', WONDER + ' --both 7', ['auto']),
    ('百内不限地形', WONDER, ['full', 'auto']),
    ('百内三环奢侈至少 2', WONDER + ' --lux 2', ['auto']),
    ('全图孤品至少 1', '--singletons 1 --max-improvements 2', ['auto']),
    ('同陆块十环至少 6 孤', '--cluster-singletons 6 --cluster-radius 10 --max-improvements 2', ['auto']),
    ('完整天然资源校验', '--goods', ['bench']),
]


def run(exe, common, flags, mode):
    bench = flags == '--goods'
    command = [exe, 'bench' if bench else 'scan', *common, *flags.split()]
    if mode in ('auto', 'full'):
        command.extend(['--report', mode])
    p = subprocess.run(command, capture_output=True, check=False)
    log = p.stderr.decode('utf-8', errors='replace')
    if p.returncode:
        raise RuntimeError(f'{exe} 执行失败：{log}')
    if bench:
        row = json.loads(p.stdout)
        return row['rate'], (row['count'], row['wonders'], row['checksum'])
    rate = re.findall(r'([0-9.]+) 张/秒', log)
    if not rate:
        raise RuntimeError(f'未找到扫描速率：{log}')
    return float(rate[-1]), p.stdout


def compare(reference, output, reduced):
    if reference == output:
        return
    if not reduced:
        raise ValueError('完整输出或校验和不一致')
    # 只允许省去统计列；每行保留的配置、坐标、种子和顺序均须一致。
    def read(data):
        return csv.reader(io.StringIO(data.decode('utf-8-sig')))
    old, new = read(reference), read(output)
    header, kept = next(old), next(new)
    optional = {'资源总数', '奢侈数', '马数', '资源明细', '孤品种数', '可垄断种数',
                '垄断明细', '限定奢侈编号', '孤品下限', '垄断下限'}
    if set(header) - set(kept) - optional:
        raise ValueError('丢失必需列')
    indices = [header.index(k) for k in kept]
    for i, (a, b) in enumerate(zip(old, new, strict=True), 1):
        if [a[j] for j in indices] != b:
            raise ValueError(f'第 {i} 行不一致')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path, help='优化前的可执行文件')
    parser.add_argument('after', type=Path, help='支持 --report 的可执行文件')
    parser.add_argument('--count', type=int, default=6144)
    parser.add_argument('--rounds', type=int, default=4)
    parser.add_argument('--threads', type=int, default=16)
    args = parser.parse_args()
    if min(args.count, args.rounds, args.threads) <= 0:
        parser.error('张数、轮数与线程数必须为正数')
    common = ['--first', '190000', '--threads', str(args.threads), '--count', str(args.count)]
    for name, flags, variants in CASES:
        modes = ['old', *variants]
        speeds = {mode: [] for mode in modes}
        reference = None
        for i in range(args.rounds):
            for mode in (modes if i % 2 == 0 else modes[::-1]):
                exe = args.before if mode == 'old' else args.after
                rate, data = run(exe.resolve(), common, flags, mode)
                if reference is None:
                    reference = data
                compare(reference, data, mode == 'auto' and flags.startswith(WONDER))
                speeds[mode].append(rate)
        old = statistics.median(speeds['old'])
        result = [f'旧版 {old:.1f}']
        for mode in variants:
            new = statistics.median(speeds[mode])
            result.append(f'{mode} {new:.1f} ({new / old - 1:+.1%})')
        detail = f'命中 {len(reference.splitlines()) - 1}' if isinstance(reference, bytes) else f'校验和 {reference[-1]}'
        print(f'{name}，{detail}，张/秒：' + '，'.join(result), flush=True)


if __name__ == '__main__':
    main()
