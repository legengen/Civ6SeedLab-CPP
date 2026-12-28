"""自定义统计：采集只看对象与原始表达式，视图只读已保存的同址数据。"""
import ast
from functools import lru_cache
import heapq
import math
import operator
import re
import subprocess

from discovery_store import signature

# 方案可携带完整地图口径。扫描区间和线程仍由接收方选择，避免分享时意外启动大任务。
MAX_COLUMNS = 32  # 与 src/metric_limits.hpp 一致，包含派生列。
MAP_OPTIONS = {
    'script': ('地图类型', ()), 'size': ('地图尺寸', ('决斗', '极小', '小', '标准', '大', '巨大')),
    'temperature': ('气温', ('', '炎热', '标准', '寒冷')), 'world_age': ('世界年龄', ('', '新世界', '标准', '古老')),
    'rainfall': ('降雨量', ('', '干旱', '标准', '潮湿', '随机')), 'sea': ('海平面', ('', '低', '标准', '高')),
    'resources': ('资源丰富度', ('', '稀少', '标准', '丰富')), 'start': ('起始位置', ('', '平衡', '标准', '传奇')),
    'ley': ('地脉', ('关闭', '开启')),
}


@lru_cache(maxsize=32)
def check_header(probe, modified, header):
    # 缓存键包含探针文件的修改时间；只改统计视图时不反复启动进程。
    result = subprocess.run([probe, '--check-metrics'], input=header.encode(), capture_output=True, timeout=10)
    if result.returncode:
        raise ValueError(result.stderr.decode(errors='replace').strip() or '请更新统计探针')
    if result.stdout.strip() == b'start':
        return '出生预测'
    if result.stdout.strip() not in (b'terrain', b'natural'):
        raise ValueError('请先重新构建支持按需统计的探针')
    return '天然资源' if result.stdout.strip() == b'natural' else '地形与奇观'


# 由看板按探针实际能力提供。Agent 通过 /api/config 和 /api/metrics/check 也能直接发现、验证规则。
OPENING_GUIDE = """只问天然地图不要设领袖。要按实际预测的席位统计才用 对象 = 文明开局，必填 领袖 = 随机文明 或中文全名。可填 游戏种子（有符号32位，默认93300000）、随机AI（1–19）、城邦数（0–24），人数默认按尺寸。中心是玩家出生格，不保证可原地建城。默认开局补偿后资源；格.原始奢侈、格.天然奢侈分别为补偿前、补偿后仍保留。
地图、指定奇观、文明开局支持 地块.计数(格.孤品) 等全图逐格聚合，包括奇观本体和不可通行格；普通环不含奇观本体。格.资源全球数 含水域。用 去重计数(格.资源编号,格.奢侈) 数种类，去重计数(格.奇观编号,格.奇观) 数奇观座数。原始公式支持 if(条件,真值,假值)、min/max/abs、加减乘；除法写进派生。
开局专属集合：文明（其他文明出生格）、城邦（开拓者起点）、候选（未排分城互斥）、布局（含首都）、分城（不含首都）、覆盖区（所有城市含城心的去重格子，覆盖半径 = 0至3，默认3）。例如 文明.第N小(3,格.陆海步数,格.陆海可达) 求第三近；覆盖区.存在(格.奇观 == 帕依提提) 查具体奇观。
使用后四个集合先写 分城条件 = 布尔式，可写 分城优先 = 数值式（降序贪心，默认格号序）和 分城上限（不含首都，默认不限）。两式用格.字段或格.一环.计数(邻格.字段)，不能引用集合。默认排除首都、文明、城邦的落城冲突，不默认要求可达或领先。布局不是最大城数，玩家不能原地坐城则缺值。
路径属性名由可选情景（城邦闭境/首都闭境/联合闭境）、可选出发方（对手）、通行层（陆路/陆海）、查询项（步数/可达）拼接。例如 格.对手陆海可达、格.城邦闭境对手陆路步数。省略前缀为我方开放通行；首都/联合闭境仅用于对手。闭境是假设，不是实测。陆海=陆路加浅海与湖泊；步数是边数不是回合。不可达步数缺失，先判断可达。其他属性：同陆块、异大陆、首都冲突、文明冲突、城邦冲突、出生距离。不要预设文明、奇观、城数或人工评分权重。"""

WONDER_GUIDE = """开局可用 自然奇观.第N小(2,格.出生距离) 按座取第二近。格.奇观次序从 1 开始，同距按编号，内层格.一环按整座去重。奇观缺席时最小值为空，会使引用该列的整个结果条件或概率不可判定。只关心 12 格内时可写 if(帕依提提.存在,min(13,帕依提提.出生距离),13)。"""
QIN_EXAMPLE = '开局 · 千湖老秦奇观与地力'

