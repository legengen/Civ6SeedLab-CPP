"""开发测试的清单与 SQLite 断点。C++ 负责地块计算，这里只收每图摘要。"""
from dataclasses import dataclass
from hashlib import sha256
from itertools import product, islice
import json
import sqlite3
import subprocess
import tempfile
import time

VERSION = 2
BOARDS = ('奇观受益林丘', '双奇观距离', '粮食', '生产力', '金币', '科技', '文化', '信仰', '同格总产出',
          '二环粮锤', '三环奢侈', '双强·0份', '双强·1份', '双强·2份', '双强·3份及以上',
          '奇观单格总产出', '奇观单格粮锤', '奇观三格粮锤')
WONDER_BOARDS = {'total': 15, 'food': 16, 'three': 17, 'wood': 0}
SCRIPTS = ('lakes', 'pangaea')
FIELDS = ('script', 'size', 'temperature', 'world_age', 'rainfall', 'sea', 'resources', 'start', 'ley')
MATRIX = 2 * 6 * 3**4 * 18
DEFAULTS = (3, 1, 3, 2, 3, 3, 1)


def check_probe(probe):
    result = subprocess.run([probe, '--boards'], capture_output=True, timeout=5)
    if result.returncode or result.stdout.strip() != str(len(BOARDS)).encode():
        raise ValueError(f'探针和统计榜单版本不一致，请重新构建 {probe}')


def compact(obj):
    return json.dumps(obj, ensure_ascii=False, separators=(',', ':'), sort_keys=True)


def signature(obj):
    return sha256(compact(obj).encode()).hexdigest()


def signed(seed):
    return ((seed + 2**31) % 2**32) - 2**31


