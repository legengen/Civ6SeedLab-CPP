#include "discovery.hpp"
#include "internal.hpp"
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace seedlab::discovery {
bool ordinary_land(const Map &m, int i) {
    return m.land[i] && m.elevation[i] != 2 && !m.wonder[i] && m.feature[i] != 1 && m.feature[i] != 3;
}
std::vector<std::array<int, 3>> singleton_origins(const Map &m) {
    std::array<int, 55> count{}, origin{};
    for (int i = 0; i < m.count(); ++i) {
        const int id = m.resource[i];
        if (resource_group(id) == 'L') {
            ++count[id];
            origin[id] = i;
        }
    }
    std::vector<std::array<int, 3>> result;
    for (int id = 0; id < int(count.size()); ++id) {
        const int i = origin[id];
        if (count[id] == 1 && ordinary_land(m, i)) result.push_back({id, i, m.can_settle(i)});
    }
    return result;
}
namespace {
// 两个三格榜共用同一排序：粮锤降序、地块编号升序。传入的格子必须互异。
void offer_tile(std::array<int, 3> &tiles, int i, const std::vector<Cell> &cells) {
    for (auto &slot : tiles) {
        if (slot < 0) {
            slot = i;
            break;
        }
        const int delta = cells[i].food_production - cells[slot].food_production;
        if (delta > 0 || (!delta && i < slot)) std::swap(i, slot);
    }
}
} // 匿名命名空间

void Peak::offer(int v, Position where, bool minimize) {
    if (value < 0 || (minimize ? v < value : v > value)) {
        value = v;
        ties = 1;
        pos = where;
    } else if (v == value) {
        ++ties;
        pos = std::min(pos, where);
    }
}
Geography geography(const Engine &e, const Map &m, bool pairs, bool benefits) {
    Geography result;
    result.nearby.resize(m.count());
    const auto rings = e.neighborhoods();
    for (const auto &w : m.wonders) {
        auto &info = result.wonders.emplace_back(w.id, std::ranges::min(w.tiles()));
        // 多占格奇观可能从两侧接触同一格。先数接触边，再按规则计算一次净增量。
        std::array<int, 24> adjacent{};
        int n = 0;
        if (benefits) {
            for (int tile : w.tiles())
                for (int i = 0; i < 36; ++i) {
                    int j = rings[tile][i];
                    if (j >= m.count()) continue;
                    result.nearby[j] = 1;
                    if (i < 6 && ordinary_land(m, j)) adjacent[n++] = j;
                }
            std::sort(adjacent.begin(), adjacent.begin() + n);
            for (int a = 0, b; a < n; a = b) {
                int j = adjacent[a];
                b = a + 1;
                while (b < n && adjacent[b] == j) ++b;
                auto bonus = wonder_bonus(w.id, m.biome[j], m.elevation[j], b - a);
                if (bonus != TileYield{}) info.benefits.push_back({j, b - a, bonus});
            }
        }
        if (!pairs) continue;
        for (const auto &other : m.wonders) {
            if (other.id <= w.id) continue;
            Position p{m.count(), -1, -1, -1};
            for (int a : w.tiles())
                for (int b : other.tiles())
                    p = std::min(p, Position{m.distance(a, b), std::min(a, b), std::max(a, b), -1});
            result.pairs.push_back(p);
        }
    }
    return result;
}
Metrics Analyzer::analyze(const Engine &e, const Map &m, const Geography &g, bool histogram,
                          std::vector<Site> *trace) {
    if (m.resource.empty()) throw std::logic_error("探索需要天然资源终点");
    cells.assign(m.count(), {});
    TileYield delta{};
    // 与正式筛选一致：先数全球所有产地（包括水上），再判断孤品本身的陆地资格。
    std::array<int, 55> world{}, origin{};
    for (int i = 0; i < m.count(); ++i) {
        const int id = m.resource[i];
        const auto group = resource_group(id);
        if (group == 'L') {
            ++world[id];
            origin[id] = i;
        }
        if (!m.land[i]) continue;
        auto &c = cells[i];
        c.luxury = group == 'L';
        if (!ordinary_land(m, i)) continue;
        auto t = e.tile_info(i);
        c.center = t.settle;
        c.wood_hill = m.elevation[i] == 1 && (m.feature[i] == 5 || m.feature[i] == 6);
        c.visible = t.yields(m.resource[i], true);
        c.food_production = c.visible[0] + c.visible[1];
        if (group == 'S') {
            auto all = t.yields(m.resource[i]);
            for (int k = 0; k < 6; ++k) delta[k] += all[k] - c.visible[k];
        }
    }
    // 只从孤品向周围 36 格反向累加，复用原有环表的横向接缝和极地哨兵。
    const auto rings = e.neighborhoods();
    for (int id = 0; id < int(world.size()); ++id) {
        const int i = origin[id];
        if (world[id] != 1 || !ordinary_land(m, i)) continue;
        cells[i].singleton = true;
        for (int k = 0; k < 36; ++k) {
            const int j = rings[i][k];
            if (j < m.count()) ++cells[j].ring_singles;
        }
    }
    auto result = aggregate(rings, g, histogram, trace);
    for (int id = 0; id < int(world.size()); ++id) {
        const int i = origin[id];
        if (world[id] == 1 && cells[i].singleton)
            result.singles.origins.push_back({id, i, cells[i].center});
    }
    result.reveal_delta = delta;
    return result;
}
Metrics Analyzer::aggregate(std::span<const Engine::Rings> rings, const Geography &g, bool histogram,
                            std::vector<Site> *trace) const {
    Metrics m;
    if (rings.size() != cells.size() || g.nearby.size() != cells.size())
        throw std::logic_error("探索网格尺寸不符");
    if (trace) trace->assign(cells.size(), {});
    auto record = [&](int board, int v, Position pos, bool close, Peak *local = nullptr) {
        if (local) local->offer(v, pos);
        m.best[board].offer(v, pos, board == Gap);
        if (close) m.nearby[board].offer(v, pos, board == Gap);
        if (histogram) {
            auto &h = m.counts[board];
            if (int(h.size()) <= v) h.resize(v + 1);
            ++h[v];
        }
    };
    m.by_wonder.reserve(g.wonders.size());
    for (const auto &w : g.wonders) {
        auto &local = m.by_wonder.emplace_back();
        if (w.benefits.empty()) continue;
        int wooded = 0;
        std::array<int, 3> tiles{-1, -1, -1};
        for (const auto &t : w.benefits) {
            // visible 已含地貌、开局可见资源和全部奇观加成；bonus 只做归因，不能再加。
            const auto &c = cells[t.tile];
            const Position pos{t.tile, w.id, -1, -1};
            record(WonderTotal, std::accumulate(c.visible.begin(), c.visible.end(), 0), pos, true,
                   &local.total);
            record(WonderFoodProduction, c.food_production, pos, true, &local.food);
            wooded += c.wood_hill;
            offer_tile(tiles, t.tile, cells);
        }
        record(Wood, wooded, {w.tile, w.id, -1, -1}, true, &local.wood);
        if (tiles[2] >= 0) {
            int score = 0;
            for (int j : tiles) score += cells[j].food_production;
            record(WonderThree, score, {tiles[0], w.id, tiles[1], tiles[2]}, true, &local.three);
        }
    }
    for (const auto &p : g.pairs) record(Gap, p[0], {p[1], p[2], -1, -1}, true);
    const int n = int(cells.size());
    for (int i = 0; i < n; ++i) {
        const auto &cell = cells[i];
        const bool near = g.nearby[i];
        if (cell.food_production >= 0) {
            ++m.usable;
            int total = 0;
            for (int k = 0; k < 6; ++k) {
                record(Food + k, cell.visible[k], {i, -1, -1, -1}, near);
                total += cell.visible[k];
            }
            record(Total, total, {i, -1, -1, -1}, near);
        }
        if (!cell.center) continue;
        ++m.centers;
        Site s;
        // 前 18 个邻位同时算工作格和奢侈品，稳定排序为粮锤降序、编号升序。
        for (int k = 0; k < 36; ++k) {
            int j = rings[i][k];
            if (j >= n) continue;
            s.luxury += cells[j].luxury;
            if (k >= 18 || cells[j].food_production < 0) continue;
            offer_tile(s.tiles, j, cells);
        }
        const int local = cell.ring_singles + cell.singleton;
        m.singles.ring.offer(cell.ring_singles, {i, -1, -1, -1});
        m.singles.local.offer(local, {i, -1, -1, -1});
        record(Luxury, s.luxury, {i, -1, -1, -1}, near);
        if (s.tiles[2] >= 0) {
            ++m.triples;
            s.score = 0;
            for (int j : s.tiles) s.score += cells[j].food_production;
            const Position pos{i, s.tiles[0], s.tiles[1], s.tiles[2]};
            record(BestThree, s.score, pos, near);
            record(Mix0 + std::min(3, s.luxury), s.score, pos, near);
            m.joint[s.luxury].offer(s.score, pos);
            m.singles.joint[local].offer(s.score, pos);
            if (cell.singleton) m.singles.direct.offer(s.score, pos);
        }
        if (trace) (*trace)[i] = s;
    }
    return m;
}
// 校验代表格时使用几何距离，而不再用快速环表。缺失、零值与并列须能区分。
void Analyzer::verify(const Map &m, const Geography &geo, const Metrics &r) const {
    auto require = [](bool v, const char *msg) {
        if (!v) throw std::logic_error(msg);
    };
    int eligible = 0, affected = 0, three = 0;
    for (const auto &w : geo.wonders) {
        eligible += !w.benefits.empty();
        affected += int(w.benefits.size());
        three += w.benefits.size() >= 3;
        const auto *source = m.find(w.id);
        require(source != nullptr, "奇观编号异常");
        int previous = -1;
        for (const auto &t : w.benefits) {
            int i = t.tile;
            require(i > previous && i < m.count() && cells[i].food_production >= 0, "受益格重复或不可用");
            previous = i;
            int contacts = 0;
            for (int j : source->tiles()) contacts += m.distance(i, j) == 1;
            require(t.contacts == contacts && t.bonus != TileYield{} &&
                        t.bonus == wonder_bonus(w.id, m.biome[i], m.elevation[i], contacts),
                    "奇观邻接次数或增量异常");
            for (int k = 0; k < 6; ++k) require(t.bonus[k] <= cells[i].visible[k], "奇观增量超过实际产出");
        }
    }
    const auto &singles = r.singles;
    auto check_singles = [&](const Peak &peak, int minimum, int expected) {
        if (peak.value < 0) return;
        const int center = peak.pos[0];
        require(center >= 0 && center < m.count() && cells[center].center, "孤品代表城址无效");
        int seen = 0;
        for (const auto &[id, tile, settle] : singles.origins) {
            const int d = m.distance(center, tile);
            seen += d >= minimum && d <= 3;
        }
        require(seen == expected, "孤品环数或中心格误计");
    };
    require((singles.local.value >= 0) == (r.centers > 0) && (singles.ring.value >= 0) == (r.centers > 0),
            "孤品候选分母错误");
    check_singles(singles.ring, 1, singles.ring.value);
    check_singles(singles.local, 0, singles.local.value);
    if (singles.direct.value >= 0) require(cells[singles.direct.pos[0]].singleton, "孤品坐城错位");
    for (int n = 0; n < int(singles.joint.size()); ++n) check_singles(singles.joint[n], 0, n);
    int mixed = 0;
    for (int b = 0; b < Boards; ++b) {
        const auto &h = r.counts[b];
        const int count = std::accumulate(h.begin(), h.end(), 0);
        if (b >= Mix0 && b <= Mix3)
            mixed += count;
        else
            require(count == (b == Wood          ? eligible
                              : b == WonderThree ? three
                              : b >= WonderTotal ? affected
                              : b == Gap         ? int(geo.pairs.size())
                              : b == Luxury      ? r.centers
                              : b == BestThree   ? r.triples
                                                 : r.usable),
                    "候选分母错误");
        const auto &p = r.best[b];
        require((p.value < 0) == (count == 0), "空榜与有效值冲突");
        if (!count) continue;
        const int expected =
            b == Gap ? int(std::find_if(h.begin(), h.end(), [](int n) { return n > 0; }) - h.begin())
                     : int(h.size()) - 1;
        require(p.value == expected && p.ties == h[expected], "极值或并列数量错误");
        const auto [i, a, c, d] = p.pos;
        require(i >= 0 && i < m.count(), "代表格越界");
        if (b == Gap)
            require(a >= 0 && a < m.count() && m.wonder[a] && m.wonder[i] && m.wonder[i] != m.wonder[a] &&
                        m.distance(i, a) == p.value,
                    "奇观间距异常");
        else if (b == Wood || b >= WonderTotal) {
            const auto *w = m.find(a);
            require(w != nullptr, "受益格对应的奇观不存在");
            auto benefits = [&](int j) {
                if (j < 0 || j >= m.count() || !ordinary_land(m, j)) return false;
                int contacts = 0;
                for (int tile : w->tiles()) contacts += m.distance(j, tile) == 1;
                return wonder_bonus(a, m.biome[j], m.elevation[j], contacts) != TileYield{};
            };
            if (b == Wood) {
                int wooded = 0;
                for (int j = 0; j < m.count(); ++j)
                    if (cells[j].wood_hill && benefits(j)) ++wooded;
                require(m.wonder[i] == a && wooded == p.value, "受益林丘数异常");
            } else if (b == WonderThree) {
                require(i != c && i != d && c != d && benefits(i) && benefits(c) && benefits(d) &&
                            cells[i].food_production + cells[c].food_production +
                                    cells[d].food_production ==
                                p.value,
                        "奇观三格粮锤异常");
            } else {
                const auto &y = cells[i].visible;
                require(benefits(i) && p.value == (b == WonderTotal ? std::accumulate(y.begin(), y.end(), 0)
                                                                    : y[0] + y[1]),
                        "奇观受益单格产出异常");
            }
        } else if (b <= Total) {
            const auto &y = cells[i].visible;
            require(cells[i].food_production >= 0 &&
                        p.value == (b == Total ? std::accumulate(y.begin(), y.end(), 0) : y[b - Food]),
                    "裸产出异常");
        } else {
            require(cells[i].center, "城址不可坐城");
            if (b != Luxury) {
                require(a != c && c != d && a != d, "工作格重复");
                int sum = 0;
                for (int j : {a, c, d}) {
                    require(j >= 0 && j < m.count() && j != i && m.distance(i, j) <= 2 &&
                                cells[j].food_production >= 0,
                            "工作格超出二环");
                    sum += cells[j].food_production;
                }
                require(sum == p.value, "三格粮锤错误");
            }
            if (b >= Luxury) {
                int lux = 0;
                for (int j = 0; j < m.count(); ++j)
                    if (cells[j].luxury && j != i && m.distance(i, j) <= 3) ++lux;
                require(b == Luxury ? lux == p.value : std::min(3, lux) == b - Mix0, "城址奢侈与分档不符");
            }
        }
    }
    require(mixed == r.triples, "同址分档未覆盖全部三格城址");
}
} // 命名空间 seedlab::discovery