EXAMPLES = {
    '城址地力 · 自定义统计量': '''名称 = 沿海城址的粮锤分布
对象 = 全部可坐城格
对象条件 = 中心.沿海
存储 = 仅结果
指标.粮锤 = 中心.一环.前N求和(3,格.可见粮锤)
累计.城址数 = 1
累计.总量 = 粮锤
累计.平方和 = 粮锤 * 粮锤
累计.高产数 = 粮锤 >= 12
计算.平均粮锤 = 总量 / 城址数
计算.标准差 = sqrt(max(0, 平方和 / 城址数 - 平均粮锤 * 平均粮锤))
计算.高产占比百分数 = 100 * 高产数 / 城址数''',
    '奇观出现率 · 仅汇总': '''名称 = 帕依提提出现率
对象 = 地图
存储 = 仅结果
指标.出现 = 帕依提提.存在
分母 = 全部地图
概率.有帕依提提 = 出现 == 1''',
    '沿海城址 · 多路结果': '''名称 = 沿海城址精选
对象 = 全部可坐城格
对象条件 = 中心.沿海
存储 = 仅结果
指标.海资 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.有资源)
指标.海奢 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.奢侈)
指标.林丘 = 中心.三环.计数(格.林丘)
指标.粮锤 = 中心.一环.前N求和(3,格.可见粮锤)
指标.淡水 = 中心.淡水
结果.海产榜 = 排行榜(海资)
保留.海产榜 = 30
每图.海产榜 = 最佳
结果.有水前沿 = 前沿(海奢, 林丘, 粮锤)
条件.有水前沿 = 淡水 == 1
结果.极佳位置 = 命中
条件.极佳位置 = 海奢 >= 5 && 粮锤 >= 12
分布 = 海奢
汇总 = 粮锤
分母 = 全部地图
概率.资源丰富 = 海资 >= 10 && 海奢 >= 4''',
    '林丘奇观 · 命中即停': '''名称 = 百内国家公园全林丘
对象 = 指定奇观
主奇观 = 百内国家公园
存储 = 仅结果
指标.林丘 = 主奇观.一环.计数(格.林丘)
结果.全林丘 = 命中
条件.全林丘 = 林丘 == 8
停止 = 全林丘, 10''',
    '奇观受益区 · 按需采集': '''名称 = 帕依提提受益区
对象 = 奇观受益区
主奇观 = 帕依提提
指标.香料数 = 受益格.计数(格.香料)
指标.林丘数 = 受益格.计数(格.林丘)
指标.双邻接 = 受益格.计数(格.邻接数 >= 2)
指标.最高产 = 受益格.最大值(格.总产出)
排行榜 = 香料数, 最高产
分布 = 林丘数
分母 = 有对象地图
概率.香料林丘 = 香料数 >= 1 && 林丘数 >= 2
前沿.林丘与产出 = 林丘数, 最高产''',
    '孤品与奇观 · 按需采集': '''名称 = 全图陆地孤品
对象 = 地图摘要
指标.孤品 = 陆地孤品数
指标.城址 = 可坐城数
指标.距离 = 最近双奇观距离
排行榜 = 孤品, 距离↓
分布 = 孤品
概率.至少三种孤品 = 孤品 >= 3
分组榜.每档最多城址 = 孤品, 城址
前沿.孤品与距离 = 孤品, 距离↓''',
    '沿海城址 · 采集': '''名称 = 沿海城址
对象 = 全部可坐城格
对象条件 = 中心.沿海
水上资源 = 计入
指标.海资 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.有资源)
指标.海奢 = 中心.三环.计数(!格.陆地 && !格.湖泊 && 格.奢侈)
指标.礁石奢侈 = 中心.三环.计数(格.礁石 && 格.奢侈 && !格.湖泊)
指标.林丘 = 中心.三环.计数(格.林丘)
指标.前三粮锤 = 中心.一环.前N求和(3,格.可见粮锤)
排行榜 = 海资, 礁石奢侈
分布 = 海奢
分母 = 全部地图
概率.海洋组合 = 海资 >= 10 && 海奢 >= 4
分组榜.同海奢最多林丘 = 海奢, 林丘
前沿.海陆均衡 = 海奢, 林丘, 前三粮锤''',
    '开局 · 自由帕累托矩阵': '''名称 = 开局多维对照
存储 = 指标矩阵
对象 = 文明开局
领袖 = 随机文明
对象条件 = 中心.可坐城
分城条件 = 格.陆海可达 && 格.陆海步数 <= 12
分城优先 = -格.陆海步数
覆盖半径 = 3
指标.城市数 = 布局.计数(true)
指标.附近文明 = 文明.计数(格.陆海可达 && 格.陆海步数 <= 30)
指标.受竞争 = 分城.计数(格.对手陆海可达 && 格.对手陆海步数 <= 格.陆海步数 + 2)
指标.孤品 = 覆盖区.计数(格.孤品)
指标.自然奇观 = 覆盖区.去重计数(格.奇观编号,格.奇观)
指标.奢侈种类 = 覆盖区.去重计数(格.资源编号,格.奢侈)
指标.异大陆 = 分城.计数(格.异大陆)
指标.淡水 = 布局.计数(格.淡水)''',
    '开局 · 通行与竞争': '''名称 = 文明通行与闭境对照
对象 = 文明开局
领袖 = 随机文明
存储 = 仅结果
指标.陆上可达 = 文明.计数(格.陆路可达)
指标.陆海可达 = 文明.计数(格.陆海可达)
指标.第三近 = 文明.第N小(3,格.陆海步数,格.陆海可达)
指标.城邦阻断 = 文明.计数(格.陆海可达 && !格.城邦闭境陆海可达)
指标.城邦绕路 = 文明.计数(格.城邦闭境陆海可达 && 格.城邦闭境陆海步数 > 格.陆海步数)
指标.无竞争 = 地块.计数(格.可坐城 && 格.陆海可达 && !格.对手陆海可达)
分布 = 陆上可达, 陆海可达, 城邦阻断
结果.通行对照 = 前沿(陆海可达, 第三近↓, 无竞争)''',
    '开局 · 同一套分城': '''名称 = 扩张空间与覆盖
对象 = 文明开局
领袖 = 随机文明
存储 = 仅结果
对象条件 = 中心.可坐城
分城条件 = 格.陆海可达 && 格.陆海步数 <= 9
分城优先 = -格.陆海步数
覆盖半径 = 3
指标.候选位置 = 候选.计数(true)
指标.城市数 = 布局.计数(true)
指标.淡水城 = 布局.计数(格.淡水)
指标.异大陆分城 = 分城.计数(格.异大陆)
指标.我方更近 = 分城.计数(!格.对手陆海可达 || 格.陆海步数 < 格.对手陆海步数)
指标.奢侈种类 = 覆盖区.去重计数(格.资源编号,格.奢侈)
指标.自然奇观 = 覆盖区.去重计数(格.奇观编号,格.奇观)
结果.扩张 = 前沿(城市数, 我方更近, 奢侈种类)
结果.同城数 = 分组榜(城市数, 淡水城)''',
    QIN_EXAMPLE: '''名称 = 千湖老秦 · 满吃黄金国与双奇观
地图类型 = 千湖
地图尺寸 = 巨大
气温 = 标准
世界年龄 = 新世界
降雨量 = 潮湿
海平面 = 标准
资源丰富度 = 丰富
起始位置 = 传奇
地脉 = 开启
存储 = 指标矩阵
对象 = 文明开局
领袖 = 秦始皇（天命者）
游戏种子 = 93300000
随机AI = 11
城邦数 = 18
对象条件 = 中心.可坐城
# 下两行只影响优质分城数。先排与各初始席位的城距冲突，再按一环地力贪心排除分城互斥。
分城条件 = 格.出生距离 <= 9 && 格.淡水 && 格.同陆块 && 格.一环.前N求和(3,邻格.可见粮锤) >= 12
分城优先 = 格.一环.前N求和(3,邻格.可见粮锤)
# 一环工作格，不含城心。每列单独取最优，生产和粮锤不一定来自同一组格。
指标.单格粮锤 = 中心.一环.前N求和(1,格.可见粮锤)
指标.双格粮锤 = 中心.一环.前N求和(2,格.可见粮锤)
指标.粮锤 = 中心.一环.前N求和(3,格.可见粮锤)
指标.一环生产 = 中心.一环.前N求和(3,格.可见生产力)
指标.一环文化 = 中心.一环.求和(格.可见文化)
指标.单格总产 = 中心.一环.前N求和(1,格.可见总产出)
指标.一环高产 = 中心.一环.计数(格.可见粮锤 >= 5)
# 必须在同一格上满足产出及邻接要求，不能把另一格的粮锤算给四文化格。
指标.四文格粮锤 = 中心.二环.前N求和(1,格.可见粮锤,格.奇观邻接数 > 0 && 格.可见文化 >= 4)
指标.奇观金币 = 中心.二环.前N求和(2,格.可见金币,格.奇观邻接数 > 0 && 格.可见文化 >= 2)
指标.奇观科技 = 中心.二环.前N求和(2,格.可见科技,格.奇观邻接数 > 0)
指标.奇观好格 = 中心.二环.计数(格.奇观邻接数 > 0 && 格.可见粮锤 >= 4)
指标.森林数 = 中心.三环.计数(格.森林)
指标.林丘数 = 中心.三环.计数(格.林丘)
指标.奢侈数 = 中心.三环.计数(格.陆地 && 格.奢侈)
指标.香料数 = 中心.三环.计数(格.香料)
指标.淡水 = 中心.淡水
指标.石头数 = 中心.三环.计数(格.石头)
指标.平沙 = 中心.三环.计数(格.沙漠 && !格.丘陵 && 格.无地貌 && 格.可坐城 && 格.资源编号 < 0)
# 金字塔只用加成圈外空平沙；减去两圈交集，不扣城心、三环外沙漠或别的奇观旁的沙漠。
指标.圈外平沙 = 中心.三环.计数(格.沙漠 && !格.丘陵 && 格.无地貌 && 格.可坐城 && 格.资源编号 < 0) - if(帕依提提.存在,帕依提提.一环.计数(格.出生距离 > 0 && 格.出生距离 <= 3 && 格.沙漠 && !格.丘陵 && 格.无地貌 && 格.可坐城 && 格.资源编号 < 0),0)
# 固定九格，按原地建城范围算，城心看落城前产出。山脉等普通环自动跳过的格子也会损失名额。
指标.满吃黄金国 = if(帕依提提.存在,帕依提提.一环.计数(格.出生距离 <= 3 && 格.陆地 && !(格.沙漠 && !格.丘陵) && 格.可见粮锤 >= 3),0)
指标.黄金国粮锤 = if(帕依提提.存在,帕依提提.一环.求和(格.可见粮锤,格.出生距离 <= 3 && 格.陆地 && !(格.沙漠 && !格.丘陵)),0)
# 以下四个距离的 13 表示超过 12 格或未生成；这样缺席不会让其他奇观的命中变成未知。
指标.黄金国距离 = if(帕依提提.存在,min(13,帕依提提.出生距离),13)
指标.火山距离 = if(乞力马扎罗山.存在,min(13,乞力马扎罗山.出生距离),13)
指标.翻倍距离 = if(百内国家公园.存在,min(13,百内国家公园.出生距离),13)
指标.科技山距离 = if(约塞米蒂国家公园.存在,min(13,约塞米蒂国家公园.出生距离),13)
# 所有自然奇观按整座排序，双格取各自一环陆地最好的两格，10 格外不计产出。
指标.首奇距离 = 自然奇观.最小值(格.出生距离)
指标.次奇距离 = 自然奇观.第N小(2,格.出生距离)
指标.首奇双格 = 自然奇观.求和(格.一环.前N求和(2,邻格.可见粮锤,邻格.陆地),格.奇观次序 == 1 && 格.出生距离 <= 10)
指标.次奇双格 = 自然奇观.求和(格.一环.前N求和(2,邻格.可见粮锤,邻格.陆地),格.奇观次序 == 2 && 格.出生距离 <= 10)
指标.文明距离 = 文明.最小值(格.出生距离)
指标.城邦距离 = 城邦.最小值(格.出生距离)
指标.优质分城 = 分城.计数(true)
# 分榜独立筛选，不以造金字塔为其他榜单的前提。
结果.黄金国金字塔 = 前沿(满吃黄金国,黄金国粮锤,双格粮锤)
条件.黄金国金字塔 = 黄金国距离 <= 2 && 淡水 == 1 && 圈外平沙 >= 1 && 石头数 >= 1
结果.黄金国高产格 = 前沿(四文格粮锤,双格粮锤,奇观金币)
条件.黄金国高产格 = 黄金国距离 <= 3
结果.满吃黄金国 = 前沿(黄金国粮锤,四文格粮锤,双格粮锤)
条件.满吃黄金国 = 满吃黄金国 == 9
结果.WiFi山开局 = 前沿(双格粮锤,奇观好格,森林数)
条件.WiFi山开局 = 火山距离 <= 3
结果.翻倍山开局 = 前沿(粮锤,一环生产,林丘数)
条件.翻倍山开局 = 翻倍距离 <= 3
结果.科技山开局 = 前沿(奇观科技,一环生产,粮锤)
条件.科技山开局 = 科技山距离 <= 3
结果.金字塔备选 = 前沿(粮锤,一环文化,森林数)
条件.金字塔备选 = 圈外平沙 >= 1 && 石头数 >= 1 && 淡水 == 1
结果.双奇观 = 前沿(首奇双格,次奇双格,次奇距离↓)
条件.双奇观 = 次奇距离 <= 10
结果.贴脸双奇观 = 前沿(双格粮锤,次奇双格,次奇距离↓)
条件.贴脸双奇观 = 首奇距离 <= 2 && 次奇距离 <= 10
结果.极限首都 = 前沿(单格粮锤,双格粮锤,粮锤)
结果.高产开局 = 前沿(单格总产,一环高产,一环生产)
结果.低争扩张 = 前沿(粮锤,优质分城,文明距离)
结果.三环地力 = 前沿(粮锤,林丘数,奢侈数)
结果.奇观贴脸 = 命中
条件.奇观贴脸 = min(黄金国距离,火山距离,翻倍距离,科技山距离) <= 2
累计.九格命中 = 满吃黄金国 == 9
计算.满吃黄金国张数 = 九格命中
分母 = 全部地图
概率.三环黄金国 = 黄金国距离 <= 3
概率.三环WiFi山 = 火山距离 <= 3
概率.三环翻倍山 = 翻倍距离 <= 3
概率.三环科技山 = 科技山距离 <= 3
概率.四选一贴脸 = min(黄金国距离,火山距离,翻倍距离,科技山距离) <= 2''',
    '开局 · 葡萄牙制图前帕累托': '''名称 = 葡萄牙 · 制图前扩张与奇观
地图类型 = 岛屿板块
地图尺寸 = 巨大
气温 = 标准
世界年龄 = 新世界
降雨量 = 潮湿
海平面 = 低
资源丰富度 = 丰富
起始位置 = 传奇
地脉 = 开启
存储 = 仅结果
对象 = 文明开局
领袖 = 若昂三世
游戏种子 = 93300000
# 随机AI与城邦数跟随尺寸，巨大默认11个AI、18个城邦。
对象条件 = 中心.可坐城
分城条件 = 格.沿海 && 格.陆海可达 && 格.陆海步数 <= 12 && (!格.对手陆海可达 || 格.陆海步数 < 格.对手陆海步数)
分城优先 = -格.陆海步数
覆盖半径 = 3
指标.优势沿海 = 布局.计数(格.沿海)
指标.近海八步 = 布局.计数(格.沿海 && 格.陆海步数 <= 8)
指标.本岛城 = 布局.计数(格.同陆块)
指标.异大陆城 = 分城.计数(格.异大陆)
指标.明显领先 = 分城.计数(!格.对手陆海可达 || 格.对手陆海步数 >= 格.陆海步数 + 4)
指标.近邻文明 = 文明.计数(格.陆海可达 && 格.陆海步数 <= 20)
指标.沿海外邻 = 文明.计数(格.沿海 && 格.陆海可达 && 格.陆海步数 <= 20)
指标.近海城邦 = 城邦.计数(格.沿海 && 格.陆海可达 && 格.陆海步数 <= 20)
指标.孤品数 = 覆盖区.计数(格.孤品)
指标.奇观数 = 覆盖区.去重计数(格.奇观编号,格.奇观)
指标.奢侈种类 = 覆盖区.去重计数(格.资源编号,格.奢侈)
指标.地力 = 布局.第N小(4,格.一环.前N求和(3,邻格.可见粮锤))
结果.八步扩张与奇观 = 前沿(近海八步,奇观数)
结果.十二步扩张与奇观 = 前沿(优势沿海,奇观数)
结果.八步扩张与孤品 = 前沿(近海八步,孤品数)
结果.八步扩张与近邻 = 前沿(近海八步,近邻文明)
结果.本岛与异大陆 = 前沿(本岛城,异大陆城)
结果.奇观与地力 = 前沿(奇观数,地力)
结果.八城奇观与孤品 = 前沿(奇观数,孤品数)
条件.八城奇观与孤品 = 近海八步 >= 8
结果.八城贸易与奇观 = 前沿(沿海外邻,奇观数)
条件.八城贸易与奇观 = 近海八步 >= 8
结果.八城贸易与孤品 = 前沿(沿海外邻,孤品数)
条件.八城贸易与孤品 = 近海八步 >= 8
结果.八城贸易与地力 = 前沿(沿海外邻,地力)
条件.八城贸易与地力 = 近海八步 >= 8
结果.八城领先与近邻 = 前沿(明显领先,近邻文明)
条件.八城领先与近邻 = 近海八步 >= 8
结果.八城异大陆与孤品 = 前沿(异大陆城,孤品数)
条件.八城异大陆与孤品 = 近海八步 >= 8
结果.贸易与扩张 = 前沿(近海八步,沿海外邻,明显领先)
结果.领土与接触 = 前沿(优势沿海,近邻文明,本岛城)
结果.孤品奇观 = 前沿(近海八步,孤品数,奇观数)
结果.异大陆 = 前沿(优势沿海,异大陆城,奢侈种类)
结果.地力前沿 = 前沿(近海八步,地力,沿海外邻)
分母 = 全部地图
概率.近海八城 = 近海八步 >= 8
概率.八城七邻 = 近海八步 >= 8 && 近邻文明 >= 7
概率.八城双奇双孤 = 近海八步 >= 8 && 孤品数 >= 2 && 奇观数 >= 2''',
    '指定奇观 · 采集': '''名称 = 百内国家公园
对象 = 指定奇观
主奇观 = 百内国家公园
指标.林丘 = 主奇观.一环.计数(格.林丘)
指标.淡水城址 = 主奇观.二环.计数(格.可坐城 && 格.淡水)
指标.最高粮锤 = 主奇观.一环.最大值(格.可见粮锤)
派生.综合 = 林丘 * 2 + 淡水城址
排行榜 = 林丘, 综合
分布 = 林丘
分母 = 有对象地图
概率.全林丘 = 林丘 == 8
前沿.综合开局 = 林丘, 最高粮锤'''
}

