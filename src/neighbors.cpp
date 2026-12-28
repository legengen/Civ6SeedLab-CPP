#include "diagnostics/profile.hpp"
#include "internal.hpp"

namespace seedlab {
namespace {
// 只有最近一次区域重算时已是水域的湖格才供水；地貌本身的供水属性另算。
bool neighbor_water(const Map &a, const Layer &region_land, int i) {
    return (a.lake[i] && !region_land[i]) || a.feature[i] == 8 || supplies_water(a.wonder[i]);
}

// 边界必须走真实拓扑，既要支持横向环绕，也要支持内海和倾斜轴线的开放边界。
void sum_neighbors(const Grid &g, const int *src, Neighbors *out) {
    const auto edge = [&](int i) {
        int sum = 0;
        for (int j : g.links[i]) sum += src[j];
        out[i].packed = sum;
    };
    const int w = g.w;
    for (int x = 0; x < w; ++x) {
        edge(x);
        edge(g.n - w + x);
    }
    for (int y = 1; y < g.h - 1; ++y) {
        const int row = y * w, offset = y & 1;
        edge(row);
        edge(row + w - 1);
        // 行内六个输入都是连续数组，且不读写同一个缓冲区，编译器可直接向量化。
        const int *up = src + row - w + offset, *down = src + row + w + offset;
        for (int x = 1; x < w - 1; ++x) {
            out[row + x].packed =
                src[row + x - 1] + src[row + x + 1] + up[x - 1] + up[x] + down[x - 1] + down[x];
        }
    }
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
    sum_neighbors(g, scratch.data(), out.data());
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
