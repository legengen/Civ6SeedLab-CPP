#include "generator.hpp"
namespace seedlab {
namespace {
class Wetlands final : public MapGenerator {
    Field body, rift, islands;
    Ints west, east;
    void center_rift(Layer &, Random &);
    void plots(Map &, Random &) override;

  public:
    Wetlands(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = map_size(c.size).continents,
                        .restrict_lake_sources = true,
                        .major_fertility = 150,
                        .lower_coastal_peaks = false,
                        .boundary_age = 5,
                        .rivers = Rivers::dense,
                        .marsh = 12,
                        .jungle = 24,
                        .forest = 27,
                        .oasis = 2,
                        .recalculate_after_wonders = true}),
          body(g, 32, 1), rift(g, 32, 1), islands(g, 64, 4), west(g.h + 1), east(g.h + 1) {}
};

void Wetlands::center_rift(Layer &land, Random &rng) {
    const int w = grid.w, h = grid.h;
    const int sign = rng.next(2) == 0 ? 1 : -1;
    int x = w / 2 - sign * (h / 8), y = 0;
    const int limit = w - x;
    enum Segment { forward, backward, horizontal };
    Segment dir = forward;
    const std::array lengths{h / 8, h / 11, std::max(1, h / 14)};
    west[1] = x - 1;
    east[1] = x + 1;
    land[x + 1] = 0;
    while (y < h - 1) {
        // 先抽长度，再按起点决定下一段。长度为零也必须完成方向抽签。
        int count = rng.next(lengths[dir] + 1);
        Segment next = backward;
        if (sign * (x - limit) < 0) {
            if (dir == horizontal)
                next = rng.next(3) == 1 ? backward : forward;
            else if (dir == backward)
                next = rng.next(4) == 2 ? horizontal : forward;
            else if (rng.next(2) == 1 && y > h * .28)
                next = horizontal;
        }
        while (count-- && y < h - 1) {
            if (dir == horizontal) {
                x += sign;
                if (sign > 0)
                    east[y] = x + 1;
                else
                    west[y] = x - 1;
            } else {
                const bool ne = (dir == forward) == (sign > 0);
                x = grid.links[y * w + x][ne ? 5 : 4] % w;
                ++y;
                // 中间行的记录下标是 y，不是 y+1。漂移时才按 y+1 取两岸。
                west[y] = x - 1;
                east[y] = x + 1;
            }
            land[y * w + x + 1] = 0;
        }
        dir = next;
    }
    west[h] = x - 1;
    east[h] = x + 1;
    // 向两侧各漂移三列，西岸向倾斜方向对应的极点移两行，东岸反向。
    const int dy = sign * 2;
    for (int k = 0; k < h - 2; ++k) {
        int row = sign > 0 ? h - 3 - k : k + 2;
        for (int col = 3; col <= west[row + 1]; ++col)
            land[(row + dy) * w + col - 3 + 1] = land[row * w + col + 1];
    }
    for (int k = 0; k < h - 2; ++k) {
        int row = sign > 0 ? k + 2 : h - 3 - k;
        for (int col = east[row + 1]; col < w - 3; ++col)
            land[(row - dy) * w + col + 3 + 1] = land[row * w + col + 1];
    }
    for (int row = 0; row < h; ++row) {
        const int left = row - dy, right = row + dy;
        const bool no_left = left < 0 || left >= h, no_right = right < 0 || right >= h;
        const int from = no_left ? 0 : no_right ? east[row + 1] : west[left + 1] - 2;
        const int to = no_right ? w - 1 : no_left ? west[row + 1] : east[right + 1] + 2;
        for (int col = from; col <= to; ++col) land[row * w + col + 1] = 0;
    }
}

void Wetlands::plots(Map &map, Random &rng) {
    const int n = grid.n, h = grid.h, buffer = h / 13;
    auto &info = map.landmass;
    auto &land = map.land;
    auto &height = bytes[0];
    std::fill(land.begin(), land.end(), 0);
    land[n] = 1; // 首次平移前未定义的末项在“不等于海洋”的计数中算陆地。
    do {
        if (++info.attempts > 512) throw std::runtime_error("湿地连续 512 次未生成合格的大陆");
        const int grain = rng.next(7) < 4 ? 2 : 1;
        const int rift_grain = rng.next(3);
        body.continental(rng, rift, grain, rift_grain);
        body.sample(height);
        const int cutoff = body.quant(std::array{0, 57, 62, 66}[cfg.sea]);
        info.land = 0;
        for (int i : grid.columns) {
            const int y = i / grid.w, distance = std::min(y, h - 1 - y) - buffer;
            land[i] = distance > 0 && height[i] >= cutoff &&
                      (distance > buffer / 2 || rng.next(distance + 1) == 0);
            info.land += land[i];
        }
        // 临时地形只写到这一步。后面的平移、切缝只改脚本表，不影响本次连通检验。
        info.largest = largest_landmass(land);
        shift(land);
        center_rift(land, rng);
    } while (100 * info.largest > 64 * info.land);
    islands.fill(rng);
    islands.sample(height);
    const int cutoff = islands.quant(87 + (cfg.sea - 2) * 4);
    auto &eligible = bytes[1];
    for (int i = 0; i < n; ++i) eligible[i] = height[i] > cutoff && !land[i] && !grid.adjacent(land, i, 1);
    shift(land);
    for (int i = 0; i < n; ++i)
        if (eligible[i]) land[i + 1] = 1;
    map.calls[0] = rng.calls;
    const int age = std::array{0, 5, 3, 2}[cfg.world_age];
    tectonics(map, rng, age + 1, 5, 10, 5);
    lonely_mountains(map, rng, 8 + age * 3);
}
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_wetlands(const Grid &grid, const Config &cfg) {
    return std::make_unique<Wetlands>(grid, cfg);
}
} // 命名空间 seedlab
