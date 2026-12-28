#include "../diagnostics/profile.hpp"
#include "layer_recipe.hpp"
#include "../row_bits.hpp"
namespace seedlab {
namespace {
class Highlands final : public MapGenerator {
    using R = HighlandsRecipe;
    Field relief, lakes, passes;
    Relief plots(Map &map, Random &rng) override {
        // 脚本按字符串键收集板块数，又用数值尺寸查询，所有尺寸都回退到 4。
        relief.fill(rng, Field::Edge::open);
        lakes.fill(rng, Field::Edge::open);
        passes.fill(rng, Field::Edge::open);
        map.calls[0] = rng.calls;
        const int lake = lakes.quant(R::lake), hill = relief.quant(R::hill), peak = relief.quant(R::peak);
        // 山口的门槛先确定，实际高度却要在叠加山脊后取样。
        const int pass = passes.quant(R::pass);
        passes.ridge(rng, R::plates, R::ridge, R::weight, false);
        relief.sample(bytes[0]);
        lakes.sample(bytes[1]);
        passes.sample(bytes[2]);
        std::fill(map.land.begin(), map.land.end(), 0);
        std::fill(map.elevation.begin(), map.elevation.end(), 0);
        map.land[0] = 1; // 海拔按一基写入，零号格在后续零基地形阶段视为平地。
        for (int i = 0; i < grid.n; ++i) {
            if (bytes[1][i] >= lake) continue;
            map.land[i + 1] = 1;
            const int v = bytes[0][i];
            map.elevation[i + 1] = v >= peak && bytes[2][i] < pass ? 2 : v >= hill;
        }
        map.calls[1] = map.calls[2] = map.calls[3] = rng.calls;
        return {};
    }

