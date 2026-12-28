#pragma once
#include "row_bits.hpp"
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

// 后两轮河源只会在陆格判断该区河流密度。普通陆地和山脉分别连接，不展开水区。
// 段首格号同时用作并查集下标；只有在河边计数和候选检查时才查询单格归属。
struct RiverRuns {
    RowGrid::Plane heads;
    Ints &parent;
    explicit RiverRuns(Ints &storage) : parent(storage) {}
    int root(int id) const {
        while (parent[id] != id) id = parent[id];
        return id;
    }
    void build(const RowGrid &grid, const Layer &kind, Ints &sizes) {
        heads.fill({});
        auto start = [&](int y, int l, int r) {
            heads[y] |= RowBits(1) << l;
            const int id = y * grid.w + l;
            parent[id] = id;
            sizes[id] = r - l + 1;
            return id;
        };
        auto join = [&](int a, int b) {
            a = root(a);
            b = root(b);
            if (a == b) return;
            if (a > b) std::swap(a, b);
            parent[b] = a;
            sizes[a] += sizes[b];
        };
        for (int value : {1, 2}) connect_runs(grid, kind, value, start, join);
    }
    int zone(const Grid &g, int i) const {
        // 将本格移到最高位，左侧最近的置位就是本段首格，允许跨越 63/64 列。
        const auto [x, y] = g.coords[i];
        const RowBits left = heads[y] << (127 - x);
        assert(present(left));
        const auto high = low64(left >> 64);
        return root(i - (high ? std::countl_zero(high) : 64 + std::countl_zero(low64(left))));
    }
};

// 出生区以二值海陆快照为准。水格也可能有大陆编号，不能只标记陆地。
struct RegionRuns {
    // 各段为 [上一段末尾, end)。先用负值存根的面积，合并后按首次出现次序改写成稠密编号。
    struct Run { int end, label; };
    std::vector<Run> runs;
    int count = 0, mainland = -1;
    RegionRuns(const Grid &g, const Layer &land) {
        const RowGrid grid(g);
        assert(int(land.size()) >= g.n);
        runs.reserve(g.n);
        auto root = [&](int id) {
            while (runs[id].label >= 0) id = runs[id].label;
            return id;
        };
        auto join = [&](int a, int b) {
            a = root(a);
            b = root(b);
            if (a == b) return;
            // 后段指向先出现的段，最后按段号递增一次展平，面积并列时先遇者胜。
            if (a > b) std::swap(a, b);
            runs[a].label += runs[b].label;
            runs[b].label = a;
        };
        int prev = 0;
        for (int y = 0; y < g.h; ++y) {
            const int base = y * g.w, first = int(runs.size());
            int cursor = prev, begin = base;
            auto add = [&](int end) {
                const int id = int(runs.size());
                runs.push_back({end, begin - end});
                if (y) {
                    // 本行 [begin, end) 在上一行的六邻投影为 [l, r)，两侧接缝另补。
                    const int l = begin - g.w + (y & 1) - 1, r = end - g.w + (y & 1);
                    while (runs[cursor].end <= l) ++cursor;
                    // 上一行的海段与陆段交替，只连接投影重叠的同类段。
                    int k = cursor + (land[runs[cursor].end - 1] != land[begin]);
                    for (; k < first && (k == prev || runs[k - 1].end < r); k += 2) join(id, k);
                }
                begin = end;
            };
            const auto bits = row_equal(&land[base], g.w, 1);
            each_bit((bits ^ (bits >> 1)) & (grid.full >> 1), base + 1, add);
            add(base + g.w);
            if (g.wrap) {
                const int last = int(runs.size()) - 1, right = base + g.w - 1;
                if (land[base] == land[right]) join(first, last);
                if (y & 1) {
                    if (land[right] == land[base - g.w]) join(last, prev);
                } else if (y && land[base] == land[base - 1]) join(first, first - 1);
            }
            prev = first;
        }
        int largest = 0;
        for (auto &run : runs) {
            if (run.label >= 0) {
                run.label = runs[run.label].label;
            } else {
                if (land[run.end - 1] && -run.label > largest) {
                    largest = -run.label;
                    mainland = count;
                }
                run.label = count++;
            }
        }
    }
};
} // 命名空间 seedlab
