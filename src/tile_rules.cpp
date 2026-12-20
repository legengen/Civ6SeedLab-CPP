#include "options.hpp"
#include "rules.hpp"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace seedlab::cli::rules {
Property property(const Options &o, std::string_view key, bool &boolean) {
    using enum Attribute;
    const std::string_view original = key;
    auto error = [&] {
        return std::invalid_argument("未知或不适用的地块字段「" + std::string(original) + "」");
    };
    boolean = false;
    if (key == "X") return {x};
    if (key == "Y") return {y};
    if (key == "出生距离") {
        if (!o.with_starts()) throw error();
        return {distance, 0, Layer::original, Stage::start};
    }
    if (key == "主奇观邻接数" || key == "第二奇观邻接数" || key == "奇观邻接数") {
        const int id = key == "主奇观邻接数" ? o.wonder : key == "第二奇观邻接数" ? o.second : 0;
        if (!id && key != "奇观邻接数") throw error();
        return {adjacent, id, Layer::original, Stage::natural};
    }
    boolean = true;
    constexpr std::pair<std::string_view, Attribute> flags[] = {
        {"陆地", land},    {"丘陵", hill},     {"森林或雨林", trees}, {"林丘", wooded_hill},
        {"淡水", fresh},   {"沿河", river},    {"河流", river},       {"沿海", coast},
        {"临湖", by_lake}, {"可坐城", settle}, {"湖泊", lake}};
    for (auto [name, attr] : flags)
        if (name == key) return {attr, 0, Layer::original, Stage::natural};
    constexpr std::string_view biomes[] = {"海洋", "海岸", "草原", "平原", "沙漠", "冻土", "雪地"};
    constexpr std::string_view features[] = {"无地貌", "火山", "泛滥平原", "冰",   "沼泽",
                                             "雨林",   "森林", "礁石",     "绿洲", "地热裂缝"};
    for (int j = 0; j < int(std::size(biomes)); ++j)
        if (key == biomes[j]) return {biome, j, Layer::original, Stage::natural};
    for (int j = 0; j < int(std::size(features)); ++j)
        if (key == features[j]) return {feature, j, Layer::original, Stage::natural};
    auto strip = [&](std::string_view prefix) {
        if (!key.starts_with(prefix)) return false;
        key.remove_prefix(prefix.size());
        return true;
    };
    Layer layer = o.with_starts() ? Layer::final : Layer::original;
    if (strip("原始"))
        layer = Layer::original;
    else if (strip("天然"))
        layer = o.with_starts() ? Layer::retained : Layer::original;
    else if (strip("开局") && !o.with_starts())
        throw error();
    Stage stage = layer == Layer::original ? Stage::natural : Stage::start;
    bool visible = strip("可见");
    if (!visible) {
        if (key == "奢侈" || key == "奢侈资源") return {luxury, 0, layer, stage};
        if (key == "战略资源") return {strategic, 0, layer, stage};
        if (key == "加成资源") return {bonus, 0, layer, stage};
        if (key == "有资源") return {has_resource, 0, layer, stage};
        for (int j = 0; j < 54; ++j)
            if (!key.empty() && key == resource_name(j)) return {resource, j, layer, stage};
    }
    boolean = false;
    constexpr std::string_view names[] = {"粮食", "生产力", "金币",   "科技",
                                          "文化", "信仰",   "总产出", "粮锤"};
    for (int j = 0; j < int(std::size(names)); ++j)
        if (key == names[j]) return {yield, j, layer, stage, visible};
    throw error();
}

