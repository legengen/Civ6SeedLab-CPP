"""用 Python 参考解释器逐块核对原生统计，不复用主库，不访问远端。"""
from contextlib import closing
import json
import math
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from unittest.mock import patch

from program_statistics import RANKS, SHORT, STOP, SPEC
import discovery_results as reduced
from discovery_metrics import EXAMPLES, Collector, Plan
from discovery_store import Job, signed
from discovery_web import Dashboard, DEFAULT


# 同时测试逻辑短路和「未知依赖」：即使 || 的左侧为真，引用了缺失列仍不可判定。
MISSING = '''对象 = 全部可坐城格
存储 = 仅结果
指标.横 = 中心.X
指标.纵 = 中心.Y
指标.水 = 中心.淡水
派生.比值 = 横 / 水
派生.多项 = min(5, 9, max(横, 纵, 1), abs(-纵))
派生.开方 = sqrt(横-3)
派生.对数 = log10(横)
派生.条件 = 横 == 0 || 1 / 横 > 0
筛选 = !(横 < 0) && 纵 >= 0 && 条件 == 1
概率.未知 = 横 >= 0 || 比值 > 0
概率.短路 = 横 == 0 || 1/横 > 0
概率.定义域 = 开方 > 1 && 对数 != 0
结果.少水 = 排行榜(比值↓)
每图.少水 = 全部
结果.小值 = 分组榜(水↓, 多项↓)
每图.小值 = 全部
结果.分档 = 分布(多项)
条件.分档 = 横 > 2 || 纵 > 5
前沿.二维 = 横↓, 纵
前沿.三维 = 比值, 纵↓, 水
汇总 = 开方, 对数
累计.比值总和 = 比值
累计.数量 = 1
计算.均值 = 比值总和 / 数量
结果.位置 = 命中
条件.位置 = 横 == 0 && 纵 <= 3'''

BENEFITS = '''对象 = 奇观受益区
存储 = 仅结果
指标.有效 = 受益格.计数(格.林丘 || 格.有可见资源)
指标.奢侈 = 受益格.计数(格.香料 || 格.蜂蜜 || 格.棉花)
指标.地形 = 受益格.求和(格.草原 + 格.平原 + 格.雨林 + 格.森林 + 格.丘陵)
指标.高产 = 受益格.最大值(格.总产出 + 格.净增产出 * 格.邻接数)
指标.低产 = 受益格.最小值(格.粮锤 + 格.金币 + 格.科技 + 格.文化 + 格.信仰)
指标.净增 = 受益格.求和(格.净增产出 / 2)
指标.未知 = 受益格.求和(格.粮食 / 格.生产力)
排行榜 = 地形, 奢侈, 有效, 高产, 低产↓, 未知
分布 = 有效, 净增
前沿.高产低产 = 高产, 低产↓
概率.前三 = 有效 >= 3'''


def compare(left, right, path=''):
    if isinstance(right, dict):
        assert left.keys() == right.keys(), (path, left.keys(), right.keys())
        for k in right:
            compare(left[k], right[k], path+'.'+str(k))
    elif isinstance(right, (list, tuple)):
        assert len(left) == len(right), (path, len(left), len(right))
        for i, (a,b) in enumerate(zip(left,right)):
            compare(a, b, f'{path}[{i}]')
    elif isinstance(right, float):
        assert math.isclose(left, right, rel_tol=1e-13, abs_tol=1e-14), (path, left, right)
    else:
        assert left == right, (path, left, right)


