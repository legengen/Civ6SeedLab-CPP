#include "atlas.hpp"
#include "expansion.hpp"
#include <algorithm>
#include <sstream>

namespace seedlab::cli {
namespace {
// 风云变幻数据库 Continents 的零基编号，不能直接用大陆在本张图的生成顺序索引。
constexpr std::string_view continents[] = {
    "非洲",     "阿马西亚",   "美洲",     "南极洲",         "北极大陆", "亚洲",         "亚美大陆",
    "大西洋州", "亚特兰蒂斯", "澳大利亚", "阿瓦隆尼亚",     "阿扎尼亚", "波罗大陆",     "辛梅利亚大陆",
    "哥伦比亚", "刚果克拉通", "欧美大陆", "欧洲",           "冈瓦那",   "喀拉哈里",     "哈萨克大陆",
    "凯诺兰",   "古默里坎达", "劳亚古陆", "劳伦古陆",       "利莫里亚", "穆大陆",       "妮娜大陆",
    "北美洲",   "新盘古大陆", "努纳",     "大洋洲",         "盘古大陆", "终极盘古大陆", "潘诺西亚",
    "罗迪尼亚", "西伯利亚",   "南美洲",   "未知的南方大陆", "乌尔",     "瓦巴拉",       "文德期",
    "西兰蒂亚"};
std::string_view name(int id) {
    return id >= 0 && id < int(std::size(continents)) ? continents[id] : "未知大陆";
}
bool available(const Map &m, int i, int id, bool natural) {
    return m.land[i] && !m.wonder[i] && m.elevation[i] != 2 && m.feature[i] != 1 && m.feature[i] != 3 &&
           (!natural || id == m.resource[i]);
}
} // 匿名命名空间
LuxurySurvey survey(const Map &m, std::span<const std::int8_t> layer, bool natural) {
    LuxurySurvey result;
    std::array<int, 55> location{};
    result.regions.resize(m.continent_ids.size());
    for (int i = 0; i < m.count(); ++i) {
        int r = layer[i];
        if (r < 0 || resource_group(r) != 'L') continue;
        ++result.world[r];
        if (!m.land[i]) ++result.water[r];
        if (!available(m, i, r, natural)) continue;
        location[r] = i;
        const bool can_settle = m.can_settle(i);
        auto add = [&](LandStock &stock) {
            ++stock.copies[r];
            stock.settle[r] |= can_settle;
        };
        add(result.land);
        if (m.continent[i] >= 0) add(result.regions.at(m.continent[i]));
    }
    auto finish = [&](LandStock &stock) {
        for (int r = 0; r < int(stock.copies.size()); ++r) {
            if (!stock.copies[r]) continue;
            stock.singletons += result.world[r] == 1;
            const int need = monopoly_threshold(result.world[r]);
            stock.potential += stock.copies[r] >= need && need - int(stock.settle[r]) <= 2;
        }
    };
    finish(result.land);
    for (int r = 0; r < int(location.size()); ++r)
        if (result.world[r] == 1 && result.land.copies[r]) result.unique_plots.push_back(location[r]);
    for (auto &s : result.regions) finish(s);
    return result;
}
int LuxurySurvey::qualifying(int minimum) const {
    return int(std::count_if(regions.begin(), regions.end(),
                             [&](const auto &s) { return s.singletons >= minimum; }));
}
std::string LuxurySurvey::description(const Map &m) const {
    std::ostringstream out;
    for (std::size_t i = 0; i < regions.size(); ++i) {
        if (!regions[i].singletons) continue;
        if (out.tellp() > 0) out << " · ";
        out << name(m.continent_ids[i]) << ' ' << regions[i].singletons << "孤";
    }
    return out.str();
}
void write_atlas(std::ostream &out, const Engine &engine, const Map &m, const StartResult &starts,
                 bool natural, int radius) {
    const auto &layer = starts.estimated_resource.empty() ? m.resource : starts.estimated_resource;
    const auto stocks = survey(m, layer, natural);
    const auto rings = engine.neighborhoods();
    std::vector<int> sizes(stocks.regions.size());
    std::vector<std::vector<int>> sites(m.count());
    std::array<std::vector<int>, 55> plots;
    out << "{\"rain\":" << m.effective_rainfall << ",\"singletons\":" << stocks.land.singletons
        << ",\"potential\":" << stocks.land.potential << ",\"zones\":[";
    for (int i = 0; i < m.count(); ++i) {
        const int zone = m.land[i] ? m.continent[i] : -1;
        if (zone >= 0) ++sizes.at(zone);
        if (i) out << ',';
        out << zone;
        const int r = layer[i];
        if (r < 0 || resource_group(r) != 'L' || !available(m, i, r, natural)) continue;
        plots[r].push_back(i);
        // 从产地反查中心。三环共 36 个邻格，地块序号也用于多城合并时去重。
        sites[i].push_back(i);
        for (int j : std::span(rings[i]).first<36>())
            if (j >= 0 && j < m.count()) sites[j].push_back(i);
    }
    out << "],\"regions\":[";
    for (std::size_t i = 0; i < stocks.regions.size(); ++i) {
        if (i) out << ',';
        const auto &s = stocks.regions[i];
        out << "{\"name\":\"" << name(m.continent_ids[i]) << "\",\"land\":" << sizes[i]
            << ",\"singletons\":" << s.singletons << ",\"potential\":" << s.potential << '}';
    }
    out << "],\"types\":[";
    bool first = true;
    for (int r = 0; r < int(plots.size()); ++r) {
        if (!stocks.world[r]) continue;
        if (!first) out << ',';
        first = false;
        out << "{\"id\":" << r << ",\"world\":" << stocks.world[r] << ",\"water\":" << stocks.water[r]
            << ",\"need\":" << monopoly_threshold(stocks.world[r]) << ",\"plots\":[";
        for (std::size_t j = 0; j < plots[r].size(); ++j) {
            if (j) out << ',';
            out << plots[r][j];
        }
        out << "]}";
    }
    out << "],\"sites\":[";
    first = true;
    for (int i = 0; i < m.count(); ++i) {
        if (sites[i].empty() || !m.can_settle(i)) continue;
        if (!first) out << ',';
        first = false;
        out << '[' << i;
        for (int p : sites[i]) out << ',' << p;
        out << ']';
    }
    out << "],\"expansion\":";
    write_expansion(out, m, rings, stocks.unique_plots, radius);
    out << '}';
}
} // 命名空间 seedlab::cli
