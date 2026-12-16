# 千湖种子筛选器 · C++ 版

给定地图种子和环境参数，离线生成千湖地图，按自然奇观、山脚丘陵和植被、附近天然资源筛选。运行 Windows 版只需 `seedlab.exe`。在 PowerShell 中运行，无须启动游戏、安装 Qt 或 Node.js。

**先读 [算法总览](docs/00-算法总览.md)**，各环节的公式、顺序和验证方法可从总览进入。只想筛图可直接看下面的例子。

## 使用示例

在 `G:\Civ6SeedLab-CPP` 下打开 PowerShell。已有发行文件时直接执行以下命令。源码构建后也可以将下方 `dist` 换成 `build`。

```powershell
# 查看奇观和资源编号
.\dist\seedlab.exe list

# 查看一张图上的全部自然奇观及各自三环内的陆地资源
.\dist\seedlab.exe inspect 392215087 --goods

# 扫一万张，找翻倍山一环 8 丘，至少 7 格丘陵带树林或雨林
.\dist\seedlab.exe scan --first 392215087 --count 10000 --threads 16 --wonder 15 --hills 8 --both 7 --csv 翻倍山.csv

# 读自选清单，筛黄金国三环内至少 1 马、1 奢侈
@('3','12','-1','392215087') | Set-Content -Encoding utf8 种子.txt
.\dist\seedlab.exe scan --seeds 种子.txt --wonder 45 --radius 3 --horses 1 --lux 1 --csv 黄金国.csv

# 艾雅法拉与乞力马扎罗最近的两格相距最多 12 格，火山周围五环至少有两份香料
.\dist\seedlab.exe scan --first -5000 --count 10000 --wonder 19 --second 12 --max-gap 12 --radius 5 --resource 27 --min 2
```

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

`--resources` 设置资源档位。`--goods` 或资源筛选条件触发资源生成。`--start` 仅决定天然资源阶段的权重洗牌长度。默认资源档位为丰富，要复核稀少配置请显式传 `--resources 1`。

当前支持标准至巨大千湖，采用默认奇观池。只读地图种子，不生成游戏种子、文明和城邦出生点、开局补偿资源、存档或游戏模组。计数以奇观占格为中心。离线结果用于寻找候选，具体开局仍需同设置的实机存档核对。

## 从源码构建

需要支持 C++20 的工具链与 CMake 3.20 或更高版本。此处使用 MinGW，Release 下静态链接其运行库。Node.js 只供可选命令行测试、跨引擎对照和基准脚本使用。

```powershell
cmake -S . -B build -G 'MinGW Makefiles' -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 6
ctest --test-dir build --output-on-failure
New-Item -ItemType Directory -Force dist | Out-Null
Copy-Item -LiteralPath build/seedlab.exe -Destination dist/seedlab.exe
```

开发时从 [公共接口](include/seedlab.hpp) 和 [生成入口](src/engine.cpp) 开始。核心库 `lakes` 不依赖命令行，后续可接入 Qt。测试方法及原始测量见 [一致性与性能](docs/10-一致性与性能.md)。
