#include "layer_recipe.hpp"
namespace seedlab {
InlandBasin::InlandBasin(int w, int h)
    : left(int(w * .18) - 1), bottom(int(h * .28) - 1), width(int(std::ceil(w * .82)) - 1 - left),
      height(int(std::ceil(h * .72)) - 1 - bottom), cx(w / 2 - 1), cy(h / 2 - 1), rx(cx * .5),
      ry(cy * .35) {
}
bool InlandBasin::interior(int x, int y) const {
    int dx = x - cx, dy = y - cy;
    return dx * dx / (rx * rx) + dy * dy / (ry * ry) <= 1;
}
namespace {
class InlandSea final : public MapGenerator, private InlandBasin {
    Field ocean;
    Relief plots(Map &m, Random &r) override {
        auto &land = m.land;
        std::fill(land.begin(), land.end(), 1);
        land[grid.off] = 0;
        // 原版局部场按局部宽高插值，叠加椭圆时仍以全图的一基下标写入。
        ocean.fill(r, Field::Edge::polar, 1 + r.next(2));
        ocean.sample(bytes[0]);
        const int cutoff = ocean.quant(InlandRecipe::cutoff);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                if (bytes[0][y * width + x] >= cutoff) land[(y + bottom) * grid.w + x + left + 1] = 0;
        for (int i = 0; i < grid.n; ++i)
            if (interior(i % grid.w, i / grid.w)) land[i + 1] = 0;
        m.calls[0] = r.calls;
        const int age = std::array{0, 5, 3, 2}[cfg.world_age];
        return InlandRecipe::relief(age);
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
          InlandBasin(g.w, g.h), ocean(width, height, 64, 1) {}
};
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_inland_sea(const Grid &g, const Config &c) {
    return std::make_unique<InlandSea>(g, c);
}
} // 命名空间 seedlab
