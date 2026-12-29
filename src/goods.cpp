#include "goods.hpp"
#include <algorithm>
#include <bit>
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
bool eligible(const Map &m, Surface surface, bool natural, int i, int id) {
    if (m.wonder[i] || (natural && id != m.resource[i])) return false;
    if (!m.land[i]) return surface != Surface::land;
    return surface != Surface::water && m.elevation[i] != 2 && m.feature[i] != 1 && m.feature[i] != 3;
}
bool eligible(const Map &m, const Options &o, int i, int id) {
    return eligible(m, o.water ? Surface::all : Surface::land, o.natural, i, id);
}
bool tracked(const Options &o, int id) {
    return o.luxury_report && resource_group(id) == 'L' && (o.monopoly_resource < 0 || id == o.monopoly_resource);
}
bool can_claim(const Map &m, int i) { return m.land[i] && m.feature[i] != 8; }
bool possible(int local, const Luxury &r, int budget) {
    return r.world > 0 && local >= monopoly_threshold(r.world) && (budget < 0 || r.improvements() <= budget);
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
    const bool settle = can_claim(m, i);
    if (r.tile < 0 || settle > r.settle || (settle == r.settle && i < r.tile)) r.tile = i;
    r.settle |= settle;
}
void finish(Goods &g, const Options &o) {
    if (!o.luxury_report) return;
    for (int id = 0; id < int(g.luxury.size()); ++id) {
        auto &r = g.luxury[id];
        if (r.tile < 0) continue;
        g.singletons += r.world == 1;
        r.possible = possible(g.counts[id], r, o.max_improvements);
        g.monopolies += r.possible;
    }
}
// 同一范围只枚举一次。孤品和垄断共用全图分母，水陆和“仅天然”只过滤局部分子。
using Counts = std::array<int, 55>;
using Mask = std::uint64_t;
constexpr Mask bit(int id) { return Mask{1} << id; }
struct Market {
    Counts world{};
    Mask types{};
    void prepare(std::span<const std::int8_t> layer, const Goods *display) {
        // 普通明细已含完整分母时直接复用。限定品种的旧明细不可拿来判断其它品种。
        if (display) {
            for (int id = 0; id < int(world.size()); ++id) world[id] = display->luxury[id].world;
        } else {
            for (int id : layer) if (id >= 0 && id < int(world.size())) ++world[id];
        }
        for (int id = 0; id < int(world.size()); ++id)
            if (world[id] && resource_group(id) == 'L') types |= bit(id);
    }
    Mask settle(const Goods &g) const {
        Mask mask = 0;
        for (auto bits = types; bits; bits &= bits - 1) {
            const int id = std::countr_zero(bits);
            if (g.luxury[id].settle) mask |= bit(id);
        }
        return mask;
    }
    CheckValue amount(const ResourceCheck &c, const Counts &counts, Mask settle) const {
        Mask selected = c.luxury_id < 0 ? types : types & bit(c.luxury_id), kinds = 0;
        for (; selected; selected &= selected - 1) {
            const int id = std::countr_zero(selected);
            if (!counts[id]) continue;
            const Luxury r{world[id], -1, bool(settle & bit(id))};
            if (c.metric == ResourceCheck::singletons ? r.world == 1 : possible(counts[id], r, c.improvements))
                kinds |= bit(id);
        }
        return {std::popcount(kinds), -1, kinds};
    }
};
CheckValue amount(const Counts &counts, int metric) {
    if (metric >= 0) return {counts[metric]};
    if (metric == ResourceCheck::same) {
        const auto best = std::max_element(counts.begin(), counts.end());
        return {*best, *best ? int(best - counts.begin()) : -1};
    }
    const char type = metric == ResourceCheck::lux ? 'L' : metric == ResourceCheck::strategic ? 'S' : 'B';
    int n = 0;
    for (int id = 0; id < int(counts.size()); ++id)
        if (counts[id] && (metric == ResourceCheck::total || resource_group(id) == type)) n += counts[id];
    return {n};
}
bool same_range(const CheckRange &r, const Options &o) {
    const auto center = o.local_window() ? CheckCenter::window : o.whole_map() ? CheckCenter::world
                        : o.around_start ? CheckCenter::player : CheckCenter::wonder;
    return r.center == center && (center == CheckCenter::world || (r.from == o.from && r.radius == o.radius)) &&
           r.surface == (o.water ? Surface::all : Surface::land) && r.natural == o.natural;
}
bool matches(const Options &o, const CheckGroup &group, const Counts &counts, CheckValues *values,
             const Market &market, Mask settle, bool lux_only = false) {
    for (auto index : group.indices) {
        const auto &c = o.checks[index];
        if (lux_only && !c.luxury()) continue;
        const auto value = c.rare() ? market.amount(c, counts, settle) : amount(counts, c.metric);
        if (!c.accepts(value.count)) return false;
        if (values) (*values)[index] = value;
    }
    return true;
}
bool matches_land(const Options &o, const CheckGroup &group, const Rim &land, CheckValues &values) {
    for (auto index : group.indices) {
        const auto &c = o.checks[index];
        const int n = c.terrain_metric().count(land);
        if (!c.accepts(n)) return false;
        values[index].count = n;
    }
    return true;
}
Rim nearby_land(const Map &m, const Engine::Rings &ring, const CheckRange &r) {
    Rim result;
    for (int k = 3 * (r.from - 1) * r.from; k < 3 * r.radius * (r.radius + 1); ++k)
        if (ring[k] < m.count()) result.add_land(m, ring[k]);
    return result;
}
// 多格奇观以最近占格为准。每个物理格只枚举一次，环绕和非环绕地图共用原距离函数。
Rim range_land(const Map &m, const CheckRange &r, const Wonder *w, int tile = -1) {
    Rim result;
    for (int i = 0; i < m.count(); ++i) {
        if (r.center != CheckCenter::world) {
            const int d = w ? distance(m, i, *w) : m.distance(i, tile);
            if (d < r.from || d > r.radius) continue;
        }
        result.add_land(m, i);
    }
    return result;
}
// 逐格条件绑定同一候选格。不能用展示口径预先滤掉水域或补放，否则其它行会漏算。
bool window_checks(const Map &m, const Engine::Rings &ring, const Options &o, std::span<const std::int8_t> layer,
                   const Goods &display, const Market &market, CheckValues &values) {
    for (const auto &group : o.check_groups) {
        const auto &r = group.range;
        if (r.center != CheckCenter::window) continue;
        if (group.terrain) {
            if (!matches_land(o, group, nearby_land(m, ring, r), values)) return false;
            continue;
        }
        if (same_range(r, o) && (!group.rare || o.monopoly_resource < 0)) {
            if (!matches(o, group, display.counts, &values, market, group.rare ? market.settle(display) : 0)) return false;
            continue;
        }
        Counts counts{};
        Mask settle = 0;
        for (int k = 3 * (r.from - 1) * r.from; k < 3 * r.radius * (r.radius + 1); ++k) {
            const int i = ring[k];
            if (i >= m.count()) continue;
            const int id = layer[i];
            if (id < 0 || id == 54 || !eligible(m, r.surface, r.natural, i, id)) continue;
            ++counts[id];
            if (group.rare && can_claim(m, i)) settle |= bit(id);
        }
        if (!matches(o, group, counts, &values, market, settle)) return false;
    }
    return true;
}
bool evaluate_groups(const Map &m, const Options &o, const StartResult &s, const Goods *display, CheckValues *values,
                     std::span<const Engine::Rings> rings = {}) {
    const bool lux_only = !values;
    const auto &layer = s.estimated_resource.empty() ? m.resource : s.estimated_resource;
    Market market;
    if (o.has_rare_check && std::ranges::any_of(o.check_groups, [](const CheckGroup &g) {
            return g.rare && g.range.center != CheckCenter::window;
        }))
        market.prepare(std::span(layer).first(m.count()), !o.local_window() && o.monopoly_resource < 0 ? display : nullptr);
    for (const auto &group : o.check_groups) {
        const auto &r = group.range;
        if (group.terrain) {
            if (values && r.center == CheckCenter::player) {
                if (s.player() < 0) return false;
                const auto land = r.radius <= 4 ? nearby_land(m, rings[s.player()], r)
                                                : range_land(m, r, nullptr, s.player());
                if (!matches_land(o, group, land, *values)) return false;
            }
            continue;
        }
        if (lux_only && std::none_of(group.indices.begin(), group.indices.end(),
                                     [&](unsigned i) { return o.checks[i].luxury(); })) continue;
        const Wonder *w = nullptr;
        int tile = -1;
        switch (r.center) {
        case CheckCenter::wonder: w = m.find(o.wonder); break;
        case CheckCenter::second: w = m.find(o.second); break;
        case CheckCenter::player: tile = s.player(); break;
        case CheckCenter::window: continue;
        case CheckCenter::world: break;
        }
        if (r.center != CheckCenter::world && !w && tile < 0) return false;
        if (display && same_range(r, o) && (!group.rare || o.monopoly_resource < 0)) {
            if (!matches(o, group, display->counts, values, market, group.rare ? market.settle(*display) : 0, lux_only)) return false;
            continue;
        }
        Counts counts{};
        Mask settle = 0;
        for (int i = 0; i < m.count(); ++i) {
            const int id = layer[i];
            if (id < 0 || id == 54 || !eligible(m, r.surface, r.natural, i, id)) continue;
            if (w || tile >= 0) {
                const int d = w ? distance(m, i, *w) : m.distance(i, tile);
                if (d < r.from || d > r.radius) continue;
            }
            ++counts[id];
            if (group.rare && can_claim(m, i)) settle |= bit(id);
        }
        if (!matches(o, group, counts, values, market, settle, lux_only)) return false;
    }
    return true;
}
std::string_view metric_name(int metric) {
    switch (metric) {
    case ResourceCheck::total: return "资源";
    case ResourceCheck::lux: return "奢侈";
    case ResourceCheck::same: return "同种最多";
    case ResourceCheck::strategic: return "战略资源";
    case ResourceCheck::bonus: return "加成资源";
    case ResourceCheck::singletons: return "孤品";
    case ResourceCheck::monopolies: return "可垄断";
    default: return resource_name(metric);
    }
}
} // 匿名命名空间
// 共享地图的所有方案在资源、开局预测之前读取固定地形，反查的各组配座复用实测值。
bool check_fixed_terrain(const Engine &engine, const Map &m, const Options &o, const Rim &main, CheckValues &values) {
    for (const auto &group : o.check_groups) {
        const auto &r = group.range;
        if (!group.terrain || r.center == CheckCenter::window || r.center == CheckCenter::player) continue;
        const auto *w = r.center == CheckCenter::world ? nullptr : m.find(r.center == CheckCenter::wonder ? o.wonder : o.second);
        if (!w && r.center != CheckCenter::world) return false;
        const auto land = w && r.radius == 1 ? (r.center == CheckCenter::wonder ? main : engine.rim(*w))
                                             : range_land(m, r, w);
        if (!matches_land(o, group, land, values)) return false;
    }
    return true;
}
bool check_luxuries(const Map &m, const Options &o) {
    return evaluate_groups(m, o, {}, nullptr, nullptr);
}
bool check_resources(const Engine &engine, const Map &m, const Options &o, const StartResult &s,
                     const Wonder *w, const CheckValues &fixed, Goods &display, std::string &detail) {
    // 先判固定中心，再做更昂贵的逐格搜索。反查与找图走同一路径，不重复扫描命中格。
    if (!o.local_window()) {
        display = measure(m, o.around_start ? nullptr : w, o, s);
        if (!display.passes(o)) return false;
    }
    CheckValues values = fixed;
    if (!o.checks.empty() && !evaluate_groups(m, o, s, &display, &values, engine.neighborhoods())) return false;
    if (o.local_window()) {
        display = best_window(m, engine.neighborhoods(), o, s, &values);
        if (display.center < 0) return false;
    }
    if (!o.checks.empty()) detail = describe_checks(o, values);
    return true;
}
std::string describe_checks(const Options &o, const CheckValues &values) {
    std::ostringstream out;
    for (unsigned i = 0; i < o.checks.size(); ++i) {
        const auto &c = o.checks[i];
        const auto &r = c.range;
        if (i) out << " · ";
        switch (r.center) {
        case CheckCenter::wonder: out << "主奇观"; break;
        case CheckCenter::second: out << "第二奇观"; break;
        case CheckCenter::player: out << "出生点"; break;
        case CheckCenter::window: out << "同一格"; break;
        case CheckCenter::world: out << "全图"; break;
        }
        if (o.explicit_checks) out << ' ';
        if (r.radius) out << r.from << "–" << r.radius << (o.explicit_checks ? " 环 " : "环");
        if (c.terrain()) {
            out << c.terrain_metric().name << "×" << values[i].count << "格";
            continue;
        }
        out << metric_name(c.metric);
        if (o.explicit_checks && values[i].kind >= 0) out << "：" << resource_name(values[i].kind);
        if (c.luxury_id >= 0) out << "：" << resource_name(c.luxury_id);
        out << "×" << values[i].count;
        if (c.rare()) out << "种";
        if (o.explicit_checks) {
            out << "（" << (r.surface == Surface::land ? "陆地" : r.surface == Surface::water ? "水域" : "海陆");
            if (o.with_starts()) out << (r.natural ? "，仅天然" : "，含补放");
            if (c.metric == ResourceCheck::monopolies) {
                if (c.improvements < 0) out << "，不限改良";
                else if (!c.improvements) out << "，仅坐城";
                else out << "，每种改良≤" << c.improvements << "处";
            }
            if (c.luxury_id < 0) {
                for (auto bits = values[i].kinds; bits; bits &= bits - 1)
                    out << (bits == values[i].kinds ? "；" : "、") << resource_name(std::countr_zero(bits));
            }
            out << "）";
        }
    }
    return std::move(out).str();
}
Goods measure(const Map &m, const Wonder *w, const Options &o, const StartResult &s) {
    return measure_layer(m, w, o, s.player(), s.estimated_resource.empty() ? m.resource : s.estimated_resource);
}
Goods measure_window(const Map &m, const Engine::Rings &ring, const Options &o, std::span<const int> world) {
    Goods g;
    const int end = 3 * o.radius * (o.radius + 1);
    for (int k = 3 * (o.from - 1) * o.from; k < end; ++k) {
        const int i = ring[k];
        if (i >= m.count()) continue;
        const int id = m.resource[i];
        if (id < 0 || id == 54 || !eligible(m, o, i, id)) continue;
        if (tracked(o, id)) g.luxury[id].world = world[id];
        add(g, m, i, id);
    }
    finish(g, o);
    return g;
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
Goods best_window(const Map &m, std::span<const Engine::Rings> rings, const Options &o, const StartResult &s,
                  CheckValues *values) {
    // 仅按明细口径准备缓存，独立条件仍可读取完整层。全球奢侈分母含水上与补放。
    const auto &layer = s.estimated_resource.empty() ? m.resource : s.estimated_resource;
    Goods base, best;
    std::vector<std::int8_t> ids(m.count(), -1);
    for (int i = 0; i < m.count(); ++i) {
        const int id = layer[i];
        if (id < 0 || id == 54) continue;
        if (tracked(o, id)) ++base.luxury[id].world;
        if (eligible(m, o, i, id)) ids[i] = layer[i];
    }
    Market market;
    if (o.has_rare_check) market.prepare(std::span(layer).first(m.count()), o.monopoly_resource < 0 ? &base : nullptr);
    const int begin = 3 * (o.from - 1) * o.from, end = 3 * o.radius * (o.radius + 1);
    // 固定中心已算完，每次通过时所有逐格项都已重写。失败候选的部分值不会覆盖最佳格。
    CheckValues trial = values ? *values : CheckValues{};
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
        if (!o.checks.empty()) {
            if (!window_checks(m, rings[center], o, layer, g, market, trial)) continue;
            if (values) *values = trial;
        }
        score = {primary, g.total};
        best = g;
        best.center = center;
    }
    if (!o.singletons && !o.monopolies) finish(best, o);
    return best;
}
} // 命名空间 seedlab::cli
