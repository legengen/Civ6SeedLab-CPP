#include "../src/maps/generator.hpp"
#include "../src/neighbor_reduce.hpp"
#include "../src/areas.hpp"
#include "../src/row_bits.hpp"
#include "../src/resource_rank.hpp"
#include "../src/hex_mask.hpp"
#include "../src/nearest.hpp"
#include "../src/atlas.hpp"
#include "../src/expansion.hpp"
#include <iostream>
#include <limits>

using namespace seedlab;
namespace {
void check(bool ok, const char *what) {
    if (!ok) throw std::runtime_error(what);
}
void test_row_bits() {
    // 包括非标准宽度、头尾重叠与非对齐起点；逐位检查合法位以及行宽以上的零位。
    Random noise{241};
    for (int w = 16; w <= 128; ++w) {
        for (int offset = 0; offset < 16; ++offset) {
            Layer data(w + offset);
            Byte *p = data.data() + offset;
            for (int x = 0; x < w; ++x) p[x] = Byte(noise.next(4) * 85);
            for (int value : {0, 85, 170, 255}) {
                RowBits expected{};
                for (int x = 0; x < w; ++x) expected |= RowBits(p[x] == value) << x;
                check(row_equal(p, w, value) == expected, "行掩码字节顺序或尾块不符");
            }
        }
    }
    Random r{8171};
    for (bool wrap : {false, true})
        for (const auto &size : map_sizes()) {
            Grid g(size.width, size.height, wrap);
            RowGrid grid(g);
            const Grid same(size.width, size.height, wrap), other(size.width, size.height, !wrap);
            check(same.links.data() == g.links.data() && same.rings.data() == g.rings.data() &&
                      same.columns.data() == g.columns.data() && other.links.data() != g.links.data(),
                  "网格共享未按边界隔离");
            Layer land(g.n + 2);
            Ints area(g.n), sizes(g.n);
            for (int t = 0; t < 22; ++t) {
                for (int i = 0; i < g.n; ++i) land[i] = t < 2 ? t : t == 2 ? i % 2 : r.next(20) < t;
                RowGrid::Plane rows{};
                for (int y = 0; y < g.h; ++y) rows[y + 1] = row_equal(&land[y * g.w], g.w, 1);
                label_areas(g, land, area, sizes);
                int biggest = 0;
                for (int i = 0; i < g.n; ++i) {
                    if (land[i]) biggest = std::max(biggest, sizes[area[i]]);
                    const int x = i % g.w, y = i / g.w;
                    check(g.coords[i].x == x && g.coords[i].y == y, "共享格号坐标表错误");
                    check(contains_bit(rows[y + 1], x) == bool(land[i]), "行掩码取位错误");
                    auto adj = grid.neighbors(rows[y], rows[y + 1], rows[y + 2], y);
                    check(contains_bit(adj, x) == g.adjacent(land, i, 1), "六邻行掩码错误");
                }
                check(biggest == largest_component(grid, land), "陆段归并改变最大陆块面积");
                // 逐格对照海、陆两类的稠密编号、首格次序，以及特拉同面积时的优先陆块。
                const RegionRuns runs(g, land);
                Ints compact(g.n, -1);
                int count = 0, first = -1, index = 0;
                for (const auto &run : runs.runs) {
                    check(index < run.end && run.end <= g.n, "出生区行段越界");
                    for (; index < run.end; ++index) {
                        if (area[index] == index) {
                            compact[index] = count++;
                            if (first < 0 && land[index] && sizes[index] == biggest) first = compact[index];
                        }
                        check(run.label == compact[area[index]], "出生区海陆连通分量不同");
                    }
                }
                check(index == g.n && runs.count == count && runs.mainland == first, "出生区次序或最大陆块不同");
            }
        }
}
void test_area_labels() {
    Random rng{610000};
    for (bool wrap : {false, true})
        for (int width : {3, 7, 16, 44, 65, 106, 128}) {
            const Grid g(width, width == 3 ? 3 : 13, wrap);
            Layer kind(g.n);
            Ints area(g.n), sizes(g.n), queue;
            RiverRuns runs(area);
            // 穷举 3×3 三分类的交错合并，并在较宽网格上检查随机区域和横向接缝。
            for (int t = 0; t < (width == 3 ? 19683 : 32); ++t) {
                int code = t;
                for (auto &v : kind) {
                    v = Byte(width == 3 ? code % 3 : rng.next(1 + t % 3));
                    code /= 3;
                }
                // 交替构造最长段和最多段；复用行段对象时也不能保留上一张图的标记。
                if (width >= 16 && t < 3)
                    for (int i = 0; i < g.n; ++i) kind[i] = t == 0 ? 1 + i % 2 : t;
                label_areas(g, kind, area, sizes);
                Ints expected(g.n, -1), counts(g.n);
                for (int i = 0; i < g.n; ++i) {
                    if (expected[i] >= 0) continue;
                    queue.assign(1, i);
                    expected[i] = i;
                    for (std::size_t k = 0; k < queue.size(); ++k)
                        for (int j : g.links[queue[k]])
                            if (j != g.off && kind[j] == kind[i] && expected[j] < 0) {
                                expected[j] = i;
                                queue.push_back(j);
                            }
                    counts[i] = int(queue.size());
                }
                check(area == expected && sizes == counts, "扫描连通块与六邻广搜的首格或面积不符");
                if (width >= 16) {
                    std::fill(area.begin(), area.end(), -1);
                    std::fill(sizes.begin(), sizes.end(), 0);
                    runs.build(RowGrid(g), kind, sizes);
                    for (int i = 0; i < g.n; ++i) {
                        if (!kind[i]) continue;
                        const int id = runs.zone(g, i);
                        check(id == expected[i] && sizes[id] == counts[id], "河源行段与逐格连通区不符");
                    }
                }
            }
        }
}
void test_nearest_sources() {
    Random random{190000};
    for (bool wrap : {false, true})
        for (int width : {3, 7, 44, 74, 106}) {
            const Grid g(width, width == 3 ? 3 : 29, wrap);
            // 穷举小网格全部来源组合，再覆盖大网格稀疏岛屿、密集来源和两种同距优先级。
            for (int trial = 1; trial < (width == 3 ? 512 : 24); ++trial) {
                Ints queue, actual(g.n, no_source);
                for (int i = 0; i < g.n; ++i) {
                    if (width == 3 ? !(trial & (1 << i)) : random.next(1 << (trial % 12)) != 0) continue;
                    queue.push_back(i);
                    actual[i] = (trial & 1) ? i : random.next(7);
                }
                std::stable_sort(queue.begin(), queue.end(), [&](int i, int j) { return actual[i] < actual[j]; });
                Ints expected = actual;
                for (std::size_t k = 0; k < queue.size(); ++k) {
                    const int i = queue[k];
                    for (int d : {5, 3, 1, 2, 0, 4}) {
                        const int j = g.links[i][d];
                        if (j == g.off || expected[j] != no_source) continue;
                        expected[j] = expected[i] + source_step;
                        queue.push_back(j);
                    }
                }
                nearest_sources(g, actual);
                check(actual == expected, "无障碍距离变换与有序多源广搜结果不符");
            }
        }
}
void test_hex_mask() {
    // 覆盖跨字移位、南北极、东西开边与接缝，逐轮与六邻广搜核对。
    for (bool wrap : {false, true})
        for (int width : {44, 60, 64, 65, 74, 84, 96, 106, 128}) {
            const Grid g(width, 39, wrap);
            HexMask ice(g);
            Ints dist(g.n, -1), queue{0, g.n - 1, g.n / 2 + 3};
            if (width > 64) queue.push_back(5 * width + 63);
            for (int i : queue) {
                ice.set(i);
                dist[i] = 0;
            }
            for (std::size_t k = 0; k < queue.size(); ++k) {
                const int i = queue[k];
                for (int j : g.links[i])
                    if (j != g.off && dist[j] < 0) {
                        dist[j] = dist[i] + 1;
                        queue.push_back(j);
                    }
            }
            for (int d = 0; d <= 24; ++d) {
                if (d) ice.expand(1);
                for (int i = 0; i < g.n; ++i)
                    check(ice.test(i) == (dist[i] <= d), "行位集覆盖与六邻广搜距离不符");
            }
        }
}
void test_neighbor_reduction() {
    for (bool wrap : {false, true}) {
        // 跨越单块阈值、整块和重叠尾块，逐格核对边缘、哨兵与奇偶行。
        for (int width : {16, 17, 18, 19, 33, 34, 35, 106}) {
            const Grid small(width, 7, wrap);
            Layer input(small.off + 1), output(small.n);
            Random noise{407};
            for (auto &v : input) v = Byte(1 << noise.next(8));
            reduce_neighbors(small, input, output, std::bit_or<int>{});
            for (int i = 0; i < small.n; ++i) {
                int expected = 0;
                for (int j : small.links[i]) expected |= input[j];
                check(output[i] == expected, "字节六邻归约与逐格计算不符");
            }
        }
        const Grid g(44, 26, wrap);
        Ints src(g.n + 2), next(g.n + 2), seen(g.n);
        Random rng{93300000};
        for (int i = 0; i < g.n; ++i) src[i] = rng.next(7);
        src[g.off] = 40;
        reduce_neighbors(g, src, next, std::plus<int>{});
        for (int i = 0; i < g.n; ++i) {
            int sum = 0;
            for (int j : g.links[i]) sum += src[j];
            check(next[i] == sum, "河道静态评分的边缘贡献异常");
        }
        // 标签之间留出水域，检查跨水、跨接缝与逐环首次命中；中心标签不参与比较。
        for (int i = 0; i < g.n; ++i) src[i] = rng.next(7) ? 0 : 1 << rng.next(9);
        src[g.off] = 0;
        const Ints origin = src;
        for (int limit : {6, 18, 36}) {
            reduce_neighbors(g, src, next, std::bit_or<int>{});
            for (int i = 0; i < g.n; ++i) {
                seen[i] |= next[i];
                int mask = 0;
                for (int k = 0; k < limit; ++k) mask |= origin[g.rings[i][k]];
                check((seen[i] & ~origin[i]) == (mask & ~origin[i]), "大陆标签扩散与逐环枚举不符");
            }
            src.swap(next);
        }
    }
}
void test_neighbor_summary() {
    using N = Neighbors;
    Ints scratch;
    std::vector<N> summary;
    // 同一组缓冲区依次跑开放边界、横向环绕和不同的向量尾长，直接按六个链接复核。
    for (bool wrap : {false, true})
        for (int width : {7, 16, 44, 74, 106}) {
            const Grid grid(width, 12, wrap);
            Map m;
            m.land = m.biome = m.feature = m.elevation = m.wonder = m.lake = Layer(grid.n);
            Layer snapshot(grid.n);
            Random rng{610000};
            for (int i = 0; i < grid.n; ++i) {
                m.land[i] = rng.next(2);
                m.biome[i] = rng.next(7);
                m.elevation[i] = rng.next(3);
                m.wonder[i] = std::array{0, 0, 8, 15, 39, 40, 44}[rng.next(7)];
                m.lake[i] = rng.next(2);
                m.feature[i] = rng.next(10);
                snapshot[i] = rng.next(2);
            }
            scratch.assign(grid.n + 2, -1);
            summarize_neighbors(grid, m, snapshot, scratch, summary);
            for (int i = 0; i < grid.n; ++i) {
                std::array<int, 10> counts{};
                for (int j : grid.links[i]) {
                    if (j == grid.off) continue;
                    counts[N::blocked] += impassable(m, j);
                    counts[N::water] += !m.land[j];
                    counts[N::desert] += m.elevation[j] != 2 && m.biome[j] == 4;
                    counts[N::snow] += m.elevation[j] != 2 && m.biome[j] == 6;
                    counts[N::coast] += !m.land[j] && !impassable(m, j);
                    counts[N::fresh] += (m.lake[j] && !snapshot[j]) || m.feature[j] == 8 ||
                                        supplies_water(m.wonder[j]);
                    counts[N::mountain] += m.elevation[j] == 2;
                    counts[N::ice] += m.feature[j] == 3;
                    counts[N::land] += m.land[j];
                    counts[N::wonder] += m.wonder[j] != 0;
                }
                for (int k = 0; k < int(counts.size()); ++k)
                    check(summary[i][N::Field(k)] == counts[k], "批量六邻统计与逐格遍历不符");
            }
        }
}
void test_clusters() {
    using namespace seedlab::cli;
    Map m;
    m.width = 16;
    m.height = 8;
    const Grid grid(m.width, m.height);
    m.land = m.wonder = m.elevation = m.feature = Layer(m.count());
    m.continent.assign(m.count(), 0);
    m.continent_ids = {1, 17};
    m.resource.assign(m.count(), -1);
    // 15、0、1 横跨接缝且分属两洲。3 与它们直线很近，但中间隔海。
    for (int i : {15, 0, 1, 3}) m.land[i] = 1;
    m.continent[15] = 1;
    m.resource[15] = 13;
    m.resource[1] = 14;
    m.resource[3] = 16;
    auto cluster = [&](int radius, int count) {
        return best_cluster(m, grid.rings, survey(m, m.resource).unique_plots, radius, count);
    };
    const auto joined = cluster(1, 2);
    check(joined.center == 0 && joined.land_total == 2 && joined.continents == 2 && joined.radius == 1 &&
              joined.sum == 2 && joined.plots.size() == 2,
          "跨洲接缝两侧应由非产地中心覆盖，且允许 0 号格");
    check(cluster(128, 3).center == -1, "隔海孤品不能在扩大半径后并入同一陆块");
    m.elevation[0] = 2;
    check(cluster(1, 2).center == -1 && cluster(2, 2).center == 1, "不能选山顶或随机打破同分");
    m.elevation[0] = 0;
    m.resource[4] = 14;
    check(cluster(2, 2).center == -1, "水上同种产地应否决陆地孤品");
    m.resource.assign(m.count(), -1);
    check(cluster(10, 1).center == -1, "空图不能有伪中心");
    m.land.assign(m.count(), 1);
    m.resource[0] = 13;
    m.resource[m.count() - m.width] = 14;
    check(cluster(3, 2).center == -1 && cluster(4, 2).radius == 4, "南北两端不环绕");
}
void test_resource_windows() {
    using namespace seedlab::cli;
    Map m;
    m.width = 16;
    m.height = 12;
    const Grid grid(m.width, m.height);
    m.land.assign(m.count(), 1);
    m.wonder = m.elevation = m.feature = Layer(m.count());
    m.resource.assign(m.count(), -1);
    const int center = 6 * m.width;
    Options o;
    o.window = WindowCenter::plot;
    o.same_resource = 16;
    StartResult s;
    auto find = [&] { return best_window(m, grid.rings, o, s); };
    // 六个方向的第三环顶点限制了唯一可行的中心，其中两个方向跨越东西接缝。
    for (int i = 0; i < m.count(); ++i) {
        if (m.distance(i, center) == 3) m.resource[i] = 42;
    }
    m.resource[center - 3 * m.width] = m.resource[center + 3 * m.width] = -1;
    m.resource[center] = 42;
    const int edge = center + 3;
    m.resource[edge] = 0;
    check(find().center == -1, "不能合计不同种类或把中心格计入三环");
    m.resource[edge] = 42;
    auto result = find();
    check(result.center == center && result.total == 16 && result.horses == 16,
          "三环 16 份同种资源应命中，且不含中心");
    m.elevation[center] = 2;
    check(find().center == center, "允许任意格时可以山脉为中心");
    o.window = WindowCenter::settle;
    check(find().center < 0, "可坐城格模式不能选山脉");
    m.elevation[center] = 0;
    o.resource = 13;
    m.resource[center + 7] = 13;
    check(find().center < 0, "不能把另一处的指定资源拼到同种资源达标的中心");
    m.resource[center + 1] = 13;
    m.land[edge] = 0;
    check(find().center < 0, "默认不统计水上产地");
    o.water = true;
    check(find().total == 17, "计入水上后两项门槛都应在同一处达标");
    s.estimated_resource = m.resource;
    m.resource[edge] = -1;
    check(find().added[42] == 1, "逐格统计应使用开局层并标明补放");
    o.natural = true;
    check(find().center == -1, "要求只看保留的天然资源时忽略补放");

    // 以逐对算距离的慢路径核对邻域索引，包含极地边界、单独一环、孤品与并列。
    o = Options{};
    o.window = WindowCenter::settle;
    o.luxury_report = true;
    o.water = true;
    m.resource[0] = 53;
    s = {};
    for (o.from = 1; o.from <= 4; ++o.from) {
        for (o.radius = o.from; o.radius <= 4; ++o.radius) {
            Goods expected;
            for (int i = 0; i < m.count(); ++i) {
                if (!m.can_settle(i)) continue;
                auto g = measure_layer(m, nullptr, o, i, m.resource);
                if (expected.center >= 0 && g.total <= expected.total) continue;
                expected = g;
                expected.center = i;
            }
            const auto actual = find();
            check(actual.center == expected.center && actual.counts == expected.counts &&
                      actual.luxury_text(m) == expected.luxury_text(m),
                  "逐格窗口与距离穷举的中心、资源或垄断统计不一致");
        }
    }
}
void test_tile_info() {
    Engine e;
    e.generate(50);
    const auto &m = e.populate();
    const int peak = 44 * m.width + 66;
    const auto t = e.tile_info(peak);
    check(!t.fresh && t.coastal && t.settle && std::count(t.neighbors.begin(), t.neighbors.end(), 45) == 2,
          "帕依提提双邻接格的水源或坐城资格不符");
    check(m.resource[peak] == 44 && t.yields(44) == TileYield{2, 2, 6, 0, 4, 0} &&
              t.yields(44, true) == TileYield{1, 1, 6, 0, 4, 0},
          "双邻接加成或硝石揭示前后的产出不符");
    check(t.yields(43)[3] == 1 && t.yields(15)[5] == 1 && t.yields(43, true)[3] == 0,
          "铁、染料的科技与信仰不符");
    for (int i : m.find(45)->tiles())
        check(!e.tile_info(i).settle && e.tile_info(i).base == TileYield{}, "奇观本格被当成加成格");
    for (const auto &entry : map_scripts()) {
        Config cfg;
        cfg.script = entry.script;
        cfg.size = 1;
        Engine engine(cfg);
        engine.generate(12345);
        const auto &map = engine.populate();
        auto before = engine.predict_prepared({"PETER", 93300000, 3, 6});
        for (int i = 0; i < map.count(); ++i) {
            const auto info = engine.tile_info(i);
            int adjacent = 0;
            for (const auto &w : map.wonders)
                for (int j : w.tiles()) adjacent += map.distance(i, j) == 1;
            check(adjacent == 6 - std::count(info.neighbors.begin(), info.neighbors.end(), 0),
                  "逐格邻接与跨接缝距离不一致");
            if (map.feature[i] == 8) check(!info.settle && info.fresh, "绿洲资格错误");
            if (map.elevation[i] == 2 || map.feature[i] == 3 || map.feature[i] == 1) continue;
            auto v = info.yields(map.resource[i]);
            auto fp = engine.tile_yields(i, map.resource[i]);
            check(v[0] == fp[0] && v[1] == fp[1], "基础粮锤与补偿模型不一致");
        }
        auto after = engine.predict_prepared({"PETER", 93300000, 3, 6});
        check(before.state == after.state && before.calls == after.calls && before.seats == after.seats &&
                  before.estimated_resource == after.estimated_resource,
              "只读产出查询改变了出生预测");
    }
}
void test_atlas() {
    check(map_scripts().size() == 17, "XP2 通用地图名录不完整");
    for (const auto &entry : map_scripts()) {
        check(parse_map_script(entry.key) == entry.script && parse_map_script(entry.name) == entry.script,
              "地图名不能往返");
        const bool open = entry.key == "inlandsea" || entry.key == "tiltedaxis";
        Config c;
        c.script = entry.script;
        c.size = 0;
        Engine e(c);
        const auto &m = e.generate(-1143593355);
        check(m.distance(0, 43) == (open ? 43 : 1) && m.distance(44, 87) == (open ? 43 : 1),
              "东西边界距离错误");
        for (int i : {0, 43, 44, 87}) {
            const auto &ring = e.neighborhoods()[i];
            for (int j = 0; j < 60; ++j)
                if (ring[j] < m.count())
                    check(m.distance(i, ring[j]) == (j < 6    ? 1
                                                     : j < 18 ? 2
                                                     : j < 36 ? 3
                                                              : 4),
                          "地图边界环表和距离不一致");
        }
        if (entry.script == MapScript::InlandSea || entry.script == MapScript::SevenSeas ||
            entry.script == MapScript::TiltedAxis || entry.script == MapScript::Shuffle) {
            if (entry.script != MapScript::TiltedAxis) c.sea = 3;
            if (entry.script == MapScript::InlandSea || entry.script == MapScript::Shuffle) c.rainfall = 4;
            if (entry.script == MapScript::TiltedAxis || entry.script == MapScript::Shuffle)
                c.temperature = 1;
            if (entry.script == MapScript::Shuffle) c.world_age = 3;
            Engine other(c);
            const auto &ref = other.generate(-1143593355);
            check(ref.state == m.state && ref.feature == m.feature && ref.biome == m.biome &&
                      ref.land == m.land,
                  "脚本忽略的选项改变了地图");
        }
    }
    // 参考端也把第五个主文明和一个城邦放在了同一格，保留诊断但不得推荐。
    Config axis;
    axis.script = MapScript::TiltedAxis;
    axis.size = 4;
    axis.world_age = 3;
    axis.rainfall = 4;
    axis.start = 2;
    Engine polar(axis);
    polar.generate(-1037254099);
    const auto overlap = polar.predict_starts({"LEADER_PETER_GREAT", 93300555, 9, 15});
    check(overlap.overlapping_starts && overlap.player() < 0 && overlap.seats.at(4) == 2518 &&
              std::find(overlap.minor_starts.begin(), overlap.minor_starts.end(), 2518) !=
                  overlap.minor_starts.end(),
          "错误地替换或推荐了同格回退开局");
    // 参考端三种分派：岛屿、大陆、分形。比较天然资源结束时的抽数和状态。
    struct Case {
        int seed, size, resources, start, calls;
        std::uint32_t state;
    };
    for (const Case &x :
         {Case{-1143593355, 0, 3, 3, 367048, 2563605357u}, Case{12345, 1, 2, 2, 528820, 889702085u},
          Case{392215087, 4, 2, 1, 281147, 2948994690u}}) {
        Config cfg;
        cfg.script = MapScript::Shuffle;
        cfg.size = x.size;
        cfg.resources = x.resources;
        cfg.start = x.start;
        Engine e(cfg);
        e.generate(x.seed);
        const auto &m = e.populate();
        check(m.resource_calls.back() == static_cast<unsigned>(x.calls) && m.resource_state == x.state,
              "随机地图分派漂移");
    }
}
void test_random_rain() {
    for (const auto &entry : map_scripts()) {
        Config cfg;
        cfg.script = entry.script;
        cfg.size = 2;
        cfg.rainfall = 4;
        Engine shared(cfg);
        for (int seed : {732907704, 1, -73}) {
            const auto &m = shared.generate(seed);
            Random expected{static_cast<std::uint32_t>(seed)};
            expected.skip(m.calls[9]);
            const int rain = cfg.script == MapScript::Shuffle     ? 4
                             : cfg.script == MapScript::InlandSea ? 2
                                                                  : 1 + expected.next(3);
            check(m.effective_rainfall == rain, "随机降雨抽取位置错误");
            shared.populate(1, 2, false);
            shared.populate(cfg.resources, cfg.start, cfg.ley);
            Engine single(cfg);
            single.generate(seed);
            const auto &ref = single.populate();
            check(m.resource == ref.resource && m.resource_state == ref.resource_state &&
                      m.feature == ref.feature && m.calls == ref.calls, "随机降雨跨地图或重算资源串档");
        }
    }
}
void test_resource_variants() {
    for (const auto &entry : map_scripts()) {
        Config cfg;
        cfg.script = entry.script;
        cfg.size = 3;
        Engine shared(cfg);
        for (int seed : {53, -1143593355}) {
            shared.generate(seed);
            for (int resources : {1, 3, 2})
                for (int start : {1, 2, 3})
                    for (bool ley : {true, false}) {
                        cfg.resources = resources;
                        cfg.start = start;
                        cfg.ley = ley;
                        Engine independent(cfg);
                        independent.generate(seed);
                        const auto &a = shared.populate(resources, start, ley);
                        const auto &b = independent.populate();
                        check(a.resource == b.resource && a.resource_state == b.resource_state &&
                                  a.resource_calls == b.resource_calls && a.feature == b.feature &&
                                  a.lowland == b.lowland,
                              "切换资源配置与独立生成不一致");
                        StartConfig spec{"QIN", 93300004, 7, 12};
                        auto x = shared.predict_prepared(spec), y = independent.predict_starts(spec);
                        check(x.seats == y.seats && x.minor_starts == y.minor_starts &&
                                  x.state == y.state && x.estimated_resource == y.estimated_resource &&
                                  x.calls == y.calls,
                              "共享资源层后出生点或补偿与独立生成不一致");
                    }
        }
    }
}
void test_monopolies() {
    using namespace seedlab::cli;
    check(monopoly_threshold(0) == 0 && monopoly_threshold(1) == 1 && monopoly_threshold(2) == 2 &&
              monopoly_threshold(3) == 2 && monopoly_threshold(5) == 3 && monopoly_threshold(87) == 52,
          "原版垄断门槛的定点数取整错误");
    Map m;
    m.width = 16;
    m.height = 3;
    m.land.assign(m.count(), 1);
    m.wonder = m.elevation = m.feature = Layer(m.count());
    m.resource.assign(m.count() + 2, -1);
    // 环绕接缝的两格奇观。索引 16 在二者的一环内，只能计一次。
    Wonder w{15, {0, 1}, 2};
    m.wonder[0] = m.wonder[1] = 15;
    m.resource[16] = 49;
    m.resource[15] = 53;
    m.resource[2] = 23;
    m.resource[9] = 49;
    m.resource[3] = 42;
    m.resource[m.count()] = 53;
    m.land[9] = m.land[2] = 0;
    m.continent_ids = {10, 20};
    m.continent.assign(m.count(), 0);
    m.continent[16] = 1;
    const auto atlas = survey(m, m.resource);
    check(atlas.regions[0].singletons == 1 && atlas.regions[1].singletons == 0 &&
              atlas.land.singletons == 1 && atlas.water[49] == 1 && atlas.world[49] == 2 &&
              atlas.regions[1].copies[49] == 1 && atlas.qualifying(1) == 1,
          "分洲孤品未排除海上产地，或擅自缩小了分母");
    auto layer = m.resource;
    layer[17] = 53;
    m.continent[17] = 1;
    const auto added = survey(m, layer);
    const auto filtered = survey(m, layer, true);
    check(added.land.singletons == 0 && added.land.copies[53] == 2 && added.regions[0].copies[53] == 1 &&
              added.regions[1].copies[53] == 1 && filtered.world[53] == 2 &&
              filtered.land.copies[53] == 1 && filtered.unique_plots.empty() && !filtered.land.singletons,
          "跨洲补放或天然过滤改变了全球口径");
    Options o;
    o.luxury_report = true;
    o.radius = 1;
    o.max_improvements = 0;
    o.singletons = o.monopolies = 1;
    StartResult start;
    auto g = measure(m, &w, o, start);
    check(g.passes(o) && g.singletons == 1 && g.monopolies == 1 && g.lux == 2 && g.luxury[53].tile == 15,
          "陆地孤品、东西接缝或尾部哨兵处理错误");
    check(g.luxury[49].world == 2 && g.counts[49] == 1 && !g.luxury[49].possible,
          "水上琥珀也应计入全图分母，多格奇观周围不能重复计数");
    o.water = true;
    g = measure(m, &w, o, start);
    check(g.singletons == 2 && g.monopolies == 1 && !g.luxury[23].settle, "水上孤品不能坐城");
    o.max_improvements = 1;
    check(measure(m, &w, o, start).monopolies == 2, "水上孤品可以改良");
    start.estimated_resource = m.resource;
    start.estimated_resource[17] = 53;
    o.natural = true;
    o.monopoly_resource = 53;
    g = measure(m, &w, o, start);
    check(!g.passes(o) && g.singletons == 0 && g.monopolies == 0 && g.luxury[53].world == 2,
          "隐藏补放不能伪造全图孤品，限定资源不得被其他孤品替代");
    o.natural = false;
    g = measure(m, &w, o, start);
    check(g.monopolies == 1 && g.singletons == 0 && g.luxury[53].improvements() == 1,
          "2/2 应为坐城加一次改良");
    start.estimated_resource[17] = -1;
    start.estimated_resource[15] = -1;
    check(measure(m, &w, o, start).singletons == 0, "开局清除的资源不能复活");
}
void test_ranked_prefix() {
    Random rng{321};
    for (int n : {0, 1, 2, 3, 4, 7, 16, 19, 51, 128, 257}) {
        for (int mode = 0; mode < 5; ++mode) {
            std::vector<Ranked> input;
            for (int i = 0; i < n; ++i) {
                const int scores[] = {0, i, -i, rng.next(4), rng.next(100)};
                input.push_back({i, scores[mode]});
            }
            auto full = input;
            sort_ranked(full);
            for (int k = 0; k <= n; ++k) {
                auto partial = input;
                sort_ranked_prefix(partial, k);
                for (int j = 0; j < k; ++j)
                    check(partial[j].index == full[j].index, "排名前缀改变了同分格的选择或顺序");
                partial = input;
                sort_ranked_prefix<false>(partial, k);
                Ints selected(n);
                for (int j = 0; j < k; ++j) {
                    ++selected[partial[j].index];
                    --selected[full[j].index];
                }
                check(std::ranges::all_of(selected, [](int v) { return !v; }), "未排序前缀改变了入选集合");
            }
        }
    }
}
void test_luxury_checkpoint() {
    for (const auto &entry : map_scripts()) {
        Config cfg;
        cfg.script = entry.script;
        Engine reference(cfg), staged(cfg);
        for (int seed : {392215087, 732907704, -1}) {
            reference.generate(seed);
            const auto &full = reference.populate();
            const auto &m = staged.generate(seed);
            int visits = 0;
            auto accept = [&](const Map &partial) {
                ++visits;
                check(partial.resource_calls[2] == full.resource_calls[2] && !partial.resource_calls[3],
                      "预筛没有停在海上奢侈品之后");
                for (int i = 0; i < m.count(); ++i) {
                    const int id = full.resource[i];
                    check(partial.resource[i] == (resource_group(id) == 'L' ? id : -1), "预筛奢侈品分布不符");
                }
                return visits > 1;
            };
            check(!staged.populate_if_luxuries(accept) && m.resource.empty() && !m.resource_state,
                  "预筛淘汰不能保留半张资源层");
            if (seed == -1) {
                bool caught = false;
                try {
                    staged.populate_if_luxuries([](const Map &) -> bool { throw std::runtime_error("中断预筛"); });
                } catch (const std::runtime_error &) {
                    caught = true;
                }
                check(caught && m.resource.empty(), "预筛异常不能暴露未完成的资源");
                staged.populate();
            } else {
                check(staged.populate_if_luxuries(accept) && visits == 2, "重新预筛未执行");
            }
            check(m.resource == full.resource && m.resource_calls == full.resource_calls &&
                      m.resource_state == full.resource_state && m.lowland == full.lowland && m.feature == full.feature,
                  "预筛改变了完整资源、地貌或随机数终点");
        }
    }
}
void test_continental_sampling() {
    for (const auto &size : map_sizes()) {
        const int w = size.width, h = size.height;
        Field field(w, h, 32, 1), rift(w, h, 32, 0), ref(w, h, 32, 0);
        Random actual{190000};
        Layer land(w * h + 1), raw(w * h);
        for (int trial = 0; trial < 12; ++trial) {
            const int grain = std::array{-1, 1, 2}[trial % 3];
            Random expected = actual;
            ref.fill(expected, Field::Edge::open, std::max(0, grain));
            field.continental(actual, rift, 1 + trial % 2, grain);
            const int column = 3 * ref.width / 4 * ref.stride;
            check(std::equal(ref.z.begin() + column, ref.z.begin() + column + ref.stride,
                             rift.z.begin() + column), "切缝跳步后纵列不同");
            field.sample(raw);
            const int margin = trial % 2 ? 0 : h / 13 + 1, cutoff = trial * 23;
            land.back() = 17;
            int total = field.threshold(land, cutoff, margin);
            for (int i = 0; i < w * h; ++i) {
                bool hit = i / w >= margin && i / w < h - margin && raw[i] >= cutoff;
                check(land[i] == hit, "分形融合阈值与四角插值不一致");
                total -= hit;
            }
            check(!total && land.back() == 17, "阈值计数或一基哨兵错误");
        }
    }
}
void test_fractal_steps() {
    // 用逐样本四角公式复核奇偶列拆分，包括不参与直方图的末行和末列。
    for (int h : {32, 64}) {
        const int w = 2 * h, stride = h + 1;
        Field field(106, 66, h, 3);
        for (auto edge : {Field::Edge::wrap, Field::Edge::open, Field::Edge::polar})
            for (int grain = 1; grain <= 5; ++grain) {
                Random actual{93300000u + unsigned(grain)}, expected = actual;
                field.fill(actual, edge, grain);
                Layer z(field.z.size());
                const int initial = h >> grain;
                for (int step = initial, span = 256; step; step >>= 1, span >>= 1) {
                    if (edge == Field::Edge::polar) {
                        for (int x = 0; x <= w; ++x) z[x * stride] = z[x * stride + h] = 0;
                        for (int y = 0; y <= h; ++y) z[y] = z[w * stride + y] = 0;
                    }
                    if (edge == Field::Edge::wrap) std::copy_n(z.begin(), stride, z.begin() + w * stride);
                    for (int x = 0; x < w + (edge != Field::Edge::wrap); x += step)
                        for (int y = 0; y <= h; y += step) {
                            const int i = x * stride + y, dx = (x & step) * stride, dy = y & step;
                            if (step == initial) {
                                z[i] = Byte(expected.next(256));
                            } else if (dx || dy) {
                                const int sum = z[i - dx - dy] + z[i - dx + dy] + z[i + dx - dy] + z[i + dx + dy];
                                z[i] = Byte(std::clamp(sum / 4 + expected.next(span) - span / 2, 0, 255));
                            }
                        }
                }
                Layer full(106 * 66), part(106 * 66, 255);
                field.sample(full);
                field.sample(part, 33);
                for (int y = 0; y < 66; ++y)
                    for (int x = 0; x < 106; ++x) {
                        const int i = field.xbase[x] + field.ybase[y], u = field.xfrac[x], v = field.yfrac[y];
                        int value = (((1000 - u) * z[i] + u * z[i + stride]) * (1000 - v) +
                                     ((1000 - u) * z[i + 1] + u * z[i + 1 + stride]) * v) / 1000000;
                        check(full[y * 106 + x] == value && part[y * 106 + x] == (x < 33 ? value : 255),
                              "分形采样值或局部采样范围错误");
                    }
                check(actual.state == expected.state && actual.calls == expected.calls && field.z == z,
                      "分形奇偶列拆分改变了采样值或抽数");
            }
    }
}
void test_generation_checkpoints() {
    // 优化前的标量实现：分别锁定山脊场和大陆编号，避免只查终态而漏掉同抽数的错位。
    auto digest = [](const auto &values, int count) {
        std::uint64_t hash = 14695981039346656037ull;
        for (int i = 0; i < count; ++i) hash = (hash ^ Byte(values[i])) * 1099511628211ull;
        return hash;
    };
    auto ridge = [&](int height, int plates, unsigned state, unsigned calls, std::uint64_t expected) {
        Field field(106, 66, height, 3);
        Random rng{190000};
        field.fill(rng);
        field.ridge(rng, plates, 10, 5);
        check(rng.state == state && rng.calls == calls, "山脊抽数或终态漂移");
        check(digest(field.z, int(field.z.size())) == expected, "山脊高度场漂移");
        auto hist = field.hist;
        field.recount();
        check(hist == field.hist, "山脊高度直方图未更新");
    };
    ridge(32, 4, 4247244561u, 10329, 0x60df34ad76af1c6bull);
    ridge(64, 13, 1510859168u, 114896, 0xb3556465dda6e150ull);
    ridge(64, 27, 4267535429u, 229669, 0xcbe31c05c750f035ull);
    Engine engine;
    auto continents = [&](int seed, std::uint64_t expected) {
        const auto &map = engine.generate(seed);
        check(digest(map.continent, map.count()) == expected, "大陆分区或同距处理漂移");
    };
    continents(190000, 0x82a2d6724c09cb7dull);
    continents(190001, 0xabe46558bb35537full);
    continents(-480909390, 0x5d07d270040c35ecull);
}

void test_resource_rank() {
    for (double scale : {1.1, 3.75, 10., 15., 20.}) {
        const ResourceRank rank(scale);
        for (int i = 0; i < 700; ++i)
            for (int j = 0; j < 700; ++j) {
                const double a = 500 / ((1 + i / 100) * scale) + i % 100;
                const double b = 500 / ((1 + j / 100) * scale) + j % 100;
                const auto x = rank.keys[i / 100][i % 100], y = rank.keys[j / 100][j % 100];
                check((a > b) == (x > y) && (a == b) == (x == y), "资源排序键改变浮点同分关系");
            }
    }
}
void test_random() {
    for (unsigned seed : {0u, 1u, 392215087u, 0xffffffffu, 0x80000000u}) {
        for (unsigned k : {0u, 1u, 2u, 13u, 9999u, 300884u}) {
            Random slow{seed}, fast{seed};
            for (unsigned j = 0; j < k; ++j) slow.next(1);
            fast.skip(k);
            check(slow.calls == fast.calls && slow.state == fast.state, "跳步后的随机数状态不符");
        }
    }
}
void test_map() {
    Engine e;
    const auto &m = e.generate(392215087);
    check(m.width == 106 && m.height == 66 && m.count() == 6996, "巨大图尺寸错误");
    check(m.distance(0, 105) == 1 && m.distance(0, 106) == 1 && m.distance(0, 65 * 106) == 65,
          "六角网格的接缝或极区错误");
    constexpr std::array<std::uint32_t, 13> expected{18752,  248547, 248601, 254390, 280030, 280073, 283705,
                                                     283972, 294299, 297390, 297509, 299658, 300884};
    check(m.calls == expected && m.state == 1240278267, "随机数检查点不符");
    check(m.wonders.size() == 7 && m.find(15) && !m.find(45), "奇观类型错误");
    const Wonder &p = *m.find(15);
    check(p.length == 2 && p.plots[0] == 4367 && p.plots[1] == 4368, "百内国家公园占格有误");
    auto r = e.rim(p);
    check(r.land == 8 && r.hills == 8 && r.woods == 5 && r.rainforest == 2 && r.wood_hills == 7,
          "山脚去重计数错误");
    // 保留整张地图的副本，跨种子复用后逐层核对。
    auto saved = m;
    const auto &enhanced = e.populate();
    check(enhanced.resource_state == 1721840629 && enhanced.resource_calls.back() == 324690,
          "资源阶段随机数不符");
    check(std::count_if(enhanced.resource.begin(), enhanced.resource.end(), [](int v) { return v >= 0; }) ==
              1605,
          "天然资源总数错误");
    check(std::count_if(enhanced.lowland.begin(), enhanced.lowland.end(), [](int v) { return v >= 0; }) ==
              138,
          "低地总数错误");
    check(e.populate().resource_state == 1721840629, "重复生成了资源");
    e.generate(std::numeric_limits<std::int32_t>::min());
    e.generate(392215087);
    check(m.resource.empty() && m.lowland.empty(), "遗留了上一张图的资源");
    check(m.land == saved.land && m.elevation == saved.elevation && m.biome == saved.biome &&
              m.feature == saved.feature && m.continent == saved.continent && m.rivers == saved.rivers &&
              m.wonder == saved.wonder && m.calls == expected,
          "不同种子的工作区相互污染");
    for (auto cfg : {Config{-1}, Config{6}, Config{5, 0}, Config{4, 1, 4}, Config{3, 1, 2, 3, 0}}) {
        bool refused = false;
        try {
            Engine invalid(cfg);
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        check(refused, "接受了无效地图参数");
    }
}
void test_small_sizes() {
    // 固定 XP2 对照集的前六例。资源、开局的抽数与终态一起检查，避免只核对格数。
    struct Sample {
        MapScript script;
        int size, seed, game, player;
        std::uint32_t calls, state, start_calls, start_state;
    };
    constexpr Sample cases[] = {
        {MapScript::Lakes, 0, -731106552, 93300000, 488, 281608, 1905884960u, 14, 2359680258u},
        {MapScript::Lakes, 1, 1817515909, 93300001, 612, 289647, 2839028556u, 29, 3885403577u},
        {MapScript::Lakes, 2, -911011456, 93300002, 1816, 297973, 3984630277u, 92, 3950804713u},
        {MapScript::Pangaea, 0, -762855771, 93300003, 583, 346443, 2591133280u, 12, 2704999716u},
        {MapScript::Pangaea, 1, 1215380488, 93300004, 1491, 350785, 2848815969u, 72, 251831129u},
        {MapScript::Pangaea, 2, -32151905, 93300005, 2054, 354963, 2648106362u, 54, 763471044u},
    };
    for (const auto &c : cases) {
        Engine engine({c.size, 2, 2, 2, 2, 2, 2, true, c.script});
        const auto &m = engine.generate(c.seed);
        const auto &size = map_size(c.size);
        check(m.count() == std::array{1144, 2280, 3404}[c.size] && m.distance(0, m.width - 1) == 1,
              "小地图尺寸或东西接缝错误");
        check(int(m.continent_ids.size()) == size.continents && int(m.wonders.size()) == size.wonders,
              "小地图大陆或奇观数错误");
        if (c.seed == -911011456) {
            const int i = 34 * m.width + 1;
            check(m.wonder[i] == 18 && m.wonder[i + 1] == 18 && !m.feature[i + 1] && !m.wonder[35 * m.width],
                  "下龙湾第二格应覆盖礁石，且不能移动锚点");
        }
        const auto starts = engine.predict_starts({"RANDOM", c.game});
        check(m.resource_calls.back() == c.calls && m.resource_state == c.state, "小地图天然资源随机流错误");
        check(int(starts.seats.size()) == size.ai + 1 && int(starts.minor_starts.size()) == size.minors &&
                  starts.player() == c.player && starts.calls == c.start_calls && starts.state == c.start_state,
              "小地图默认人数、出生点或开局随机流错误");
    }
}
void test_highlands() {
    check(parse_map_script("高地") == MapScript::Highlands &&
              parse_map_script("Highlands") == MapScript::Highlands,
          "高地未注册");
    // 同一高地种子切换海平面和世界年龄，不能改变地形或随机流。
    Engine high({1, 2, 2, 2, 2, 2, 2, true, MapScript::Highlands});
    Engine other({1, 2, 3, 2, 1, 2, 2, true, MapScript::Highlands});
    other.generate(12345);
    const auto &baseline = other.populate();
    for (int trial = 0; trial < 2; ++trial) {
        high.generate(12345);
        const auto &m = high.populate();
        check(m.land == baseline.land && m.elevation == baseline.elevation && m.rivers == baseline.rivers &&
                  m.feature == baseline.feature && m.resource == baseline.resource &&
                  m.calls == baseline.calls,
              "高地读取了无效档位或跨种子污染");
        check(m.resource_calls.back() == 44282 && m.resource_state == 1058506215u &&
                  std::count_if(m.rivers.begin(), m.rivers.end(), [](int v) { return v >= 0; }) == 230,
              "高地逆流河或资源配额不符");
        StartTrace trace;
        auto r = high.predict_prepared({"RANDOM", 93300000}, &trace);
        check(m.wonder[701] == 9 && high.fresh_water(641) && trace.fertility[641] == 9 &&
                  r.seats == Ints{1220, 870, 1252, 555} && r.state == 304686678u,
              "高地放置死海后未重算水域或出生分区");
        high.generate(0);
        high.populate();
    }
    Engine polar({5, 1, 1, 3, 3, 2, 3, true, MapScript::Highlands});
    polar.generate(923783730);
    const auto p = polar.predict_starts({"T_ROOSEVELT", 93300004});
    check(p.player() == 3342 && p.seats.at(2) == 1069 && p.state == 1838105946u,
          "高地应使用百分之五的主文明南北留白");
    Engine coast({4, 1, 1, 2, 1, 3, 1, true, MapScript::Highlands});
    coast.generate(std::numeric_limits<std::int32_t>::max());
    const auto k = coast.predict_starts({"JAYAVARMAN", 92857005, 8, 14});
    check(k.ocean_start == 955 && k.seats.at(6) == 955 && k.land_starts.size() == 9 && k.seats.size() == 9,
          "海洋候选不足八格时库佩的席位写回错误");
}
void test_wetlands() {
    check(parse_map_script("湿地") == MapScript::Wetlands &&
              parse_map_script("Wetlands") == MapScript::Wetlands,
          "湿地未注册");
    Engine wet({.size = 0, .script = MapScript::Wetlands});
    for (int trial = 0; trial < 2; ++trial) {
        const auto &m = wet.generate(-1143593355);
        check(m.landmass.attempts == 8 && m.landmass.largest == 261 && m.landmass.land == 409 &&
                  m.calls[0] == 34765 && m.calls[4] == 520115 && m.calls[8] == 521071,
              "湿地大陆重试、中央裂谷或河源抽数不符");
        const auto r = wet.predict_starts({"LAURIER", -1143593356});
        check(m.wet[7] && m.rivers[3 * 7 + 2] == 5 && !m.wet.back() &&
                  std::count(m.feature.begin(), m.feature.end(), 4) == 30 &&
                  m.resource_state == 2612818277u && r.seats == Ints{676, 559} && r.state == 1966727470u,
              "湿地南缘河流、沼泽或出生点不符");
        wet.generate(1);
        wet.populate();
    }
    Engine tiny({1, 2, 2, 2, 2, 2, 2, true, MapScript::Wetlands});
    tiny.generate(12345);
    const auto &m = tiny.populate();
    check(m.wonders.size() == 2 && !m.find(17) && m.resource_state == 4087718684u,
          "湿地多格奇观落位前未复查第二格的最小间距");
    Engine huge({5, 2, 1, 3, 3, 3, 3, true, MapScript::Wetlands});
    huge.generate(-1670298166);
    const auto &a = huge.populate();
    check(a.continent_ids.at(a.continent[1849]) == 35 && a.resource_calls.back() == 532475 &&
              a.resource_state == 1878471289u,
          "大陆分割后等比时没有向后让位");
}
void test_pangaea() {
    // 公开名录中每个键和中文名都能回到相同的生成器，默认仍使用千湖。
    check(Config{}.script == MapScript::Lakes, "默认地图类型已改变");
    for (const auto &info : map_scripts()) {
        check(parse_map_script(info.key) == info.script && parse_map_script(info.name) == info.script &&
                  map_info(info.script).key == info.key,
              "地图名录与注册项不一致");
    }
    check(parse_map_script("盘古大陆") == MapScript::Pangaea &&
              parse_map_script("Pangaea") == MapScript::Pangaea,
          "盘古脚本名称不符");
    Engine standard({.size = 3, .script = MapScript::Pangaea});
    const auto &m = standard.generate(-1143593355);
    check(m.script == MapScript::Pangaea && m.landmass.land == 1826 && m.landmass.largest == 1813 &&
              m.calls[0] == 4318 && m.calls.back() == 496788,
          "标准盘古随机检查点不符");
    check(m.find(36) && m.find(36)->plots[0] == 1055 && standard.populate().resource_state == 1947251659u,
          "标准盘古奇观或资源不符");
    const auto start = standard.predict_starts({"LAURIER", -1143593356, 6, 12});
    const Ints cities{1996, 1619, 1692, 2374, 3510, 3390, 1546, 2696, 3151, 3290, 1467, 3806};
    check(start.seats == Ints{1154, 3131, 3086, 1818, 2128, 2200, 3398}, "盘古文明席位不符");
    check(std::is_permutation(start.minor_starts.begin(), start.minor_starts.end(), cities.begin(),
                              cities.end()),
          "盘古城邦位置不符");
    // 分别覆盖两个方向的抽签。XP2 不执行实际平移，不再抽取行数。
    Engine large({.size = 4, .world_age = 2, .sea = 3, .script = MapScript::Pangaea});
    for (int seed : {11, 41, 11}) {
        const auto &map = large.generate(seed);
        const auto &a = map.landmass;
        check(100 * a.largest >= 84 * a.land && a.attempts == (seed == 11 ? 3 : 2) &&
                  map.calls[3] == map.calls[2] + 1,
              "盘古连通重试或方向抽签错误");
        large.populate();
        check(map.resource_calls.back() == (seed == 11 ? 365267u : 363137u) &&
                  map.resource_state == (seed == 11 ? 503627926u : 2240201518u),
              "大型盘古天然资源随机状态与原版脚本不符");
    }
    // 普通多格奇观未能写回，锚点仍会由原版脚本改成平地。核对天然资源终点。
    Engine hills({.size = 4, .script = MapScript::Pangaea});
    hills.generate(0);
    const auto &desert = hills.populate();
    check(!desert.wonder[3761] && !desert.elevation[3761] && desert.resource_calls.back() == 510384 &&
              desert.resource_state == 4249994256u,
          "盘古沙漠丘陵未在奇观写回失败后重置");
    Engine peaks({.size = 5, .script = MapScript::Pangaea});
    peaks.generate(4);
    const auto &grass = peaks.populate();
    check(!grass.wonder[3331] && !grass.elevation[3331] && grass.resource_calls.back() == 512423 &&
              grass.resource_state == 59672431u,
          "盘古草原山脉未在奇观写回失败后重置");
    // 巨人堤水格是沼泽唯一的邻水。该格不可通行，沼泽不能入选低地。
    Engine coastal({5, 3, 2, 1, 1, 2, 1, true, MapScript::Pangaea});
    coastal.generate(1406283977);
    const auto &shore = coastal.populate();
    check(!shore.land[1848] && shore.wonder[1848] == 21 && shore.feature[1849] == 4 &&
              shore.lowland[1849] == -1 && shore.lowland[826] == 1 && shore.lowland[890] == 0,
          "不可通行的水上奇观改变了沿海低地候选和同分排序");
    StartTrace coastal_trace;
    coastal.predict_starts({"PETER", 1333967, 11, 18}, &coastal_trace);
    check(coastal_trace.flags[1849] & 4, "巨人堤提供了错误的沿海出生资格");
    Engine balanced({4, 3, 1, 1, 3, 2, 1, true, MapScript::Pangaea});
    balanced.generate(392215087);
    const auto &natural = balanced.populate();
    auto peter = balanced.predict_starts({"PETER", 93300000, 9, 15});
    check(natural.resource_calls.back() == 511299 && natural.resource_state == 890045658u &&
              peter.calls == 58 && peter.state == 3719977872u && peter.player() == 4666,
          "平衡盘古资源终点或主文明写回状态不符");
    for (int tile : {2558, 2936, 3200})
        check(natural.resource[tile] == 0 && peter.estimated_resource[tile] == -1,
              "平衡开局漏掉了编号 0 的资源");
    // 并列最远时，按原生分区后的顺序选择库佩。覆盖玩家和随机对手两种席位。
    Engine maori({3, 2, 2, 1, 3, 1, 3, true, MapScript::Pangaea});
    maori.generate(std::numeric_limits<std::int32_t>::min());
    const auto kupe = maori.predict_starts({"KUPE", -2147483647, 7, 12});
    check(kupe.player() == 926 && kupe.ocean_start == 926, "玩家库佩的海洋同分顺序不符");
    Engine khmer({4, 1, 1, 2, 1, 3, 1, true, MapScript::Pangaea});
    khmer.generate(std::numeric_limits<std::int32_t>::max());
    const auto rival = khmer.predict_starts({"JAYAVARMAN", 92857005, 8, 14});
    check(rival.player() == 2924 && rival.seats.at(6) == 4708 && rival.ocean_start == 4708,
          "对手库佩的海洋同分顺序不符");
    Engine huge({.temperature = 2, .sea = 3, .ley = false, .script = MapScript::Pangaea});
    const auto &world = huge.generate(-1670298166);
    check(world.calls[0] == 4316 && world.state == 3295610143u && world.wonders.size() == 7 &&
              world.find(12) && world.find(12)->plots[0] == 3567,
          "巨大盘古奇观不符");
    check(std::count_if(world.rivers.begin(), world.rivers.end(), [](int d) { return d >= 0; }) == 839 &&
              huge.populate().resource_state == 3319695652u && world.resource_calls.back() == 511078,
          "巨大盘古河流或资源不符");
    Engine with_ley({.temperature = 2, .sea = 3, .script = MapScript::Pangaea});
    with_ley.generate(-1670298166);
    const auto &ley = with_ley.populate();
    check(ley.resource_calls.back() == 511694 && ley.resource_state == 1106826204u,
          "巨大盘古开启地脉后的资源状态与原版脚本不符");
}
void test_starts() {
    check(leader_pool().size() == 77 && find_leader("彼得").key == "LEADER_PETER_GREAT" &&
              find_leader("victoria_alt").civilization == "ENGLAND",
          "领袖池或中文查找错误");
    Engine e({.resources = 1});
    StartConfig options{"QIN", 93300000, 13, 18};
    bool refused = false;
    try {
        e.predict_starts(options);
    } catch (const std::logic_error &) {
        refused = true;
    }
    check(refused, "未生成地图就预测了出生点");
    const auto &map = e.generate(392215087);
    StartTrace trace;
    auto a = e.predict_starts(options, &trace);
    const auto baseline = map.resource;
    check(!e.predict_if_player(options, [](int) { return false; }), "无合格格时未淘汰开局");
    check(!e.predict_if_player(options, [&](int i) { return i != a.player(); }), "配座后未检查玩家位置");
    auto kept = e.predict_if_player(options, [&](int i) { return i == a.player(); });
    check(kept && kept->seats == a.seats && kept->minor_starts == a.minor_starts &&
              kept->estimated_resource == a.estimated_resource && kept->state == a.state &&
              kept->calls == a.calls && map.resource == baseline, "提前筛选改变开局、资源层或随机终态");
    check(a.player() == 4579 && a.player_ties == 2 && a.leaders.size() == 14 && a.seats.size() == 14 &&
              a.minor_starts.size() == 18,
          "老秦样本的席位或城邦错误");
    check(a.state == 1428995908u && a.calls == 20614 && trace.flags.size() == 6996 &&
              trace.minor_flags.size() == 6996,
          "开局阶段检查点错误");
    check(a.estimated_resource != baseline && !a.estimated_resource.empty(), "开局资源未单独调整");
    const auto cities = e.predict_cities(a);
    check(cities.roster.size() == 18 && std::is_permutation(cities.seats.begin(), cities.seats.end(),
                                                           a.minor_starts.begin(), a.minor_starts.end()),
          "城邦身份应与选址集合一一对应");
    auto invalid = a;
    invalid.minor_starts.front() = map.count();
    refused = false;
    try {
        e.predict_cities(invalid);
    } catch (const std::invalid_argument &) {
        refused = true;
    }
    check(refused, "接受了越界城邦坐标");
    auto changed = e.predict_starts({"彼得", 0, 9, 0}, &trace);
    check(changed.leaders.size() == 10 && changed.minor_starts.empty() && trace.minor_flags.empty() &&
              trace.minor_fertility.empty(),
          "零城邦配置沿用了前次结果");
    auto b = e.predict_starts(options);
    check(map.resource == baseline && a.seats == b.seats && a.minor_starts == b.minor_starts &&
              a.estimated_resource == b.estimated_resource && a.state == b.state,
          "同图更换领袖后结果未复原");
    e.generate(42);
    check(a.player() == 4579 && a.estimated_resource == b.estimated_resource, "换图破坏了已返回的出生结果");
    Engine ocean({5, 1, 3, 2, 3, 3, 2, false});
    ocean.generate(12);
    auto sea = ocean.predict_starts({"QIN", 93300001, 11, 18});
    check(sea.ocean_start == 2975 && sea.land_starts.size() == 11 && sea.seats.size() == 12 &&
              sea.leaders[5].civilization == "MAORI" && sea.seats[5] == 2975 && sea.player() == 3435,
          "海洋席位没有放回名单原位");
    auto land = sea.seats;
    land.erase(land.begin() + 5);
    check(std::is_permutation(land.begin(), land.end(), sea.land_starts.begin()), "海洋席位挤掉了陆地起点");
    auto kupe = ocean.predict_starts({"KUPE", 93300000, 11, 18});
    check(kupe.player() == 2975 && kupe.player_ties == 0, "玩家海洋起点错误");
    for (auto bad : {StartConfig{"unknown"}, StartConfig{"QIN", 0, 0}, StartConfig{"QIN", 0, 20},
                     StartConfig{"QIN", 0, 2, 25}}) {
        refused = false;
        try {
            e.predict_starts(bad);
        } catch (const std::invalid_argument &) {
            refused = true;
        }
        check(refused, "接受了无效出生参数");
    }
}

// 每次只使用同一份首回合存档的参数和预期值。主文明逐席检查，城邦只对比落点集合。
StartTrace verify_saved_start(Engine &engine, const StartConfig &config, const Ints &seats,
                              const Ints &minors, unsigned draws, std::uint64_t expected_hash) {
    StartTrace trace;
    auto result = engine.predict_starts(config, &trace);
    check(result.seats == seats, "实机主文明席位不符");
    check(std::is_permutation(result.minor_starts.begin(), result.minor_starts.end(), minors.begin(),
                              minors.end()),
          "实机城邦位置不符");
    const auto &map = engine.populate();
    Random rng{map.resource_state};
    rng.skip(draws);
    check(trace.prepared_state == rng.state, "出生准备阶段随机数消耗偏移");
    // 对实机资源编号逐格做 FNV-1a 摘要，无资源按字节 255 计，排除图层哨兵。
    check(int(result.estimated_resource.size()) >= map.count(), "开局资源层不完整");
    std::uint64_t hash = 14695981039346656037ull;
    for (int i = 0; i < map.count(); ++i)
        hash = (hash ^ static_cast<Byte>(result.estimated_resource[i])) * 1099511628211ull;
    check(hash == expected_hash, "首回合存档资源摘要不符");
    return trace;
}

void test_saved_starts() {
    Engine engine({5, 1, 1, 3, 3, 2, 3, true});
    const auto &map = engine.generate(-480909390);
    auto trace =
        verify_saved_start(engine, {"T_ROOSEVELT", 93300555, 11, 21},
                           {2061, 5217, 4597, 2647, 3997, 5987, 5181, 3097, 1768, 1818, 1701, 3616},
                           {3172, 3899, 3291, 2708, 2938, 855,  5841, 1518, 2806, 4242, 5676,
                            6132, 3694, 6020, 1315, 3214, 3748, 4152, 3773, 5133, 4299},
                           44, 0xf6ce84a828a6dec2ull);
    // 火山口湖本格为水格，邻岸仍从它获得淡水肥力。
    check(map.wonder[2391] == 8 && trace.fertility[2391] == 14 && trace.fertility[2284] == 7,
          "火山口湖本格和邻岸的淡水判定错误");
    verify_saved_start(engine, {"MENELIK", 93300000, 11, 18},
                       {1819, 3997, 5987, 3616, 1701, 4916, 2061, 5217, 1652, 5181, 3214, 2647},
                       {4698, 5841, 3773, 3748, 3172, 3291, 3899, 2708, 855, 1237, 2992, 4242, 2806, 4152,
                        5676, 6132, 3694, 6020},
                       42, 0x8151f58fd7b23b5eull);

    // 同一实例跨种子复用，防止上张地图的连通状态残留。
    for (auto [temperature, seed, expected] :
         {std::array{2, 689394851, 3764}, std::array{3, 1513322861, 3540}}) {
        Engine peter({3, temperature, 1, 3, 2, 3, 3, true});
        peter.generate(42);
        peter.predict_starts({"PETER", 93300000, 7, 12});
        peter.generate(seed);
        check(peter.predict_starts({"PETER", 93300000, 7, 12}).player() == expected, "彼得实机起点不符");
    }
}

void test_random_player() {
    // 此局从名单反推玩家参与随机抽签。固定选择同一个领袖会改变后续席位。
    Engine khmer({3, 2, 2, 2, 2, 3, 3, false});
    khmer.generate(61402896);
    StartConfig random_player{"RANDOM", 71256203, 7, 12};
    verify_saved_start(khmer, random_player, {1792, 3718, 2035, 2734, 3860, 1818, 3166, 1769},
                       {1996, 2888, 3403, 2064, 2763, 2522, 848, 1585, 1535, 1125, 2703, 1472},
                       47, 0xa0921dba92efc7c3ull);
    auto roster = khmer.predict_starts(random_player).leaders;
    int seat = 0;
    for (auto key : {"JAYAVARMAN", "JOHN_CURTIN", "PEDRO", "SALADIN_ALT", "LADY_SIX_SKY", "AMANITORE",
                     "VICTORIA_ALT", "CYRUS"})
        check(roster.at(seat++).key == find_leader(key).key, "随机玩家名单不符");
    random_player.leader = "JAYAVARMAN";
    check(khmer.predict_starts(random_player).leaders.at(1).key != roster[1].key, "固定玩家误用了随机抽签");

}

void test_start_rules() {
    // 两个百内占格原本各多算了 4 分，刚好让两个同分区改变次序。普通山脚保留翻倍。
    Engine balanced({5, 1, 1, 3, 3, 2, 1, true});
    const auto &map = balanced.generate(923783730);
    StartConfig america{"T_ROOSEVELT", 93300004, 11, 18};
    auto trace = verify_saved_start(balanced, america,
                                    {4043, 4286, 5253, 4007, 4338, 1715, 4671, 4201, 5956, 1234, 2588, 5800},
                                    {5010, 1180, 1814, 1310, 4436, 5025, 3172, 2954, 3333, 2085, 1028, 963,
                                     1956, 1893, 5832, 4950, 5137, 3802}, 41, 0xb3a0d726946c8702ull);
    for (int i : {4988, 4989})
        check(map.wonder[i] == 15 && trace.fertility[i] == 1 && trace.minor_fertility[i] == 1,
              "百内占格错误保留了基础地形翻倍");
    check(trace.fertility[5094] == 17 && trace.fertility[4882] == 15, "百内周边地形翻倍不符");
    const auto result = balanced.predict_starts(america);
    check(result.land_starts[8] == 4671 && result.land_starts[9] == 5253, "百内所在分区顺序不符");
    check(map.resource[4122] == 0 && trace.prepared[4122] == 0 && result.estimated_resource[4122] == -1 &&
              result.estimated_resource[4229] == 0 && trace.prepared[1127] == 1 &&
              result.estimated_resource[1127] == 42,
          "平衡开局应先移除同种资源首格，再补战略资源，天然层保持不变");
    Random after_bias{trace.assigned_state};
    after_bias.skip(12);
    check(result.calls == 95 && result.state == after_bias.state, "地脉洗牌次数不符");

    // 同一张图改为稀少、传奇，仍开启地脉。对照实际存档而非关闭地脉的推荐参数。
    Engine legendary({5, 1, 1, 3, 3, 1, 3, true});
    legendary.generate(923783730);
    verify_saved_start(legendary, {"T_ROOSEVELT", 93300079, 11, 18},
                       {5937, 1615, 1366, 3933, 4596, 5956, 4003, 5907, 3556, 4201, 2481, 4232},
                       {6175, 2805, 2878, 4924, 4436, 3487, 3142, 2176, 3164, 1100, 1451, 5094, 2090, 1180,
                        4400, 4844, 963, 3800}, 104, 0xae0ff91b5b663394ull);

    Engine peter({3, 2, 1, 3, 2, 3, 3, true});
    const auto &spring = peter.generate(-1314385557);
    trace = verify_saved_start(peter, {"PETER", 93300000, 7, 12}, {888, 1970, 2986, 2101, 3532, 2465, 1532, 3681},
                               {2254, 1540, 3480, 2408, 865, 1574, 2031, 1101, 3749, 2533, 1997, 2276}, 49,
                               0x7ab724a02c1971fdull);
    check(spring.wonder[3532] == 44 && !spring.wet[3532] && trace.flags[3532] == 0,
          "青春之泉本格未通过淡水检查");

    Engine khmer({3, 3, 1, 3, 2, 2, 1, true});
    khmer.generate(62016032);
    verify_saved_start(khmer, {"JAYAVARMAN", 71237486, 7, 12}, {1197, 2545, 3178, 2998, 1650, 1804, 1760, 1353},
                       {2327, 1937, 3226, 2428, 2752, 3032, 1785, 3130, 3538, 2937, 3472, 1811}, 23,
                       0x94f8b54a5dc75247ull);
    Engine abundant({5, 1, 1, 3, 3, 3, 1, true});
    abundant.generate(-480909390);
    verify_saved_start(abundant, {"T_ROOSEVELT", 93300003, 7, 18},
                       {3278, 5217, 2071, 4613, 4104, 3747, 1495, 5808},
                       {2806, 2032, 3901, 1518, 3118, 1456, 3302, 3666, 4700, 3722, 1231, 1237, 4624, 3694,
                        1576, 5092, 2967, 5967}, 35, 0x015753b354701019ull);
}

void test_wonder_exclusions() {
    Engine e({3, 2, 2, 2, 2, 2, 2, true});
    const Map base = e.generate(12345);
    check(!base.find(12) && !base.find(43) && base.find(45), "奇观排除基准不符");
    Config options{3, 2, 2, 2, 2, 2, 2, true};
    options.excluded_wonders = 1ull << 12;
    Engine custom(options);
    check(!custom.generate(12345).find(45) && custom.generate(12345, 0).wonder == base.wonder &&
              !custom.generate(12345).find(45),
          "本次覆盖不得改动后续调用的配置池");
    const auto &no_candidate = e.generate(12345, 1ull << 43);
    check(no_candidate.calls == base.calls && no_candidate.wonder == base.wonder,
          "没有候选的奇观不应改变抽签");
    const auto &unplaced = e.generate(12345, 1ull << 12);
    check(base.calls[11] == unplaced.calls[11] && base.calls[12] != unplaced.calls[12] && !unplaced.find(45),
          "有候选但未落位的奇观仍会占用抽签");
    std::uint64_t all = 0;
    for (int i = 0; i < 64; ++i)
        if (!wonder_name(i).empty()) all |= 1ull << i;
    const auto &none = e.generate(12345, all);
    check(none.wonders.empty() && none.calls[11] == none.calls[12], "排除整个奇观池后不应抽签");
    e.populate();
    const auto &again = e.generate(12345);
    check(base.calls == again.calls && base.wonder == again.wonder, "排除掩码串入后续地图");
    try {
        e.generate(12345, 1ull << 34);
        check(false, "不能将普通火山当作自然奇观排除");
    } catch (const std::invalid_argument &) {
    }
}
void test_wonder_overlap() {
    // 同一条覆盖规则还原两种普通三格奇观。火山列表记录早期落点，最终地貌以格子图层为准。
    Engine engine({3, 3, 1, 3, 2, 3, 3, true});
    auto verify = [&](int seed, int id, int anchor, int volcano, int other, unsigned calls) {
        const auto &map = engine.generate(seed);
        const auto *wonder = map.find(id);
        check(map.calls.back() == calls && wonder && wonder->length == 3 && wonder->plots[0] == anchor,
              "普通奇观的候选池或锚点发生变化");
        check(std::find(map.volcanoes.begin(), map.volcanoes.end(), volcano) != map.volcanoes.end(),
              "未生成被奇观覆盖的原始火山");
        for (int i : {anchor, volcano, other})
            check(map.wonder[i] == id && map.feature[i] == 0 && map.elevation[i] == 0 && map.biome[i] == 3,
                  "普通奇观占格或平原地形重置不符");
    };
    verify(1010779589, 38, 3223, 3224, 3307, 290226);
    verify_saved_start(engine, {"PETER", 93300000, 7, 12}, {1160, 2787, 3268, 1193, 3173, 2576, 2635, 1204},
                       {1742, 2045, 1306, 2595, 2443, 1797, 2475, 2143, 1519, 3250, 1849, 3203}, 26,
                       0x42c27ad56a161d2aull);
    verify(62031896, 10, 2047, 2131, 2048, 289811);
}

void test_paired_seeds() {
    Engine england;
    const auto &map = england.generate(-589877881);
    const Ints city_states{4239, 2383, 3757, 3989, 4225, 2093, 5195, 1976, 1803,
                           5351, 2904, 3479, 3929, 5019, 4657, 2764, 3626, 4965};
    auto trace = verify_saved_start(england, {"VICTORIA_ALT", 93300000, 9, 18},
                                    {3469, 4045, 1741, 5221, 4953, 2037, 3643, 4814, 3025, 3067},
                                    city_states, 91, 0xb1fc3048670978c4ull);
    // 乌卢鲁紧邻普通湖泊，错误的两分会使本区与另一个区域同分，改变准备次序。
    check(map.wonder[2664] == 22 && map.lake[2663] && trace.fertility[2664] == 0 &&
              trace.minor_fertility[2664] == 0,
          "不可通行的乌卢鲁获得了淡水肥力");
    verify_saved_start(england, {"VICTORIA_ALT", 93300040, 9, 18},
                       {1741, 4045, 4953, 2037, 3067, 5221, 3643, 4814, 3469, 3025}, city_states, 91,
                       0xd1ec6f5852dd6e6full);

    // 两局高棉的资源和城邦集合相同，但游戏种子不同，玩家位置也不同。
    Engine khmer({3, 2, 2, 2, 2, 2, 2, true});
    khmer.generate(61001349);
    const Ints minors{1654, 2185, 3383, 1963, 2785, 2170, 3494, 2310, 1997, 1256, 1759, 2816};
    verify_saved_start(khmer, {"JAYAVARMAN", 61001349, 7, 12},
                       {1154, 1867, 2636, 878, 3250, 3735, 927, 3280}, minors, 44, 0x7536d1b61941b179ull);
    verify_saved_start(khmer, {"JAYAVARMAN", 61001348, 7, 12},
                       {3280, 2636, 878, 927, 1867, 1154, 3250, 3735}, minors, 44, 0x7536d1b61941b179ull);
}

void test_tied_regions() {
    // 两图都有真正同分的分区，不能为了修复淡水误差而颠倒同分顺序。
    Engine khmer({3, 2, 1, 3, 2, 3, 3, true});
    khmer.generate(62101987);
    verify_saved_start(khmer, {"JAYAVARMAN", 71263380, 7, 12},
                       {3270, 2670, 1322, 3622, 1479, 3489, 1189, 2543},
                       {1599, 1165, 1173, 1787, 3252, 1863, 3551, 3666, 2703, 1135, 2059, 2424}, 30,
                       0x6a22b56ce916b786ull);
    Engine england;
    england.generate(510124612);
    verify_saved_start(england, {"VICTORIA_ALT", 93300000, 11, 18},
                       {4809, 3084, 2393, 3390, 5924, 3095, 2425, 2050, 5798, 2720, 4364, 5046},
                       {3155, 4116, 3554, 3336, 1855, 5441, 4399, 3895, 3514, 3700, 1913, 3924, 4481, 4776,
                        4090, 5383, 5181, 2539},
                       73, 0xe21220dcaf07bb85ull);
}
} // 匿名命名空间
int main() {
    try {
        test_monopolies();
        test_area_labels();
        test_row_bits();
        test_hex_mask();
        test_nearest_sources();
        test_neighbor_reduction();
        test_neighbor_summary();
        test_clusters();
        test_resource_windows();
        test_atlas();
        test_random_rain();
        test_resource_variants();
        test_tile_info();
        test_fractal_steps();
        test_continental_sampling();
        test_generation_checkpoints();
        test_resource_rank();
        test_random();
        test_ranked_prefix();
        test_luxury_checkpoint();
        test_map();
        test_small_sizes();
        test_pangaea();
        test_highlands();
        test_wetlands();
        test_starts();
        test_saved_starts();
        test_random_player();
        test_start_rules();
        test_wonder_exclusions();
        test_wonder_overlap();
        test_paired_seeds();
        test_tied_regions();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
