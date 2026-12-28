"""神图探索开发看板。只在本机运行，任务库与正式筛选器、dev-full 互相隔离。"""
import argparse
import errno
from collections import OrderedDict, deque
from contextlib import closing
from datetime import datetime
from hashlib import sha256
import heapq
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import re
import shutil
import sqlite3
import subprocess
import sys
import threading
import time
from urllib.parse import parse_qs, urlsplit
import webbrowser

sys.dont_write_bytecode = True
import discovery_results as reduced
from discovery_workbench import Workbench
from discovery_metrics import EXAMPLES, MAP_OPTIONS, MAX_COLUMNS, OPENING_GUIDE, QIN_EXAMPLE, WONDER_GUIDE
from discovery_analysis import ANALYSIS_VERSION, Collector, rule_peak
from discovery_profiles import SCRIPTS, probe_scripts
from discovery_report import index_wonders, sample, tail
from discovery_store import (BOARDS, DEFAULTS, FIELDS, VERSION, WONDER_BOARDS, Job, check_probe,
                             checkpoint, commit, compact, database, distribution, run, signature, signed)

ROOT = Path(__file__).resolve().parents[1]
SPACE = 2**32
RESERVE = 2 * 1024**3
TOP = 20
BATCH = 64
ANALYSIS_BATCH = 2048
WONDER_NAMES = {b: name for name, b in WONDER_BOARDS.items()}
DEFAULT = dict(zip(FIELDS, (0, 5, *DEFAULTS), strict=True), first=0, count=None,
               threads=min(os.cpu_count() or 1, 8))


def validate(spec):
    if not isinstance(spec, dict) or spec.keys() != DEFAULT.keys():
        raise ValueError('请提供完整的地图和运行配置')
    limits = {'script': (0, len(SCRIPTS)-1), 'size': (0, 5), 'ley': (0, 1), 'threads': (1, 128), 'rainfall': (1, 4),
              'first': (-2**31, 2**31-1), 'count': (1, SPACE)}
    for key, value in spec.items():
        if key == 'count' and value is None:
            continue
        lo, hi = limits.get(key, (1, 3))
        if type(value) is not int or not lo <= value <= hi:
            raise ValueError(f'{key} 必须是 {lo} 到 {hi} 的整数')
    return spec


def read_only(path):
    db = sqlite3.connect(path.as_uri() + '?mode=ro', uri=True)
    db.execute('BEGIN')  # 请求内的断点、直方图、榜单来自同一个 WAL 快照。
    return closing(db)


def empty_index():
    return {'global': [[] for _ in BOARDS], 'wonders': {}}


def advance(db, indexed, index):
    if 'program' in index:
        return
    # 全图与分奇观索引使用同一断点，若落后于地图事务（包括强制退出）只补尾段。
    for seq, raw in db.execute('SELECT seq,raw FROM maps WHERE seq>=? AND included=1 ORDER BY seq', (indexed,)):
        rank_one(index, seq, json.loads(raw))


def rank_one(index, seq, data):
    heaps = index['global']
    index_wonders(index['wonders'], data, TOP)
    for b, peak in enumerate(data['best']):
        if peak is None:
            continue
        entry = [-peak[0] if b == 1 else peak[0], -seq]
        if len(heaps[b]) < TOP:
            heapq.heappush(heaps[b], entry)
        elif entry > heaps[b][0]:
            heapq.heapreplace(heaps[b], entry)


def read_map(db, seq):
    return db.execute('SELECT seed,profile,raw FROM maps WHERE seq=? AND included=1', (seq,)).fetchone()


def display_rows(db, seqs, board, hist, wonder=0, lookup=read_map):
    rows = []
    for seq in seqs:
        seed, _, raw = lookup(db, seq)
        data = json.loads(raw)
        peak = data['best'][board]
        if board in WONDER_NAMES:
            source = wonder or peak[3]
            _, _, tiles, peaks = next(w for w in data['wonders'] if w[0] == source)
            peak = peaks[WONDER_NAMES[board]] if wonder else peak
        item = sample((0, -seq, seed, data['width'], peak))
        item['atLeastAsGood'] = tail(hist, board, peak[0])
        if board in WONDER_NAMES:
            item['detail'] = {'wonder': source, 'wood': peaks['wood'][0], 'tiles': [
                dict(index=i, contacts=n, biome=b, hill=bool(h), feature=f, resource=res,
                     visible=y, bonus=bonus)
                for i, n, b, h, f, res, y, bonus in tiles]}
        elif board == 1:
            item['detail'] = next(p[:2] for p in data['pairs'] if p[3:] == peak[2:4])
        elif board <= 8:
            item['detail'] = data['yields'][board-2][0]
        else:
            item['detail'] = data['luxIds'][board-9]
        item['width'] = data['width']
        rows.append(item)
    return rows


