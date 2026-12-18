#include "expansion.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <ostream>
#include <stdexcept>
#include <tuple>

namespace seedlab::cli {
namespace {
using Bits = std::uint64_t;
using Rings = std::span<const Engine::Rings>;
constexpr Bits bit(int id) {
    return Bits{1} << id;
}

// 一个掩码覆盖的每一位都是不同的全球孤品。几何中心不是强制要建立的第一座城。
struct Disk {
    int center = -1, radius{}, sum{}, land_total{};
    Bits items{};
    int count() const { return std::popcount(items); }
    void add(int id, int distance) {
        items |= bit(id);
        radius = std::max(radius, distance);
        sum += distance;
    }
    auto rank() const { return std::tuple(-count(), radius, sum, center); }
};
Cluster describe(const Map &m, std::span<const int> plots, const Disk &disk) {
    Cluster result{disk.center, disk.radius, disk.sum, disk.land_total, 0, {}};
    Bits zones = 0;
    for (int i = 0; i < int(plots.size()); ++i) {
        if (!(disk.items & bit(i))) continue;
        result.plots.push_back(plots[i]);
        if (m.continent[plots[i]] >= 0) zones |= bit(m.continent[plots[i]]);
    }
    result.continents = std::popcount(zones);
    return result;
}

// 天然资源层已经包含扩湖结果，不能用生成中间阶段的最大陆块代替。只标含孤品的连通块。
// 山脉属于地理陆块，不代表移民可通行；这里不模拟寻路，也不受游戏洲界限制。
struct Land {
    std::vector<int> label;
    int largest{};
    template <class Visit>
    void centers(const Map &m, Rings rings, std::span<const int> plots, int minimum, Visit visit) {
        if (int(plots.size()) < minimum) return;
        if (plots.size() > 64) throw std::logic_error("超出孤品掩码范围");
        label.assign(m.count(), -1);
        std::vector<int> cells, members;
        cells.reserve(m.count());
        for (int start : plots) {
            if (label[start] >= 0) continue;
            cells.clear();
            cells.push_back(start);
            label[start] = start;
            for (std::size_t p = 0; p < cells.size(); ++p) {
                for (int j : std::span(rings[cells[p]]).first(6)) {
                    if (j < 0 || j >= m.count() || !m.land[j] || label[j] >= 0) continue;
                    label[j] = start;
                    cells.push_back(j);
                }
            }
            members.clear();
            for (int k = 0; k < int(plots.size()); ++k)
                if (label[plots[k]] == start) members.push_back(k);
            largest = std::max(largest, int(members.size()));
            if (int(members.size()) < minimum) continue;
            for (int i : cells)
                if (m.can_settle(i)) visit(i, members);
        }
    }
};

// 单图才保留所有半径的精确前沿。相同距离的一组要一起加入，避免把半圈误报为一个区域。
struct Profile {
    Land land;
    std::vector<Disk> curve;
    std::map<int, std::vector<Disk>> bands;
    Profile(const Map &m, Rings rings, std::span<const int> plots, int requested) {
        for (int r : {6, 10, 15, requested}) bands.try_emplace(r);
        std::vector<Disk> best(plots.size() + 1);
        std::vector<std::pair<int, int>> near;
        land.centers(m, rings, plots, 1, [&](int center, const auto &members) {
            near.clear();
            for (int k : members) near.emplace_back(m.distance(center, plots[k]), k);
            std::sort(near.begin(), near.end());
            Disk disk{center, 0, 0, int(members.size())};
            auto band = bands.begin();
            for (std::size_t j = 0; j < near.size();) {
                const int d = near[j].first;
                while (band != bands.end() && band->first < d) {
                    if (disk.items) band->second.push_back(disk);
                    ++band;
                }
                do {
                    disk.add(near[j++].second, d);
                } while (j < near.size() && near[j].first == d);
                auto &target = best[j];
                if (target.center < 0 || disk.rank() < target.rank()) target = disk;
            }
            for (; band != bands.end(); ++band) band->second.push_back(disk);
        });
        // 较多品种且半径不大的方案支配较少品种的方案。保留所有真正增加覆盖量的拐点。
        for (auto it = best.rbegin(); it != best.rend(); ++it)
            if (it->center >= 0 && (curve.empty() || it->radius < curve.back().radius))
                curve.push_back(*it);
        std::reverse(curve.begin(), curve.end());
        for (auto &[limit, group] : bands) {
            std::sort(group.begin(), group.end(),
                      [](const Disk &a, const Disk &b) { return a.rank() < b.rank(); });
            std::vector<Disk> choices;
            for (const auto &d : group) {
                // 同一陆块的超集可原样复用子集的城市，且已经按密度排在前面。
                // 所以只剔除被完整包含的集合；相差一个品种也可能改变直坐收益。
                if (std::none_of(choices.begin(), choices.end(),
                                 [&](const Disk &prev) { return (d.items & ~prev.items) == 0; }))
                    choices.push_back(d);
            }
            group = std::move(choices);
        }
    }
};

struct Site {
    int tile{};
    Bits direct{}, reach{};
};
struct Layout {
    std::vector<int> cities;
    Bits work{}, direct{};
    bool capped{};
    int hits() const { return std::popcount(work | direct); }
    auto score() const { return std::pair(hits(), std::popcount(direct)); }
};

// 每座城最多直坐一个品种。把城分成直坐孤品的城和只靠三环取货的城，后者最多需要两座。
// 先试直坐多的组合。同样达标数下，直坐越多，总改良次数越少。
struct Planner {
    const Map &m;
    int n;
    std::vector<Site> direct, support;
    Planner(const Map &map, Rings rings, const Land &land, const Cluster &region)
        : m(map), n(int(region.plots.size())) {
        std::map<int, Site> sites;
        for (int k = 0; k < n; ++k) {
            int p = region.plots[k];
            auto add = [&](int i) {
                if (i < 0 || i >= m.count() || land.label[i] != land.label[p] || !m.can_settle(i)) return;
                auto &s = sites[i];
                s.tile = i;
                s.reach |= bit(k);
                if (i == p) s.direct = bit(k);
            };
            add(p);
            for (int i : std::span(rings[p]).first<36>()) add(i);
        }
        for (auto &[i, s] : sites) (s.direct ? direct : support).push_back(s);
        auto rank = [&](const Site &s) {
            return std::tuple(-std::popcount(s.reach), m.distance(region.center, s.tile), s.tile);
        };
        for (auto *v : {&direct, &support})
            std::sort(v->begin(), v->end(),
                      [&](const Site &a, const Site &b) { return rank(a) < rank(b); });
    }
    Layout solve(int cap, int budget, Layout best) const {
        int remaining = 25000;
        best.capped = false;
        std::vector<int> cities;
        auto free = [&](int i) {
            return std::none_of(cities.begin(), cities.end(), [&](int j) { return m.distance(i, j) < 4; });
        };
        for (int d = std::min(cap, int(direct.size())); d >= 0 && remaining > 0; --d) {
            const auto bound = std::pair(std::min(n, d + budget), d);
            if (bound <= best.score()) break;
            auto choose = [&](auto &&self, int begin, int left, Bits pressed, Bits covered) -> void {
                if (!left) {
                    const auto score = std::pair(std::min(d + budget, std::popcount(covered)), d);
                    if (score > best.score()) {
                        Bits work = covered & ~pressed;
                        while (std::popcount(work) > budget) work &= work - 1;
                        best = {cities, work, pressed};
                    }
                    if (int(cities.size()) == cap || score == bound) return;
                }
                const auto &pool = left ? direct : support;
                const int end = int(pool.size()) - std::max(1, left) + 1;
                for (int i = begin; i < end && best.score() < bound; ++i) {
                    if (--remaining < 0) return;
                    const auto &s = pool[i];
                    if (!(s.reach & ~covered) || !free(s.tile)) continue;
                    cities.push_back(s.tile);
                    self(self, left == 1 ? 0 : i + 1, std::max(0, left - 1), pressed | s.direct,
                         covered | s.reach);
                    cities.pop_back();
                }
            };
            choose(choose, 0, d, 0, 0);
        }
        best.capped =
            remaining <= 0 && best.score() < std::pair(std::min(n, cap + budget), std::min(n, cap));
        return best;
    }
};

void numbers(std::ostream &out, const std::vector<int> &values) {
    out << '[';
    bool first = true;
    for (int v : values) {
        if (!first) out << ',';
        first = false;
        out << v;
    }
    out << ']';
}
constexpr std::array caps{1, 2, 3, 5, 8};
using Menu = std::array<Layout, caps.size() * 3>;
using Score = std::pair<int, int>;
Score ceiling(int n, int k) {
    return {std::min(n, caps[k / 3] + k % 3), std::min(n, caps[k / 3])};
}
Menu layouts(const Planner &planner) {
    Menu result;
    for (int k = 0; k < int(result.size()); ++k) {
        Layout prior;
        if (k >= 3) prior = result[k - 3];
        if (k % 3 && result[k - 1].score() > prior.score()) prior = result[k - 1];
        result[k] = planner.solve(caps[k / 3], k % 3, std::move(prior));
    }
    return result;
}
struct Report {
    Cluster area;
    Menu menu;
    void write(std::ostream &out) const {
        out << "{\"center\":" << area.center << ",\"radius\":" << area.radius
            << ",\"landTotal\":" << area.land_total << ",\"plots\":";
        numbers(out, area.plots);
        out << ",\"layouts\":[";
        for (int k = 0; k < int(menu.size()); ++k) {
            const auto &plan = menu[k];
            if (k) out << ',';
            out << "{\"cap\":" << caps[k / 3] << ",\"budget\":" << k % 3 << ",\"cities\":";
            numbers(out, plan.cities);
            std::vector<int> work;
            for (int i = 0; i < int(area.plots.size()); ++i)
                if (plan.work & bit(i)) work.push_back(area.plots[i]);
            out << ",\"work\":";
            numbers(out, work);
            out << ",\"capped\":" << (plan.capped ? "true" : "false") << '}';
        }
        out << "]}";
    }
};
} // 匿名命名空间

Cluster best_cluster(const Map &m, Rings rings, std::span<const int> plots, int radius, int minimum) {
    if (int(plots.size()) < minimum) return {};
    // 三角不等式：同窗的每个成员都应有至少 N 个（含自身）距离不超过 2R 的成员。
    if (minimum > 1) {
        int possible = 0;
        for (int p : plots) {
            int pairs = 0;
            for (int q : plots) pairs += m.distance(p, q) <= 2 * radius;
            if (pairs >= minimum && ++possible >= minimum) break;
        }
        if (possible < minimum) return {};
    }
    Disk best;
    Land land;
    land.centers(m, rings, plots, minimum, [&](int i, const auto &members) {
        Disk disk{i, 0, 0, int(members.size())};
        int left = int(members.size());
        const int need = std::max(minimum, best.count());
        for (int k : members) {
            int d = m.distance(i, plots[k]);
            if (d <= radius) disk.add(k, d);
            if (disk.count() + --left < need) return;
        }
        if (disk.rank() < best.rank()) best = disk;
    });
    return describe(m, plots, best);
}

void write_expansion(std::ostream &out, const Map &m, Rings rings, std::span<const int> plots, int radius) {
    const Profile analysis(m, rings, plots, radius);
    // 同一中心和产地集合在多个半径、不同预算之间共用同一份组合搜索结果。
    std::map<std::pair<int, Bits>, Report> cache;
    std::vector<const Report *> regions;
    auto report = [&](const Disk &d) {
        auto [it, inserted] = cache.try_emplace(std::pair(d.center, d.items));
        if (inserted) {
            auto &r = it->second;
            r.area = describe(m, plots, d);
            r.menu = layouts(Planner(m, rings, analysis.land, r.area));
        }
        return &it->second;
    };
    auto index = [&](const Report *r) {
        auto it = std::find(regions.begin(), regions.end(), r);
        int i = int(it - regions.begin());
        if (it == regions.end()) regions.push_back(r);
        return i;
    };
    std::vector<int> curve;
    for (const auto &d : analysis.curve) curve.push_back(index(report(d)));
    out << "{\"radius\":" << radius << ",\"largest\":" << analysis.land.largest << ",\"curve\":";
    numbers(out, curve);
    out << ",\"bands\":[";
    bool first = true;
    for (const auto &[limit, group] : analysis.bands) {
        // 备选展示去重不影响按预算找最优。直坐空间宽松的次密集区有时更划算。
        std::vector<int> ids, winners, uncertain;
        std::vector<Bits> shown;
        std::array<Score, std::tuple_size_v<Menu>> unknown{};
        int trials = 0;
        for (const auto &d : group) {
            bool display = shown.size() < 3 &&
                           std::none_of(
                               shown.begin(), shown.end(),
                               [&](Bits prev) { return 3 * std::popcount(d.items & ~prev) < d.count(); });
            bool competitive = false;
            for (int k = 0; k < int(winners.size()); ++k)
                competitive |= ceiling(d.count(), k) > regions[winners[k]]->menu[k].score();
            if (!display && !competitive) continue;
            // 上限只用于单图交互的组合试排，不影响固定半径及最小半径这两项精确统计。
            if (!display && trials >= 32) {
                for (int k = 0; k < int(unknown.size()); ++k)
                    unknown[k] = std::max(unknown[k], ceiling(d.count(), k));
                continue;
            }
            const auto *r = report(d);
            ++trials;
            if (display) {
                shown.push_back(d.items);
                ids.push_back(index(r));
            }
            if (winners.empty()) winners.assign(r->menu.size(), ids.front());
            for (int k = 0; k < int(winners.size()); ++k) {
                const auto &layout = r->menu[k];
                if (layout.capped) unknown[k] = std::max(unknown[k], ceiling(d.count(), k));
                if (layout.score() > regions[winners[k]]->menu[k].score()) winners[k] = index(r);
            }
        }
        for (int k = 0; k < int(winners.size()); ++k)
            if (unknown[k] > regions[winners[k]]->menu[k].score()) uncertain.push_back(k);
        if (!first) out << ',';
        first = false;
        out << "{\"limit\":" << limit << ",\"ids\":";
        numbers(out, ids);
        out << ",\"winners\":";
        numbers(out, winners);
        out << ",\"uncertain\":";
        numbers(out, uncertain);
        out << '}';
    }
    out << "],\"regions\":[";
    for (std::size_t i = 0; i < regions.size(); ++i) {
        if (i) out << ',';
        regions[i]->write(out);
    }
    out << "]}";
}
} // 命名空间 seedlab::cli
