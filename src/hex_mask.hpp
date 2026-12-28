#pragma once
#include "internal.hpp"
#include <bitset>

namespace seedlab {
// 六档标准尺寸最宽 106 格。每行使用至多两个 64 位字，不依赖编译器的 128 位整数扩展。
class HexMask {
    using Row = std::bitset<128>;
    const Grid &grid;
    std::vector<Row> rows;

  public:
    explicit HexMask(const Grid &g) : grid(g), rows(g.h + 2) {
        if (g.w > int(Row{}.size())) throw std::logic_error("地图超出行位集宽度");
    }
    void set(int i) { rows[1 + i / grid.w].set(i % grid.w); }
    bool test(int i) const { return rows[1 + i / grid.w][i % grid.w]; }
    // 无障碍、无同距归属要求的多源覆盖。只保留是否在给定半径内，不保留距离。
    void expand(int radius) {
        const int last = grid.w - 1;
        const Row keep = ~Row{} >> (Row{}.size() - grid.w);
        for (int d = 0; d < radius; ++d) {
            Row above;
            for (int y = 0; y < grid.h; ++y) {
                const Row mid = rows[y + 1], slant = above | rows[y + 2];
                // 偶行的斜邻在 x−1、x，奇行在 x、x+1；从来源推到目标时移位相反。
                const Row east = (y & 1) ? mid : mid | slant;
                const Row west = (y & 1) ? mid | slant : mid;
                Row next = (mid | slant | (east << 1) | (west >> 1)) & keep;
                if (grid.wrap) {
                    next[0] = next[0] | east[last];
                    next[last] = next[last] | west[0];
                }
                rows[y + 1] = next;
                above = mid; // 下一行仍须读本轮开始时的上一行。
            }
        }
    }
};
} // 命名空间 seedlab
