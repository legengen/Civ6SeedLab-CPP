#pragma once
#include "device.hpp"
#include "maps/layer_recipe.hpp"
#include <atomic>
#include <mutex>

namespace mapgpu {
// 编译缓存的键只包含改变邻接拓扑、常量除法或线程组存储的参数。
inline std::size_t variant(const seedlab::Config &c) {
    const auto &s = seedlab::map_size(c.size);
    if (2 * s.id + 1 >= int(sizeof(unsigned) * 8) || s.height > MaxHeight ||
        s.width * s.height > Capacity || s.continents > MaxContinents)
        throw DeviceError("地图尺寸超出设备布局");
    return 2 * s.id + !seedlab::wraps_x(c.script);
}
inline std::string kernel_source(const seedlab::Config &c, const char *body) {
    const auto &s = seedlab::map_size(c.size);
    return "#define GRID_WIDTH " + std::to_string(s.width) + "\n#define GRID_HEIGHT " +
           std::to_string(s.height) + "\n#define GRID_CONTINENTS " + std::to_string(s.continents) +
           "\n#define GRID_WRAP " + std::to_string(seedlab::wraps_x(c.script)) + "\n" + body;
}
// 热启动按尺寸和边界独立跟踪。设备探测、配置检查均不触发编译。
inline std::atomic<unsigned> compiled_variants{};
template <class T, class Build> const T &cached_program(const seedlab::Config &cfg, Build build) {
    struct Cell {
        std::once_flag once;
        std::unique_ptr<T> value;
    };
    static auto cells = std::make_unique<Cell[]>(2 * seedlab::map_sizes().size());
    const auto key = variant(cfg);
    auto &cell = cells[key];
    std::call_once(cell.once, [&] { cell.value = build(); });
    compiled_variants.fetch_or(1u << key);
    return *cell.value;
}
inline Entry entry(seedlab::MapScript script) {
    using S = seedlab::MapScript;
    switch (script) {
    case S::Lakes:
    case S::Archipelago:
    case S::IslandPlates:
        return Layers;
    case S::Highlands:
        return Plateau;
    case S::InlandSea:
        return Basin;
    case S::Pangaea:
    case S::Wetlands:
    case S::SevenSeas:
    case S::Continents:
    case S::ContinentsIslands:
    case S::SmallContinents:
    case S::Fractal:
    case S::Primordial:
    case S::SplinteredFractal:
    case S::Terra:
    case S::TiltedAxis:
    case S::Shuffle:
        return Land;
    }
    // 新脚本必须确认海陆终点、气候和火山规则，不隐式套用其他地图的设备计划。
    throw DeviceError("此地图尚无 GPU 生成计划");
}
inline Relief relief(const seedlab::MapGenerator::Relief &s) {
    const int plates = s.plates();
    if (plates < 3 || plates > MaxPlates || !s.ridge) throw std::logic_error("板块参数无效");
    const auto q = s.percentiles();
    return {plates, s.ridge, s.weight, s.ratio, s.islands, {q[0], q[1], q[2], q[3], q[4]}, q[5]};
}
inline Plan make_plan(const seedlab::Config &c) {
    using S = seedlab::MapScript;
    if (c.temperature < 1 || c.temperature > 3 || c.sea < 1 || c.sea > 3 || c.world_age < 1 ||
        c.world_age > 3)
        throw std::invalid_argument("错误的地图配置");
    const auto &s = seedlab::map_size(c.size);
    const seedlab::Grid grid(s.width, s.height, seedlab::wraps_x(c.script));
    const auto rules = seedlab::MapGenerator::create(grid, c)->rules;
    Plan p{};
    p.entry = entry(c.script);
    p.radial = c.script == S::TiltedAxis;
    p.primordial = c.script == S::Primordial;
    p.temperature = c.script == S::Shuffle ? 0 : p.radial ? 2 : c.temperature;
    p.lowerPeaks = rules.lower_coastal_peaks;
    p.coastRange = c.script == S::Terra ? 10 : 4;
    p.boundaryAge = rules.boundary_age ? rules.boundary_age : std::array{0, 5, 3, 2}[c.world_age];
    p.directionDraw = c.script == S::Pangaea;
    if (p.entry == Layers) {
        const auto recipe = seedlab::layer_recipe(c.script, 4 * (c.sea - 2), p.boundaryAge);
        constexpr Blend modes[] = {BelowSeparated, AboveSeparated, AddLand, RemoveLand};
        for (int k = 0; k < 3; ++k) {
            const auto &band = recipe.bands[k];
            p.layers[k] = {band.height, band.grain, band.cutoff, modes[int(band.blend)]};
        }
        p.relief = relief(recipe.relief);
    } else if (c.script == S::Highlands) {
        using R = seedlab::HighlandsRecipe;
        p.layers[0] = {R::height, R::terrain_grain, R::hill, 0};
        p.layers[1] = {R::height, R::lake_grain, R::lake, 0};
        p.layers[2] = {R::height, R::pass_grain, R::pass, 0};
        p.relief.plates = R::plates;
        p.relief.ridge = R::ridge;
        p.relief.weight = R::weight;
        p.relief.summit = R::peak;
    } else if (c.script == S::InlandSea) {
        const seedlab::InlandBasin basin(s.width, s.height);
        p.localWidth = basin.width;
        p.localHeight = basin.height;
        p.layers[0] = {64, 0, seedlab::InlandRecipe::cutoff, 0}; // 粒度逐种子抽取。
        p.relief = relief(seedlab::InlandRecipe::relief(p.boundaryAge));
    }
    return p;
}
// 两个后端只负责绑定和提交。GPU 工作区在分洲时复用，帧间不会共享随机状态。
template <class Kernels, class Buffer, class Run, class Capture>
void dispatch(const Plan &plan, const Kernels &k, Buffer tables, Buffer terrain, Buffer geography, U first,
              int count, bool continents, Run run, Capture capture) {
    run(k.prepare, (count + Threads - 1) / Threads, 1, 1, tables, first, count, terrain);
    // 内海只用槽 0、3、4；CPU 造陆的脚本从槽 3 开始。高地没有第二次构造运动。
    const bool plateau = plan.entry == Plateau;
    const int terrain_fields = plan.entry == Layers ? 5 : plan.entry == Land ? 2 : 3;
    run(k.fields, terrain_fields, count, 1, tables, 0);
    capture(5);
    static_assert(Sites % (4 * Threads * RidgeSpan) == 0);
    run(k.ridges, (plateau ? Sites / 4 : Sites) / (Threads * RidgeSpan), count, plateau ? 1 : 2, tables);
    capture(5);
    run(k.sample, terrain_fields, count, 1, 0, tables);
    run(k.terrain, count, 1, 1, tables, terrain);
    run(k.lonely, count, 1, 1, tables, terrain);
    const int fields = plan.radial ? 2 : 3;
    run(k.fields, fields, count, 1, tables, 1);
    capture(fields);
    run(k.sample, fields, count, 1, 1, tables);
    run(k.climate, count, 1, 1, tables, terrain);
    if (!continents) return;
    run(k.areas, count, 1, 1, terrain, geography);
    run(k.split, count, 1, 1, terrain, geography);
    run(k.finish, count, 1, 1, terrain, geography);
    run(k.border, count, 1, 1, terrain, geography, tables, plan.boundaryAge);
}
} // 命名空间 mapgpu
