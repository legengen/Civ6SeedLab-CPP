"""将旧版 15 榜的本地任务导出为只读分析快照。不修改原库、不要求游戏或地图探针。"""
import argparse
import json
from pathlib import Path
import sys
import time

sys.dont_write_bytecode = True
from discovery_analysis import Collector
from discovery_store import FIELDS, Job, checkpoint, compact, signed
from discovery_web import display_rows, read_only, validate


def export(db):
    done = checkpoint(db)
    spec = validate(json.loads(db.execute('SELECT spec FROM live').fetchone()[0]))
    profile = Job(0, 0, tuple(spec[k] for k in FIELDS)).key(0)
    rows = db.execute('SELECT profile,data FROM distributions').fetchall()
    if len(rows) != 1 or rows[0][0] != profile:
        raise ValueError('需要旧版单配置连续统计任务')
    stats = json.loads(rows[0][1])
    if len(stats['maps']) != 15 or done != sum(stats[k] for k in ('valid','failed','duplicates')):
        raise ValueError('只支持有完整断点的 15 榜任务。新版任务可直接在看板上分析。')
    index = Collector()
    for seq, seed, key, raw in db.execute('SELECT seq,seed,profile,raw FROM maps WHERE included=1 ORDER BY seq'):
        item = json.loads(raw)
        if (item['seq'] != seq or seq >= done or key != profile or seed != signed(spec['first'] + seq)
                or len(item['best']) != 15):
            raise ValueError('旧版逐图摘要与版本或断点不符')
        index.add(seed, item)
    # 不沿用可能滞后的旧堆，按逐图值独立复核全部可比直方图。没有受益格，禁用旧林丘榜。
    tops = [[]]
    for board in range(1, 15):
        leaders = index.leaders[0, board]
        hist = stats['maps'][board]
        if leaders.hist.total() != sum(hist) or any(leaders.hist[-i if board == 1 else i] != v
                                                   for i, v in enumerate(hist)):
            raise ValueError('旧版逐图极值与直方图不符')
        seqs = [-p[1] for p in sorted(leaders.best, reverse=True)]
        tops.append(display_rows(db, seqs, board, hist))
    analysis = index.report(stats)
    # 归档仅允许重建曾经展示的样本。不存原库路径，也不允许由访问者指定任意种子或配置。
    refs = {row['seq'] for board in tops for row in board}
    refs.update(row['seq'] for row in analysis['overall'])
    refs.update(row['seq'] for row in analysis['rare'].get('0', []))
    refs.update(row['seq'] for point in analysis['sites'] for row in point['examples'])
    previews = {}
    for seq in sorted(refs):
        raw, = db.execute('SELECT raw FROM maps WHERE seq=? AND included=1', (seq,)).fetchone()
        item = json.loads(raw)
        previews[str(seq)] = dict(width=item['width'], rng=item['rng'])
        if 'wonders' in item:
            previews[str(seq)]['wonderOrigins'] = [w[:2] for w in item['wonders']]
    return dict(format='seedlab-archive-v1', spec=dict(spec, count=done), done=done,
                stats=stats, tops=tops, analysis=analysis, previews=previews)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--db', type=Path, required=True, help='原 15 榜 scan-*.db 文件')
    parser.add_argument('--out', type=Path, required=True, help='新 JSON 文件；放入新版构建目录的 archives 后重启看板')
    args = parser.parse_args()
    if args.out.suffix.lower() != '.json' or args.out.exists():
        parser.error('请指定未使用的 .json 文件名，不覆盖已有快照')
    start = time.monotonic()
    with read_only(args.db.resolve()) as db:
        result = export(db)
    args.out.parent.mkdir(exist_ok=True, parents=True)
    with args.out.open('x', encoding='utf-8') as out:
        out.write(compact(result) + '\n')
    print(f"已只读分析 {result['stats']['valid']:,} 张地图，用时 {time.monotonic()-start:.1f} 秒：{args.out}")


if __name__ == '__main__':
    main()
