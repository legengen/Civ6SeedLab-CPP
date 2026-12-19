#include "discovery.hpp"
#include "internal.hpp"
#include <iostream>

using namespace seedlab;
using namespace seedlab::discovery;
namespace {
void check(bool value, const std::string &reason) {
    if (!value) throw std::runtime_error(reason);
}
// 慢速基准：只共享游戏地块定义。完全不读取环缓存，用全图距离和完整排序重算每个城址。
void compare(Config cfg, int seed) {
    Engine e(cfg);
    const auto &m = e.generate(seed);
    auto geo = geography(e, m);
    e.populate();
    auto before = e.predict_prepared({"T_ROOSEVELT", 93300004});
    auto snapshot = m;
    Analyzer analyzer;
    std::vector<Site> trace;
    auto r = analyzer.analyze(e, m, geo, true, &trace);
    analyzer.verify(m, geo, r);
    auto after = e.predict_prepared({"T_ROOSEVELT", 93300004});
    check(before.seats == after.seats && before.minor_starts == after.minor_starts &&
              before.estimated_resource == after.estimated_resource && before.state == after.state &&
              before.calls == after.calls && m.resource == snapshot.resource && m.calls == snapshot.calls &&
              m.resource_calls == snapshot.resource_calls,
          "探索改变了后续游戏状态");
    auto bare = analyzer.analyze(e, m, geo, false);
    check(r.best == bare.best && r.nearby == bare.nearby && r.joint == bare.joint &&
              r.by_wonder == bare.by_wonder && r.singles == bare.singles,
          "直方图开关影响结果");
    std::array<std::vector<std::pair<int, Position>>, Boards> rows;
    std::array<std::vector<std::pair<int, Position>>, 37> exact;
    // 独立按资源编号遍历真实地图，用全图距离逐址复算，不假设每个孤品都是可坐城格。
    std::vector<std::array<int, 3>> origins;
    for (int id = 0; id < 55; ++id) {
        if (resource_group(id) != 'L' ||
            std::count(m.resource.begin(), m.resource.begin() + m.count(), id) != 1)
            continue;
        int i = int(std::ranges::find(m.resource, id) - m.resource.begin());
        if (m.land[i] && !m.wonder[i] && m.elevation[i] != 2 && m.feature[i] != 1 && m.feature[i] != 3)
            origins.push_back({id, i, e.tile_info(i).settle});
    }
    check(origins == r.singles.origins, "天然陆地孤品或坐城判定错误");
    using Ranking = std::vector<std::pair<int, Position>>;
    Ranking ring, inclusive, direct;
    std::array<Ranking, 29> single_joint;
    std::vector<int> score(m.count(), -1);
    Layer local(m.count());
    for (int i = 0; i < m.count(); ++i) {
        for (const auto &w : m.wonders)
            for (int t : w.tiles())
                if (m.distance(i, t) <= 3) local[i] = 1;
        if (!m.land[i] || m.elevation[i] == 2 || m.wonder[i] || m.feature[i] == 1 || m.feature[i] == 3)
            continue;
        auto v = e.tile_info(i).yields(m.resource[i], true);
        for (int k = 0; k <= 6; ++k)
            rows[Food + k].push_back(
                {k == 6 ? std::accumulate(v.begin(), v.end(), 0) : v[k], {i, -1, -1, -1}});
        score[i] = v[0] + v[1];
    }
    for (const auto &w : m.wonders) {
        int wooded = 0;
        std::vector<std::pair<int, int>> tiles;
        const auto &benefits = std::ranges::find(geo.wonders, w.id, &WonderInfo::id)->benefits;
        for (int i = 0; i < m.count(); ++i) {
            if (score[i] < 0) continue;
            int contacts = 0;
            for (int t : w.tiles()) contacts += m.distance(t, i) == 1;
            if (!contacts) continue;
            const auto bonus = wonder_bonus(w.id, m.biome[i], m.elevation[i], contacts);
            if (bonus == TileYield{}) continue;
            check(tiles.size() < benefits.size(), "遗漏奇观受益格");
            const auto &t = benefits[tiles.size()];
            check(t.tile == i && t.contacts == contacts && t.bonus == bonus, "奇观受益格或增量错误");
            tiles.emplace_back(-score[i], i);
            const auto v = e.tile_info(i).yields(m.resource[i], true);
            rows[WonderTotal].push_back({std::accumulate(v.begin(), v.end(), 0), {i, w.id, -1, -1}});
            rows[WonderFoodProduction].push_back({score[i], {i, w.id, -1, -1}});
            if (m.elevation[i] == 1 && (m.feature[i] == 5 || m.feature[i] == 6)) ++wooded;
        }
        check(tiles.size() == benefits.size(), "重复统计奇观受益格");
        if (!tiles.empty()) rows[Wood].push_back({wooded, {std::ranges::min(w.tiles()), w.id, -1, -1}});
        if (tiles.size() >= 3) {
            std::sort(tiles.begin(), tiles.end());
            rows[WonderThree].push_back({-tiles[0].first - tiles[1].first - tiles[2].first,
                                         {tiles[0].second, w.id, tiles[1].second, tiles[2].second}});
        }
        for (const auto &other : m.wonders)
            if (other.id > w.id) {
                std::vector<std::pair<int, Position>> pairs;
                for (int a : w.tiles())
                    for (int b : other.tiles())
                        pairs.push_back({m.distance(a, b), {std::min(a, b), std::max(a, b), -1, -1}});
                rows[Gap].push_back(std::ranges::min(pairs));
            }
    }
    for (int i = 0; i < m.count(); ++i) {
        if (!e.tile_info(i).settle) continue;
        int lux = 0;
        std::vector<std::pair<int, int>> best;
        for (int j = 0; j < m.count(); ++j)
            if (j != i) {
                const int d = m.distance(i, j);
                if (d <= 2 && score[j] >= 0) best.emplace_back(-score[j], j);
                if (d <= 3 && m.land[j] && resource_group(m.resource[j]) == 'L') ++lux;
            }
        int nearby = 0;
        bool under = false;
        for (const auto &[id, j, settle] : origins) {
            under |= i == j;
            nearby += i != j && m.distance(i, j) <= 3;
        }
        check(analyzer.cells[i].ring_singles == nearby && analyzer.cells[i].singleton == under,
              "孤品反向环表与全图距离不一致");
        ring.push_back({nearby, {i, -1, -1, -1}});
        inclusive.push_back({nearby + under, {i, -1, -1, -1}});
        rows[Luxury].push_back({lux, {i, -1, -1, -1}});
        std::sort(best.begin(), best.end());
        check(trace[i].luxury == lux, "城址奢侈品误差 " + std::to_string(i));
        if (best.size() < 3) {
            check(trace[i].score == -1, "无效三格候选");
            continue;
        }
        Site expected{lux, 0};
        for (int k = 0; k < 3; ++k) {
            expected.tiles[k] = best[k].second;
            expected.score -= best[k].first;
        }
        check(trace[i] == expected, "工作格或城址分数不同 " + std::to_string(i));
        Position pos{i, expected.tiles[0], expected.tiles[1], expected.tiles[2]};
        rows[BestThree].push_back({expected.score, pos});
        rows[Mix0 + std::min(lux, 3)].push_back({expected.score, pos});
        exact[lux].push_back({expected.score, pos});
        single_joint[nearby + under].push_back({expected.score, pos});
        if (under) direct.push_back({expected.score, pos});
    }
    auto full_sort = [](auto &list, bool minimize) {
        Peak p;
        if (list.empty()) return p;
        std::sort(list.begin(), list.end(), [&](const auto &a, const auto &b) {
            if (a.first == b.first) return a.second < b.second;
            return minimize ? a.first < b.first : a.first > b.first;
        });
        p.value = list.front().first;
        p.pos = list.front().second;
        p.ties = int(std::ranges::count_if(list, [&](const auto &x) { return x.first == p.value; }));
        return p;
    };
    for (int b = 0; b < Boards; ++b) {
        std::vector<int> hist;
        for (const auto &entry : rows[b]) {
            int v = entry.first;
            if (int(hist.size()) <= v) hist.resize(v + 1);
            ++hist[v];
        }
        check(hist == r.counts[b] && full_sort(rows[b], b == Gap) == r.best[b],
              "全图榜或直方图有误 " + std::to_string(b));
        std::erase_if(rows[b], [&](const auto &x) { return !local[x.second[0]]; });
        check(full_sort(rows[b], b == Gap) == r.nearby[b], "局部榜有误 " + std::to_string(b));
    }
    for (int l = 0; l <= 36; ++l) check(full_sort(exact[l], false) == r.joint[l], "精确份数档错误");
    for (int l = 0; l <= 28; ++l)
        check(full_sort(single_joint[l], false) == r.singles.joint[l], "孤品与粮锤同址分档错误");
    check(full_sort(ring, false) == r.singles.ring && full_sort(inclusive, false) == r.singles.local &&
              full_sort(direct, false) == r.singles.direct,
          "孤品代表城址或并列数错误");
    if (seed == 923783730) {
        check(r.best[Wood].value == 8 && m.find(15) && e.rim(*m.find(15)).wood_hills == 8 &&
                  r.best[WonderThree].value == 21 && r.best[WonderFoodProduction].ties == 8,
              "百内八林丘回归");
        const auto &rim = std::ranges::find(geo.wonders, 15, &WonderInfo::id)->benefits;
        check(rim.size() == 8 && std::ranges::count(rim, 2, &Benefit::contacts) == 2, "百内双邻接未去重");
        for (const auto &t : rim)
            check(t.bonus == TileYield{2, 1} && analyzer.cells[t.tile].visible == TileYield{4, 3},
                  "百内只能翻倍基础地形一次，不翻倍森林");
    }
    if (seed == 50 && cfg.script == MapScript::Lakes) {
        int i = 44 * m.width + 66;
        const auto &rim = std::ranges::find(geo.wonders, 45, &WonderInfo::id)->benefits;
        auto it = std::ranges::find(rim, i, &Benefit::tile);
        check(it != rim.end() && it->contacts == 2 && it->bonus == TileYield{0, 0, 6, 0, 4} &&
                  analyzer.cells[i].visible == TileYield{1, 1, 6, 0, 4} && r.best[WonderTotal].value == 12,
              "帕依提提未按占格叠加或提前兑现硝石");
    }
}
void no_bonus() {
    check(wonder_bonus(15, 4, 0, 1) == TileYield{} && wonder_bonus(15, 2, 1, 0) == TileYield{},
          "零基础地形或无接触不应产生增量");
    // 决斗千湖：14 号种子有张掖丹霞、维苏威火山，11 号只有巧克力山和大堡礁。
    Engine e({0});
    Analyzer analyzer;
    for (int seed : {14, 11}) {
        const auto &m = e.generate(seed);
        const auto geo = geography(e, m);
        e.populate();
        const auto r = analyzer.analyze(e, m, geo);
        analyzer.verify(m, geo, r);
        if (seed == 14) {
            check(m.find(29) && e.rim(*m.find(29)).land && r.counts[Wood] == std::vector<int>{1} &&
                      r.best[Wood].pos[1] == 41 && r.best[WonderTotal].pos[1] == 41,
                  "张掖丹霞不应计入奇观受益榜，也不能抹掉有加成的零林丘样本");
        } else {
            check(m.find(36) && r.best[Gap].value > 0 && r.best[Total].value > 0, "地理或全图榜被误删");
            for (int b : {Wood, WonderTotal, WonderFoodProduction, WonderThree})
                check(r.best[b].value == -1 && r.counts[b].empty(), "本体产出误算成相邻产出");
        }
    }
}
void switching(MapScript script) {
    Config c;
    c.script = script;
    c.size = 0;
    Engine reused(c);
    const auto &m = reused.generate(12345);
    auto geo = geography(reused, m);
    Analyzer analyzer;
    // 先正序再逆序，覆盖重复配置、跨配置切换与回到初始配置。
    for (int i = 0; i < 36; ++i) {
        const int layer = i < 18 ? i : 35 - i;
        c.resources = 1 + layer / 6;
        c.start = 1 + layer / 2 % 3;
        c.ley = layer % 2;
        reused.populate(c.resources, c.start, c.ley);
        Engine fresh(c);
        const auto &map = fresh.generate(12345);
        auto fg = geography(fresh, map);
        fresh.populate();
        check(map.state == m.state && map.resource_state == m.resource_state &&
                  map.resource_calls == m.resource_calls && map.resource == m.resource &&
                  map.feature == m.feature,
              "重用地形后资源或状态不同");
        auto a = analyzer.analyze(reused, m, geo);
        auto b = analyzer.analyze(fresh, map, fg);
        check(a.best == b.best && a.joint == b.joint && a.counts == b.counts && a.nearby == b.nearby &&
                  a.by_wonder == b.by_wonder && a.singles == b.singles,
              "重用资源榜单不一致");
    }
}
void singleton_fixture() {
    // 只在内存副本中布置一份陆海各有的琥珀、水上孤品、接缝双孤品和越界哨兵。
    Engine e(Config{});
    const auto &base = e.generate(392215087);
    auto geo = geography(e, base);
    auto m = e.populate();
    std::fill(m.resource.begin(), m.resource.end(), -1);
    int a = -1, b = -1, sea = -1, land = -1;
    for (int i = 0; i < m.count(); ++i) {
        if (!m.land[i]) sea = i;
        if (!e.tile_info(i).settle) continue;
        if (i % m.width == 0 && e.tile_info(i + m.width - 1).settle) {
            a = i;
            b = i + m.width - 1;
        } else if (i % m.width == 8)
            land = i;
    }
    check(a >= 0 && b >= 0 && sea >= 0 && land >= 0, "孤品人工夹具缺少合适格子");
    m.resource[a] = 53;
    m.resource[b] = 27;
    m.resource[sea] = m.resource[land] = 49;
    m.resource.push_back(27);
    Analyzer analyzer;
    auto r = analyzer.analyze(e, m, geo);
    check(r.singles.origins == std::vector<std::array<int, 3>>{{27, b, 1}, {53, a, 1}} &&
              analyzer.cells[a].ring_singles == 1 && r.singles.local.value == 2 &&
              r.singles.joint[2].value >= 0 && r.singles.direct.value >= 0,
          "陆海同种、接缝或哨兵误判");
    m.resource[land] = -1;
    m.resource[a] = 27;
    r = analyzer.analyze(e, m, geo);
    check(r.singles.origins.empty() && r.singles.local.value == 0 && r.singles.direct.value == -1 &&
              r.singles.joint[0] == r.best[BestThree],
          "水上孤品、重复产地或跨层缓存误计");
}
void manual() {
    Grid g(12, 10);
    Analyzer a;
    a.cells.resize(g.n);
    Geography geo;
    geo.nearby.resize(g.n);
    auto empty = a.aggregate(g.rings, geo, true);
    for (const auto &p : empty.best) check(p.value == -1 && !p.ties, "空榜出现零值");
    a.cells[0].center = true;
    a.cells[0].luxury = true;
    a.cells[0].food_production = 100;
    a.cells[11].food_production = 0;
    a.cells[1].food_production = 0;
    auto partial = a.aggregate(g.rings, geo, true);
    check(partial.best[Luxury].value == 0 && partial.best[BestThree].value == -1,
          "中心计入、越界或缺失值错误");
    a.cells[12].food_production = 0;
    a.cells[11].luxury = true;
    auto zero = a.aggregate(g.rings, geo, true);
    check(zero.best[Mix1].value == 0 && zero.best[Mix1].pos == Position{0, 1, 11, 12} &&
              zero.best[Mix0].value < 0,
          "跨接缝、同分或零产出错误");
    Grid wide(36, 10);
    a.cells.assign(wide.n, {});
    geo.nearby.assign(wide.n, 0);
    for (auto [i, score, lux] : {std::array{144, 18, 0}, std::array{156, 15, 4}, std::array{168, 17, 3}}) {
        a.cells[i].center = true;
        for (int k = 0; k < 3; ++k) a.cells[wide.rings[i][k]].food_production = score / 3 + (k < score % 3);
        for (int k = 0; k < lux; ++k) a.cells[wide.rings[i][k]].luxury = true;
    }
    auto mix = a.aggregate(wide.rings, geo, true);
    check(mix.best[BestThree].value == 18 && mix.best[Luxury].value == 4 && mix.best[Mix3].value == 17 &&
              mix.joint[4].value == 15 && mix.joint[3].value == 17,
          "组合错误地拼接了异地指标");
}
} // 匿名命名空间
int main() {
    try {
        manual();
        singleton_fixture();
        no_bonus();
        for (const auto &info : map_scripts()) {
            const auto map = info.script;
            switching(map);
            for (int size = 0; size < 6; ++size) {
                Config c;
                c.script = map;
                c.size = size;
                compare(c, size == 5 ? 50 : 12345);
            }
        }
        compare({5, 1, 1, 3, 3, 2, 1, true}, 923783730);
        compare({}, 392215087);
        std::cout << "独立逐址复算 " << map_scripts().size() * 6 + 2 << " 张图、人工边界和 "
                  << map_scripts().size() << " 个脚本 18 层正逆切换通过。\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