# 使用语法树识别算术和比较，不执行用户代码，也不接受任意函数、索引、成员或任意 SQL。
OPS = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul,
       ast.Div: operator.truediv, ast.Lt: operator.lt, ast.LtE: operator.le,
       ast.Gt: operator.gt, ast.GtE: operator.ge, ast.Eq: operator.eq, ast.NotEq: operator.ne,
       ast.USub: operator.neg, ast.Not: operator.not_}


class Formula:
    def __init__(self, text, allowed, boolean=False):
        self.deps = set()
        def parse(node):
            if isinstance(node, ast.Name):
                if node.id not in allowed:
                    raise ValueError('未知指标或字段：' + node.id)
                self.deps.add(node.id)
                return operator.itemgetter(node.id)
            if isinstance(node, ast.Constant) and type(node.value) in (int, float) and abs(node.value) <= 1e15:
                return lambda row: node.value
            if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and not node.keywords:
                functions = {'min':min, 'max':max, 'abs':abs, 'sqrt':math.sqrt, 'log10':math.log10}
                func = functions.get(node.func.id)
                if func and (2 <= len(node.args) <= 16 if func in (min,max) else len(node.args) == 1):
                    args = [parse(x) for x in node.args]
                    return lambda row: func(*(arg(row) for arg in args))
            if isinstance(node, ast.BoolOp):
                reduce = all if isinstance(node.op, ast.And) else any
                args = [parse(arg) for arg in node.values]
                return lambda row: reduce(arg(row) for arg in args)
            if isinstance(node, ast.Compare) and len(node.ops) == 1:
                op = OPS.get(type(node.ops[0]))
                lhs, rhs = parse(node.left), parse(node.comparators[0])
            elif isinstance(node, ast.BinOp):
                op = OPS.get(type(node.op))
                lhs, rhs = parse(node.left), parse(node.right)
            elif isinstance(node, ast.UnaryOp) and type(node.op) in OPS:
                op, arg = OPS[type(node.op)], parse(node.operand)
                return lambda row: op(arg(row))
            else:
                raise ValueError('只支持指标名、数值、四则、比较、逻辑和 min/max/abs/sqrt/log10')
            if not op:
                raise ValueError('此运算符不可用')
            return lambda row: op(lhs(row), rhs(row))
        try:
            expression = re.sub('!(?!=)', ' not ', text.replace('&&', ' and ').replace('||', ' or '))
            tree = ast.parse(expression.strip(), mode='eval')
        except (SyntaxError, ValueError) as exc:
            raise ValueError('无法解析表达式：' + text) from exc
        if sum(1 for _ in ast.walk(tree)) > 128:
            raise ValueError('表达式过长')
        if boolean and not (isinstance(tree.body, (ast.BoolOp, ast.Compare)) or
                            isinstance(tree.body, ast.UnaryOp) and isinstance(tree.body.op, ast.Not)):
            raise ValueError('概率或筛选条件必须是比较式或逻辑式')
        self.fn = parse(tree.body)
        # 原生统计只接收通过上面白名单的树，不解析或执行用户脚本。
        self.tree = tree.body

    def __call__(self, row):
        if any(row[name] is None for name in self.deps):
            return None
        try:
            value = self.fn(row)
            if type(value) is bool:
                return int(value)
            return value if math.isfinite(value) else None
        except (ArithmeticError, ValueError):
            return None


