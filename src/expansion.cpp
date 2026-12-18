#include "expansion.hpp"
#include <algorithm>
#include <bit>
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

// 一个掩码覆盖的每一位都是不同的全球孤品。只比较地理集中度。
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
            if (int(members.size()) < minimum) continue;
            for (int i : cells)
                if (m.can_settle(i)) visit(i, members);
        }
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
    // 地图预览和批量筛选共用同一窗口。这里不枚举城址、不计算占有或改良方案。
    const auto c = best_cluster(m, rings, plots, radius, 1);
    out << "{\"radius\":" << radius << ",\"center\":" << c.center << ",\"actual\":" << c.radius
        << ",\"landTotal\":" << c.land_total << ",\"continents\":" << c.continents << ",\"plots\":[";
    for (std::size_t i = 0; i < c.plots.size(); ++i) {
        if (i) out << ',';
        out << c.plots[i];
    }
    out << "]}";
}
} // 命名空间 seedlab::cli
