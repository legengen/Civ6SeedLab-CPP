#pragma once
#include "internal.hpp"
#include <cassert>

namespace seedlab {
// 标记同类六邻连通块。仅用于需要首格和面积、而不依赖 BFS 访问次序的场合。
// 每个标号指向不大于自身的格号，按格号递增再扫一遍即可展平到块内最小格。
inline void label_areas(const Grid &g, const Layer &kind, Ints &area, Ints &sizes) {
    assert(int(kind.size()) >= g.n && int(area.size()) >= g.n && int(sizes.size()) >= g.n);
    auto merge = [&](int i, int j) {
        while (area[i] != i) i = area[i];
        while (area[j] != j) j = area[j];
        area[std::max(i, j)] = std::min(i, j);
    };
    for (int row = 0; row < g.n; row += g.w) {
        const int end = row + g.w;
        for (int i = row; i < end; ++i) {
            const int lo = g.links[i][2], hi = g.links[i][1];
            // 三个已扫描邻居按西、左上、右上相连。左上同类时，其余同类邻居已与它连通。
            if (lo != g.off && kind[i] == kind[lo]) {
                area[i] = area[lo];
                continue;
            }
            const bool west = i != row && kind[i] == kind[i - 1];
            if (hi != g.off && kind[i] == kind[hi]) {
                area[i] = area[hi];
                if (west && area[i - 1] != area[i]) merge(area[i - 1], area[i]);
            } else {
                area[i] = west ? area[i - 1] : i;
            }
        }
        // 只有水平接缝需延后，跨行的两条斜边直接读取真实拓扑。
        if (g.wrap && kind[row] == kind[end - 1]) merge(row, end - 1);
    }
    std::fill_n(sizes.begin(), g.n, 0);
    for (int i = 0; i < g.n; ++i) {
        area[i] = area[area[i]];
        ++sizes[area[i]];
    }
}
} // 命名空间 seedlab
