#include "leader_data.hpp"
#include "city_data.hpp"
#include "starts.hpp"

namespace seedlab {
std::span<const CityState> city_state_pool() {
    return data::cities;
}
std::span<const Leader> leader_pool() {
    return data::pool;
}
const Leader &find_leader(std::string_view name) {
    std::string key(name);
    for (char &ch : key)
        if (ch >= 'a' && ch <= 'z') ch = char(ch - 'a' + 'A');
    if (key == "PETER") key = "PETER_GREAT";
    if (key == "老秦") key = "QIN";
    if (key == "蒸汽英国") key = "VICTORIA_ALT";
    for (auto &l : data::pool)
        if (name == l.name || key == l.key || key == l.key.substr(7)) return l;
    throw std::invalid_argument("未知领袖「" + std::string(name) +
                                "」，请用 seedlab list 查询领袖键或中文全名");
}
namespace starts {
Ints resolve(const StartConfig &options, int ai, StartResult &out, StartTrace *trace) {
    using namespace data;
    static_assert(std::size(pool) == std::size(civilization_index));
    Random game{std::uint32_t(options.game_seed)};
    std::array<bool, std::size(civs)> used{};
    std::array<bool, std::size(pool)> banned{};
    auto draw = [&]() {
        // 先从按键排序的文明抽签，再按原始领袖池顺序抽签。只剩一项也要消耗随机数。
        std::array<int, std::size(civs)> count{};
        int available = 0;
        for (int j = 0; j < int(std::size(pool)); ++j) {
            int c = civilization_index[j];
            if (banned[j] || used[c]) continue;
            if (++count[c] == 1) ++available;
        }
        if (!available) throw std::logic_error("领袖池过小");
        int choice = game.next(available);
        int chosen = 0;
        for (; chosen < int(count.size()); ++chosen) {
            if (count[chosen] && choice-- == 0) break;
        }
        if (chosen == int(count.size())) throw std::logic_error("随机文明下标越界");
        int variant = game.next(count[chosen]);
        for (int j = 0; j < int(std::size(pool)); ++j)
            if (!banned[j] && civilization_index[j] == chosen && variant-- == 0) return j;
        throw std::logic_error("随机领袖下标越界");
    };
    // 随机玩家也从完整池中先抽文明再抽领袖。固定玩家不消耗这两次随机数。
    Ints roster;
    for (int i = 0; i <= ai; ++i) {
        int current = i == 0 && options.leader != "RANDOM" ? int(&find_leader(options.leader) - pool) : draw();
        out.leaders.push_back(pool[current]);
        int civ = civilization_index[current];
        roster.push_back(civ);
        used[civ] = true;
        banned[current] = true;
        for (const auto &[x, y] : conflicts)
            if (x == current || y == current) banned[x] = banned[y] = true;
    }
    out.roster_state = game.state;
    if (trace) trace->roster_state = game.state;
    return roster;
}
namespace {
using Goods = std::vector<std::int8_t>;
bool can_place(const Grid &g, const Map &a, const Goods &goods, int i, int id) {
    return i != g.off && goods[i] == -1 && !a.wonder[i] && !g.adjacent(a.wonder, i, 15) &&
           resource_suitable(a, i, id);
}
// 有序删除抽签。把选中项旋转到前端，保持未选项的相对次序。
template <class List> void draw_order(List &v, Random &r) {
    for (auto it = v.begin(); it != v.end(); ++it) {
        auto winner = it + r.next(unsigned(v.end() - it));
        std::rotate(it, winner, winner + 1);
    }
}
int included(int id, std::initializer_list<int> ids) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}
std::array<int, 2> yields(const Grid &g, const Map &a, int id, int i) {
    if (int w = a.wonder[i]) {
        int food = w == 6 || w == 18 ? 3 : w == 7 || w == 13 ? 2 : w == 28 || w == 36;
        int prod = w == 24 || w == 36 ? 2 : included(w, {18, 25, 28, 38});
        return {food, prod};
    }
    const int b = a.biome[i], f = a.feature[i];
    constexpr int food_base[] = {1, 1, 2, 1, 0, 1, 0}, food_feature[] = {0, 0, 0, 0, 1, 1, 0, 1, 3, 0};
    const int raw_food = food_base[b], raw_prod = (b == 3) + (a.elevation[i] == 1);
    int food = raw_food, prod = raw_prod;
    bool paine = false;
    for (int j : g.links[i])
        if (j != g.off) {
            int w = a.wonder[j];
            paine |= w == 15;
            food += 2 * (w == 12) + (w == 17 || w == 19);
            prod += included(w, {20, 37, 41});
        }
    food += paine * raw_food + (f == 2 && b == 4 ? 2 : food_feature[f]);
    prod += paine * raw_prod + (f == 6 || f == 7);
    food += included(id, {0, 1, 5, 6, 7, 9, 16, 24, 33, 42, 44}) + 2 * included(id, {10, 27, 28, 53});
    prod += included(id, {4, 8, 17, 19, 32, 42, 44, 50}) + 2 * included(id, {41, 46}) + 3 * (id == 45);
    return {food, prod};
}
void prepare(const Grid &g, const Map &a, StartResult &out, Random &r) {
    auto &goods = out.estimated_resource;
    goods = a.resource;
    for (int i : out.land_starts) {
        if (std::find(out.major_fallback.begin(), out.major_fallback.end(), i) != out.major_fallback.end())
            continue;
        if (resource_group(goods[i]) == 'B') goods[i] = -1;
        int sum_f = 0, sum_p = 0, max_f = 0, max_p = 0;
        for (int j : g.links[i])
            if (j != g.off && a.elevation[j] != 2) {
                auto [food, prod] = yields(g, a, goods[j], j);
                sum_f += food;
                sum_p += prod;
                max_f = std::max(max_f, food);
                max_p = std::max(max_p, prod);
            }
        // XP2 食物路径用 Index 比较 Hash，当前规则下没有候选，仍抽一次方向。
        if (sum_f < 7 || max_f < 3) r.next(6);
        if (sum_p >= 5 && max_p >= 2) continue;
        int direction = r.next(6);
        bool placed = false;
        for (int k = 0; k < 6 && !placed; ++k) {
            int j = g.links[i][(direction + k + 5) % 6];
            if (j == g.off) continue;
            std::array<int, 3> ids{2, 4, 8};
            draw_order(ids, r);
            for (int id : ids)
                if (can_place(g, a, goods, j, id)) {
                    goods[j] = static_cast<std::int8_t>(id);
                    placed = true;
                    break;
                }
        }
    }
}

std::span<const data::Bias> rules(int civ) {
    const auto &c = data::civs[civ];
    return {data::biases + c.first, static_cast<std::size_t>(c.count)};
}
// 本机 XP2 原版四张 StartBias 表中只有这五条城邦偏好。键名不随显示名替换。
std::span<const data::Bias> rules(std::string_view key) {
    static constexpr data::Bias coast[] = {{1, 2, 1}}, desert[] = {{1, 2, 4}};
    static constexpr data::Bias rapa[] = {{1, 1, 1}, {1, 2, 1}};
    if (key == "CIVILIZATION_LISBON" || key == "CIVILIZATION_NAN_MADOL") return coast;
    if (key == "CIVILIZATION_NAZCA") return desert;
    if (key == "CIVILIZATION_RAPA_NUI") return rapa;
    return {};
}
int channel_value(const Map &a, const Goods &goods, int channel, int j) {
    const int b = a.biome[j], f = a.feature[j];
    switch (channel) {
    case 0:
        return goods[j];
    case 1:
        return a.wonder[j] ? -1 : f == 2 && b == 2 ? 10 : f == 2 && b == 3 ? 11 : f;
    case 2:
        return b + 8 * a.elevation[j];
    default:
        return a.wet[j];
    }
}
template <bool minor = false>
Ints match_seats(const Grid &g, const Map &a, const Ints &starts, const auto &civs, const Goods &goods,
                 Random &r) {
    if (starts.size() != civs.size()) return {};
    std::vector<Ints> pools(civs.size(), starts);
    int n = int(civs.size());
    auto reserve = [&](auto &&self, int player, int i) -> void {
        for (int j = 0; j < n; ++j)
            if (j != player) {
                auto &pool = pools[j];
                auto it = std::find(pool.begin(), pool.end(), i);
                if (it == pool.end()) continue;
                pool.erase(it);
                if (pool.size() == 1) self(self, j, pool.front());
            }
    };
    std::vector<Ranked> matches;
    auto filter = [&](int p, int ch, std::uint64_t values, int dist) {
        matches.clear();
        const int end = ch == 0 ? dist : dist - 1;
        for (int i : pools[p]) {
            bool valid = false;
            int count = 0;
            for (int u = -dist; u <= end; ++u)
                for (int v = -dist; v <= end; ++v) {
                    int j = g.slot(i, u, v);
                    if (j == g.off) continue;
                    int value = channel_value(a, goods, ch, j);
                    if (value < 0 || !(values & (std::uint64_t{1} << value))) continue;
                    // 地形中心仅增加计数。其余三个通道的中心仅判定是否命中。
                    valid |= j != i || ch != 2;
                    count += j != i || ch == 2;
                }
            if (valid) matches.push_back({i, count});
        }
        if (matches.empty()) return false;
        if (ch == 1 || ch == 2)
            std::stable_sort(matches.begin(), matches.end(),
                             [](auto x, auto y) { return x.score > y.score; });
        pools[p].clear();
        for (auto m : matches) pools[p].push_back(m.index);
        if (matches.size() == 1) reserve(reserve, p, matches[0].index);
        return true;
    };
    constexpr int radius[] = {minor ? 1 : 2, minor ? 2 : 3, minor ? 2 : 3, 1};
    Ints players;
    for (int tier = 1; tier <= 5; ++tier) {
        players.clear();
        // 每条偏好贡献一张签，同一文明可在同一层重复处理。
        for (int j = 0; j < n; ++j)
            for (auto rule : rules(civs[j]))
                if (rule.tier == tier) players.push_back(j);
        draw_order(players, r);
        for (int p : players) {
            std::array<std::uint64_t, 4> masks{};
            for (auto rule : rules(civs[p]))
                if (rule.tier == tier) masks[rule.channel] |= std::uint64_t{1} << rule.value;
            for (int ch = 0; ch < 4; ++ch)
                if (masks[ch] && !filter(p, ch, masks[ch], radius[ch]) && ch == 3)
                    filter(p, ch, masks[ch], 3);
        }
        if (tier == 5) {
            for (int p = 0; p < n; ++p)
                if (pools[p].size() > 1) {
                    auto snapshot = pools[p];
                    for (int i : snapshot)
                        if (std::find(pools[p].begin(), pools[p].end(), i) != pools[p].end())
                            reserve(reserve, p, i);
                }
        } else
            for (int p : players)
                if (pools[p].size() > 1) reserve(reserve, p, pools[p][0]);
    }
    Ints vacant = starts, selected(n, -1);
    for (int p = 0; p < n; ++p)
        for (int i : pools[p]) {
            auto it = std::find(vacant.begin(), vacant.end(), i);
            if (it != vacant.end()) {
                selected[p] = i;
                vacant.erase(it);
                break;
            }
        }
    auto next = vacant.begin();
    for (int &i : selected)
        if (i < 0) i = *next++;
    return selected;
}

// 平衡开局先按资源表顺序、再按坐标顺序移除一格。扫描一次方框即可保留同类型的首格。
// GetPlotXY 不裁剪六角距离。实机移除记录包含编号 0 的香蕉。
void remove_balanced_resource(const Grid &g, Goods &goods, int center) {
    int best = -1;
    for (int u = -3; u <= 3; ++u)
        for (int v = -3; v <= 3; ++v) {
            int j = g.slot(center, u, v);
            if (j == g.off || goods[j] < 0) continue;
            if (best < 0 || goods[j] < goods[best]) best = j;
        }
    if (best >= 0) goods[best] = -1;
}

std::array<int, 11> bonus_order(Random &r) {
    constexpr int ids[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 52};
    std::array<int, 11> order{}, remaining;
    remaining.fill(93);
    int seen = 0, left = 93 * 11;
    while (seen < 11) {
        int index = r.next(left--), k = 0;
        while (index >= remaining[k]) index -= remaining[k++];
        if (remaining[k]-- == 93) order[seen++] = ids[k];
    }
    // 每类首次出现后顺序就已确定，尾部抽签只需推进状态。
    r.skip(left);
    return order;
}
} // 匿名命名空间

Ints assign_city_states(const Grid &g, const Map &a, const StartResult &out,
                        std::span<const std::string_view> roster) {
    // 选城邦位置、清格不抽数。用副本分席，维持原探针的主文明结束状态。
    Random r{out.state};
    return match_seats<true>(g, a, out.minor_starts, roster, out.estimated_resource, r);
}

void assign(const Grid &g, const Map &a, const Config &cfg, const Ints &land_civs, StartResult &out,
            StartTrace *trace) {
    Random r{a.resource_state};
    prepare(g, a, out, r);
    auto &goods = out.estimated_resource;
    if (trace) {
        trace->prepared = goods;
        trace->prepared_state = r.state;
    }
    out.seats = match_seats(g, a, out.land_starts, land_civs, goods, r);
    if (trace) trace->assigned_state = r.state;
    auto place = [&](int center, int id, int radius) {
        for (int u = -radius; u <= radius; ++u)
            for (int v = -radius; v <= radius; ++v) {
                int j = g.slot(center, u, v);
                if (center != j && can_place(g, a, goods, j, id)) {
                    goods[j] = static_cast<std::int8_t>(id);
                    return true;
                }
            }
        return false;
    };
    // 传奇补偿额度由所有陆地起点共享，按分区次序更新。
    int bonus = 5, lux = 3;
    for (int i : out.land_starts) {
        if (cfg.start == 1) remove_balanced_resource(g, goods, i);
        if (cfg.start != 2)
            for (int id : {42, 43})
                if (!place(i, id, 2)) place(i, id, 3);
        if (cfg.start != 3) continue;
        bool divide = false;
        for (int u = -4; u <= 4 && !divide; ++u)
            for (int v = -4; v <= 4; ++v) {
                int j = g.slot(i, u, v);
                if (j != g.off && a.continent[j] != a.continent[i]) {
                    divide = true;
                    break;
                }
            }
        if (divide) --lux;
        bonus += 2 * lux;
        while (bonus > 0) {
            auto order = bonus_order(r);
            bool placed = false;
            for (int id : order) {
                if (!place(i, id, 2)) continue;
                placed = true;
                break;
            }
            if (!placed) break;
            --bonus;
        }
    }
    if (cfg.ley) {
        const auto &targets = out.seats.empty() ? out.land_starts : out.seats;
        // 每个席位都洗牌一次单元素地脉表。放置本身不抽签，合并推进不改变位置。
        r.skip(static_cast<unsigned>(targets.size()));
        for (int i : targets) place(i, 54, 2);
    }
    out.state = r.state;
    out.calls = r.calls;
}
} // 命名空间 starts

std::array<int, 2> Engine::tile_yields(int tile, int resource) const {
    if (tile < 0 || tile >= impl->map.count()) throw std::out_of_range("产出地块越界");
    return starts::yields(*impl, impl->map, resource, tile);
}
} // 命名空间 seedlab