  public:
    Highlands(const Grid &g, const Config &c)
        : MapGenerator(g, c,
                       {.large_lakes = (map_size(c.size).continents + 1) / 2,
                        .restrict_lake_sources = true,
                        .major_fertility = 150,
                        .lower_coastal_peaks = false,
                        .water_preset = 1,
                        .boundary_age = 5,
                        .rivers = Rivers::coast,
                        .water_bonus = 1.0,
                        .recalculate_after_wonders = true,
                        .major_margin = 5}),
          relief(g, R::height, R::terrain_grain), lakes(g, R::height, R::lake_grain),
          passes(g, R::height, R::pass_grain) {}
};
} // 匿名命名空间
std::unique_ptr<MapGenerator> create_highlands(const Grid &grid, const Config &cfg) {
    return std::make_unique<Highlands>(grid, cfg);
}

// 高地从入海口向上游构造河流。方向编号从正北开始顺时针，与六邻格的东起编号不同。
void Engine::Impl::highland_rivers(const Layer &original_elevation) {
    SEEDLAB_PROFILE_SCOPE(rivers);
    const auto &land = map.land;
    auto &flow = map.rivers;
    auto &wet = map.wet;
    auto &owner = ints[0], &visited = ints[1];
    auto &forbidden = bytes[0];
    std::fill(flow.begin(), flow.end(), -1);
    std::fill(wet.begin(), wet.end(), 0);
    std::fill(forbidden.begin(), forbidden.end(), 0);
    std::fill(owner.begin(), owner.end(), 0);
    std::fill(visited.begin(), visited.end(), -1);
    bank_tiles.clear();
    bank_ends.clear();
    const int length = 8 + cfg.size * 3;
    int id = 0;
    auto write = [&](int i, int dir) {
        int j = links[i][dir % 3];
        flow[i * 3 + dir % 3] = static_cast<std::int8_t>(dir);
        if (land[i] && (j == off || land[j])) {
            wet[i] = 1;
            if (j != off) wet[j] = 1;
        }
        for (int t : {i, j})
            if (t != off && visited[t] != id) {
                visited[t] = id;
                bank_tiles.push_back(t);
            }
    };
    auto other = [&](int i) {
        // 第一条河的编号为零，与原脚本的空值相同，不作为邻河排斥。
        for (int j : links[i])
            if (owner[j] > 0 && owner[j] != id) return true;
        return false;
    };
    auto height = [&](int i) { return land[i] ? 2 + map.elevation[i] : 1; };
    auto score = [&](int i) {
        if (land[i] && adjacent(land, i, 0)) return 1000;
        int v = 20 * height(i);
        for (int k : {5, 0, 1, 2, 3, 4}) {
            const int j = links[i][k];
            v = j == off ? 1000 : v + height(j);
        }
        return v + rng.next(10);
    };
    auto upstream = [&](int i, int dir, int mouth) {
        for (int step = 1; i != off; ++step) {
            if (dir == 0) i = links[i][2];
            if (dir == 5) i = links[i][0];
            if (i == off) return;
            int j = links[i][dir % 3];
            if (!land[i]) {
                write(i, dir);
                return;
            }
            if (!land[j] || flow[i * 3 + dir % 3] >= 0) return;
            write(i, dir);
            if (dir == 2) i = links[i][3];
            if (dir == 3) i = links[i][5];
            if (i == off || other(i) || (step > length && adjacent(original_elevation, i, 2)) ||
                step * 2 > length * 3)
                return;
            owner[i] = id;
            int best = -1, low = 1000000;
            // 按流向编号评估两个转弯，禁止转到入海方向的反向。相同分值保留先到者。
            for (int k = 0; k < 6; ++k) {
                if ((k + 3) % 6 == mouth || ((k + 1) % 6 != dir && (k + 5) % 6 != dir)) continue;
                int t = links[i][std::array{4, 5, 0, 2, 3, 4}[k]];
                if (t == off) continue;
                int v = score(t) * (k == mouth ? 1 : 4);
                if (v < low) {
                    low = v;
                    best = k;
                }
            }
            if (best < 0) {
                if (mouth == 1) {
                    write(i, 1);
                    write(i, 0);
                }
                return;
            }
            dir = best;
        }
    };
    auto mouth_candidate = [&](int i) {
        if (forbidden[i] || adjacent(wet, i, 1) || other(i)) return;
        const auto &nb = links[i];
        int side = 0;
        while (side < 6 && (land[nb[side]] || !land[nb[(side + 1) % 6]] || !land[nb[(side + 2) % 6]] ||
                            !land[nb[(side + 3) % 6]]))
            ++side;
        if (side == 6) return;
        int mouth = (side + 1) % 6;
        if ((i % w < w / 2) != (mouth >= 2 && mouth <= 4)) return;
        if (i / w < h / 2 ? (mouth == 1 || mouth == 2) : (mouth == 4 || mouth == 5)) return;
        for (int j : rings[i]) forbidden[j] = 1;
        const int turn = rng.next(2);
        const int start = mouth == 2 ? nb[3] : mouth == 3 || mouth == 4 ? nb[4] : mouth == 5 ? nb[5] : i;
        write(mouth == 3 ? nb[3] : mouth >= 4 ? start : i, mouth);
        const int first = turn ? std::array{1, 2, 1, 2, 5, 0}[mouth] : std::array{5, 0, 3, 4, 3, 4}[mouth];
        upstream(start, first, mouth);
        bank_ends.push_back(int(bank_tiles.size()));
        ++id;
    };
    // 入海口必须邻水且不邻原始山峰。先按行裁剪，动态河道条件仍按原格号判定。
    const RowGrid grid(*this);
    RowGrid::Plane sea{}, peaks{};
    for (int y = 0; y < h; ++y) {
        sea[y + 1] = row_equal(&land[y * w], w, 0);
        peaks[y + 1] = row_equal(&original_elevation[y * w], w, 2);
    }
    auto active = grid.full;
    if (!wrap) active &= ~(RowBits{1} | (RowBits{1} << (w - 1)));
    for (int y = 1; y < h - 1; ++y) {
        const auto shore = grid.neighbors(sea[y], sea[y + 1], sea[y + 2], y);
        const auto near_peak = grid.neighbors(peaks[y], peaks[y + 1], peaks[y + 2], y);
        each_bit(active & shore & ~(sea[y + 1] | near_peak), y * w, mouth_candidate);
    }
    map.calls[8] = rng.calls;
}
} // 命名空间 seedlab
