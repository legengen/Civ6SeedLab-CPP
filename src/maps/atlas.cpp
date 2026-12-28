#include "layer_recipe.hpp"
namespace seedlab {
namespace {
using S = MapScript;
using Rules = MapGenerator::Rules;
// 地图选项编号和脚本内用于山脊的年龄不是同一个值。
int world_age(const Config &c) {
    switch (c.script) {
    case S::Primordial:
        return 9 - 2 * c.world_age;
    case S::IslandPlates:
    case S::Archipelago:
    case S::Terra:
        return 4 - c.world_age;
    default:
        return std::array{0, 5, 3, 2}[c.world_age];
    }
}
Rules atlas_rules(const Config &c) {
    Rules r{.large_lakes = map_size(c.size).continents,
            .restrict_lake_sources = true,
            .major_fertility = 150,
            .lower_coastal_peaks = false,
            .boundary_age = world_age(c)};
    switch (c.script) {
    case S::Wetlands:
        r.boundary_age = 5;
        r.rivers = MapGenerator::Rivers::dense;
        r.marsh = 12;
        r.jungle = 24;
        r.forest = 27;
        r.oasis = 2;
        r.recalculate_after_wonders = true;
        break;
    case S::SevenSeas:
    case S::SmallContinents:
        r.water_map = c.script == S::SmallContinents;
        r.major_fertility = 110;
        r.minor_fertility = 25;
        break;
    case S::Archipelago:
    case S::IslandPlates:
        r.large_lakes = (r.large_lakes + 1) / 2;
        r.water_preset = 4;
        r.water_map = true;
        r.major_fertility = c.script == S::Archipelago ? 50 : 85;
        r.minor_fertility = 5;
        break;
    case S::Terra:
        r.major_fertility = 25;
        r.minor_fertility = 5;
        r.lower_coastal_peaks = true;
        break;
    case S::TiltedAxis:
        r.major_margin = 0;
        break;
    case S::Shuffle:
        r.major_fertility = 100;
        r.minor_fertility = 25;
        r.boundary_age = 3;
        break;
    case S::Fractal:
    case S::SplinteredFractal:
    case S::Primordial:
        r.major_fertility = 175;
        r.default_resource_start = true;
        if (c.script == S::Primordial) {
            r.marsh = 9;
            r.jungle = 60;
        }
        if (c.script == S::Fractal) r.water_preset = 2;
        break;
    default:
        break;
    }
    return r;
}
class Atlas final : public MapGenerator {
    Field body, rift, wide;
    Ints west, east;
    void center_rift(Layer &, Random &);
    void continents(Map &, Random &, int percent);
    void hemispheres(Map &, Random &, int);
    void basins(Map &, Random &);
    void fractal(Map &, Random &, int age, int percent);
    using Overlay = LayerBlend;
    void overlay(Map &, Random &, int grain, int pct, Overlay mode = Overlay::separated, bool small = false,
                 int buffer = -1);
    Relief plots(Map &, Random &) override;

