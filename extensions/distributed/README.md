# Mac 分布式统计（可选）

这是[统一筛选入口](../../docs/25-统一筛选与候选转交.md)的另一种启动方式，不是第二套网页或地图引擎。一个 Windows 调度器连接一台 Mac。Mac 执行「统计筛选」的地图生成，选「仅结果」时还会在上传前按方案汇总。普通筛选、规则筛选、查出生点、大陆分析、小地图重建和历史补算仍在 Windows 运行。Mac 离线时可以继续看已保存的结果，不会自动改用 Windows 扫图。

`SEEDLAB_DISTRIBUTED` 默认关闭。只用本机或下载 Windows 便携版，无需安装以下工具。开启扩展也不改变 `cmake --install` 的文件清单。

## 第一次使用

1. Windows 准备好 [C++ 构建环境](../../docs/命令行与构建.md)、Python 3.10+ 和系统 `ssh`。启动脚本使用 MinGW、CMake 和 `py -3`，Python 只需标准库。Mac 需要 `python3`（3.9+）、支持 C++20 的 `clang++` 和 `caffeinate`，开启「远程登录」并允许该用户登录和本机端口转发。
2. 在 Windows 终端用 `ssh 用户名@局域网地址` 手动验证登录。第一次连接要与 Mac 上显示的主机指纹核对，确认后再保存。扩展严格检查 `known_hosts`，不自动接受未知主机；支持 `10.*`、`172.16.*` 至 `172.31.*`、`192.168.*` 的局域网 IPv4 地址。
3. 将本目录的 `config.example.json` 复制为 `config.local.json`，修改 `host`、`user`。这个本机文件已被 Git 忽略。默认 `reconnect: false`，需要时由系统 SSH 交互认证。若默认密钥或 SSH 代理已能免交互登录，可设 `reconnect: true`，断开后每 15 秒自动重连。若同一台 Mac 更换了地址，可将 `alias` 设为已核验的 `known_hosts` 名称。不要写入口令、私钥或令牌，也不要将主机指纹错误当作普通断线。
4. 双击 [启动分布式统计.cmd](启动分布式统计.cmd)，或在仓库根目录执行以下命令。第一次连接或计算源码变化时，Mac 会编译统计探针。两端各用每种地图脚本生成一张固定测试图，再对照全城址自定义采集及整数榜单、概率和前沿的原生分块结果，摘要一致才允许加入统计；测试图不进任务库。

```powershell
cmake -S . -B build-distributed -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DSEEDLAB_DISTRIBUTED=ON -DBUILD_TESTING=OFF
cmake --build build-distributed --target seedlab_distributed --parallel 8
py -3 -B -X utf8 extensions/distributed/launch.py --build build-distributed --open
```

5. 打开主页面的「统计筛选」，等左栏显示「Mac 计算节点 · 已连接」。选择地图和张数，粘贴[统计方案](../../docs/28-自定义统计与在线更新.md)或选择示例，检查后点「新建统计任务」。新任务不再默认计算固定榜。关闭浏览器不影响运行；关闭启动窗口会断开计算节点。建议先点「暂停」，再用 `Ctrl+C` 退出。重启后选择上次记录，保持原设置并点「继续统计」。

- `存储 = 完整明细`：Mac 上传按需采集的压缩明细，Windows 按需汇总；列齐全的大批城址可以用本机 C++ 直接重排，无需 Mac 重跑。只改榜单时不重启采集；改原始列时旧令牌失效，从已确认断点重取任务。**历史补算使用 Windows 本机两个线程**，不更新 Mac 主进度。方案和补算明细保存在 `.sdb.metrics`，备份或迁移时必须一起保留。
- `存储 = 仅结果`：Mac 由同版本 C++ 探针在生成后直接按批计算 Top K、分布、概率、累计量、前沿或命中行，Windows 合并并在 `.sdb` 保存结果和断点。不上传未入选对象的全量明细。改方案需另建任务。可声明「命中若干张即停」，最后一张保留全部命中位置。单块上限为压缩前 32 MiB、压缩后 8 MiB，命中条件太宽可能超限。节省带宽并不保证提速，先小批试跑。
- 更新本版后需要重新连接工作端，部署统计运行库；后续仅改方案无需再编译。

## 端口、数据和旧记录