BIOMES = ('海洋', '海岸', '草原', '平原', '沙漠', '冻土', '雪地')
FEATURES = ('无地貌', '火山', '泛滥平原', '冰', '沼泽', '雨林', '森林', '礁石', '绿洲', '地热裂缝')
YIELDS = ('粮食', '生产力', '金币', '科技', '文化', '信仰')
MAP_FIELDS = ('陆地孤品数', '可坐城数', '奇观数', '最近双奇观距离')
TILE_FIELDS = (*BIOMES, *FEATURES, *YIELDS, '丘陵', '林丘', '邻接数', '粮锤', '总产出', '净增产出', '有可见资源')


def fields(text):
    if not isinstance(text, str) or not text.strip() or len(text.encode()) > 16384 or '\0' in text:
        raise ValueError('请填写统计方案（最多 16 KiB）')
    result = {}
    for n, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        key, _, value = (s.strip() for s in line.partition('='))
        if not key or not value or key in result:
            raise ValueError(f'第 {n} 行缺少字段、值或字段重复：{key}')
        result[key] = value
    return result


def benefit_sum(values):
    # 不依赖两端系统 Python 的浮点 sum 实现。与 C++ 一致，整数仍按任意精度累加。
    total = correction = 0
    for value in values:
        updated = total + value
        correction += (total - updated) + value if abs(total) >= abs(value) else (value - updated) + total
        total = updated
    return total + correction


