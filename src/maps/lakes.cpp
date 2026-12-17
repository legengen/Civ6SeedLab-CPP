#include "generator.hpp"
namespace seedlab {
namespace {
class Lakes final : public MapGenerator {
    Field coarse, medium, fine;
    Ints cols, rows, queue;
    void plots(Map &, Random &) override;

  public:
    Lakes(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = map_size(c.size).continents * 4,
                        .restrict_lake_sources = false,
                        .major_fertility = 150,
                        .lower_coastal_peaks = false,
                        // Resource_SeaLuxuries 的默认参数为 3，按决斗至巨大查表。
                        .water_luxuries = std::array{1, 2, 2, 2, 3, 3}[c.size]}),
          coarse(g, 32, 3), medium(g, 64, 4), fine(g, 64, 5), cols(g.w), rows(g.h) {
        queue.reserve(g.n);
    }
};
int seam(const Ints &counts, int length, int radius) {
    int sum = 0;
    for (int j = -radius; j <= radius; ++j) sum += counts[(j + length) % length];
    int best = 0, low = sum;
    for (int i = 1; i < length; ++i) {
        sum += counts[(i + radius) % length] - counts[(i + length - radius - 1) % length];
        if (sum < low) {
            best = i;
            low = sum;
        }
    }
    return best;
}
void Lakes::plots(Map &map, Random &rng) {
    const int n = grid.n, w = grid.w, h = grid.h;
    auto &land = map.land;
    auto &heights = bytes[0];
    auto &eligible = bytes[1];
    auto &buffer = bytes[2];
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
        if (layer) {
            std::fill_n(cols.begin(), w, 0);
            std::fill_n(rows.begin(), h, 0);
            for (int y = 0, k = 1; y < h; ++y)
                for (int x = 0; x < w; ++x, ++k) {
                    cols[x] += land[k] > 0;
                    rows[y] += land[k] > 0;
                }
            int sx = seam(cols, w, w / 10), sy = seam(rows, h, h / 15);
            if (sx || sy) {
                std::copy_n(land.begin(), n, buffer.begin());
                for (int y = 0; y < h; ++y) {
                    const int row = ((y + sy) % h) * w;
                    std::copy_n(buffer.begin() + row + sx, w - sx, land.begin() + y * w);
                    std::copy_n(buffer.begin() + row, sx, land.begin() + y * w + w - sx);
                }
                land[n] = land[0];
            }
        }
        for (int i = 0; i < n; ++i)
            if (eligible[i]) land[i + 1] = 1;
    }
    for (int i = 0; i < n; ++i)
        if (land[i] == 2) land[i] = 1;
    map.calls[0] = rng.calls;
    // 千湖在海陆阶段把局部世界年龄固定为 1，外层世界年龄仍用于大陆边界。
    tectonics(map, rng, 1, 5, 10, 5);
    auto &e = map.elevation;
    queue.clear();
    int existing = 0;
    for (int i : grid.columns)
        if (land[i]) {
            if (e[i] == 2)
                ++existing;
            else
                queue.push_back(i);
        }
    int need = std::max(0, (int(queue.size()) + existing) / 11 - existing) + 1;
    // 抽出候选后保持其余元素的顺序。达标后只需推进剩余的随机数状态。
    while (!queue.empty() && need > 0) {
        int k = rng.next(unsigned(queue.size())), i = queue[k];
        queue.erase(queue.begin() + k);
        bool ok = true;
        for (int j : grid.links[i])
            if (!land[j] || e[j] == 2) {
                ok = false;
                break;
            }
        if (ok) {
            e[i] = 2;
            --need;
        }
    }
    rng.skip(unsigned(queue.size()));
    map.calls[3] = rng.calls;
}
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_lakes(const Grid &grid, const Config &cfg) {
    return std::make_unique<Lakes>(grid, cfg);
}
} // 命名空间 seedlab
