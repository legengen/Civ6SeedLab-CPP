"""用临时数据库测量统计任务从启动到结果可读的墙钟时间，不接触真实任务或远端。"""
import argparse
import json
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
import time

from discovery_metrics import EXAMPLES
from discovery_web import Dashboard, DEFAULT


def measure(build, spec, text):
    with TemporaryDirectory(prefix='seedlab-stats-bench-') as directory:
        app = Dashboard(build, Path(directory))
        start = time.perf_counter()
        key = app.start(spec, collection=app.metrics.parse(text))
        app.worker.join()
        if app.errors:
            raise RuntimeError(app.errors)
        stored = time.perf_counter()
        # 先完成整批扫描，再首次打开看板。完整明细此时必须从头读取一次已存列。
        while True:
            view = app.metrics.fetch(key)
            if view['error']:
                raise RuntimeError(view['error'])
            if not view['running'] and view['processed'] == view['total']:
                break
            time.sleep(.003)
        end = time.perf_counter()
        result = view['result']
        if result['valid'] != spec['count']:
            raise RuntimeError('有效样本不足')
        return (stored-start, end-stored, end-start), result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--count', type=int, default=256)
    parser.add_argument('--threads', type=int, default=4)
    parser.add_argument('--repeat', type=int, default=3)
    parser.add_argument('--spatial', action='store_true', help='对照天然资源、出生预测、路径和布局统计')
    parser.add_argument('--json', action='store_true', help='输出每次耗时和完整统计结果，供跨版本差分')
    args = parser.parse_args()
    if not 1 <= args.count <= 4096 or not 1 <= args.repeat <= 10:
        parser.error('短测张数为 1–4096，重复次数为 1–10')
    spec = dict(DEFAULT, script=11, size=5, first=0, count=args.count, threads=args.threads)
    coast = EXAMPLES['沿海城址 · 采集']
    cases = {'沿海五列（仅结果）': coast+'\n存储 = 仅结果',
             '沿海多路（仅结果）': EXAMPLES['沿海城址 · 多路结果'],
             '粮锤统计（仅结果）': EXAMPLES['城址地力 · 自定义统计量'],
             '奇观出现率（仅结果）': EXAMPLES['奇观出现率 · 仅汇总'],
             '沿海五列（完整明细）': coast}
    if args.spatial:
        base = '存储 = 仅结果\n指标.资源 = 全图.原始资源\n汇总 = 资源'
        cases = {'天然资源': '对象 = 地图\n'+base,
                 '仅增加出生预测': '对象 = 文明开局\n领袖 = 随机文明\n'+base,
                 '通行与竞争': EXAMPLES['开局 · 通行与竞争'],
                 '同一套分城': EXAMPLES['开局 · 同一套分城']}
    timings = {name: [] for name in cases}
    results = {}
    for _ in range(args.repeat):
        for name, text in cases.items():
            times, result = measure(args.build.resolve(), spec, text)
            if results.setdefault(name, result) != result:
                raise RuntimeError('重复试验结果不一致：'+name)
            timings[name].append(times)
    if args.json:
        print(json.dumps(dict(spec=spec, timings=timings, results=results)))
        return
    print(f'巨大岛屿板块，{args.threads} 线程，种子 0 起 {args.count} 张，{args.repeat} 次中位数')
    for name, samples in timings.items():
        scan, query, total = map(median, zip(*samples))
        print(f"{name}：{results[name]['objects']} 个对象，扫描落库 {scan:.3f} 秒，"
              f'首次读榜 {query:.3f} 秒，合计 {total:.3f} 秒，{args.count/total:.1f} 张/秒')


if __name__ == '__main__':
    main()
