"""离线复核六图 CLI 报告并输出 Markdown。不启动游戏、筛选器或显卡工具。"""
import argparse
import json
import math
from pathlib import Path
import re

import benchmark_gpu as bench


def check_report(report):
    if (report['schema'] != 2 or report['task'] != bench.TASK or report['mode'] != 'cli' or
            report['timing'] != 'process_wall_seconds' or report['suite'] is not True or
            report['reference'] != bench.REFERENCE.name or list(report['cases']) != list(bench.SUITE) or
            type(report['rounds']) is not int or report['rounds'] < 3):
        raise ValueError('需要完整的 v1 六图 CLI 标准报告')
    binaries = report['binaries']
    for side in ('baseline', 'candidate'):
        if (not re.fullmatch('[0-9a-f]{64}', binaries[side]['sha256']) or
                binaries[side]['backend'] not in ('cpu', 'gpu')):
            raise ValueError(f'{side} 缺少有效的程序摘要或后端')
    windows = report['machine']['os'].startswith('Windows')
    reference = json.loads(bench.REFERENCE.read_text(encoding='utf-8'))['cases']
    for name, case in report['cases'].items():
        bench.check_reference(name, case, reference)
        params = bench.parameters(name, 5, 190000, 32768, 16 if windows else 10)
        if case['identical'] is not True or case['params'] != params:
            raise ValueError(f'{name} 参数或输出不一致')
        rows = case['runs']
        if len(rows) != 3 + 2 * report['rounds']:
            raise ValueError(f'{name} 轮数不符')
        for row, step in zip(rows, bench.schedule(report['rounds'], True, True)):
            side, phase, i = step
            mode = 'cpu' if phase == 'verify' else binaries[side]['backend']
            device_ok = row['device'] == 'cpu' if mode == 'cpu' else row['device'].startswith(('CUDA: ', 'Metal: '))
            if ((row['side'], row['phase'], row['round']) != step or row['backend'] != mode or
                    row['reported_hits'] != case['hits'] or not device_ok):
                raise ValueError(f'{name} {step} 轮次、后端或命中数不符')
            seconds, rate = row['seconds'], row['maps_per_second']
            # 早期 schema=2 的耗时和速率分别保留 6、2 位小数，按两次取整的区间核验。
            if (not all(math.isfinite(x) and x > 0 for x in (seconds, rate, row['scan_rate'])) or
                    abs(seconds * rate - params['count']) > 0.0000005 * rate + 0.005 * seconds + 1e-8):
                raise ValueError(f'{name} {step} 耗时与速率不符')
        summary = {s: bench.summarize([r for r in rows if r['side'] == s]) for s in ('baseline', 'candidate')}
        ratio = summary['candidate']['median'] / summary['baseline']['median']
        if summary != case['summary'] or round(ratio, 4) != case['speedup']:
            raise ValueError(f'{name} 汇总与原始轮次不符')
    if 'acceptance' in report and (not windows or binaries['candidate']['backend'] != 'gpu' or
                                   report['acceptance'] != bench.windows_acceptance(report['cases'])):
        raise ValueError('Windows 验收结论与原始读数不符')


def markdown(report):
    check_report(report)
    cases = report['cases']

    def version(s):
        item = report['binaries'][s]
        return f"{item['id'] or item['sha256'][:12]} ({item['backend']})"

    total = sum(c['hits'] for c in cases.values())
    lines = [f"{version('baseline')} → {version('candidate')}；{report['rounds']} 对正式轮，{total} 条命中。单位：张/秒。", '']
    if 'acceptance' in report:
        lines.append('Windows 验收：' + ('通过。' if report['acceptance']['passed'] else '未通过。'))
    else:
        lines.append('未启用 Windows 验收，不能据此宣称达标。')
    if any('gpu_before' in c and not bench.quiet(c['gpu_before']) for c in cases.values()):
        lines.append('有测前显卡忙碌或读数缺失的样本。')
    lines += ['', '| 地图 | 命中 | 首次 对照 → 待测 | 端到端中位 对照 → 待测 | 倍率 | 待测 MAD | 仅扫描中位 对照 → 待测 | 扫描倍率 |',
              '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |']
    for name, case in cases.items():
        a, b = (case['summary'][s] for s in ('baseline', 'candidate'))
        lines.append(f"| {name} | {case['hits']} | {a['first_rate']:,.0f} → {b['first_rate']:,.0f} | "
                     f"{a['median']:,.0f} → {b['median']:,.0f} | {b['median']/a['median']:.2f}× | {b['mad']:,.0f} | "
                     f"{a['median_scan_rate']:,.0f} → {b['median_scan_rate']:,.0f} | "
                     f"{b['median_scan_rate']/a['median_scan_rate']:.2f}× |")
    return '\n'.join(lines)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('report', type=Path)
    try:
        print(markdown(json.loads(parser.parse_args().report.read_text(encoding='utf-8-sig'))))
    except (OSError, ValueError, KeyError, TypeError, AttributeError, RuntimeError) as exc:
        parser.exit(1, f'报告复核失败：{exc}\n')
