"""对照两套构建的逐格输出与出生轨迹，不依赖游戏安装或私人存档。"""
import argparse
import json
from pathlib import Path
from random import Random
import subprocess
import sys


def compare(builds, program, args, lines):
    name = program + ('.exe' if sys.platform == 'win32' else '')
    data = ('\n'.join(lines) + '\n').encode()
    outputs = []
    for build in builds:
        run = subprocess.run([build / name, *args], input=data, stdout=subprocess.PIPE, check=True)
        if not run.stdout:
            raise ValueError(f'{build / name} 输出为空')
        outputs.append(run.stdout)
    a, b = outputs
    if a != b:
        pos = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        raise ValueError(f'{name} {args} 在第 {pos} 字节不一致，长度 {len(a)}/{len(b)}，输入：\n{data.decode()}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('builds', nargs=2, type=Path, help='基线和新版本的探针所在目录')
    parser.add_argument('--extra', type=int, default=12, help='每种地图尺寸组合追加的随机种子数')
    args = parser.parse_args()
    if args.extra < 0:
        parser.error('额外种子数不能为负数')
    builds = [p.resolve() for p in args.builds]
    scripts = sorted({case['map'] for path in Path(__file__).with_name('native').glob('*.json')
                      for case in json.loads(path.read_bytes())})
    if not scripts:
        raise ValueError('没有找到地图对照配置')
    rng = Random(610000)
    maps = starts = 0
    for i, script in enumerate(scripts):
        for size in range(6):
            # 每种脚本覆盖三种资源与三种开局、地脉开关、四种降雨量。
            cfg = [size, rng.randint(1, 3), rng.randint(1, 3), 1 + (i + size) % 4, rng.randint(1, 3),
                   1 + (i + size) % 3, 1 + (i + size // 2) % 3, (i + size) % 2]
            seeds = [-2147483648, -1, 0, 2147483647]
            seeds += [rng.randrange(-2147483648, 2147483648) for _ in range(args.extra)]
            settings = list(map(str, cfg))
            # 奇观落位后的快照与资源前重算的水域、淡水不一定相同，分别对照。
            compare(builds, 'probe', [*settings[:5], script], list(map(str, seeds)))
            compare(builds, 'probe', [*settings, script], list(map(str, seeds)))
            maps += len(seeds)
            # 同图多次改游戏种子和人数，覆盖无城邦、海洋席位以及重复查询。
            lines = [' '.join(settings)]
            for j, seed in enumerate(seeds):
                leader = ('QIN', 'PETER_GREAT', 'KUPE', 'VICTORIA_ALT')[j % 4]
                lines.append(f'{seed} {rng.randrange(-2147483648, 2147483648)} {leader} -1 -1')
                if not j:
                    lines.extend([f'{seed} 0 KUPE 1 0', f'{seed} -1 QIN 1 1', lines[-1]])
            compare(builds, 'starts_probe', [script], lines)
            starts += len(lines) - 1
    print(f'{len(scripts)} 种地图 × 6 档尺寸，{maps} 组地图（奇观、天然资源两个终点）、{starts} 次开局预测逐字节一致')


if __name__ == '__main__':
    main()
