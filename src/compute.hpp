#pragma once
#include "cli.hpp"

namespace seedlab::cli {
// 后端仅决定怎样计算同一段种子，不进入地图参数、条件组和分享的方案。
struct ComputeInfo {
    bool available{};
    std::string device, reason;
    unsigned auto_min{};
};
ComputeInfo compute_info(const Config &cfg = {});
unsigned auto_minimum(const Config &cfg = {});
unsigned compute_cache_version();
bool cpu_land_prefix(MapScript script);
struct ComputeRun {
    std::string requested, active, reason;
};
using ComputeUpdate = std::function<void(const ComputeRun &)>;
void web_scan(const Options &, const ProgressCallback &, std::stop_token, SearchStats &,
              const std::string &requested, const ComputeUpdate &);
#ifdef SEEDLAB_GPU_WEB
using MapRows = std::vector<RankedRow>;
using MapScreener = std::function<MapRows(Engine &, const Map &, std::int32_t)>;
MapScreener make_screener(const Options &);
#endif
} // 命名空间 seedlab::cli
