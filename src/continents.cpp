#include "areas.hpp"
#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include "neighbor_reduce.hpp"
#include "nearest.hpp"
namespace seedlab {
namespace {
// 还原整数键的遍历顺序，分别处理连续正整数前缀和哈希桶碰撞。
Ints numeric_order(const Ints &keys) {
    Ints sorted = keys, table, order;
    std::sort(sorted.begin(), sorted.end());
    auto put = [&](auto &&self, int key) -> void {
        if (std::find(table.begin(), table.end(), -1) == table.end()) {
            auto old = table;
            table.assign(std::max(1, int(old.size()) * 2), -1);
            for (auto i = old.rbegin(); i != old.rend(); ++i)
                if (*i != -1) self(self, *i);
        }
        const int mask = int(table.size()) - 1;
        int pos = key & mask;
        if (table[pos] != -1) {
            int end = mask;
            while (table[end] != -1) --end;
            if ((table[pos] & mask) != pos)
                table[end] = table[pos];
            else
                pos = end;
        }
        table[pos] = key;
    };
    int prefix = 0;
    while (std::find(keys.begin(), keys.end(), prefix + 1) != keys.end()) order.push_back(++prefix);
    for (int id : sorted)
        if (id == 0 || id > prefix) put(put, id);
    for (int id : table)
        if (id != -1) order.push_back(id);
    for (int &id : order) id = int(std::find(keys.begin(), keys.end(), id) - keys.begin());
    return order;
}
} // 匿名命名空间
void Engine::Impl::draw_continent_ids() {
    auto &ids = map.continent_ids;
    ids.resize(43);
    std::iota(ids.begin(), ids.end(), 0);
    for (int j = 0; j < 43; ++j) std::swap(ids[j], ids[j + rng.next(43 - j)]);
    map.calls[5] = rng.calls;
}
void Engine::Impl::continents() {
    SEEDLAB_PROFILE_SCOPE(continents);
    const auto &a = map.land;
    auto &z = map.continent;
    const auto &e = map.elevation;
    const int count = map_size(cfg.size).continents;
    auto &ids = map.continent_ids;
    draw_continent_ids();
    auto spread = [&](auto &values, int empty) {
        for (std::size_t k = 0; k < queue.size(); ++k) {
            const int i = queue[k];
            const auto label = values[i];
            for (int d : {5, 3, 1, 2, 0, 4}) {
                int j = links[i][d];
                if (values[j] == empty) {
                    values[j] = label;
                    queue.push_back(j);
                }
            }
        }
    };
    auto &region = ints[0];
    auto &mask = ints[1];
    auto &tmp = ints[2];
    auto &cells = ints[3];
    struct Part {
        int anchor, begin, size, div = 1;
    };
    std::vector<Part> parts;
    int total = 0, ptr = 0;
    auto &kind = bytes[0];
    auto &sizes = ints[4];
    for (int i = 0; i < n; ++i) {
        total += a[i];
        kind[i] = !a[i] ? 0 : e[i] == 2 ? 2 : 1;
    }
    label_areas(*this, kind, region, sizes);
    region[off] = -3;
    // 大陆、河流使用同一海陆快照。先标湖，再借用陆块的面积槽作写指针。
    for (int i = 0; i < n; ++i) {
        map.lake[i] = !a[i] && sizes[region[i]] <= 9;
        if (kind[i] == 1 && region[i] == i) {
            const int length = sizes[i];
            parts.push_back({i, ptr, length});
            sizes[i] = ptr;
            ptr += length;
        }
    }
    for (int i = 0; i < n; ++i)
        if (kind[i] == 1) cells[sizes[region[i]]++] = i;
    SEEDLAB_PROFILE_NEXT(continent_split);
    std::stable_sort(parts.begin(), parts.end(), [](auto &u, auto &v) { return u.size > v.size; });
    // 分散小岛没有一块达到初始门槛时，先退到第 count 大的面积。
    // 判定是否降低门槛使用 >=，而正式入选使用严格大于，两者不能合并。
    int minimum = total / count / 3;
    if (!parts.empty() && parts.front().size < minimum) {
        if (int(parts.size()) < count) {
            ids.clear();
            std::fill(z.begin(), z.end(), -1);
            return;
        }
        minimum = parts[count - 1].size;
    }
    std::vector<Part> large;
    for (auto &p : parts) {
        if (int(large.size()) == count || p.size <= minimum) break;
        large.push_back(p);
    }
    // 没有地块超过门槛时补入最大陆块，但原来的入选数不递增，仍要拆分 count 次。
    const int selected = int(large.size());
    if (large.empty() && !parts.empty()) large.push_back(parts[0]);
    for (int j = selected; j < count && !large.empty(); ++j) {
        ++large[0].div;
        // 本次刚被拆分的块向后移动，同分也要让位；其余块的相对顺序不变。
        for (std::size_t i = 1; i < large.size(); ++i) {
            auto &cur = large[i - 1], &next = large[i];
            if (cur.size * next.div > next.size * cur.div) break;
            std::swap(cur, next);
        }
    }
    std::fill(z.begin(), z.end(), -2);
    z[off] = -3;
    int index = 0;
    for (const auto &p : large) {
        if (p.div == 1) {
            for (int k = 0; k < p.size; ++k) z[cells[p.begin + k]] = index;
            ++index;
            continue;
        }
        mask[off] = -3;
        for (int i = 0; i < n; ++i) {
            mask[i] = -2;
            if (region[i] == p.anchor)
                mask[i] = -1;
            else if (a[i]) {
                int near = 0;
                for (int j : links[i]) near += region[j] == p.anchor;
                if (near >= 5) mask[i] = -1;
            }
        }
        pending.clear();
        for (int i = 0; i < n; ++i)
            if (mask[i] == -1 && adjacent(mask, i, -2)) pending.push_back(i);
        if (pending.empty()) pending.push_back(p.anchor);
        // 只做一次边界扩散；后来的分区中心排在原队列之后，同距不能抢走旧中心的格子。
        // 原队列同深度内按来源排序，因此每一波仅需保留未被更短路径覆盖的末项。
        Ints seeds;
        struct Segment {
            std::size_t start, end;
        };
        // 最大陆块补位时可能额外拆一次，容量与下游大陆资源分区一致。
        std::array<Segment, std::tuple_size_v<decltype(regions)>> segments;
        if (p.div > int(segments.size())) throw std::logic_error("大陆分区数超出上限");
        auto &owner = bytes[0];
        queue = pending;
        for (int i = 0; i < n; ++i) tmp[i] = mask[i] == -1 ? n + 1 : -1;
        tmp[off] = -1;
        for (int i : pending) {
            tmp[i] = 0;
            owner[i] = 0;
        }
        for (int t = 0; t < p.div; ++t) {
            const auto begin = t == 0 ? 0u : queue.size();
            if (t) {
                const int s = seeds.back();
                if (!tmp[s]) break;
                tmp[s] = 0;
                owner[s] = Byte(t);
                queue.push_back(s);
            }
            for (std::size_t k = begin; k < queue.size(); ++k) {
                const int i = queue[k], d = tmp[i] + 1;
                for (int dir : {5, 3, 1, 2, 0, 4}) {
                    const int j = links[i][dir];
                    if (tmp[j] > d) {
                        tmp[j] = d;
                        owner[j] = Byte(t);
                        queue.push_back(j);
                    }
                }
            }
            segments[t] = {begin, queue.size()};
            int at = -1;
            for (int r = 0; r <= t; ++r) {
                auto &seg = segments[r];
                while (seg.end > seg.start && owner[queue[seg.end - 1]] != r) --seg.end;
                if (seg.end == seg.start) continue;
                const int last = queue[seg.end - 1];
                if (at < 0 || tmp[last] >= tmp[at]) at = last;
            }
            // 只剩距离为零的源时，队尾就是已选过的中心。
            if (t && !tmp[at]) break;
            seeds.push_back(at);
        }
        for (int i : seeds) mask[i] = index++;
        queue = seeds;
        spread(mask, -1);
        for (int i = 0; i < n; ++i)
            if (mask[i] >= 0) z[i] = mask[i];
    }
    ids.resize(index);
    if (!index) return;
    SEEDLAB_PROFILE_NEXT(continent_spread);
    // 粗分区只用于给主分区尚未覆盖的岛屿确定归属。
    if (parts.size() > large.size()) {
        // 粗分区按大陆编号、格号入队，同一大陆的来源无需再区分格号。
        for (int i = 0; i < n; ++i) tmp[i] = z[i] >= 0 && e[i] != 2 ? z[i] : no_source;
        nearest_sources(*this, tmp);
        for (const auto &p : parts)
            if (z[p.anchor] < 0) {
                int x = 0, y = 0;
                for (int k = 0; k < p.size; ++k) {
                    int i = cells[p.begin + k], row = i / w;
                    x += i % w - (row >> 1);
                    y += row;
                }
                const int row = y / p.size, col = x / p.size + (row >> 1);
                const int code = tmp[row * w + (w + col) % w] % source_step;
                for (int k = 0; k < p.size; ++k) z[cells[p.begin + k]] = code;
            }
    }
    // 最后一轮按格号入队。只读原始来源的大陆下标，不用中间格再参与同距竞争。
    for (int i = 0; i < n; ++i) tmp[i] = z[i] >= 0 ? i : no_source;
    nearest_sources(*this, tmp);
    for (int i = 0; i < n; ++i) z[i] = z[tmp[i] % source_step];
    SEEDLAB_PROFILE_NEXT(continent_water);
    for (int i = 0; i < n; ++i)
        if (!a[i] && !map.lake[i]) z[i] = -1;
}
double Engine::Impl::volcano_target(int land) const {
    const int fixed_age = generator->rules.boundary_age;
    const int age = fixed_age ? fixed_age : std::array{0, 5, 3, 2}[cfg.world_age];
    return cfg.script == MapScript::Primordial ? land / double((5 - age / 2) * 50) * 4
                                              : land / double((8 - age) * 50);
}
void Engine::Impl::place_volcano(int i) {
    auto &blocked = bytes[0];
    map.elevation[i] = 2;
    map.volcanoes.push_back(i);
    blocked[i] = 5;
    for (int k = 0; k < 60; ++k) {
        int j = rings[i][k];
        Byte value = k < 6 ? 4 : k < 18 ? 3 : k < 36 ? 2 : 1;
        blocked[j] = std::max(blocked[j], value);
    }
}
void Engine::Impl::volcanoes() {
    SEEDLAB_PROFILE_SCOPE(volcanoes);
    const auto &a = map.land;
    const auto &z = map.continent;
    auto &range = map.boundary;
    std::fill(range.begin(), range.end(), 0);
    // 大陆使用紧凑下标（另留 -2、-1 两位）。水格不提供标签，但允许距离跨过水域。
    // 逐轮从上一轮的只读快照扩散，首次命中异洲的距离恰好是原先的最近环数。
    auto &origin = ints[0];
    int land = 0, edge = 0;
    for (int i = 0; i < n; ++i) {
        land += a[i] != 0;
        origin[i] = a[i] ? 1 << (z[i] + 2) : 0;
    }
    for (int d = 1; d <= 3; ++d) {
        ints[d - 1][off] = 0;
        reduce_neighbors(*this, ints[d - 1], ints[d], std::bit_or<int>{});
    }
    for (int i = 0; i < n; ++i) {
        const int other = origin[i] ? ~origin[i] : 0;
        range[i] = (ints[1][i] & other) ? 1 : (ints[2][i] & other) ? 2 : (ints[3][i] & other) ? 3 : 0;
        edge += range[i] != 0;
    }
    border_volcanoes(land, edge);
}
void Engine::Impl::border_volcanoes(int land, int edge, std::span<const unsigned short> candidates) {
    const auto &a = map.land;
    const auto &z = map.continent;
    auto &e = map.elevation;
    const auto &range = map.boundary;
    auto &blocked = bytes[0];
    map.volcanoes.clear();
    std::fill(blocked.begin(), blocked.end(), 0);
    VolcanoPools pools;
    const double target = volcano_target(land);
    const double scale = land ? edge / (target * 2 / 3) : 0;
    // Metal 已按列压紧所有边界陆格及内陆山峰。没有设备前缀时仍扫描完整列序。
    // 邻山数、阻挡和抽数都依赖之前的动作，按同一份逻辑即时更新。
    auto sweep = [&](const auto &indices) {
        for (auto i : indices) {
            if constexpr (std::is_same_v<decltype(i), unsigned short>) {
                if (i >= n) throw std::runtime_error("无效的边界候选格号");
            }
            if (!a[i] || blocked[i] >= 2) continue;
            int ct = 0;
            for (int j : links[i]) ct += e[j] == 2;
            if (ct == 6) continue;
            if (int d = range[i]) {
                if (!rng.next(static_cast<unsigned>(scale * std::array{0., .7, 1., 1.5}[d])))
                    place_volcano(i);
                else if (rng.next(100) < std::array{0, 42, 24, 6}[d])
                    e[i] = 2;
                else if (rng.next(100) < std::array{0, 50, 40, 30}[d])
                    e[i] = 1;
            } else if (e[i] == 2 && (ct == 0 || ct == 2 || ct == 3) && z[i] >= 0)
                pools[z[i]].push_back(i);
        }
    };
    // 非空指针但长度为零表示设备已确认没有候选，不必再扫全图。
    if (candidates.data()) sweep(candidates);
    else sweep(columns);
    complete_volcanoes(target, pools);
}
void Engine::Impl::complete_volcanoes(double target, VolcanoPools &pools) {
    const auto &list = map.volcanoes;
    const auto &blocked = bytes[0];
    map.calls[6] = rng.calls;
    const double needed = target - list.size();
    int total = 0;
    for (auto &p : pools) total += int(p.size());
    if (needed > 0 && total > 0)
        for (int k : numeric_order(map.continent_ids)) {
            auto &pool = pools[k];
            const double quota = needed * pool.size() / total;
            int done = 0;
            while (!pool.empty() && done < quota) {
                int j = rng.next(unsigned(pool.size())), i = pool[j];
                pool.erase(pool.begin() + j);
                if (!blocked[i]) {
                    place_volcano(i);
                    ++done;
                }
            }
            rng.skip(unsigned(pool.size()));
        }
    map.calls[7] = rng.calls;
}
} // 命名空间 seedlab