def scope_wonder(stats, groups, board, wonder, seqs, history):
    """只替换当前指标的分布；总进度、同址查询和只读历史对象保持不变。"""
    name = WONDER_NAMES.get(board)
    choices = {int(w): sum(group[name]['maps']) for w, group in groups.items() if name in group}
    if wonder == -1:
        # 默认比较同一座奇观。首次无样本时不锁定空选项。
        wonder = 15 if 15 in choices else max(choices, key=lambda w: (choices[w], -w), default=0)
    if not wonder:
        return stats, seqs, 0, choices
    local = groups.get(str(wonder), {}).get(name, {'maps': [], 'candidates': [], 'top': []})
    seqs = ([row['seq'] for row in local['top'][:TOP]] if history else
            [-row[1] for row in sorted(local['top'], reverse=True)])
    view = dict(stats)
    for key in ('maps', 'candidates', 'missing'):
        view[key] = stats[key].copy()
        view[key][board] = stats['valid'] - sum(local['maps']) if key == 'missing' else local[key]
    return view, seqs, wonder, choices


def catalog(build):
    # 名录来自同次构建的 CLI。只编译探针时仍可用编号查看榜单。
    cli = build / ('seedlab.exe' if os.name == 'nt' else 'seedlab')
    if not cli.is_file():
        return {}
    text = subprocess.check_output([cli, 'list'], encoding='utf-8', timeout=5)
    return {'leaders': re.findall(r'^LEADER_[A-Z0-9_]+ (.+?) / ', text, re.M),
            'wonders': dict(re.findall(r'^(\d+) ([^\s]+)$', text, re.M)),
            'resources': dict(re.findall(r'^(\d+) [BL] (.+)$', text, re.M))}


class Paused(Exception):
    """在提交一批数据后中断探针，不撤销已完成的工作。"""


class Changed(Exception):
    """已提交的批次保留，下一批按新采集头重新启动探针。"""


