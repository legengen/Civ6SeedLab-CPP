#include "generator.hpp"
namespace seedlab {
namespace {
class Pangaea final : public MapGenerator {
    Field body, rift;
    void plots(Map &map, Random &rng) override {
        auto &info = map.landmass;
        auto &land = map.land;
        auto &heights = bytes[0];
        std::fill(land.begin(), land.end(), 0);
        // 被淘汰的尝试也会消耗随机数。只重建分形，不重置地图随机流。
        do {
            if (++info.attempts > 512) throw std::runtime_error("盘古大陆连续 512 次未生成合格的主陆块");
            const int grain = rng.next(7) < 4 ? 1 : 2;
            const int rift_grain = rng.next(3);
            body.continental(rng, rift, grain, rift_grain);
            body.sample(heights);
            const int cutoff = body.quant(48 + 5 * cfg.sea);
            info.land = 0;
            for (int i = 0; i < grid.n; ++i) {
                land[i] = heights[i] > cutoff;
                info.land += land[i];
            }
            info.largest = largest_landmass(land);
        } while (!info.land || 100 * info.largest < 84 * info.land);
        map.calls[0] = rng.calls;
        land[grid.n] = 1;
        const int age = std::array{0, 5, 3, 2}[cfg.world_age];
        tectonics(map, rng, age, 4, 10, 1);
        // XP2 把 GetArea() 的区域对象与数字 ID 直接比较，两个方向都匹配不到。
        // 方向仍抽一次，行数不抽，海陆和海拔保持原位。
        rng.next(2);
        map.calls[3] = rng.calls;
    }

  public:
    Pangaea(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = (3 * map_size(c.size).continents + 1) / 2,
                        .restrict_lake_sources = true,
                        .major_fertility = 300,
                        .lower_coastal_peaks = true,
                        .water_preset = 2}),
          body(g, 32, 1), rift(g, 32, 1) {
    }
};
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_pangaea(const Grid &grid, const Config &cfg) {
    return std::make_unique<Pangaea>(grid, cfg);
}
} // 命名空间 seedlab
