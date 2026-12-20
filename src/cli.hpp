#pragma once
#include "seedlab.hpp"
#include <atomic>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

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
};
// 反查目标是地图上的零基格号，不是假造的自然奇观；0 是有效地块。
struct TargetPlots {
    int first = -1, second = -1;
};
struct Options {
    std::shared_ptr<const rules::Program> program;
    SearchPlan plan;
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
    // 按奢侈品种类分别估算，-1 表示不限改良数或不限种类。
    int singletons = 0, monopolies = 0, max_improvements = 2, monopoly_resource = -1;
    int continent_singletons = 0, min_continents = 1; // 可选的全图天然陆地孤品分布条件。
    int cluster_singletons = 0, cluster_radius = 10; // 未设种数时不在批量扫描中执行聚类。
    bool luxury_report = false, auto_report = false;
    bool filters_resources() const { return minimum || lux || horses || resource >= 0; }
    bool filters_luxury() const { return singletons || monopolies || continent_singletons || cluster_singletons; }
    bool whole_map() const { return !with_starts() && !wonder; }
    bool goods = false, water = false, benchmark = false;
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
struct ScanUpdate {
    std::uint64_t completed{}, hits{}, total{};
    double rate{};
    std::string_view rows;
    bool finished{};
    std::span<const RankedRow> ranked{};
    // 仅完整、连续的输入块可推进持久化断点。反查流式输出不推进断点。
    std::uint64_t checkpoint{};
    std::uint64_t block_trials{}, block_passed{};
};
using ProgressCallback = std::function<void(const ScanUpdate &)>;
void inspect(const Options &);
Options parse_scan_options(const std::vector<std::string> &, bool preview = false, bool recipe = false);
std::string csv_header(const Options &);
std::string scan_starts(Options);
int batch(const Options &, const ProgressCallback & = {}, std::stop_token = {}, SearchStats * = nullptr);
int run_server(unsigned short port, bool open_browser = false, unsigned short discovery_port = 0);
} // 命名空间 seedlab::cli
