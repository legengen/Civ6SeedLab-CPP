#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include "resource_rank.hpp"
#include "row_bits.hpp"
namespace seedlab {
namespace {
struct Rule {
    std::string_view name;
    char group{};
    int land{}, water{}, terrain{}, feature{};
};
// 下标采用便携版的内部资源编号。空槽不能参与洗牌，地脉只在生成时归入加成资源。
constexpr auto rules = [] {
    std::array<Rule, 55> r{};
    r[0] = {"香蕉", 'B', 4, 0, 0, 32};
    r[1] = {"牛", 'B', 6, 0, 4, 0};
    r[2] = {"铜", 'B', 4, 0, 37448, 0};
    r[3] = {"螃蟹", 'B', 0, 17, 2, 0};
    r[4] = {"鹿", 'B', 4, 0, 6144, 64};
    r[5] = {"鱼", 'B', 0, 23, 2, 128};
    r[6] = {"大米", 'B', 6, 0, 4, 1040};
    r[7] = {"羊", 'B', 4, 0, 4680, 0};
    r[8] = {"石头", 'B', 10, 0, 12, 0};
    r[9] = {"小麦", 'B', 10, 0, 32, 2052};
    r[10] = {"柑橘", 'L', 2, 0, 36, 0};
    r[11] = {"可可豆", 'L', 2, 0, 0, 32};
    r[12] = {"咖啡", 'L', 2, 0, 4, 32};
    r[13] = {"棉花", 'L', 2, 0, 36, 3076};
    r[14] = {"钻石", 'L', 2, 0, 4680, 32};
    r[15] = {"染料", 'L', 2, 0, 0, 96};
    r[16] = {"皮草", 'L', 2, 0, 2048, 64};
    r[17] = {"石膏", 'L', 2, 0, 4704, 0};
    r[18] = {"熏香", 'L', 2, 0, 288, 0};
    r[19] = {"象牙", 'L', 2, 0, 352, 96};
    r[20] = {"玉", 'L', 2, 0, 2084, 0};
    r[21] = {"大理石", 'L', 2, 0, 76, 0};
    r[22] = {"水银", 'L', 2, 0, 32, 0};
    r[23] = {"珍珠", 'L', 0, 1, 2, 0};
    r[24] = {"盐", 'L', 2, 0, 2336, 0};
    r[25] = {"丝绸", 'L', 2, 0, 0, 64};
    r[26] = {"银", 'L', 2, 0, 6912, 0};
    r[27] = {"香料", 'L', 2, 0, 0, 96};
    r[28] = {"糖", 'L', 2, 0, 0, 3092};
    r[29] = {"茶叶", 'L', 2, 0, 12, 0};
    r[30] = {"烟草", 'L', 2, 0, 36, 96};
    r[31] = {"松露", 'L', 2, 0, 0, 112};
    r[32] = {"鲸鱼", 'L', 0, 1, 2, 0};
    r[33] = {"葡萄酒", 'L', 2, 0, 36, 64};
    r[40] = {"铝", 'S', 7, 0, 800, 32};
    r[41] = {"煤", 'S', 10, 0, 72, 64};
    r[42] = {"马", 'S', 11, 0, 36, 0};
    r[43] = {"铁", 'S', 10, 0, 4680, 0};
    r[44] = {"硝石", 'S', 10, 0, 2340, 3072};
    r[45] = {"石油", 'S', 10, 8, 18690, 20};
    r[46] = {"铀", 'S', 5, 0, 56172, 96};
    r[49] = {"琥珀", 'L', 2, 1, 2, 96};
    r[50] = {"橄榄", 'L', 2, 0, 4, 0};
    r[51] = {"海龟", 'L', 0, 5, 0, 128};
    r[52] = {"玉米", 'B', 6, 0, 36, 3072};
    r[53] = {"蜂蜜", 'L', 2, 0, 36, 0};
    r[54] = {"地脉", 'B', 10, 0, 7020, 0};
    return r;
}();
using Mask = std::uint64_t;
static_assert(rules.size() <= 64);
constexpr Mask bit(int id) {
    return Mask{1} << id;
}
// 将每种资源允许的类型反向编译为每类地块允许的资源。占用、邻接等条件不进静态表。
constexpr auto eligibility = [] {
    struct {
        std::array<Mask, 17> terrain{};
        std::array<Mask, 12> feature{};
        Mask luxuries{}, sea_bonus{}, sea_other{};
    } table;
    for (int id = 0; id < int(rules.size()); ++id) {
        for (int t = 0; t < int(table.terrain.size()); ++t)
            if (rules[id].terrain & (1 << t)) table.terrain[t] |= bit(id);
        for (int f = 0; f < int(table.feature.size()); ++f)
            if (rules[id].feature & (1 << f)) table.feature[f] |= bit(id);
        if (rules[id].group == 'L') table.luxuries |= bit(id);
        if (rules[id].water) (rules[id].group == 'B' ? table.sea_bonus : table.sea_other) |= bit(id);
    }
    return table;
}();
Mask suitable_resources(const Map &a, int i) {
    int b = a.biome[i], f = a.feature[i];
    if (f == 2) f = b == 2 ? 10 : b == 3 ? 11 : 2;
    if (f) return eligibility.feature[f];
    return eligibility.terrain[a.land[i] ? 2 + 3 * (b - 2) + a.elevation[i] : b];
}
} // 匿名命名空间
bool resource_suitable(const Map &a, int i, int id) {
    return (suitable_resources(a, i) & bit(id)) != 0;
}
std::string_view resource_name(int id) {
    return id >= 0 && id < int(rules.size()) ? rules[id].name : std::string_view{};
}
char resource_group(int id) {
    return id == 54 ? 'Y' : id >= 0 && id < int(rules.size()) ? rules[id].group : 0;
}
void Engine::Impl::extras() {
    SEEDLAB_PROFILE_SCOPE(resource_extras);
    auto &a = map;
    auto &f = a.feature;
    queue.clear();
    pending.clear();
    int oases = 0;
    const int quota = (generator->rules.oasis + int(std::floor(rain_delta / 4.))) * cover_tiles;
    for (int base = 0; base < n; base += w) {
        auto sites = row_equal(&a.land[base], w, 1) & ~row_equal(&a.elevation[base], w, 2) &
                     row_equal(&a.wonder[base], w, 0) & row_equal(&f[base], w, 0);
        each_bit(sites, base, [&](int i) {
            if (a.biome[i] == 4 && !a.elevation[i] && !a.wet[i] && 100 * oases <= quota) {
                bool ok = true;
                for (int j : links[i])
                    if (j != off && ((!a.land[j] && !a.lake[j]) || f[j] || a.wonder[j] || a.wet[j])) {
                        ok = false;
                        break;
                    }
                if (ok && rng.next(4) == 1) {
                    ++oases;
                    f[i] = 8;
                    return;
                }
            }
            // 建湖和奇观只会删除陆地。异洲格不会更近，只需从原来的最近环向外复查。
            bool edge = false;
            if (const int d = a.boundary[i])
                for (int k = 3 * d * (d - 1); k < 36; ++k) {
                    int j = rings[i][k];
                    if (a.land[j] && a.continent[j] != a.continent[i]) {
                        edge = true;
                        break;
                    }
                }
            (edge ? queue : pending).push_back(i);
        });
    }
    int remaining = (cover_tiles + 199) / 200;
    for (auto *pool : {&queue, &pending}) {
        if (!remaining) break;
        while (remaining && !pool->empty()) {
            int k = rng.next(unsigned(pool->size()));
            f[(*pool)[k]] = 9;
            pool->erase(pool->begin() + k);
            --remaining;
        }
        rng.skip(unsigned(pool->size()));
    }
    a.resource_calls[0] = rng.calls;
}
void Engine::Impl::lowlands() {
    SEEDLAB_PROFILE_SCOPE(resource_lowlands);
    auto &a = map;
    a.lowland.assign(n, -1);
    if (cfg.script == MapScript::InlandSea) return;
    ranks.clear();
    // 两套评分都按一基排名决定海平面上升时被淹没的档次。
    const auto tier = [](int rank, int count) {
        return 3 * rank <= count ? 0 : 3 * rank <= 2 * count ? 1 : 2;
    };
    // 原始有独立的沿海低地算法，允许临湖，沼泽没有固定分，配额也从 45% 增至 68%。
    if (cfg.script == MapScript::Primordial) {
        for (int i = 0; i < n; ++i) {
            if (a.elevation[i] || a.wonder[i] || a.feature[i] == 2 || a.lake[i] ||
                adjacent(a.feature, i, 1))
                continue;
            const bool lake = adjacent(a.lake, i, 1);
            if (!lake && !(a.land[i] && neighbors[i][Neighbors::coast])) continue;
            int score = 500 + 250 * (lake && a.feature[i] != 4) + 200 * a.wet[i];
            for (int j : links[i])
                if (j != off) {
                    if (a.wonder[j]) {
                        score = 0;
                        break;
                    }
                    score +=
                        50 * ((a.feature[j] == 4 || a.feature[j] == 2) + !a.land[j]) - 25 * a.elevation[j];
                }
            if (score > 0) ranks.push_back({i, score});
        }
        sort_ranked(ranks);
        const int count = int(ranks.size()) * 68 / 100;
        for (int j = 0; j < count; ++j)
            a.lowland[ranks[j].index] = tier(j + 1, count);
        return;
    }
    // 先按行找临水的平地，只有这些格需要检查实际海岸是否可通行。临湖和邻火山直接排除。
    const RowGrid grid(*this);
    RowGrid::Plane water{}, forbidden{};
    for (int y = 0, base = 0; y < h; ++y, base += w) {
        water[y + 1] = row_equal(&a.land[base], w, 0);
        forbidden[y + 1] = row_equal(&a.feature[base], w, 1) | row_equal(&a.lake[base], w, 1);
    }
    for (int y = 0, base = 0; y < h; ++y, base += w) {
        auto sites = grid.neighbors(water[y], water[y + 1], water[y + 2], y) & ~water[y + 1] &
                     ~grid.neighbors(forbidden[y], forbidden[y + 1], forbidden[y + 2], y) &
                     row_equal(&a.elevation[base], w, 0) & row_equal(&a.wonder[base], w, 0) &
                     ~row_equal(&a.feature[base], w, 2);
        each_bit(sites, base, [&](int i) {
            if (!neighbors[i][Neighbors::coast]) return;
            if (a.feature[i] == 4) {
                ranks.push_back({i, 1000});
                return;
            }
            int score = 500 + 200 * a.wet[i];
            for (int j : links[i])
                if (j != off) {
                    if (a.wonder[j] && !a.land[j]) {
                        score = 0;
                        break;
                    }
                    if (!a.land[j] || a.feature[j] == 4 || a.feature[j] == 2) score += 50;
                    if (a.elevation[j]) score -= 50;
                }
            if (score > 0) ranks.push_back({i, score});
        });
    }
    int count = int(ranks.size()) * 45 / 100;
    sort_ranked_prefix(ranks, count);
    for (int j = 0; j < count; ++j)
        a.lowland[ranks[j].index] = tier(j + 1, count);
}
bool Engine::Impl::resources(const std::function<bool(const Map &)> &accept) {
    auto &a = map;
    SEEDLAB_PROFILE_SCOPE(resource_index);
    const auto &settings = generator->rules;
    // XP2 的 Resource_SeaLuxuries 和 Resource_SeaStrategics。行按档位，列按决斗至巨大。
    constexpr int sea_luxuries[][6] = {
        {0, 0, 0, 0, 0, 0}, {1, 1, 1, 2, 2, 2}, {1, 2, 2, 2, 3, 3}, {2, 2, 3, 3, 4, 4}};
    constexpr int sea_strategics[] = {0, 1, 1, 1}; // 同一档位的战略类型数不随尺寸变化。
    const int preset = settings.water_preset;
    const auto &ids = a.continent_ids;
    const double target = (30 + 3 * (cfg.resources - 2)) / 100.;
    auto &out = a.resource;
    auto &adj = bytes[2];
    // 切换资源设置或预筛拒绝后必须重建地块的资源资格。
    auto &eligible = valid;
    eligible.resize(n + 2);
    auto &sea_bonus = queue;
    out.assign(n, -1);
    sea_bonus.clear();
    for (auto &zone : coastal_candidates) zone.clear();
    for (auto &region : regions) region.clear();
    std::fill(adj.begin(), adj.end(), 0);
    Ints order(ids.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int x, int y) { return ids[x] < ids[y]; });
    for (int i = 0; i < n; ++i) {
        const auto near = neighbors[i];
        const bool paine = near[Neighbors::wonder] && adjacent(a.wonder, i, 15);
        auto mask = paine || a.wonder[i] ? Mask{} : suitable_resources(a, i);
        if (a.lake[i]) mask &= ~bit(32);
        if (!near[Neighbors::land]) mask &= ~bit(49);
        // 陆地奢侈与海上候选禁邻冰；陆地战略和加成资源不受此限。
        if (near[Neighbors::ice]) mask &= ~eligibility.luxuries;
        eligible[i] = mask;
        if (a.continent[i] >= 0) regions[a.continent[i]].push_back(i);
    }
    // 海洋加成不禁邻冰，也不按纬度分组。单独保留这一列序，等陆地加成放完再检查占用。
    int shoals = 0;
    for (int i : columns) {
        if (eligible[i] & eligibility.sea_bonus) sea_bonus.push_back(i);
        if (a.land[i] || neighbors[i][Neighbors::ice]) continue;
        shoals += a.biome[i] == 1;
        if (!(eligible[i] & eligibility.sea_other)) continue;
        const double lat = std::abs(coords[i].y - h / 2) * 200. / h;
        if (lat > 35.1 && lat < 100) coastal_candidates[1].push_back(i);
        if (lat > 0 && lat < 35) coastal_candidates[0].push_back(i);
    }
    auto select = [&](char group, bool sea) {
        Ints pool;
        for (int id = 0; id < int(rules.size()); ++id) {
            const Rule &r = rules[id];
            if (r.group == group && (sea ? r.water : r.land) && (id != 54 || cfg.ley)) pool.push_back(id);
        }
        return pool;
    };
    auto shuffle = [&](Ints &pool) {
        // 按原顺序从剩余项中抽取。旋转把中选项移至前端，不能直接交换两项。
        for (int i = 0; i < int(pool.size()); ++i) {
            auto pos = pool.begin() + i + rng.next(unsigned(pool.size()) - i);
            std::rotate(pool.begin() + i, pos, pos + 1);
        }
    };
    // 一趟把同一批地块分发给各资源，保留输入顺序。排在前面的资源可能占用后续候选，
    // 所以这里只做粗选，抽数前仍检查占用、读取最新的邻接计数。
    auto collect = [&](const Ints &list, const Ints &pool) {
        Mask types = 0;
        for (int id : pool) {
            types |= bit(id);
            resource_candidates[id].clear();
        }
        int valid_count = 0;
        for (int i : list) {
            Mask options = eligible[i] & types;
            valid_count += options != 0;
            for (; options; options &= options - 1)
                resource_candidates[std::countr_zero(options)].push_back(i);
        }
        return valid_count;
    };
    auto set = [&](int id, int i) {
        eligible[i] = 0;
        out[i] = static_cast<std::int8_t>(id);
        for (int j : links[i])
            if (j != off) ++adj[j];
    };
    static const ResourceRank luxury_keys(3.75), bonus_keys(1.1);
    static const ResourceRank strategic_keys[]{ResourceRank(10), ResourceRank(15), ResourceRank(20)};
    auto rank = [&](const Ints &list, int id, double want, const ResourceRank &table, bool cap = true) {
        choices.clear();
        const Mask type = bit(id);
        for (int i : list)
            if (eligible[i] & type) {
                // 先抽分再检查拥挤上限。顺序颠倒会改变后续所有资源。
                const int draw = rng.next(100);
                if (!cap || adj[i] <= 1) choices.push_back({i, table.keys[adj[i]][draw]});
            }
        int count = std::min(int(want), int(choices.size()));
        // 同一资源的候选先统一评分，写入只置占用并增加邻格计数，批内顺序不影响结果。
        sort_ranked_prefix<false>(choices, count);
        for (int j = 0; j < count; ++j) set(id, choices[j].index);
    };
    // 高地和内海的海洋资源档为 1：非传奇开局先将陆地奢侈配额减半。
    SEEDLAB_PROFILE_NEXT(resource_luxuries);
    const double lux_divisor = preset == 1 && cfg.start != 3 ? 8 : 4;
    auto pool = select('L', false);
    shuffle(pool);
    for (int k : order) {
        const auto &list = regions[k];
        int j = 0;
        for (int count = 0; count < 4 && !pool.empty(); ++count) {
            if (j >= int(pool.size())) j = 0;
            int id = pool[j];
            pool.erase(pool.begin() + j);
            ++j;
            rank(list, id, std::max(1., list.size() * target * .1933 / lux_divisor), luxury_keys);
        }
    }
    a.resource_calls[1] = rng.calls;
    auto coastal = [&](bool luxury) {
        auto sea = select(luxury ? 'L' : 'S', true);
        shuffle(sea);
        const int amount = luxury ? sea_luxuries[preset - 1][cfg.size] : sea_strategics[preset - 1];
        if (!amount) return; // 无配额时也要先洗牌。
        const int step = (amount + 1) / 2;
        bool odd = amount % 2;
        const double quota = target * shoals * (luxury ? .1933 : .217) / step / (luxury ? 2 : 12);
        const double factor = target > .3 ? 1.5 : target < .3 ? (luxury ? 4 : 2.5) : 3;
        for (bool pole : {true, false})
            for (int p = 0; p < step; ++p) {
                if (p >= int(sea.size())) return;
                int id = sea[p], placed = 0, weight = luxury ? rules[id].water : 1;
                for (int i : coastal_candidates[pole]) {
                    if (placed > quota * weight) break;
                    if (!(eligible[i] & bit(id))) continue;
                    double s = rng.next(unsigned(15 * quota + 300)) / ((1 + adj[i]) * factor);
                    if (s * weight >= 85 + 5 * quota) {
                        if (placed == 0) {
                            if (odd)
                                odd = false;
                            else
                                sea.erase(sea.begin());
                        }
                        set(id, i);
                        ++placed;
                    }
                }
            }
    };
    coastal(true);
    a.resource_calls[2] = rng.calls;
    // XP2 后面只填空位和清理加成资源，所有奢侈品（包括海上的琥珀）至此已定。
    if (accept && !accept(a)) return false;
    SEEDLAB_PROFILE_NEXT(resource_strategics);
    auto strategic = select('S', false);
    int freq = 0;
    for (int id : strategic) freq += rules[id].land;
    // 权重全相同，省略洗牌结果，但必须推进抽取次数。平衡与标准开局使用不同长度。
    rng.skip(!settings.default_resource_start && cfg.start == 1 ? unsigned(ids.size()) : 7u);
    for (int k : order) {
        const auto &list = regions[k];
        shuffle(strategic);
        collect(list, strategic);
        ranks.clear();
        for (int id : strategic) ranks.push_back({id, 0});
        sort_ranked(ranks);
        for (auto [id, score] : ranks)
            rank(resource_candidates[id], id,
                 std::max(1., list.size() * target * .217 * rules[id].land / freq),
                 strategic_keys[cfg.resources - 1]);
    }
    a.resource_calls[3] = rng.calls;
    coastal(false);
    SEEDLAB_PROFILE_NEXT(resource_bonus);
    for (bool sea : {false, true}) {
        auto bonus = select('B', sea);
        shuffle(bonus);
        std::array<int, 64> counts{};
        const int valid_count = collect(sea ? sea_bonus : columns, bonus);
        for (int id : bonus) counts[id] = int(resource_candidates[id].size());
        int total = 0;
        auto weight = [&](int id) { return sea ? rules[id].water : rules[id].land; };
        ranks.clear();
        // 参考实现按一基序号查计数，不能改成按资源编号查。
        for (int j = 0; j < int(bonus.size()); ++j) {
            total += weight(bonus[j]);
            ranks.push_back({bonus[j], -counts[j + 1]});
        }
        sort_ranked(ranks);
        const double quota = target * valid_count * .5897 / total * (sea ? settings.water_bonus : 1);
        for (auto [id, score] : ranks) rank(resource_candidates[id], id, quota * weight(id), bonus_keys, false);
    }
    SEEDLAB_PROFILE_NEXT(resource_cleanup);
    // 就地删除过密的加成资源，后续格要看到前一格已删除的结果。
    for (int i : columns)
        if (out[i] >= 0 && rules[out[i]].group == 'B') {
            int same = 0;
            for (int j : links[i]) same += j != off && out[j] == out[i];
            if (same >= 2) out[i] = -1;
        }
    a.resource_calls[4] = rng.calls;
    return true;
}
} // 命名空间 seedlab
