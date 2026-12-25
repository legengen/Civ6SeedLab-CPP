#include "goods.hpp"
#include <algorithm>
#include <sstream>

namespace seedlab::cli {
int Goods::most_common() const {
    return int(std::max_element(counts.begin(), counts.end()) - counts.begin());
}
bool Goods::passes(const Options &o) const {
    return lux >= o.lux && horses >= o.horses && total >= o.minimum &&
           (o.resource < 0 || counts[o.resource] >= o.required) && singletons >= o.singletons &&
           monopolies >= o.monopolies && (!o.same_resource || counts[most_common()] >= o.same_resource);
}
std::string Goods::text() const {
    std::ostringstream out;
    for (int id = 0; id < int(counts.size()); ++id) {
        if (counts[id] > added[id]) out << resource_name(id) << "×" << counts[id] - added[id] << ' ';
        if (added[id]) out << resource_name(id) << "*×" << added[id] << ' ';
    }
    auto s = out.str();
    if (!s.empty()) s.pop_back();
    return s;
}
std::string Goods::luxury_text(const Map &m) const {
    std::ostringstream out;
    for (int id = 0; id < int(luxury.size()); ++id) {
        const auto &r = luxury[id];
        if (r.tile < 0 || (!r.possible && r.world != 1)) continue;
        if (out.tellp() > 0) out << " · ";
        out << resource_name(id) << ' ' << counts[id] << '/' << r.world;
        if (r.world == 1) out << " 孤品";
        if (r.settle) out << " 坐城";
        if (r.improvements()) out << (r.settle ? "+" : " ") << "改良" << r.improvements();
        if (!r.possible) out << "（超限）";
        out << " (" << r.tile % m.width << "，" << r.tile / m.width << ')';
    }
    return out.str();
}
int distance(const Map &m, int tile, const Wonder &w) {
    int d = m.count();
    for (int j : w.tiles()) d = std::min(d, m.distance(tile, j));
    return d;
}
namespace {
bool eligible(const Map &m, const Options &o, int i, int id) {
    if (m.wonder[i] || (o.natural && id != m.resource[i])) return false;
    return m.land[i] ? m.elevation[i] != 2 && m.feature[i] != 1 && m.feature[i] != 3 : o.water;
}
bool tracked(const Options &o, int id) {
    return o.luxury_report && resource_group(id) == 'L' && (o.monopoly_resource < 0 || id == o.monopoly_resource);
}
void add(Goods &g, const Map &m, int i, int id) {
    ++g.total;
    g.lux += resource_group(id) == 'L';
    g.horses += id == 42;
    ++g.counts[id];
    g.added[id] += id != m.resource[i];
    auto &r = g.luxury[id];
    if (!r.world) return;
    // 邻域枚举次序不等于全图格号次序。统一优先可坐城的格，再取最小格号。
    const bool settle = m.land[i] && m.feature[i] != 8;
    if (r.tile < 0 || settle > r.settle || (settle == r.settle && i < r.tile)) r.tile = i;
    r.settle |= settle;
}
void finish(Goods &g, const Options &o) {
    if (!o.luxury_report) return;
    for (int id = 0; id < int(g.luxury.size()); ++id) {
        auto &r = g.luxury[id];
        if (r.tile < 0) continue;
        g.singletons += r.world == 1;
        r.possible = g.counts[id] >= monopoly_threshold(r.world) &&
                     (o.max_improvements < 0 || r.improvements() <= o.max_improvements);
        g.monopolies += r.possible;
    }
}
int amount(const Goods &g, int metric) {
    if (metric == ResourceCheck::total) return g.total;
    if (metric == ResourceCheck::lux) return g.lux;
    return g.counts[metric == ResourceCheck::same ? g.most_common() : metric];
}
bool passes(const ResourceCheck &c, int value) {
    return c.upper ? value <= c.threshold : value >= c.threshold;
}
// 逐格条件必须在同一格成立。复用已过滤的资源数组，不为每个候选中心再扫描全图。
bool window_checks(const Map &m, const Engine::Rings &ring, const Options &o, std::span<const std::int8_t> ids) {
    for (const auto &c : o.checks) {
        if (c.center != CheckCenter::window) continue;
        Goods g;
        for (int k = 3 * (c.from - 1) * c.from; k < 3 * c.radius * (c.radius + 1); ++k) {
            const int i = ring[k];
            if (i < m.count() && ids[i] >= 0) add(g, m, i, ids[i]);
        }
        if (!passes(c, amount(g, c.metric))) return false;
    }
    return true;
}
} // 匿名命名空间
bool check_resources(const Map &m, const Options &o, const StartResult &s, int window, std::string &detail) {
    if (o.checks.empty()) return true;
    const auto &layer = s.estimated_resource.empty() ? m.resource : s.estimated_resource;
    Options view;
    view.natural = o.natural;
    view.water = o.water;
    std::ostringstream out;
    for (const auto &c : o.checks) {
        view.from = c.from;
        view.radius = c.radius;
        const Wonder *w = nullptr;
        int tile = -1;
        if (out.tellp() > 0) out << " · ";
        switch (c.center) {
        case CheckCenter::wonder: w = m.find(o.wonder); out << "主奇观"; break;
        case CheckCenter::second: w = m.find(o.second); out << "第二奇观"; break;
        case CheckCenter::player: tile = s.player(); out << "出生点"; break;
        case CheckCenter::window: tile = window; out << "同一格"; break;
        case CheckCenter::world: out << "全图"; break;
        }
        if (c.center != CheckCenter::world && !w && tile < 0) return false;
        const int n = amount(measure_layer(m, w, view, tile, layer), c.metric);
        if (!passes(c, n)) return false;
        if (c.radius) out << c.from << "–" << c.radius << "环";
        out << (c.metric == ResourceCheck::total ? "资源" : c.metric == ResourceCheck::lux ? "奢侈"
                 : c.metric == ResourceCheck::same ? "同种最多" : resource_name(c.metric)) << "×" << n;
    }
    detail = std::move(out).str();
    return true;
}
Goods measure(const Map &m, const Wonder *w, const Options &o, const StartResult &s) {
    return measure_layer(m, w, o, s.player(), s.estimated_resource.empty() ? m.resource : s.estimated_resource);
}
Goods measure_layer(const Map &m, const Wonder *w, const Options &o, int center,
                    std::span<const std::int8_t> layer, std::vector<int> *counted) {
    Goods result;
    // 只遍历实际地块。多格奇观按最近距离去重，全图分母先于所有局部过滤。
    for (int i = 0; i < m.count(); ++i) {
        int id = layer[i];
        if (id < 0 || id == 54) continue;
        if (tracked(o, id)) ++result.luxury[id].world;
        if (!eligible(m, o, i, id)) continue;
        if (w || center >= 0) {
            int d = w ? distance(m, i, *w) : m.distance(i, center);
            if (d < o.from || d > o.radius) continue;
        }
        add(result, m, i, id);
        if (counted) counted->push_back(i);
    }
    finish(result, o);
    return result;
}
Goods best_window(const Map &m, std::span<const Engine::Rings> rings, const Options &o, const StartResult &s) {
    // 先按实际资源层筛掉不可计入的格，全球奢侈分母仍含水上与补放。每个中心最多访问 60 个邻格。
    const auto &layer = s.estimated_resource.empty() ? m.resource : s.estimated_resource;
    Goods base, best;
    std::vector<std::int8_t> ids(m.count(), -1);
    for (int i = 0; i < m.count(); ++i) {
        const int id = layer[i];
        if (id < 0 || id == 54) continue;
        if (tracked(o, id)) ++base.luxury[id].world;
        if (eligible(m, o, i, id)) ids[i] = layer[i];
    }
    const int begin = 3 * (o.from - 1) * o.from, end = 3 * o.radius * (o.radius + 1);
    std::pair<int, int> score{-1, -1};
    for (int center = 0; center < m.count(); ++center) {
        if (o.window == WindowCenter::settle && !m.can_settle(center)) continue;
        Goods g = base;
        for (int k = begin; k < end; ++k) {
            const int i = rings[center][k];
            if (i < m.count() && ids[i] >= 0) add(g, m, i, ids[i]);
        }
        if (g.total < std::max(o.minimum, o.same_resource)) continue;
        if (o.singletons || o.monopolies) finish(g, o);
        if (!g.passes(o)) continue;
        // 所有条件先在同一个窗口过关，才比较代表格。并列按总份数、最小格号确定。
        const int primary = o.resource >= 0 ? g.counts[o.resource] : o.same_resource ? g.counts[g.most_common()]
                            : o.horses ? g.horses : o.lux ? g.lux : g.total;
        if (std::pair{primary, g.total} <= score) continue;
        if (!o.checks.empty() && !window_checks(m, rings[center], o, ids)) continue;
        score = {primary, g.total};
        best = g;
        best.center = center;
    }
    if (!o.singletons && !o.monopolies) finish(best, o);
    return best;
}
} // 命名空间 seedlab::cli
