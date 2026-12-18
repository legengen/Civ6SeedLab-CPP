"""小样本全枚举和人工关联对照。只使用标准库，不请求地图探针。"""
from itertools import product
from math import comb, isclose
from random import Random

from discovery_analysis import (Collector, Relations, fisher_greater, holm, pareto, rarity, split,
                                verify_rules)


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def brute(points):
    rest = set(points)
    layers = []
    while rest and len(layers) < 3:
        front = {p for p in rest if not any(q != p and all(x >= y for x, y in zip(q, p, strict=True))
                                            for q in rest)}
        layers.append(sorted(front, reverse=True))
        rest -= front
    return layers


def verify_math():
    rng = Random(923783730)
    for dims in (2, 3):
        grid = list(product(range(4), repeat=dims))
        for size in range(0, 80, 3):
            points = rng.choices(grid, k=size)
            check(pareto(points) == brute(points), '逐层前沿和穷举支配关系不一致')
    # 从组合数直接求右尾，覆盖边际为 0、全选、负相关及只剩一格可行的情况。
    for n in range(17):
        for a, b in product(range(n+1), repeat=2):
            for h in range(max(0, a+b-n), min(a, b)+1):
                exact = sum(comb(b, i)*comb(n-b, a-i) for i in range(h, min(a,b)+1)) / comb(n,a)
                check(isclose(fisher_greater(n,a,b,h), exact, rel_tol=1e-11, abs_tol=1e-14),
                      f'超几何尾概率不符：{n},{a},{b},{h}')
    expected = [.06, .04, .06, .90]
    check(holm([.021, .01, .02, .90]) == expected and holm([]) == [], 'Holm 顺序或单调校正有误')
    check(rarity(1,1000) == 3 and rarity(6,6) == 0 and rarity(0,8) is None and rarity(0,0) is None,
          '零计数、缺失或十倍稀有度有误')
    check({split(i) for i in range(-100, 100)} == {0,1,2} and split(-1) == split(int('-1')),
          '负种子分组有误')


def verify_collector():
    c = Collector()
    for i, gap in enumerate([8, 4, 4, None]):
        best = [None] * 15
        if gap is not None:
            best[1] = [gap, 1, 101, 49, -1, -1]
        best[2] = [8 if i==1 else 4, 1, 85, -1, -1, -1]
        c.add(i-2, dict(seq=i, width=10, best=best, wonders=[], joint=[[7,1,34,5,6,7]]))
    result = c.report({'valid':4, 'joint':[[0]*7+[4]]})
    rows = result['overall']
    check([r['seed'] for r in rows] == [-1, 0, -2, 1] and rows[0]['board'] == 2,
          '重复种子未压成最佳表现，或同分未按原序排列')
    check(rows[1]['board'] == 1 and rows[1]['hits'] == 2 and rows[1]['eligible'] == 3 and
          rows[1]['xy'] == [1,10] and rows[1]['score'] < rows[1]['globalScore'],
          '最小距离应含并列，缺失图只能进入全图分母')
    first = result['sites'][0]
    check(first['count']==4 and first['reached']==4 and first['examples'][0]['position']==[34,5,6,7],
          '同向量多种子或原坐标丢失')
    c.add(2, dict(seq=4, width=10, best=best, wonders=[], joint=[[7,1,34,5,6,7]]))
    check(len(first['examples']) == 4, '后续地图改写了已返回的分析快照')
    for invalid in (dict(seq=4, width=10, best=best), dict(seq=5, width=10, best=[None]*18)):
        try:
            c.add(3, invalid)
        except ValueError:
            continue
        raise RuntimeError('混用版本或序号回退未被拒绝')


def verify_relations():
    r = Relations()
    # 每组 100 张，目标图恰好 10 张。阈值 1 背景噪声多，阈值 2 正好区分。
    for fold in range(3):
        for i in range(100):
            success = i < 10
            r.add(fold, 21 if success else 14, {
                'stable': 2 if success else int(i%2 == 0),
                'drift': int(success if fold != 2 else 10 <= i < 20),
                'missing': int(fold == 0 and success),
                'tiny': int(success and (fold != 2 or i < 2)),
                'constant': 1})
    rules = verify_rules(list(r.discover(15, 17)))
    by = {v['feature']: v for v in rules}
    check(set(by) == {'stable', 'drift', 'missing', 'tiny'}, '常量或阈值选择不正确')
    rule = by['stable']
    check(rule['cutoff']==2 and rule['threshold']==21 and rule['verdict']=='passed'
          and rule['holdout']['lift']==10 and rule['holdout']['missed']==0
          and isclose(rule['adjusted'], 3/comb(100,10)), '稳定规则未通过或检验族不正确')
    check(by['drift']['verdict']=='weak' and by['drift']['holdout']['missed']==10,
          '只在发现和验证集相关时应报告未复现')
    check(by['tiny']['verdict']=='small' and by['missing']['p'] is None and by['missing']['holdout'] is None,
          '低支持度或未进入留出检验时越界解读')


def check_analysis():
    verify_math()
    verify_collector()
    verify_relations()
