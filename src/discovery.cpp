#include "discovery.hpp"
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace seedlab::discovery {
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
Geography geography(const Engine &e, const Map &m) {
    Geography result;
    result.nearby.resize(m.count());
    const auto rings = e.neighborhoods();
    for (const auto &w : m.wonders) {
        result.wonders.push_back({w.id, std::ranges::min(w.tiles()), e.rim(w)});
        for (int tile : w.tiles())
            for (int i = 0; i < 36; ++i) {
                int j = rings[tile][i];
                if (j < m.count()) result.nearby[j] = 1;
            }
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
    for (int i = 0; i < m.count(); ++i) {
        if (!m.land[i]) continue;
        auto &c = cells[i];
        const auto group = resource_group(m.resource[i]);
        c.luxury = group == 'L';
        if (m.elevation[i] == 2 || m.wonder[i] || m.feature[i] == 1 || m.feature[i] == 3) continue;
        auto t = e.tile_info(i);
        c.center = t.settle;
        c.visible = t.yields(m.resource[i], true);
        c.food_production = c.visible[0] + c.visible[1];
        if (group == 'S') {
            auto all = t.yields(m.resource[i]);
            for (int k = 0; k < 6; ++k) delta[k] += all[k] - c.visible[k];
        }
    }
    auto result = aggregate(e.neighborhoods(), g, histogram, trace);
    result.reveal_delta = delta;
    return result;
}
Metrics Analyzer::aggregate(std::span<const Engine::Rings> rings, const Geography &g, bool histogram,
                            std::vector<Site> *trace) const {
    Metrics m;
    if (rings.size() != cells.size() || g.nearby.size() != cells.size())
        throw std::logic_error("探索网格尺寸不符");
    if (trace) trace->assign(cells.size(), {});
    auto record = [&](int board, int v, Position pos, bool close) {
        m.best[board].offer(v, pos, board == Gap);
        if (close) m.nearby[board].offer(v, pos, board == Gap);
        if (histogram) {
            auto &h = m.counts[board];
            if (int(h.size()) <= v) h.resize(v + 1);
            ++h[v];
        }
    };
    for (const auto &w : g.wonders) record(Wood, w.rim.wood_hills, {w.tile, w.id, -1, -1}, true);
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
            for (auto &slot : s.tiles) {
                if (slot < 0) {
                    slot = j;
                    break;
                }
                const int delta = cells[j].food_production - cells[slot].food_production;
                if (delta > 0 || (!delta && j < slot)) std::swap(j, slot);
            }
        }
        record(Luxury, s.luxury, {i, -1, -1, -1}, near);
        if (s.tiles[2] >= 0) {
            ++m.triples;
            s.score = 0;
            for (int j : s.tiles) s.score += cells[j].food_production;
            const Position pos{i, s.tiles[0], s.tiles[1], s.tiles[2]};
            record(BestThree, s.score, pos, near);
            record(Mix0 + std::min(3, s.luxury), s.score, pos, near);
            m.joint[s.luxury].offer(s.score, pos);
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
    int mixed = 0;
    for (int b = 0; b < Boards; ++b) {
        const auto &h = r.counts[b];
        const int count = std::accumulate(h.begin(), h.end(), 0);
        if (b >= Mix0)
            mixed += count;
        else
            require(count == (b == Wood        ? int(geo.wonders.size())
                              : b == Gap       ? int(geo.pairs.size())
                              : b == Luxury    ? r.centers
                              : b == BestThree ? r.triples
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
        else if (b == Wood) {
            const auto *w = m.find(a);
            require(w && m.wonder[i] == a, "山脚位置异常");
            int wooded = 0;
            for (int j = 0; j < m.count(); ++j) {
                if (m.elevation[j] != 1 || (m.feature[j] != 5 && m.feature[j] != 6) || m.wonder[j] ||
                    !m.land[j])
                    continue;
                for (int tile : w->tiles())
                    if (m.distance(j, tile) == 1) {
                        ++wooded;
                        break;
                    }
            }
            require(wooded == p.value, "林丘数异常");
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
