#pragma once
#include "internal.hpp"
#include <cassert>
#include <functional>
#if defined(__SSE2__)
#include <emmintrin.h>
#elif defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON)
#include <arm_neon.h>
#endif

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
#if defined(__SSE2__) || (defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON))
        // 浅水、淡水等布尔平面直接按字节做或运算，尾块回退至行内。只读输入允许重叠读。
        if constexpr (std::is_same_v<T, Byte> && std::is_same_v<U, Byte> && std::is_same_v<Op, std::bit_or<int>>) {
            if (w >= 18) {
                for (int x = 1;; x = std::min(x + 16, w - 17)) {
#if defined(__SSE2__)
                    auto load = [](const Byte *p) { return _mm_loadu_si128(reinterpret_cast<const __m128i *>(p)); };
                    const auto a = _mm_or_si128(load(up + x - 1), load(up + x));
                    const auto b = _mm_or_si128(load(down + x - 1), load(down + x));
                    const auto c = _mm_or_si128(load(mid + x - 1), load(mid + x + 1));
                    _mm_storeu_si128(reinterpret_cast<__m128i *>(&dst[row + x]), _mm_or_si128(_mm_or_si128(a, b), c));
#else
                    const auto a = vorrq_u8(vld1q_u8(up + x - 1), vld1q_u8(up + x));
                    const auto b = vorrq_u8(vld1q_u8(down + x - 1), vld1q_u8(down + x));
                    const auto c = vorrq_u8(vld1q_u8(mid + x - 1), vld1q_u8(mid + x + 1));
                    vst1q_u8(&dst[row + x], vorrq_u8(vorrq_u8(a, b), c));
#endif
                    if (x == w - 17) break;
                }
                continue;
            }
        }
#endif
        for (int x = 1; x < w - 1; ++x) {
            const int sides = op(mid[x - 1], mid[x + 1]);
            const int diagonals = op(op(up[x - 1], up[x]), op(down[x - 1], down[x]));
            dst[row + x] = T(op(sides, diagonals));
        }
    }
}
} // 命名空间 seedlab