class Plan:
    """编译采集头与独立结果策略；仅结果任务在计算端和接收端使用同一份定义。"""
    def __init__(self, text, catalog, probe=None, scripts=()):
        self.text = text
        raw = fields(text)
        def choice(key, choices):
            value = raw.pop(key, choices[0])
            if value not in choices:
                raise ValueError(key + ' 可选：' + '、'.join(choices))
            return value
        def section(prefix):
            return {k[len(prefix)+1:]: raw.pop(k) for k in list(raw) if k.startswith(prefix + '.')}
        self.settings = {}
        if any(label in raw for label,_ in MAP_OPTIONS.values()):
            for key,(label, names) in MAP_OPTIONS.items():
                choices = scripts if key == 'script' else names
                if raw.get(label) not in choices:
                    raise ValueError(f'方案带地图设置时必须填写完整。{label} 可选：' + '、'.join(filter(bool, choices)))
                self.settings[key] = choices.index(raw.pop(label))
        self.kind = choice('对象', ('地图摘要', '奇观受益区', '地图', '指定奇观', '全部可坐城格', '文明开局'))
        self.name = raw.pop('名称', self.kind)
        self.storage = choice('存储', ('完整明细', '仅结果', '指标矩阵'))
        self.matrix = self.storage == '指标矩阵'
        self.reduced = self.storage != '完整明细'
        self.facts = 0
        self.required_facts = set()
        if '附存' in raw:
            if self.reduced:
                raise ValueError('只有完整明细可附存历史事实')
            for item in re.split('[,，]',raw.pop('附存')):
                if item.strip() not in ('地图摘要','奇观受益区'):
                    raise ValueError('附存可选地图摘要、奇观受益区')
                self.facts |= 7 if item.strip() == '地图摘要' else 8
        self.denominator = choice('分母', ('全部地图', '有对象地图', '全部对象'))
        self.unique = choice('每图', ('最佳', '全部')) == '最佳'
        top = raw.pop('每榜', '10')
        if not top.isascii() or not top.isdigit() or len(top) > 3 or not 1 <= int(top) <= 100:
            raise ValueError('每榜必须是 1 到 100 的整数')
        self.limit = int(top)
        self.wonder = 0
        if self.kind in ('指定奇观', '奇观受益区'):
            target = raw.pop('主奇观', '')
            self.wonder = next((int(k) for k, v in catalog.get('wonders', {}).items() if v == target), 0)
            if not self.wonder and (target or self.kind == '指定奇观'):
                raise ValueError('请填写主奇观的完整官方名称，并确保已构建 seedlab')
        self.columns = section('指标')
        self.derived = {}
        if not 1 <= len(self.columns) <= MAX_COLUMNS:
            raise ValueError(f'请定义 1–{MAX_COLUMNS} 项「指标.名称 = 表达式」')
        self.names = list(self.columns)
        self.header = self.schema = None
        self.opening = None
        self.water = True
        self.saved = []
        if self.kind == '地图摘要':
            self.saved = [Formula(expr, MAP_FIELDS) for expr in self.columns.values()]
            self.dependencies = set().union(*(f.deps for f in self.saved))
            for field,bit,name in [('可坐城数',1,'centers'),('陆地孤品数',2,'singles'),('最近双奇观距离',4,'pairs')]:
                if field in self.dependencies:
                    self.facts |= bit
                    self.required_facts.add(name)
        elif self.kind == '奇观受益区':
            self.facts |= 8
            self.required_facts.add('wonders')
            self.goods = catalog.get('resources', {})
            for expr in self.columns.values():
                m = re.fullmatch(r'受益格\.(计数|求和|最大值|最小值)\((.+)\)', expr)
                if not m:
                    raise ValueError('请使用 受益格.计数/求和/最大值/最小值(格.字段)')
                self.saved.append((m[1], Formula(m[2].replace('格.', ''), (*TILE_FIELDS, *self.goods.values()))))
            self.needed = set().union(*(f.deps for _, f in self.saved))
        else:
            choice('资源层', ('开局',) if self.kind == '文明开局' else ('天然',))
            self.water = choice('水上资源', ('计入', '排除')) == '计入'
            water = int(self.water)
            condition = raw.pop('对象条件', 'true')
            self.schema = [[self.kind, self.wonder, water, condition], list(self.columns.values())]
            if self.kind == '文明开局':
                def integer(label, low, high, default):
                    if label not in raw:
                        return default
                    value = raw.pop(label)
                    if not re.fullmatch(r'-?[0-9]{1,10}', value) or not low <= int(value) <= high:
                        raise ValueError(f'{label} 必须是 {low} 至 {high} 的整数')
                    return int(value)
                leader = raw.pop('领袖', '')
                if not leader or re.search(r'\s', leader):
                    raise ValueError('文明开局请填写领袖中文全名、键或随机文明')
                if leader == '随机文明':
                    leader = 'RANDOM'
                game = integer('游戏种子', -2**31, 2**31-1, 93300000)
                ai = integer('随机AI', 1, 19, -1)
                minors = integer('城邦数', 0, 24, -1)
                sites = raw.pop('分城条件', '')
                if not sites and any(k in raw for k in ('分城优先', '分城上限', '覆盖半径')):
                    raise ValueError('分城优先、分城上限和覆盖半径需要分城条件')
                radius = integer('覆盖半径', 0, 3, 3)
                limit = integer('分城上限', 0, 6996, -1)
                priority = raw.pop('分城优先', '')
                self.opening = [f'{leader} {game} {ai} {minors} {radius} {limit}', sites, priority]
                # 预测口径及布局规则是对象身份的一部分，不能复用另一局的列。
                self.schema[0].extend(['opening-v1', *self.opening])
        self.key = signature(self.schema or ['facts', self.facts])
        values = list(self.columns.values()) if self.schema else []
        mode = 2 if self.opening else int(self.kind == '全部可坐城格')
        self.header = '\n'.join([f'{self.key} {mode} {self.wonder if self.schema else 0} '
                                f'{int(self.water)} {len(values)} {self.facts}',
                                condition if self.schema else 'true', *(self.opening or ()), *values]) + '\n'
        self.stage = check_header(probe, probe.stat().st_mtime_ns, self.header) if probe else None
        for name, expr in section('派生').items():
            self.derived[name] = Formula(expr, self.names)
            self.names.append(name)
        if (len(self.names) > MAX_COLUMNS or len(set(self.names)) != len(self.names) or
                any(not re.fullmatch(r'[^\W\d]\w{0,23}', n) for n in self.names)):
            raise ValueError(f'最多 {MAX_COLUMNS} 个不重复的指标与派生列，列名不能以数字开头或含标点')
        self.where = Formula(raw.pop('筛选'), self.names, True) if '筛选' in raw else None
        self.tests = {k: Formula(expr, self.names, True) for k, expr in section('概率').items()}
        if not all(self.tests):
            raise ValueError('请为概率条件命名')
        def axes(expr):
            result = []
            for item in re.split('[,，]', expr):
                item = item.strip()
                name = item.rstrip('↑↓').strip()
                if name not in self.names or name in [k for k, _ in result]:
                    raise ValueError('请检查指标名是否存在或重复：' + name)
                result.append((name, -1 if item.endswith('↓') else 1))
            return result
        self.views = []
        for key in ['排行榜', '分布', '汇总']:
            if key in raw:
                self.views.extend((key, n, [(n, d)]) for n, d in axes(raw.pop(key)))
        for key, limits in [('分组榜', (2, 2)), ('前沿', (2, 3))]:
            for name, expr in section(key).items():
                if not name:
                    raise ValueError('请为统计视图命名')
                dims = axes(expr)
                if not limits[0] <= len(dims) <= limits[1]:
                    raise ValueError(f'{key}需要 {limits[0]} 至 {limits[1]} 个不同指标')
                self.views.append((key, name, dims))
        # 独立声明的结果各自决定条件、排序、同图去重与上限。简写仍可用于旧方案。
        self.filters, self.limits, self.unique_by = {}, {}, {}
        self.stop_index, self.stop_after = None, None
        methods = {'排行榜':(1,1), '分布':(1,1), '汇总':(1,1), '分组榜':(2,2), '前沿':(2,3)}
        matches = {}
        for name, expr in section('结果').items():
            i = len(self.views)
            if not re.fullmatch(r'[^\W\d]\w{0,23}', name) or any(name == v[1] for v in self.views):
                raise ValueError('结果名非法或重复：' + name)
            if expr == '命中':
                if not self.reduced:
                    raise ValueError('命中将逐条保存，请声明 存储 = 仅结果；完整明细可直接更换筛选条件')
                kind, dims = '命中', []
                matches[name] = i
            else:
                call = re.fullmatch(r'(排行榜|分布|汇总|分组榜|前沿)\((.+)\)', expr)
                if not call:
                    raise ValueError('结果应写为 排行榜(指标)、分布(指标)、汇总(指标)、分组榜(分组,指标)、前沿(指标,指标) 或 命中')
                kind, dims = call[1], axes(call[2])
                lo, hi = methods[kind]
                if not lo <= len(dims) <= hi:
                    raise ValueError('结果的维度不符：' + name)
            if '条件.'+name in raw:
                self.filters[i] = Formula(raw.pop('条件.'+name), self.names, True)
            if kind == '命中' and i not in self.filters and not self.where:
                raise ValueError('保存全部命中前请明确指定条件或筛选')
            if kind in ('排行榜','分组榜'):
                k = raw.pop('保留.'+name, str(self.limit))
                if not re.fullmatch('[0-9]{1,3}', k) or not 1 <= int(k) <= 100:
                    raise ValueError('每个榜保留 1–100 条')
                self.limits[i] = int(k)
                if '每图.'+name in raw:
                    self.unique_by[i] = choice('每图.'+name, ('最佳','全部')) == '最佳'
            self.views.append((kind, name, dims))
        if '停止' in raw:
            parts = [p.strip() for p in re.split('[,，]', raw.pop('停止'))]
            if len(parts)!=2 or parts[0] not in matches or not re.fullmatch('[1-9][0-9]{0,9}',parts[1]) or int(parts[1])>2**32:
                raise ValueError('停止 = 命中结果名, 正整数地图数（最多 4294967296）')
            self.stop_index, self.stop_after = matches[parts[0]], int(parts[1])
        # 累计量按对象相加；跨批只传可合并的充分统计量。比值等终值必须用全局总量重算。
        self.totals = {n:Formula(expr,self.names) for n,expr in section('累计').items()}
        self.scalars = {}
        for n,expr in section('计算').items():
            if n in self.totals:
                raise ValueError('统计量与累计量重名：' + n)
            self.scalars[n] = Formula(expr,(*self.totals,*self.scalars))
        if (bool(self.totals) != bool(self.scalars) or len(self.totals)>16 or
                any(not re.fullmatch(r'[^\W\d]\w{0,23}',n) for n in (*self.totals,*self.scalars))):
            raise ValueError('累计与计算必须同时提供，最多 16 个累计量，名称需合法')
        self.output_count = len(self.views) + len(self.tests) + len(self.scalars)
        self.explicit = self.output_count > 0 or self.matrix
        if self.matrix and len(self.names) < 2:
            raise ValueError('指标矩阵需要至少两个指标或派生列')
        if self.matrix and len(self.views) + len(self.tests) >= 20:
            raise ValueError('指标矩阵需预留一路采集，最多 19 个视图与概率条件')
        if self.output_count > 20:
            raise ValueError('每份方案最多 20 个统计视图或概率条件')
        if raw:
            raise ValueError('未知或不适用于该对象的字段：' + next(iter(raw)))

    def check_settings(self, spec):
        if any(spec.get(k) != v for k,v in self.settings.items()):
            raise ValueError('方案与地图参数不一致。请载入方案设置后新建任务，不能混入当前任务。')

    def history(self, data):
        if self.kind == '地图摘要':
            env = dict(陆地孤品数=len(data['singles'].get('origins', [])) if 'singles' in data else None,
                       可坐城数=data.get('centers'), 奇观数=len(data.get('wonderOrigins', data.get('wonders', []))),
                       最近双奇观距离=min((p[2] for p in data.get('pairs', [])), default=None))
            yield -1, 0, [f(env) for f in self.saved]
            return
        for wid, center, tiles, _ in data.get('wonders', []):
            if not tiles or (self.wonder and wid != self.wonder):
                continue
            rows = []
            for _, n, biome, hill, feature, resource, y, bonus in tiles:
                env = dict.fromkeys(self.needed, 0)
                env.update(zip(YIELDS, y))
                env.update(邻接数=n, 丘陵=hill == 1, 林丘=hill == 1 and feature in (5, 6),
                           有可见资源=resource >= 0, 粮锤=y[0]+y[1], 总产出=sum(y), 净增产出=sum(bonus))
                env[BIOMES[biome]] = env[FEATURES[feature]] = 1
                if resource >= 0:
                    env[self.goods.get(str(resource))] = 1
                rows.append(env)
            values = []
            for op, fn in self.saved:
                seq = [fn(r) for r in rows]
                values.append(None if None in seq else sum(map(bool, seq)) if op == '计数' else
                              {'求和': benefit_sum, '最大值': max, '最小值': min}[op](seq))
            yield center, wid, values


    def projection(self, schema):
        if self.schema and schema and schema[0] == self.schema[0]:
            columns = schema[1]
            return [columns.index(c)+1 if c in columns else None for c in self.schema[1]]
        return None


