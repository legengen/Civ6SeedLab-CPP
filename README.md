# 千湖种子筛选器 · C++ 版

给定地图种子和环境参数，离线生成千湖地图，按自然奇观、山脚丘陵和植被、附近资源筛选。指定领袖和游戏种子后，可预测玩家、AI 和城邦位置，并按出生距离筛选。运行 Windows 版只需 `seedlab.exe`。在 PowerShell 中运行，无须启动游戏、安装 Qt 或 Node.js。

**先读 [算法总览](docs/00-算法总览.md)**，各环节的公式、顺序和验证方法可从总览进入。只想筛图可直接看下面的例子。

## 使用示例

在 `G:\Civ6SeedLab-CPP` 下打开 PowerShell。已有发行文件时直接执行以下命令。源码构建后也可以将下方 `dist` 换成 `build`。

```powershell
# 查看奇观、资源编号与领袖键
.\dist\seedlab.exe list

# 老秦样本，出生 (21,43)，距翻倍山 2 格，最近城邦距山 7 格
.\dist\seedlab.exe inspect 392215087 --leader QIN --game 93300000 --ai 13 --minors 18 --resources 1 --wonder 15

# 批量找出生点距翻倍山不超过 4 格、山脚至少 7 林丘的开局，允许 AI 数上下浮动 2 个
.\dist\seedlab.exe scan --first 392215087 --count 10000 --leader 老秦 --game 93300000 --ai 11 --flex --minors 18 --resources 1 --wonder 15 --both 7 --max-distance 4 --csv 老秦出生点.csv

# 不指定奇观，查蒸汽英国出生点三环内至少 3 份天然马的种子
.\dist\seedlab.exe scan --first 0 --count 100 --leader VICTORIA_ALT --game 93300000 --natural --horses 3

# 查看一张图上的全部自然奇观及各自三环内的陆地资源
.\dist\seedlab.exe inspect 392215087 --goods

# 扫一万张，找翻倍山一环 8 丘，至少 7 格丘陵带树林或雨林
.\dist\seedlab.exe scan --first 392215087 --count 10000 --threads 16 --wonder 15 --hills 8 --both 7 --csv 翻倍山.csv

# 读自选清单，筛黄金国三环内至少 1 马、1 奢侈
@('3','12','-1','392215087') | Set-Content -Encoding utf8 种子.txt
.\dist\seedlab.exe scan --seeds 种子.txt --wonder 45 --radius 3 --horses 1 --lux 1 --csv 黄金国.csv

# 艾雅法拉与乞力马扎罗最近的两格相距最多 12 格，火山周围五环至少有两份香料
.\dist\seedlab.exe scan --first -5000 --count 10000 --wonder 19 --second 12 --max-gap 12 --radius 5 --resource 27 --min 2

# 启动本机网页和进度查询接口
.\dist\seedlab.exe serve
```

也可双击 `dist/启动网页筛选器.cmd` 启动服务并打开浏览器。

`--csv` 只创建新文件。再次运行请换文件名。省略它时将 CSV 输出到标准输出，进度和汇总走标准错误。`--help` 列出全部参数。命中为零时仍有表头。按 Ctrl+C 后结束已领取的小批次，输出完整的已扫描前缀。

| 参数 | 可选值 | 默认 |
|---|---|---|
| `--size` | 3 标准，4 大型，5 巨大 | 5 |
| `--temperature` | 1 炎热，2 标准，3 寒冷 | 3 |
| `--age` | 1 新，2 标准，3 古老 | 1 |
| `--rainfall` | 1 干旱，2 标准，3 潮湿 | 3 |
| `--sea` | 1 低，2 标准，3 高 | 2 |
| `--resources` | 1 稀少，2 标准，3 丰富 | 3 |
| `--start` | 1 平衡，2 标准，3 传奇 | 3 |
| `--ley` | 0 不生成地脉，1 生成地脉 | 1 |
| `--leader` | 领袖键或中文名，如 `QIN`、`彼得`、`VICTORIA_ALT` | 省略时跳过出生点 |
| `--game` | 有符号 32 位游戏种子 | 93300000 |
| `--ai` | 随机对手 1 至 19 个，不含玩家 | 标准 7、大型 9、巨大 11 |
| `--minors` | 城邦 0 至 24 个 | 标准 12、大型 15、巨大 18 |

