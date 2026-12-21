#include "spatial.hpp"
#include "internal.hpp"
#include <sstream>

namespace seedlab::cli::rules {
OpeningSpec OpeningSpec::read(std::istream &in) {
    OpeningSpec result;
    auto &c = result.start;
    std::string line, extra;
    std::getline(in, line);
    std::istringstream config(line);
    if (!(config >> c.leader >> c.game_seed >> c.ai >> c.minors >> result.radius >> result.max_colonies) ||
        (config >> extra) || (c.ai != -1 && (c.ai < 1 || c.ai > 19)) || c.minors < -1 || c.minors > 24 ||
        result.radius < 0 || result.radius > 3 || result.max_colonies < -1 || result.max_colonies > 6996 ||
        !std::getline(in, result.condition) || !std::getline(in, result.priority) ||
        (result.condition.empty() && !result.priority.empty()))
        throw std::invalid_argument("文明开局参数不完整或越界");
    if (c.leader != "RANDOM") c.leader = find_leader(c.leader).key;
    return result;
}

Spatial::Spatial(const Map &m, std::span<const Engine::Rings> neighbors, const StartResult &s)
    : map(m), rings(neighbors), start(s) {
}

bool Spatial::valid_capital() const {
    return start.player() >= 0 && map.can_settle(start.player());
}

// 仅把可原地建城的起点及一环当作假设边界。禁建半径不是通行障碍。
void Spatial::boundaries() {
    closed.assign(map.count(), 0);
    auto block = [&](int i, int mask) {
        if (!map.can_settle(i)) return;
        closed[i] |= mask;
        for (int j : std::span(rings[i]).first<6>())
            if (j < map.count()) closed[j] |= mask;
    };
    block(start.player(), close_capital);
    for (int i : start.minor_starts) block(i, close_minors);
}

const std::vector<int> &Spatial::distances(int route) {
    auto &d = paths[route];
    if (!d.empty()) return d;
    const int barrier = route & (close_minors | close_capital);
    if (barrier && closed.empty()) boundaries();
    const int n = map.count();
    d.assign(n, -1);
    queue.clear();
    auto visit = [&](int j, int distance) {
        if (j < 0 || j >= n || d[j] >= 0 || (barrier && (closed[j] & barrier))) return;
        if (!map.land[j] && (!(route & sea) || (map.biome[j] != 1 && !map.lake[j]))) return;
        if (impassable(map, j) || map.feature[j] == 1) return;
        d[j] = distance;
        queue.push_back(j);
    };
    if (route & opponents) {
        for (int i : std::span(start.seats).subspan(1)) visit(i, 0);
    } else
        visit(start.player(), 0);
    for (std::size_t k = 0; k < queue.size(); ++k) {
        const int i = queue[k];
        for (int j : std::span(rings[i]).first<6>()) visit(j, d[i] + 1);
    }
    return d;
}

// 物理陆块含山脉，既不是地质大陆，也不是移民可达分量。按需标记触及的分量。
int Spatial::island(int tile) {
    if (!map.land[tile]) return -1;
    if (components.empty()) components.assign(map.count(), -1);
    if (components[tile] >= 0) return components[tile];
    components[tile] = tile;
    queue.assign(1, tile);
    for (std::size_t k = 0; k < queue.size(); ++k) {
        for (int j : std::span(rings[queue[k]]).first<6>()) {
            if (j >= map.count() || !map.land[j] || components[j] >= 0) continue;
            components[j] = tile;
            queue.push_back(j);
        }
    }
    return tile;
}

void Spatial::mark(std::vector<unsigned char> &blocked, int i, int mask) {
    blocked[i] |= mask;
    for (int k = 0; k < 36; ++k) {
        int j = rings[i][k];
        if (j < map.count() && map.land[j] && (k < 18 || island(i) == island(j))) blocked[j] |= mask;
    }
}

int Spatial::conflicts(int tile) {
    if (occupied.empty()) {
        occupied.assign(map.count(), 0);
        if (valid_capital()) mark(occupied, start.player(), capital);
        // 非法起点不能当作已建城市。对陆上开拓者保守排除一步内可能落城的冲突并集。
        auto reserve = [&](int i, int mask) {
            if (map.can_settle(i))
                mark(occupied, i, mask);
            else if (map.land[i]) {
                for (int j : std::span(rings[i]).first<6>())
                    if (j < map.count() && map.can_settle(j)) mark(occupied, j, mask);
            }
        };
        for (int i : std::span(start.seats).subspan(1)) reserve(i, major);
        for (int i : start.minor_starts) reserve(i, minor);
    }
    return occupied[tile];
}

void Spatial::pack(std::vector<std::pair<double, int>> &order, int max_colonies) {
    // 按方案数值降序、格号升序，后续列只读这同一组城址，不为某一列重新挑选。
    std::sort(order.begin(), order.end());
    cities.push_back(start.player());
    std::vector<unsigned char> blocked(map.count());
    candidates.reserve(order.size());
    for (auto &entry : order) {
        const int i = entry.second;
        candidates.push_back(i);
        if (blocked[i] || (max_colonies >= 0 && int(cities.size()) > max_colonies)) continue;
        cities.push_back(i);
        mark(blocked, i, 1);
    }
    planned = true;
}

std::span<const int> Spatial::region(int radius, bool water) {
    if (covered.empty()) {
        std::vector<unsigned char> seen(map.count());
        auto add = [&](int i) {
            if (i >= map.count() || seen[i] || (!water && !map.land[i])) return;
            seen[i] = 1;
            covered.push_back(i);
        };
        for (int i : cities) {
            add(i);
            for (int j : std::span(rings[i]).first(3 * radius * (radius + 1))) add(j);
        }
        std::sort(covered.begin(), covered.end());
    }
    return covered;
}
} // 命名空间 seedlab::cli::rules