class Dashboard:
    # 仅离线对照工具可显式打开旧版采集；产品入口不允许无方案运行。
    legacy = False
    extension = '.db'
    defaults = DEFAULT

    def __init__(self, build, data, report=None, *, archives=None):
        self.data = data.resolve()
        self.data.mkdir(parents=True, exist_ok=True)
        self.probe = build / ('discovery_probe.exe' if os.name == 'nt' else 'discovery_probe')
        if not self.probe.is_file():
            raise FileNotFoundError(f'请先构建开发探针：{self.probe}')
        check_probe(self.probe)
        self.scripts = probe_scripts(self.probe)
        capability = subprocess.run([self.probe, '--singletons'], capture_output=True, timeout=5)
        self.singletons = capability.returncode == 0 and capability.stdout.strip() == b'1'
        self.catalog = catalog(build)
        self.lock = threading.Lock()
        self.pause = threading.Event()
        self.active = self.worker = None
        self.rate = 0
        self.errors = {}
        self.tasks = {}
        self.read_only = set()
        self.metrics = Workbench(self)
        # 老探针仍可浏览历史，不向不支持开局模式的构建宣传新语法。
        try:
            self.openings = self.metrics.parse(EXAMPLES['开局 · 同一套分城']).stage == '出生预测'
        except ValueError:
            self.openings = False
        try:
            self.wide_openings = self.openings and self.metrics.parse(EXAMPLES[QIN_EXAMPLE]).stage == '出生预测'
        except ValueError:
            self.wide_openings = False
        self.history = {}
        self.archives = {}
        self.analysis_lock = threading.Lock()
        self.analyses = OrderedDict()
        # 归档只提供静态快照，不继承任务路径、运行状态或旧版续跑权限。
        for path in sorted((archives or build/'archives').glob('*.json')):
            try:
                archive = json.loads(path.read_bytes())
                if (archive['format'] != 'seedlab-archive-v1' or len(archive['tops']) != 15 or
                        not isinstance(archive['previews'], dict) or archive['analysis']['version'] != ANALYSIS_VERSION or
                        archive['analysis']['valid'] != archive['stats']['valid'] or
                        archive['done'] != self.validate_job(archive['spec'])['count']):
                    raise ValueError('归档统计版本或分母不一致，请从旧库重新导出')
                self.archives['archive-' + path.stem] = archive
            except (OSError, ValueError, KeyError, TypeError) as exc:
                print(f'跳过无法读取的归档 {path.name}：{exc}', file=sys.stderr)
        # 本机启动时只校验一次二进制。压缩库使用跨平台源码签名，由调度器单独检查。
        binaries = self.binaries() if self.extension == '.db' else None
        for path in sorted(self.data.glob('scan-*' + self.extension), reverse=True):
            try:
                with read_only(path) as db:
                    spec, heaps = db.execute('SELECT spec,heaps FROM live').fetchone()
                    cache = json.loads(heaps)
                    if isinstance(cache, dict) and cache.get('program') in ('完整明细','仅结果','指标矩阵'):
                        self.metrics.programs[path.stem] = cache['program']
                        self.metrics.titles[path.stem] = cache.get('title', '')
                    elif not isinstance(cache, dict) or len(cache.get('global', [])) != len(BOARDS):
                        raise ValueError('旧版统计，请使用对应版本查看，原库未改动')
                    self.tasks[path.stem] = parsed = self.validate_job(json.loads(spec))
                    if binaries and path.stem in self.metrics.programs:
                        saved = db.execute('SELECT digest FROM checkpoint').fetchone()[0]
                        if saved != self.digest(parsed, binaries):
                            self.read_only.add(path.stem)
            except (sqlite3.Error, ValueError, TypeError) as exc:
                print(f'跳过无法读取的任务 {path.name}：{exc}', file=sys.stderr)
        if report and (report/'summary.json').is_file():
            try:
                self.load_history(report.resolve())
            except (OSError, sqlite3.Error, ValueError, KeyError, TypeError) as exc:
                print(f'跳过不完整的历史报告：{exc}', file=sys.stderr)

    def validate_job(self, spec):
        validate(spec)
        if spec['script'] >= len(self.scripts):
            raise ValueError('当前探针不支持此地图，请更新构建')
        return spec

    def load_history(self, report):
        result = json.loads((report/'summary.json').read_bytes())
        manifest = json.loads((report/'manifest.json').read_bytes())
        if manifest['version'] != VERSION or tuple(manifest['boards']) != BOARDS:
            raise ValueError('历史报告的统计口径不一致')
        plan = manifest['plan']
        self.reference = report/'discovery.db'
        with read_only(self.reference) as db:
            if (result['digest'], result['completed']) != db.execute('SELECT digest,offset FROM checkpoint').fetchone():
                raise ValueError('历史报告与数据库断点不一致')
        groups = result['discovery']['groups']
        if any('byWonder' not in group for group in groups.values()):
            raise ValueError('历史报告未按奇观分组')
        for key in sorted(groups, key=lambda k: (SCRIPTS.index(groups[k]['settings']['script']), -groups[k]['settings']['size'])):
            group = groups[key]
            spec = {**group['settings'], 'first': plan['first'], 'count': plan['count'], 'threads': result['threads']}
            spec['script'] = SCRIPTS.index(spec['script'])
            if spec['script'] >= len(self.scripts):
                continue
            self.history['report-' + key.split('/')[1]] = (spec, group, plan['seeds'] is not None)

    def binaries(self):
        files = [self.probe, Path(__file__).with_name('discovery_store.py')]
        return [sha256(p.read_bytes()).hexdigest() for p in files]

    def digest(self, spec, binaries=None):
        # 续跑和补算重新检查，防止服务运行期间重编译后把两套结果混入同一个样本。
        return signature([VERSION, reduced.FORMAT, spec, binaries or self.binaries()])

    def path(self, key):
        return self.data / (key + self.extension)

    def lookup(self, db, key, seq):
        return read_map(db, seq)

    def records(self, db, key, offset, end, limit):
        return db.execute('SELECT seq,seed,raw FROM maps WHERE included=1 '
                          'AND seq>=? AND seq<? ORDER BY seq LIMIT ?', (offset, end, limit))

    def recover_index(self, db, indexed, done, heaps):
        if indexed < done:
            advance(db, indexed, heaps)

    def minimap(self, key, seq, version=0):
        # 按任务与原始序号取值，不能用会随轮询变化的榜单行号或左侧未提交的表单。
        if not 0 <= seq < 2**63:
            raise ValueError('地图序号超出范围')
        if key in self.archives:
            archive = self.archives[key]
            spec, saved = archive['spec'], archive['previews'].get(str(seq))
            if seq >= archive['done'] or not saved:
                raise ValueError('该地图没有归档预览记录')
            seed, profile = signed(spec['first'] + seq), None
        else:
            with self.lock:
                if key in self.history:
                    path, spec = self.reference, self.history[key][0]
                elif key in self.tasks:
                    path, spec = self.path(key), self.tasks[key]
                else:
                    raise ValueError('任务不存在')
            with read_only(path) as db:
                storage = self.metrics.programs.get(key)
                row = (reduced.lookup(db, spec, seq, storage == '指标矩阵') if storage in ('仅结果','指标矩阵')
                       else self.lookup(db, key, seq))
            if not row:
                raise ValueError('该地图未入库')
            seed, profile, raw = row
            saved = json.loads(raw)
        job = Job(seq, seed, tuple(spec[k] for k in FIELDS))
        if profile is not None and profile != job.key(0):
            raise ValueError('地图与任务配置不一致')
        # 关闭读事务后再启动独立进程，不占用统计探针，不将数千格快照写入数据库。
        binary = self.probe.with_name('discovery_map' + self.probe.suffix)
        plan = self.metrics.map_plan(key, version) if key in self.metrics.programs else None
        args, payload = [binary], job.line()
        if plan and plan.opening:
            args.append('--opening')
            payload += ('\n'.join([str(int(plan.water)), *plan.opening])+'\n').encode()
        try:
            result = subprocess.run(args, input=payload, capture_output=True, timeout=10, check=True)
        except FileNotFoundError as exc:
            raise ValueError('缺少小地图工具，请重新构建 discovery_map') from exc
        except subprocess.SubprocessError as exc:
            raise ValueError('地图重建失败，请检查构建版本') from exc
        data = json.loads(result.stdout)
        if (len(saved['rng']) not in (2,4) or data['rng'][:len(saved['rng'])] != saved['rng'] or
                data['width'] != saved['width'] or data['seed'] != seed):
            raise ValueError('重建结果与原记录不一致，请使用同版本引擎')
        if plan and plan.opening:
            if not data.get('opening'):
                raise ValueError('请先重新构建支持文明开局的 discovery_map')
            same_plan = plan.reduced or saved.get('custom', [None])[0] == plan.key
            if same_plan and 'startRef' in saved and saved['startRef'] != data.get('startRef'):
                raise ValueError('重建出生点或随机终态不符，请检查引擎版本')
        # 多格奇观在最后写回时可能落空，随机终态却相同。另核对每座奇观的最小格号。
        expected = saved.get('wonders', saved.get('wonderOrigins'))
        if expected is not None:
            origins = {}
            for i, tile in enumerate(data['tiles']):
                if tile[5]:
                    origins.setdefault(tile[5], i)
            if origins != {w[0]: w[1] for w in expected}:
                raise ValueError('重建奇观与原记录不一致，请使用原版本查看')
        # 分析页只传代表位置；按需打开时再从同一条原始摘要取林丘与收益标注。
        if 'singles' in saved and 'opening' not in data:
            data['singles'] = saved['singles'].get('origins', [])
        data['benefits'] = {wid: [dict(index=t[0], hill=bool(t[3]), feature=t[4], bonus=t[7]) for t in tiles]
                            for wid, _, tiles, _ in saved.get('wonders', []) if tiles}
        return data

    def collection_changed(self):
        # 本机在批次回调中核对采集头；远端还要撤销旧的在途令牌。
        pass

    def check_program(self, resume, collection):
        if resume is not None:
            if not isinstance(resume,str) or resume not in self.tasks:
                raise ValueError('请选择已有的任务')
            if resume in self.metrics.programs:
                self.metrics.header(resume)
                return
            if not self.legacy:
                raise ValueError('旧版任务只读，请选择统计方案新建任务')
        elif collection is None:
            if not self.legacy:
                raise ValueError('请使用统计方案新建任务，不再默认计算固定榜单')
        elif not collection.explicit:
            raise ValueError('请明确指定结果、榜单、汇总、分布、前沿或概率')

    def start(self, spec=None, resume=None, collection=None):
        with self.lock:
            if self.active:
                raise ValueError('已有任务运行中，请先暂停')
            self.check_program(resume,collection)
            if shutil.disk_usage(self.data).free <= RESERVE:
                raise ValueError('剩余空间不足 2 GiB，请清理空间后再启动')
            if resume is not None:
                if not isinstance(resume, str) or resume not in self.tasks:
                    raise ValueError('只能继续已有的本地任务')
                key, spec = resume, self.tasks[resume]
                with read_only(self.path(key)) as db:
                    if self.metrics.reducer(key) and db.execute('SELECT stopped FROM reduction').fetchone()[0]:
                        raise ValueError('已经达到方案停止条件')
                    if checkpoint(db) >= (spec['count'] or SPACE):
                        raise ValueError('已到达该任务的终点')
                    if db.execute('SELECT digest FROM checkpoint').fetchone()[0] != self.digest(spec):
                        raise ValueError('计算版本已改变，请新建任务')
            else:
                self.validate_job(spec)
                if collection:
                    collection.check_settings(spec)
                key = datetime.now().strftime('scan-%Y%m%d-%H%M%S-%f')
                with closing(database(self.path(key), self.digest(spec))) as db, db:
                    db.execute('CREATE TABLE live(spec TEXT, indexed INTEGER, heaps TEXT, seconds REAL, error TEXT)')
                    db.execute("INSERT INTO live VALUES(?,0,?,0,'')", (compact(spec), compact({} if collection else empty_index())))
                self.tasks = {key: spec, **self.tasks}
            if collection is not None:
                self.metrics.register(key, collection)
            self.active = key
            self.errors.pop(key, None)
            self.rate = 0
            self.pause.clear()
            self.worker = threading.Thread(target=self.scan, args=(key, spec), name='discovery')
            self.worker.start()
            return key

    def stop(self, key):
        with self.lock:
            if not self.active or self.active != key:
                raise ValueError('该任务当前没有运行')
            self.pause.set()

    def scan(self, key, spec):
        try:
            with closing(database(self.path(key), self.digest(spec))) as db:
                config = tuple(spec[k] for k in FIELDS)
                offset, end = checkpoint(db), spec['count'] or SPACE
                indexed, raw, seconds = db.execute('SELECT indexed,heaps,seconds FROM live').fetchone()
                heaps = json.loads(raw)
                reducer = self.metrics.reducer(key)
                started = time.monotonic()
                window = deque([(started, offset)])

                def save(n):
                    nonlocal indexed
                    advance(db, indexed, heaps)
                    now = time.monotonic()
                    with db:
                        db.execute("UPDATE live SET indexed=?,heaps=?,seconds=?,error=''",
                                   (n, compact(heaps), seconds + now - started))
                    indexed = n
                    window.append((now, n))
                    while len(window) > 2 and window[1][0] < now - 5:
                        window.popleft()
                    with self.lock:
                        self.rate = round((n - window[0][1]) / max(.001, now - window[0][0]), 1)

                def publish(conn, rows):
                    # 换方案时先完成当前事务；未提交的旧批次按新列从断点重算。
                    with self.lock:
                        if self.metrics.header(key) != header:
                            raise Changed()
                        commit(conn, rows, key in self.metrics.programs)

                def progress(n):
                    save(n)
                    if n < end and self.pause.is_set():
                        raise Paused()
                    if n < end and self.metrics.header(key) != header:
                        raise Changed()
                    if n < end and shutil.disk_usage(self.data).free <= RESERVE:
                        raise RuntimeError('剩余空间不足 2 GiB，已自动暂停。清理空间后可继续。')

                def work():
                    return (Job(i, signed(spec['first'] + i), config) for i in range(offset, end))

                try:
                    while not self.pause.is_set() and offset < end:
                        header = self.metrics.header(key)
                        try:
                            if reducer:
                                size = 8 if reducer.kind == '全部可坐城格' else BATCH
                                stream = reduced.blocks(self.probe, reducer, spec, offset, end, size,
                                                        reduced.remaining(db, reducer))
                                with closing(stream):
                                    for part in stream:
                                        done, stopped = reduced.commit(db, reducer, spec['first'], offset,
                                                                       min(size, end-offset), part)
                                        offset = done
                                        if stopped:
                                            save(done)
                                            raise Paused()
                                        progress(done)
                            else:
                                run(self.probe, work, spec['threads'], 4, db, batch=BATCH, progress=progress,
                                    header=header, publish=publish)
                            break
                        except Changed:
                            offset = checkpoint(db)
                    save(checkpoint(db))  # 不满整批的尾部也必须更新。
                except Paused:
                    pass
                except Exception as exc:
                    with db:
                        db.execute('UPDATE live SET error=?', (str(exc),))
                    raise
        except Exception as exc:
            with self.lock:
                self.errors[key] = str(exc)
        finally:
            with self.lock:
                self.active = None

    def analysis(self, key):
        if key in self.metrics.programs:
            raise ValueError('请查看该任务声明的统计结果')
        if key in self.archives:
            return dict(ready=True, data=self.archives[key]['analysis'])
        profile = None
        if key in self.history:
            _, group, _ = self.history[key]
            cached = group.get('analysis', {})
            if cached.get('version') == ANALYSIS_VERSION:
                return dict(ready=True, data=cached)
            path = self.reference
            profile = 'seeds/' + key.removeprefix('report-')
        elif key in self.tasks:
            path = self.path(key)
        else:
            raise ValueError('找不到分析任务')
        # 不把统计检验放入地图生成的写事务。读者按已提交前缀增量处理，并限制单次追赶量。
        with self.analysis_lock, read_only(path) as db:
            digest, end = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
            entry = self.analyses.pop(key, None)
            if entry is None or entry[0] != digest or entry[1] > end:
                offset, index, result = 0, Collector(), None
            else:
                _, offset, index, result = entry
            if end != offset or result is None:
                if profile:
                    stats = group['stats']
                    query = db.execute('SELECT seq,seed,raw FROM maps WHERE profile=? AND included=1 '
                                       'AND seq>=? AND seq<? ORDER BY seq LIMIT ?',
                                       (profile, offset, end, ANALYSIS_BATCH + 1))
                else:
                    row = db.execute('SELECT data FROM distributions').fetchone()
                    stats = json.loads(row[0]) if row else distribution()
                    query = self.records(db, key, offset, end, ANALYSIS_BATCH + 1)
                for i, (seq, seed, raw) in enumerate(query):
                    if i == ANALYSIS_BATCH:
                        offset, result = seq, None
                        break
                    data = json.loads(raw)
                    if data['seq'] != seq:
                        raise ValueError('分析摘要与地图序号不符')
                    index.add(seed, data)
                else:
                    offset, result = end, index.report(stats)
            self.analyses[key] = (digest, offset, index, result)
            while len(self.analyses) > 4:
                self.analyses.popitem(last=False)
            if result is None:
                return dict(ready=False, processed=sum(index.folds), total=stats['valid'])
            return dict(ready=True, data=result)

    def examples(self, args):
        if args.get('id',[''])[0] in self.metrics.programs:
            raise ValueError('请查看该任务声明的统计结果')
        # 只读当前任务已提交的摘要。一次最多读取 1024 张，不为每条假设保留全量清单。
        key = args.get('id', [''])[0]
        offset = int(args.get('offset', ['0'])[0])
        if not 0 <= offset < 2**63:
            raise ValueError('样本起点超出范围')
        wonder, board, cutoff, threshold = (int(args.get(k, ['-1'])[0])
                                            for k in ('wonder', 'board', 'cutoff', 'threshold'))
        feature = args.get('feature', [''])[0]
        if not wonder:
            feature = int(feature)
        if not (0 <= wonder <= 45 and cutoff >= 1 and threshold >= 0 and
                board in ((15, 16, 17) if wonder else (9, 10))):
            raise ValueError('无效的发现条件')
        with self.lock:
            if key in self.history:
                path, profile = self.reference, 'seeds/' + key.removeprefix('report-')
            elif key in self.tasks:
                path, profile = self.path(key), None
            else:
                raise ValueError('该记录没有可读取的逐图摘要')
        rows = []
        with read_only(path) as db:
            if profile:
                query = db.execute('SELECT seq,seed,raw FROM maps WHERE included=1 AND seq>=? '
                                   'AND profile=? ORDER BY seq LIMIT 1025', (offset, profile))
            else:
                query = self.records(db, key, offset, checkpoint(db), 1025)
            for n, (seq, seed, raw) in enumerate(query):
                if n == 1024 or len(rows) == 5:
                    return dict(rows=rows, next=seq)
                data = json.loads(raw)
                peak = rule_peak(data, wonder, board, feature, cutoff, threshold)
                if peak:
                    row = sample((0, -seq, seed, data['width'], peak))
                    rows.append(dict(row, width=data['width'], wonder=wonder))
        return dict(rows=rows, next=None)

    def state(self, key='', board=0, wonder=0):
        if not 0 <= board < len(BOARDS):
            raise ValueError('榜单不存在')
        if wonder and (board not in WONDER_NAMES or not -1 <= wonder <= 45):
            raise ValueError('请在奇观产出榜选择有效的奇观')
        with self.lock:
            tasks = self.tasks
            active = self.active
            titles = self.metrics.titles.copy()
            key = key or active or next(iter(tasks), '') or next(iter(self.history), '') or next(iter(self.archives), '')
            error = self.errors.get(key, '')
            rate = self.rate if active == key else 0
            stopping = self.pause.is_set() and active == key
        menu = {**tasks, **{k: v[0] for k, v in self.history.items()},
                **{k: v['spec'] for k, v in self.archives.items()}}
        if key and key not in menu:
            raise ValueError('任务不存在')
        spec = menu.get(key, self.defaults)
        storage = self.metrics.programs.get(key)
        stats = distribution(bool(storage) or not key)
        top, done, seconds, size, custom = [], 0, 0, 0, False
        choices = {}
        reached = False
        if key in self.archives:
            archive = self.archives[key]
            if board not in range(1, 15):
                board = 9  # 旧库没有逐格收益；默认看二环粮锤，不拿旧林丘冒充新分榜。
            status, stats, done = 'history', archive['stats'], archive['done']
            top, wonder = archive['tops'][board], 0
        elif key in self.history:
            _, group, custom = self.history[key]
            stats = group['stats']
            done = stats['valid'] + stats['failed'] + stats['duplicates']
            seqs = [row['seq'] for row in group['boards'][board]['top'][:TOP]]
            stats, seqs, wonder, choices = scope_wonder(stats, group['byWonder'], board, wonder, seqs, True)
            with read_only(self.reference) as db:
                top = display_rows(db, seqs, board, stats['maps'][board], wonder)
            status = 'history'
        elif key:
            path = self.path(key)
            with read_only(path) as db:
                done = checkpoint(db)
                indexed, raw, seconds, prior = db.execute('SELECT indexed,heaps,seconds,error FROM live').fetchone()
                row = db.execute('SELECT data FROM distributions').fetchone()
                if row:
                    stats = json.loads(row[0])
                heaps = json.loads(raw)
                if storage in ('仅结果','指标矩阵'):
                    reached,stats['valid'] = db.execute('SELECT stopped,valid FROM reduction').fetchone()
                    stats['failed'] = done-stats['valid']
                elif not storage:
                    self.recover_index(db, indexed, done, heaps)
                    seqs = [-item[1] for item in sorted(heaps['global'][board], reverse=True)]
                    stats, seqs, wonder, choices = scope_wonder(stats, heaps['wonders'], board, wonder, seqs, False)
                    top = display_rows(db, seqs, board, stats['maps'][board], wonder,
                                       lambda conn, seq: self.lookup(conn, key, seq))
            size = path.stat().st_size
            if self.metrics.path(key).is_file():
                size += self.metrics.path(key).stat().st_size
            if active == key:
                status = 'stopping' if stopping else 'running'
            else:
                error = error or prior
                status = 'complete' if reached or done == (spec['count'] or SPACE) else 'paused'
                if (not storage and not self.legacy) or (status == 'paused' and key in self.read_only):
                    status = 'history'
        else:
            status = 'idle'
        return dict(id=key, tasks=menu, titles=titles, active=active, status=status, error=error, spec=spec, custom=custom,
                    archive=key in self.archives, storage=storage, stopped=bool(reached), readOnly=key in self.read_only,
                    wonder=wonder, wonderChoices=choices,
                    done=done, next=signed(spec['first'] + done), rate=rate, elapsed=round(seconds, 3),
                    free=shutil.disk_usage(self.data).free, bytes=size, board=board, top=top, stats=stats)


