#include "../diagnostics/profile.hpp"
#include "generator.hpp"
#include "../row_bits.hpp"
namespace seedlab {
namespace {
// XP2 的 Maps 和 StandardMapSizes 按尺寸编号对应，0 是有效的决斗尺寸。
constexpr MapSize sizes[] = {
    {0, "决斗", 44, 26, 1, 3, 3, 6, 1, 2},   {1, "极小", 60, 38, 3, 5, 6, 10, 2, 3},
    {2, "小", 74, 46, 5, 9, 9, 14, 3, 4},    {3, "标准", 84, 54, 7, 13, 12, 18, 4, 5},
    {4, "大", 96, 60, 9, 15, 15, 22, 5, 6},  {5, "巨大", 106, 66, 11, 19, 18, 24, 6, 7},
};
struct Registration {
    MapInfo info;
    std::unique_ptr<MapGenerator> (*create)(const Grid &, const Config &);
};
// 名录和构造函数共用一份注册表。公开接口只暴露脚本信息。
constexpr Registration registry[] = {
    {{MapScript::Lakes, "lakes", "千湖"}, create_lakes},
    {{MapScript::Pangaea, "pangaea", "盘古大陆"}, create_pangaea},
    {{MapScript::Highlands, "highlands", "高地"}, create_highlands},
    {{MapScript::Wetlands, "wetlands", "湿地"}, create_atlas},
    {{MapScript::SevenSeas, "sevenseas", "七大汪洋"}, create_atlas},
    {{MapScript::Continents, "continents", "大陆"}, create_atlas},
    {{MapScript::ContinentsIslands, "continentsislands", "大陆和岛屿"}, create_atlas},
    {{MapScript::SmallContinents, "smallcontinents", "小型大陆"}, create_atlas},
    {{MapScript::Fractal, "fractal", "分形体"}, create_atlas},
    {{MapScript::Primordial, "primordial", "原始"}, create_atlas},
    {{MapScript::InlandSea, "inlandsea", "内海"}, create_inland_sea},
    {{MapScript::IslandPlates, "islandplates", "岛屿板块"}, create_atlas},
    {{MapScript::SplinteredFractal, "splinteredfractal", "分裂碎片"}, create_atlas},
    {{MapScript::Terra, "terra", "特拉"}, create_atlas},
    {{MapScript::TiltedAxis, "tiltedaxis", "倾斜轴线"}, create_atlas},
    {{MapScript::Shuffle, "shuffle", "随机"}, create_atlas},
    {{MapScript::Archipelago, "archipelago", "群岛"}, create_atlas},
};
constexpr auto scripts = [] {
    std::array<MapInfo, std::size(registry)> entries{};
    for (std::size_t i = 0; i < entries.size(); ++i) entries[i] = registry[i].info;
    return entries;
}();
const Registration &registration(MapScript type) {
    for (const auto &entry : registry)
        if (entry.info.script == type) return entry;
    throw std::invalid_argument("无效的地图类型");
}
bool same_key(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](char x, char y) { return (x >= 'A' && x <= 'Z' ? x - 'A' + 'a' : x) == y; });
}
int seam(const int *counts, int length, int radius) {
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
} // 匿名命名空间
std::span<const MapSize> map_sizes() {
    return sizes;
}
const MapSize &map_size(int id) {
    if (id < 0 || id >= int(std::size(sizes))) throw std::invalid_argument("地图尺寸应为 0 到 5");
    return sizes[id];
}
std::span<const MapInfo> map_scripts() {
    return scripts;
}
const MapInfo &map_info(MapScript type) {
    return registration(type).info;
}
bool wraps_x(MapScript type) {
    return type != MapScript::InlandSea && type != MapScript::TiltedAxis;
}
MapScript parse_map_script(std::string_view text) {
    for (const auto &s : scripts)
        if (same_key(text, s.key) || text == s.name) return s.script;
    if (text == "盘古" || same_key(text, "pangea")) return MapScript::Pangaea;
    throw std::invalid_argument("未知地图类型，请使用 seedlab list 查看支持的地图");
}
std::unique_ptr<MapGenerator> MapGenerator::create(const Grid &g, const Config &c) {
    return registration(c.script).create(g, c);
}
MapGenerator::MapGenerator(const Grid &g, const Config &c, Rules settings)
    : rules(settings), grid(g), cfg(c), hills(g, 64, 3), peaks(g, 64, 3) {
    for (auto &layer : bytes) layer.resize(g.n + 2);
    pending.reserve(g.n);
}
MapGenerator::Relief MapGenerator::prepare_land(Map &map, Random &rng) {
    SEEDLAB_PROFILE_SCOPE(plots);
    map.landmass = {};
    return plots(map, rng);
}
void MapGenerator::generate(Map &map, Random &rng) {
    const auto spec = prepare_land(map, rng);
    if (spec.ridge) {
        tectonics(map, rng, spec);
        if (spec.ratio) lonely_mountains(map, rng, spec.ratio);
        // 盘古的区域对象不等于数字 ID，平移仅抽一次方向，不移动地块。
        else {
            if (cfg.script == MapScript::Pangaea) rng.next(2);
            map.calls[3] = rng.calls;
        }
    }
    climate(map, rng);
}
namespace {
// 切缝只读取开边界分形的 3/4 列。若它已在初始格网上，细化时每轮都是偶列，
// 所有新值只依赖本列原值。随机数位置仍以完整的列优先遍历为准。
void sample_rift(Random &rng, Field &rift, int grain) {
    const int w = rift.width, h = rift.height, x = w * 3 / 4;
    const int initial = grain > 0 ? h >> grain : rift.spacing;
    if (initial <= 0 || x % initial) {
        rift.fill(rng, Field::Edge::open, std::max(0, grain), false);
        return;
    }
    Byte *col = rift.z.data() + x * rift.stride;
    Random r = rng;
    r.skip((x / initial) * (h / initial + 1));
    for (int y = 0; y <= h; y += initial) col[y] = Byte(r.next(256));
    for (int step = initial / 2, span = 128; step; step /= 2, span /= 2) {
        const int old_rows = h / (2 * step), old_cols = w / (2 * step);
        r = rng;
        r.skip((old_rows + 1) * (old_cols + 1) + x / (2 * step) * (3 * old_rows + 1));
        for (int y = step; y < h; y += 2 * step) {
            const int mid = (col[y - step] + col[y + step]) / 2;
            col[y] = Byte(std::clamp(mid + r.next(span) - span / 2, 0, 255));
        }
    }
    rng.skip((w + 1) * (h + 1));
}
} // 匿名命名空间
// 洲体和切缝使用两种不同边界。可选切缝先生成，叠完再建四块无噪声山脊。
void Field::continental(Random &rng, Field &rift, int grain, int rift_grain) {
    if (rift_grain) sample_rift(rng, rift, rift_grain);
    fill(rng, Edge::polar, grain, false);
    if (rift_grain) {
        // 取另一张分形四分之三列的起伏，在东西接缝两侧各衰减 16 列。
        for (int y = 0; y <= height; ++y) {
            const int dx = (rift.z[(3 * width / 4) * stride + y] - 128) * width / 1024;
            // 从左到右连续访问，跨接缝时回到首列。
            int i = ((width + dx - 15) % width) * stride + y;
            for (int d = -15; d <= 15; ++d) {
                z[i] = z[i] * std::abs(d) / 16;
                i += stride;
                if (i >= width * stride) i -= width * stride;
            }
        }
        std::copy_n(z.begin(), stride, z.begin() + width * stride);
    }
    ridge(rng, 4, 1, 2, false);
}
// 只统计最大陆块的格数，后续不需要保留成员。
int MapGenerator::largest_landmass(const Layer &land) {
    return largest_component(RowGrid(grid), land);
}
// 平移量按一基海陆统计，实际取源和写目标用零基，末尾额外写入首格副本。
void MapGenerator::shift(Layer &land) {
    const int n = grid.n, w = grid.w, h = grid.h;
    auto &buffer = bytes[2];
    // 行列计数互不别名，行内归约后再写入，便于编译器向量化。
    std::array<int, 128> cols{};
    std::array<int, RowGrid::height> rows;
    for (int y = 0, k = 1; y < h; ++y) {
        int sum = 0;
        for (int x = 0; x < w; ++x, ++k) {
            const int filled = land[k] > 0;
            cols[x] += filled;
            sum += filled;
        }
        rows[y] = sum;
    }
    int sx = seam(cols.data(), w, w / 10), sy = seam(rows.data(), h, h / 15);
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
void MapGenerator::lonely_mountains(Map &map, Random &rng, int ratio) {
    SEEDLAB_PROFILE_SCOPE(lonely_mountains);
    const auto &land = map.land;
    auto &e = map.elevation;
    auto &queue = pending;
    queue.clear();
    int existing = 0;
    for (int i : grid.columns)
        if (land[i]) {
            if (e[i] == 2)
                ++existing;
            else
                queue.push_back(i);
        }
    int need = std::max(0, (int(queue.size()) + existing) / ratio - existing) + 1;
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
} // 命名空间 seedlab
