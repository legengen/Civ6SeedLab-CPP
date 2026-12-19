"""仅结果任务：整张地图只交给一个归约块，批次快照、命中明细与断点原子提交。"""
import json
import zlib

from discovery_metrics import Collector
from discovery_store import checkpoint, compact, signature, signed


# 修改归约协议或统计语义时同步升级。本机和分布式任务签名都包含此值。
FORMAT = 1
PAGE = 25


def collector(plan):
    return Collector(plan, {plan.key: plan.schema} if plan.schema else {})


def initialize(db, plan):
    # 仅结果任务的程序不可变，和状态一起保存在主库。不写逐图表或另一个版本库。
    db.execute('''CREATE TABLE reduction(id INTEGER PRIMARY KEY CHECK(id=1), text TEXT, end_seq INTEGER,
                last_start INTEGER, checksum BLOB, stopped INTEGER, valid INTEGER, remaining INTEGER, body BLOB)''')
    db.execute('''CREATE TABLE matches(view INTEGER, ordinal INTEGER, seq INTEGER, body BLOB,
                PRIMARY KEY(view,ordinal)) WITHOUT ROWID''')
    db.execute('CREATE TABLE match_maps(seq INTEGER PRIMARY KEY, ref BLOB NOT NULL)')
    db.execute('INSERT INTO reduction VALUES(1,?,0,-1,NULL,0,0,?,?)',
               (plan.text, plan.stop_after, encode(collector(plan).report())))


