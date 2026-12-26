#include "generator.hpp"
namespace seedlab {
namespace {
class InlandSea final : public MapGenerator {
    int left, bottom, width, height;
    Field ocean;
    void plots(Map &m, Random &r) override {
        auto &land = m.land;
        std::fill(land.begin(), land.end(), 1);
        land[grid.off] = 0;
        // 原版局部场按局部宽高插值，叠加椭圆时仍以全图的一基下标写入。
        ocean.fill(r, Field::Edge::polar, 1 + r.next(2));
        ocean.sample(bytes[0]);
        const int cutoff = ocean.quant(60);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (bytes[0][y * width + x] >= cutoff) land[(y + bottom) * grid.w + x + left + 1] = 0;
        const int cx = grid.w / 2 - 1, cy = grid.h / 2 - 1;
        const double rx = cx * .5, ry = cy * .35;
        for (int i = 0; i < grid.n; ++i) {
            int dx = i % grid.w - cx, dy = i / grid.w - cy;
            if (dx * dx / (rx * rx) + dy * dy / (ry * ry) <= 1) land[i + 1] = 0;
        }
        m.calls[0] = r.calls;
        const int age = std::array{0, 5, 3, 2}[cfg.world_age];
        tectonics(m, r, age, 7 - age, 10, 1);
        lonely_mountains(m, r, 13 + age);
    }

  public:
    InlandSea(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = (map_size(c.size).continents + 1) / 2,
                        .restrict_lake_sources = true,
                        .major_fertility = 200,
                        .lower_coastal_peaks = false,
                        .water_preset = 1,
                        .rivers = Rivers::coast,
                        .water_bonus = 1.0}),
          left(int(g.w * .18) - 1), bottom(int(g.h * .28) - 1), width(int(std::ceil(g.w * .82)) - 1 - left),
          height(int(std::ceil(g.h * .72)) - 1 - bottom), ocean(width, height, 64, 1) {}
};
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_inland_sea(const Grid &g, const Config &c) {
    return std::make_unique<InlandSea>(g, c);
}
} // 命名空间 seedlab
