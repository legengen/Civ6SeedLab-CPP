#include "diagnostics/profile.hpp"
#include "maps/generator.hpp"
#include <mutex>
namespace seedlab {
Grid::Grid(int width, int height, bool wrap_x)
    : w(width), h(height), n(w * h), off(n + 1), wrap(wrap_x), data(topology()), links(data->links),
      rings(data->rings), columns(data->columns), coords(data->coords) {}
std::shared_ptr<const Grid::Topology> Grid::topology() const {
    // 只共享与种子无关的只读拓扑。六档尺寸各自区分环绕与开放，测试用任意小网格不入缓存。
    struct Entry {
        std::once_flag once;
        std::shared_ptr<const Topology> value;
    };
    static Entry cache[6][2];
    for (const auto &size : map_sizes()) {
        if (w != size.width || h != size.height || size.id >= int(std::size(cache))) continue;
        auto &entry = cache[size.id][wrap];
        std::call_once(entry.once, [&] { entry.value = std::make_shared<const Topology>(*this); });
        return entry.value;
    }
    return std::make_shared<const Topology>(*this);
}
Grid::Topology::Topology(const Grid &g) : links(g.n + 2), rings(g.n), columns(g.n), coords(g.n) {
    const int w = g.w, h = g.h, n = g.n, off = g.off;
    const bool wrap = g.wrap;
    // n 帮助兼容早期的一基数组，n+1 专供越界；内海、倾斜轴线的东西两边也会越界。
    links[off].fill(off);
    for (int i = 0; i < n; ++i) {
        const int y = i / w, x = i % w, left = (x + w - 1) % w, right = (x + 1) % w, lo = y & 1 ? x : left,
                  hi = y & 1 ? right : x;
        links[i] = {y * w + right, y ? (y - 1) * w + hi : off,         y ? (y - 1) * w + lo : off,
                    y * w + left,  y + 1 < h ? (y + 1) * w + lo : off, y + 1 < h ? (y + 1) * w + hi : off};
        if (!wrap) {
            if (!x) links[i][3] = off;
            if (x == w - 1) links[i][0] = off;
            if (!x && !(y & 1)) links[i][2] = links[i][4] = off;
            if (x == w - 1 && (y & 1)) links[i][1] = links[i][5] = off;
        }
        // 每一环连续存放，一至四环的累积长度分别为 6、18、36、60。
        int p = 0;
        for (int d = 1; d <= 4; ++d)
            for (int u = -d; u <= d; ++u)
                for (int v = std::max(-d, -d - u); v <= std::min(d, d - u); ++v)
                    if (norm(u, v) == d) rings[i][p++] = static_cast<std::int16_t>(g.slot(i, u, v));
        columns[i] = i % h * w + i / h;
        coords[i] = {Byte(x), Byte(y)};
    }
}
const Wonder *Map::find(int id) const {
    for (auto &x : wonders)
        if (x.id == id) return &x;
    return nullptr;
}
int Map::distance(int i, int j) const {
    const int a = i / width, b = j / width, u = i % width - (a >> 1) - j % width + (b >> 1), v = a - b;
    if (!wraps_x(script)) return norm(u, v);
    return std::min({norm(u, v), norm(u - width, v), norm(u + width, v)});
}
Engine::Impl::Impl(Config c)
    : Grid(map_size(c.size).width, map_size(c.size).height, wraps_x(c.script)), cfg(c) {
    for (int v : {c.temperature, c.world_age, c.sea, c.resources, c.start})
        if (v < 1 || v > 3) throw std::invalid_argument("气候、资源与开局参数应为 1、2 或 3");
    if (c.rainfall < 1 || c.rainfall > 4) throw std::invalid_argument("降雨量应为 1 到 4");
    generator = MapGenerator::create(*this, cfg);
    map.script = cfg.script;
    map.width = w;
    map.height = h;
    for (auto *a : {&map.land, &map.elevation, &map.biome, &map.feature, &map.lake, &map.wet, &map.fresh,
                    &map.boundary, &map.wonder})
        a->resize(n + 2);
    map.continent.resize(n + 2);
    map.rivers.resize(3 * n);
    for (auto &b : bytes) b.resize(n + 2);
    for (auto &t : ints) t.resize(n + 2);
    queue.reserve(n);
    pending.reserve(n);
    bank_tiles.reserve(n);
    bank_ends.reserve(n);
}
Engine::Engine(Config c) : impl(std::make_unique<Impl>(c)) {
}
Engine::~Engine() = default;
Engine::Engine(Engine &&) noexcept = default;
Engine &Engine::operator=(Engine &&) noexcept = default;
const Map &Engine::generate(std::int32_t seed) {
    return generate(seed, impl->cfg.excluded_wonders);
}
const Map &Engine::generate(std::int32_t seed, std::uint64_t excluded_wonders) {
    for (auto mask = excluded_wonders; mask; mask &= mask - 1)
        if (wonder_name(std::countr_zero(mask)).empty()) throw std::invalid_argument("排除列表含非自然奇观编号");
    impl->begin_generation(seed);
    impl->generator->generate(impl->map, impl->rng);
    return impl->finish_generation(excluded_wonders);
}
void Engine::Impl::begin_generation(std::int32_t seed) {
    map.resource.clear();
    map.lowland.clear();
    map.resource_calls.fill(0);
    map.resource_state = 0;
    generated = false;
    rng = {static_cast<std::uint32_t>(seed), 0};
}
// 地图脚本已经完成气候和海岸。高地和内海要在火山改写海拔前保存原图。
const Map &Engine::Impl::finish_generation(std::uint64_t excluded_wonders) {
    continents();
    if (generator->rules.rivers == MapGenerator::Rivers::coast) bytes[5] = map.elevation;
    volcanoes();
    return finish_after_volcanoes(excluded_wonders);
}
// 实验探针也从这里接续。河流、湖泊及更晚阶段只有一份实现。
const Map &Engine::Impl::finish_after_volcanoes(std::uint64_t excluded_wonders, RiverInput input) {
    auto &e = *this;
    const auto &rules = e.generator->rules;
    if (rules.rivers == MapGenerator::Rivers::coast)
        e.highland_rivers(e.bytes[5]);
    else
        e.hydro(input);
    e.lakes(rules.large_lakes, rules.restrict_lake_sources);
    e.water_bodies(false);
    // 出生分区和淡水读取最后一次区域重算时的海陆。千湖和盘古在放奇观前停止重算。
    if (!rules.recalculate_after_wonders) e.region_land = e.map.land;
    // 内海最终的同名函数传入空值。随机脚本让植被生成器直接抽十一档偏移。
    const auto script = e.cfg.script;
    if (script == MapScript::Shuffle) {
        e.map.effective_rainfall = 4;
        e.rain_delta = e.rng.next(11) - 5;
    } else {
        e.map.effective_rainfall = script == MapScript::InlandSea ? 2
                                   : e.cfg.rainfall == 4          ? 1 + int(e.rng.next(3))
                                                                  : e.cfg.rainfall;
        e.rain_delta = 4 * (e.map.effective_rainfall - 2);
    }
    // 倾斜轴线的自定义植被函数再次读取设置，但配额仍使用入口处的第一次抽取。
    if (script == MapScript::TiltedAxis && e.cfg.rainfall == 4) e.rng.next(3);
    e.cover();
    e.wonders(excluded_wonders);
    if (rules.recalculate_after_wonders) e.region_land = e.map.land;
    e.map.state = e.rng.state;
    e.generated = true;
    return e.map;
}
const Map &Engine::populate() {
    const auto &c = impl->cfg;
    return populate(c.resources, c.start, c.ley);
}
const Map &Engine::populate(int resources, int start, bool ley) {
    if (resources < 1 || resources > 3 || start < 1 || start > 3)
        throw std::invalid_argument("资源与开局参数应为 1、2 或 3");
    auto &e = *impl;
    if (!e.generated) throw std::logic_error("请先调用 generate 生成地图");
    if (!e.map.resource.empty() && e.cfg.resources == resources && e.cfg.start == start && e.cfg.ley == ley)
        return e.map;
    e.cfg.resources = resources;
    e.cfg.start = start;
    e.cfg.ley = ley;
    e.map.resource.clear();
    populate_if_luxuries({});
    return e.map;
}
bool Engine::populate_if_luxuries(const std::function<bool(const Map &)> &accept) {
    SEEDLAB_PROFILE_SCOPE(resources);
    auto &e = *impl;
    if (!e.generated || !e.map.resource.empty())
        throw std::logic_error("请在 generate 之后、完成资源生成之前执行奢侈品预筛");
    // 低地层标记补充地貌已完成。拒绝后重算和切换资源档位都不能再做一次补充。
    if (e.map.lowland.empty()) {
        e.water_bodies(true);
        e.extras();
        // 绿洲等补充地貌就绪，之后切换资源、领袖和人数均不再改动地形。
        summarize_neighbors(e, e.map, e.region_land, e.ints[0], e.neighbors);
        e.lowlands();
        e.before_resources = e.rng;
    }
    auto reset = [&] {
        e.rng = e.before_resources;
        e.map.resource.clear();
        e.map.resource_state = 0;
        std::fill(e.map.resource_calls.begin() + 1, e.map.resource_calls.end(), 0);
    };
    e.rng = e.before_resources;
    try {
        if (e.resources(accept)) {
            e.map.resource_state = e.rng.state;
            return true;
        }
    } catch (...) {
        reset();
        throw;
    }
    reset();
    return false;
}
std::span<const Engine::Rings> Engine::neighborhoods() const {
    return impl->rings;
}
// 一环快捷路径和自定义范围共用相同的可统计陆格与林丘口径。
void Rim::add_land(const Map &m, int i) {
    if (m.biome[i] < 2 || m.biome[i] >= biomes.size() || m.elevation[i] == 2 || m.wonder[i] ||
        m.feature[i] == 1 || m.feature[i] == 3) return;
    const bool hill = m.elevation[i] == 1, tree = m.feature[i] == 6, jungle = m.feature[i] == 5;
    ++land;
    hills += hill;
    woods += tree;
    rainforest += jungle;
    wood_hills += hill && (tree || jungle);
    woods_hills += hill && tree;
    grass_woods_hills += hill && tree && m.biome[i] == 2;
    ++biomes[m.biome[i]];
}
Rim Engine::rim(const Wonder &wonder) const {
    Rim r;
    const auto &m = impl->map;
    int count = 0;
    std::array<int, 24> seen{};
    for (int tile : wonder.tiles())
        for (int i : impl->links.at(tile)) {
            if (i == impl->off) continue;
            if (std::find(seen.begin(), seen.begin() + count, i) != seen.begin() + count) continue;
            seen[count++] = i;
            r.add_land(m, i);
        }
    return r;
}
} // 命名空间 seedlab
