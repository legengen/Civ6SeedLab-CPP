#include "options.hpp"
#include "preview_tiles.hpp"
#include "rules.hpp"
#include <iomanip>
#include <iostream>
#include <set>

using namespace seedlab;

namespace {
void array(const auto &values) {
    bool first = true;
    std::cout << '[';
    for (auto value : values) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << value;
    }
    std::cout << ']';
}
// 只在打开候选时重建整图的路线、席位与同一份分城计划，不把逐格数组写进扫描库。
void overlay(const Map &m, const Engine &engine, StartResult &start) {
    using namespace cli::rules;
    int water;
    std::string rest;
    if (!(std::cin >> water) || (water != 0 && water != 1)) throw std::invalid_argument("水域选项错误");
    std::getline(std::cin, rest);
    const auto spec = OpeningSpec::read(std::cin);
    cli::Options o;
    o.water = water;
    o.start = spec.start;
    const std::array<std::string, 1> column{"0"};
    const Program program(o, false, "true", column, &spec);
    Session session(program, engine, m);
    start = engine.predict_prepared(o.start);
    if (!session.select_opening(start)) throw std::invalid_argument("未能预测有效出生点");
    auto &space = session.layout();
    std::cout << R"("startRef":)";
    array(spec.reference(start));
    std::cout << R"(,"opening":{"gameSeed":)" << o.start.game_seed << R"(,"seats":)";
    array(start.seats);
    std::cout << R"(,"leaders":[)";
    bool first = true;
    for (auto &leader : start.leaders) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << std::quoted(leader.name);
    }
    std::cout << R"(],"minors":)";
    array(start.minor_starts);
    std::cout << R"(,"cities":)";
    array(space.cities);
    std::cout << R"(,"candidates":)";
    array(space.candidates);
    std::cout << R"(,"continents":)";
    array(std::span(m.continent).first(m.count()));
    std::cout << R"(,"routes":{)";
    // 地块详情可对照同一位置在各通行假设下的变化；-1 仅用于预览传输。
    for (int route = 0; route < 16; ++route) {
        if ((route & Spatial::close_capital) && !(route & Spatial::opponents)) continue;
        if (route) std::cout << ',';
        std::cout << '\"' << route << "\":";
        array(space.distances(route));
    }
    std::cout << "}},";
}
} // 匿名命名空间

// 仅接受一条 discovery_store.Job，可追加开局方案，不读取或写入任务库。
int main(int argc, char **argv) try {
    std::ios::sync_with_stdio(false);
    std::uint64_t seq;
    std::int32_t seed;
    int script, layers;
    Config c;
    if (!(std::cin >> seq >> seed >> script >> c.size >> c.temperature >> c.world_age >> c.rainfall >>
          c.sea >> c.resources >> c.start >> c.ley >> layers) ||
        layers != 1)
        return 2;
    c.script = map_info(static_cast<MapScript>(script)).script;
    Engine engine(c);
    engine.generate(seed);
    const auto &m = engine.populate();
    StartResult start;
    std::cout << '{';
    if (argc == 2 && std::string_view(argv[1]) == "--opening")
        overlay(m, engine, start);
    else if (argc != 1)
        return 2;
    const auto &resources = start.player() < 0 ? m.resource : start.estimated_resource;
    std::cout << "\"seed\":" << seed << ",\"width\":" << m.width << ",\"height\":" << m.height
              << (wraps_x(m.script) ? "" : ",\"wrapX\":false") << ",\"rng\":[" << m.state << ','
              << m.calls.back() << ',' << m.resource_state << ',' << m.resource_calls.back()
              << "],\"wonders\":{";
    bool first = true;
    for (const auto &w : m.wonders) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << '"' << w.id << "\":" << std::quoted(wonder_name(w.id));
    }
    std::cout << "},\"resources\":{";
    first = true;
    for (int r : std::set<int>(resources.begin(), resources.begin() + m.count())) {
        if (r < 0) continue;
        if (!first) std::cout << ',';
        first = false;
        std::cout << '"' << r << "\":[" << std::quoted(resource_name(r)) << ",\"" << resource_group(r)
                  << "\"]";
    }
    std::cout << "},\"tiles\":[";
    write_preview_tiles(std::cout, engine, m, start.estimated_resource, false);
    std::cout << "]}\n";
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
