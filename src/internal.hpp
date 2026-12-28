#pragma once
#include "seedlab.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>
namespace seedlab {
struct Random {
    static constexpr std::uint32_t multiplier = 1103515245u, increment = 12345u;
    std::uint32_t state{}, calls{};
    int next(std::uint32_t n) {
        ++calls;
        state = state * multiplier + increment;
        return int((std::uint64_t(state >> 16) * n) >> 16);
    }
    // 对仿射递推做快速幂，跳过 k 次无须取值的抽取，包含 next(1)。
    void skip(unsigned k) {
        calls += k;
        std::uint32_t a = multiplier, b = increment;
        for (; k; k >>= 1) {
            if (k & 1) state = a * state + b;
            b *= a + 1u;
            a *= a;
        }
    }
};
using Ints = std::vector<int>;
inline int norm(int u, int v) {
    return std::max({std::abs(u), std::abs(v), std::abs(u + v)});
}
struct Grid {
    const int w, h, n, off;
    const bool wrap;
    struct Coord { Byte x, y; };

  private:
    struct Topology {
        std::vector<std::array<int, 6>> links;
        std::vector<std::array<std::int16_t, 60>> rings;
        Ints columns;
        std::vector<Coord> coords;
        explicit Topology(const Grid &);
    };
    std::shared_ptr<const Topology> topology() const;
    const std::shared_ptr<const Topology> data;

  public:
    const std::vector<std::array<int, 6>> &links;
    const std::vector<std::array<std::int16_t, 60>> &rings;
    const Ints &columns;
    const std::vector<Coord> &coords;
    Grid(int w, int h, bool wrap_x = true);
    int slot(int i, int u, int v) const {
        int y = i / w, ty = y + v;
        if (ty < 0 || ty >= h) return off;
        const int x = i % w + u + (ty >> 1) - (y >> 1);
        if (!wrap && (x < 0 || x >= w)) return off;
        return ty * w + (x + w) % w;
    }
    template <class T> bool adjacent(const std::vector<T> &layer, int i, int value) const {
        for (int j : links[i])
            if (j != off && layer[j] == value) return true;
        return false;
    }
};
// XP2 的 Features.Impassable 同时影响沿海资格、邻域障碍数和淡水肥力。
inline constexpr auto impassable_wonder = [] {
    std::array<bool, 46> table{};
    for (int id : {10, 11, 12, 14, 15, 16, 17, 19, 20, 21, 22, 23, 26, 27, 29, 37, 39, 40, 41, 45})
        table[id] = true;
    return table;
}();
inline bool impassable(const Map &map, int i) {
    return map.elevation[i] == 2 || map.feature[i] == 3 || impassable_wonder[map.wonder[i]];
}
inline bool supplies_water(int id) {
    return id == 8 || id == 39 || id == 40 || id == 44;
}
// 六邻每项最多为 6。十个三位计数可同时相加，不会跨项进位，最高位也不会触及符号位。
struct Neighbors {
    enum Field { blocked, water, desert, snow, coast, fresh, mountain, ice, land, wonder };
    int packed;
    static constexpr int contribution(Field field, bool present) { return int(present) << (3 * field); }
    int operator[](Field field) const { return (packed >> (3 * field)) & 7; }
};
void summarize_neighbors(const Grid &, const Map &, const Layer &region_land, Ints &scratch,
                         std::vector<Neighbors> &out);
// 只检查资源掩码，调用处另查占用、奇观及邻接限制。
bool resource_suitable(const Map &, int index, int id);
// 普通格从指定奇观获得的净增量。调用方先排除不可工作的格子。
TileYield wonder_bonus(int id, int biome, int elevation, int contacts);
class MapGenerator;
struct Ranked {
    int index, score;
};
// 同分项的交换顺序会改变中选位置，必须保留参考算法的分区逻辑。
// 仍按完整区间选枢轴、交换同分项，只跳过完全位于所需前缀之后的子区间。
// 同种资源的一批写入只关心入选集合。此时还可跳过整个落在前缀内的子区间。
template <bool ordered = true, class T> void sort_ranked_prefix(std::vector<T> &a, int count) {
    const auto part = [&](auto &&self, int l, int h) -> void {
        while (l < h && l < count && (ordered || h >= count)) {
            if (a[h].score > a[l].score) std::swap(a[l], a[h]);
            if (h - l == 1) break;
            int m = (l + h) >> 1;
            if (a[m].score >= a[l].score)
                std::swap(a[m], a[l]);
            else if (a[h].score >= a[m].score)
                std::swap(a[m], a[h]);
            if (h - l == 2) break;
            const auto p = a[m].score;
            int i = l + 1, j = h - 1;
            while (i <= j) {
                while (a[i].score > p) ++i;
                while (a[j].score < p) --j;
                if (i <= j) {
                    std::swap(a[i], a[j]);
                    ++i;
                    --j;
                }
            }
            if (j - l < h - i) {
                self(self, l, j);
                l = i;
            } else {
                self(self, i, h);
                h = j;
            }
        }
    };
    part(part, 0, int(a.size()) - 1);
}
template <class T> void sort_ranked(std::vector<T> &a) {
    sort_ranked_prefix(a, int(a.size()));
}
// 有效期仅到当前批次消费完。空视图表示由 CPU 从海拔与湖区自行计算。
struct RiverInput {
    const unsigned short *zones{};
    const Byte *scores{};
};
struct Engine::Impl : Grid {
    Config cfg;
    bool generated = false;
    int cover_tiles = 0, rain_delta = 0;
    std::vector<Ranked> choices;
    std::array<Ints, 2> coastal_candidates;
    // 按资源编号复用候选列表；格序只在建立索引时决定，评分和放置仍按原顺序执行。
    std::array<Ints, 64> resource_candidates;
    std::array<Ints, 7> regions;
    Map map;
    Layer region_land;
    std::vector<Neighbors> neighbors;
    Random rng, before_resources;
    std::unique_ptr<MapGenerator> generator;
    // 每个工作线程独享引擎，临时图层和队列按阶段复用。
    std::array<Layer, 10> bytes;
    std::array<Ints, 9> ints;
    Ints queue, pending, bank_tiles, bank_ends;
    std::vector<std::uint64_t> valid;
    std::vector<Ranked> ranks, order;
    explicit Impl(Config);
    void begin_generation(std::int32_t seed);
    const Map &finish_generation(std::uint64_t excluded_wonders);
    const Map &finish_after_volcanoes(std::uint64_t excluded_wonders, RiverInput input = {});
    void draw_continent_ids();
    void continents();
    using VolcanoPools = std::array<Ints, 7>;
    double volcano_target(int land) const;
    void place_volcano(int i);
    void complete_volcanoes(double target, VolcanoPools &pools);
    void volcanoes();
    void border_volcanoes(int land, int edge, std::span<const unsigned short> candidates = {});
    void hydro(RiverInput);
    void highland_rivers(const Layer &original_elevation);
    void lakes(int limit, bool restrict_sources);
    void water_bodies(bool after_wonders);
    void cover();
    void wonders(std::uint64_t excluded);
    void extras();
    void lowlands();
    bool resources(const std::function<bool(const Map &)> &accept);
};
} // 命名空间 seedlab
