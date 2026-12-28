# 37 · 网页可选 GPU 加速

[算法总览](00-算法总览.md) · [异构流水线与灵感来源](36-千湖异构流水线.md) · [后端选择](../src/compute.cpp) · [设备检测](../experiments/cuda/device.cpp) · [接口回归](../tests/compute.cjs)

## 使用

Apple Silicon 实验包见[第 38 章](38-Apple-Silicon-Metal加速.md)。Windows x64 实验包只需要一个入口：完整解压，双击 `启动网页筛选器.cmd`。在 **手动筛选 → 筛选设置 → 地图设置 → 扫描范围** 选择计算方式。没有 CUDA 显卡的机器可以运行同一个程序。浏览器标签页带有「GPU 实验版」字样，判断所用设备请看进度条下方，而不是只看设置。

| 方式 | 行为 |
| --- | --- |
| 自动（默认） | 只在设备可用、地图支持、此次连续扫描张数达到阈值时使用 GPU + CPU。 |
| CPU | 不提交 GPU 任务，线程数沿用共享设置。 |
| GPU 加速 | 跳过张数阈值。无合适显卡时按钮禁用；地图不支持、初始化或设备计算失败时转 CPU，并显示原因。 |

支持**巨大千湖**（106×66）连续手动筛选，包括只筛地图、同时筛出生点、单方案与多方案、备选条件组、孤品和聚类排名。种子清单、其他地图或尺寸、规则筛选、反查、预览和统计仍走原路径。普通 `seedlab scan` 仍默认 CPU；实验包里用 `scan --backend gpu` 强制使用设备，不可用会报错。`cuda_probe scan` 和 `metal_probe scan` 复用该入口，网页不依赖探针。

阈值是本机经验值而非自动跑分。服务刚启动时，首次使用需即时编译，自动模式从 **16,384 张**起启用；同一进程已有编译结果后，CUDA 降为 **2,048 张**，Metal 降为 **1,024 张**。暂停续跑或追加时只计算本次剩余量。进程退出后内存里的编译结果失效。小批量手动选 GPU 可能更慢。

## 计算与恢复

1. `GET /api/compute` 从**运行服务的机器**检测设备，不读取浏览器的图形渲染器。Windows 实验版按需加载系统 NVIDIA 驱动、NVRTC 和 builtins，检查 CUDA 可见设备和编译器支持的架构，选择第一块兼容设备。检测结果在进程内复用，更新驱动或补齐组件后应重启服务。此时不编译内核，真正的初始化在工作线程里进行。没有把 `nvcuda.dll` 打入包内，也不要求 `seedlab.exe` 启动时链接 CUDA。
2. `POST /api/scan?backend=auto|cpu|gpu` 和 `POST /api/resume?backend=auto|cpu|gpu` 使用原有表单。偏好不是游戏参数，不进入分享方案、预览或 CSV。浏览器在当前站点保存偏好；未发参数时新任务默认自动，续跑沿用上次请求。`GET /api/status` 的 `backendRequested` 是偏好，`backend` 是本段执行状态（`initializing`、`gpu`、`cpu`、`gpu-cpu`），`backendDetail` 给出设备名或原因。SQLite `scan_compute` 按任务存最近一段并核对版本号，旧记录不补造后端信息。
3. 复用第 36 章的三槽流水线与 `bridge.hpp`，每槽 CUDA 最多 192 张、Metal 最多 96 张。GPU 计算到大陆边界火山，CPU 继续内陆火山、河流、植被和奇观。沿用 `search` / `search_schemes` 按条件决定资源与开局的计算终点。没有新增地图随机抽数，也不拆分或改写同一图内的方案次序。每张图保留所有方案行并只计一次命中；单方案聚类保留原始排名键。网页与命令行不靠中间 CSV 传输。
4. 只按输入顺序发布整批。行数据、命中数和连续前缀经已有 SQLite 写入线程一起提交。暂停时停止预取并排空在途批次；若在即时编译时暂停，需等编译返回。可以暂停后换计算方式再点「继续筛选」。驱动、编译、分配或执行返回设备错误时，释放设备，CPU 从本段首种子加已发布张数的位置继续，给计数和断点补上偏移。规则和磁盘错误不按显卡问题重试。进程异常退出仍依靠最近一次已落盘的断点。

## 构建与验证

常规构建关闭 `SEEDLAB_CUDA_PROBE` 与 `SEEDLAB_METAL_PROBE`，不需要 CUDA 头文件或运行库。实验构建按[第 35 章](35-千湖CUDA可行性验证.md)准备 Windows MinGW 和 CUDA 12.8 的官方包，配置后执行：

```powershell
cmake --build build-cuda-poc --target seedlab cuda_probe --parallel 8
ctest --test-dir build-cuda-poc -R '^(cuda_|web_compute_cpu)' --output-on-failure
cmake --install build-cuda-poc --prefix build-cuda-poc/web-package
```

网页安装目录要保留 `nvrtc64_120_0.dll`、配套 `nvrtc-builtins64_128.dll` 以及 NVIDIA 许可。缺少组件仍可用 CPU。`web_compute_cpu` 隐藏 CUDA 设备验证回退；`cuda_web` 在兼容显卡上对照单方案、跨有符号边界的种子、多方案、排名、GPU 暂停后 CPU 续算、GPU 追加与重启后缺少运行库。另在独立测试副本中模拟提交首批之前和已发布 384 张后的设备异常；两次各 3,079 张，与各自纯 CPU 对照 CSV 一致。故障注入不进程序。

2026-12-28 本机 Ryzen 7 7735H、16 线程、RTX 4050 Laptop。网页接口按第 36 章开头的托米丽司配置，从 190000 起算 32,768 张，按**玩家出生点**一至十环计马。按自动首次、纯 CPU、自动再次的顺序各跑一次。进度接口报告的任务时间分别为 **5.58、8.94、5.13 秒**，含 GPU 初始化，不含下载时间。三次均命中 112 张，下载的 CSV 均与上轮 42,637 字节的参考文件逐字节相同。该数据用于验证接线，不代表其他设备的提速或实机准确率。
