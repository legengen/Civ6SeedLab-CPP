#pragma once

namespace seedlab::discovery::stats {
// 采集、归约、历史投影和独立前沿查询共用同一个矩阵行宽上限（不含行元数据）。
inline constexpr int MaxColumns = 32;
} // 命名空间 seedlab::discovery::stats
