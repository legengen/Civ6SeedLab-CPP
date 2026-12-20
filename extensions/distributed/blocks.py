"""仅用于连续种子的压缩块存储。原始摘要、分布、榜单和断点共用一个本地事务。"""
from hashlib import sha256
import json
import sqlite3
import time
import zlib

import discovery_results as reduced
from worker import SITE_BLOCK, block_size
from discovery_store import FIELDS, Job, accumulate, checkpoint, compact, distribution, signed
from discovery_web import SPACE, empty_index, rank_one

# 探针的实际原始块约 2 MiB。上限同时限制损坏数据和压缩炸弹的解压开销。
MAX_RAW = 32 << 20
FORMAT = 'seedlab-zlib-1'


def profile(spec):
    return Job(0, spec['first'], tuple(spec[k] for k in FIELDS)).key(0)


def unpack(body, checksum, n):
    if sha256(body).digest() != checksum:
        raise ValueError('压缩块校验失败')
    try:
        stream = zlib.decompressobj()
        raw = stream.decompress(body, MAX_RAW + 1)
    except zlib.error as exc:
        raise ValueError('压缩块损坏') from exc
    if (len(raw) > MAX_RAW or not stream.eof or stream.unused_data or not raw.endswith(b'\n')
            or raw.count(b'\n') != n):
        raise ValueError('压缩块长度或张数不符')
    # Windows 探针使用 CRLF，Mac 使用 LF；压缩块原样保存，读出时去掉行尾。
    return [line.removesuffix(b'\r') for line in raw.split(b'\n', n)[:-1]]


def create(path, spec, digest, program=False):
    # 建库只有一次，后续连接统一用只读或 mode=rw，避免误建空库。
    path.touch(exist_ok=False)
    db = sqlite3.connect(path)
    try:
        db.executescript('''
            PRAGMA journal_mode=WAL;
            PRAGMA synchronous=FULL;
            CREATE TABLE checkpoint(id INTEGER PRIMARY KEY CHECK(id=1), digest TEXT, offset INTEGER);
            CREATE TABLE live(spec TEXT, indexed INTEGER, heaps TEXT, seconds REAL, error TEXT);
            CREATE TABLE distributions(data TEXT NOT NULL);
            CREATE TABLE chunks(start INTEGER PRIMARY KEY, n INTEGER NOT NULL,
                                checksum BLOB NOT NULL, body BLOB NOT NULL);
        ''')
        with db:
            db.execute('INSERT INTO checkpoint VALUES(1,?,0)', (digest,))
            db.execute("INSERT INTO live VALUES(?,0,?,0,'')", (compact(spec), compact({} if program else empty_index())))
            db.execute('INSERT INTO distributions VALUES(?)', (compact(distribution(program)),))
    finally:
        db.close()


def writer(path, spec, digest, aggregate=False):
    # 同一时刻只有调度器持锁的 HTTP 线程可写。前端随时可读已提交快照。
    db = sqlite3.connect(path.as_uri() + '?mode=rw', uri=True, check_same_thread=False)
    try:
        db.execute('PRAGMA synchronous=FULL')
        stored, offset = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
        raw, indexed = db.execute('SELECT spec,indexed FROM live').fetchone()
        if stored != digest or json.loads(raw) != spec:
            raise ValueError('引擎、配置或统计版本已变化，请新建任务')
        if aggregate:
            tail = db.execute('SELECT end_seq,stopped FROM reduction').fetchone()
            if not tail or tail[1]:
                raise ValueError('统计结果丢失或已达到方案停止条件')
        else:
            tail = db.execute('SELECT start+n FROM chunks ORDER BY start DESC LIMIT 1').fetchone()
        if indexed != offset or (tail[0] if tail else 0) != offset:
            raise ValueError('压缩块、榜单与断点不一致，拒绝续写')
        if offset >= (spec['count'] or SPACE):
            raise ValueError('已到达该任务的终点')
        if offset % SITE_BLOCK:
            raise ValueError('恢复断点未对齐压缩块')
        with db:
            db.execute("UPDATE live SET error=''")
        return db
    except BaseException:
        db.close()
        raise