Session::Value Session::attribute(Cursor &cursor, const Property &p) {
    using enum Attribute;
    const int i = cursor.tile;
    auto info = [&]() -> const TileInfo & {
        if (!cursor.info) cursor.info = engine.tile_info(i);
        return *cursor.info;
    };
    auto id = [&] {
        if (p.layer == Layer::original) return int(map.resource[i]);
        int r = start->estimated_resource[i];
        return p.layer == Layer::retained && r != map.resource[i] ? -1 : r;
    };
    auto read = [&]() -> int {
        switch (p.type) {
        case x:
            return i % map.width;
        case y:
            return i / map.width;
        case distance:
            return map.distance(i, start->player());
        case adjacent: {
            auto &n = info().neighbors;
            return p.arg ? int(std::count(n.begin(), n.end(), p.arg))
                         : 6 - int(std::count(n.begin(), n.end(), 0));
        }
        case land:
            return map.land[i];
        case lake:
            return map.lake[i];
        case river:
            return map.wet[i] != 0;
        case coast:
        case by_lake: {
            // 海岸条件通常是第一道过滤。只看六邻，不为未入选城址计算六项产出。
            if (!program.sites || cursor.info) return p.type == coast ? info().coastal : info().by_lake;
            if (!map.land[i]) return false;
            const auto &ring = engine.neighborhoods()[i];
            for (int k = 0; k < 6; ++k) {
                const int j = ring[k];
                if (j<map.count() && !map.land[j] && bool(map.lake[j])==(p.type==by_lake)) return true;
            }
            return false;
        }
        case fresh:
            return cursor.info ? cursor.info->fresh : engine.fresh_water(i);
        case settle:
            return map.can_settle(i);
        case biome:
            return map.biome[i] == p.arg && (p.arg != 1 || !map.lake[i]);
        case feature:
            return map.feature[i] == p.arg;
        case hill:
            return map.elevation[i] == 1;
        case trees:
            return map.feature[i] == 5 || map.feature[i] == 6;
        case wooded_hill:
            return map.elevation[i] == 1 && (map.feature[i] == 5 || map.feature[i] == 6);
        case luxury:
            return resource_group(id()) == 'L';
        case strategic:
            return resource_group(id()) == 'S';
        case bonus:
            return resource_group(id()) == 'B';
        case has_resource:
            return id() >= 0 && id() < 54;
        case resource:
            return id() == p.arg;
        case yield: {
            auto v = info().yields(id(), p.visible);
            if (p.arg == 6) return std::accumulate(v.begin(), v.end(), 0);
            if (p.arg == 7) return v[0] + v[1];
            return v[p.arg];
        }
        default:
            throw std::logic_error("无效的地块指令");
        }
    };
    return {double(read())};
}

// 大量城址共享邻格。合并直接计数的邻域遍历，每格的同一谓词在一张地图最多求值一次。
void Session::count_rings(int tile) {
    int first = 60, end = 0;
    for (const auto &c : program.ring_counts) {
        first = std::min(first, c.first);
        end = std::max(end, c.end);
        auto &result = aggregates[c.area];
        result.valid = true;
        result.value = {0};
    }
    const auto &ring = engine.neighborhoods()[tile];
    const auto stride = program.ring_counts.size();
    for (int k = first; k < end; ++k) {
        int i = ring[k];
        if (i >= map.count() || map.wonder[i] || map.elevation[i] == 2 || map.feature[i] == 1 ||
            map.feature[i] == 3) continue;
        cursors[0] = {i, {}};
        for (std::size_t j = 0; j < stride; ++j) {
            const auto &c = program.ring_counts[j];
            const auto &a = program.areas[c.area];
            if (k < c.first || k >= c.end || (!map.land[i] && !a.scope.water)) continue;
            auto &cached = tile_counts[i * stride + j];
            if (cached == -1) {
                const auto value = evaluate(a.expr);
                cached = value.state == State::known ? int(value.number != 0) : -2;
            }
            auto &result = aggregates[c.area].value;
            if (cached == -2) result.state = State::missing;
            else result.number += cached;
        }
    }
}

// 全城址的直接产出列只需要数值，不返回入选格号。整数求和与扫描次序无关，
// 最大/最小和前 N 使用相同的有效格集合；并列取哪一格不会改变返回值。
Session::Value Session::yield_ring(const Area &a) {
    const auto length = [](int radius) { return 3 * radius * (radius + 1); };
    const auto &ring = engine.neighborhoods()[cursors[2].tile];
    const int end = length(a.scope.to);
    const auto &prop = program.properties[program.ring_yields[a.yield_slot]];
    std::array<int, 60> best;
    int used = 0, sum = 0;
    for (int k = length(a.scope.from - 1); k < end; ++k) {
        const int i = ring[k];
        if (i >= map.count() || (!map.land[i] && !a.scope.water) || map.wonder[i] ||
            map.elevation[i] == 2 || map.feature[i] == 1 || map.feature[i] == 3)
            continue;
        auto &x = tile_yields[a.yield_slot * map.count() + i];
        if (x < 0) {
            Cursor cell{i, {}};
            x = int(attribute(cell, prop).number);
        }
        if (a.kind == Reduce::sum)
            sum += x;
        else {
            const int value = a.kind == Reduce::minimum ? -x : x;
            if (used == a.limit && value <= best[used - 1]) continue;
            int j = std::min(used, a.limit - 1);
            while (j && value > best[j - 1]) {
                best[j] = best[j - 1];
                --j;
            }
            best[j] = value;
            if (used < a.limit) ++used;
        }
    }
    if (!used && (a.kind == Reduce::maximum || a.kind == Reduce::minimum)) return {0, State::missing};
    for (int j = 0; j < used; ++j) sum += a.kind == Reduce::minimum ? -best[j] : best[j];
    return {double(sum)};
}

