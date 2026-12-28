#include "diagnostics/profile.hpp"
#include "neighbor_reduce.hpp"

namespace seedlab {
namespace {
// 只有最近一次区域重算时已是水域的湖格才供水；地貌本身的供水属性另算。
bool neighbor_water(const Map &a, const Layer &region_land, int i) {
    return (a.lake[i] && !region_land[i]) || a.feature[i] == 8 || supplies_water(a.wonder[i]);
}
} // 匿名命名空间

void summarize_neighbors(const Grid &g, const Map &a, const Layer &region_land, Ints &scratch,
                         std::vector<Neighbors> &out) {
    SEEDLAB_PROFILE_SCOPE(resource_neighbors);
    using N = Neighbors;
    scratch.resize(g.n + 2);
    scratch[g.off] = 0; // 越界处不贡献任何计数，尤其不能当成水格。
    for (int i = 0; i < g.n; ++i) {
        const bool water = !a.land[i], mountain = a.elevation[i] == 2, blocked = impassable(a, i);
        scratch[i] = N::contribution(N::blocked, blocked) | N::contribution(N::water, water) |
                     N::contribution(N::desert, !mountain && a.biome[i] == 4) |
                     N::contribution(N::snow, !mountain && a.biome[i] == 6) |
                     N::contribution(N::coast, water && !blocked) |
                     N::contribution(N::fresh, neighbor_water(a, region_land, i)) |
                     N::contribution(N::mountain, mountain) | N::contribution(N::ice, a.feature[i] == 3) |
                     N::contribution(N::land, !water) | N::contribution(N::wonder, a.wonder[i] != 0);
    }
    out.resize(g.n);
    reduce_neighbors(g, scratch, out, std::plus<int>{});
}

bool Engine::fresh_water(int i) const {
    const auto &a = impl->map;
    if (i < 0 || i >= a.count() || !a.land[i] || impassable(a, i)) return false;
    if (a.wet[i] || a.feature[i] == 8 || supplies_water(a.wonder[i])) return true;
    if (!a.lowland.empty()) return impl->neighbors[i][Neighbors::fresh] != 0;
    for (int j : impl->links[i])
        if (j != impl->off && neighbor_water(a, impl->region_land, j)) return true;
    return false;
}
} // 命名空间 seedlab