def encode(obj):
    raw = json.dumps(obj, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode()
    return zlib.compress(raw, 1)


def decode(blob):
    return json.loads(zlib.decompress(blob))


def remaining(db, plan):
    if plan.stop_index is not None:
        return db.execute('SELECT remaining FROM reduction').fetchone()[0]


def batch(plan, first, offset, items, left):
    """两端复用。命中停止以地图为单位，末图多个命中对象全部保留，不提交后续预读的图。"""
    agg = collector(plan)
    n = failed = 0
    for obj in items:
        seq = offset + n
        if obj['seq'] != seq:
            raise ValueError('归约输入的序号不连续')
        n += 1
        if 'error' in obj:
            failed += 1
            continue
        if plan.schema and obj.get('custom', [None])[0] != plan.key:
            raise ValueError('收到的统计列与方案不一致')
        agg.add(seq, signed(first + seq), obj)
        if left is not None and agg.matched[plan.stop_index] >= left:
            break
    result = agg.report()
    part = dict(format=FORMAT, program=signature(plan.text), offset=offset, n=n, failed=failed, result=result)
    # 一图可能命中数千个城址或多路条件。重建校验信息只随首个命中传一次。
    refs = {}
    for view in result['views']:
        if view['kind'] == '命中':
            for row in view['rows']:
                refs.setdefault(str(row['seq']), row.pop('ref'))
    if refs:
        part['matchRefs'] = refs
    return part


def commit(db, plan, first, offset, size, part, checksum=None, seconds=0):
    """确认过的块不可再计入；不在 Python 进程里保留领先于 SQLite 的聚合状态。"""
    with db:
        db.execute('BEGIN IMMEDIATE')
        done = checkpoint(db)
        text, end, start, old, stopped, body = db.execute(
            'SELECT text,end_seq,last_start,checksum,stopped,body FROM reduction').fetchone()
        if end != done or text != plan.text:
            raise ValueError('统计方案与已保存断点不一致')
        if checksum and offset == start and checksum == old:
            return done, bool(stopped)
        n, failed, result = part['n'], part['failed'], part['result']
        if (stopped or part['format'] != FORMAT or part['program'] != signature(plan.text) or
                part['offset'] != offset or offset != done or type(n) is not int or not 0 < n <= size or
                type(failed) is not int or not 0 <= failed <= n or result['valid'] != n - failed or
                result['covered'] != result['valid'] or result['names'] != plan.names or
                set(result['tests']) != set(plan.tests) or set(result['sums']) != set(plan.totals) or
                not 0 <= result['sumCount'] <= result['selected'] <= result['objects']):
            raise ValueError('统计批次、有效地图数或程序版本不符')
        agg = collector(plan)
        previous = decode(body)
        agg.merge(previous, snapshot=True)
        agg.merge(result)
        refs = part.get('matchRefs', {})
        used = set()
        for i, view in enumerate(result['views']):
            matches = view['kind'] == '命中'
            for row in view.get('rows', []):
                seq = row['seq']
                ref = refs[str(seq)] if matches else row['ref']
                if (type(seq) is not int or not offset <= seq < offset + n or
                        row['seed'] != signed(first + seq) or row['width'] != ref['width']):
                    raise ValueError('统计候选越过提交区间')
                if matches:
                    used.add(str(seq))
            if matches:
                rows = view['rows']
                if len(rows) != view['count'] or len({r['seq'] for r in rows}) != view['hitMaps']:
                    raise ValueError('命中对象或命中地图计数不符')
                base = previous['views'][i]['count']
                db.executemany('INSERT INTO matches VALUES(?,?,?,?)',
                               ((i, base + j, r['seq'], encode(r)) for j, r in enumerate(rows)))
        if used != refs.keys():
            raise ValueError('命中地图与重建信息不一致')
        if refs:
            db.executemany('INSERT INTO match_maps VALUES(?,?)', ((int(k), encode(v)) for k, v in refs.items()))
        reached, left = False, None
        if plan.stop_index is not None:
            hits = agg.matched[plan.stop_index]
            reached = hits == plan.stop_after
            left = plan.stop_after - hits
            hits_in_block = result['views'][plan.stop_index]['rows']
            if hits > plan.stop_after or (reached and max(r['seq'] for r in hits_in_block) != offset + n - 1):
                raise ValueError('命中停止点不正确')
        if n != size and not reached:
            raise ValueError('非末尾统计批次不完整')
        done += n
        db.execute('UPDATE reduction SET end_seq=?,last_start=?,checksum=?,stopped=?,valid=?,remaining=?,body=?',
                   (done, offset, checksum, reached, agg.valid, left, encode(agg.report())))
        db.execute('UPDATE live SET indexed=?,seconds=seconds+?,error=\'\'', (done, seconds))
        db.execute('UPDATE checkpoint SET offset=?', (done,))
        return done, reached


def lookup(db, spec, seq):
    # 摘要类任务没有原始地图；只允许预览真正留在当前结果中的候选。
    match = db.execute('SELECT ref FROM match_maps WHERE seq=?', (seq,)).fetchone()
    if match:
        return signed(spec['first'] + seq), None, compact(decode(match[0]))
    report = decode(db.execute('SELECT body FROM reduction').fetchone()[0])
    for view in report['views']:
        for row in view.get('rows', []):
            if row['seq'] == seq:
                return row['seed'], None, compact(row['ref'])


def fetch(db, index=-1, page=0):
    text, end, stopped, body = db.execute('SELECT text,end_seq,stopped,body FROM reduction').fetchone()
    result = decode(body)
    if not -1 <= index < len(result['views']) or not 0 <= page < 2**40:
        raise ValueError('结果页码或序号不正确')
    for i, view in enumerate(result['views']):
        if view['kind'] == '命中':
            view['page'] = page if index == i else 0
            records = db.execute('SELECT body FROM matches WHERE view=? AND ordinal>=? ORDER BY ordinal LIMIT ?',
                                 (i, view['page'] * PAGE, PAGE))
            view['rows'] = [decode(row[0]) for row in records]
        for row in view.get('rows', []):
            row.pop('ref', None)
    return dict(versions=[1], version=1, text=text, mode='future', stop=0, replayed=0, replay=False,
                total=end, processed=end, running=False, error='', result=result, reduced=True, stopped=bool(stopped))
