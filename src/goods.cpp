#include "goods.hpp"
#include <algorithm>
#include <sstream>

namespace seedlab::cli {
bool Goods::passes(const Options &o) const {
    return lux >= o.lux && horses >= o.horses && total >= o.minimum &&
           (o.resource < 0 || counts[o.resource] >= o.required) && singletons >= o.singletons &&
           monopolies >= o.monopolies;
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
Goods measure(const Map &m, const Wonder *w, const Options &o, const StartResult &s) {
    return measure_layer(m, w, o, s.player(), s.estimated_resource.empty() ? m.resource : s.estimated_resource);
}
Goods measure_layer(const Map &m, const Wonder *w, const Options &o, int player,
                    std::span<const std::int8_t> layer) {
    Goods result;
    // 只遍历实际地块。多格奇观按最近距离去重，全图分母先于所有局部过滤。
    for (int i = 0; i < m.count(); ++i) {
        int id = layer[i];
        if (id < 0 || id == 54) continue;
        const bool is_luxury = resource_group(id) == 'L';
        const bool track = o.luxury_report && is_luxury &&
                           (o.monopoly_resource < 0 || id == o.monopoly_resource);
        if (track) ++result.luxury[id].world;
        if (m.wonder[i] || (o.natural && id != m.resource[i])) continue;
        if (!m.land[i]) {
            if (!o.water) continue;
        } else if (m.elevation[i] == 2 || m.feature[i] == 1 || m.feature[i] == 3)
            continue;
        if (w || player >= 0) {
            int d = w ? distance(m, i, *w) : m.distance(i, player);
            if (d < o.from || d > o.radius) continue;
        }
        ++result.total;
        result.lux += is_luxury;
        result.horses += id == 42;
        ++result.counts[id];
        result.added[id] += id != m.resource[i];
        if (track) {
            auto &r = result.luxury[id];
            // 每种独立估算一个坐城候选，优先选择陆地。绿洲禁止建城。
            const bool settle = m.land[i] && m.feature[i] != 8;
            if (r.tile < 0 || (settle && !r.settle)) r.tile = i;
            r.settle |= settle;
        }
    }
    if (o.luxury_report) {
        for (int id = 0; id < int(result.luxury.size()); ++id) {
            auto &r = result.luxury[id];
            if (r.tile < 0) continue;
            result.singletons += r.world == 1;
            r.possible = result.counts[id] >= monopoly_threshold(r.world) &&
                         (o.max_improvements < 0 || r.improvements() <= o.max_improvements);
            result.monopolies += r.possible;
        }
    }
    return result;
}
} // 命名空间 seedlab::cli
