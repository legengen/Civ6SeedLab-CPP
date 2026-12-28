#include "diagnostics/profile.hpp"
#include "starts.hpp"
#include "maps/generator.hpp"
#include <unordered_map>

namespace seedlab {
namespace {
using Goods = std::vector<std::int8_t>;
using Fertility = std::vector<std::int16_t>;
using Flags = std::vector<std::uint16_t>;
bool supplies_water(int id) {
    return id == 8 || id == 39 || id == 40 || id == 44;
}

// 只有最近一次区域重算时已是水域的湖格才供水；地貌本身的供水属性另算。
bool neighbor_water(const Map &a, const Layer &region_land, int i) {
    return (a.lake[i] && !region_land[i]) || a.feature[i] == 8 || supplies_water(a.wonder[i]);
}

// 主文明和城邦共用相同的分区快照，分别读取天然资源和开局补偿后的资源。
struct SiteContext {
    const Grid &g;
    const Map &a;
    const Layer &region_land;
    const Config &cfg;
    int major_margin;
    bool water_map;
    Flags site_flags(const Goods &, int majors, int minors, const Ints *taken = nullptr) const;
    Fertility fertility(const Goods &) const;
};

// 资格由位标记累加。即使一格已失败，也要记录其余原因供回退分级使用。
Flags SiteContext::site_flags(const Goods &goods, int majors, int minors, const Ints *taken) const {
    SEEDLAB_PROFILE_SCOPE(start_flags);
    const bool minor = taken != nullptr, legend = cfg.start == 3;
    const int margin = (major_margin * g.h + 99) / 100;
    const int balanced = cfg.start == 1, defaults = map_size(cfg.size).ai + 1;
    const bool luxury = !minor && (defaults * 5 + 3) / 4 + defaults * 3 / 2 > majors + minors;
    Flags flags(g.n);
    // 从稀疏的奇观与奢侈格反向标记轴坐标方框，保留方框角点和东西接缝。
    const auto mark = [&](int center, int radius, int bit, bool hex) {
        for (int u = -radius; u <= radius; ++u)
            for (int v = -radius; v <= radius; ++v) {
                if (hex && norm(u, v) > radius) continue;
                int j = g.slot(center, u, v);
                if (j != g.off) flags[j] |= bit;
            }
    };
    if (!legend)
        for (const auto &w : a.wonders)
            for (int i : w.tiles()) mark(i, minor ? 3 : 2, 32, false);
    if (luxury) {
        for (int i = 0; i < g.n; ++i)
            if (resource_group(goods[i]) == 'L') mark(i, 2, 64, false);
        for (auto &f : flags) f ^= 64;
    }
    if (minor)
        for (int i : *taken) mark(i, water_map ? 5 : 6, 128, true);
    for (int i = 0; i < g.n; ++i) {
        auto &f = flags[i];
        if (!a.land[i] || impassable(a, i) || a.feature[i] == 1) {
            f = 1;
            continue;
        }
        if (a.feature[i] == 8) f |= 256;
        int y = i / g.w;
        if (minor ? y == 0 : !margin || y <= margin || y > g.h - margin) f |= 2;
        int imp = 0, water = 0, desert = a.biome[i] == 4, snow = a.biome[i] == 6;
        // 淡水搜索包含中心。青春之泉本格也能成为有水的陆地起点。
        bool access = a.wet[i] || supplies_water(a.wonder[i]) || a.feature[i] == 8;
        for (int j : g.links[i]) {
            if (j == g.off) continue;
            const bool blocked = impassable(a, j);
            imp += blocked;
            if (!a.land[j]) {
                ++water;
                access |= !blocked; // 沿海资格独立于淡水来源。
            }
            access |= neighbor_water(a, region_land, j);
            if (a.elevation[j] != 2) {
                desert += a.biome[j] == 4;
                snow += a.biome[j] == 6;
            }
        }
        if (!access && !minor) f |= 4;
        if (minor ? imp >= (water_map ? 6 : 4) || water >= 5 || (!water_map && water + imp >= 6) || snow > 2
                  : imp >= 2 - balanced || (!water_map && water + imp >= 4 - balanced) ||
                        water >= 3 - balanced || desert > 2 - balanced || snow > 1 - balanced)
            f |= 8;
        if (goods[i] >= 0 && resource_group(goods[i]) != 'B') f |= 16;
    }
    return flags;
}

Fertility SiteContext::fertility(const Goods &goods) const {
    SEEDLAB_PROFILE_SCOPE(start_fertility);
    constexpr int resource_yield[] = {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 4, 3, 2, 3, 3, 2, 3, 3, 2,
                                      3, 2, 2, 2, 2, 3, 2, 3, 4, 4, 2, 2, 3, 3, 3, 0, 0, 0, 0,
                                      0, 0, 2, 4, 4, 2, 4, 6, 4, 0, 0, 2, 3, 2, 2, 4, 0};
    constexpr int terrain[] = {2, 3, 4, 4, 0, 2, 0}, feature[] = {0, 0, 0, 0, 2, 2, 2, 4, 7, 2};
    constexpr auto special = [] {
        std::array<int, 46> v{};
        v[6] = v[18] = 10;
        v[7] = 13;
        v[8] = 12;
        v[24] = 6;
        v[44] = 16;
        for (int k : {9, 13, 25, 28, 36, 38, 42}) v[k] = 8;
        return v;
    }();
    constexpr auto nearby = [] {
        std::array<int, 46> v{};
        for (int k : {10, 20, 21, 26, 41}) v[k] = 2;
        for (int k : {11, 12, 16, 19, 27, 37}) v[k] = 4;
        v[14] = 3;
        v[17] = v[23] = 5;
        v[22] = 8;
        v[43] = 10;
        v[45] = 7;
        return v;
    }();
    Fertility base(g.n);
    for (int i = 0; i < g.n; ++i) {
        const int b = a.biome[i], elevation = a.elevation[i], f = a.feature[i], nw = a.wonder[i],
                  id = goods[i];
        if (b == 6 || elevation == 2) continue;
        // 孤立冰格没有海岸基础产出，但仍计算邻山。邻格也有冰则整格清零。
        const int raw = f == 3 ? 0 : terrain[b] + 2 * elevation;
        int val = nw ? special[nw] : raw + (f == 2 && b == 4 ? 4 : feature[f]);
        if (id >= 0)
            val += resource_yield[id] + 5 * (resource_group(id) == 'L') + 5 * (id == 42 || id == 43);
        if (b == 5) val -= 5;
        // 供水来源包含本格。能否获得淡水肥力由受益格本身决定。
        bool water = a.wet[i] || f == 8 || supplies_water(nw);
        bool natural = false, iced = false, paine = false;
        for (int j : g.links[i]) {
            if (j == g.off) continue;
            iced |= a.feature[j] == 3;
            water |= neighbor_water(a, region_land, j);
            val += a.elevation[j] == 2;
            if (int w = a.wonder[j]) {
                natural = true;
                if (!nw) {
                    val += nearby[w];
                    // 原生计算在地形翻倍后清除奇观本格的地形产出。百内两格不能彼此加倍。
                    paine |= w == 15;
                }
            }
        }
        // 水格与不可通行的奇观本格不领淡水分，仍可为邻格供水。山脉已在循环开头排除。
        const bool fresh = a.land[i] && !impassable_wonder[nw] && water;
        val += paine * raw + 2 * fresh + (a.wet[i] != 0) + natural;
        if (!iced) base[i] = static_cast<std::int16_t>(std::max(0, val));
    }
    return base;
}

// 原生排序在耗尽分区深度时改用小根堆，同分取右子节点。
template <class T, class Score> void region_heap(std::span<T> a, Score score) {
    auto adjust = [&](int root, int size) {
        auto saved = std::move(a[root]);
        int i = root;
        while (2 * i + 1 < size) {
            int child = 2 * i + 1;
            if (child + 1 < size && score(a[child + 1]) <= score(a[child])) ++child;
            a[i] = std::move(a[child]);
            i = child;
        }
        while (i > root && score(saved) < score(a[(i - 1) / 2])) {
            a[i] = std::move(a[(i - 1) / 2]);
            i = (i - 1) / 2;
        }
        a[i] = std::move(saved);
    };
    int n = int(a.size());
    for (int i = n / 2; i > 0; --i) adjust(i - 1, n);
    while (n > 1) {
        std::swap(a[0], a[--n]);
        adjust(0, n);
    }
}

// 原生分区与海洋候选共用同一套排序，和 Lua 对区内地块的排序不同。
// 小区间用稳定插入，大区间先按三数中值双向交换，同分项也移动。海洋只需首项。
template <class T, class Score>
void region_order(std::vector<T> &rows, Score score, bool first_only = false) {
    if (rows.size() < 2) return;
    const auto sort = [&](auto &&self, std::span<T> a, int depth) -> void {
        while (a.size() > 28 && depth > 0) {
            --depth;
            const auto first = score(a.front()), last = score(a.back());
            const auto pivot =
                std::clamp(score(a[a.size() / 2]), std::min(first, last), std::max(first, last));
            int left = 0, right = int(a.size()) - 1;
            for (;;) {
                while (score(a[left]) > pivot) ++left;
                while (score(a[right]) < pivot) --right;
                if (left >= right) break;
                std::swap(a[left++], a[right--]);
            }
            if (!first_only) self(self, a.subspan(left), depth);
            a = a.first(left);
        }
        if (!depth) return region_heap(a, score);
        if (first_only) {
            auto best = std::max_element(a.begin(), a.end(),
                                         [&](const T &x, const T &y) { return score(x) < score(y); });
            if (best != a.begin()) std::iter_swap(a.begin(), best);
            return;
        }
        for (std::size_t i = 1; i < a.size(); ++i) {
            if (score(a[i]) <= score(a[i - 1])) continue;
            auto item = std::move(a[i]);
            std::size_t j = i;
            do {
                a[j] = std::move(a[j - 1]);
                --j;
            } while (j && score(a[j - 1]) < score(item));
            a[j] = std::move(item);
        }
    };
    sort(sort, rows, 2 * (int(std::bit_width(rows.size())) - 1));
}

struct Region {
    int lo_x{}, hi_x{}, lo_y{}, hi_y{};
    bool left{}, right{}, bottom{}, top{}, mainland{true};
    Ints cells;
    int score{}, count{};
};
using Regions = std::vector<Region>;
Regions land_regions(const Grid &g, const Map &a, const Layer &land, const Fertility &base) {
    SEEDLAB_PROFILE_SCOPE(start_regions);
    Ints area(g.n, -1), queue;
    int largest = -1, largest_size = 0;
    for (int i = 0; i < g.n; ++i)
        if (area[i] < 0) {
            area[i] = i;
            queue.clear();
            queue.push_back(i);
            for (std::size_t k = 0; k < queue.size(); ++k)
                for (int j : g.links[queue[k]])
                    if (j != g.off && area[j] < 0 && land[j] == land[i]) {
                        area[j] = i;
                        queue.push_back(j);
                    }
            if (a.script == MapScript::Terra && land[i] && int(queue.size()) > largest_size) {
                largest = i;
                largest_size = int(queue.size());
            }
        }
    Regions out;
    std::unordered_map<int, std::size_t> ids;
    for (int i = 0; i < g.n; ++i)
        if (a.continent[i] >= 0) {
            const int x = i % g.w, y = i / g.w;
            const auto [pos, added] = ids.try_emplace(a.continent[i] * g.n + area[i], out.size());
            if (added) {
                auto &r = out.emplace_back();
                r.mainland = a.script != MapScript::Terra || area[i] == largest;
                r.lo_x = r.hi_x = x;
                r.lo_y = r.hi_y = y;
            }
            auto &r = out[pos->second];
            r.cells.push_back(i);
            r.score += base[i];
            // 每格最多更新一条边界。独立更新两轴会改变后续切分。
            if (x < r.lo_x)
                r.lo_x = x;
            else if (x > r.hi_x)
                r.hi_x = x;
            else if (y < r.lo_y)
                r.lo_y = y;
            else if (y > r.hi_y)
                r.hi_y = y;
        }
    region_order(out, [](const Region &r) { return r.score; });
    return out;
}

Regions partition(const Grid &g, Regions all, int head, const Fertility &base) {
    SEEDLAB_PROFILE_SCOPE(start_partition);
    constexpr int subdivision[] = {0, 0, 1, -1, 2,  -2, -2, 4,  4,  -3, -4, -4, -4,
                                   8, 8, 8, 8,  -6, -6, 10, 10, -8, -8, -8, -8};
    for (int j = 0; j < head && !all.empty(); ++j) {
        region_order(all, [](const Region &r) { return r.score / (r.count + 1); });
        ++all.front().count;
    }
    Regions parts;
    Ints lines(std::max(g.w, g.h));
    auto divide = [&](auto &&self, Region b) -> void {
        if (b.count <= 1) {
            parts.push_back(std::move(b));
            return;
        }
        const bool y = b.hi_y - b.lo_y >= b.hi_x - b.lo_x;
        const int branch = b.count < int(std::size(subdivision)) ? subdivision[b.count] : (b.count + 1) / 2;
        auto value = [&](int i) { return y ? i / g.w : i % g.w; };
        auto cut = [&](Region &z, int pct) {
            int t = y ? z.lo_y : z.lo_x, hi = y ? z.hi_y : z.hi_x, score = 0;
            // 城邦的首轮总分使用排斥权重，切开后剩余分可能为负，保留向下取整。
            int target = int(std::floor(z.score * pct / 100.));
            std::fill(lines.begin(), lines.end(), 0);
            for (int i : z.cells) lines[value(i)] += base[i];
            while (t < hi && score < target) score += lines[t++];
            Region rest;
            rest.lo_x = z.lo_x;
            rest.hi_x = z.hi_x;
            rest.lo_y = z.lo_y;
            rest.hi_y = z.hi_y;
            // 前段继承所有切边，后段只带新产生的低边标记。
            if (y) {
                z.hi_y = t - 1;
                z.top = true;
                rest.lo_y = t;
                rest.bottom = true;
            } else {
                z.hi_x = t - 1;
                z.right = true;
                rest.lo_x = t;
                rest.left = true;
            }
            // 两段都要保持原格号顺序，局部排名会根据初始位置交换同分项。
            std::size_t kept = 0;
            for (int i : z.cells) {
                if (value(i) < t)
                    z.cells[kept++] = i;
                else
                    rest.cells.push_back(i);
            }
            z.cells.resize(kept);
            z.count = rest.count = std::abs(branch);
            rest.score = z.score - score;
            z.score = score;
            return rest;
        };
        auto rest = cut(b, branch < 0 ? 33 : 50);
        self(self, std::move(b));
        if (branch < 0) {
            auto last = cut(rest, 50);
            self(self, std::move(rest));
            self(self, std::move(last));
        } else
            self(self, std::move(rest));
    };
    for (auto &r : all) divide(divide, std::move(r));
    region_order(parts, [](const Region &r) { return static_cast<std::uint32_t>(r.score); });
    return parts;
}

int local_score(int i, int width, int base, const Region &r) {
    int x = i % width, y = i / width, cx = (r.lo_x + r.hi_x) >> 1, cy = (r.lo_y + r.hi_y) >> 1;
    int rx = r.hi_x - cx, ry = r.hi_y - cy;
    // XP2 的四条切边都与行号 y 比较，横向中心惩罚仍用 x。
    if (!rx || !ry || (r.top && y + 4 > r.hi_y) || (r.bottom && y - 4 < r.lo_y) ||
        (r.right && y + 4 > r.hi_x) || (r.left && y - 4 < r.lo_x))
        return 0;
    int penalty = 10 * std::abs(x - cx) / rx + 10 * std::abs(y - cy) / ry;
    return std::max(0, base * (100 - penalty) / 100);
}
int fallback_level(int flags, bool close, bool minor) {
    if (minor) {
        if (flags & 128) return 1;
        if (close) return 2;
        if (flags & 10) return 3;
        if (flags & 32) return 4;
        return flags & 16 ? 5 : 6;
    }
    if (close) return 1;
    if (flags & 64) return 2;
    if (flags & 4) return 3;
    if (flags & 10) return 4;
    if (flags & 32) return 5;
    return flags & 16 ? 6 : 7;
}
bool contains(const Ints &list, int i) {
    return std::find(list.begin(), list.end(), i) != list.end();
}
void choose(const Map &a, const Regions &regions, const Fertility &base, const Flags &flags, int head,
            Ints &picks, Ints &fallback, Ints *ties, bool minor = false) {
    SEEDLAB_PROFILE_SCOPE(start_choose);
    const auto near = [&](int i) {
        return std::any_of(picks.begin(), picks.end(),
                           [&](int j) { return a.distance(i, j) <= (minor ? 5 : 10); });
    };
    std::vector<Ranked> choices;
    // 主文明只逆序处理前 head 个区，城邦按正序继续到填满或用完全部区域。
    int length = minor ? int(regions.size()) : std::min(head, int(regions.size()));
    for (int k = 0; k < length && int(picks.size()) < head; ++k) {
        const auto &r = regions[minor ? k : length - 1 - k];
        choices.clear();
        choices.reserve(r.cells.size());
        for (int i : r.cells) choices.push_back({i, minor ? base[i] : local_score(i, a.width, base[i], r)});
        sort_ranked(choices);
        int best = -1, score = -1, count = 0;
        for (auto [i, s] : choices) {
            if (best >= 0 && s != score) break;
            if (flags[i] || near(i)) continue;
            if (best < 0) {
                best = i;
                score = s;
            }
            ++count;
            if (!ties) break;
        }
        if (best < 0) {
            int level = -1;
            for (auto [i, s] : choices) {
                // 城邦的最低级回退没有主文明距离门槛，不能在这里擅自改选次优格。
                if ((flags[i] & 1) || contains(picks, i)) continue;
                int stage = fallback_level(flags[i], near(i), minor);
                if (stage > level) {
                    level = stage;
                    best = i;
                }
            }
            if (best >= 0) fallback.push_back(best);
        }
        if (best >= 0) {
            picks.push_back(best);
            if (ties) ties->push_back(count);
        }
    }
}

// 给唯一的毛利席位找海域。线性连续格的计数跨行保留。
Ints ocean_pool(const Grid &g, const Map &a, bool water, bool &separate) {
    auto open = [&](int i) { return !a.biome[i] && !a.wonder[i] && !a.feature[i]; };
    Ints initial, candidates;
    const int radius = water ? 1 : 3;
    int streak = 0, longest = 0;
    for (int i = 0; i < g.n; ++i) {
        streak = open(i) ? streak + 1 : 0;
        longest = std::max(streak, longest);
        if (streak > 2 * radius) initial.push_back(i - radius);
    }
    // 水图按连续海格数、普通图按候选数决定是否独立分区，最终仍尝试写入已有海洋候选。
    separate = water ? longest >= 5 : initial.size() >= 8;
    if (initial.empty()) return {};
    for (int r = radius; r >= 0 && candidates.empty(); --r) {
        for (int i : initial) {
            const auto &ring = g.rings[i];
            if (std::all_of(ring.begin(), ring.begin() + 3 * r * (r + 1),
                            [&](int j) { return j == g.off || open(j); }))
                candidates.push_back(i);
        }
    }
    return candidates;
}
// 原版只取排序首项。右侧分区不再影响第一名，左侧分区则必须保留同分交换。
int ocean_start(const Map &map, const Ints &pool, const Ints &majors) {
    std::vector<Ranked> scores;
    scores.reserve(pool.size());
    for (int i : pool) {
        int distance = map.count();
        for (int j : majors) distance = std::min(distance, map.distance(i, j));
        scores.push_back({i, distance});
    }
    region_order(scores, [](const Ranked &r) { return r.score; }, true);
    return scores.front().index;
}
void choose_minors(const SiteContext &sites, Regions regions, int head, StartResult &out,
                   StartTrace *trace) {
    const auto &g = sites.g;
    auto &goods = out.estimated_resource;
    const auto &major = out.land_starts;
    auto flags = sites.site_flags(goods, int(major.size()), head, &major);
    auto base = sites.fertility(goods), weights = base;
    auto sorted = major;
    std::sort(sorted.begin(), sorted.end());
    int exclusion = 6;
    for (int center : sorted) {
        exclusion >>= 1;
        const int radius = exclusion + 2;
        for (int u = -radius; u <= radius; ++u)
            for (int v = std::max(-radius, -u - radius); v <= std::min(radius, radius - u); ++v) {
                int j = g.slot(center, u, v), d = norm(u, v);
                if (j == g.off) continue;
                int val = d < exclusion ? 0 : base[j] * (1 + d - exclusion) / 4;
                weights[j] = static_cast<std::int16_t>(std::min<int>(weights[j], val));
            }
    }
    for (auto &r : regions) {
        r.count = r.score = 0;
        r.left = r.right = r.top = r.bottom = false;
        for (int i : r.cells) r.score += weights[i];
    }
    auto parts = partition(g, std::move(regions), head, base);
    choose(sites.a, parts, base, flags, head, out.minor_starts, out.minor_fallback, nullptr, true);
    for (int i : out.minor_starts)
        if (!contains(out.minor_fallback, i) && resource_group(goods[i]) == 'B') goods[i] = -1;
    if (trace) {
        trace->minor_flags = std::move(flags);
        trace->minor_fertility = std::move(base);
    }
}
} // 匿名命名空间

bool Engine::fresh_water(int i) const {
    const auto &a = impl->map;
    if (i < 0 || i >= a.count() || !a.land[i] || impassable(a, i)) return false;
    if (a.wet[i] || a.feature[i] == 8 || supplies_water(a.wonder[i])) return true;
    for (int j : impl->links[i])
        if (j != impl->off && neighbor_water(a, impl->region_land, j)) return true;
    return false;
}

CityAssignment Engine::predict_cities(const StartResult &s, std::uint64_t excluded) const {
    const auto &map = impl->map;
    if (map.resource.empty()) throw std::logic_error("请先生成天然资源");
    if (s.estimated_resource.size() != map.resource.size() ||
        std::ranges::any_of(s.minor_starts, [&](int i) { return i < 0 || i >= map.count(); }))
        throw std::invalid_argument("开局资源或城邦坐标与当前地图不符");
    const auto pool = city_state_pool();
    if (excluded >> pool.size()) throw std::invalid_argument("无效的城邦排除位");
    CityAssignment result;
    auto &order = result.roster;
    order.reserve(pool.size());
    for (std::size_t i = 0; i < pool.size(); ++i)
        if (!(excluded & (1ULL << i))) order.push_back(pool[i]);
    if (order.size() < s.minor_starts.size()) throw std::invalid_argument("可用城邦不足");
    // 第一轮没有预设随机城邦槽，只推进游戏流；第二轮重新从原池前向洗牌，包括末次 R(1)。
    Random sync{s.roster_state};
    sync.skip(static_cast<unsigned>(order.size()));
    if (!s.minor_starts.empty())
        for (auto it = order.begin(); it != order.end(); ++it)
            std::iter_swap(it, it + sync.next(static_cast<unsigned>(order.end() - it)));
    result.game_state = sync.state;
    order.resize(s.minor_starts.size());
    std::vector<std::string_view> keys;
    for (const auto &city : order) keys.push_back(city.key);
    result.seats = starts::assign_city_states(*impl, map, s, keys);
    if (result.seats.size() != order.size()) throw std::runtime_error("城邦席位不足，不能分配身份");
    return result;
}

StartResult Engine::predict_starts(const StartConfig &options, StartTrace *trace) {
    populate();
    return predict_prepared(options, trace);
}
StartResult Engine::predict_prepared(const StartConfig &options, StartTrace *trace) const {
    SEEDLAB_PROFILE_SCOPE(starts);
    if (impl->map.resource.empty()) throw std::logic_error("请先生成天然资源");
    const auto &g = *impl;
    const auto &cfg = g.cfg;
    const auto &size = map_size(cfg.size);
    int ai = options.ai == -1 ? size.ai : options.ai;
    int minors = options.minors == -1 ? size.minors : options.minors;
    if (ai < 1 || ai > 19 || minors < 0 || minors > 24)
        throw std::invalid_argument("随机 AI 需为 1–19 个，城邦需为 0–24 个");
    if (trace) *trace = {};
    StartResult out;
    auto civs = starts::resolve(options, ai, out, trace);
    const auto &a = g.map;
    auto maori = std::find_if(out.leaders.begin(), out.leaders.end(),
                              [](const Leader &l) { return l.civilization == "MAORI"; });
    Ints ocean;
    bool separate = false;
    const int ocean_seat = int(maori - out.leaders.begin());
    if (maori != out.leaders.end()) {
        ocean = ocean_pool(g, a, g.generator->rules.water_map, separate);
        if (separate) civs.erase(civs.begin() + ocean_seat);
    }
    int head = int(civs.size());
    const SiteContext sites{
        g, a, g.region_land, cfg, g.generator->rules.major_margin, g.generator->rules.water_map};
    auto flags = sites.site_flags(a.resource, head, minors);
    auto base = sites.fertility(a.resource);
    Regions large, small;
    for (auto &r : land_regions(g, a, g.region_land, base)) {
        if (r.mainland && r.score >= g.generator->rules.major_fertility)
            large.push_back(std::move(r));
        else if (r.score >= g.generator->rules.minor_fertility)
            small.push_back(std::move(r));
    }
    auto regions = partition(g, std::move(large), head, base);
    Ints ties;
    choose(a, regions, base, flags, head, out.land_starts, out.major_fallback, &ties);
    if (trace) {
        trace->flags = std::move(flags);
        trace->fertility = std::move(base);
    }
    if (!ocean.empty()) out.ocean_start = ocean_start(a, ocean, out.land_starts);
    {
        SEEDLAB_PROFILE_SCOPE(start_assign);
        starts::assign(g, a, cfg, civs, out, trace);
    }
    if (!out.seats.empty() && out.ocean_start >= 0) {
        if (separate)
            out.seats.insert(out.seats.begin() + ocean_seat, out.ocean_start);
        else
            out.seats.at(ocean_seat) = out.ocean_start;
    }
    for (std::size_t k = 0; k < out.land_starts.size(); ++k)
        if (out.land_starts[k] == out.player()) out.player_ties = ties[k];
    if (minors) {
        for (auto &r : regions) small.push_back(std::move(r));
        choose_minors(sites, std::move(small), minors, out, trace);
        for (int i : out.minor_fallback)
            if (contains(out.seats, i)) out.overlapping_starts = true;
    }
    return out;
}
} // 命名空间 seedlab
