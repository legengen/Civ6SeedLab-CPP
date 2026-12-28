#include "diagnostics/profile.hpp"
#include "row_bits.hpp"
namespace seedlab {
namespace {
using Mask = std::uint64_t;
constexpr Mask bit(int id) {
    return Mask(1) << id;
}
constexpr Mask bits(std::initializer_list<int> ids) {
    Mask v = 0;
    for (int i : ids) v |= bit(i);
    return v;
}
// 编译期反转地形兼容表，每格用一个掩码同时过滤 34 种奇观。
constexpr auto types = []() {
    std::array<Mask, 17> table{};
    auto set = [&](int id, std::initializer_list<int> t) {
        for (int v : t) table[v] |= bit(id);
    };
    set(6, {1});
    set(7, {3, 6});
    set(8, {5, 11});
    set(9, {8, 2});
    set(10, {4, 7, 10, 13});
    set(11, {1});
    set(12, {4, 7, 10, 13});
    set(13, {2, 5});
    set(14, {2, 3, 5, 6});
    set(15, {2, 3, 5, 6, 11, 12});
    set(16, {2, 3, 5, 6, 11, 12});
    set(17, {5, 11});
    set(18, {1});
    set(19, {11, 12, 14, 15});
    set(20, {5, 6, 11, 12});
    set(21, {1, 2, 5});
    set(22, {8, 9});
    set(23, {8, 9});
    set(24, {8, 9});
    set(25, {2, 5});
    set(26, {4, 7});
    set(27, {2, 3, 4, 5, 6, 7});
    set(28, {11, 12});
    set(29, {4, 7, 10, 13, 16});
    set(36, {2, 3, 4, 5, 6, 7});
    set(37, {2, 3, 5, 6, 8, 9, 11, 12});
    set(38, {5, 6, 7});
    set(39, {2, 3, 5, 6});
    set(40, {2, 3, 5, 6, 8, 9});
    set(41, {4, 7});
    set(42, {8, 9, 10});
    set(43, {0});
    set(44, {2, 3, 5, 6, 8, 9});
    set(45, {2, 3, 5, 6, 8, 9});
    return table;
}();
constexpr auto lengths = []() {
    std::array<int, 46> result{};
    result.fill(1);
    for (int i : {6, 7, 9, 11, 15, 17, 18, 19, 21, 25, 40}) result[i] = 2;
    for (int i : {10, 14, 20, 24, 29, 38, 43, 45}) result[i] = 3;
    for (int i : {13, 27, 28, 36, 42}) result[i] = 4;
    return result;
}();
constexpr Mask lakes_mask = bits({8, 9, 25});
constexpr Mask custom = bits({7, 14, 15, 17, 19, 20, 21, 27, 29, 45});
} // 匿名命名空间
std::string_view wonder_name(int id) {
    static constexpr auto table = []() {
        std::array<std::string_view, 46> names{};
        names[6] = "大堡礁";
        names[7] = "多佛白崖";
        names[8] = "火山口湖";
        names[9] = "死海";
        names[10] = "珠穆朗玛峰";
        names[11] = "加拉帕戈斯群岛";
        names[12] = "乞力马扎罗山";
        names[13] = "潘塔纳尔湿地";
        names[14] = "米尔福德峡湾";
        names[15] = "百内国家公园";
        names[16] = "贝马拉哈国家公园";
        names[17] = "约塞米蒂国家公园";
        names[18] = "下龙湾";
        names[19] = "艾雅法拉火山";
        names[20] = "吕瑟峡湾";
        names[21] = "巨人堤";
        names[22] = "乌卢鲁";
        names[23] = "精致拱门";
        names[24] = "撒哈拉之眼";
        names[25] = "玫瑰湖";
        names[26] = "马特洪峰";
        names[27] = "罗赖马山";
        names[28] = "乌布苏盆地";
        names[29] = "张掖丹霞";
        names[36] = "巧克力山";
        names[37] = "魔鬼塔";
        names[38] = "戈布斯坦国家公园";
        names[39] = "伊卡-吉尔地下水坑";
        names[40] = "棉花堡";
        names[41] = "维苏威火山";
        names[42] = "白沙漠";
        names[43] = "百慕大三角区";
        names[44] = "青春之泉";
        names[45] = "帕依提提";
        return names;
    }();
    return id >= 0 && id < int(table.size()) ? table[id] : std::string_view{};
}
void Engine::Impl::wonders(std::uint64_t excluded) {
    SEEDLAB_PROFILE_SCOPE(wonders);
    auto &a = map.land;
    auto &lake = map.lake;
    auto &f = map.feature;
    auto &b = map.biome;
    auto &e = map.elevation;
    const RowGrid grid(*this);
    using Plane = RowGrid::Plane;
    // 以行而非地块为单位保存资格。每个方向都读原行，最终落位检查仍使用落位前的掩码。
    struct Traits {
        RowBits land, sea, open, lake, wet, feature, forest, jungle, mountain, snow, desert, non_desert, coast, low, cold;
    };
    std::array<Traits, RowGrid::height + 2> row;
    row.front() = row[h + 1] = {};
    Plane vacant{}, ice{}, coast3{};
    std::array<Plane, 46> allowed;
    for (int y = 0, i = 0; y < h; ++y, i += w) {
        auto &r = row[y + 1];
        auto eq = [&](const Layer &l, int k) { return row_equal(&l[i], w, k); };
        r.land = eq(a, 1);
        coast3[y + 1] = r.land;
        r.lake = eq(lake, 1);
        r.sea = grid.full & ~(r.land | r.lake);
        ice[y + 1] = eq(f, 3);
        r.open = r.sea & ~ice[y + 1];
        r.wet = eq(map.wet, 1);
        vacant[y + 1] = eq(f, 0);
        r.feature = grid.full ^ vacant[y + 1];
        r.forest = eq(f, 6);
        r.jungle = eq(f, 5);
        const auto flat = eq(e, 0), hill = eq(e, 1), peak = eq(e, 2);
        const auto grass = eq(b, 2), plains = eq(b, 3), sand = eq(b, 4), tundra = eq(b, 5), snow = eq(b, 6);
        r.mountain = peak & r.land;
        r.snow = flat & snow;
        r.desert = flat & sand;
        r.non_desert = r.land & ~(peak | sand);
        r.coast = eq(b, 1);
        r.low = r.land & ~peak;
        r.cold = r.low & (tundra | snow);
        const auto ok = ~(ice[y + 1] | eq(f, 2) | eq(f, 8) | eq(f, 9));
        // 类型表与 XP2 的 0..16 编号一致，编译期展开各奇观兼容的类型。
        const RowBits fields[] = {eq(b, 0), r.coast, grass & flat, grass & hill, grass & peak,
                                  plains & flat, plains & hill, plains & peak, sand & flat, sand & hill,
                                  sand & peak, tundra & flat, tundra & hill, tundra & peak,
                                  snow & flat, snow & hill, snow & peak};
        auto init = [&]<int id>() {
            RowBits v{};
            for (int t = 0; t < 17; ++t)
                if (types[t] & bit(id)) v |= fields[t];
            v = (v & ~r.lake) | (id == 8 ? r.lake : RowBits{});
            allowed[id][y + 1] = v & ok & ((custom & bit(id)) ? vacant[y + 1] : grid.full);
        };
        [&]<int... k>(std::integer_sequence<int, k...>) {
            (init.template operator()<(k < 24 ? k + 6 : k + 12)>(), ...);
        }(std::make_integer_sequence<int, 34>{});
    }
    grid.expand(ice, std::min(24, n >> 8));
    grid.expand(coast3, 3);
    SEEDLAB_PROFILE_NEXT(wonder_masks);
    for (int y = 0; y < h; ++y) {
        const auto &r = row[y + 1];
        auto near = [&](RowBits Traits::*field) {
            return grid.neighbors(row[y].*field, r.*field, row[y + 2].*field, y);
        };
        const auto coastal = r.land & near(&Traits::open);
        const auto dry = ~(r.wet | near(&Traits::wet));
        const auto no_lake = ~near(&Traits::lake), clear = ~near(&Traits::feature);
        const auto no_peak = ~near(&Traits::mountain), low = near(&Traits::low);
        const auto no_ice = ~ice[y + 1], next_land = near(&Traits::land);
        const auto common = dry & ~coastal;
        auto cell = [&](int id) -> RowBits & { return allowed[id][y + 1]; };
        for (int id : {8, 9, 10, 11, 12, 13, 15, 16, 17, 19, 22, 23, 24, 25, 26, 27, 28, 29,
                       36, 37, 38, 39, 40, 42, 43, 44, 45}) cell(id) &= common;
        for (int id : {14, 21, 41}) cell(id) &= dry;
        cell(6) &= common & no_ice & next_land;
        cell(7) &= dry & coastal;
        cell(8) &= no_lake;
        cell(9) &= no_lake & clear & no_peak;
        cell(10) &= low;
        cell(11) &= no_ice & ~next_land & coast3[y + 1];
        cell(12) &= no_peak;
        const auto no_snow = ~near(&Traits::snow);
        cell(13) &= no_snow;
        cell(15) &= no_peak & no_snow & ~near(&Traits::desert);
        cell(16) &= no_peak;
        cell(17) &= no_peak & near(&Traits::forest);
        cell(18) &= ~coastal & no_ice & next_land;
        cell(19) &= near(&Traits::cold);
        cell(20) &= dry & clear;
        cell(22) &= no_peak & ~near(&Traits::non_desert);
        cell(25) &= no_lake;
        cell(26) &= low;
        cell(39) &= near(&Traits::jungle);
        cell(41) &= low;
        cell(43) &= no_ice & ~near(&Traits::coast);
    }

    auto &picked = map.wonders;
    picked.clear();
    auto conflicts = [&](int i) {
        for (const auto &p : picked)
            for (int j : p.tiles())
                if (map.distance(i, j) <= 8) return true;
        return false;
    };
    auto shape = [&](int id, int i, bool placing = false) -> Wonder {
        const auto &nb = links[i];
        // 湖泊类奇观落位会改写海陆。补全锚点必须读最初的快照；最终落位读实时地形。
        auto land = [&](int j) { return j != off && (placing ? bool(a[j]) : contains_bit(row[1 + j / w].land, j % w)); };
        auto sea = [&](int j) { return j != off && (placing ? !a[j] && !lake[j] : contains_bit(row[1 + j / w].sea, j % w)); };
        auto water = [&](int j) { return j != off && !land(j); };
        auto ok = [&](int j) {
            if (j == off) return false;
            const int y = 1 + j / w;
            const auto permitted = allowed[id][y] & (placing && !(custom & bit(id)) ? grid.full : vacant[y]);
            return contains_bit(permitted, j % w) && (!placing || !conflicts(j));
        };
        int size = lengths[id];
        if (size == 1) return {id, {i}, 1};
        if (id == 15 || id == 17 || id == 19) return ok(nb[0]) ? Wonder{id, {i, nb[0]}, 2} : Wonder{};
        if (id == 45) return ok(nb[1]) && ok(nb[2]) ? Wonder{id, {i, nb[1], nb[2]}, 3} : Wonder{};
        if (id == 21) {
            if (!land(i) || (placing && e[i])) return {};
            for (int d : {2, 1, 3, 0, 4, 5})
                if (sea(nb[d])) return {id, {i, nb[d]}, 2};
            return {};
        }
        if (id == 7) {
            int j = sea(nb[3]) && water(nb[2]) ? nb[1]
                    : sea(nb[2]) && sea(nb[1]) ? nb[0]
                    : sea(nb[1]) && sea(nb[0]) ? nb[5]
                                               : off;
            return ok(j) ? Wonder{id, {i, j}, 2} : Wonder{};
        }
        if (id == 14 || id == 20) {
            for (int j : nb)
                if (!land(j)) return {};
            for (int k : {1, 0, 2, 3, 5, 4}) {
                int d = (k + 1) % 6, j = nb[k], l = nb[d];
                if (ok(j) && ok(l))
                    return water(links[j][k]) && water(links[l][d]) && water(links[l][k])
                               ? Wonder{id, {i, j, l}, 3}
                               : Wonder{};
            }
            return {};
        }
        for (int k : {5, 0, 1, 2, 3, 4}) {
            int j = nb[k];
            if (!ok(j)) continue;
            Wonder q{id, {i, j}, size};
            if (id == 27 || id == 29) {
                q.plots[2] = links[j][k];
                if (id == 27) q.plots[3] = nb[(k + 5) % 6];
            } else if (size > 2) {
                int l = nb[(k + 1) % 6];
                q.plots[2] = l;
                if (size == 4) q.plots[3] = links[l][k];
            }
            if (size > 2 && !ok(q.plots[2])) continue;
            if (size > 3 && !ok(q.plots[3])) continue;
            // 湖泊类奇观的每个组成格都已在掩码阶段排除相邻湖泊。
            return q;
        }
        return {};
    };
    SEEDLAB_PROFILE_NEXT(wonder_shapes);
    // 决定抽签次序只需要知道候选是否非空。未轮到的奇观不展开整张图的锚点数组。
    auto collect = [&](int id, bool first_only) {
        auto &v = queue;
        v.clear();
        const auto &mask = allowed[id];
        auto valid = [&](int k) { return mask[k] & vacant[k]; };
        RowBits above{}, mid = valid(1);
        for (int y = 0; y < h; ++y) {
            const auto below = y + 1 < h ? valid(y + 2) : RowBits{};
            if (present(mid)) {
                auto options = mid;
                const int len = lengths[id];
                const bool precise = id == 7 || id == 14 || id == 20 || id == 27 || id == 29;
                if (id == 21)
                    options &= row[y + 1].land & grid.neighbors(row[y].sea, row[y + 1].sea, row[y + 2].sea, y);
                if (len > 1 && id != 21) {
                    if (id == 15 || id == 17 || id == 19)
                        options &= grid.east(mid);
                    else if (id == 45)
                        options &= above & (y & 1 ? grid.east(above) : grid.west(above));
                    else if (len == 2 || id == 29)
                        options &= grid.neighbors(above, mid, below, y);
                    else {
                        const RowBits east = grid.east(mid), west = grid.west(mid);
                        const RowBits ne = y & 1 ? grid.east(above) : above, nw = y & 1 ? above : grid.west(above);
                        const RowBits se = y & 1 ? grid.east(below) : below, sw = y & 1 ? below : grid.west(below);
                        if (id == 14 || id == 20) {
                            // 六邻必须全是陆地，第二环至少有一格水。开放边界外不算水。
                            const auto water = [&](int r) { return grid.full & ~row[r].land; };
                            const auto top = y >= 2 ? water(y - 1) : RowBits{};
                            const auto bottom = y + 2 < h ? water(y + 3) : RowBits{};
                            const auto side = water(y + 1);
                            const auto upper = water(y), lower = water(y + 2);
                            if (y == 0 || y == h - 1) options = {};
                            options &= ~grid.neighbors(upper, side, lower, y);
                            // 若相邻两步沿同一方向都没能抵达水域，不存在合格朝向。
                            options &= grid.east(grid.east(side) | top | bottom) |
                                       grid.west(grid.west(side) | top | bottom);
                        }
                        if (len == 4 && id != 27) {
                            // 菱形的第四格：同侧再走一列，或向上、下再走一行回到同列。
                            const auto top = y >= 2 ? valid(y - 1) : RowBits{};
                            const auto bottom = y + 2 < h ? valid(y + 3) : RowBits{};
                            options &= (east & ((ne & grid.east(ne)) | (se & grid.east(se)))) |
                                       (west & ((nw & grid.west(nw)) | (sw & grid.west(sw)))) |
                                       (ne & nw & top) | (se & sw & bottom);
                        } else {
                            options &= (east & (ne | se)) | (nw & (ne | west)) | (sw & (west | se));
                        }
                    }
                }
                if (present(options)) {
                    if (first_only && !precise) return true;
                    each_bit(options, y * w, [&](int i) {
                        if (!precise || shape(id, i).length) v.push_back(i);
                    });
                    if (first_only && !v.empty()) return true;
                }
            }
            above = mid;
            mid = below;
        }
        return !v.empty();
    };
    order.clear();
    std::fill(map.wonder.begin(), map.wonder.end(), 0);
    for (int id = 6; id < 46; ++id)
        if ((id <= 29 || id >= 36) && !(excluded & bit(id)) && collect(id, true))
            order.push_back({id, rng.next(100)});
    SEEDLAB_PROFILE_NEXT(wonder_place);
    sort_ranked(order);
    const int limit = map_size(cfg.size).wonders;
    pending.clear(); // 已占用名额的锚点，不一定都成功写入地貌。
    for (auto item : order) {
        if (int(pending.size()) >= limit) break;
        const int id = item.index;
        collect(id, false);
        const auto &options = queue;
        ranks.clear();
        // 横坐标用双倍列号加奇偶行偏移，保留环绕接缝的最短距离。
        auto xy = [&](int i) {
            const auto [x, y] = coords[i];
            return std::pair{2 * x + (y & 1), int(y)};
        };
        std::array<std::pair<int, int>, 7> occupied;
        std::transform(pending.begin(), pending.end(), occupied.begin(), xy);
        int best = -1, anchor = -1;
        bool tied = false;
        for (int i : options) {
            const auto [x, y] = xy(i);
            int d = 1000000;
            for (std::size_t j = 0; j < pending.size(); ++j) {
                const auto [cx, cy] = occupied[j];
                int dx = std::abs(cx - x), dy = std::abs(cy - y);
                if (wrap) dx = std::min(dx, 2 * w - dx);
                d = std::min(d, std::max(dy, (dx + dy) / 2));
            }
            const int score = (d > 10 ? 990 + d : d * 100) + rng.next(100);
            ranks.push_back({i, score});
            if (score >= best) {
                tied = score == best;
                best = score;
                anchor = i;
            }
        }
        if (tied) {
            // 并列时必须保留原分区交换的顺序，不能直接取最早的格子。
            sort_ranked_prefix(ranks, 1);
            anchor = ranks.front().index;
        }
        if (conflicts(anchor)) continue;
        pending.push_back(anchor);
        // 锚点通过即消耗名额。写回时重新检查组成格，可能因邻近已放奇观而整体落空。
        const Wonder q = shape(id, anchor, true);
        if (!q.length) {
            // XP2 普通路径不检查 SetFeatureType 的返回值，仍会对锚点执行 ResetTerrain。
            // 自定义路径只有实际落位后才重置地形。两条路径均不退还名额或追加抽签。
            if (!(custom & bit(id))) e[anchor] = 0;
            continue;
        }
        picked.push_back(q);
        for (int t : q.tiles()) {
            map.wonder[t] = id;
            f[t] = e[t] = 0;
            if (lakes_mask & bit(id)) {
                a[t] = 0;
                b[t] = 1;
                lake[t] = 1;
            }
        }
    }
    map.calls[12] = rng.calls;
}
} // 命名空间 seedlab
