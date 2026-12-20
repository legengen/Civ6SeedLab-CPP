#pragma once
#include "options.hpp"
#include <stop_token>

namespace seedlab::cli {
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
