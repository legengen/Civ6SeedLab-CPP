#pragma once
#include "internal.hpp"
#include <cassert>
#include <functional>

namespace seedlab {
// 对只读的六邻做可交换、可结合的整数归约（求和或按位或）。不包含中心格。
// 由调用方指定 src[off]：一般取零，河道评分则是 40。输入输出不得共用缓冲区。
template <class T, class Op, class U>
void reduce_neighbors(const Grid &g, const std::vector<U> &src, std::vector<T> &dst, Op op) {
    assert(int(src.size()) > g.off && int(dst.size()) >= g.n);
    assert(static_cast<const void *>(src.data()) != dst.data());
    const auto edge = [&](int i) {
        int value = 0;
        for (int j : g.links[i]) value = op(value, src[j]);
        dst[i] = T(value);
    };
    const int w = g.w;
    for (int x = 0; x < w; ++x) {
        edge(x);
        edge(g.n - w + x);
    }
    for (int y = 1; y < g.h - 1; ++y) {
        const int row = y * w, offset = y & 1;
        // 四边走真实拓扑，区分横向环绕和开放边界；行内六个输入连续，可自动向量化。
        edge(row);
        edge(row + w - 1);
        const U *mid = src.data() + row, *up = mid - w + offset, *down = mid + w + offset;
        for (int x = 1; x < w - 1; ++x) {
            const int sides = op(mid[x - 1], mid[x + 1]);
            const int diagonals = op(op(up[x - 1], up[x]), op(down[x - 1], down[x]));
            dst[row + x] = T(op(sides, diagonals));
        }
    }
}
} // 命名空间 seedlab
