"""复用看板的任务读接口。方案历史和补算列另存，不改旧任务的签名与扫描断点。"""
from collections import OrderedDict
from contextlib import closing
import json
import shutil
import sqlite3
import subprocess
import threading
import time
import zlib

import discovery_results as reduced
from discovery_metrics import Collector, Plan
from discovery_store import FIELDS, Job, checkpoint, compact, signature


class Workbench:
    def __init__(self, app):
        self.app = app
        self.lock = threading.Lock()
        self.cache = OrderedDict()
        self.headers = {}
        self.programs = {}
        self.titles = {}
        self.reducers = {}
        self.frontier_slot = threading.BoundedSemaphore(1)

    def register(self, key, plan):
        if plan is None:
            return
        with closing(sqlite3.connect(self.app.path(key))) as db, db:
            if plan.reduced:
                reduced.initialize(db, plan)
                self.reducers[key] = plan
            else:
                self.save(key, plan)
            # 记录列表保留建任务时的名称；方案卡片显示当前查看版本的名称。
            db.execute('UPDATE live SET heaps=?', (compact(dict(program=plan.storage, title=plan.name[:48])),))
        self.programs[key] = plan.storage
        self.titles[key] = plan.name[:48]

    def reducer(self, key):
        if self.programs.get(key) not in ('仅结果', '指标矩阵'):
            return None
        if key not in self.reducers:
            with closing(sqlite3.connect(self.app.path(key))) as db:
                text = db.execute('SELECT text FROM reduction').fetchone()[0]
            self.reducers[key] = Plan(text, self.app.catalog, scripts=self.app.scripts)
        return self.reducers[key]

    def path(self, key):
        return self.app.path(key).with_suffix(self.app.extension + '.metrics')

    def header(self, key):
        # 启动、写入与切换均由任务锁串行。读取视图不触发探针编译。
        if plan := self.reducer(key):
            return plan.header
        if key not in self.headers:
            head = None
            if self.path(key).is_file():
                with closing(sqlite3.connect(self.path(key))) as db:
                    row = db.execute('SELECT header FROM plans ORDER BY id DESC LIMIT 1').fetchone()
                    head = row[0] if row else None
            if key in self.programs and not head:
                raise ValueError('统计方案侧库缺失，不能继续运行')
            self.headers[key] = head
        return self.headers[key]

    def map_plan(self, key, version):
        # 只用已保存的方案。旧版榜单不可套用新版本或编辑区尚未提交的分城条件。
        if self.programs.get(key) in ('仅结果', '指标矩阵'):
            if version not in (0, 1):
                raise ValueError('方案版本不存在')
            return self.reducer(key)
        if not self.path(key).is_file():
            return None
        with closing(sqlite3.connect(self.path(key))) as db:
            row = db.execute('SELECT text FROM plans WHERE ?=0 OR id=? ORDER BY id DESC LIMIT 1',
                             (version, version)).fetchone()
        if not row:
            raise ValueError('方案版本不存在')
        return Plan(row[0], self.app.catalog, scripts=self.app.scripts)

    def parse(self, text):
        return Plan(text, self.app.catalog, self.app.probe, self.app.scripts)

    def preview(self, key, plan):
        info = dict(name=plan.name, kind=plan.kind, names=plan.names, settings=plan.settings,
                    collect=bool(plan.schema), views=plan.output_count, storage=plan.storage,
                    stage=plan.stage, explicit=plan.explicit, stopAfter=plan.stop_after,
                    outputs=[dict(kind=k,name=n,limit=plan.limits.get(i,plan.limit) if k in ('排行榜','分组榜') else None)
                             for i,(k,n,_) in enumerate(plan.views)] + [dict(kind='概率',name=n) for n in plan.tests] +
                            [dict(kind='统计量',name=n) for n in plan.scalars])
        if not isinstance(key, str) or key not in self.app.tasks:
            return info
        with self.app.lock:
            info['newTaskOnly'] = plan.reduced or self.programs.get(key) != '完整明细' or key in self.app.read_only
            info['differentMap'] = any(self.app.tasks[key][k] != v for k,v in plan.settings.items())
            if info['newTaskOnly']:
                return info
            if plan.schema:
                projection = self.projection(key, plan) or [None]*len(plan.columns)
                info['newColumns'] = [name for name,i in zip(plan.columns, projection) if not i]
        return info

    def projection(self, key, plan):
        # 采集头指向首次登记它的完整定义；后面保存的视图可能只使用其中几列。
        header = self.header(key)
        if header:
            with closing(sqlite3.connect(self.path(key))) as db:
                row = db.execute('SELECT schema FROM plans WHERE header=? AND schema IS NOT NULL ORDER BY id LIMIT 1',
                                 (header,)).fetchone()
                if row:
                    return plan.projection(json.loads(row[0]))

    def invalidate(self, key):
        # 读缓存中的投影只认识建表时已有的版本。旧视图重开时也要能使用新增列和补算结果。
        for identity in list(self.cache):
            if identity[0] == key:
                self.cache.pop(identity).cancel.set()

    def pause(self, key, version, paused):
        if (not isinstance(key,str) or self.programs.get(key) != '完整明细' or key in self.app.read_only
                or not self.path(key).is_file() or type(paused) is not bool):
            raise ValueError('请选择需要暂停或恢复的补算任务')
        with self.lock, closing(sqlite3.connect(self.path(key))) as db, db:
            row = db.execute('SELECT id,mode FROM plans ORDER BY id DESC LIMIT 1').fetchone()
            if not row or type(version) is not int or row[0] != version or row[1] == 'future':
                raise ValueError('只能控制当前版本的历史补算')
            db.execute('UPDATE plans SET paused=? WHERE id=?', (paused, version))
            self.invalidate(key)
        return dict(id=key, version=version, paused=paused)

    def save(self, key, plan, mode='future', seeds=None):
        if key not in self.app.tasks:
            raise ValueError('请选择含逐图数据的统计任务')
        if mode not in ('future', 'all', 'selected'):
            raise ValueError('请选择补算范围')
        spec = self.app.tasks[key]
        with closing(sqlite3.connect(self.app.path(key))) as source:
            saved, done = source.execute('SELECT digest,offset FROM checkpoint').fetchone()
            if saved != self.app.digest(spec):
                raise ValueError('计算或统计版本已改变，不能更新或补算该任务')
        plan.check_settings(spec)
        selected = []
        if mode == 'selected':
            if not isinstance(seeds, list) or not 1 <= len(seeds) <= 1000:
                raise ValueError('请填写 1–1000 个本任务已完成的地图种子')
            for seed in seeds:
                if type(seed) is not int or not -2**31 <= seed < 2**31 or (seed-spec['first']) % 2**32 >= done:
                    raise ValueError('候选种子不在已完成区间内')
                selected.append((seed-spec['first']) % 2**32)
        # 即使旧头是超集，也不继续采集已经删掉的昂贵指标。投影只用于读取历史。
        header = plan.header
        with self.lock:
            with closing(sqlite3.connect(self.path(key))) as db, db:
                db.execute('''CREATE TABLE IF NOT EXISTS plans(id INTEGER PRIMARY KEY, text TEXT, schema TEXT,
                              header TEXT, mode TEXT, selected TEXT, stop INTEGER, paused INTEGER DEFAULT 0)''')
                db.execute('''CREATE TABLE IF NOT EXISTS patches(schema TEXT, seq INTEGER, body BLOB,
                              PRIMARY KEY(schema,seq)) WITHOUT ROWID''')
                version = db.execute('INSERT INTO plans(text,schema,header,mode,selected,stop) VALUES(?,?,?,?,?,?)',
                                     (plan.text, compact(plan.schema) if plan.schema else None, header, mode,
                                      compact(sorted(set(selected))), done)).lastrowid
            self.headers[key] = header
            self.invalidate(key)
        return version

    def update(self, key, text, mode, seeds):
        plan = self.parse(text)
        with self.app.lock:
            if not isinstance(key, str) or key not in self.app.tasks:
                raise ValueError('请先选择统计任务')
            if self.programs.get(key) != '完整明细' or plan.reduced or key in self.app.read_only:
                raise ValueError('仅完整明细任务可在线更新；其他存储模式或切换存储策略请新建任务')
            if not plan.explicit:
                raise ValueError('请明确指定结果、榜单、汇总、分布、前沿或概率')
            prior = self.header(key)
            version = self.save(key, plan, mode, seeds)
            changed = prior != self.header(key)
            if key == self.app.active and changed:
                self.app.collection_changed()
        return dict(id=key, version=version, changed=changed)

    def fetch(self, key, version=0, index=-1, page=0):
        if key not in self.app.tasks:
            raise ValueError('仅支持有逐图摘要的本机或分布式任务')
        if self.programs.get(key) in ('仅结果', '指标矩阵'):
            if version not in (0,1):
                raise ValueError('方案版本不存在')
            with closing(sqlite3.connect(self.app.path(key))) as db:
                db.execute('BEGIN')
                return reduced.fetch(db,index,page)
        with self.lock:
            if not self.path(key).exists():
                return dict(versions=[])
            with closing(sqlite3.connect(self.path(key))) as db:
                versions = [r[0] for r in db.execute('SELECT id FROM plans ORDER BY id DESC')]
                if not versions:
                    return dict(versions=[])
                rev = version or versions[0]
                if rev not in versions:
                    raise ValueError('方案版本不存在')
                text, mode, seeds, stop, paused = db.execute(
                    'SELECT text,mode,selected,stop,paused FROM plans WHERE id=?', (rev,)).fetchone()
                # 浏览旧版只读已存数据，不能再次启动当时选择的全量补算。
                replay = (rev == versions[0] and mode != 'future' and key in self.programs
                          and key not in self.app.read_only)
                if (key, rev) not in self.cache:
                    schemas = [json.loads(r[0]) for r in db.execute('SELECT DISTINCT schema FROM plans WHERE schema IS NOT NULL')]
            with closing(sqlite3.connect(self.app.path(key))) as db:
                end = checkpoint(db)
            identity = (key, rev)
            state = self.cache.get(identity)
            if state is None:
                plan = Plan(text, self.app.catalog, scripts=self.app.scripts)
                if not plan.explicit and key not in self.programs:
                    plan.views.append(('排行榜',plan.names[0],[(plan.names[0],1)]))
                state = View(self, key, plan, {signature(s): s for s in schemas},
                             mode if replay and not paused else 'future', set(json.loads(seeds)), stop)
                self.cache[identity] = state
            self.cache.move_to_end(identity)
            while len(self.cache) > 3:
                self.cache.popitem(last=False)[1].cancel.set()
            if not state.running and not state.error and state.cursor < end:
                state.running = True
                threading.Thread(target=state.scan, args=(end,), name='metric-view', daemon=True).start()
            return dict(versions=versions, version=rev, text=text, mode=mode, stop=stop,
                        replay=replay, paused=bool(paused), total=end, running=state.running,
                        error=state.error, **state.published)


