# 文明 VI · 种子筛选器

在 Windows 或 Apple 芯片 Mac 本机批量找图、预测开局、反查出生点，无需启动游戏。支持 [17 种地图](docs/17B-通用随机地图.md)，每种都有决斗到巨大六档尺寸。

**[下载 Windows x64 便携版](https://github.com/legengen/Civ6SeedLab-CPP/releases/latest/download/Civ6SeedLab-Windows-x64.zip)** · **[下载 Apple 芯片 Mac 版](https://github.com/legengen/Civ6SeedLab-CPP/releases/latest/download/Civ6SeedLab-macOS-arm64.zip)** · [命令行与构建](docs/命令行与构建.md)

## 快速上手

1. 解压全部文件，Windows 双击 `启动网页筛选器.cmd`，Mac 双击 `启动网页筛选器.command`。浏览器会自动打开，使用期间请保留命令行窗口。
2. 在「普通筛选 → 手动筛选」点左下角的「筛选设置」或按 `Ctrl + ,`。在「地图设置」选择地图和扫描范围。默认「同时筛出生点」，只看天然图可选「只筛地图」。
3. 在「筛选条件」逐行添加要求。例如「自然奇观 → 百内国家公园 → 一环 → 林丘 ≥ 7 格」。要同时找附近的开局，再加一行「玩家出生点 → 三环内 → 马 ≥ 2 份」。同一组内的条件必须全部满足。
4. 点「开始筛选」。在结果行点「预览」查看地形、资源、奇观和已预测的出生位置。可以复制游戏设置，也可单张或批量转入「查出生点」。

## v0.5.0 新增 GPU 加速

在「手动筛选 → 筛选设置 → 地图设置 → 计算方式」选择**自动、CPU 或 GPU 加速**。自动模式根据设备和扫描量决定，进度区显示实际后端。Windows 支持兼容的 NVIDIA 显卡，Apple 芯片 Mac 使用 Metal。没有合适的显卡也能用 CPU，不必安装 CUDA 工具包。

17 种地图、6 档尺寸的连续手动筛选均支持加速，包括同时筛出生点和多方案。首次使用 GPU 可能需要编译，种子清单、规则筛选和反查仍使用 CPU。Mac 版面向 macOS 14 及以上，未经 Apple 公证，请核对下载来源。详见[使用说明](docs/37-网页可选GPU加速.md)和[两台实测机器的性能对比](docs/40-统一性能基准.md)。

## 其他功能

- **[多方案筛选](docs/33-共享地图多方案筛选.md)**：点「方案 → 新建方案」，同一批地图最多同时跑 16 个方案。各方案独立设置领袖和条件，结果可分开查看、导出。方案库可保存、复用或分享 JSON。
- **[孤品与垄断](docs/18-孤品与垄断.md)**：直接添加「孤品种数」「可垄断种数」条件。点行末「···」限定奢侈品、改良上限等。也可[按大陆看孤品和出生点分布](docs/26-大陆孤品与扩张区域.md)。
- **[规则筛选](docs/16-完整规则方案.md)**：试用内置示例，或复制需求和规则说明给 Agent，粘贴生成的中文方案。可先全图搜丘陵和资源、保留多个位置，再按坐标查出生点。见 [Agent 提示词](docs/42-规则筛选Agent提示词.md)和[逐格语法](docs/20-逐格规则与六项产出.md)。
- **[批量反查](docs/19-批量反查与自动配置.md)**：固定地图种子，尝试不同领袖、游戏种子和人数。可以在预览中[调整奇观池和城邦](docs/27-城邦与奇观池变体研究.md)，比较不同开局。
- **[本地任务](docs/21-本地任务与断点续跑.md)**：支持暂停、继续和追加扫描。「清空列表」不删除历史结果。升级时请先退出服务并备份整个 `seedlab-results` 文件夹。启动脚本默认保存在程序旁（Windows）或 `~/Library/Application Support/Civ6SeedLab/` 下（Mac）。

出生点、城邦和开局补放均为模拟结果，可能与游戏不同。复现时请核对双种子、地图参数、领袖和人数设置。

正式版只提供玩家工具。自定义统计、稀有度分析、帕累托前沿和 Mac 分布式计算保留在 [develop 开发研究版](https://github.com/legengen/Civ6SeedLab-CPP/tree/develop)，不包含在正式下载包中。

[算法说明](docs/00-算法总览.md) · [CUDA / Metal 多地图流水线](docs/39-多地图GPU流水线.md) · [统一性能基准](docs/40-统一性能基准.md) · [开发版统计方案](https://github.com/legengen/Civ6SeedLab-CPP/blob/develop/docs/28-自定义统计与在线更新.md)

## 开源协议与致谢

Civ6SeedLab-CPP 的原创代码采用 [MIT 许可证](LICENSE) 发布。

感谢 bingyang1132 开源的 [Civ6 Seed Scout](https://github.com/bingyang1132/civ6-seed-scout)（MIT）。本项目借鉴了它的种子筛选功能设计和地图生成机制研究，并在开发时使用它的脚本运行环境与 C++ 模拟结果做差分对照。日常筛选无需安装 Seed Scout。

感谢 ZhaoboDing 的 [CivSeedCPP](https://github.com/ZhaoboDing/CivSeedCPP)。它启发了本项目的 GPU 批量筛图思路：一次处理多个种子，同时在单张地图的生成阶段内并行计算。我们基于自己的 CPU 地图生成器独立实现了 CUDA 和 Metal 后端。详见[灵感来源与实现边界](docs/35-千湖CUDA可行性验证.md#灵感来源与实现边界)。

详见[第三方声明](THIRD_PARTY_NOTICES.md)和[原生参考对照说明](docs/原生参考对照.md)。本项目是非官方工具，与《文明 VI》的开发商和发行商无隶属关系。