- 默认 `17247` 是统一主页面，`17248` 是内嵌统计页，`17249` 是专用接收端。仅使用回环地址和 SSH 反向转发，不要把接收端映射到公网。临时令牌只在内存和 SSH 管道内传递。没有密钥自动重连时，SSH 断开后页面仍可查询；重新启动入口、完成登录后再继续任务。
- 可用 `--host`、`--user`、`--alias`、`--reconnect` 或 `--no-reconnect` 覆盖本机配置，`--config` 也可指向仓库外的 JSON。`--defaults` 只用于新任务的默认地图参数，格式为 `/api/config` 的 `defaults` 对象。多配置构建的 `--build` 应指向三个可执行文件和 `seedlab-worker.json.gz` 所在目录。
- Windows 默认数据目录是仓库下的 `seedlab-results/distributed`。每个任务一个 `scan-*.sdb`，`analysis/` 只存可重建的索引和报告。普通筛选等另外使用 `normal/`，显式指定的 `SEEDLAB_DATA_DIR` 仍优先。`--reserve-gib` 默认 20，最小 2；空间不足暂停统计，不删除旧结果。
- **从旧部署切换**：先暂停任务、关闭旧服务并备份完整数据目录，切勿让两个版本同时写同一目录，尤其不要单独复制运行中的 `.sdb` 而遗漏 WAL。用 `--data` 指向原目录。可识别但签名不兼容的压缩记录只读，表单自动填入下一张地图种子，新建任务另存。不会将新结果写入旧统计分母。若小地图重建的随机数或奇观与原始摘要不符，会拒绝显示，请使用原版本查看。本机逐行 `.db` 仍由原本机入口使用。
- [文明开局与空间统计](../../docs/31-开局空间统计.md)使用同一份方案，计算包包含通行与分城求解器；连接自检还会比较开局随机终态、通行、布局与去重列。仅入选候选在 Windows 按需重建小地图，不传逐图路径层。
- Mac 只在 `~/Civ6SeedLab-CPP-Bridge/distributed-<源码摘要>/` 缓存对应版本的探针。临时源文件和任务输入在退出后回收，不存地图数据库。更新主工程后重新构建并重启即可，无需维护另一份 Mac 分支或复制网页。

例如，只看已有的统计结果，不发起 SSH 连接，网页自动选择空闲端口：

```powershell
py -3 -B -X utf8 extensions/distributed/launch.py --server-only --port auto --stats-port 0 --worker-port 0 --open
```

## 指标矩阵与自由重排

在同一个统计看板选择「编辑方案 → 改用指标矩阵」，再新建任务；不会更改当前扫描。工作端仍使用原生归约和同一条压缩传输链路，随快照多传筛选后的数值行和每图一份重建依据，不在 Mac 写任务库。Windows 执行独立的 `discovery_frontier`，查询不依赖 Mac 在线，也不把该查询器打入 Mac 探针。完整明细也支持按已有列查询。仅结果旧库只能做候选试算，不能事后还原全体。大批量全城址须注意空间和单块大小，详见[指标矩阵](../../docs/32-指标矩阵与自由帕累托.md)。

## 实现与验证

- `CMakeLists.txt` 和 `bundle.py` 从主工程 CMake 目标提取 C++ 编译单元，打包探针源码和所需头文件。包绑定本机探针和小地图工具的文件摘要。`connect.py` 经系统 OpenSSH 传输，`install.py` 在 Mac 编译并调用 `worker.py`；不存在另一份地图脚本表。新增探针依赖的头文件时同步维护 `worker_headers`。
- `worker.py` 顺序枚举有符号 32 位地图种子，跨上限从最小值继续。每段最多 16,384 张，默认每 512 张压缩上传，城址每 8 张上传，末块可不足一批。最多四块在途。`coordinator.py` 和 `blocks.py` 按存储模式提交压缩明细或调用 `discovery_results.py` 合并结果。数据和断点在同一 SQLite 事务内提交；只按已提交数量显示进度，重发末块不重复计数，重连后从 Windows 断点继续。持续统计最多遍历一轮种子空间。
- `insights.py` 仅用于历史固定榜的分析。新任务使用 `discovery_metrics.py`，按方案止于地形与奇观、天然资源或出生预测阶段。除文明开局外不代表玩家会在该位置出生。
- 自动测试用临时目录、真实 C++ 探针和回环连接模拟工作节点，不需要 SSH、Mac 或游戏。它验证安装包、断线、重传、换列、重启合并、精确停止、结果与本机逐项对照及历史索引，不能代替真实 Mac 登录和首次编译验证。

```powershell
cmake -S . -B build-distributed -DSEEDLAB_DISTRIBUTED=ON -DBUILD_TESTING=ON
cmake --build build-distributed --parallel 8
ctest --test-dir build-distributed --output-on-failure
```
