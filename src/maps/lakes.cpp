#include "layer_recipe.hpp"
namespace seedlab {
namespace {
class Lakes final : public MapGenerator {
    const LayerRecipe recipe;
    std::array<Field, 3> fields;
    Relief plots(Map &, Random &) override;

  public:
    Lakes(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = map_size(c.size).continents * 4,
                        .restrict_lake_sources = false,
                        .major_fertility = 150,
                        .lower_coastal_peaks = false}),
          recipe(layer_recipe(c.script, 4 * (c.sea - 2), 1)),
          fields{Field(g, recipe.bands[0].height, recipe.bands[0].grain),
                 Field(g, recipe.bands[1].height, recipe.bands[1].grain),
                 Field(g, recipe.bands[2].height, recipe.bands[2].grain)} {}
};
MapGenerator::Relief Lakes::plots(Map &map, Random &rng) {
    const int n = grid.n;
    auto &land = map.land;
    auto &heights = bytes[0];
    auto &eligible = bytes[1];
    std::fill(land.begin(), land.end(), 0);
    land[0] = 2;
    for (int layer = 0; layer < 3; ++layer) {
        Field &f = fields[layer];
        f.fill(rng);
        f.sample(heights);
        const int cutoff = f.quant(recipe.bands[layer].cutoff);
        for (int i = 0; i < n; ++i)
            eligible[i] = heights[i] < cutoff && (!layer || (land[i] != 1 && !grid.adjacent(land, i, 1)));
        // 先判候选，后平移上一层海陆，最后按 i+1 写入。不能把这三步合并。
        if (layer) shift(land);
        for (int i = 0; i < n; ++i)
            if (eligible[i]) land[i + 1] = 1;
    }
    for (int i = 0; i < n; ++i)
        if (land[i] == 2) land[i] = 1;
    map.calls[0] = rng.calls;
    return recipe.relief;
}
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_lakes(const Grid &grid, const Config &cfg) {
    return std::make_unique<Lakes>(grid, cfg);
}
} // 命名空间 seedlab
