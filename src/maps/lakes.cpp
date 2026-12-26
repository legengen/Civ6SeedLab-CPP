#include "generator.hpp"
namespace seedlab {
namespace {
class Lakes final : public MapGenerator {
    Field coarse, medium, fine;
    void plots(Map &, Random &) override;

  public:
    Lakes(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = map_size(c.size).continents * 4,
                        .restrict_lake_sources = false,
                        .major_fertility = 150,
                        .lower_coastal_peaks = false}),
          coarse(g, 32, 3), medium(g, 64, 4), fine(g, 64, 5) {
    }
};
void Lakes::plots(Map &map, Random &rng) {
    const int n = grid.n;
    auto &land = map.land;
    auto &heights = bytes[0];
    auto &eligible = bytes[1];
    std::fill(land.begin(), land.end(), 0);
    land[0] = 2;
    const std::array<Field *, 3> fields{&coarse, &medium, &fine};
    for (int layer = 0; layer < 3; ++layer) {
        Field &f = *fields[layer];
        f.fill(rng);
        f.sample(heights);
        const int cutoff = f.quant(std::array{81, 88, 95}[layer] - 4 * (cfg.sea - 2));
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
    // 千湖在海陆阶段把局部世界年龄固定为 1，外层世界年龄仍用于大陆边界。
    tectonics(map, rng, 1, 5, 10, 5);
    lonely_mountains(map, rng, 11);
}
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_lakes(const Grid &grid, const Config &cfg) {
    return std::make_unique<Lakes>(grid, cfg);
}
} // 命名空间 seedlab
