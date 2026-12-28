#include "areas.hpp"
#include "diagnostics/profile.hpp"
#include "starts.hpp"
#include "maps/generator.hpp"

namespace seedlab {
namespace {
using Goods = std::vector<std::int8_t>;
using Fertility = std::vector<std::int16_t>;
using Flags = std::vector<std::uint16_t>;

// 主文明和城邦共用相同的分区快照，分别读取天然资源和开局补偿后的资源。
struct SiteContext {
    const Grid &g;
    const Map &a;
    const std::vector<Neighbors> &neighbors;
    const Config &cfg;
    int major_margin;
    bool water_map;
    Flags site_flags(const Goods &, int majors, int minors, const Ints *taken = nullptr) const;
    Fertility fertility(const Goods &, const Fertility *initial = nullptr) const;
};

// 轴坐标方框和六角半径在每行都是连续区间。开放边缘裁切，东西环绕时补另一侧。
// 最窄的决斗图也有 44 列，这里的最大半径为 10，不会在同一行绕回两次。
template <class T>
void mark_range(const Grid &g, std::vector<T> &layer, int center, int radius, int bit, bool hex) {
    const int cy = center / g.w, q = center % g.w - (cy >> 1);
    for (int y = std::max(0, cy - radius); y <= std::min(g.h - 1, cy + radius); ++y) {
        const int x = q + (y >> 1), v = hex ? y - cy : 0;
        const int lo = x - radius - std::min(0, v), hi = x + radius - std::max(0, v);
        auto paint = [&](int left, int right) {
            T *row = layer.data() + y * g.w;
            for (int j = left; j <= right; ++j) row[j] |= T(bit);
        };
        paint(std::max(0, lo), std::min(g.w - 1, hi));
        if (g.wrap && lo < 0) paint(lo + g.w, g.w - 1);
        if (g.wrap && hi >= g.w) paint(0, hi - g.w);
    }
}

// 对资源编号预译出生资格。负数表示空格，转成无符号下标后位于表的后半段。
const auto luxury_flags = [] {
    std::array<bool, 256> values{};
    for (int id = 0; id < 128; ++id) values[id] = resource_group(id) == 'L';
    return values;
}();
const auto resource_flags = [] {
    std::array<Byte, 256> values{};
    for (int id = 0; id < 128; ++id) values[id] = resource_group(id) == 'B' ? 0 : 16;
    return values;
}();

// 资格由位标记累加。即使一格已失败，也要记录其余原因供回退分级使用。
Flags SiteContext::site_flags(const Goods &goods, int majors, int minors, const Ints *taken) const {
    SEEDLAB_PROFILE_SCOPE(start_flags);
    const bool minor = taken != nullptr, legend = cfg.start == 3;
    const int margin = (major_margin * g.h + 99) / 100;
    // 把逐格行号判断换算成半开区间；主文明边距为零时原逻辑整图置位。
    const int first = minor ? g.w : (margin + 1) * g.w;
    const int last = minor ? g.n : (margin ? (g.h - margin + 1) * g.w : 0);
    const int balanced = cfg.start == 1, defaults = map_size(cfg.size).ai + 1;
    const bool luxury = !minor && (defaults * 5 + 3) / 4 + defaults * 3 / 2 > majors + minors;
    Flags flags(g.n);
    // 从稀疏的奇观与奢侈格反向标记轴坐标方框，保留方框角点和东西接缝。
    if (!legend)
        for (const auto &w : a.wonders)
            for (int i : w.tiles()) mark_range(g, flags, i, minor ? 3 : 2, 32, false);
    if (luxury) {
        for (int i = 0; i < g.n; ++i)
            if (luxury_flags[Byte(goods[i])]) mark_range(g, flags, i, 2, 64, false);
        for (auto &f : flags) f ^= 64;
    }
    if (minor)
        for (int i : *taken) mark_range(g, flags, i, water_map ? 5 : 6, 128, true);
    // 阈值只由本局配置决定。水图不检查水与障碍的合计，城邦不检查沙漠。
    const int max_blocked = minor ? (water_map ? 5 : 3) : 1 - balanced;
    const int max_water = minor ? 4 : 2 - balanced;
    const int max_sum = water_map ? 12 : minor ? 5 : 3 - balanced;
    const int max_desert = minor ? 7 : 2 - balanced;
    const int max_snow = minor ? 2 : 1 - balanced;
    for (int i = 0; i < g.n; ++i) {
        auto &f = flags[i];
        if (!a.land[i] || impassable(a, i) || a.feature[i] == 1) {
            f = 1;
            continue;
        }
        const auto near = neighbors[i];
        const int imp = near[Neighbors::blocked], water = near[Neighbors::water];
        const int desert = near[Neighbors::desert] + (a.biome[i] == 4);
        const int snow = near[Neighbors::snow] + (a.biome[i] == 6);
        const bool terrain = (imp > max_blocked) | (water > max_water) | (imp + water > max_sum) |
                             (desert > max_desert) | (snow > max_snow);
        // 沿海仅放宽主文明用水资格，不能充当肥力中的淡水。
        const bool oasis = a.feature[i] == 8;
        const bool dry = !minor && !(near[Neighbors::coast] | near[Neighbors::fresh] | a.wet[i] | oasis |
                                     supplies_water(a.wonder[i]));
        f |= (oasis << 8) | ((i < first || i >= last) << 1) | (dry << 2) | (terrain << 3) |
             resource_flags[Byte(goods[i])];
    }
    return flags;
}

Fertility SiteContext::fertility(const Goods &goods, const Fertility *initial) const {
    SEEDLAB_PROFILE_SCOPE(start_fertility);
    static const auto resource_yield = [] {
        constexpr int raw[] = {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 4, 3, 2, 3, 3, 2, 3, 3, 2,
                               3, 2, 2, 2, 2, 3, 2, 3, 4, 4, 2, 2, 3, 3, 3, 0, 0, 0, 0,
                               0, 0, 2, 4, 4, 2, 4, 6, 4, 0, 0, 2, 3, 2, 2, 4, 0};
        std::array<int, 256> values{};
        for (int id = 0; id < int(std::size(raw)); ++id)
            values[id] = raw[id] + 5 * luxury_flags[id] + 5 * (id == 42 || id == 43);
        return values;
    }();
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
    // 补偿只改变本格的资源分。变动格从原始地形重算，不能在已截为零的肥力上加减。
    Fertility base = initial ? *initial : Fertility(g.n);
    for (int i = 0; i < g.n; ++i) {
        if (initial && goods[i] == a.resource[i]) continue;
        const auto near = neighbors[i];
        const int b = a.biome[i], elevation = a.elevation[i], f = a.feature[i], nw = a.wonder[i],
                  id = goods[i];
        if (b == 6 || elevation == 2 || near[Neighbors::ice]) continue;
        // 孤立冰格没有海岸基础产出，但仍计算邻山。邻格也有冰则整格清零。
        const int raw = f == 3 ? 0 : terrain[b] + 2 * elevation;
        int val = nw ? special[nw] : raw + (f == 2 && b == 4 ? 4 : feature[f]);
        val += resource_yield[Byte(id)];
        if (b == 5) val -= 5;
        // 供水来源包含本格。能否获得淡水肥力由受益格本身决定。
        const bool water = a.wet[i] || f == 8 || supplies_water(nw) || near[Neighbors::fresh];
        const bool natural = near[Neighbors::wonder] != 0;
        val += near[Neighbors::mountain];
        // 仅少量奇观邻格需查看具体编号。各占格逐格加分，百内翻倍只触发一次。
        if (natural && !nw) {
            bool paine = false;
            for (int j : g.links[i]) {
                if (j == g.off) continue;
                val += nearby[a.wonder[j]];
                paine |= a.wonder[j] == 15;
            }
            if (paine) val += raw;
        }
        // 水格与不可通行的奇观本格不领淡水分，仍可为邻格供水。山脉已在循环开头排除。
        const bool fresh = a.land[i] && !impassable_wonder[nw] && water;
        val += 2 * fresh + (a.wet[i] != 0) + natural;
        base[i] = static_cast<std::int16_t>(std::max(0, val));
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
    Ints area(g.n), offset(g.n);
    label_areas(g, land, area, offset);
    int largest = -1, largest_size = 0, blocks = 0;
    const int width = int(a.continent_ids.size());
    for (int i = 0; i < g.n; ++i)
        if (area[i] == i) {
            if (a.script == MapScript::Terra && land[i] && offset[i] > largest_size) {
                largest = i;
                largest_size = offset[i];
            }
            // 用面积槽保存该块在紧凑分洲表中的行偏移，不改变首次遇见各区的次序。
            offset[i] = blocks++ * width;
        }
    Regions out;
    Ints ids(blocks * width, -1);
    for (int i = 0; i < g.n; ++i)
        if (a.continent[i] >= 0) {
            const auto [x, y] = g.coords[i];
            int &pos = ids[offset[area[i]] + a.continent[i]];
            if (pos < 0) {
                pos = int(out.size());
                auto &r = out.emplace_back();
                r.mainland = a.script != MapScript::Terra || area[i] == largest;
                r.lo_x = r.hi_x = x;
                r.lo_y = r.hi_y = y;
            }
            auto &r = out[pos];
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
        auto value = [&](int i) { return y ? g.coords[i].y : g.coords[i].x; };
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
            rest.cells.reserve(z.cells.size() / 2);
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

int local_score(Grid::Coord point, int base, const Region &r) {
    const auto [x, y] = point;
    const int cx = (r.lo_x + r.hi_x) >> 1, cy = (r.lo_y + r.hi_y) >> 1;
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
void choose(const Grid &g, const Regions &regions, const Fertility &base, const Flags &flags, int head,
            Ints &picks, Ints &fallback, Ints *ties, bool minor = false) {
    SEEDLAB_PROFILE_SCOPE(start_choose);
    Layer near(g.n);
    for (int i : picks) mark_range(g, near, i, minor ? 5 : 10, 1, true);
    std::vector<Ranked> choices;
    // 主文明只逆序处理前 head 个区，城邦按正序继续到填满或用完全部区域。
    int length = minor ? int(regions.size()) : std::min(head, int(regions.size()));
    for (int k = 0; k < length && int(picks.size()) < head; ++k) {
        const auto &r = regions[minor ? k : length - 1 - k];
        choices.clear();
        choices.reserve(r.cells.size());
        int best = -1, score = -1, count = 0;
        for (int i : r.cells) {
            const int s = minor ? base[i] : local_score(g.coords[i], base[i], r);
            choices.push_back({i, s});
            if (s < score || flags[i] || near[i]) continue;
            if (s > score) {
                score = s;
                best = i;
                count = 0;
            }
            ++count;
        }
        // 唯一合法最高分不受排序影响。并列时仍在完整原数组上分区，
        // 不先删除被拒的地块，只跳过严格低于目标分的尾部。
        if (count > 1) {
            const int prefix = int(std::count_if(choices.begin(), choices.end(),
                                                  [&](const Ranked &c) { return c.score >= score; }));
            sort_ranked_prefix(choices, prefix);
            for (int j = 0; j < prefix; ++j) {
                const auto [i, s] = choices[j];
                if (s == score && !flags[i] && !near[i]) {
                    best = i;
                    break;
                }
            }
        }
        if (best < 0) {
            sort_ranked(choices);
            int level = -1;
            for (auto [i, s] : choices) {
                // 城邦的最低级回退没有主文明距离门槛，不能在这里擅自改选次优格。
                if ((flags[i] & 1) || contains(picks, i)) continue;
                int stage = fallback_level(flags[i], near[i], minor);
                if (stage > level) {
                    level = stage;
                    best = i;
                }
            }
            if (best >= 0) fallback.push_back(best);
        }
        if (best >= 0) {
            picks.push_back(best);
            mark_range(g, near, best, minor ? 5 : 10, 1, true);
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
void choose_minors(const SiteContext &sites, Regions regions, int head, const Fertility &initial,
                   StartResult &out, StartTrace *trace) {
    const auto &g = sites.g;
    auto &goods = out.estimated_resource;
    const auto &major = out.land_starts;
    auto flags = sites.site_flags(goods, int(major.size()), head, &major);
    auto base = sites.fertility(goods, &initial), weights = base;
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
    choose(g, parts, base, flags, head, out.minor_starts, out.minor_fallback, nullptr, true);
    for (int i : out.minor_starts)
        if (!contains(out.minor_fallback, i) && resource_group(goods[i]) == 'B') goods[i] = -1;
    if (trace) {
        trace->minor_flags = std::move(flags);
        trace->minor_fertility = std::move(base);
    }
}
} // 匿名命名空间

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
    return predict_filtered(options, trace, {}).value();
}
std::optional<StartResult> Engine::predict_if_player(const StartConfig &options,
                                                     const std::function<bool(int)> &accept) {
    populate();
    return predict_filtered(options, nullptr, accept);
}
std::optional<StartResult> Engine::predict_filtered(const StartConfig &options, StartTrace *trace,
                                                    const std::function<bool(int)> &accept) const {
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
        g, a, g.neighbors, cfg, g.generator->rules.major_margin, g.generator->rules.water_map};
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
    choose(g, regions, base, flags, head, out.land_starts, out.major_fallback, &ties);
    if (!ocean.empty()) out.ocean_start = ocean_start(a, ocean, out.land_starts);
    // 分配只会重排陆地起点或替换为海洋席位。不能用零城邦代替真实人数：前面的资格依赖该值。
    if (accept && (out.ocean_start < 0 || !accept(out.ocean_start)) &&
        std::none_of(out.land_starts.begin(), out.land_starts.end(), accept)) return {};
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
    // 城邦回退可能让开局失效，但绝不会把玩家调到另一个格子。
    if (accept && (out.player() < 0 || !accept(out.player()))) return {};
    for (std::size_t k = 0; k < out.land_starts.size(); ++k)
        if (out.land_starts[k] == out.player()) out.player_ties = ties[k];
    if (minors) {
        for (auto &r : regions) small.push_back(std::move(r));
        choose_minors(sites, std::move(small), minors, base, out, trace);
        for (int i : out.minor_fallback)
            if (contains(out.seats, i)) out.overlapping_starts = true;
    }
    if (trace) {
        trace->flags = std::move(flags);
        trace->fertility = std::move(base);
    }
    return out;
}
} // 命名空间 seedlab
