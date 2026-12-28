#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include "neighbor_reduce.hpp"
#if defined(__x86_64__) && defined(__GNUC__) && !defined(_MSC_VER) && !defined(SEEDLAB_DISABLE_AVX2)
#define SEEDLAB_RIDGE_AVX2 1
#include <immintrin.h>
#elif defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON)
#define SEEDLAB_RIDGE_NEON 1
#include <arm_neon.h>
#endif
namespace seedlab {
Field::Field(const Grid &g, int h, int grain) : Field(g.w, g.h, h, grain) {
}
Field::Field(int gw, int gh, int h, int grain)
    : height(h), width(2 * h), stride(h + 1), spacing(h >> grain), z((width + 1) * stride), xbase(gw),
      xfrac(gw), ybase(gh), yfrac(gh) {
    for (int i = 0; i < gw; ++i) {
        const int k = (width * 1000 / gw) * i;
        xbase[i] = k / 1000 * stride;
        xfrac[i] = k % 1000;
    }
    for (int i = 0; i < gh; ++i) {
        const int k = (h * 1000 / gh) * i;
        ybase[i] = k / 1000;
        yfrac[i] = k % 1000;
    }
}
void Field::recount() {
    hist.fill(0);
    for (int x = 0; x < width; ++x)
        for (int j = x * stride; j < x * stride + height; ++j) ++hist[z[j]];
}
void Field::fill(Random &r, Edge edge, int grain, bool histogram) {
    const int initial = grain ? height >> grain : spacing;
    std::fill(z.begin(), z.end(), 0);
    for (int step = initial, span = 256; step; step >>= 1, span >>= 1) {
        // 非环绕分形在最右列也抽数。极区模式在每轮细化前重置四边。
        if (edge == Edge::polar) {
            for (int x = 0; x <= width; ++x) z[x * stride] = z[x * stride + height] = 0;
            std::fill_n(z.begin(), stride, 0);
            std::fill_n(z.begin() + width * stride, stride, 0);
        }
        if (edge == Edge::wrap) std::copy_n(z.begin(), stride, z.begin() + width * stride);
        const int end = width + (edge != Edge::wrap);
        if (step == initial) {
            for (int x = 0; x < end; x += step)
                for (int y = 0; y <= height; y += step) z[x * stride + y] = Byte(r.next(256));
            continue;
        }
        auto perturb = [&](int mean) { return Byte(std::clamp(mean + r.next(span) - (span >> 1), 0, 255)); };
        // 偶列只补两个旧点之间的中点。奇列依序交替写水平中点、四角中心，
        // 复用相邻两列的和，最后单独补底边。抽取顺序仍为逐列、列内从上到下。
        for (int x = 0; x < end; x += step) {
            Byte *col = z.data() + x * stride;
            if (!(x & step)) {
                for (int y = step; y < height; y += 2 * step)
                    col[y] = perturb((col[y - step] + col[y + step]) >> 1);
            } else {
                const Byte *left = col - step * stride, *right = col + step * stride;
                int top = left[0] + right[0];
                for (int y = 0; y < height; y += 2 * step) {
                    const int bottom = left[y + 2 * step] + right[y + 2 * step];
                    col[y] = perturb(top >> 1);
                    col[y + step] = perturb((top + bottom) >> 2);
                    top = bottom;
                }
                col[height] = perturb(top >> 1);
            }
        }
    }
    if (histogram) recount();
}
int Field::quant(int pct) const {
    if (pct == 0) return 0;
    int left = (width * height * (std::clamp(pct, 0, 100) + 1) - 1) / 100;
    for (int i = 0; i < 254; ++i)
        if ((left -= hist[i]) < 0) return i;
    return 254;
}
void Field::sample(Layer &out, int columns) const {
    const int width_out = int(xbase.size());
    const int count = columns ? columns : width_out;
    // 低分辨率分形常连续数行引用同一对源行。横向插值只算一次，纵向合成后才取整。
    if (height < int(ybase.size()) && count <= 128) {
        int lines[2][128], done = -1;
        for (int y = 0; y < int(ybase.size()); ++y) {
            const int base = ybase[y], v = yfrac[y];
            while (done <= base) {
                auto *line = lines[++done & 1];
                for (int x = 0; x < count; ++x) {
                    const int i = xbase[x] + done, u = xfrac[x];
                    line[x] = (1000 - u) * z[i] + u * z[i + stride];
                }
            }
            auto *dst = &out[y * width_out];
            const auto *lo = lines[base & 1], *hi = lines[1 - (base & 1)];
            for (int x = 0; x < count; ++x) dst[x] = (lo[x] * (1000 - v) + hi[x] * v) / 1000000;
        }
        return;
    }
    for (int y = 0; y < int(ybase.size()); ++y) {
        const int v = yfrac[y];
        for (int x = 0; x < count; ++x) {
            const int i = xbase[x] + ybase[y], u = xfrac[x];
            out[y * width_out + x] = (((1000 - u) * z[i] + u * z[i + stride]) * (1000 - v) +
                                      ((1000 - u) * z[i + 1] + u * z[i + 1 + stride]) * v) / 1000000;
        }
    }
}
// 洲体只关心插值是否达到分位线。将阈值乘回分母，无须为每格取整再读回高度。
// 64×32 分形只在输出格网更高时复用相邻源行。最大乘积 255000000，32 位有符号足够。
namespace {
#if defined(SEEDLAB_RIDGE_AVX2) || defined(SEEDLAB_RIDGE_NEON)
#ifdef SEEDLAB_RIDGE_AVX2
__attribute__((target("avx2"), noinline))
#endif
int land_rows(const Field &f, Byte *land, int threshold, int margin) {
    const int w = int(f.xbase.size()), h = int(f.ybase.size());
    int lines[2][128], done = f.ybase[margin] - 1, total = 0;
    const auto *base = f.xbase.data(), *fraction = f.xfrac.data();
    const Byte *z = f.z.data();
    for (int y = margin; y < h - margin; ++y) {
        const int k = f.ybase[y], v = f.yfrac[y];
        while (done <= k) {
            auto *line = lines[++done & 1];
            for (int x = 0; x < w; ++x) {
                const int i = base[x] + done, u = fraction[x];
                line[x] = (1000 - u) * z[i] + u * z[i + f.stride];
            }
        }
        const auto *lo = lines[k & 1], *hi = lines[1 - (k & 1)];
        auto *dst = land + y * w;
        for (int x = 0; x < w; ++x) {
            int hit = (lo[x] * (1000 - v) + hi[x] * v >= threshold);
            dst[x] = Byte(hit);
            total += hit;
        }
    }
    return total;
}
#endif
} // 匿名命名空间
int Field::threshold(Layer &land, int cutoff, int margin) const {
    const int w = int(xbase.size()), h = int(ybase.size());
    std::fill_n(land.begin(), margin * w, 0);
    std::fill_n(land.begin() + (h - margin) * w, margin * w, 0);
#ifdef SEEDLAB_RIDGE_AVX2
    if (w <= 128 && height < h && __builtin_cpu_supports("avx2"))
        return land_rows(*this, land.data(), 1000000 * cutoff, margin);
#elif defined(SEEDLAB_RIDGE_NEON)
    if (w <= 128 && height < h) return land_rows(*this, land.data(), 1000000 * cutoff, margin);
#endif
    int total = 0;
    for (int y = margin; y < h - margin; ++y) {
        const int v = yfrac[y];
        for (int x = 0; x < w; ++x) {
            const int i = xbase[x] + ybase[y], u = xfrac[x];
            const int value = ((1000 - u) * z[i] + u * z[i + stride]) * (1000 - v) +
                              ((1000 - u) * z[i + 1] + u * z[i + 1 + stride]) * v;
            land[y * w + x] = value >= cutoff * 1000000;
            total += land[y * w + x];
        }
    }
    return total;
}
const std::array<std::int8_t, 321 * 129> Field::bearings = []() {
    std::array<std::int8_t, 321 * 129> result{};
    for (int x = -160; x <= 160; ++x)
        for (int y = -64; y <= 64; ++y) {
            const double v = y * .866025;
            // 参考公式中方向 3 和 5 共用同一个投影，保留这一行为。
            const std::array<double, 6> p{x * .5 + v,  double(x),  x * .5 - v,
                                          -x * .5 - v, double(-x), -x * .5 - v};
            result[(x + 160) * 129 + y + 64] =
                x || y ? int(std::max_element(p.begin(), p.end()) - p.begin()) : -1;
        }
    return result;
}();
namespace {
#if defined(SEEDLAB_RIDGE_AVX2) || defined(SEEDLAB_RIDGE_NEON)
// 洲体四块无噪声山脊。建中心后不再抽数，四路逐字节保留最小、次小距离。
template <class Centers>
#ifdef SEEDLAB_RIDGE_AVX2
__attribute__((target("avx2"), noinline))
#endif
void continental_ridge(Field &f, Centers seeds) {
    const auto &tb = ridge_distances();
    static const auto ratio = [] {
        std::array<Byte, 128 * 128> table{};
        for (int b = 1; b < 128; ++b)
            for (int a = 0; a <= b; ++a) table[b * 128 + a] = Byte(255 * a / b);
        return table;
    }();
    int bases[4];
    for (int i = 0; i < 4; ++i) {
        const auto &s = seeds[i];
        bases[i] = ((s.x + (s.y >> 1) + 127) * 2 + (s.y & 1)) * 128 + 64 - s.y;
    }
    f.hist.fill(0);
    for (int x = 0; x < 64; ++x) {
        alignas(32) Byte lo[32], hi[32];
#ifdef SEEDLAB_RIDGE_AVX2
        auto dist = [&](int i) __attribute__((target("avx2"))) {
            return _mm256_loadu_si256((const __m256i *)(tb.dist.data() + bases[i] - x * 256));
        };
        const auto a = dist(0), b = dist(1), c = dist(2), d = dist(3);
        const auto ab = _mm256_min_epu8(a, b), cd = _mm256_min_epu8(c, d);
        const auto high = _mm256_min_epu8(_mm256_max_epu8(a, b), _mm256_max_epu8(c, d));
        _mm256_store_si256((__m256i *)lo, _mm256_min_epu8(ab, cd));
        _mm256_store_si256((__m256i *)hi, _mm256_min_epu8(high, _mm256_max_epu8(ab, cd)));
#else
        for (int k = 0; k < 32; k += 16) {
            auto dist = [&](int i) { return vld1q_u8(tb.dist.data() + bases[i] - x * 256 + k); };
            const auto a = dist(0), b = dist(1), c = dist(2), d = dist(3);
            const auto ab = vminq_u8(a, b), cd = vminq_u8(c, d);
            const auto high = vminq_u8(vmaxq_u8(a, b), vmaxq_u8(c, d));
            vst1q_u8(lo + k, vminq_u8(ab, cd));
            vst1q_u8(hi + k, vminq_u8(high, vmaxq_u8(ab, cd)));
        }
#endif
        auto *out = f.z.data() + x * f.stride;
        for (int y = 0; y < 32; ++y) {
            out[y] = (ratio[hi[y] * 128 + lo[y]] + 2 * out[y]) / 3;
            ++f.hist[out[y]];
        }
    }
}
#endif
#ifdef SEEDLAB_RIDGE_AVX2
template <class Centers>
__attribute__((target("avx2"), noinline)) void fill_ridge32(Field &f, Random &rng, Centers seeds, int rw, int fw) {
    const auto &tb = ridge_distances();
    struct Plate {
        __m256i offset;
        int index;
    };
    std::array<Plate, 40> p;
    const int plates = int(seeds.size());
    for (int i = 0; i < plates; ++i) {
        const auto &s = seeds[i];
        p[i].index = ((s.x + (s.y >> 1) + 127) * 2 + (s.y & 1)) * 128 + 64 - s.y;
        // 偏置和方向修正之和最小为 -7，统一加 8 后可无符号比较，最终至少取 9。
        alignas(16) Byte adjustment[16]{};
        for (int j = 0; j < 7; ++j) adjustment[j] = Byte(8 + s.bias + s.adjustment[j]);
        p[i].offset = _mm256_broadcastsi128_si256(_mm_load_si128((const __m128i *)adjustment));
    }
    // 每路仍取原序列第 y*plates+k 个数；预先安排通道顺序抵消 pack 的上下半区排列。
    alignas(32) std::uint32_t inputs[4][8];
    auto init = rng;
    for (int i = 0; i < 32; ++i) {
        inputs[(i / 4) % 4][4 * (i / 16) + i % 4] = init.state;
        init.skip(plates);
    }
    __m256i v[4];
    for (int k = 0; k < 4; ++k) v[k] = _mm256_load_si256((const __m256i *)inputs[k]);
    // 每路已抽过一格。再跳过 31 格对齐下一组，用 0、1 求跳步的仿射系数。
    Random zero{0}, one{1};
    zero.skip(31 * plates);
    one.skip(31 * plates);
    const auto ja = _mm256_set1_epi32(one.state - zero.state), jb = _mm256_set1_epi32(zero.state);
    const auto a = _mm256_set1_epi32(Random::multiplier), b = _mm256_set1_epi32(Random::increment);
    const auto three = _mm256_set1_epi16(3), nine = _mm256_set1_epi8(9);
    for (int x = 0; x < f.width; ++x)
        for (int y = 0; y < f.height; y += 32) {
            __m256i lo = _mm256_set1_epi8(-1), hi = lo;
            for (int k = 0; k < plates; ++k) {
                for (auto &w : v) w = _mm256_add_epi32(_mm256_mullo_epi32(w, a), b);
                const auto t0 =
                    _mm256_packus_epi32(_mm256_srli_epi32(v[0], 16), _mm256_srli_epi32(v[1], 16));
                const auto t1 =
                    _mm256_packus_epi32(_mm256_srli_epi32(v[2], 16), _mm256_srli_epi32(v[3], 16));
                auto noise =
                    _mm256_packus_epi16(_mm256_mulhi_epu16(t0, three), _mm256_mulhi_epu16(t1, three));
                const int pos = p[k].index - x * 256 + y;
                auto dir = _mm256_loadu_si256((const __m256i *)(tb.dirs.data() + pos));
                auto dist = _mm256_loadu_si256((const __m256i *)(tb.dist.data() + pos));
                auto d =
                    _mm256_add_epi8(_mm256_add_epi8(dist, noise), _mm256_shuffle_epi8(p[k].offset, dir));
                hi = _mm256_min_epu8(hi, _mm256_max_epu8(lo, d));
                lo = _mm256_min_epu8(lo, d);
            }
            for (auto &w : v) w = _mm256_add_epi32(_mm256_mullo_epi32(w, ja), jb);
            alignas(32) Byte first[32], second[32];
            _mm256_store_si256((__m256i *)first, _mm256_max_epu8(lo, nine));
            _mm256_store_si256((__m256i *)second, _mm256_max_epu8(hi, nine));
            auto *out = f.z.data() + x * f.stride + y;
            for (int k = 0; k < 32; ++k)
                out[k] = ((255 * (first[k] - 8) / (second[k] - 8)) * rw + out[k] * fw) / (rw + fw);
        }
    rng.skip(unsigned(f.height * f.width * plates));
    f.recount();
}
#elif defined(SEEDLAB_RIDGE_NEON)
// 每组处理同列连续 16 格；四个 32 位向量按纵坐标顺序保存各路随机状态。
template <class Centers> void fill_ridge_neon(Field &f, Random &rng, Centers seeds, int rw, int fw) {
    const auto &tb = ridge_distances();
    struct Plate {
        uint8x16_t offset;
        int index;
    };
    std::array<Plate, 40> p;
    const int plates = int(seeds.size());
    for (int i = 0; i < plates; ++i) {
        const auto &s = seeds[i];
        p[i].index = ((s.x + (s.y >> 1) + 127) * 2 + (s.y & 1)) * 128 + 64 - s.y;
        Byte adjustment[16]{};
        for (int j = 0; j < 7; ++j) adjustment[j] = Byte(8 + s.bias + s.adjustment[j]);
        p[i].offset = vld1q_u8(adjustment);
    }
    std::uint32_t lanes[16];
    auto init = rng;
    for (auto &v : lanes) {
        v = init.state;
        init.skip(plates);
    }
    uint32x4_t v[4];
    for (int k = 0; k < 4; ++k) v[k] = vld1q_u32(lanes + 4 * k);
    // 当前格已消费 plates 次，跳过另外 15 格即可对齐下一组。
    Random zero{0}, one{1};
    zero.skip(15 * plates);
    one.skip(15 * plates);
    const auto ja = one.state - zero.state;
    const auto jb = vdupq_n_u32(zero.state);
    const auto b = vdupq_n_u32(Random::increment);
    const auto nine = vdupq_n_u8(9);
    for (int x = 0; x < f.width; ++x)
        for (int y = 0; y < f.height; y += 16) {
            auto lo = vdupq_n_u8(255), hi = lo;
            for (int k = 0; k < plates; ++k) {
                uint16x4_t q[4];
                for (int j = 0; j < 4; ++j) {
                    v[j] = vmlaq_n_u32(b, v[j], Random::multiplier);
                    q[j] = vshrn_n_u32(v[j], 16);
                }
                // 严格按 next(3) 先截取高 16 位，再乘三取高半部。
                auto part = [](uint16x4_t a, uint16x4_t b) {
                    return vmovn_u16(vcombine_u16(vshrn_n_u32(vmull_n_u16(a, 3), 16),
                                                  vshrn_n_u32(vmull_n_u16(b, 3), 16)));
                };
                auto noise = vcombine_u8(part(q[0], q[1]), part(q[2], q[3]));
                const int pos = p[k].index - x * 256 + y;
                auto dir = vld1q_u8(tb.dirs.data() + pos), dist = vld1q_u8(tb.dist.data() + pos);
                auto d = vaddq_u8(vaddq_u8(dist, noise), vqtbl1q_u8(p[k].offset, dir));
                hi = vminq_u8(hi, vmaxq_u8(lo, d));
                lo = vminq_u8(lo, d);
            }
            for (auto &w : v) w = vmlaq_n_u32(jb, w, ja);
            Byte first[16], second[16];
            vst1q_u8(first, vmaxq_u8(lo, nine));
            vst1q_u8(second, vmaxq_u8(hi, nine));
            auto *out = f.z.data() + x * f.stride + y;
            for (int k = 0; k < 16; ++k)
                out[k] = ((255 * (first[k] - 8) / (second[k] - 8)) * rw + out[k] * fw) / (rw + fw);
        }
    rng.skip(unsigned(f.height * f.width * plates));
    f.recount();
}
#endif
} // 匿名命名空间
void Field::ridge(Random &r, int plates, int ridge_weight, int field_weight, bool noise) {
    struct Center {
        int x, y, bias;
        std::array<int, 7> adjustment;
    };
    std::array<Center, 40> storage;
    if (plates < 3 || plates > int(storage.size())) throw std::logic_error("板块数超出范围");
    auto seeds = std::span(storage).first(plates);
    for (int k = 0; k < plates; ++k) {
        int y = r.next(height), x = r.next(width) - (y >> 1);
        const int bias = r.next(7) < 3 ? 0 : r.next(7) - 3, dir = r.next(6),
                  strength = r.next(8) < 4 ? 0 : r.next(8) - 4;
        while (std::any_of(seeds.begin(), seeds.begin() + k,
                           [&](auto &s) { return norm(s.x - x, s.y - y) < 7; })) {
            x = r.next(width);
            y = r.next(height);
        }
        seeds[k] = {x, y, bias, {}};
        seeds[k].adjustment[dir + 1] = -strength;
        seeds[k].adjustment[(dir + 3) % 6 + 1] = strength;
    }
#ifdef SEEDLAB_RIDGE_AVX2
    if (!noise && width == 64 && height == 32 && plates == 4 && ridge_weight == 1 && field_weight == 2 &&
        __builtin_cpu_supports("avx2")) {
        continental_ridge(*this, seeds);
        return;
    }
    if (noise && width == 2 * height && (height == 32 || height == 64) && __builtin_cpu_supports("avx2")) {
        fill_ridge32(*this, r, seeds, ridge_weight, field_weight);
        return;
    }
#elif defined(SEEDLAB_RIDGE_NEON)
    if (!noise && width == 64 && height == 32 && plates == 4 && ridge_weight == 1 && field_weight == 2) {
        continental_ridge(*this, seeds);
        return;
    }
    if (noise && width == 2 * height && (height == 32 || height == 64)) {
        fill_ridge_neon(*this, r, seeds, ridge_weight, field_weight);
        return;
    }
#endif
    for (int x = 0; x < width; ++x)
        for (int y = 0; y < height; ++y) {
            int first = 1000000, second = 1000000, ax = x - (y >> 1);
            for (auto &s : seeds) {
                const int dx = s.x - ax, dy = s.y - y;
                int d = norm(dx, dy);
                if (noise) {
                    int dir = bearings[(dx + 160) * 129 + dy + 64];
                    d = std::max(1, d + s.bias + r.next(3) + s.adjustment[dir + 1]);
                }
                second = std::min(second, std::max(first, d));
                first = std::min(first, d);
            }
            auto &val = z[x * stride + y];
            val = ((255 * first / second) * ridge_weight + val * field_weight) /
                  (ridge_weight + field_weight);
        }
    recount();
}
void MapGenerator::tectonics(Map &map, Random &rng, const Relief &spec) {
    SEEDLAB_PROFILE_SCOPE(tectonics);
    const int plates = spec.plates(), ridge_weight = spec.ridge, field_weight = spec.weight;
    const bool tectonic_islands = spec.islands;
    auto &e = map.elevation;
    auto &land = map.land;
    hills.fill(rng, edge());
    peaks.fill(rng, edge());
    hills.ridge(rng, plates, ridge_weight, field_weight, grid.wrap);
    peaks.ridge(rng, plates, ridge_weight, field_weight, grid.wrap);
    map.calls[1] = rng.calls;
    auto &fh = bytes[0];
    auto &ph = bytes[1];
    hills.sample(fh);
    peaks.sample(ph);
    const auto pct = spec.percentiles();
    const int a = hills.quant(pct[0]), b = hills.quant(pct[1]), c = hills.quant(pct[2]),
              d = hills.quant(pct[3]);
    const int pass = hills.quant(pct[4]), low = peaks.quant(pct[4]), high = peaks.quant(pct[5]);
    std::fill(e.begin(), e.end(), 0);
    // 分形体先补海中构造岛，整张图写完后才可用邻水条件抽沿岸降级。
    // 其他脚本不改变海陆，沿岸降级跟随第一遍处理，不多扫一次全图。
    const auto lower = [&](int i) {
        if (grid.adjacent(land, i, 0) && rng.next(10) < 9) e[i + 1] = 1;
    };
    const int summit = tectonic_islands ? peaks.quant(100) : 0,
              hill = tectonic_islands ? peaks.quant(99) : 0, a1 = tectonic_islands ? peaks.quant(97) : 0,
              a2 = tectonic_islands ? peaks.quant(95) : 0;
    for (int i : grid.columns)
        if (land[i + 1]) {
            const int u = fh[i], v = ph[i];
            if (v >= high && u < pass) {
                e[i + 1] = 2;
                if (!tectonic_islands) lower(i);
            } else if (v >= low || (u >= a && u <= b) || (u >= c && u <= d))
                e[i + 1] = 1;
        } else if (tectonic_islands) {
            const int v = ph[i];
            if (v == summit || v == hill || v == a1 || v == a2) {
                land[i + 1] = 1;
                e[i + 1] = v == summit ? 2 : v == hill;
            }
        }
    if (tectonic_islands)
        for (int i : grid.columns)
            if (e[i + 1] == 2) lower(i);
    map.calls[2] = rng.calls;
}
MapGenerator::Latitude MapGenerator::latitude(int h, int y, int temperature, bool primordial) {
    const bool hot = temperature == 1, cold = temperature == 3;
    const double snow = .8 + (primordial ? .05 : 0) + (hot ? .05 : 0);
    const double tundra = .65 + (primordial ? .1 : 0) + (hot ? .1 : cold ? -.1 * 1.5 : 0);
    const double grass = .1 - (primordial ? .05 : 0) - (hot || cold ? .05 : 0);
    const double top = hot ? .6 : cold ? .4 : .5;
    // 扰动样本越大，纬度越低。用原双精度表达式找第一个严格低于界限的字节，
    // 不把浮点常量改写成代数近似；256 表示整行都达不到条件。
    auto cutoff = [&](double limit) {
        const double base = std::abs(h / 2 - y) / double(h / 2);
        int v = 0;
        while (v < 256 && std::clamp(base + (128 - v) / 1275., 0., 1.) >= limit) ++v;
        return v;
    };
    return {cutoff(snow), cutoff(tundra), cutoff(grass), cutoff(.2), cutoff(top)};
}
void MapGenerator::climate(Map &map, Random &rng) {
    SEEDLAB_PROFILE_SCOPE(climate);
    const int n = grid.n, w = grid.w, h = grid.h;
    const int temperature = cfg.script == MapScript::Shuffle      ? 1 + rng.next(3)
                            : cfg.script == MapScript::TiltedAxis ? 2
                                                                  : cfg.temperature;
    const bool hot = temperature == 1, cold = temperature == 3,
               primordial = cfg.script == MapScript::Primordial;
    auto &desert = bytes[0];
    auto &plains = bytes[1];
    auto &variation = bytes[2];
    auto &b = map.biome;
    hills.fill(rng, edge());
    hills.sample(desert);
    int d = hills.quant(hot ? 59 : cold ? 91 : 75);
    hills.fill(rng, edge());
    hills.sample(plains);
    int p = hills.quant((hot || cold ? 44 : 50) - (primordial ? 6 : 0));
    coast_input.resize(n + 2);
    coast_neighbors.resize(n);
    std::copy_n(map.land.begin(), n, coast_input.begin());
    reduce_neighbors(grid, coast_input, coast_neighbors, std::bit_or<int>{});
    if (cfg.script == MapScript::TiltedAxis) {
        // 径向气候围绕中心极点，每格（含海水）抽一次抖动，不创建第三张分形。
        const int center = h / 2 * w + w / 2;
        for (int i : grid.columns) {
            const int dist = std::abs(map.distance(i, center) + rng.next(3) - 2 - h / 2);
            b[i] = !map.land[i]           ? coast_neighbors[i]
                   : 180 * dist >= 65 * h ? 6
                   : 180 * dist >= 50 * h ? 5
                   : 180 * dist < 9 * h   ? 2
                   : 180 * dist >= 10 * h && 180 * dist < 40 * h && desert[i] >= d ? 4
                   : plains[i] >= p                                                ? 3
                                                                                   : 2;
        }
    } else {
        hills.fill(rng, edge());
        hills.sample(variation);
        auto &zones = latitudes[temperature - 1];
        if (zones.empty()) {
            for (int y = 0; y < h; ++y) zones.push_back(latitude(h, y, temperature, primordial));
        }
        for (int y = 0; y < h; ++y) {
            const auto zone = zones[y];
            for (int i = y * w; i < (y + 1) * w; ++i) {
                const int v = variation[i];
                const bool sand = (v < zone.bottom) & (v >= zone.top) & (desert[i] >= d);
                const int land = v < zone.snow ? 6 : v < zone.tundra ? 5 : v >= zone.grass ? 2
                                             : sand ? 4 : 2 + (plains[i] >= p);
                b[i] = map.land[i] ? land : coast_neighbors[i];
            }
        }
    }
    // 首轮按浅海生成深海候选。后续只由刚变浅的格子更新，不必每轮再查全部六邻。
    for (int i = 0; i < n; ++i) coast_input[i] = b[i] == 1;
    reduce_neighbors(grid, coast_input, coast_neighbors, std::bit_or<int>{});
    if (rules.lower_coastal_peaks)
        for (int i = 0; i < n; ++i)
            if (map.elevation[i] == 2 && coast_neighbors[i]) map.elevation[i] = 1;
    for (int i = 0; i < n; ++i) coast_neighbors[i] &= !b[i];
    const int range = cfg.script == MapScript::Terra ? 10 : 4;
    for (int t = 0; t < 3; ++t) {
        pending.clear();
        for (int i : grid.columns)
            if (coast_neighbors[i] && !rng.next(range)) pending.push_back(i);
        for (int i : pending) {
            b[i] = 1;
            coast_neighbors[i] = 0;
            if (t < 2)
                for (int j : grid.links[i])
                    if (j != grid.off && !b[j]) coast_neighbors[j] = 1;
        }
    }
    map.calls[4] = rng.calls;
}
} // 命名空间 seedlab