class Handler(BaseHTTPRequestHandler):
    assets = {'/statistics.js': ('statistics.js', 'text/javascript'), '/statistics.css': ('statistics.css', 'text/css'),
              '/discovery-bridge.js': ('discovery-bridge.js', 'text/javascript'), '/': ('discovery.html', 'text/html'), '/discovery.js': ('discovery.js', 'text/javascript'),
              '/minimap.js': ('minimap.js', 'text/javascript'), '/minimap.css': ('minimap.css', 'text/css'),
              '/theme.js': ('theme.js', 'text/javascript'), '/theme.css': ('theme.css', 'text/css'),
              '/discovery.css': ('discovery.css', 'text/css'),
              '/analysis.js': ('analysis.js', 'text/javascript'), '/analysis.css': ('analysis.css', 'text/css')}

    def log_message(self, *args):
        pass  # 避免轮询写满终端和日志。

    def send(self, status, obj, mime='application/json'):
        content = obj if isinstance(obj, bytes) else compact(obj).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', mime + '; charset=utf-8')
        self.send_header('Content-Length', str(len(content)))
        self.send_header('Cache-Control', 'no-store')
        self.send_header('X-Content-Type-Options', 'nosniff')
        # 仅由统一启动器绑定的本机主页面可嵌入；独立服务仍拒绝所有父页面。
        ancestors = getattr(self.server, 'ui_origin', None) or "'none'"
        self.send_header('Content-Security-Policy',
                         f"default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors {ancestors}")
        self.end_headers()
        self.wfile.write(content)

    def handle_request(self):
        app = self.server.app
        # Windows 上带未读请求体关闭连接，客户端可能收不到拒绝响应。只接收限长数据，校验来源后再解析。
        body = None
        if self.command == 'POST':
            length = int(self.headers.get('Content-Length', 0))
            if 0 < length <= (65536 if self.path.startswith('/api/metrics/') else 4096):
                body = self.rfile.read(length)
        host = self.headers.get('Host')
        if (host not in (f'127.0.0.1:{self.server.server_port}', f'localhost:{self.server.server_port}') or
                self.headers.get('Origin') not in (None, 'http://' + host)):
            return self.send(403, {'error': '只允许本机同源访问'})
        url = urlsplit(self.path)
        if self.command == 'GET':
            if url.path == '/api/metrics':
                args = parse_qs(url.query)
                return self.send(200, app.metrics.fetch(args.get('id', [''])[0], int(args.get('version', [0])[0]),
                                                        int(args.get('view',[-1])[0]), int(args.get('page',[0])[0])))
            if url.path == '/api/minimap':
                args = parse_qs(url.query)
                return self.send(200, app.minimap(args.get('id', [''])[0], int(args.get('seq', ['-1'])[0]),
                                                  int(args.get('version', [0])[0])))
            if url.path in self.assets:
                file, mime = self.assets[url.path]
                return self.send(200, (ROOT/'web'/file).read_bytes(), mime)
            if url.path == '/api/config':
                examples = {k:v for k,v in EXAMPLES.items() if (app.openings or '对象 = 文明开局' not in v)
                            and (app.wide_openings or k != QIN_EXAMPLE)}
                guide = OPENING_GUIDE if app.openings else ''
                if app.wide_openings:
                    guide += '\n' + WONDER_GUIDE
                return self.send(200, dict(defaults=app.defaults, metricExamples=examples,
                                           openingGuide=guide, metricLimit=MAX_COLUMNS if app.wide_openings else 16,
                                           mapOptions=MAP_OPTIONS, randomRain=True, atlasUI=True,
                                           scripts=app.scripts, boards=BOARDS, wonderBoards=WONDER_BOARDS,
                                           uiOrigin=getattr(self.server, 'ui_origin', None), scriptKeys=SCRIPTS[:len(app.scripts)],
                                           analysis=ANALYSIS_VERSION, singletons=app.singletons,
                                           freeFrontier=app.probe.with_name('discovery_frontier'+app.probe.suffix).is_file(),
                                           top=TOP, **app.catalog))
            if url.path == '/api/examples':
                return self.send(200, app.examples(parse_qs(url.query)))
            if url.path == '/api/analysis':
                return self.send(200, app.analysis(parse_qs(url.query).get('id', [''])[0]))
            if url.path == '/api/state':
                args = parse_qs(url.query)
                return self.send(200, app.state(args.get('id', [''])[0], int(args.get('board', [0])[0]),
                                                int(args.get('wonder', [0])[0])))
        elif url.path in ('/api/metrics/frontier', '/api/metrics/check', '/api/metrics/apply', '/api/metrics/start', '/api/metrics/pause'):
            if not body or self.headers.get_content_type() != 'application/json':
                raise ValueError('请提交统计方案和任务信息')
            data = json.loads(body)
            if not isinstance(data, dict):
                raise ValueError('无效的统计方案请求')
            if url.path == '/api/metrics/frontier':
                from discovery_frontier import query
                return self.send(200, query(app.metrics, data))
            if url.path == '/api/metrics/pause':
                return self.send(200, app.metrics.pause(data.get('id'), data.get('version'), data.get('paused')))
            if url.path == '/api/metrics/apply':
                return self.send(200, app.metrics.update(data.get('id'), data.get('text'),
                                                       data.get('mode', 'future'), data.get('seeds')))
            plan = app.metrics.parse(data.get('text'))
            if url.path == '/api/metrics/check':
                return self.send(200, app.metrics.preview(data.get('id'), plan))
            if not isinstance(data.get('spec'), dict):
                raise ValueError('请提供地图设置')
            plan.check_settings(data['spec'])
            return self.send(200, {'id':app.start(data['spec'], collection=plan)})
        elif url.path in ('/api/start', '/api/resume', '/api/pause'):
            if not body or self.headers.get_content_type() != 'application/json':
                raise ValueError('请提交有效的 JSON 配置')
            data = json.loads(body)
            if url.path == '/api/start':
                key = app.start(data)
            elif not isinstance(data, dict) or not isinstance(data.get('id'), str):
                raise ValueError('请选择任务')
            elif url.path == '/api/resume':
                key = app.start(resume=data['id'])
            else:
                key = data['id']
                app.stop(key)
            return self.send(200, {'id': key})
        self.send(404, {'error': '页面不存在'})

    def do_GET(self):
        try:
            self.handle_request()
        except (ValueError, RecursionError) as exc:
            self.send(400, {'error': str(exc)})
        except (ConnectionResetError, BrokenPipeError):
            pass
        except (sqlite3.Error, OSError) as exc:
            self.send(500, {'error': str(exc)})

    do_POST = do_GET


