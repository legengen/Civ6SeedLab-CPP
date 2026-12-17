#pragma once
#include "seedlab.hpp"
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>

namespace seedlab::cli {
struct Options {
    Config config;
    StartConfig start;
    bool with_starts() const { return !start.leader.empty(); }
    bool natural = false, around_start = false, flex = false;
    int max_distance = -1, second_distance = -1, min_city_gap = 0;
    std::int32_t first = 0;
    std::uint64_t count = 0;
    unsigned threads = 1, warmup = 0;
    int wonder = 0, second = 0, max_gap = 0, hills = 0, forest = 0, both = 0;
    int from = 1, radius = 3, lux = 0, horses = 0, minimum = 0, resource = -1, required = 1;
    // 按奢侈品种类分别估算，-1 表示不限改良数或不限种类。
    int singletons = 0, monopolies = 0, max_improvements = 2, monopoly_resource = -1;
    bool luxury_report = false;
    bool whole_map() const { return !with_starts() && !wonder; }
    bool goods = false, water = false, benchmark = false;
    std::filesystem::path csv;
    std::vector<std::int32_t> seeds;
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
};
using ProgressCallback = std::function<void(const ScanUpdate &)>;
void inspect(const Options &);
Options parse_scan_options(const std::vector<std::string> &, bool preview = false);
std::string csv_header(const Options &);
std::string scan_starts(Options);
int batch(const Options &, const ProgressCallback & = {}, std::stop_token = {});
int run_server(unsigned short port);
} // 命名空间 seedlab::cli
