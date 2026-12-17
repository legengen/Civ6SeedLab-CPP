#include "generator.hpp"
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
void MapGenerator::generate(Map &map, Random &rng) {
    map.landmass = {};
    plots(map, rng);
    climate(map, rng);
}
} // 命名空间 seedlab