// 以任意占格为中心的最短距离定环，横向环绕。只扫描能覆盖整个邻域的矩形。
Session::Value Session::aggregate(const Area &a, std::vector<int> *tiles) {
    const auto &s = a.scope;
    const Wonder *w = s.center > 0 ? map.find(s.center) : nullptr;
    if (s.center > 0 && !w) return {0, State::missing};
    const int center = a.nested ? cursors[0].tile : s.center < 0 ? cursors[2].tile
                                                : w ? w->plots[0] : start->player();
    const int width = map.width;
    int extent = s.to;
    if (w)
        for (int i : w->tiles()) extent = std::max(extent, s.to + map.distance(center, i));
    const int first = (center % width - extent % width + width) % width,
              cols = std::min(2 * extent + 1, width);
    auto &cursor = cursors[a.nested];
    // 将名次限定在 64 格之内，不为全图排序。并列时取较小的行优先格号。
    std::array<std::pair<double, int>, 64> best;
    int used = 0;
    double sum = 0;
    bool unknown = false;
    for (int y = std::max(0, center / width - extent);
         y <= std::min(map.height - 1, center / width + extent); ++y) {
        for (int k = 0; k < cols; ++k) {
            int i = y * width + (first + k) % width;
            if (map.wonder[i] || (!map.land[i] && !s.water) || map.elevation[i] == 2 ||
                map.feature[i] == 1 || map.feature[i] == 3)
                continue;
            int d = map.distance(i, center);
            if (w)
                for (int j : w->tiles().subspan(1)) d = std::min(d, map.distance(i, j));
            if (d < s.from || d > s.to) continue;
            cursor.tile = i;
            cursor.info.reset();
            if (a.where >= 0) {
                auto pass = evaluate(a.where);
                if (pass.state != State::known) return pass;
                if (!pass.number) continue;
            }
            auto result = evaluate(a.expr);
            if (result.state != State::known) {
                if (a.kind != Reduce::any) return result;
                unknown = true;
                continue;
            }
            if (a.kind == Reduce::count || a.kind == Reduce::any) {
                if (!result.number) continue;
                if (tiles && tiles->size() < 64) tiles->push_back(i);
                if (a.kind == Reduce::any) return {1};
                ++sum;
            } else if (a.kind == Reduce::sum) {
                sum += result.number;
            } else {
                std::pair<double, int> entry{a.kind == Reduce::minimum ? result.number : -result.number, i};
                if (used == a.limit && !(entry < best[used - 1])) continue;
                int j = std::min(used, a.limit - 1);
                while (j > 0 && entry < best[j - 1]) {
                    best[j] = best[j - 1];
                    --j;
                }
                best[j] = entry;
                if (used < a.limit) ++used;
            }
        }
    }
    if (unknown || (!used && (a.kind == Reduce::maximum || a.kind == Reduce::minimum)))
        return {0, State::missing};
    for (int j = 0; j < used; ++j) {
        sum += a.kind == Reduce::minimum ? best[j].first : -best[j].first;
        if (tiles) tiles->push_back(best[j].second);
    }
    if (!std::isfinite(sum)) throw std::invalid_argument("逐格求和超出数值范围");
    return {sum};
}
const std::vector<int> &Session::selected_tiles() const {
    static const std::vector<int> empty;
    return selected < 0 ? empty : aggregates[selected].tiles;
}
} // 命名空间 seedlab::cli::rules
