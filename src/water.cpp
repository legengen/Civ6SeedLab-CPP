#include "areas.hpp"
#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include "neighbor_reduce.hpp"
namespace seedlab {
namespace {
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
} // 匿名命名空间
void Engine::Impl::hydro() {
    SEEDLAB_PROFILE_SCOPE(rivers);
    const auto &a = map.land;
    const auto &e = map.elevation;
    auto &flow = map.rivers;
    auto &wet = map.wet;
    auto &fresh = map.fresh;
    auto &lake = map.lake;
    auto &hd = bytes[0];
    auto &coast = bytes[1];
    auto &home = bytes[2];
    auto &score = ints[0];
    auto &area = ints[1];
    auto &sizes = ints[2];
    auto &edges = ints[3];
    auto &visited = ints[4];
    auto &contributions = ints[5];
    std::fill(flow.begin(), flow.end(), -1);
    for (auto *v : {&home, &wet, &fresh}) std::fill(v->begin(), v->end(), 0);
    for (auto *v : {&edges, &visited}) std::fill(v->begin(), v->end(), 0);
    auto water = [&](int i) { return i != off && !a[i]; };
    auto river = [&](int i, int k) { return i != off && flow[3 * i + k] >= 0; };
    // 火山阶段只改变海拔；湖区仍有效，陆地与山脉的分区必须重算。暂借 coast 存类别。
    for (int i = 0; i < n; ++i) {
        hd[i] = a[i] ? 2 + e[i] : 1;
        coast[i] = !a[i] ? 0 : e[i] == 2 ? 2 : 1;
    }
    label_areas(*this, coast, area, sizes);
    SEEDLAB_PROFILE_NEXT(river_scores);
    // 静态评分的六邻和最多为 6×40；临水、临湖各用三位计数，不把越界当成水。
    // 转向时的随机扰动仍按原顺序逐次抽取，不能提前并入这里。
    contributions[off] = 40;
    for (int i = 0; i < n; ++i)
        contributions[i] = hd[i] + 4 * (map.biome[i] == 4 && !e[i]) + (a[i] ? 0 : 1 << 8) + (lake[i] << 11);
    reduce_neighbors(*this, contributions, score, std::plus<int>{});
    for (int i = 0; i < n; ++i) {
        coast[i] = (score[i] & (7 << 8)) != 0;
        fresh[i] = (score[i] >> 11) && e[i] != 2 && a[i];
        score[i] = hd[i] * 20 + (score[i] & 255);
    }
    SEEDLAB_PROFILE_NEXT(river_sources);
    bank_tiles.clear();
    bank_ends.clear();
    int bank = 0;
    // 每格只存三条边，正反方向由完整的 dir 值区分。河岸顺序用于稍后的泛滥平原。
    auto set = [&](int i, int dir) {
        int k = dir % 3, j = links[i][k];
        flow[i * 3 + k] = static_cast<std::int8_t>(dir);
        home[i] = 1;
        ++edges[area[i]];
        // 南缘自有的两条斜边即使没有对岸，本格仍算临河。越界哨兵本身不能供水。
        if (a[i] && (j == off || a[j])) {
            wet[i] = 1;
            if (e[i] != 2) fresh[i] = 1;
            if (j != off) {
                wet[j] = 1;
                if (e[j] != 2) fresh[j] = 1;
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
                int v = (score[j] + rng.next(10)) * (k == original ? 11 : 12);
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
    // 按格号压紧河源候选。第二轮非临水陆地必须先抽数，不能按淡水提前剔除。
    const bool dense = generator->rules.rivers == MapGenerator::Rivers::dense;
    auto &inland = ints[5], &raised = ints[6];
    int count = 0, hills = 0;
    auto collect = [&](bool allow_coast) {
        count = hills = 0;
        for (int i = 0; i < n; ++i) {
            const bool inside = a[i] & (allow_coast | !coast[i]);
            inland[count] = raised[hills] = i;
            count += inside;
            hills += inside & (e[i] != 0);
        }
    };
    collect(false);
    auto attempt = [&](int i, int fresh_count, int sea_count) {
        if (fresh[i]) return;
        for (int k = 0; k < fresh_count; ++k) {
            const int j = rings[i][k];
            if (fresh[j] || (k >= 6 && k < sea_count && water(j))) return;
        }
        std::array<int, 4> cand{i, links[i][5], links[i][4], links[i][3]};
        for (int j = 0; j < 4; ++j) std::swap(cand[j], cand[j + rng.next(4 - j)]);
        for (int j : cand)
            if (a[j] && !water(links[j][0]) && !water(links[j][1])) {
                ++bank;
                drain(j);
                bank_ends.push_back(int(bank_tiles.size()));
                break;
            }
    };
    for (int j = 0; j < hills; ++j) attempt(raised[j], dense ? 18 : 60, dense ? 6 : 36);
    for (int j = 0; j < count; ++j)
        if (!rng.next(8)) attempt(inland[j], dense ? 18 : 60, dense ? 6 : 36);
    // 湿地后两轮水域半径为零，临水也可入选；普通图一环内不能有水。
    if (dense) collect(true);
    auto late = [&](int i) {
        const int id = area[i];
        if (edges[id] * 12 < sizes[id] + 12) attempt(i, dense ? 6 : 18, 0);
    };
    for (int j = 0; j < hills; ++j) late(raised[j]);
    for (int j = 0; j < count; ++j) late(inland[j]);
    map.calls[8] = rng.calls;
}
void Engine::Impl::lakes(int limit, bool restrict_sources) {
    SEEDLAB_PROFILE_SCOPE(lakes);
    // 低位禁止作湖中心和扩张格，高位只禁止作扩张格或严格模式的湖中心。
    auto &traits = ints[0], &near = ints[1];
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
        for (int j : links[i]) blocked[j] = 1;
    };
    int large = 0;
    for (int i = 0; i < n; ++i)
        if (!(blocked[i] & mask) && rng.next(40) == 0) {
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
        }
    map.calls[9] = rng.calls;
}
void Engine::Impl::water_bodies(bool after_wonders) {
    SEEDLAB_PROFILE_SCOPE(water_bodies);
    // 开湖已逐批标记。只有奇观把陆地改成水格后，才有必要重查与原水域的连通性。
    auto &lake = map.lake;
    if (after_wonders && std::any_of(map.wonders.begin(), map.wonders.end(),
                                    [&](const Wonder &p) { return lake[p.plots[0]] != 0; })) {
        auto &area = ints[0], &sizes = ints[1];
        label_areas(*this, map.land, area, sizes);
        for (int i = 0; i < n; ++i) lake[i] = !map.land[i] && sizes[area[i]] <= 9;
    }
    // 即使海陆没有变化，奇观也可能改海拔，淡水需读当前快照。
    auto &source = ints[0], &near = ints[1];
    std::copy_n(lake.begin(), n, source.begin());
    source[off] = 0;
    reduce_neighbors(*this, source, near, std::bit_or<int>{});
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
        for (double pct : {2.25, 2.25, 2.25, 1.5, 1.5, 1.5, 1.5}) {
            queue.clear();
            for (int i = 0; i < n; ++i)
                if (sea(i)) {
                    int k = around(i, 3);
                    if (k) {
                        queue.push_back(i);
                        counts[i] = k;
                    }
                }
            for (int i : queue)
                if (rng.next(100) <=
                    (n * pct * ice_scale / queue.size() + 10 * counts[i]) / (adjacent(a, i, 1) ? 5 : 1))
                    f[i] = 3;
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
    for (int i = 0; i < n; ++i) {
        if (f[i] || e[i] == 2) continue;
        const int distance = radial ? map.distance(i, center) : i / w;
        const int eq_dist = std::abs(distance - h / 2);
        if (!a[i]) {
            if (sea(i) && b[i] == 1 && !map.wet[i] && !adjacent(map.wet, i, 1) &&
                (radial ? distance > pole : eq_dist < h * .351) &&
                100 * reef <= (radial ? 8 : 9) * (++shoals)) {
                int score = 3 * (radial ? (distance - pole + 1) / 2 : eq_dist) +
                            std::array{100, 125, 150, 175, 175, 10000, 10000}[around(i, 7)];
                if (rng.next(200) >= score) {
                    f[i] = 7;
                    ++reef;
                }
            }
            continue;
        }
        ++tiles;
        if (b[i] == 2 && !e[i] && 100 * marsh <= marsh_pct * tiles && grow(i, 4)) {
            ++marsh;
            f[i] = 4;
            continue;
        }
        bool temperate = b[i] == 2 || b[i] == 3;
        if (temperate && eq_dist * 9 <= h && 100 * jungle <= jungle_pct * (++hot) && grow(i, 5)) {
            ++jungle;
            f[i] = 5;
            b[i] = 3;
            continue;
        }
        if ((temperate || b[i] == 5) && 100 * forest <= forest_pct * tiles && grow(i, 6)) {
            ++forest;
            f[i] = 6;
        }
    }
    // 倾斜轴线自己统计植被，公共生成器中的陆地数仍为零，后续不补地热裂缝，绿洲仅在计数为零时能过配额检查。
    cover_tiles = radial ? 0 : tiles;
    map.calls[11] = rng.calls;
}
} // 命名空间 seedlab