`--resources` 设置资源档位。`--goods`、资源筛选条件或 `--leader` 会触发资源生成。默认资源丰富，复核稀少配置时请显式传 `--resources 1`。`--start` 会影响资源生成、出生资格与开局补偿。

指定 `--leader` 后，`scan` 默认统计玩家出生点第 1 至 3 环的开局资源。星号标出补放项。传 `--natural` 只计开局保留的天然资源，传 `--around wonder` 改为以主奇观为中心。不指定领袖时，沿用主奇观周围天然资源的统计方式。默认不计水上资源和地脉。

`--max-distance` 和 `--second-distance` 分别限制出生点到两个奇观的距离。`--max-gap` 限制两座奇观间距。`--min-city-gap` 限制主奇观到最近城邦的最小距离。`--flex` 按原值、减一、加一、减二、加二试随机 AI 数，输出命中组合的实际人数。各条件详见 [批量筛选](docs/09-批量筛选与并行.md)。

当前支持标准至巨大千湖和默认奇观池。出生点与开局补偿按便携版 JS 预测，保留其同分和回退规则。城邦仅输出位置。程序不生成存档或游戏模组。

## 本机网页与进度接口

网页已嵌入 `seedlab.exe`。运行 `seedlab.exe serve` 后用浏览器打开命令行显示的本机地址。服务只监听 `127.0.0.1`，扫描继续使用同一 CLI、多线程和原有筛选规则。网页可查看实时扫描量、速度、命中数及最新候选，完整 CSV 写入启动目录下的 `seedlab-results` 文件夹，也可在网页下载。关闭服务窗口即可结束服务。

先选择文明，再从该文明的领袖中选择玩家。选择“不限文明”会跳过出生点与城邦计算。自然奇观和资源按引擎中文名称选择，资源按加成、奢侈和战略分类。默认只统计陆地资源，选择纯水上资源会自动勾选水上统计。

结果行的“预览”打开交互式六边形地图。可定位出生点或任意已生成的自然奇观，拖动平移、滚轮缩放、点击地块查看详情。全图模式点击地块会放大到该位置。预览使用该行的实际配置独立重建，出生点和补偿资源是引擎预测值。点击地图种子或游戏种子可复制。

`GET /api/catalog` 返回领袖、文明、奇观和资源名录。`POST /api/preview` 根据单张地图的表单参数返回预览图层。其余同源 HTTP 接口为：`POST /api/scan` 接收与 CLI 参数同名的 URL 编码表单；`GET /api/status` 查询总进度；`GET /api/results?offset=0&limit=200` 增量读取命中行；`GET /api/download` 下载完整 CSV。服务端最多缓存 3,000 条最新命中行，网页显示最近 250 条，完整文件不受此限制。

## 从源码构建

需要支持 C++20 的工具链与 CMake 3.20 或更高版本。此处使用 MinGW，Release 下静态链接其运行库。Node.js 只供可选命令行测试、跨引擎对照和基准脚本使用。

```powershell
cmake -S . -B build -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 6
ctest --test-dir build --output-on-failure
New-Item -ItemType Directory -Force dist | Out-Null
Copy-Item -LiteralPath build/seedlab.exe -Destination dist/seedlab.exe
Copy-Item -LiteralPath tools/启动网页筛选器.cmd -Destination dist/启动网页筛选器.cmd
```

开发时从 [公共接口](include/seedlab.hpp) 和 [生成入口](src/engine.cpp) 开始。核心库 `lakes` 不依赖命令行，后续可接入 Qt。测试方法及原始测量见 [一致性与性能](docs/10-一致性与性能.md)。
