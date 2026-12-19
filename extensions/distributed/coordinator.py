"""Windows 分布式探索看板：通过私有隧道收取 Mac 压缩块，离线也能查询。"""
from collections import OrderedDict, deque
from contextlib import suppress
from datetime import datetime
from hashlib import sha256
from http.server import BaseHTTPRequestHandler
import json
from pathlib import Path
import secrets
import shutil
import sqlite3
import sys
import threading
import time

import blocks
import discovery_results as reduced
import bundle
from worker import BLOCK, MAX_BODY, block_size
from discovery_store import VERSION, checkpoint, compact, signature
from discovery_web import Dashboard, DEFAULT, LocalServer, SPACE, read_only

OFFLINE = 15


class StreamDashboard(Dashboard):
    extension = '.sdb'

    def __init__(self, build, data, reserve=20 * 2**30, defaults=None):
        super().__init__(build, data, archives=data/'archives')
        if not self.singletons:
            raise ValueError('分布式看板需要含孤品分析的新版探针')
        self.defaults = self.validate_job(dict(DEFAULT, threads=10) if defaults is None else defaults)
        self.reserve = reserve
        self.package = bundle.load(self.probe)
        self.engine = self.package['engine']
        self.token = secrets.token_hex(32)
        self.last_seen = float('-inf')
        self.run_id = ''
        self.db = None
        self.cache = OrderedDict()
        self.read_lock = threading.Lock()
        self.window = deque()
        self.insights = None
        for key, spec in list(self.tasks.items()):
            try:
                with read_only(self.path(key)) as db:
                    digest, done = db.execute('SELECT digest,offset FROM checkpoint').fetchone()
                    if db.execute('SELECT indexed FROM live').fetchone()[0] != done:
                        raise ValueError('压缩库榜单与断点不一致')
                    if digest != self.digest(spec):
                        self.read_only.add(key)
            except (sqlite3.Error, TypeError, ValueError) as exc:
                del self.tasks[key]
                print(f'跳过损坏的统计记录 {key}：{exc}', file=sys.stderr)

    def digest(self, spec):
        # 任务兼容性取决于计算源码、汇总口径和块格式，不依赖 Windows 可执行文件的时间戳。
        return signature([blocks.FORMAT, reduced.FORMAT, BLOCK, self.engine, VERSION, spec])

    def analysis(self, key):
        if self.insights is not None and key in self.tasks and key not in self.metrics.programs:
            return self.insights.fetch(self.path(key))
        return super().analysis(key)

    def records(self, db, key, offset, end, limit):
        return blocks.records(db, self.tasks[key], offset, end, limit)

    def recover_index(self, db, indexed, done, heaps):
        # 压缩库的榜单和断点原子提交，不存在本地逐行库的待补尾段。
        if indexed != done:
            raise ValueError('压缩库榜单与断点不一致，拒绝显示混合结果')

    def lookup(self, db, key, seq):
        # 仅缓存已提交的不变行。缓存键不使用榜单名次，切换任务及小地图不会串图。
        if seq >= checkpoint(db):
            return None
        with self.read_lock:
            if (key, seq) in self.cache:
                self.cache.move_to_end((key, seq))
                return self.cache[key, seq]
        row = next(self.records(db, key, seq, seq + 1, 1), None)
        if not row:
            return None
        result = row[1], blocks.profile(self.tasks[key]), row[2]
        with self.read_lock:
            self.cache[key, seq] = result
            if len(self.cache) > 512:
                self.cache.popitem(last=False)
        return result

    def online(self):
        return time.monotonic() - self.last_seen < OFFLINE

    def disconnected(self):
        # SSH 已退出时不等心跳超时。允许下一次连接重新领取当前任务。
        with self.lock:
            self.last_seen = float('-inf')
            self.run_id = ''
            self.rate = 0

    def state(self, key='', board=0, wonder=0):
        result = super().state(key, board, wonder)
        online = self.online()
        with self.lock:
            step = block_size(self.metrics.header(result['id'])) if result['id'] in self.tasks else BLOCK
        result['stream'] = dict(online=online, block=step, reserve=self.reserve, drive=self.data.drive,
                                engine=self.engine[:10], readOnly=result['id'] in self.read_only)
        if result['id'] in self.read_only and result['status'] == 'paused':
            result['status'] = 'history'
        if result['id'] in self.tasks:
            with suppress(FileNotFoundError):
                result['bytes'] += Path(str(self.path(result['id'])) + '-wal').stat().st_size
        if result['status'] == 'running' and not online:
            result.update(status='waiting', rate=0)
        return result

    def check_space(self):
        if shutil.disk_usage(self.data).free <= self.reserve:
            raise ValueError(f'Windows 剩余空间不足 {self.reserve/2**30:g} GiB，清理空间后可继续')

    def collection_changed(self):
        # 下一次回传时旧令牌失效，工作端重新拉取已提交断点和最新采集列。
        self.run_id = ''

    def start(self, spec=None, resume=None, collection=None):
        with self.lock:
            if self.active:
                raise ValueError('已有任务运行中，请先暂停')
            if not self.online():
                raise ValueError('请先连接 Mac 计算节点')
            self.check_space()
            self.check_program(resume,collection)
            if resume is None:
                spec = self.validate_job(spec)
                key = datetime.now().strftime('scan-%Y%m%d-%H%M%S-%f')
                if collection:
                    collection.check_settings(spec)
                blocks.create(self.path(key), spec, self.digest(spec), bool(collection))
            else:
                if not isinstance(resume, str):
                    raise ValueError('请选择已有的压缩任务')
                if resume in self.read_only:
                    raise ValueError('历史引擎记录仅供查询，请从下一张新建统计')
                if resume not in self.tasks:
                    raise ValueError('请选择已有的压缩任务')
                key, spec = resume, self.tasks[resume]
            if resume is None:
                self.tasks = {key: spec, **self.tasks}
            if collection is not None:
                self.metrics.register(key, collection)
            self.db = blocks.writer(self.path(key), spec, self.digest(spec), bool(self.metrics.reducer(key)))
            self.active = key
            self.errors.pop(key, None)
            self.rate = 0
            self.window.clear()
            return key

    def _finish(self, message=''):
        if message:
            self.errors[self.active] = message
            with suppress(sqlite3.Error), self.db:
                self.db.execute('UPDATE live SET error=?', (message,))
        self.db.close()
        self.db = self.active = None
        self.run_id = ''
        self.rate = 0

    def stop(self, key):
        with self.lock:
            if not self.active or key != self.active:
                raise ValueError('该任务当前没有运行')
            # 正在提交的块已经结束。丢弃未确认的在途块，旧运行令牌不可写入下一轮。
            self._finish()

    def pull(self):
        with self.lock:
            now = time.monotonic()
            self.last_seen = now
            if not self.active:
                return {}
            # 每次拉取都重新分配写入令牌。旧连接延迟到达的块不能进入新会话。
            self.run_id = secrets.token_hex(16)
            offset = checkpoint(self.db)
            self.window.clear()
            self.window.append((now, offset))
            self.rate = 0
            job = dict(run=self.run_id, spec=self.tasks[self.active], offset=offset,
                       metrics=self.metrics.header(self.active))
            if plan := self.metrics.reducer(self.active):
                job['reduce'] = dict(text=plan.text, scripts=self.scripts,
                                     catalog={k:self.catalog.get(k, {}) for k in ('wonders','resources')},
                                     remaining=reduced.remaining(self.db,plan))
            return job

    def receive(self, run, offset, body, failure=False):
        with self.lock:
            if not self.active or not run or run != self.run_id:
                return dict(next=0, running=False)
            self.last_seen = time.monotonic()
            if failure:
                self._finish('Mac 计算中断：' + body[:1024].decode(errors='replace'))
                return dict(next=0, running=False)
            try:
                self.check_space()
                spec = self.tasks[self.active]
                t, before = self.window[-1]
                if plan := self.metrics.reducer(self.active):
                    done, stopped = blocks.append_result(self.db,spec,offset,body,t,plan)
                else:
                    done = blocks.append(self.db, spec, offset, body, t, self.metrics.header(self.active))
                    stopped = False
                self.last_seen = time.monotonic()
                if done > before:
                    self.window.append((self.last_seen, done))
                    while len(self.window) > 2 and self.window[1][0] < self.last_seen - 5:
                        self.window.popleft()
                    start, initial = self.window[0]
                    self.rate = round((done - initial) / max(.001, self.last_seen - start), 1)
                if stopped or done == (spec['count'] or SPACE):
                    self._finish()
                return dict(next=done, running=bool(self.active))
            except (ValueError, TypeError, KeyError, IndexError, AttributeError, RecursionError, OverflowError,
                    OSError, sqlite3.Error) as exc:
                self._finish(f'写入已暂停：{exc}')
                raise ValueError(str(exc)) from exc