class View:
    def __init__(self, bench, key, plan, schemas, mode, seeds, stop):
        self.bench, self.key, self.plan = bench, key, plan
        self.mode, self.seeds, self.stop = mode, seeds, stop
        self.collector = Collector(plan, schemas)
        self.app = bench.app
        self.cancel = threading.Event()
        self.running, self.error = False, ''
        self.cursor = self.replayed = 0
        self.publish()

    def publish(self):
        self.published = dict(processed=self.cursor, replayed=self.replayed, result=self.collector.report())

    def supplement(self, rows):
        if not rows:
            return
        key = self.plan.key
        if all(self.collector.includes(row[2]) for row in rows):
            return
        by_seq = {seq: data for seq,_,data in rows if not self.collector.includes(data)}
        with closing(sqlite3.connect(self.bench.path(self.key))) as db:
            keys = self.collector.saved_keys if self.plan.schema else ['fact:'+name for name in self.plan.required_facts]
            for schema in keys:
                for seq,body in db.execute('SELECT seq,body FROM patches WHERE schema=? AND seq BETWEEN ? AND ?',
                                           (schema, rows[0][0], rows[-1][0])):
                    if seq in by_seq and not self.collector.includes(by_seq[seq]):
                        value = json.loads(zlib.decompress(body))
                        if self.plan.schema:
                            self.collector.combine(by_seq[seq], value)
                        else:
                            by_seq[seq].setdefault(schema[5:],value)
        missing = [(seq, seed, data) for seq,seed,data in rows if seq < self.stop
                   and (self.mode == 'all' or self.mode == 'selected' and seq in self.seeds)
                   and not self.collector.includes(data)]
        if not missing:
            return
        # 补算明确由看板本机完成；只重建缺失的样本。整批一致性通过后才提交，不写扫描进度。
        spec = self.app.tasks[self.key]
        config = tuple(spec[k] for k in FIELDS)
        for i in range(0, len(missing), 32):
            if self.cancel.is_set():
                return
            if shutil.disk_usage(self.app.data).free <= max(2 << 30, getattr(self.app, 'reserve', 0)):
                raise ValueError('剩余空间不足，已停止补算')
            batch = missing[i:i+32]
            inputs = self.plan.header.encode() + b''.join(Job(seq, seed, config).line() for seq,seed,_ in batch)
            proc = subprocess.run([self.app.probe, '2', '4', '4', '--metrics'], input=inputs,
                                  capture_output=True, timeout=120)
            lines = proc.stdout.splitlines()
            if proc.returncode or len(lines) != len(batch)+1:
                raise ValueError('补算探针失败：' + proc.stderr.decode(errors='replace')[-300:])
            updates = []
            for (seq, _, data), line in zip(batch, lines):
                generated = json.loads(line)
                columns = generated.pop('custom', None)
                # 允许补算比原先多生成资源，反之也允许；共同的随机数前缀和所有奇观位置必须一致。
                size = min(len(generated.get('rng',[])),len(data.get('rng',[])))
                wrong_columns = self.plan.schema and (not columns or columns[0] != key)
                if (wrong_columns or size not in (2,4) or generated['rng'][:size] != data['rng'][:size]
                        or any(generated.get(k) != data.get(k) for k in ('seq','width','wonderOrigins'))):
                    raise ValueError(f'第 {seq+1} 张地图与原摘要不符，停止补算')
                if self.plan.schema:
                    data['custom'] = columns
                    updates.append((key, seq, reduced.encode(columns)))
                else:
                    for name in self.plan.required_facts:
                        if name not in data:
                            data[name] = generated[name]
                            updates.append(('fact:'+name,seq,reduced.encode(data[name])))
            with self.bench.lock:
                if self.cancel.is_set():
                    return
                with closing(sqlite3.connect(self.bench.path(self.key))) as db, db:
                    db.executemany('INSERT OR IGNORE INTO patches VALUES(?,?,?)', updates)
                self.replayed += len(batch)
                # 已打开的历史视图下次读取时可使用刚补算的列，不启动第二次补算。
                for identity in list(self.bench.cache):
                    if identity[0] == self.key and self.bench.cache[identity] is not self:
                        self.bench.cache.pop(identity).cancel.set()

    def scan(self, end):
        try:
            last = time.monotonic()
            while self.cursor < end and not self.cancel.is_set():
                # 分段释放读快照，让主扫描能够继续提交并回收 WAL。
                limit = min(end, self.cursor + (64 if self.plan.schema else 512))
                with closing(sqlite3.connect(self.app.path(self.key).as_uri()+'?mode=ro', uri=True)) as db:
                    rows = [(seq, seed, json.loads(raw)) for seq,seed,raw in
                            self.app.records(db, self.key, self.cursor, limit, limit-self.cursor)]
                self.supplement(rows)
                if self.cancel.is_set():
                    return
                if self.key in self.app.read_only or not reduced.replay(self.app.probe, self.collector, rows):
                    for seq, seed, data in rows:
                        if self.cancel.is_set():
                            return
                        self.collector.add(seq, seed, data)
                self.cursor = limit
                if time.monotonic()-last > .5:
                    self.publish()
                    last = time.monotonic()
            self.publish()
        except Exception as exc:
            self.error = str(exc)
        finally:
            with self.bench.lock:
                self.running = False
