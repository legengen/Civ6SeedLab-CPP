"""Mac 无状态计算端（兼容系统 Python 3.9）。只从隧道取任务，不接收命令或文件路径。"""
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from hashlib import sha256
from http.client import HTTPConnection, HTTPException
from itertools import islice
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import zlib

BLOCK = 512
SITE_BLOCK = 8
SEGMENT = 16384
MAX_BODY = 8 << 20
FIELDS = ('script', 'size', 'temperature', 'world_age', 'rainfall', 'sea', 'resources', 'start', 'ley')


class Cancelled(Exception):
    pass


class Client:
    def __init__(self, port, token, engine):
        self.http = HTTPConnection('127.0.0.1', port, timeout=30)
        self.headers = {'Authorization': 'Bearer ' + token, 'X-Engine': engine}

    def post(self, path, body=b'', run='', offset=0):
        headers = dict(self.headers, **{'X-Run': run, 'X-Offset': str(offset),
                                        'X-SHA256': sha256(body).hexdigest()})
        self.http.request('POST', path, body, headers)
        r = self.http.getresponse()
        msg = json.loads(r.read())
        if r.status == 403:
            raise SystemExit('连接许可或引擎版本已变化，请从 Windows 重新连接。')
        if r.status != 200:
            raise Cancelled(msg.get('error', '任务已结束'))
        return msg

    def send(self, run, offset, n, packed):
        reply = self.post('/block', packed, run, offset)
        if reply['next'] != offset + n:
            raise Cancelled()


def signed(seed):
    return (seed + 2**31) % 2**32 - 2**31


def proof(probe):
    """每种脚本固定一张小图，校验完整摘要，排除耗时和内存等平台信息。"""
    capabilities = [subprocess.check_output([str(probe), flag], timeout=10).strip()
                    for flag in ('--boards', '--singletons')]
    scripts = subprocess.check_output([str(probe), '--scripts'], timeout=10).splitlines()
    jobs = ''.join(f'{i} {12345+i} {i} 0 2 1 4 2 3 3 1 1\n' for i in range(len(scripts)))
    rows = subprocess.check_output([str(probe), '2', '4', '4'], input=jobs.encode(), timeout=30).splitlines()
    if len(rows) != len(scripts) + 1 or json.loads(rows[-1])['failures']:
        raise ValueError('探针自检未能生成全部地图')
    # 另验一张全城址图。跨平台只比较原始指标，不比较性能字段与换行符。
    header = '0'*64 + ' 1 0 1 2\ntrue\n中心.三环.计数(格.奢侈)\n中心.一环.前N求和(3,格.可见粮锤)\n'
    sample = subprocess.check_output([str(probe), '2', '4', '4', '--metrics'],
                                     input=(header+jobs.splitlines(True)[0]).encode(), timeout=30).splitlines()
    if len(sample) != 2 or not json.loads(sample[0]).get('custom', [None, []])[1]:
        raise ValueError('自定义城址统计自检失败')
    # 覆盖出生随机终态、通行、候选与覆盖区。不能只靠天然地图一致就接受开局列。
    from discovery_metrics import Plan
    opening = Plan('对象 = 文明开局\n领袖 = 彼得\n分城条件 = 格.陆海可达\n分城优先 = -格.陆海步数\n'
                   '指标.对手 = 文明.计数(格.城邦闭境陆路可达)\n指标.城数 = 布局.计数(true)\n'
                   '指标.奢侈 = 覆盖区.去重计数(格.资源编号,格.奢侈)', {})
    seats = subprocess.check_output([str(probe), '2', '4', '4', '--metrics'], timeout=30,
                                    input=(opening.header + jobs).encode()).splitlines()
    if len(seats) != len(scripts) + 1 or not any('startRef' in json.loads(row) for row in seats[:-1]):
        raise ValueError('开局空间统计自检失败')
    # 加一份只含整数的联合榜单，校验两端执行的原生统计指令和归约次序。
    from discovery_results import native_header
    plan = Plan('对象 = 全部可坐城格\n存储 = 仅结果\n指标.海 = 中心.沿海\n指标.淡 = 中心.淡水\n'
                '派生.合 = 海 + 淡\n排行榜 = 合\n概率.有水 = 海 == 1 && 淡 == 1\n前沿.联合 = 海, 淡', {})
    reduced = subprocess.check_output([str(probe), '2', '4', '4', '--reduce'], timeout=30,
                                     input=(native_header(plan, SITE_BLOCK, None)+jobs).encode()).splitlines()
    if sum(json.loads(row)['n'] for row in reduced[:-1]) != len(scripts):
        raise ValueError('原生统计自检失败')
    return sha256(b'\n'.join(capabilities + scripts + rows[:-1] + sample[:1] + seats[:-1] + reduced[:-1])).hexdigest()


def block_size(header):
    # 全城址列比固定摘要大得多，缩小批次以免超过原有的传输与解压上限。
    return SITE_BLOCK if header and header.split()[1] == '1' else BLOCK