def differential(app):
    plans = [SHORT, STOP, BENEFITS,
             '对象 = 地图摘要\n存储 = 仅结果\n指标.奇观 = 奇观数\n分布 = 奇观',
             '对象 = 地图\n存储 = 仅结果\n指标.奢侈 = 全图.奢侈\n对象条件 = 帕依提提.存在\n'
             '结果.榜 = 排行榜(奢侈)\n概率.出现 = 奢侈 >= 0',
             MISSING.replace('筛选 = !(横 < 0)', '筛选 = 比值 >= 1')]
    plans += [MISSING+'\n分母 = '+d for d in ('有对象地图', '全部地图', '全部对象')]
    plans += [text + ('\n存储 = 仅结果' if '存储' not in text else '') for text in EXAMPLES.values()]
    for i, text in enumerate(plans):
        plan = app.metrics.parse(text)
        # 非零断点，穿越有符号种子边界，城址快路径的尾块不足 8 张。
        args = (app.probe, plan, SPEC, 3, 22, 8 if plan.kind=='全部可坐城格' else 64, plan.stop_after)
        expected = list(reduced.blocks(*args, native=False))
        with patch.object(reduced, 'batch', side_effect=AssertionError('不应回退到 Python 逐行计算')):
            actual = list(reduced.blocks(*args))
            single = list(reduced.blocks(*args[:2], dict(SPEC, threads=1), *args[3:]))
        compare(actual, expected, f'方案{i}')
        assert single == actual
    # Mac 常规对象按 512 张提交，重连后的非零偏移和最后短块仍要保持相同边界。
    plan = app.metrics.parse(EXAMPLES['孤品与奇观 · 按需采集']+'\n存储 = 仅结果')
    args = (app.probe, plan, dict(SPEC, count=529), 8, 529, 512, None)
    actual = list(reduced.blocks(*args))
    assert [(p['offset'], p['n']) for p in actual] == [(8, 512), (520, 9)]
    compare(actual, list(reduced.blocks(*args, native=False)))
    # 空城址图不应改变有对象地图的分母，末图必须保留所有命中。只剩 2 张时不按初始 13 张停。
    for extra in ('', '\n对象条件 = 中心.X < 0'):
        plan = app.metrics.parse(STOP.replace('对象条件 = 中心.沿海','')+extra)
        args = (app.probe, plan, SPEC, 11, 26, 8, 2)
        actual = list(reduced.blocks(*args))
        compare(actual, list(reduced.blocks(*args, native=False)))
        assert sum(p['n'] for p in actual) == (15 if extra else 2)


def decimal_boundary(app):
    # 恰好十个受益格时，小数求和不应在临界值两侧产生不同的命中结果。
    plan = app.metrics.parse('对象 = 奇观受益区\n存储 = 仅结果\n指标.小数 = 受益格.求和(0.1)\n'
                             '指标.个数 = 受益格.计数(1)\n分布 = 小数\n概率.临界 = 小数 == 1\n概率.十格 = 个数 == 10')
    args = (app.probe, plan, dict(DEFAULT, threads=4), 0, 64, 64, None)
    packet, = reduced.blocks(*args)
    reference, = reduced.blocks(*args, native=False)
    assert packet == reference
    assert packet['result']['tests'] == {'临界':[4,64], '十格':[4,64]}


def guarded(app):
    text = '''对象 = 地图摘要
存储 = 仅结果
指标.原始 = 奇观数
派生.大数 = 1000000000000000 * 100 + 1
概率.精度 = 大数 > 1000000000000000 * 100
排行榜 = 大数'''
    plan = app.metrics.parse(text)
    args = (app.probe, plan, SPEC, 2, 15, 8, None)
    expected = list(reduced.blocks(*args, native=False))
    assert list(reduced.blocks(*args)) == expected
    assert expected[0]['result']['tests']['精度'] == [8,8]
    # 多元逻辑展开为二元后可超过 128 条指令；仍然属于原先允许的输入。
    long_plan = app.metrics.parse('对象 = 地图摘要\n存储 = 仅结果\n指标.数 = 奇观数\n概率.长条件 = '
                                  + ' || '.join(['0']*90 + ['数 > 0']))
    part, = reduced.blocks(app.probe, long_plan, SPEC, 0, 2, 8, None)
    assert part['result']['tests']['长条件'] == [2, 2]
    # 指令不允许越界读列、未知操作或额外尾部。错误必须在处理地图前报告。
    header = reduced.native_header(plan, 8, None)
    for wrong in (header.replace(' v 2 ', ' v 127 '), header.replace(' mul ', ' call '), header.rstrip()+' extra\n'):
        assert wrong != header
        result = subprocess.run([app.probe,'2','4','4','--reduce'], input=wrong.encode(), capture_output=True)
        assert result.returncode and '原生统计计划无效' in result.stderr.decode(), result
    # 关闭迭代器必须同时释放未完成的长段。
    with closing(reduced.blocks(app.probe, app.metrics.parse(SHORT), SPEC, 0, 4000, 8, None)) as stream:
        assert next(stream)['n'] == 8


