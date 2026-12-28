#pragma once
#include "internal.hpp"
#include <cassert>

namespace seedlab {
// 无障碍多源扩张，距离优先、同距取来源优先级最小者。不能用于沿陆块绕开障碍的分区搜索。
// 低位须能容纳格号，所有合法路径的距离与来源编码均小于 no_source。
inline constexpr int source_step = 1 << 15, no_source = 1 << 29;
inline void nearest_sources(const Grid &g, Ints &cost) {
    assert(g.n <= source_step && g.w + g.h < no_source / source_step && int(cost.size()) >= g.n);
    // 最短路可先连续跨行，再补水平距离。上下两遍，分别考虑来自两个方向的源。
    auto cross = [&](int y, int dy) {
        int *row = cost.data() + y * g.w;
        const int *previous = row + dy * g.w;
        const int odd = y & 1, last = g.w - 1;
        const int edge = odd ? last : 0;
        const int other = g.wrap ? last - edge : edge;
        row[edge] = std::min(row[edge], std::min(previous[edge], previous[other]) + source_step);
        for (int x = 1 - odd; x < g.w - odd; ++x) {
            const int from = std::min(previous[x + odd - 1], previous[x + odd]);
            row[x] = std::min(row[x], from + source_step);
        }
    };
    for (int y = 1; y < g.h; ++y) cross(y, -1);
    for (int y = g.h - 2; y >= 0; --y) cross(y, 1);
    for (int y = 0; y < g.h; ++y) {
        int *row = cost.data() + y * g.w;
        const int last = g.w - 1;
        for (int x = 1; x <= last; ++x) row[x] = std::min(row[x], row[x - 1] + source_step);
        for (int x = last - 1; x >= 0; --x) row[x] = std::min(row[x], row[x + 1] + source_step);
        if (!g.wrap) continue;
        // 左右两端已经分别包含不跨接缝的最优值。跨缝后遇到更优或相同的值即可停止。
        int east = row[last] + source_step, west = row[0] + source_step;
        for (int x = 0; x <= last && east < row[x]; ++x, east += source_step) row[x] = east;
        for (int x = last; x >= 0 && west < row[x]; --x, west += source_step) row[x] = west;
    }
}
} // 命名空间 seedlab
