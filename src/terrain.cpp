#include "maps/generator.hpp"
namespace seedlab {
Field::Field(const Grid &g, int h, int grain)
    : height(h), width(2 * h), stride(h + 1), spacing(h >> grain), z((width + 1) * stride), xbase(g.w),
      xfrac(g.w), ybase(g.h), yfrac(g.h) {
    for (int i = 0; i < g.w; ++i) {
        const int k = (width * 1000 / g.w) * i;
        xbase[i] = k / 1000 * stride;
        xfrac[i] = k % 1000;
    }
    for (int i = 0; i < g.h; ++i) {
        const int k = (h * 1000 / g.h) * i;
        ybase[i] = k / 1000;
        yfrac[i] = k % 1000;
    }
}
void Field::recount() {
    hist.fill(0);
    for (int x = 0; x < width; ++x)
        for (int j = x * stride; j < x * stride + height; ++j) ++hist[z[j]];
}
void Field::fill(Random &r, Edge edge, int grain) {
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
        for (int x = 0; x < width + (edge != Edge::wrap); x += step) {
            const int a = (x & step) * stride;
            for (int y = 0; y <= height; y += step) {
                const int j = x * stride + y, b = y & step;
                if (step == initial) {
                    z[j] = r.next(256);
                    continue;
                }
                if (!a && !b) continue;
                const int mean = (z[j - a - b] + z[j - a + b] + z[j + a - b] + z[j + a + b]) >> 2;
                z[j] = std::clamp(mean + r.next(span) - (span >> 1), 0, 255);
            }
        }
    }
    recount();
}
int Field::quant(int pct) const {
    if (pct == 0) return 0;
    int left = (width * height * (std::clamp(pct, 0, 100) + 1) - 1) / 100;
    for (int i = 0; i < 254; ++i)
        if ((left -= hist[i]) < 0) return i;
    return 254;
}
void Field::sample(Layer &out) const {
    int k = 0;
    for (std::size_t y = 0; y < ybase.size(); ++y) {
        const int v = yfrac[y];
        for (std::size_t x = 0; x < xbase.size(); ++x) {
            const int i = xbase[x] + ybase[y], u = xfrac[x];
            out[k++] = (((1000 - u) * z[i] + u * z[i + stride]) * (1000 - v) +
                        ((1000 - u) * z[i + 1] + u * z[i + 1 + stride]) * v) /
                       1000000;
        }
    }
}
namespace {
const auto bearings = []() {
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
} // 匿名命名空间
void Field::ridge(Random &r, int plates, int ridge_weight, int field_weight, bool noise) {
    struct Center {
        int x, y, bias;
        std::array<int, 7> adjustment;
    };
    std::array<Center, 27> storage;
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
void MapGenerator::tectonics(Map &map, Random &rng, int age, int extra, int ridge_weight,
                             int field_weight) {
    const int plates = age < 3 ? 13 : age > 3 ? 27 : 18;
    auto &e = map.elevation;
    const auto &land = map.land;
    hills.fill(rng);
    peaks.fill(rng);
    hills.ridge(rng, plates, ridge_weight, field_weight);
    peaks.ridge(rng, plates, ridge_weight, field_weight);
    map.calls[1] = rng.calls;
    auto &fh = bytes[0];
    auto &ph = bytes[1];
    hills.sample(fh);
    peaks.sample(ph);
    const int a = hills.quant(28 - age), b = hills.quant(28 + age), c = hills.quant(72 - age),
              d = hills.quant(72 + age);
    const int foot = 91 - 2 * age - extra;
    const int pass = hills.quant(foot), low = peaks.quant(foot), high = peaks.quant(97 - age - extra);
    std::fill(e.begin(), e.end(), 0);
    for (int i : grid.columns)
        if (land[i + 1]) {
            const int u = fh[i], v = ph[i];
            if (v >= high && u < pass)
                e[i + 1] = grid.adjacent(land, i, 0) && rng.next(10) < 9 ? 1 : 2;
            else if (v >= low || (u >= a && u <= b) || (u >= c && u <= d))
                e[i + 1] = 1;
        }
    map.calls[2] = rng.calls;
}
void MapGenerator::climate(Map &map, Random &rng) {
    const int n = grid.n, w = grid.w, h = grid.h;
    const bool hot = cfg.temperature == 1, cold = cfg.temperature == 3;
    auto &desert = bytes[0];
    auto &plains = bytes[1];
    auto &variation = bytes[2];
    auto &b = map.biome;
    hills.fill(rng);
    hills.sample(desert);
    int d = hills.quant(hot ? 59 : cold ? 91 : 75);
    hills.fill(rng);
    hills.sample(plains);
    int p = hills.quant(hot || cold ? 44 : 50);
    hills.fill(rng);
    hills.sample(variation);
    const double snow = hot ? .8 + .05 : .8,
                 tundra = hot    ? .75
                          : cold ? .65 - .1 * 1.5
                                 : .65,
                 grass = hot || cold ? .05 : .1,
                 top = hot    ? .6
                       : cold ? .4
                              : .5;
    for (int i = 0; i < n; ++i) {
        if (!map.land[i]) {
            b[i] = grid.adjacent(map.land, i, 1);
            continue;
        }
        const double lat =
            std::clamp(std::abs(h / 2 - i / w) / double(h / 2) + (128 - variation[i]) / 1275., 0., 1.);
        b[i] = lat >= snow                                ? 6
               : lat >= tundra                            ? 5
               : lat < grass                              ? 2
               : lat >= .2 && lat < top && desert[i] >= d ? 4
               : plains[i] >= p                           ? 3
                                                          : 2;
    }
    if (rules.lower_coastal_peaks)
        for (int i = 0; i < n; ++i)
            if (map.elevation[i] == 2 && grid.adjacent(b, i, 1)) map.elevation[i] = 1;
    for (int t = 0; t < 3; ++t) {
        pending.clear();
        for (int i : grid.columns)
            if (!b[i] && grid.adjacent(b, i, 1) && rng.next(4) == 0) pending.push_back(i);
        for (int i : pending) b[i] = 1;
    }
    map.calls[4] = rng.calls;
}
} // 命名空间 seedlab