class Ingest(BaseHTTPRequestHandler):
    """不与浏览器共用接口，严格限制来源、大小和运行令牌，不接受客户端文件名。"""
    protocol_version = 'HTTP/1.1'

    def log_message(self, *args):
        pass

    def setup(self):
        super().setup()
        self.connection.settimeout(40)

    def reply(self, code, value):
        if code != 200:
            self.close_connection = True
        body = compact(value).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(body)))
        if self.close_connection:
            self.send_header('Connection', 'close')
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        app = self.server.app
        try:
            if (self.headers.get('Origin') or self.headers.get('X-Engine') != app.engine or
                    not secrets.compare_digest(self.headers.get('Authorization', '').encode(),
                                               ('Bearer ' + app.token).encode())):
                return self.reply(403, {'error': '连接许可或引擎不匹配'})
            n = int(self.headers.get('Content-Length', '-1'))
            if self.headers.get('Transfer-Encoding') or not 0 <= n <= MAX_BODY:
                raise ValueError('无效请求长度')
            if self.path == '/pull' and n == 0:
                return self.reply(200, app.pull())
            if not n or self.path not in ('/block', '/failed'):
                raise ValueError('请求格式不符')
            body = self.rfile.read(n)
            if len(body) != n or sha256(body).hexdigest() != self.headers.get('X-SHA256'):
                raise ValueError('传输校验失败')
            reply = app.receive(self.headers.get('X-Run'), int(self.headers.get('X-Offset', '-1')),
                                body, self.path == '/failed')
            self.reply(200, reply)
        except ValueError as exc:
            self.reply(400, {'error': str(exc)})
        except (ConnectionError, TimeoutError):
            pass  # 响应丢失不回滚已经落盘的块，重连时按库中断点继续。


def ingress(app, port):
    http = LocalServer(('127.0.0.1', port), Ingest)
    http.app = app
    return http
