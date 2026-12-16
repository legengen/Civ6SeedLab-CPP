#include "internal.hpp"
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
void Field::fill(Random &r) {
    std::fill(z.begin(), z.end(), 0);
    for (int step = spacing, span = 256; step; step >>= 1, span >>= 1) {
        std::copy_n(z.begin(), stride, z.begin() + width * stride);
        for (int x = 0; x < width; x += step) {
            const int a = (x & step) * stride;
            for (int y = 0; y <= height; y += step) {
                const int j = x * stride + y, b = y & step;
                if (step == spacing) {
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
int seam(const Ints &counts, int length, int radius) {
    int sum = 0;
    for (int j = -radius; j <= radius; ++j) sum += counts[(j + length) % length];
    int best = 0, low = sum;
    for (int i = 1; i < length; ++i) {
        sum += counts[(i + radius) % length] - counts[(i + length - radius - 1) % length];
        if (sum < low) {
            best = i;
            low = sum;
        }
    }
    return best;
}
} // 匿名命名空间
void Field::ridge(Random &r) {
    struct Center {
        int x, y, bias;
        std::array<int, 7> adjustment;
    };
    std::array<Center, 13> seeds{};
    for (int k = 0; k < 13; ++k) {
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
                const int dx = s.x - ax, dy = s.y - y, dir = bearings[(dx + 160) * 129 + dy + 64];
                int d = std::max(1, norm(dx, dy) + s.bias + r.next(3) + s.adjustment[dir + 1]);
                second = std::min(second, std::max(first, d));
                first = std::min(first, d);
            }
            auto &val = z[x * stride + y];
            val = ((255 * first / second) * 2 + val) / 3;
        }
    recount();
}
void Engine::Impl::terrain() {
    auto &land = map.land;
    auto &heights = bytes[0];
    auto &eligible = bytes[1];
    auto &buffer = bytes[2];
    std::fill(land.begin(), land.end(), 0);
    land[0] = 2;
    const std::array<Field *, 3> fields{&coarse, &medium, &fine};
    for (int layer = 0; layer < 3; ++layer) {
        Field &f = *fields[layer];
        f.fill(rng);
        f.sample(heights);
        const int cutoff = f.quant(std::array{81, 88, 95}[layer] - 4 * (cfg.sea - 2));
        for (int i = 0; i < n; ++i)
            eligible[i] = heights[i] < cutoff && (!layer || (land[i] != 1 && !adjacent(land, i, 1)));
        // 先判候选，后平移上一层海陆，最后按 i+1 写入。不能把这三步合并。
        if (layer) {
            auto &cols = ints[0];
            auto &rows = ints[1];
            std::fill_n(cols.begin(), w, 0);
            std::fill_n(rows.begin(), h, 0);
            for (int y = 0, k = 1; y < h; ++y)
                for (int x = 0; x < w; ++x, ++k) {
                    cols[x] += land[k] > 0;
                    rows[y] += land[k] > 0;
                }
            int sx = seam(cols, w, w / 10), sy = seam(rows, h, h / 15);
            if (sx || sy) {
                std::copy_n(land.begin(), n, buffer.begin());
                for (int y = 0; y < h; ++y) {
                    const int row = ((y + sy) % h) * w;
                    std::copy_n(buffer.begin() + row + sx, w - sx, land.begin() + y * w);
                    std::copy_n(buffer.begin() + row, sx, land.begin() + y * w + w - sx);
                }
                land[n] = land[0];
            }
        }
        for (int i = 0; i < n; ++i)
            if (eligible[i]) land[i + 1] = 1;
    }
    for (int i = 0; i < n; ++i)
        if (land[i] == 2) land[i] = 1;
    map.calls[0] = rng.calls;
}
void Engine::Impl::tectonics() {
    auto &e = map.elevation;
    const auto &land = map.land;
    hills.fill(rng);
    peaks.fill(rng);
    hills.ridge(rng);
    peaks.ridge(rng);
    map.calls[1] = rng.calls;
    auto &fh = bytes[0];
    auto &ph = bytes[1];
    hills.sample(fh);
    peaks.sample(ph);
    const int a = hills.quant(27), b = hills.quant(29), c = hills.quant(71), d = hills.quant(73);
    const int pass = hills.quant(84), low = peaks.quant(84), high = peaks.quant(91);
    std::fill(e.begin(), e.end(), 0);
    for (int i : columns)
        if (land[i + 1]) {
            const int u = fh[i], v = ph[i];
            if (v >= high && u < pass)
                e[i + 1] = adjacent(land, i, 0) && rng.next(10) < 9 ? 1 : 2;
            else if (v >= low || (u >= a && u <= b) || (u >= c && u <= d))
                e[i + 1] = 1;
        }
    map.calls[2] = rng.calls;
    queue.clear();
    int existing = 0;
    for (int i : columns)
        if (land[i]) {
            if (e[i] == 2)
                ++existing;
            else
                queue.push_back(i);
        }
    int need = std::max(0, (int(queue.size()) + existing) / 11 - existing) + 1;
    // 抽出候选后保持其余元素的顺序。达标后只需推进剩余的随机数状态。
    while (!queue.empty() && need > 0) {
        int k = rng.next(unsigned(queue.size())), i = queue[k];
        queue.erase(queue.begin() + k);
        bool ok = true;
        for (int j : links[i])
            if (!land[j] || e[j] == 2) {
                ok = false;
                break;
            }
        if (ok) {
            e[i] = 2;
            --need;
        }
    }
    rng.skip(unsigned(queue.size()));
    map.calls[3] = rng.calls;
}
void Engine::Impl::climate() {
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
            b[i] = adjacent(map.land, i, 1);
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
    for (int t = 0; t < 3; ++t) {
        pending.clear();
        for (int i : columns)
            if (!b[i] && adjacent(b, i, 1) && rng.next(4) == 0) pending.push_back(i);
        for (int i : pending) b[i] = 1;
    }
    map.calls[4] = rng.calls;
}
} // 命名空间 seedlab
