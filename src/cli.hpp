#pragma once
#include "options.hpp"
#include <stop_token>

namespace seedlab::cli {
// 保留引号，便于把带逗号的奇观坐标列原样投影到多方案表头。
inline std::string_view take_csv_field(std::string_view &line) {
    bool quoted = false;
    std::size_t n = 0;
    for (; n < line.size(); ++n) {
        if (line[n] == '"') quoted = !quoted;
        if (!quoted && line[n] == ',') break;
    }
    auto value = line.substr(0, n);
    line.remove_prefix(n < line.size() ? n + 1 : n);
    return value;
}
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
#ifdef SEEDLAB_GPU_STANDALONE
Options parse_scan_command(int argc, char **argv);
#endif
#if defined(SEEDLAB_GPU_STANDALONE) || defined(SEEDLAB_GPU_WEB)
int gpu_scan(const Options &);
#endif
std::string scan_starts(Options);
int batch(const Options &, const ProgressCallback & = {}, std::stop_token = {}, SearchStats * = nullptr);
int run_server(unsigned short port, bool open_browser = false, unsigned short discovery_port = 0);
} // 命名空间 seedlab::cli
