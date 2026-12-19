"""按需在独立进程追赶分析索引；看板优先返回上次完整快照，不在接收线程重算。"""
from collections import Counter, defaultdict
from hashlib import sha256
import json
import multiprocessing as mp
from pathlib import Path
import signal
import threading
import time
import zlib

import blocks
import discovery_analysis as analysis
from discovery_store import add
from discovery_web import read_only


class Index(analysis.Collector):
    """追赶数百万张旧记录时先给出部分报告，不能拿整库分母或整库联合分布代替前缀。"""
    def __init__(self):
        super().__init__()
        self.joint = []

    def add(self, seed, data):
        super().add(seed, data)
        peaks = data['joint']
        while len(self.joint) < len(peaks):
            self.joint.append([])
        best = -1
        for n in reversed(range(len(peaks))):
            if peaks[n]:
                best = max(best, peaks[n][0])
            if best >= 0:
                add(self.joint[n], best)

    def snapshot(self, stats=None):
        if stats is not None and self.joint != stats['joint']:
            raise ValueError('分析联合分布与入库分布不一致')
        return self.report(stats or dict(valid=sum(self.folds), joint=self.joint))


# 文件仅含数据，保留计数器、元组键和默认工厂，不反序列化可执行对象。
TYPES = {cls.__name__: cls for cls in (Index, analysis.Leaders, analysis.Frontier,
                                      analysis.Relations, analysis.SingletonStats)}
VERSION = sha256(Path(analysis.__file__).read_bytes() + b'json-2').hexdigest()[:12]


def encode(value):
    if isinstance(value, (list, tuple)):
        items = [encode(x) for x in value]
        return items if isinstance(value, list) else {'tuple': items}
    if isinstance(value, dict):
        factory = value.default_factory.__name__ if isinstance(value, defaultdict) else ''
        return {'map': [[encode(k), encode(v)] for k, v in value.items()],
                'counter': isinstance(value, Counter), 'factory': factory}
    if type(value).__name__ in TYPES:
        return {'type': type(value).__name__, 'fields': encode(vars(value))}
    return value


def decode(obj):
    if 'tuple' in obj:
        return tuple(obj['tuple'])
    if 'map' in obj:
        items = dict(obj['map'])
        if obj['counter']:
            return Counter(items)
        if obj['factory']:
            return defaultdict({'list': list, **TYPES}[obj['factory']], items)
        return items
    value = TYPES[obj['type']]()
    if obj['fields'].keys() != vars(value).keys():
        raise ValueError('分析索引结构不兼容')
    vars(value).update(obj['fields'])
    return value


def publish(path, value):
    body = zlib.compress(json.dumps(value, ensure_ascii=False, separators=(',', ':')).encode(), 1)
    tmp = path.with_suffix('.tmp')
    tmp.write_bytes(body)
    # Windows 上读者可能正打开旧快照，稍后再做原子替换。
    for _ in range(10):
        try:
            tmp.replace(path)
            return
        except PermissionError:
            time.sleep(.03)
    tmp.replace(path)


def restore(path, end):
    try:
        offset, index = json.loads(zlib.decompress(path.read_bytes()), object_hook=decode)
        if isinstance(index, Index) and index.last_seq < offset <= end:
            return offset, index
    except (OSError, ValueError, TypeError, KeyError, AttributeError, zlib.error):
        pass  # 缓存被清理或损坏时，从原始压缩块重建。
    return 0, Index()


def calculate(path, folder, digest, wakeup, progress, stop, published):
    signal.signal(signal.SIGINT, signal.SIG_IGN)  # 由主进程通知保存断点并退出。
    index_file = folder/'index.z'
    index = None
    last_report = time.monotonic()
    while True:
        if not wakeup.wait(10) or stop.is_set():
            if index is not None and saved != offset:
                publish(index_file, [offset, encode(index)])
            return
        wakeup.clear()
        # 分母和目标断点来自同一个快照。追赶期间分批释放读事务，避免 WAL 长期无法回收。
        with read_only(path) as db:
            current, end = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
            spec = json.loads(db.execute('SELECT spec FROM live').fetchone()[0])
            stats = json.loads(db.execute('SELECT data FROM distributions').fetchone()[0])
        if current != digest:
            raise ValueError('分析任务版本已变化')
        if index is None:
            offset, index = restore(index_file, end)
            saved, last = offset, time.monotonic()
        elif offset > end:
            raise ValueError('分析任务断点回退')
        elif offset == end:
            continue
        while offset < end and not stop.is_set():
            target = min(offset + 2048, end)
            with read_only(path) as db:
                rows = list(blocks.records(db, spec, offset, target, target-offset))
            for seq, seed, raw in rows:
                data = json.loads(raw)
                if data['seq'] != seq:
                    raise ValueError('分析摘要与地图序号不符')
                index.add(seed, data)
            offset = progress.value = target
            if published < offset < end and time.monotonic() - last_report >= 12:
                publish(folder/'report.z', dict(offset=offset, data=index.snapshot()))
                published, last_report = offset, time.monotonic()
            if time.monotonic() - last >= 30:
                publish(index_file, [offset, encode(index)])
                saved, last = offset, time.monotonic()
        if offset == end:
            publish(folder/'report.z', dict(offset=end, data=index.snapshot(stats)))
            published, last_report = end, time.monotonic()
        if stop.is_set():
            wakeup.set()


class Cache:
    def __init__(self, root):
        self.root = root
        self.ctx = mp.get_context('spawn')
        self.stop = self.ctx.Event()
        self.lock = threading.Lock()
        self.jobs = {}

    def fetch(self, path):
        with read_only(path) as db:
            digest, end = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
        folder = self.root / (path.stem + '-' + VERSION + '-' + sha256(digest.encode()).hexdigest()[:16])
        result = dict(ready=False, processed=0, total=end)
        try:
            cached = json.loads(zlib.decompress((folder/'report.z').read_bytes()))
            if 0 <= cached['offset'] <= end and cached['data']['version'] == analysis.ANALYSIS_VERSION:
                result.update(processed=cached['offset'], data=cached['data'], ready=cached['offset'] == end)
        except (OSError, KeyError, TypeError, ValueError, zlib.error):
            pass
        if result['ready']:
            return result
        with self.lock:
            if self.stop.is_set():
                return result
            for key, (p, _, _) in list(self.jobs.items()):
                if not p.is_alive():
                    del self.jobs[key]
                    if key == folder and p.exitcode:
                        raise ValueError('后台分析中断，请查看启动窗口中的提示')
            if folder not in self.jobs and len(self.jobs) < 2:
                folder.mkdir(parents=True, exist_ok=True)
                signal, progress = self.ctx.Event(), self.ctx.Value('Q', 0)
                args = (path, folder, digest, signal, progress, self.stop, result['processed'])
                p = self.ctx.Process(target=calculate, args=args, daemon=True)
                p.start()
                self.jobs[folder] = p, signal, progress
            if folder in self.jobs:
                _, signal, progress = self.jobs[folder]
                signal.set()
                if 'data' not in result:
                    result['processed'] = progress.value
        return result

    def close(self):
        with self.lock:
            self.stop.set()
            for p, signal, _ in self.jobs.values():
                signal.set()
                p.join(10)
                if p.is_alive():
                    p.terminate()
                    p.join()
            self.jobs.clear()