@dataclass(frozen=True)
class Job:
    seq: int
    seed: int
    config: tuple
    layers: int = 1
    phase: str = 'seeds'

    def line(self):
        return (' '.join(map(str, (self.seq, self.seed, *self.config, self.layers))) + '\n').encode()

    def key(self, index):
        prefix = self.config[:6]
        res, start, ley = self.config[6:]
        layer = (res - 1) * 6 + (start - 1) * 2 + ley + index
        config = (*prefix, 1 + layer // 6, 1 + layer // 2 % 3, layer % 2)
        return self.phase + '/' + ''.join(map(str, config))


def settings(key):
    values = [int(s) for s in key.split('/')[1]]
    values[0] = SCRIPTS[values[0]]
    return dict(zip(FIELDS, values, strict=True))


def plan(first=0, count=1024, seeds=None):
    return {'version': VERSION, 'matrixSeed': 12345, 'first': first, 'count': count if seeds is None else len(seeds),
            'seeds': seeds, 'fixed': [[s, n, *DEFAULTS] for s, n in product(range(2), range(6))]}


def total(spec):
    return MATRIX + len(spec['fixed']) * spec['count']


def jobs(spec, offset=0):
    # 可以在 18 组配置的中间恢复。地形重建一次，只重放尚未写入的资源后缀。
    if offset < MATRIX:
        triples = (1, 2, 3)
        for group, cfg in enumerate(product(range(2), range(6), triples, triples, triples, triples)):
            start = group * 18
            skip = max(0, offset - start)
            if skip < 18:
                yield Job(start + skip, spec['matrixSeed'], (*cfg, 1+skip//6, 1+skip//2%3, skip%2),
                          18 - skip, 'matrix')
    for i, cfg in enumerate(spec['fixed']):
        start = MATRIX + i * spec['count']
        for j in range(max(0, offset - start), spec['count']):
            seed = signed(spec['first'] + j) if spec['seeds'] is None else spec['seeds'][j]
            yield Job(start + j, seed, tuple(cfg))


def instances(work):
    for job in work:
        for i in range(job.layers):
            yield job.seq + i, job.key(i), job.seed


def database(path, digest):
    db = sqlite3.connect(path)
    try:
        db.executescript('''
        PRAGMA journal_mode=WAL;
        PRAGMA synchronous=FULL;
        CREATE TABLE IF NOT EXISTS checkpoint(id INTEGER PRIMARY KEY CHECK(id=1), digest TEXT, offset INTEGER);
        CREATE TABLE IF NOT EXISTS maps(seq INTEGER PRIMARY KEY, profile TEXT NOT NULL, seed INTEGER,
            included INTEGER NOT NULL, error TEXT, raw TEXT NOT NULL);
        CREATE UNIQUE INDEX IF NOT EXISTS samples ON maps(profile,seed) WHERE included=1;
        CREATE TABLE IF NOT EXISTS distributions(profile TEXT PRIMARY KEY, data TEXT NOT NULL) WITHOUT ROWID;
        ''')
        with db:
            db.execute('INSERT OR IGNORE INTO checkpoint VALUES(1,?,0)', (digest,))
        prev, offset = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
        if prev != digest:
            raise ValueError('测试清单或指标版本不一致，拒绝混合续跑')
        if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='reduction'").fetchone():
            if db.execute('SELECT end_seq FROM reduction').fetchone() != (offset,):
                raise ValueError('归约快照与断点不一致')
        elif db.execute('SELECT count(*),coalesce(max(seq)+1,0) FROM maps').fetchone() != (offset, offset):
            raise ValueError('数据库断点与地图前缀不一致')
        return db
    except BaseException:
        db.close()
        raise


def checkpoint(db):
    return db.execute('SELECT offset FROM checkpoint').fetchone()[0]


def distribution(program=False):
    counts = {'valid': 0, 'failed': 0, 'duplicates': 0, 'centers': 0}
    # 方案任务只记运行计数，不建固定榜的分布数组。
    if not program:
        counts.update(maps=[[] for _ in BOARDS], candidates=[[] for _ in BOARDS],
                      missing=[0]*len(BOARDS), joint=[])
    return counts


def add(hist, value, n=1):
    if len(hist) <= value:
        hist.extend([0]*(value + 1 - len(hist)))
    hist[value] += n


def accumulate(group, obj):
    if len(obj['best']) != len(BOARDS):
        raise ValueError('探针输出版本不符，拒绝混入旧统计')
    group['valid'] += 1
    group['centers'] += obj['centers']
    for b, (peak, hist) in enumerate(zip(obj['best'], obj['hist'], strict=True)):
        if peak is None:
            group['missing'][b] += 1
        else:
            add(group['maps'][b], peak[0])
        counts = group['candidates'][b]
        for v, n in enumerate(hist):
            if n:
                add(counts, v, n)
    # 后缀最大值：对每个最低奢侈份数 l，每图恰好提交一次实际可达的最高 F。
    joint = group['joint']
    while len(joint) < len(obj['joint']):
        joint.append([])
    score = -1
    for l in range(len(obj['joint'])-1, -1, -1):
        best = obj['joint'][l]
        if best is not None:
            score = max(score, best[0])
        if score >= 0:
            add(joint[l], score)


def commit(db, rows, program=False):
    """并发写入同一目录时只有第一个持有正确前缀的事务能提交。"""
    with db:
        db.execute('BEGIN IMMEDIATE')
        offset = checkpoint(db)
        dirty = {}
        for seq, profile, seed, obj, raw in rows:
            if seq != offset or obj['seq'] != seq:
                raise ValueError(f'提交顺序错误：期望 {offset}，收到 {seq}/{obj["seq"]}')
            if profile not in dirty:
                prior = db.execute('SELECT data FROM distributions WHERE profile=?', (profile,)).fetchone()
                dirty[profile] = json.loads(prior[0]) if prior else distribution(program)
            group = dirty[profile]
            included = 0
            if 'error' in obj:
                group['failed'] += 1
            elif db.execute('SELECT 1 FROM maps WHERE profile=? AND seed=? AND included=1',
                            (profile, seed)).fetchone():
                group['duplicates'] += 1
            else:
                if program:
                    group['valid'] += 1
                    group['centers'] += obj.get('centers',0)
                else:
                    accumulate(group, obj)
                included = 1
            db.execute('INSERT INTO maps VALUES(?,?,?,?,?,?)',
                       (seq, profile, seed, included, obj.get('error'), raw))
            offset += 1
        db.executemany('INSERT OR REPLACE INTO distributions VALUES(?,?)',
                       ((key, compact(data)) for key, data in dirty.items()))
        db.execute('UPDATE checkpoint SET offset=?', (offset,))


def _segment(probe, work, threads, block, db, stage, batch, progress, header, publish):
    """文件供工作进程读，标准输出管道限制在途数据，避免双向管道互等。"""
    if (db is None) != (stage < 4):
        raise ValueError('完整计算必须指定独立测试库')
    expected = instances(work())
    pending = []
    stats = None
    with tempfile.TemporaryFile() as inputs, tempfile.TemporaryFile() as errors:
        if header:
            inputs.write(header.encode())
        count = terrains = 0
        for job in work():
            inputs.write(job.line())
            count += job.layers
            terrains += 1
        if not count:
            return {'inputs': 0, 'seconds': 0, 'terrains': 0, 'resources': 0}
        inputs.seek(0)
        start = time.perf_counter()
        with subprocess.Popen([str(probe), str(threads), str(block), str(stage)] + (["--metrics"] if header else []), stdin=inputs,
                              stdout=subprocess.PIPE, stderr=errors) as proc:
            try:
                for raw in proc.stdout:
                    data = json.loads(raw)
                    if stats is not None:
                        raise ValueError('探针已发出结束标记')
                    if 'inputs' in data:
                        stats = data
                        continue
                    seq, profile, seed = next(expected)
                    pending.append((seq, profile, seed, data, raw.decode().strip()))
                    if len(pending) >= batch:
                        publish(db, pending)
                        pending.clear()
                        if progress:
                            progress(seq+1)
                if proc.wait():
                    errors.seek(0)
                    raise RuntimeError('探索探针失败：' + errors.read().decode(errors='replace')[-1600:])
            except BaseException:
                proc.kill()
                raise
        if (not stats or stats['inputs'] != count or stats['terrains'] != terrains or
                (not header and stats['resources'] != (count if stage else 0)) or (stage == 4 and next(expected, None))):
            raise RuntimeError('探针输出不完整')
        if pending:
            publish(db, pending)
        stats['seconds'] = time.perf_counter() - start
        return stats


def run(probe, work, threads, block, db=None, stage=4, batch=128, progress=None, header=None, publish=commit):
    # 不把整个 32 位区间展开到磁盘。每段最多 16384 个地形组，段内按批提交。
    stream = iter(work())
    totals = None
    while segment := list(islice(stream, 16384)):
        stats = _segment(probe, lambda: iter(segment), threads, block, db, stage, batch, progress, header, publish)
        if totals is None:
            totals = stats
        else:
            for key, value in stats.items():
                if key == 'peakBytes':
                    totals[key] = max(totals[key], value)
                else:
                    totals[key] += value
    return totals or {'inputs': 0, 'seconds': 0, 'terrains': 0, 'resources': 0}
