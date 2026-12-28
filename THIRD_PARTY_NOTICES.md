# 第三方声明

## Civ6 Seed Scout

- 项目：[Civ6 Seed Scout](https://github.com/bingyang1132/civ6-seed-scout)，作者：bingyang1132。
- 对照版本：[d8bc924](https://github.com/bingyang1132/civ6-seed-scout/tree/d8bc924e04a6c5f4be72ccdc047091c213fde687)。
- 借鉴范围：种子筛选功能设计、地图生成机制研究与验证方法。开发工具 `tools/scout_reference.py` 通过外部安装的 Seed Scout `Session` 运行地图脚本，供 `tools/native_validation.py` 对比 C++ 模拟结果。发布包不包含 Seed Scout 运行环境。

以下为 Civ6 Seed Scout 的版权声明及许可原文：

```text
MIT License

Copyright (c) 2026 bingyang1132

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## NVIDIA NVRTC（仅 Windows 加速包）

Windows 加速包随附 NVIDIA CUDA 12.8 的 `nvrtc64_120_0.dll` 与 `nvrtc-builtins64_128.dll`，仅供筛选器编译 CUDA 内核。这两个组件属于 NVIDIA，不适用本项目的 MIT 许可，使用和再分发须遵守包内 `NVIDIA-NVRTC-License.txt`。不含显卡驱动。

## SQLite

本项目使用 SQLite 3.55.0 保存本地任务和筛选结果。SQLite 以公共领域形式发布，详见 [SQLite 官方声明](https://www.sqlite.org/copyright.html)。

## 《文明 VI》

《文明 VI》及相关商标、游戏程序、脚本和美术资源的权利归各自权利人所有，不在本项目的 MIT 授权范围内。