def history(app):
    # 旧列倒序、投影、缺值和空图。只读二进制矩阵，绝不能启动生成地图的入口。
    p = Plan(RANKS,{})
    old = Plan('对象 = 全部可坐城格\n对象条件 = 中心.沿海\n指标.水 = 中心.淡水\n'
               '指标.旧 = 中心.X\n指标.树 = 中心.三环.计数(格.林丘)\n指标.奢 = 中心.三环.计数(格.奢侈)', {})
    schemas = {old.key:old.schema}
    actual, expected = Collector(p, schemas), Collector(p, schemas)
    rows = []
    for seq in range(10, 29):
        sites = [[i, i%2, i, (seq+i)%9, None if i%17 == 0 else i%5] for i in range(0 if seq==11 else 254)]
        row = (seq, signed(2**31-15+seq), dict(width=44, custom=[old.key,sites]))
        rows.append(row)
        expected.add(*row)
    with patch.object(Collector, 'add', side_effect=AssertionError('应批量重排')):
        assert reduced.replay(app.probe, actual, rows)
    compare(actual.report(), expected.report())
    assert not reduced.replay(app.probe, actual, rows[:1])
    rows[0][2]['custom'][0] = '无投影'
    assert not reduced.replay(app.probe, actual, rows)
    compare(actual.report(), expected.report())

    # 历史投影的跨度含格号，32 个原始指标需要完整读取第 33 个值。
    plan = Plan('对象 = 全部可坐城格\n排行榜 = 列31\n' + '\n'.join(
        f'指标.列{i} = 中心.X + {i}' for i in range(32)),{})
    actual, expected = Collector(plan,{plan.key:plan.schema}), Collector(plan,{plan.key:plan.schema})
    rows = [(n,n,dict(width=106,custom=[plan.key,[[i,*range(i,i+32)] for i in range(512)]])) for n in range(8)]
    for row in rows:
        expected.add(*row)
    assert reduced.replay(app.probe, actual, rows)
    compare(actual.report(),expected.report())


def ring_yields(app):
    # 加零迫使参考列走矩形逐格路径。包括单圈、极地、非环绕边缘和 64 大于环内格数。
    expressions = ('中心.一环.前N求和(3,格.可见粮锤)', '中心.2至4环.最大值(格.粮食)',
                   '中心.第3环.最小值(格.可见粮锤)', '中心.三环.求和(格.总产出)',
                   '中心.四环.前N求和(64,格.总产出)', '中心.一环.前N求和(2,格.粮锤,格.陆地)')
    for water in ('计入','排除'):
        p = app.metrics.parse('对象 = 全部可坐城格\n水上资源 = '+water+'\n'+
                              '\n'.join(f'指标.快{i} = {x}\n指标.慢{i} = {x} + 0' for i,x in enumerate(expressions)))
        jobs = b''.join(Job(i, 90+i, (i,0,2,1,3,1,3,3,1)).line() for i in range(len(app.scripts)))
        data = subprocess.check_output([app.probe,'4','4','4','--metrics'], input=p.header.encode()+jobs)
        for raw in data.splitlines()[:-1]:
            item = json.loads(raw)
            assert all(row[1::2]==row[2::2] for row in item['custom'][1])


if __name__ == '__main__':
    with TemporaryDirectory(prefix='seedlab-native-stats-') as tmp:
        app = Dashboard(Path(sys.argv[1]).resolve().parent, Path(tmp))
        differential(app)
        guarded(app)
        decimal_boundary(app)
        history(app)
        ring_yields(app)
    print('五类对象、全部结果、空值与精度、跨断点、单多线程、历史重排和 17 种地图产出缓存通过')
