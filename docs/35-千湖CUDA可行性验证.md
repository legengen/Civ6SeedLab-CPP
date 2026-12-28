# 35 · 巨大千湖 CUDA 可行性验证

[返回总览](00-算法总览.md) · [设备内核](../experiments/gpu/terrain.inc) · [设备与双缓冲](../experiments/cuda/device.cpp) · [对照探针](../experiments/gpu/probe.cpp) · [逐轮数据](benchmark-cuda-4050.json)

> 本章是 `79c2ca9` 的第一轮双缓冲实验记录。当前实现已把孤峰、大陆和边界火山移到 GPU，并支持独立的 `cuda_probe scan`。第二轮数据见[第 36 章](36-千湖异构流水线.md)，当前跨平台多地图实现见[第 39 章](39-多地图GPU流水线.md)。

**结论：值得继续做大批量加速，暂不替换默认 CPU 路径。** 这台 RTX 4050 笔记本上，巨大千湖生成到自然奇观的吞吐提高了 32.2%，完整开局提高了 19.9%。地形阶段的 7.03 倍不是整个筛选器的加速比。当时仅测试了巨大千湖，探针尚未接入 `seedlab scan`、网页、历史任务或正式安装包。

## 灵感来源与实现边界

GPU 批量筛图的灵感来自 **[ZhaoboDing/CivSeedCPP](https://github.com/ZhaoboDing/CivSeedCPP)**。此前同机对照的是其 [3e7a7bf 版本](https://github.com/ZhaoboDing/CivSeedCPP/tree/3e7a7bf058db09b1146e67bb519e909474ace083)。该版本的 [构建配置](https://github.com/ZhaoboDing/CivSeedCPP/blob/3e7a7bf058db09b1146e67bb519e909474ace083/CMakeLists.txt) 使用 `CIVSEED_D3D11`、DirectCompute 和 HLSL，**不是 CUDA**。它启发了跨种子分批和单图内部按阶段并行的实验。本文不比较两个项目的速度。

本实验以本项目 `b2cbebf` 的 CPU 生成器为对照，独立编写 CUDA 内核及主机端接续逻辑，没有引入对方的源码、着色器或二进制。实现依据见 [随机数与网格](01-随机数与网格.md)、[分形与海陆](02-分形与海陆.md)、[板块与气候](03-板块与气候.md) 及 [XP2 调用链](14-千湖原版调用链.md)。本轮复查了 XP2 `Lakes.lua`、`TerrainGenerator.lua` 与基础版 `MountainsCliffs.lua`、`MapUtilities.lua` 的相关步骤。

## 测量结果

2026-12-28，Windows x64，Ryzen 7 7735H，GeForce RTX 4050 Laptop 6 GB，驱动 591.74，MinGW GCC 14.2，Release `-O3 -DNDEBUG -ffp-contract=off`。实验代码 `79c2ca9`，NVRTC 12.8 编译 `sm_89`。默认巨大千湖，寒冷、新世界、潮湿、标准海平面、丰富资源、传奇开局、地脉开启，随机文明对手与自然奇观。

每轮从地图种子 `190000` 开始，16 个常驻 CPU 工作线程，混合路径每批 512 张。每个终点先各预热 1,024 张负数种子。奇数轮先 CPU 后混合，偶数轮相反。下表取每条路径 6 轮的张/秒中位数，再计算比值；同一轮两条路径使用相同的 8,192 个输入，不将重复跑分当作不同样本。计时包含 GPU 提交、回传、线程同步、孤峰恢复及指定终点前的所有 CPU 工作；不含一次性初始化、对照检查和写出 CSV。

| 终点 | 纯 CPU 张/秒 | 混合张/秒 | 吞吐变化 | 具体口径 |
|---|---:|---:|---:|---|
| `terrain` | 14,882.7 | 104,611.0 | 7.03 倍 | 包含孤峰、气候及海岸，尚未划分大陆 |
| `wonders` | 5,071.8 | 6,703.5 | +32.2% | 每张都生成至自然奇观，尚无资源 |
| `starts` | 2,866.0 | 3,436.8 | +19.9% | 每张都以秦始皇、游戏种子 93300000 计算开局含资源和城邦落点，不反查城邦身份 |
| `horses` | 4,355.1 | 5,416.6 | +24.4% | 托米丽司、游戏种子 93300000、11 个 AI、18 城邦；命中 36 张 |

十马条件：帕依提提存在、玩家距其占格不超过 6 格、以该奇观为中心一至十环至少 10 份陆地马，计算开局补偿。缺少目标奇观立即淘汰；其余通过正式的 `predict_starts` 和 `cli::evaluate`，不计算 CSV 文本或网页开销。另以历史区间 3,072 张交替 4 轮，两边逐种子命中标志完全相同，均命中 17 张，吞吐 4,223.5 → 5,525.2 张/秒。此区间是主测的子集。

主测进程初始化（含驱动上下文、NVRTC 即时编译、分配双缓冲）约 **946 ms**。若每次任务都重启进程，按 `初始化秒数 ÷ (1/CPU吞吐 − 1/混合吞吐)` 粗估，奇观与完整开局分别要约 1.97 万和 1.63 万张才抵消这笔额外成本；这不是实测的切换阈值。若常驻复用设备，成本可跨任务分摊。奇观混合路径单轮范围 6,261～8,098 张/秒，受功耗、温度和后台负载影响，不以峰值承诺长期速度。

## 分工与随机数对齐

1. **每图独立的随机流**。`prepare` 按 32 位回绕的 `first + index` 取种子。主机以 `Random::skip` 预计算一组仿射变换 `T^i` 和 `T^(13i)`。每图三张海陆场占 `2112 + 8320 × 2 = 18752` 次，两张高程场再消耗 `8320 × 2` 次。每组 13 个中心的重试次数不固定，所以逐图顺序选中心，记录两组山脊起始状态，再跨过对应的 106,496 次扰动。
2. **分形和山脊**。每张场由 256 线程按层生成。首层按列编号，后续层跳过原有点，按每对奇偶列实际新增的点数计算抽取序号。每层开始前复制环绕边界，最后一层结束后不再修补右列。山脊按点并行，每点在原序列的 `13i` 偏移开始，连续取 13 次，方向查表，保留原整数截断。分位数不含边界，插值包含边界。
3. **海陆和沿岸降山**。每图一个线程块，先以旧图层判断资格，再平移、叠加。保留零基读取和一基写入的差异。同分接缝取较小下标。对按列扫描的条件抽数，先投票、按命中位数求前缀和，再按原序号抽取，未命中的格子不消耗随机数。
4. **孤峰不搬到 GPU**。本脚本中，候选为现有非山陆格。顺序抽选达标后原算法会跳过剩余池，因此总抽数恰等于候选数，且孤峰不会改变海陆。GPU 据此确定气候起点，不预测孤峰落点；CPU 从沿岸降山的终态重放原 `lonely_mountains`，逐图断言终态和抽数吻合。只有千湖这种气候不依赖新增山峰的情况才能这样接续。
5. **气候与海岸**。GPU 再生成三张场，用主机按双精度原式预先计算的纬度界限判定气候。三轮浅海扩张按轮同步，每轮先确定全部候选，再按列分配随机数。将海陆、降山后的海拔、气候和状态回传，每张约 20.5 KiB。
6. **双缓冲**。两个 CUDA Stream 分别持有设备工作区和锁页主机缓冲。上一批 CPU 还在计算时下一批可在显卡执行，主机读完才复用该槽。`begin_generation` 清除上一图资源；`finish_generation` 使用原 CPU 实现计算大陆、火山、河湖、地貌、奇观。资源和文明分配未重写。混合路径与纯 CPU 同样按输入序号记录结果，不以 GPU 线程完成次序代替种子顺序。

## 如何复现

默认关闭 `SEEDLAB_CUDA_PROBE`。只在实验构建内启用，不需要改驱动或向正式程序添加 DLL。下面使用本次实测的 Windows x64、MinGW、CMake 3.22+、Python 和 NVIDIA 官方预编译包。包只放在被忽略的构建目录，`PATH` 仅影响当前 PowerShell 会话。已安装完整工具包时也可省略 `SEEDLAB_CUDA_WHEELS`，让 CMake 查找 `CUDA::cuda_driver` 与 `CUDA::nvrtc`，该方式未在本次环境验证。

```powershell
py -3 -m pip install --only-binary=:all: --no-deps --target build-cuda-poc/deps nvidia-cuda-nvrtc-cu12==12.8.93 nvidia-cuda-runtime-cu12==12.8.90
$deps = (Resolve-Path build-cuda-poc/deps).Path
cmake -S . -B build-cuda-poc -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release -DSEEDLAB_CUDA_PROBE=ON "-DSEEDLAB_CUDA_WHEELS:PATH=$deps"
cmake --build build-cuda-poc --target cuda_probe --parallel 8
ctest --test-dir build-cuda-poc -R '^cuda_' --output-on-failure
$env:PATH = "$deps\nvidia\cuda_nvrtc\bin;$env:PATH"
$exe = '.\build-cuda-poc\experiments\cuda\cuda_probe.exe'
& $exe --verify 257 --batch 63
& $exe --threads 16 --batch 512 --first 190000 --count 8192 --rounds 6
& $exe --threads 16 --batch 512 --first 190000 --count 3072 --rounds 4 --stage horses
```

`--verify` 的数量是每组配置的张数，不是总张数；它只运行对照，不跑吞吐。测速可选 `--stage terrain|wonders|starts|horses|all`。探针在 CUDA 缺失、即时编译失败或结果不一致时返回错误，不静默改跑 CPU。

## 验证边界

- 六个起始状态，对照 8,321 个逐次偏移及 8,192 个山脊偏移，共 99,078 个完整 32 位状态；CPU 参考逐次抽数，不使用跳跃表。
- 3 种气温 × 3 种海平面 × 每组 257 个输入，共 2,313 次对照。包含符号边界、回绕、重复种子、非整批尾数。随组变化世界年龄、降雨、资源及开局档位，并非所有参数的笛卡尔积。其中特别抽查 612 组的 5 张基础分形、2 张山脊场、3 张气候场，逐样本相同。
- 每个输入都对照海陆、海拔、气候、阶段抽数、大陆、河流、湖泊、地貌、奇观占格与顺序、天然资源、主要文明、城邦、回退和开局补偿等。基准轮次只核对逐种子摘要及命中标志，不能替代上述逐格验证。
- CUDA 专项 CTest 2/2、关闭 `SEEDLAB_CUDA_PROBE` 的独立 Release 构建 18/18 通过。`python tests/compare_builds.py build-simd-release build-cuda-control --extra 2` 在 17 种脚本、6 档尺寸上对照的是新旧 **CPU** 路径：612 组地图的奇观和天然资源两个终点、918 次开局输出逐字节一致。
- 独立 CPU 版 `seedlab bench` 在主测区间分别得到奇观校验和 `2910260022`、完整开局校验和 `3939827023`，均与探针相同。普通 `scan` 的十马条件命中 36 张，前 3,072 张中有 17 张；此处只对比 CLI 的数量，不声称逐行比较了 CSV。
- 对照对象是本项目 CPU 引擎，不是实机正确率证明。没有调用游戏 DLL，没有验证其他地图、尺寸、显卡或 Mac。没有在网页或正式 CLI 开放 GPU 选项。
