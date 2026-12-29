#pragma once
#include "seedlab.hpp"
#include <array>
#include <atomic>
#include <compare>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace seedlab::cli {
namespace rules { struct Program; }
// 批量反查只在 scan 显式启用。列表保留用户给定的优先顺序。
struct SearchPlan {
    std::vector<std::string> leaders;
    std::vector<int> ais, cities, levels, starts, ley;
    std::string prefer = "distance";
    bool lock_player = false; // 每组以城邦数列表第一项的实际玩家坐标为基准。
    // 正数为每图前 K 组，0 为每位领袖最佳一组，-1 逐批输出所有命中。
    int games = 0, keep = 1;
    bool keep_all() const { return keep == -1; }
    int pre_total = 0, pre_lux = 0, pre_singletons = 0, pre_monopolies = 0;
    unsigned workers = 1;
    bool prefilter() const { return pre_total || pre_lux || pre_singletons || pre_monopolies; }
    std::uint64_t trials_per_layer() const {
        return std::uint64_t(games) * leaders.size() * ais.size() * cities.size();
    }
    std::uint64_t trials_per_map() const {
        return trials_per_layer() * levels.size() * starts.size() * ley.size();
    }
};
struct SearchStats {
    std::atomic<std::uint64_t> candidates{}, scheduled{}, trials{}, passed{};
};
struct Rank {
    double penalty = 0;
    std::array<int, 8> tie{};
    auto operator<=>(const Rank &) const = default;
};
struct RankedRow {
    Rank rank;
    std::string csv;
    // 多方案从 1 编号。每张图的第一条命中还进入总览，其余命中只进各自方案页。
    unsigned scheme{};
    bool first_match{};
};
// 反查目标是地图上的零基格号，不是假造的自然奇观；0 是有效地块。
struct TargetPlots {
    int first = -1, second = -1;
};
enum class WindowCenter { none, plot, settle };
enum class CheckCenter { player, wonder, second, world, window };
enum class Surface { land, water, all };
struct CheckRange {
    CheckCenter center;
    int from, radius;
    Surface surface;
    bool natural;
    bool operator==(const CheckRange &) const = default;
};
struct ResourceCheck {
    static constexpr unsigned limit = 32;
    CheckRange range;
    // 非负值是资源编号，负值为聚合指标。
    static constexpr int total = -1, lux = -2, same = -3, strategic = -4, bonus = -5;
    // 地形与资源分组计数，不能因没有资源而跳过林丘。命令行键、明细名与取值在同一张表中。
    struct TerrainMetric {
        std::string_view key, name;
        int (*count)(const Rim &);
    };
    static constexpr TerrainMetric terrain_metrics[] = {
        {"hills", "丘陵", [](const Rim &r) { return r.hills; }},
        {"trees", "森林或雨林", [](const Rim &r) { return r.forest(); }},
        {"wood-hills", "林丘", [](const Rim &r) { return r.wood_hills; }},
        {"woods", "森林", [](const Rim &r) { return r.woods; }},
        {"rainforest", "雨林", [](const Rim &r) { return r.rainforest; }},
        {"woods-hills", "森林丘陵", [](const Rim &r) { return r.woods_hills; }},
        {"rain-hills", "雨林丘陵", [](const Rim &r) { return r.wood_hills - r.woods_hills; }},
        {"grass-woods-hills", "草原森林丘陵", [](const Rim &r) { return r.grass_woods_hills; }},
        {"land", "陆地", [](const Rim &r) { return r.land; }},
        {"grass", "草原", [](const Rim &r) { return r.biomes[2]; }},
        {"plains", "平原", [](const Rim &r) { return r.biomes[3]; }},
        {"desert", "沙漠", [](const Rim &r) { return r.biomes[4]; }},
        {"tundra", "冻土", [](const Rim &r) { return r.biomes[5]; }},
        {"snow", "雪地", [](const Rim &r) { return r.biomes[6]; }},
    };
    static constexpr int singletons = -6, monopolies = -7, terrain_base = -8;
    int luxury_id = -1, improvements = 2; // 仅约束本行；-1 分别表示不限品种和不限改良。
    bool rare() const { return metric == singletons || metric == monopolies; }
    int metric, threshold;
    bool terrain() const { return metric <= terrain_base; }
    const TerrainMetric &terrain_metric() const { return terrain_metrics[terrain_base - metric]; }
    enum class Op { ge, le, eq } op;
    bool accepts(int n) const {
        return op == Op::ge ? n >= threshold : op == Op::le ? n <= threshold : n == threshold;
    }
    bool luxury() const { return rare() || metric == lux || (metric >= 0 && resource_group(metric) == 'L'); }
};
struct CheckGroup {
    CheckRange range;
    bool terrain;
    std::vector<unsigned> indices;
    bool rare = false;
};
struct Scheme;
struct Options {
    std::shared_ptr<const rules::Program> program;
    SearchPlan plan;
    // 仅外层任务持有方案；组内只存单次手动筛选参数，不复制种子清单。
    std::vector<Scheme> schemes;
    std::vector<ResourceCheck> checks;
    std::vector<CheckGroup> check_groups;
    bool explicit_checks = false, has_luxury_check = false, has_resource_check = false, has_rare_check = false;
    int hemisphere = 0; // -1 南半球，1 北半球，0 不限。
    Config config;
    StartConfig start;
    std::uint64_t excluded_cities = 0;
    bool with_starts() const { return !start.leader.empty(); }
    bool natural = false, around_start = false, flex = false;
    // 自动增减不越过当前尺寸的上限，仍允许命令行显式指定非标准人数。
    bool valid_ai(int ai) const {
        return ai >= 1 && ai <= 19 && (ai == start.ai || ai <= map_size(config.size).max_ai);
    }
    int max_distance = -1, second_distance = -1, min_city_gap = 0;
    std::int32_t first = 0;
    std::uint64_t count = 0;
    unsigned threads = 1, warmup = 0;
    int wonder = 0, second = 0, max_gap = 0, hills = 0, forest = 0, both = 0;
    int from = 1, radius = 3, lux = 0, horses = 0, minimum = 0, resource = -1, required = 1;
    int same_resource = 0;
    WindowCenter window = WindowCenter::none;
    // 逐格规则按地图保留中心，不借用开局反查的 keep（0 在这里表示全部中心）。
    int site_keep = 1, site_spacing = 0;
    int preview_center = -1; // 仅预览回放使用，不参与出生点反查。
    // 按奢侈品种类分别估算，-1 表示不限改良数或不限种类。
    int singletons = 0, monopolies = 0, max_improvements = 2, monopoly_resource = -1;
    int continent_singletons = 0, min_continents = 1; // 可选的全图天然陆地孤品分布条件。
    int cluster_singletons = 0, cluster_radius = 10; // 未设种数时不在批量扫描中执行聚类。
    bool luxury_report = false, auto_report = false;
    bool filters_resources() const { return minimum || lux || horses || resource >= 0 || same_resource || has_resource_check; }
    bool filters_luxury() const { return singletons || monopolies || continent_singletons || cluster_singletons || has_rare_check; }
    bool local_window() const { return window != WindowCenter::none; }
    bool whole_map() const { return !with_starts() && !wonder && !local_window() && preview_center < 0; }
    bool goods = false, water = false, benchmark = false;
#ifdef SEEDLAB_ENABLE_PROFILING
    bool profile = false;
#endif
    std::filesystem::path csv;
    std::vector<std::int32_t> seeds;
    // 一项表示整批共用，多项与输入顺序逐一对应（同种子可以对应不同城址）。
    std::vector<TargetPlots> targets;
    TargetPlots target(std::uint64_t index) const {
        if (targets.empty()) return {};
        return targets[targets.size() == 1 ? 0 : index];
    }
    std::int32_t seed(std::uint64_t offset) const {
        // 先对无符号数加法取模，再按有符号种子解释，避免有符号溢出。
        return seeds.empty() ? static_cast<std::int32_t>(std::uint32_t(first) + std::uint32_t(offset))
                             : seeds[offset];
    }
};
struct Scheme {
    std::string name;
    std::vector<Options> groups;
};
} // 命名空间 seedlab::cli
