"""探索清单的地图协议。旧任务的断点校验包含 discovery_store.py 原文，保留其双图协议。"""
from itertools import product
import subprocess

import discovery_store as legacy
from discovery_store import DEFAULTS, FIELDS, Job, signed

# 编号是 profile 的变长前缀，历史编号只能在末尾追加。中文名称由探针提供。
SCRIPTS = (*legacy.SCRIPTS, 'highlands', 'wetlands', 'sevenseas', 'continents', 'continentsislands',
           'smallcontinents', 'fractal', 'primordial', 'inlandsea', 'islandplates', 'splinteredfractal',
           'terra', 'tiltedaxis', 'shuffle', 'archipelago')


def probe_scripts(probe):
    result = subprocess.run([probe, '--scripts'], capture_output=True, timeout=5)
    if result.returncode:
        # 老探针没有名录命令。只允许它处理原有的两个编号。
        return ['千湖', '盘古大陆']
    rows = [line.split(' ', 2) for line in result.stdout.decode('utf-8').splitlines()]
    if not rows or [(i, key) for i, key, name in rows] != [
            (str(i), key) for i, key in enumerate(SCRIPTS[:len(rows)])]:
        raise ValueError('探针地图编号与探索清单不一致，请使用同版本构建')
    return [name for i, key, name in rows]


def settings(key):
    # 末八项各占一位，只有地图编号可能超过 9。不要改动历史库里的键或断点。
    raw = key.partition('/')[2]
    tail = len(FIELDS) - 1
    if not raw.isascii() or not raw.isdigit() or len(raw) <= tail:
        raise ValueError('探索配置键无效')
    script = int(raw[:-tail])
    if script >= len(SCRIPTS) or raw[:-tail] != str(script):
        raise ValueError('探索配置中的地图编号无效')
    values = [SCRIPTS[script], *map(int, raw[-tail:])]
    return dict(zip(FIELDS, values, strict=True))


def plan(first=0, count=1024, seeds=None):
    return {**legacy.plan(first, count, seeds), 'scripts': list(SCRIPTS),
            'fixed': [[s, n, *DEFAULTS] for s, n in product(range(len(SCRIPTS)), range(6))]}


def matrix_size(spec):
    # 未记录脚本清单的历史报告固定为双图，不能用当前探针的地图数推导旧序号。
    scripts = tuple(spec.get('scripts', legacy.SCRIPTS))
    if not scripts or scripts != SCRIPTS[:len(scripts)]:
        raise ValueError('清单中的地图编号或顺序不受支持')
    return len(scripts) * 6 * 3**4 * 18


def total(spec):
    return matrix_size(spec) + len(spec['fixed']) * spec['count']


def jobs(spec, offset=0):
    if 'scripts' not in spec:
        yield from legacy.jobs(spec, offset)
        return
    matrix = matrix_size(spec)
    # 同一地形的十八个资源层连续排列，恢复时只重放剩余层。
    if offset < matrix:
        configs = product(range(len(spec['scripts'])), range(6), *([range(1, 4)] * 4))
        for group, cfg in enumerate(configs):
            start = group * 18
            skip = max(0, offset - start)
            if skip < 18:
                yield Job(start + skip, spec['matrixSeed'], (*cfg, 1+skip//6, 1+skip//2%3, skip%2),
                          18 - skip, 'matrix')
    for i, cfg in enumerate(spec['fixed']):
        start = matrix + i * spec['count']
        for j in range(max(0, offset - start), spec['count']):
            seed = signed(spec['first'] + j) if spec['seeds'] is None else spec['seeds'][j]
            yield Job(start + j, seed, tuple(cfg))
