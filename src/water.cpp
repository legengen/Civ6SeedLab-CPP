#include "areas.hpp"
#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include "neighbor_reduce.hpp"
#include "row_bits.hpp"
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(SEEDLAB_DISABLE_NEON)
#define SEEDLAB_RIVER_NEON 1
#endif
namespace seedlab {
namespace {
#ifdef SEEDLAB_RIVER_NEON
// 低字节为邻格评分贡献，位 8–10 为水，位 11–13 为湖。最多六项相加，不跨字段进位。
// 直接把六邻和拆成最终三层，省去整图写回和重读。行尾可重复计算，只读未变的输入。
void river_scores(const Grid &g, const Map &map, Layer &height, Layer &coast, Layer &fresh) {
    const auto &land = map.land, &e = map.elevation;
    alignas(16) std::uint16_t packed[128 * RowGrid::height + 2];
    packed[g.off] = 40;
    for (int i = 0; i < g.n; ++i)
        packed[i] = height[i] + 4 * (map.biome[i] == 4 && !e[i]) + (land[i] ? 0 : 1 << 8) + (map.lake[i] << 11);
    auto edge = [&](int i) {
        int v = 0;
        for (int j : g.links[i]) v += packed[j];
        coast[i] = (v & (7 << 8)) != 0;
        fresh[i] = (v >> 11) && e[i] != 2 && land[i];
        height[i] = Byte(height[i] * 20 + (v & 255));
    };
    const int w = g.w;
    for (int x = 0; x < w; ++x) {
        edge(x);
        if (g.h > 1) edge(g.n - w + x);
    }
    for (int y = 1; y < g.h - 1; ++y) {
        const int base = y * w;
        if (w < 18) {
            for (int i = base; i < base + w; ++i) edge(i);
            continue;
        }
        edge(base);
        edge(base + w - 1);
        const auto *row = packed + base, *up = row - w + (y & 1), *down = row + w + (y & 1);
        auto sum = [&](int x) {
            auto pair = [](const auto *p, int d) { return vaddq_u16(vld1q_u16(p), vld1q_u16(p + d)); };
            return vaddq_u16(pair(row + x - 1, 2), vaddq_u16(pair(up + x - 1, 1), pair(down + x - 1, 1)));
        };
        for (int x = 1;; x = std::min(x + 16, w - 17)) {
            const int i = base + x;
            const auto lo = sum(x), hi = sum(x + 8);
            const auto score = vcombine_u8(vmovn_u16(lo), vmovn_u16(hi));
            const auto flags = vcombine_u8(vshrn_n_u16(lo, 8), vshrn_n_u16(hi, 8));
            const auto water = vtstq_u8(flags, vdupq_n_u8(7)), lake = vcgeq_u8(flags, vdupq_n_u8(8));
            const auto dry = vld1q_u8(&land[i]), elevation = vld1q_u8(&e[i]);
            const auto walkable = vbicq_u8(dry, vceqq_u8(elevation, vdupq_n_u8(2)));
            const auto one = vdupq_n_u8(1);
            const auto altitude = vaddq_u8(one, vandq_u8(vceqq_u8(dry, one), vaddq_u8(elevation, one)));
            vst1q_u8(&height[i], vmlaq_u8(score, altitude, vdupq_n_u8(20)));
            vst1q_u8(&coast[i], vshrq_n_u8(water, 7));
            vst1q_u8(&fresh[i], vandq_u8(walkable, lake));
            if (x == w - 17) break;
        }
    }
}
#endif
// 确定首步后只在两个转向中选，方向编号越小越先抽数。反向禁行和越界都不抽数。
struct Turns {
    int first, second;
};
constexpr auto turns = [] {
    std::array<std::array<Turns, 6>, 6> table{};
    for (int original = 0; original < 6; ++original)
        for (int dir = 0; dir < 6; ++dir) {
            auto &choice = table[original][dir];
            choice = {-1, -1};
            for (int k = 0; k < 6; ++k)
                if ((k + 3) % 6 != original && ((dir + 1) % 6 == k || (dir + 5) % 6 == k))
                    (choice.first == -1 ? choice.first : choice.second) = k;
        }
    return table;
}();
// 第二轮被淡水挡住的河源仍占一次 R(8)。每个字最多 64 格，直接查等价的仿射跳步。
constexpr auto advances = [] {
    struct Jump { std::uint32_t scale, offset; };
    std::array<Jump, 65> values{};
    values[0] = {1, 0};
    for (int i = 1; i <= 64; ++i)
        values[i] = {values[i - 1].scale * Random::multiplier,
                     values[i - 1].offset * Random::multiplier + Random::increment};
    return values;
}();
// 河源洗牌固定消耗 R(4)、R(3)、R(2)、R(1)。24 个排列与逐次交换一一对应。
constexpr auto source_order = [] {
    std::array<std::array<int, 4>, 24> table{};
    for (int i = 0; i < 24; ++i) {
        auto &p = table[i];
        p = {0, 1, 2, 3};
        std::swap(p[0], p[i / 6]);
        std::swap(p[1], p[1 + i / 2 % 3]);
        std::swap(p[2], p[2 + i % 2]);
    }
    return table;
}();
} // 匿名命名空间
void Engine::Impl::hydro(RiverInput input) {
    SEEDLAB_PROFILE_SCOPE(rivers);
    const auto &a = map.land;
    const auto &e = map.elevation;
    auto &flow = map.rivers;
    auto &wet = map.wet;
    auto &fresh = map.fresh;
    auto &hd = bytes[0];
    auto &coast = bytes[1];
    auto &home = bytes[2];
    auto &area = ints[1];
    auto &sizes = ints[2];
    auto &edges = ints[3];
    auto &visited = ints[4];
    const RowGrid grid(*this);
#ifdef SEEDLAB_RIVER_NEON
    RiverRuns runs(area);
#endif
    std::fill(flow.begin(), flow.end(), -1);
    for (auto *v : {&home, &wet}) std::fill(v->begin(), v->end(), 0);
    fresh[n] = fresh[off] = 0;
    for (auto *v : {&edges, &visited}) std::fill(v->begin(), v->end(), 0);
    auto water = [&](int i) { return i != off && !a[i]; };
    auto river = [&](int i, int k) { return i != off && flow[3 * i + k] >= 0; };
    if (input.zones) {
        // 只展开连续读取的两个布尔层。区域、面积和评分直接读当前设备槽，不再展开三张整型网格。
        for (int i = 0; i < n; ++i) {
            const unsigned tag = input.zones[i];
            coast[i] = (tag >> 14) & 1;
            fresh[i] = tag >> 15;
        }
    } else {
        // 火山阶段只改变海拔；湖区仍有效，陆地与山脉的分区必须重算。暂借 coast 存类别。
        for (int i = 0; i < n; ++i) {
            hd[i] = a[i] ? 2 + e[i] : 1;
            coast[i] = !a[i] ? 0 : e[i] == 2 ? 2 : 1;
        }
#ifdef SEEDLAB_RIVER_NEON
        runs.build(grid, coast, sizes);
        SEEDLAB_PROFILE_NEXT(river_scores);
        river_scores(*this, map, hd, coast, fresh);
#else
        auto &score = ints[0], &contributions = ints[5];
        label_areas(*this, coast, area, sizes);
        SEEDLAB_PROFILE_NEXT(river_scores);
        // 静态评分的六邻和最多为 6×40；临水、临湖各用三位计数，不把越界当成水。
        // 转向时的随机扰动仍按原顺序逐次抽取，不能提前并入这里。
        contributions[off] = 40;
        for (int i = 0; i < n; ++i)
            contributions[i] = hd[i] + 4 * (map.biome[i] == 4 && !e[i]) + (a[i] ? 0 : 1 << 8) + (map.lake[i] << 11);
        reduce_neighbors(*this, contributions, score, std::plus<int>{});
        for (int i = 0; i < n; ++i) {
            coast[i] = (score[i] & (7 << 8)) != 0;
            fresh[i] = (score[i] >> 11) && e[i] != 2 && a[i];
            // 六邻角落至多四条越界边，最高 252，与设备上的字节评分相同。
            hd[i] = Byte(hd[i] * 20 + (score[i] & 255));
        }
#endif
    }
    const auto *costs = input.zones ? input.scores : hd.data();
    auto zone = [&](int i) {
#ifdef SEEDLAB_RIVER_NEON
        // 河边可以记在水格上，但水区永远不会参与第三、四轮陆地河源的密度判断。
        if (!input.zones) return a[i] ? runs.zone(*this, i) : n;
#else
        if (!input.zones) return area[i];
#endif
        const unsigned tag = input.zones[i];
        return tag & 8192 ? i : int(tag & 8191);
    };
    SEEDLAB_PROFILE_NEXT(river_sources);
    // 河源不得靠近淡水。初始禁区由全行扩张得到；新河只更新实际增加淡水的几行。
    // 静态水域半径为 3（湿地只需排除一环），动态淡水半径按轮次缩小。
    const bool dense = generator->rules.rivers == MapGenerator::Rivers::dense;
    RowGrid::Plane inland, raised, initial{}, water_mask{};
    // 两端各留四行，新河临近极点时可直接更新，重建禁区只读有效行。
    std::array<RowBits, RowGrid::height + 8> storage;
    auto *blocked = storage.data() + 4;
    int radius = dense ? 2 : 4;
    auto collect = [&](bool early) {
        for (int y = 0; y < h; ++y) {
            const int i = y * w;
            initial[y + 1] = row_equal(&fresh[i], w, 1);
            if (early || dense) {
                const auto dry = row_equal(&a[i], w, 1);
                water_mask[y + 1] = grid.full ^ dry;
                inland[y] = early ? dry & row_equal(&coast[i], w, 0) : dry;
                raised[y] = inland[y] & ~row_equal(&e[i], w, 0);
            }
        }
        grid.expand(initial, radius);
        if (early && !dense) {
            grid.expand(water_mask, 3);
            for (int y = 1; y <= h; ++y) initial[y] |= water_mask[y];
        }
        storage.fill({});
        std::copy_n(initial.data() + 1, h, blocked);
    };
    collect(true);
    auto mark_fresh = [&](int i) {
        if (fresh[i]) return;
        fresh[i] = 1;
        const auto [cx, cy] = coords[i];
        // 将接缝另一端也放进同一个位串。上下同距两行的起止列完全相同。
        auto origin = RowBits(1) << (cx + 4);
        if (wrap) origin |= (origin << w) | (origin >> w);
        auto widen = [&]<int r>() {
            auto span = [&](int dy) {
                const int len = 2 * r + 1 - dy, shift = 4 + r - (((cy & 1) + dy) >> 1);
#ifdef __SIZEOF_INT128__
                // 接缝副本相距至少 44 位，不会在最多 9 位的连续区间内相互借位。
                return ((origin << len) - origin) >> shift;
#else
                // std::bitset 没有减法，逐次展宽至连续 len 位。
                RowBits line = origin;
                if (len >= 2) line |= line << 1;
                if (len >= 4) line |= line << 2;
                if (len >= 8) line |= line << 4;
                line |= line << (len - int(std::bit_floor(unsigned(len))));
                return line >> shift;
#endif
            };
            blocked[cy] |= span(0);
            for (int dy = 1; dy <= r; ++dy) {
                auto mask = span(dy);
                blocked[cy - dy] |= mask;
                blocked[cy + dy] |= mask;
            }
        };
        if (radius == 4) widen.template operator()<4>();
        else if (radius == 2) widen.template operator()<2>();
        else widen.template operator()<1>();
    };
    bank_tiles.clear();
    bank_ends.clear();
    int bank = 0;
    // 每格只存三条边，正反方向由完整的 dir 值区分。河岸顺序用于稍后的泛滥平原。
    auto set = [&](int i, int dir) {
        int k = dir % 3, j = links[i][k];
        flow[i * 3 + k] = static_cast<std::int8_t>(dir);
        home[i] = 1;
        ++edges[zone(i)];
        // 南缘自有的两条斜边即使没有对岸，本格仍算临河。越界哨兵本身不能供水。
        if (a[i] && (j == off || a[j])) {
            wet[i] = 1;
            if (e[i] != 2) mark_fresh(i);
            if (j != off) {
                wet[j] = 1;
                if (e[j] != 2) mark_fresh(j);
            }
        }
        for (int x : {i, j})
            if (x != off && visited[x] != bank) {
                visited[x] = bank;
                bank_tiles.push_back(x);
            }
    };
    auto drain = [&](int i) {
        if (home[i]) return;
        int dir = -1, original = -1;
        for (int steps = 0; steps <= n && a[i]; ++steps) {
            int best = -1, low = 1000000;
            auto consider = [&](int k) {
                constexpr int direction[] = {4, 5, 0, 2, 3, 4};
                int j = links[i][direction[k]];
                if (j == off) return;
                int v = (costs[j] + rng.next(10)) * (k == original ? 11 : 12);
                if (v < low) {
                    low = v;
                    best = k;
                }
            };
            if (dir == -1) {
                for (int k = 0; k < 6; ++k) consider(k);
            } else {
                const auto [first, second] = turns[original][dir];
                consider(first);
                if (second >= 0) consider(second);
            }
            if (best < 0) {
                if (original == 1) {
                    set(i, 1);
                    set(i, 0);
                }
                return;
            }
            dir = best;
            if (original < 0) original = dir;
            if (dir == 2)
                i = links[i][0];
            else if (dir == 3)
                i = links[i][2];
            if (i == off) return;
            set(i, dir);
            const auto &nb = links[i];
            switch (dir) {
            case 0:
                i = nb[5];
                if (!a[i] || river(i, 2) || river(i, 1)) return;
                break;
            case 1:
                if (!a[nb[0]] || river(i, 0) || river(nb[0], 2)) return;
                break;
            case 2:
                if (!a[nb[1]] || river(i, 1) || nb[2] == off || river(nb[2], 0)) return;
                break;
            case 3:
                if (!a[nb[1]] || river(i, 1) || nb[0] == off || river(nb[0], 2)) return;
                break;
            case 4:
                if (!a[nb[2]] || river(nb[2], 0) || river(i, 2)) return;
                break;
            case 5:
                i = nb[3];
                if (!a[i] || river(i, 1) || river(i, 0)) return;
                break;
            }
        }
    };
    // 每行从低位到高位处理。前一条河可能挡住本行余下候选，因此在尝试时重新读禁区。
    auto attempt = [&](int i) {
        const int cand[]{i, links[i][5], links[i][4], links[i][3]};
        // 四个状态可直接由起始状态求出。最后一抽不参与选点，仍写回终态和调用数。
        auto step = [&](int k) { return advances[k].scale * rng.state + advances[k].offset; };
        const int permutation = 6 * (step(1) >> 30) + 2 * (((step(2) >> 16) * 3) >> 16) + (step(3) >> 31);
        rng.state = step(4);
        rng.calls += 4;
        for (int index : source_order[permutation]) {
            const int j = cand[index];
            if (a[j] && !water(links[j][0]) && !water(links[j][1])) {
                ++bank;
                drain(j);
                bank_ends.push_back(int(bank_tiles.size()));
                break;
            }
        }
    };
    for (int pass = 0; pass < 4; ++pass) {
        if (pass == 2) {
            radius = dense ? 1 : 2;
            collect(false);
        }
        for (int y = 0; y < h; ++y) {
            auto sites = (pass & 1) ? inland[y] : raised[y];
            if (pass == 1) {
                // 禁区在本轮只增不减。每次尝试以后重新读取，不能预取下一格的随机值。
                for (int k : {0, 64}) {
                    auto remaining = low64(sites >> k);
                    while (remaining) {
                        const auto open = remaining & ~low64(blocked[y] >> k);
                        // open 为空时，无符号减一得到全一，剩余资格一次跳完。
                        const auto before = remaining & ((open & -open) - 1);
                        if (before) {
                            const int count = std::popcount(before);
                            const auto [scale, offset] = advances[count];
                            rng.calls += count;
                            rng.state = scale * rng.state + offset;
                        }
                        if (!open) break;
                        remaining ^= before;
                        remaining &= remaining - 1;
                        if (rng.next(8) == 0) attempt(y * w + k + std::countr_zero(open));
                    }
                }
                continue;
            }
            each_bit(sites & ~blocked[y], 0, [&](int x) {
                if (contains_bit(blocked[y], x)) return;
                const int i = y * w + x;
                if (pass >= 2) {
                    const int id = zone(i);
                    const int size = input.zones ? input.zones[id] & 8191 : sizes[id];
                    if (edges[id] * 12 >= size + 12) return;
                }
                attempt(i);
            });
        }
    }
    map.calls[8] = rng.calls;
}
void Engine::Impl::lakes(int limit, bool restrict_sources) {
    SEEDLAB_PROFILE_SCOPE(lakes);
    // 低位禁止作湖中心和扩张格，高位只禁止作扩张格或严格模式的湖中心。
    auto &traits = bytes[1], &near = bytes[2];
    auto &blocked = bytes[0];
    for (int i = 0; i < n; ++i) traits[i] = int(!map.land[i]) | (int(map.wet[i]) << 1);
    traits[off] = 0;
    reduce_neighbors(*this, traits, near, std::bit_or<int>{});
    for (int i = 0; i < n; ++i) blocked[i] = near[i] | !map.land[i] | map.wet[i];
    for (int i : map.volcanoes) blocked[i] |= 2;
    blocked[off] = 1;
    const int mask = restrict_sources ? 3 : 1;
    auto flood = [&](int i) {
        // 中心与扩张格均不邻旧水域，一批最多七格，不会改变其他水域的湖标记。
        map.land[i] = 0;
        map.lake[i] = 1;
        map.biome[i] = 1;
        map.elevation[i] = 0;
        blocked[i] = 1;
        // 原湖和河岸的淡水已由 hydro 写好。新增湖格只改变自己和六邻；同批后淹的格子会清零。
        map.fresh[i] = 0;
        for (int j : links[i]) {
            blocked[j] = 1;
            if (map.land[j] && map.elevation[j] != 2) map.fresh[j] = 1;
        }
    };
    int large = 0;
    // 只枚举本行仍可开湖的中心。洪泛可能在本行添加禁区，每次抽数前复核。
    for (int base = 0; base < n; base += w) {
        auto sites = row_equal(&blocked[base], w, 0);
        if (!restrict_sources) sites |= row_equal(&blocked[base], w, 2);
        each_bit(sites, base, [&](int i) {
            if ((blocked[i] & mask) || rng.next(40)) return;
            if (large < limit) {
                int count = 0;
                std::array<int, 6> pool{};
                for (int k : {5, 0, 1, 2, 3, 4}) {
                    int j = links[i][k];
                    if (!blocked[j] && rng.next(4 + count) < 3) pool[count++] = j;
                }
                for (int k = 0; k < count; ++k) flood(pool[k]);
                if (count > 2) ++large;
            }
            flood(i);
        });
    }
    map.calls[9] = rng.calls;
}
void Engine::Impl::water_bodies(bool after_wonders) {
    SEEDLAB_PROFILE_SCOPE(water_bodies);
    // 逆河没有增量淡水标记；奇观可能改海拔。这两种情况仍按全图重算。
    if (!after_wonders && generator->rules.rivers != MapGenerator::Rivers::coast) return;
    // 开湖已逐批标记。只有奇观把陆地改成水格后，才有必要重查与原水域的连通性。
    auto &lake = map.lake;
    if (after_wonders && std::any_of(map.wonders.begin(), map.wonders.end(),
                                    [&](const Wonder &p) { return lake[p.plots[0]] != 0; })) {
        auto &area = ints[0], &sizes = ints[1];
        label_areas(*this, map.land, area, sizes);
        for (int i = 0; i < n; ++i) lake[i] = !map.land[i] && sizes[area[i]] <= 9;
    }
    // 即使海陆没有变化，奇观也可能改海拔，淡水需读当前快照。
    auto &near = bytes[1];
    lake[off] = 0;
    reduce_neighbors(*this, lake, near, std::bit_or<int>{});
    for (int i = 0; i < n; ++i)
        map.fresh[i] = (map.land[i] & (map.elevation[i] != 2)) & (map.wet[i] | near[i]);
}
void Engine::Impl::cover() {
    SEEDLAB_PROFILE_SCOPE(cover);
    auto &f = map.feature;
    auto &b = map.biome;
    const auto &a = map.land;
    const auto &e = map.elevation;
    const auto &settings = generator->rules;
    const int delta = rain_delta;
    std::fill(f.begin(), f.end(), 0);
    for (int i : map.volcanoes) f[i] = 1;
    int start = 0;
    for (int end : bank_ends) {
        std::array<int, 10> run{};
        int length = 0;
        for (int k = 0; k < end - start; ++k) {
            int i = bank_tiles[(cfg.script == MapScript::TiltedAxis ||
                                settings.rivers == MapGenerator::Rivers::coast)
                                   ? start + k
                                   : end - 1 - k];
            if (a[i] && !e[i] && b[i] <= 4)
                run[length++] = i;
            else if (length >= 4)
                break;
            else
                length = 0;
            if (length == 10) break;
        }
        if (length >= 4)
            for (int k = 0; k < length; ++k) f[run[k]] = 2;
        start = end;
    }
    auto around = [&](int i, int id) {
        int k = 0;
        for (int j : links[i]) k += f[j] == id;
        return k;
    };
    auto sea = [&](int i) { return !a[i] && !map.lake[i] && !f[i]; };
    queue.clear();
    const bool radial = cfg.script == MapScript::TiltedAxis;
    const int center = h / 2 * w + w / 2;
    auto &counts = bytes[0];
    if (radial) {
        auto &coastal = bytes[1];
        // GetPlotXY 的末参数并不裁剪范围，平方框内先放永久冰。
        for (int u = -4; u <= 4; ++u)
            for (int v = -4; v <= 4; ++v) {
                const int i = slot(center, u, v);
                if (sea(i) && rng.next(65) <= 25. * n * .075 * .15 / 16) f[i] = 3;
            }
        // 七轮扩张按原脚本的目标下标写入：未赋值的 i 转为零，非候选格自身。
        for (int loss : {15, 15, 15, 10, 10, 10, 10}) {
            queue.clear();
            for (int u = -8; u <= 8; ++u)
                for (int v = -8; v <= 8; ++v) {
                    const int i = slot(center, u, v);
                    if (i == off || !sea(i)) continue;
                    int k = around(i, 3);
                    if (k) {
                        // 原脚本传给邻陆检查的是偏移量本身，而不是中心加偏移后的坐标。
                        coastal[i] = u >= 0 && v >= 0 && adjacent(a, v * w + u, 1);
                        queue.push_back(i);
                        counts[i] = k;
                    }
                }
            for (int i : queue) {
                const double chance =
                    (n * .075 * loss / queue.size() + 10 * counts[i]) / (coastal[i] ? 5 : 1);
                if (rng.next(100) <= chance) f[0] = 3;
            }
        }
    } else {
        const double ice_scale = cfg.script == MapScript::Primordial ? 2. / 3 : 1.;
        for (int base : {0, n - w})
            for (int i = base; i < base + w; ++i)
                if (sea(i) && !adjacent(a, i, 1)) queue.push_back(i);
        for (int i : queue)
            if (rng.next(100) <= 2.25 * ice_scale * n / queue.size()) f[i] = 3;
        // 初始冰仅在两极，每轮最多向内一行。先收集整轮候选、再写入，保持原格号抽签顺序。
        const RowGrid grid(*this);
        RowGrid::Plane ice{}, open{};
        for (int y = 0; y < h; ++y) {
            if (std::min(y, h - y - 1) > 7) continue;
            const int i = y * w;
            ice[y + 1] = row_equal(&f[i], w, 3);
            open[y + 1] = row_equal(&a[i], w, 0) & row_equal(&map.lake[i], w, 0) & row_equal(&f[i], w, 0);
        }
        int depth = 0;
        for (double pct : {2.25, 2.25, 2.25, 1.5, 1.5, 1.5, 1.5}) {
            queue.clear();
            ++depth;
            for (int y = 0; y < h; ++y) {
                if (std::min(y, h - y - 1) > depth) continue;
                const auto candidates = open[y + 1] & grid.neighbors(ice[y], ice[y + 1], ice[y + 2], y);
                each_bit(candidates, y * w, [&](int i) {
                    queue.push_back(i);
                    counts[i] = around(i, 3);
                });
            }
            for (int i : queue)
                if (rng.next(100) <=
                    (n * pct * ice_scale / queue.size() + 10 * counts[i]) / (adjacent(a, i, 1) ? 5 : 1)) {
                    f[i] = 3;
                    const auto bit = RowBits(1) << (i % w);
                    ice[1 + i / w] |= bit;
                    open[1 + i / w] &= ~bit;
                }
        }
    }
    map.calls[10] = rng.calls;
    const int pole = int(std::ceil(h - h * .9));
    const int marsh_pct =
        radial ? 1 + map.effective_rainfall / 2 : settings.marsh + int(std::floor(delta / 2.));
    const int forest_pct = radial ? 18 + map.effective_rainfall : settings.forest + delta;
    const int jungle_pct = radial ? 40 + map.effective_rainfall : settings.jungle + delta;
    int tiles = 0, forest = 0, jungle = 0, marsh = 0, reef = 0, hot = 0, shoals = 0;
    auto grow = [&](int i, int id) {
        return rng.next(450) <= std::array{300, 350, 450, 450, 250, 100, 100}[around(i, id)];
    };
    // 候选中只有陆地和可长礁石的浅海参与。海格不改变植被配额；同一行仍按格号交错抽数。
    const RowGrid grid(*this);
    RowGrid::Plane wet{};
    for (int y = 0; y < h; ++y) wet[y + 1] = row_equal(&map.wet[y * w], w, 1);
    for (int y = 0; y < h; ++y) {
        const int base = y * w;
        auto sites = row_equal(&a[base], w, 1);
        if (radial || std::abs(y - h / 2) < h * .351) {
            const auto near = grid.neighbors(wet[y], wet[y + 1], wet[y + 2], y);
            sites |= row_equal(&b[base], w, 1) & row_equal(&map.lake[base], w, 0) & ~wet[y + 1] & ~near;
        }
        sites &= row_equal(&f[base], w, 0) & ~row_equal(&e[base], w, 2);
        each_bit(sites, base, [&](int i) {
            const int distance = radial ? map.distance(i, center) : y;
            const int eq_dist = std::abs(distance - h / 2);
            if (!a[i]) {
                if ((!radial || distance > pole) &&
                    100 * reef <= (radial ? 8 : 9) * (++shoals)) {
                    int score = 3 * (radial ? (distance - pole + 1) / 2 : eq_dist) +
                                std::array{100, 125, 150, 175, 175, 10000, 10000}[around(i, 7)];
                    if (rng.next(200) >= score) {
                        f[i] = 7;
                        ++reef;
                    }
                }
                return;
            }
            ++tiles;
            if (b[i] == 2 && !e[i] && 100 * marsh <= marsh_pct * tiles && grow(i, 4)) {
                ++marsh;
                f[i] = 4;
                return;
            }
            bool temperate = b[i] == 2 || b[i] == 3;
            if (temperate && eq_dist * 9 <= h && 100 * jungle <= jungle_pct * (++hot) && grow(i, 5)) {
                ++jungle;
                f[i] = 5;
                b[i] = 3;
                return;
            }
            if ((temperate || b[i] == 5) && 100 * forest <= forest_pct * tiles && grow(i, 6)) {
                ++forest;
                f[i] = 6;
            }
        });
    }
    // 倾斜轴线自己统计植被，公共生成器中的陆地数仍为零，后续不补地热裂缝，绿洲仅在计数为零时能过配额检查。
    cover_tiles = radial ? 0 : tiles;
    map.calls[11] = rng.calls;
}
} // 命名空间 seedlab
