"""探索清单的地图协议。旧任务的断点校验包含 discovery_store.py 原文，保留其双图协议。"""
from itertools import product
import subprocess

import discovery_store as legacy
from discovery_store import DEFAULTS, FIELDS, Job, signed

# 编号也是旧库 profile 中的第一位，只允许在末尾追加。名称由探针按官方名录提供。
SCRIPTS = (*legacy.SCRIPTS, 'highlands', 'wetlands')


def probe_scripts(probe):
    result = subprocess.run([probe, '--scripts'], capture_output=True, timeout=5)
    if result.returncode:
        # 老探针没有名录命令。只允许它处理原有的两个编号。
        return ['千湖', '盘古大陆']
    rows = [line.split(' ', 2) for line in result.stdout.decode('utf-8').splitlines()]
    if [(i, key) for i, key, name in rows] != [(str(i), key) for i, key in enumerate(SCRIPTS)]:
        raise ValueError('探针地图编号与探索清单不一致，请使用同版本构建')
    return [name for i, key, name in rows]


def settings(key):
    values = list(map(int, key.split('/')[1]))
    values[0] = SCRIPTS[values[0]]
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
