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
} // 匿名命名空间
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
        score = {primary, g.total};
        best = g;
        best.center = center;
    }
    if (!o.singletons && !o.monopolies) finish(best, o);
    return best;
}
} // 命名空间 seedlab::cli