def output_blocks(probe, job):
    """只汇总的任务复用本机归约流；完整明细仍然原样上传，供后续在线改列。"""
    spec = job['spec']
    end = spec['count'] or 2**32
    header = job.get('metrics')
    step = block_size(header)
    if opts := job.get('reduce'):
        from discovery_metrics import Plan
        from discovery_results import blocks
        plan = Plan(opts['text'], opts['catalog'], scripts=opts['scripts'])
        if not plan.reduced or plan.header != header:
            raise ValueError('计算端与接收端的统计程序不一致')
        with closing(blocks(probe, plan, spec, job['offset'], end, step, opts['remaining'])) as stream:
            for part in stream:
                raw = json.dumps(part, ensure_ascii=False, separators=(',', ':'), allow_nan=False).encode()+b'\n'
                yield part['offset'], part['n'], raw
        return

    config = ' '.join(str(spec[k]) for k in FIELDS)
    for start in range(job['offset'], end, SEGMENT):
        last = min(start + SEGMENT, end)
        # 匿名临时文件仅为探针输入清单，约 1 MiB，段结束即回收。输出不在 Mac 落库。
        with tempfile.TemporaryFile() as inputs:
            if header:
                inputs.write(header.encode())
            for seq in range(start, last):
                seed = signed(spec['first'] + seq)
                inputs.write(f'{seq} {seed} {config} 1\n'.encode())
            inputs.seek(0)
            args = [str(probe), str(spec['threads']), '4', '4'] + (['--metrics'] if header else [])
            with subprocess.Popen(args, stdin=inputs, stdout=subprocess.PIPE) as proc:
                try:
                    for offset in range(start, last, step):
                        n = min(step, last-offset)
                        lines = list(islice(proc.stdout, n))
                        if len(lines) != n:
                            raise ValueError('探针输出提前中断')
                        if offset + n == last:
                            stats = json.loads(proc.stdout.readline())
                            if proc.wait(timeout=10) or stats['inputs'] != last - start:
                                raise ValueError('探针结束标记不匹配')
                        yield offset, n, b''.join(lines)
                finally:
                    if proc.poll() is None:
                        proc.kill()


def compute(probe, job, client, stop):
    """主线程读探针并压缩，单个发送线程保证顺序。最多四块在途，慢盘会自动反压。"""
    pending = deque()
    interrupted = threading.Event()

    def upload(offset, n, packed):
        # 前一块响应丢失时不允许已排队的后续块抢先重连；重新拉取服务端断点。
        if interrupted.is_set() or stop.is_set():
            raise Cancelled()
        try:
            client.send(job['run'], offset, n, packed)
        except BaseException:
            interrupted.set()
            raise

    with ThreadPoolExecutor(max_workers=1) as sender, closing(output_blocks(probe, job)) as stream:
        try:
            for offset, n, raw in stream:
                if stop.is_set():
                    raise Cancelled()
                if len(raw) > 32 << 20:
                    raise ValueError('单块结果过大，请缩小命中范围或减少保留条数')
                packed = zlib.compress(raw, 1)
                if len(packed) > MAX_BODY:
                    raise ValueError('压缩块超出接收上限')
                pending.append(sender.submit(upload, offset, n, packed))
                while pending and (len(pending) >= 4 or pending[0].done()):
                    pending.popleft().result()
            while pending:
                pending.popleft().result()
        finally:
            for task in pending:
                task.cancel()


def serve(probe, client, stop):
    # 响应丢失时只向 Windows 再取已提交断点。不以本机生成数猜测进度。
    failures = 0
    try:
        while not stop.is_set():
            try:
                job = client.post('/pull')
                failures = 0
                if not job.get('run'):
                    stop.wait(1)
                    continue
                try:
                    compute(probe, job, client, stop)
                except (ValueError, KeyError, subprocess.SubprocessError, FileNotFoundError, PermissionError) as exc:
                    client.post('/failed', str(exc).encode()[:1024], job['run'])
            except Cancelled:
                stop.wait(.1)
            except (OSError, HTTPException):
                client.http.close()
                failures += 1
                if failures >= 30:
                    raise SystemExit('接收端不可达，已停止计算。请重新连接。')
                stop.wait(min(5, failures))
    finally:
        client.http.close()


def main(probe):
    cfg = json.loads(sys.stdin.buffer.readline())
    if proof(probe) != cfg['proof']:
        raise SystemExit('Mac 与 Windows 的测试地图摘要不一致，拒绝加入统计。')
    stop = threading.Event()

    def on_disconnect():
        # SSH 标准输入关闭即退出，避免隧道消失后仍占用 CPU。
        os.read(0, 1)
        stop.set()

    threading.Thread(target=on_disconnect, daemon=True).start()
    print('Mac 计算节点已连接，任务及结果由 Windows 管理。保持此窗口运行。', flush=True)
    serve(probe, Client(cfg['port'], cfg['token'], cfg['engine']), stop)


if __name__ == '__main__':
    main(Path('discovery_probe').resolve())