def append_result(db, spec, offset, body, since, plan):
    size = min(block_size(plan.header), (spec['count'] or SPACE) - offset)
    checksum = sha256(body).digest()
    raw = unpack(body,checksum,1)[0]
    return reduced.commit(db,plan,spec['first'],offset,size,json.loads(raw),checksum,max(0,time.monotonic()-since))


def append(db, spec, offset, body, since, header=None):
    # 连续枚举最多一轮 int32，全局不重种。主键、批次边界及断点代替逐行去重索引。
    end = spec['count'] or SPACE
    step = block_size(header)
    if not 0 <= offset < end or offset % SITE_BLOCK:
        raise ValueError('批次起点无效')
    checksum = sha256(body).digest()
    with db:
        db.execute('BEGIN IMMEDIATE')
        done = checkpoint(db)
        if offset < done:
            old = db.execute('SELECT checksum FROM chunks WHERE start=?', (offset,)).fetchone()
            if old and old[0] == checksum:
                return done
            raise ValueError('重复批次内容冲突')
        if offset != done:
            raise ValueError('批次跳号，必须从已提交断点继续')
        n = min(step, end - offset)
        stats = json.loads(db.execute('SELECT data FROM distributions').fetchone()[0])
        heaps = json.loads(db.execute('SELECT heaps FROM live').fetchone()[0])
        for seq, line in enumerate(unpack(body, checksum, n), offset):
            obj = json.loads(line)
            if obj['seq'] != seq:
                raise ValueError('探针输出顺序与批次不符')
            if 'error' in obj:
                stats['failed'] += 1
            else:
                if header:
                    columns = int(header.splitlines()[0].split()[4])
                    if ((columns and obj.get('custom',[None])[0] != header[:64]) or
                            (not columns and 'custom' in obj) or 'wonderOrigins' not in obj or 'best' in obj):
                        raise ValueError('收到的自定义采集版本不符')
                elif 'custom' in obj:
                    raise ValueError('当前任务未配置自定义采集')
                if 'program' in heaps:
                    if not header:
                        raise ValueError('缺少采集方案')
                    stats['valid'] += 1
                    stats['centers'] += obj.get('centers',0)
                else:
                    if 'singles' not in obj:
                        raise ValueError('缺少孤品分析数据')
                    accumulate(stats, obj)
                    rank_one(heaps, seq, obj)
        done = offset + n
        db.execute('INSERT INTO chunks VALUES(?,?,?,?)', (offset, n, checksum, body))
        db.execute('UPDATE distributions SET data=?', (compact(stats),))
        elapsed = max(0, time.monotonic() - since)
        db.execute('UPDATE live SET indexed=?,heaps=?,seconds=seconds+?', (done, compact(heaps), elapsed))
        db.execute('UPDATE checkpoint SET offset=?', (done,))
    return done


def records(db, spec, start, end, limit):
    """供榜单按序号随机取一张，或供分析页顺序读取一段。每块只解压一次。"""
    # 一次任务可在不同采集版本间切换，块长不再固定。
    anchor = db.execute('SELECT max(start) FROM chunks WHERE start<=?', (start,)).fetchone()[0]
    expected = anchor if anchor is not None else 0
    for offset, n, checksum, body in db.execute(
            'SELECT start,n,checksum,body FROM chunks WHERE start>=? AND start<? ORDER BY start', (expected, end)):
        if offset != expected:
            raise ValueError('缺少压缩块')
        lines = unpack(body, checksum, n)
        expected += n
        for seq in range(max(start, offset), min(end, expected)):
            raw = lines[seq - offset]
            if b'"error":' in raw:
                continue
            yield seq, signed(spec['first'] + seq), raw
            limit -= 1
            if limit == 0:
                return
    if expected < end:
        raise ValueError('缺少压缩块尾段')
