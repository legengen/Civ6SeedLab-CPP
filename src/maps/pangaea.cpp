#include "generator.hpp"
namespace seedlab {
namespace {
class Pangaea final : public MapGenerator {
    Field body, rift;
    Ints queue;

    // 裂谷取另一张分形四分之三列的起伏，沿东西接缝向左右各衰减 16 列。
    void carve() {
        const int width = body.width, stride = body.stride;
        for (int y = 0; y <= body.height; ++y) {
            const int dx = (rift.z[(3 * width / 4) * stride + y] - 128) * width / 1024;
            for (int d = -15; d <= 15; ++d) {
                auto &value = body.z[((width + dx + d) % width) * stride + y];
                value = value * std::abs(d) / 16;
            }
        }
        std::copy_n(body.z.begin(), stride, body.z.begin() + width * stride);
    }
    // 只统计最大陆块的格数，后续不需要保留成员。
    int find_largest(const Layer &land) {
        int largest = 0;
        auto &seen = bytes[1];
        std::fill(seen.begin(), seen.end(), 0);
        for (int i = 0; i < grid.n; ++i) {
            if (!land[i] || seen[i]) continue;
            queue.assign(1, i);
            seen[i] = 1;
            for (std::size_t k = 0; k < queue.size(); ++k)
                for (int j : grid.links[queue[k]])
                    if (land[j] && !seen[j]) {
                        seen[j] = 1;
                        queue.push_back(j);
                    }
            largest = std::max(largest, int(queue.size()));
        }
        return largest;
    }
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
            if (rift_grain) rift.fill(rng, Field::Edge::open, rift_grain);
            body.fill(rng, Field::Edge::polar, grain);
            if (rift_grain) carve();
            // 初始分形使用四块无噪声板块。海拔阶段另用带噪声的板块。
            body.ridge(rng, 4, 1, 2, false);
            body.sample(heights);
            const int cutoff = body.quant(48 + 5 * cfg.sea);
            info.land = 0;
            for (int i = 0; i < grid.n; ++i) {
                land[i] = heights[i] > cutoff;
                info.land += land[i];
            }
            info.largest = find_largest(land);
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
                        // 盘古指定 Resource_SeaLuxuries 参数 2，标准以下只选一种。
                        .water_luxuries = c.size < 3 ? 1 : 2}),
          body(g, 32, 1), rift(g, 32, 1) {
        queue.reserve(g.n);
    }
};
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_pangaea(const Grid &grid, const Config &cfg) {
    return std::make_unique<Pangaea>(grid, cfg);
}
} // 命名空间 seedlab
