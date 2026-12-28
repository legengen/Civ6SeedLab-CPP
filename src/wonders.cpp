#include "diagnostics/profile.hpp"
#include "hex_mask.hpp"
#include "neighbor_reduce.hpp"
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
constexpr Mask custom = bits({7, 14, 15, 17, 19, 20, 21, 27, 29, 45});
// 只有锚点层可以用邻居资格剪枝。组成格本身不必是同一形状的合格锚点。
constexpr auto by_length = [] {
    std::array<Mask, 5> result{};
    for (int id = 0; id < 46; ++id) result[lengths[id]] |= bit(id);
    return result;
}();
constexpr Mask lakes_mask = bits({8, 9, 25});
constexpr Mask mountains = bits({4, 7, 10, 13, 16});
constexpr Mask low = bits({2, 3, 5, 6, 8, 9, 11, 12, 14, 15});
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
    auto &terrain_code = bytes[0];
    HexMask ice(*this);
    // 低 17 位标记地形种类；高位只记录通用资格实际读取的邻域属性。
    constexpr int wet = 1 << 17, lake_bit = 1 << 18, open_sea = 1 << 19;
    constexpr int feature = 1 << 20, forest = 1 << 21, jungle = 1 << 22;
    auto &traits = ints[0], &around = ints[1];
    auto sea = [&](int i) { return i != off && !a[i] && !lake[i]; };
    auto water = [&](int i) { return i != off && !a[i]; };
    const int radius = std::min(24, n >> 8);
    for (int i = 0; i < n; ++i) {
        terrain_code[i] = a[i] ? 2 + 3 * (b[i] - 2) + e[i] : b[i];
        traits[i] = (1 << terrain_code[i]) | (map.wet[i] ? wet : 0) | (lake[i] ? lake_bit : 0) |
                    (sea(i) && f[i] != 3 ? open_sea : 0) | (f[i] ? feature : 0) |
                    (f[i] == 6 ? forest : 0) | (f[i] == 5 ? jungle : 0);
        if (f[i] == 3) ice.set(i);
    }
    traits[off] = 0;
    reduce_neighbors(*this, traits, around, std::bit_or<int>{});
    ice.expand(radius);
    SEEDLAB_PROFILE_NEXT(wonder_masks);
    // valid 只收空格。普通多格奇观中选后，allowed 还允许其组成格覆盖火山、植被或礁石。
    valid.assign(n + 2, 0);
    allowed.assign(n + 2, 0);
    pending.clear();
    for (int i = 0; i < n; ++i) {
        if (f[i] == 2 || f[i] == 3 || f[i] > 7) continue;
        Mask mask = lake[i] ? bit(8) : types[terrain_code[i]];
        if (f[i]) mask &= ~custom;
        const int near = around[i];
        if ((traits[i] | near) & wet) mask &= bit(18);
        if (near & lake_bit) mask &= ~lakes_mask;
        if (a[i] && (near & open_sea))
            mask &= bits({7, 14, 20, 21, 41});
        else
            mask &= ~bit(7);
        if (!mask) continue;
        if (near & feature) mask &= ~bits({9, 20});
        if (!(near & forest)) mask &= ~bit(17);
        if (!(near & jungle)) mask &= ~bit(39);
        if (near & mountains) mask &= ~bits({9, 12, 15, 16, 17, 22});
        if (near & bit(14)) mask &= ~bits({13, 15});
        if (near & bit(8)) mask &= ~bit(15);
        if (near & (low & ~bits({8, 9}))) mask &= ~bit(22);
        if (near & bit(1)) mask &= ~bit(43);
        if (!(near & low)) mask &= ~bits({10, 26, 41});
        if (!(near & bits({11, 12, 14, 15}))) mask &= ~bit(19);
        if ((mask & bits({6, 11, 18, 43})) && ice.test(i)) mask &= ~bits({6, 11, 18, 43});
        if (mask & bits({6, 11, 18})) {
            int dist = 20;
            for (int k = 0; k < 36; ++k)
                if (a[rings[i][k]]) {
                    dist = k < 6 ? 1 : k < 18 ? 2 : 3;
                    break;
                }
            if (dist != 1) mask &= ~bits({6, 18});
            if (dist < 2 || dist > 3) mask &= ~bit(11);
        }
        allowed[i] = mask;
        if (!f[i] && mask) {
            valid[i] = mask;
            pending.push_back(i);
        }
    }
    auto &picked = map.wonders;
    picked.clear();
    auto conflicts = [&](int i) {
        for (const auto &p : picked)
            for (int j : p.tiles())
                if (map.distance(i, j) <= 8) return true;
        return false;
    };
    auto shape = [&](int id, int i, const std::vector<Mask> &permitted, bool placing = false) -> Wonder {
        const auto &nb = links[i];
        const Mask flag = bit(id);
        auto ok = [&](int j) { return (permitted[j] & flag) != 0 && (!placing || !conflicts(j)); };
        int size = lengths[id];
        if (size == 1) return {id, {i}, 1};
        if (id == 15 || id == 17 || id == 19) return ok(nb[0]) ? Wonder{id, {i, nb[0]}, 2} : Wonder{};
        if (id == 45) return ok(nb[1]) && ok(nb[2]) ? Wonder{id, {i, nb[1], nb[2]}, 3} : Wonder{};
        if (id == 21) {
            if (!a[i] || e[i]) return {};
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
                if (!a[j]) return {};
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
    for (auto &v : candidates) v.clear();
    // 按格号递增、低位优先遍历，使每个奇观的候选顺序与逐种扫描一致。
    // 排除项不参与天然候选和抽签，不能在落位后删格，也不能改变其他奇观的编号。
    for (int i : pending) {
        const auto &nb = links[i];
        const Mask a0 = valid[nb[0]], a1 = valid[nb[1]], a2 = valid[nb[2]];
        const Mask a3 = valid[nb[3]], a4 = valid[nb[4]], a5 = valid[nb[5]];
        // 六邻任一格可用、或环上至少一对连续格同时可用。巨人堤第二格只查海格，
        // 直线形的张掖丹霞不要求环上连续两格。精确朝向和远端占格仍由 shape 核实。
        const Mask any = a0 | a1 | a2 | a3 | a4 | a5;
        const Mask pair = (a0 & (a5 | a1)) | (a2 & (a1 | a3)) | (a4 & (a3 | a5));
        constexpr Mask east = bits({15, 17, 19});
        constexpr Mask adjacent = (by_length[2] & ~east) | bit(29);
        constexpr Mask corner = (by_length[3] | by_length[4]) & ~bits({29, 45});
        constexpr Mask complex = by_length[4] | bits({7, 14, 20, 21, 29});
        const Mask possible = by_length[1] | bit(21) | (east & a0) | (adjacent & any) |
                              (bit(45) & a1 & a2) | (corner & pair);
        // 抽签仅访问锚点。简单形状的存在性已由位集精确判断，入选后才需要求占格和方向。
        for (Mask s = valid[i] & ~excluded & possible; s; s &= s - 1) {
            const int id = std::countr_zero(s);
            if (!(complex & bit(id)) || shape(id, i, valid).length) candidates[id].push_back(i);
        }
    }
    SEEDLAB_PROFILE_NEXT(wonder_place);
    order.clear();
    std::fill(map.wonder.begin(), map.wonder.end(), 0);
    for (int id = 6; id < 46; ++id)
        if (!candidates[id].empty()) order.push_back({id, rng.next(100)});
    sort_ranked(order);
    const int limit = map_size(cfg.size).wonders;
    pending.clear(); // 已占用名额的锚点，不一定都成功写入地貌。
    for (auto item : order) {
        if (int(pending.size()) >= limit) break;
        const int id = item.index;
        const auto &options = candidates[id];
        ranks.clear();
        for (int j = 0; j < int(options.size()); ++j) {
            int i = options[j], d = 1000000;
            for (int x : pending) d = std::min(d, map.distance(i, x));
            ranks.push_back({j, (d > 10 ? 990 + d : d * 100) + rng.next(100)});
        }
        sort_ranked_prefix(ranks, 1);
        const int anchor = options[ranks[0].index];
        if (conflicts(anchor)) continue;
        pending.push_back(anchor);
        // 锚点通过即消耗名额。写回时重新检查组成格，可能因邻近已放奇观而整体落空。
        const Wonder q = shape(id, anchor, custom & bit(id) ? valid : allowed, true);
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