class LocalServer(ThreadingHTTPServer):
    # Windows 上不允许两个服务同时占用同一端口。
    allow_reuse_address = os.name != 'nt'


def server(app, port):
    http = LocalServer(('127.0.0.1', port), Handler)
    http.app = app
    return http


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT/'build-discovery')
    parser.add_argument('--data', type=Path, help='任务库目录，默认在构建目录下的 live')
    parser.add_argument('--report', type=Path, help='可选的 dev-full 已完成报告目录')
    parser.add_argument('--port', type=int, default=8766)
    parser.add_argument('--open', action='store_true', help='打开系统浏览器')
    args = parser.parse_args()
    build = args.build.resolve()
    app = Dashboard(build, args.data or build/'live', args.report or build/'dev-full-check')
    try:
        http = server(app, args.port)
    except OSError as exc:
        if exc.errno != errno.EADDRINUSE:
            raise
        parser.error(f'端口 {args.port} 已被占用。若统计服务已启动，请直接访问 http://127.0.0.1:{args.port}/')
    with http:
        url = f'http://127.0.0.1:{http.server_port}/'
        print(f'探索统计：{url}  任务库：{app.data}  Ctrl+C 暂停并退出', flush=True)
        if args.open:
            webbrowser.open(url)
        try:
            http.serve_forever()
        except KeyboardInterrupt:
            pass
        finally:
            app.pause.set()
            if app.worker:
                app.worker.join()


if __name__ == '__main__':
    main()
