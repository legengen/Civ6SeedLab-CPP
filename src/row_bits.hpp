#pragma once
#include "internal.hpp"
#include <bitset>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON)
#include <arm_neon.h>
#endif

namespace seedlab {
// 六档地图一行至多 106 格。位 x 表示列 x，两端哨兵行保持为零。
#ifdef __SIZEOF_INT128__
using RowBits = __uint128_t;
inline std::uint64_t low64(RowBits x) { return std::uint64_t(x); }
#else
using RowBits = std::bitset<128>;
inline std::uint64_t low64(RowBits x) { return (x & RowBits(UINT64_MAX)).to_ullong(); }
#endif
inline bool present(RowBits x) { return x != RowBits{}; }
inline bool contains_bit(RowBits x, int k) { return (low64(x >> k) & 1) != 0; }
template <class F> inline void each_bit(RowBits x, int offset, const F &fn) {
    for (int k : {0, 64})
        for (auto s = low64(x >> k); s; s &= s - 1) fn(offset + k + std::countr_zero(s));
}
// 行尾最后一组允许和前一组重叠，不跨行读取，也不需要为图层补齐对齐字节。
inline RowBits row_equal(const Byte *p, int width, int value) {
#if defined(__SSE2__)
    RowBits bits{};
    const auto needle = _mm_set1_epi8(char(value));
    auto chunk = [&](int x) {
        const auto v = _mm_loadu_si128(reinterpret_cast<const __m128i *>(p + x));
        return std::uint64_t(_mm_movemask_epi8(_mm_cmpeq_epi8(v, needle)));
    };
    if (width > 112) bits |= RowBits(chunk(96)) << 96;
    if (width > 96) bits |= RowBits(chunk(80)) << 80;
    if (width > 80) bits |= RowBits(chunk(64)) << 64;
    if (width > 64) bits |= RowBits(chunk(48)) << 48;
    if (width > 48) bits |= RowBits(chunk(32)) << 32;
    if (width > 32) bits |= RowBits(chunk(16)) << 16;
    return bits | RowBits(chunk(0)) | (RowBits(chunk(width - 16)) << (width - 16));
#elif defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON)
    // NEON 没有逐字节 movemask。给相等的字节赋列权重，三层相邻加法把每 8 列收成一字节。
    // 长行只做两次向量到标量的传送。两段有重叠时同一列对应的位相同，取或即可。
    const uint8x16_t weights{1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128};
    const auto needle = vdupq_n_u8(Byte(value));
    auto load = [&](int x) { return vandq_u8(vceqq_u8(vld1q_u8(p + x), needle), weights); };
    auto pair = [&](int x) { return vpaddq_u8(load(x), load(x + 16)); };
    auto pack64 = [&](int x) {
        const auto v = vpaddq_u8(pair(x), pair(x + 32));
        return vget_lane_u64(vreinterpret_u64_u8(vpadd_u8(vget_low_u8(v), vget_high_u8(v))), 0);
    };
    if (width >= 64) return RowBits(pack64(0)) | (RowBits(pack64(width - 64)) << (width - 64));
    if (width >= 32) {
        const auto v = vpaddq_u8(pair(0), pair(width - 32));
        const auto words = vreinterpretq_u32_u8(vpaddq_u8(v, v));
        return RowBits(vgetq_lane_u32(words, 0)) | (RowBits(vgetq_lane_u32(words, 1)) << (width - 32));
    }
    const auto a = vpaddq_u8(load(0), load(width - 16));
    const auto b = vpaddq_u8(a, a);
    const auto words = vreinterpretq_u16_u8(vpaddq_u8(b, b));
    return RowBits(vgetq_lane_u16(words, 0)) | (RowBits(vgetq_lane_u16(words, 1)) << (width - 16));
#else
    RowBits bits{};
    for (int x = 0; x < width; ++x) bits |= RowBits(p[x] == value) << x;
    return bits;
#endif
}
struct RowGrid {
    static constexpr int height = 66;
    using Plane = std::array<RowBits, height + 2>;
    const int w, h;
    const RowBits full, seam;
    static RowBits row_mask(int w, int h) {
        if (w < 16 || w > 128 || h < 1 || h > height) throw std::logic_error("行掩码尺寸超出范围");
        return ~RowBits{} >> (128 - w);
    }
    explicit RowGrid(const Grid &g) : w(g.w), h(g.h), full(row_mask(w, h)), seam(g.wrap) {}
    // 返回目标格指定方向的来源位。先裁剪到有效宽度，避免把开放边界当成邻居。
    RowBits east(RowBits v) const { return (v >> 1) | ((v & seam) << (w - 1)); }
    RowBits west(RowBits v) const { return ((v << 1) & full) | ((v >> (w - 1)) & seam); }
    RowBits neighbors(RowBits above, RowBits mid, RowBits below, int y) const {
        const RowBits slant = above | below;
        return slant | east(y & 1 ? mid | slant : mid) | west(y & 1 ? mid : mid | slant);
    }
    void expand(Plane &p, int radius) const {
        for (int k = 0; k < radius; ++k) {
            RowBits above{};
            for (int y = 0; y < h; ++y) {
                const RowBits mid = p[y + 1];
                p[y + 1] |= neighbors(above, mid, p[y + 2], y);
                above = mid;
            }
        }
    }
};
// 同类行段在相邻行的投影相交时连接。调用者分别管理造陆的紧凑段号和河流的实际格号。
template <class Start, class Join>
inline void connect_runs(const RowGrid &grid, const Layer &layer, int value, Start start, Join join) {
    struct Run { int left, right, id; };
    Run rows[2][64];
    int previous = 0;
    for (int y = 0; y < grid.h; ++y) {
        auto *prev = rows[1 - (y & 1)], *cur = rows[y & 1];
        int used = 0, k = 0;
        auto bits = row_equal(&layer[y * grid.w], grid.w, value);
        // 区间为闭区间。跨越 63/64 的一段也只有一个标号。
        auto low_index = [](RowBits b) {
            return low64(b) ? std::countr_zero(low64(b)) : 64 + std::countr_zero(low64(b >> 64));
        };
        auto heads = bits & ~(bits << 1), tails = bits & ~(bits >> 1);
        while (present(heads)) {
            const int l = low_index(heads), r = low_index(tails), id = start(y, l, r);
            heads ^= RowBits(1) << l;
            tails ^= RowBits(1) << r;
            cur[used++] = {l, r, id};
            while (k < previous && prev[k].right < l + (y & 1) - 1) ++k;
            for (int j = k; j < previous && prev[j].left <= r + (y & 1); ++j) join(id, prev[j].id);
        }
        if (used && present(grid.seam)) {
            const bool left = cur[0].left == 0, right = cur[used - 1].right == grid.w - 1;
            if (left && right) join(cur[0].id, cur[used - 1].id);
            if (previous && (y & 1) && right && prev[0].left == 0) join(cur[used - 1].id, prev[0].id);
            if (previous && !(y & 1) && left && prev[previous - 1].right == grid.w - 1)
                join(cur[0].id, prev[previous - 1].id);
        }
        previous = used;
    }
}
// 造陆只关心最大六邻连通块，无需逐格展开 BFS。
inline int largest_component(const RowGrid &grid, const Layer &land) {
    // 单行最多 64 段。根存负面积，非根存父编号。
    int parents[64 * RowGrid::height];
    int count = 0, largest = 0;
    auto root = [&](int a) {
        while (parents[a] >= 0) a = parents[a];
        return a;
    };
    auto join = [&](int a, int b) {
        a = root(a);
        b = root(b);
        if (a == b) return;
        if (parents[a] > parents[b]) std::swap(a, b);
        parents[a] += parents[b];
        parents[b] = a;
        largest = std::max(largest, -parents[a]);
    };
    auto start = [&](int, int l, int r) {
        parents[count] = l - r - 1;
        largest = std::max(largest, -parents[count]);
        return count++;
    };
    connect_runs(grid, land, 1, start, join);
    return largest;
}
} // 命名空间 seedlab