class Collector:
    """流式累加，不保留整个任务的城址表；只在同一对象上做联合判断。"""
    def __init__(self, plan, schemas):
        self.plan = plan
        self.projections = {}
        for key, schema in schemas.items():
            if mapping := plan.projection(schema):
                self.projections[key] = mapping
        self.valid = self.covered = self.objects = self.selected = 0
        self.coverage = dict.fromkeys(plan.columns, 0)
        self.saved_keys = [key for key, mapping in self.projections.items() if any(mapping)]
        self.results = [{} for _ in plan.views]
        self.dominated = [set() for _ in plan.views]
        self.view_maps = [0 for _ in plan.views]
        self.tests = {name: [0, 0] for name in plan.tests}
        self.sums = dict.fromkeys(plan.totals,0)
        self.sum_count = 0
        self.matched = [0]*len(plan.views)
        self.matches = [[] for _ in plan.views]
        self.hit_counts = [0]*len(plan.views)

    def combine(self, obj, source):
        # 补算过的历史列也能参与新方案。只合并对象域完全相同，并且格号逐一相同的记录。
        key, other = source
        extra = self.projections.get(key)
        if not extra or not any(extra):
            return
        old_key, rows = obj.get('custom', [None, []])
        old = self.projections.get(old_key)
        if not old or None not in extra:
            obj['custom'] = source
            return
        if not any(j and not i for i,j in zip(old, extra)):
            return
        if len(rows) != len(other) or any(a[0] != b[0] for a,b in zip(rows, other)):
            raise ValueError('补算明细与原有对象格号不一致，未合并')
        mapping = tuple(k if i or j else None for k, (i,j) in enumerate(zip(old, extra), 1))
        token = ('合并', mapping)
        self.projections[token] = mapping
        obj['custom'] = [token, [[a[0]] + [a[i] if i else b[j] if j else None for i,j in zip(old, extra)]
                                 for a,b in zip(rows, other)]]

    def includes(self, obj):
        if self.plan.schema is None:
            return self.plan.required_facts.issubset(obj)
        key = obj.get('custom', [None])[0]
        return key in self.projections and None not in self.projections[key]

    def add(self, seq, seed, obj, emit=None):
        self.valid += 1
        plan = self.plan
        if plan.schema:
            key, rows = obj.get('custom', [None, []])
            projection = self.projections.get(key)
            if not projection:
                return
            for column, index in zip(plan.columns, projection):
                if index is not None:
                    self.coverage[column] += 1
            absent = {k for k,i in zip(plan.columns, projection) if i is None}
            records = ((r[0], plan.wonder, [r[i] if i else None for i in projection]) for r in rows)
        else:
            absent = set()
            if plan.kind == '地图摘要':
                missing = {field for field,key in [('陆地孤品数','singles'),('最近双奇观距离','pairs'),
                                                     ('可坐城数','centers')] if key not in obj}
                absent.update(k for k,f in zip(plan.columns, plan.saved) if f.deps & missing)
            elif 'wonders' not in obj:
                return
            records = plan.history(obj)
        if not absent:
            self.covered += 1
        # 新列尚未覆盖旧批次时，原有的单项榜与概率继续使用它们自己的有效样本。
        for name, fn in plan.derived.items():
            if fn.deps & absent:
                absent.add(name)
        if plan.where and plan.where.deps & absent:
            return
        add_sums = plan.totals and not any(fn.deps & absent for fn in plan.totals.values())
        active = []
        for i, (kind, name, axes) in enumerate(plan.views):
            if i in plan.filters and plan.filters[i].deps & absent:
                continue
            if all(col not in absent for col,_ in axes):
                self.view_maps[i] += 1
                active.append((i, kind, name, axes, self.results[i]))
        # 每图只保留每个榜、每个分组的最佳对象，不先按单项裁掉联合极值。
        winners = {}
        matched = set()
        # 仅结果模式无逐图记录。对最终入选的地图随行保留极小的重建校验信息。
        ref = {k: obj[k] for k in ('width','rng','wonderOrigins','startRef') if k in obj} if plan.reduced else None
        hits, unknown = set(), set()
        filter_unknown = False
        seen = False
        for tile, wid, values in records:
            self.objects += 1
            row = dict(zip(plan.columns, values))
            for name, fn in plan.derived.items():
                row[name] = fn(row)
            if plan.where:
                ok = plan.where(row)
                if not ok:
                    filter_unknown |= ok is None
                    continue
            seen = True
            self.selected += 1
            # 矩阵取全局筛选后的同一对象，不受各榜独立条件、排名或同图去重影响。
            if emit is not None:
                emit(seq, tile, wid, obj['width'], row, ref)
            if add_sums:
                values = {name:fn(row) for name,fn in plan.totals.items()}
                if None not in values.values():
                    self.add_sums(values,1)
            for name, fn in plan.tests.items():
                value = fn(row)
                if value is None:
                    unknown.add(name)
                    continue
                if plan.denominator == '全部对象':
                    self.tests[name][0] += bool(value)
                    self.tests[name][1] += 1
                elif value:
                    hits.add(name)
            for i, kind, name, axes, bucket in active:
                if i in plan.filters and not plan.filters[i](row):
                    continue
                if kind == '命中':
                    self.matches[i].append(dict(seq=seq, seed=seed, tile=tile, wonder=wid, width=obj['width'],
                                                values=row, ref=ref))
                    self.hit_counts[i] += 1
                    matched.add(i)
                    continue
                x = row[axes[-1][0]]
                if x is None:
                    continue
                if kind == '汇总':
                    if not bucket:
                        bucket.update(count=1, low=x, high=x, mean=x)
                    else:
                        bucket['count'] += 1
                        bucket['low'] = min(x, bucket['low'])
                        bucket['high'] = max(x, bucket['high'])
                        n = bucket['count']
                        bucket['mean'] = bucket['mean'] * ((n-1)/n) + x/n
                    continue
                if kind == '分布':
                    bucket[x] = bucket.get(x, 0) + 1
                    if len(bucket) > 10000:
                        raise ValueError('分布超过 10000 个不同值，请换用离散指标')
                    continue
                if kind == '前沿':
                    if any(row[col] is None for col,_ in axes):
                        continue
                    point = tuple(row[col]*d for col,d in axes)
                    self.frontier(i, point, (point[-1], -seq, -tile, seed, wid, obj['width'], row, ref))
                    continue
                group = row[axes[0][0]] if kind == '分组榜' else None
                if kind == '分组榜' and group is None:
                    continue
                entry = (x*axes[-1][1], -seq, -tile, seed, wid, obj['width'], row, ref)
                if plan.unique_by.get(i, plan.unique):
                    if (i,group) not in winners or winners[i,group] < entry:
                        winners[i,group] = entry
                else:
                    self.rank(i, group, entry)
        for i in matched:
            self.matched[i] += 1
        for (i, group), entry in winners.items():
            self.rank(i, group, entry)
        if plan.denominator != '全部对象':
            for name, fn in plan.tests.items():
                if fn.deps & absent or (not seen and plan.denominator == '有对象地图'):
                    continue
                if name not in hits and (name in unknown or filter_unknown):
                    continue
                self.tests[name][0] += name in hits
                self.tests[name][1] += 1

    def frontier(self, i, point, entry, count=1):
        # 已被支配的点不会重新进入前沿。重复向量累计同值总数，代表位置按序号、格号选择。
        bucket, rejected = self.results[i], self.dominated[i]
        if point in rejected:
            return
        if point in bucket:
            old = bucket[point]
            old[0] += count
            if entry[:3] > old[1][:3]:
                old[1] = entry
        elif not any(all(a >= b for a,b in zip(other,point)) for other in bucket):
            for other in [p for p in bucket if all(a >= b for a,b in zip(point,p))]:
                del bucket[other]
            bucket[point] = [count, entry]
            if len(bucket) > 4096:
                raise ValueError('前沿点过多，请缩小统计范围或减少维度')
        elif len(rejected) < 16384:
            rejected.add(point)

    def rank(self, i, group, entry):
        bucket = self.results[i]
        heap = bucket.setdefault(group, [])
        if len(bucket) > 250:
            raise ValueError('分组超过 250 档，请使用离散指标')
        if len(heap) < self.plan.limits.get(i, self.plan.limit):
            heapq.heappush(heap, entry)
        elif entry > heap[0]:
            heapq.heapreplace(heap, entry)

    def add_sums(self, values, count):
        for name,x in values.items():
            self.sums[name] += x
            if not math.isfinite(self.sums[name]):
                raise ValueError('累计值溢出：' + name)
        self.sum_count += count

    def report(self):
        def item(entry, **kw):
            _, negseq, pos, seed, wonder, width, values, ref = entry
            if ref is not None:
                kw['ref'] = ref
            return dict(seq=-negseq, seed=seed, tile=-pos, width=width, wonder=wonder, values=values, **kw)
        views = []
        for (kind, name, axes), bucket in zip(self.plan.views, self.results):
            view = dict(kind=kind, name=name, axes=axes, coverage=self.view_maps[len(views)])
            if kind == '命中':
                i = len(views)
                view.update(hitMaps=self.matched[i], count=self.hit_counts[i], rows=self.matches[i])
            elif kind == '分布':
                view['hist'] = sorted(bucket.items())
            elif kind == '汇总':
                view['summary'] = dict(bucket)
            elif kind == '前沿':
                view['rows'] = [item(bucket[p][1], ties=bucket[p][0]) for p in sorted(bucket, reverse=True)]
            else:
                view['rows'] = [item(e, group=g) for g in sorted(bucket, reverse=axes[0][1]>0)
                                for e in sorted(bucket[g], reverse=True)]
            views.append(view)
        facts = dict(self.sums)
        for name,fn in self.plan.scalars.items():
            facts[name] = fn(facts) if self.sum_count else None
        return dict(name=self.plan.name, valid=self.valid, covered=self.covered, objects=self.objects, selected=self.selected,
                    sums=dict(self.sums), sumCount=self.sum_count, scalars={k:facts[k] for k in self.plan.scalars},
                    coverage=self.coverage if self.plan.schema else {}, denominator=self.plan.denominator,
                    tests={k: list(v) for k,v in self.tests.items()}, views=views, names=self.plan.names)

    def merge(self, report, *, snapshot=False):
        """只合并不相交的整图批次。Top K、前沿和直方图分别合并，绝不能拿候选重算概率。"""
        self.valid += report['valid']
        self.covered += report['covered']
        self.objects += report['objects']
        self.selected += report['selected']
        self.add_sums(report['sums'],report['sumCount'])
        for key,count in report['coverage'].items():
            self.coverage[key] += count
        for key,(hits,n) in report['tests'].items():
            self.tests[key][0] += hits
            self.tests[key][1] += n
        if len(report['views']) != len(self.results):
            raise ValueError('统计输出数量不符')
        for i, view in enumerate(report['views']):
            kind, name, axes = self.plan.views[i]
            if (view['kind'],view['name']) != (kind,name) or list(map(tuple,view['axes'])) != axes:
                raise ValueError('统计输出定义不符')
            bucket = self.results[i]
            self.view_maps[i] += view['coverage']
            if kind == '命中':
                self.matched[i] += view['hitMaps']
                self.hit_counts[i] += view['count']
            elif kind == '分布':
                for value,count in view['hist']:
                    bucket[value] = bucket.get(value,0) + count
                if len(bucket) > 10000:
                    raise ValueError('分布超过 10000 个不同值，请换用离散指标')
            elif kind == '汇总':
                part = view['summary']
                if not part:
                    continue
                if not bucket:
                    bucket.update(part)
                else:
                    total = bucket['count'] + part['count']
                    bucket.update(count=total, low=min(bucket['low'],part['low']), high=max(bucket['high'],part['high']),
                                  mean=bucket['mean']*(bucket['count']/total)+part['mean']*(part['count']/total))
            else:
                for r in view['rows']:
                    values = r['values']
                    point = tuple(values[col]*d for col,d in axes)
                    ref = r['ref'] if self.plan.reduced else None
                    entry = (point[-1], -r['seq'], -r['tile'], r['seed'], r['wonder'], r['width'], values, ref)
                    if kind == '前沿' and snapshot:
                        # 本地快照中的点已经互不支配，恢复时无需再次两两比较。
                        bucket[point] = [r['ties'],entry]
                    elif kind == '前沿':
                        self.frontier(i,point,entry,r['ties'])
                    else:
                        self.rank(i, r.get('group'), entry)