  public:
    Atlas(const Grid &g, const Config &c)
        : MapGenerator(g, c, atlas_rules(c)), body(g, 32, 1), rift(g, 32, 0), wide(g, 64, 4), west(g.h + 1),
          east(g.h + 1) {}
};
void Atlas::center_rift(Layer &land, Random &rng) {
    const int w = grid.w, h = grid.h;
    const int sign = rng.next(2) == 0 ? 1 : -1;
    int x = w / 2 - sign * (h / 8), y = 0;
    const int limit = w - x;
    enum Segment { forward, backward, horizontal };
    Segment dir = forward;
    const std::array lengths{h / 8, h / 11, std::max(1, h / 14)};
    west[1] = x - 1;
    east[1] = x + 1;
    land[x + 1] = 0;
    while (y < h - 1) {
        // 先抽长度，再按起点决定下一段。长度为零也必须完成方向抽签。
        int count = rng.next(lengths[dir] + 1);
        Segment next = backward;
        if (sign * (x - limit) < 0) {
            if (dir == horizontal)
                next = rng.next(3) == 1 ? backward : forward;
            else if (dir == backward)
                next = rng.next(4) == 2 ? horizontal : forward;
            else if (rng.next(2) == 1 && y > h * .28)
                next = horizontal;
        }
        while (count-- && y < h - 1) {
            if (dir == horizontal) {
                x += sign;
                if (sign > 0)
                    east[y] = x + 1;
                else
                    west[y] = x - 1;
            } else {
                const bool ne = (dir == forward) == (sign > 0);
                x = grid.links[y * w + x][ne ? 5 : 4] % w;
                ++y;
                // 中间行的记录下标是 y，不是 y+1。漂移时才按 y+1 取两岸。
                west[y] = x - 1;
                east[y] = x + 1;
            }
            land[y * w + x + 1] = 0;
        }
        dir = next;
    }
    west[h] = x - 1;
    east[h] = x + 1;
    // 向两侧各漂移三列，西岸向倾斜方向对应的极点移两行，东岸反向。
    const int dy = sign * 2;
    for (int k = 0; k < h - 2; ++k) {
        int row = sign > 0 ? h - 3 - k : k + 2;
        for (int col = 3; col <= west[row + 1]; ++col)
            land[(row + dy) * w + col - 3 + 1] = land[row * w + col + 1];
    }
    for (int k = 0; k < h - 2; ++k) {
        int row = sign > 0 ? k + 2 : h - 3 - k;
        for (int col = east[row + 1]; col < w - 3; ++col)
            land[(row - dy) * w + col + 3 + 1] = land[row * w + col + 1];
    }
    for (int row = 0; row < h; ++row) {
        const int left = row - dy, right = row + dy;
        const bool no_left = left < 0 || left >= h, no_right = right < 0 || right >= h;
        const int from = no_left ? 0 : no_right ? east[row + 1] : west[left + 1] - 2;
        const int to = no_right ? w - 1 : no_left ? west[row + 1] : east[right + 1] + 2;
        for (int col = from; col <= to; ++col) land[row * w + col + 1] = 0;
    }
}

// 原版先判候选再平移旧表，最后以一基下标覆盖。半岛接壤只认平地，不认山丘和山峰。
void Atlas::overlay(Map &m, Random &rng, int grain, int pct, Overlay mode, bool small, int buffer) {
    auto &land = m.land;
    auto &f = small ? body : wide;
    f.fill(rng, edge(), grain);
    f.sample(bytes[0]);
    const int cutoff = f.quant(pct);
    auto &eligible = bytes[1];
    for (int i = 0; i < grid.n; ++i) {
        eligible[i] = bytes[0][i] > cutoff &&
                      (mode != Overlay::separated || (land[i] != 1 && !grid.adjacent(land, i, 1))) &&
                      (buffer < 0 || m.distance(i, grid.h / 2 * grid.w + grid.w / 2) > buffer);
    }
    if (buffer < 0) shift(land);
    for (int i = 0; i < grid.n; ++i)
        if (eligible[i]) land[i + 1] = mode != Overlay::remove;
}
void Atlas::continents(Map &m, Random &rng, int percent) {
    const bool radial = cfg.script == S::TiltedAxis, terra = cfg.script == S::Terra;
    const int h = grid.h, buffer = radial ? h / 8 : h / 13;
    auto &info = m.landmass;
    auto &land = m.land;
    land[grid.n] = 1; // 初始一基扫描把尚未写入的末格视为非海洋。
    do {
        if (++info.attempts > 512) throw std::runtime_error("大陆连续 512 次未生成合格的陆块");
        const int grain = rng.next(7) < 4 ? 2 : 1;
        body.continental(rng, rift, grain, rng.next(3));
        body.sample(bytes[0]);
        const int cutoff = body.quant(percent);
        info.land = 0;
        const int w = grid.w;
        if (radial) {
            for (int i : grid.columns) {
                const int d = m.distance(i, h / 2 * w + w / 2) - buffer;
                land[i] = d > 0 && bytes[0][i] >= cutoff && (d > buffer / 2 || !rng.next(d + 1));
                info.land += land[i];
            }
        } else {
            // 两极全水，中间绝大多数行按阈值直接判陆。仅过渡带消耗逐列随机数。
            const int margin = buffer + 1;
            std::fill_n(land.begin(), margin * w, 0);
            std::fill_n(land.begin() + (h - margin) * w, margin * w, 0);
            int total = 0;
            for (int i = margin * w; i < (h - margin) * w; ++i) {
                land[i] = bytes[0][i] >= cutoff;
                total += land[i];
            }
            if (cfg.script != S::Shuffle) {
                auto erode = [&](int i, int d) {
                    if (land[i] && rng.next(d + 1)) {
                        land[i] = 0;
                        --total;
                    }
                };
                for (int x = 0; x < w; ++x) {
                    for (int d = 1; d <= buffer / 2; ++d) erode((buffer + d) * w + x, d);
                    for (int d = buffer / 2; d > 0; --d) erode((h - margin - d) * w + x, d);
                }
            }
            info.land = total;
        }
        // 连通检查读的是临时原生地块，平移和中央裂谷只改脚本表；失败仍须消耗裂谷抽数。
        info.largest = largest_landmass(land);
        if (!radial) {
            shift(land);
            center_rift(land, rng);
        }
    } while (info.largest > info.land * (radial  ? .50
                                         : terra ? .648
                                                 : .64) ||
             (terra && info.largest < info.land * .55));
}
// 特拉分两半球取样。邻接查询使用局部线性下标，而实际落格有西侧偏移。
void Atlas::hemispheres(Map &m, Random &rng, int mod) {
    const int w = grid.w, h = grid.h;
    for (int side : {0, 1})
        for (int k = 0; k < 3; ++k) {
            const int padding = w / (10 + k * 2), span = w / 2 - 2 * padding,
                      west_x = side * w / 2 + padding;
            auto &f = k ? wide : body;
            f.fill(rng, edge(), k + 3);
            f.sample(bytes[0], span);
            const int cutoff = f.quant(std::array{82, 87, 95}[k] + mod);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < span; ++x) {
                    int i = y * span + x;
                    bytes[1][i] = bytes[0][y * w + x] > cutoff &&
                                  (y > h / 10 || m.distance(y * w + x, 0) > h / 10) &&
                                  m.land[i] != 1 && !grid.adjacent(m.land, i, 1);
                }
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < span; ++x)
                    if (bytes[1][y * span + x]) m.land[y * w + west_x + x + 1] = 1;
        }
}
void Atlas::basins(Map &m, Random &rng) {
    auto &info = m.landmass;
    auto &land = m.land;
    const bool seas = cfg.script == S::SevenSeas;
    land[grid.n] = 1;
    do {
        if (++info.attempts > 512) throw std::runtime_error("小型大陆连续 512 次未生成合格的陆块");
        body.continental(rng, rift, 3, 0);
        body.sample(bytes[0]);
        const int cutoff = body.quant(seas ? 56 : 59 + 5 * cfg.sea);
        info.land = 0;
        for (int i = 0; i < grid.n; ++i) {
            land[i] = seas ? bytes[0][i] <= cutoff : bytes[0][i] >= cutoff;
            info.land += land[i];
        }
        info.largest = largest_landmass(land);
        shift(land);
    } while (!seas && info.largest > info.land * .34);
    const int mod = 4 * (cfg.sea - 2);
    overlay(m, rng, 4, seas ? 85 : 85 + mod);
    // 七大汪洋的第二层确实传 95+56，不是海平面修正量。
    overlay(m, rng, 5, seas ? 151 : 95 + mod);
}
void Atlas::fractal(Map &m, Random &rng, int age, int percent) {
    auto &land = m.land;
    const bool split = cfg.script == S::Primordial || cfg.script == S::SplinteredFractal;
    // 这里显式创建粒度 -1 的裂谷，和大陆脚本跳过裂谷的分支不同。
    body.continental(rng, rift, 3, -1);
    body.sample(bytes[0]);
    int cutoff = body.quant(percent);
    for (int i = 0; i < grid.n; ++i) land[i] = bytes[0][i] > cutoff;
    land[grid.n] = 1;
    if (!split) {
        shift(land);
        return;
    }
    // 初代山脉在最终构造运动中会被重算，但影响叠岛的邻接检查。
    body.fill(rng, Field::Edge::open, 3);
    rift.fill(rng, Field::Edge::open, 3);
    body.ridge(rng, 4, 1, 2);
    rift.ridge(rng, 3, 6, 1);
    body.sample(bytes[0]);
    rift.sample(bytes[1]);
    const int a = body.quant(28 - age), b = body.quant(28 + age), c = body.quant(72 - age),
              d = body.quant(72 + age), foot = rift.quant(91 - age * 2), peak = rift.quant(97 - age),
              pass = body.quant(91 - age * 2);
    const int v100 = rift.quant(100), v99 = rift.quant(99), v97 = rift.quant(97), v95 = rift.quant(95);
    for (int i = 0; i < grid.n; ++i) {
        int x = bytes[0][i], y = bytes[1][i];
        if (!land[i])
            land[i] = (y == v100 || y == v99) ? 2 : y == v97 || y == v95;
        else if (y >= foot || (x >= a && x <= b) || (x >= c && x <= d))
            land[i] = (y >= peak && x < pass) ? 3 : 2;
    }
    // 分裂碎片和原始取样用零基，造陆表却从一开始。未定义格不属于平地。
    std::copy_backward(land.begin(), land.begin() + grid.n, land.begin() + grid.n + 1);
    land[0] = 4;
    shift(land);
    const int mod = std::array{0, -4, 4, 0}[cfg.sea];
    if (cfg.script == S::Primordial) {
        overlay(m, rng, 3, 68 + mod, Overlay::separated, true);
        overlay(m, rng, 3, 77 + mod, Overlay::separated, true);
        overlay(m, rng, 4, 86 + mod);
        overlay(m, rng, 5, 95 + mod);
    } else
        overlay(m, rng, 3, 75 + mod, Overlay::separated, true);
    shift(land);
    for (auto &x : land) x = x != 0;
}
MapGenerator::Relief Atlas::plots(Map &m, Random &rng) {
    std::fill(m.land.begin(), m.land.end(), 0);
    const bool shuffle = cfg.script == S::Shuffle;
    // 随机只切换海陆策略，沿用随机入口自己的气候、火山、资源和出生参数。
    S style = cfg.script;
    int age = world_age(cfg), mod = 4 * (cfg.sea - 2);
    int percent = std::array{0, 57, 62, 66}[cfg.sea];
    if (shuffle) {
        const int draw = rng.next(10);
        style = draw < 5 ? S::Fractal : draw < 8 ? S::IslandPlates : S::Continents;
        age = style == S::IslandPlates ? 1 + rng.next(3) : 2 + rng.next(4);
        if (style == S::IslandPlates)
            mod = rng.next(9) - 4;
        else
            percent = (style == S::Fractal ? 60 : 58) + rng.next(9);
    }
    // 分别为山脉分位偏移、山脊权重、底图权重、孤峰配额分母、板块倍率。
    int extra = 5, weight = 5, ratio = 8 + age * 3, scale = 2;
    double uplift = age;
    bool volcanic = false;
    switch (style) {
    case S::SmallContinents:
    case S::SevenSeas:
        basins(m, rng);
        weight = 1;
        extra = 10;
        scale = 3;
        break;
    case S::Fractal:
    case S::Primordial:
    case S::SplinteredFractal:
        volcanic = style == S::Fractal;
        if (!shuffle)
            percent = volcanic ? std::array{0, 59, 62, 68}[cfg.sea] : std::array{0, 65, 72, 78}[cfg.sea];
        fractal(m, rng, age, percent);
        extra = volcanic ? 5 : 10;
        weight = 1;
        ratio = 11 + age * 2;
        break;
    case S::Archipelago:
    case S::IslandPlates: {
        // 一基表尚未写入零号格；平移时它也会随其他地块移动。
        m.land[0] = 2;
        const auto recipe = layer_recipe(style, mod, age, shuffle);
        for (const auto &band : recipe.bands)
            overlay(m, rng, band.grain, band.cutoff, band.blend, band.height == 32);
        for (auto &v : m.land) v = v != 0;
        m.calls[0] = rng.calls;
        return recipe.relief;
    }
    case S::Continents:
    case S::ContinentsIslands:
    case S::Terra:
    case S::Wetlands:
    case S::TiltedAxis:
        continents(m, rng, percent);
        if (style == S::Wetlands) {
            overlay(m, rng, 4, 87 + mod);
            uplift += 1;
        } else if (style == S::Terra) {
            hemispheres(m, rng, mod);
            uplift += 1;
        } else if (style != S::Continents) {
            const bool radial = style == S::TiltedAxis;
            overlay(m, rng, 3, 82 + mod, Overlay::separated, true, radial ? grid.h / 10 : -1);
            overlay(m, rng, 4, 87 + mod, Overlay::separated, false, radial ? grid.h / 15 : -1);
            overlay(m, rng, 5, 95 + mod, Overlay::separated, false, radial ? grid.h / 19 : -1);
            uplift += radial ? .25 : 1;
        } else if (shuffle) {
            ratio = 17;
            weight = 1;
        }
        break;
    default:
        throw std::logic_error("未注册的海陆生成策略");
    }
    m.calls[0] = rng.calls;
    return {uplift, extra, 10, weight, ratio, scale, volcanic};
}
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_atlas(const Grid &g, const Config &c) {
    return std::make_unique<Atlas>(g, c);
}
} // 命名空间 seedlab
