#pragma once
#include "options.hpp"

namespace seedlab::cli {
// XP2 将 60% 截为 153/256，再把控制量向上取整。空资源没有垄断资格。
constexpr int monopoly_threshold(int world) {
    return (153 * world + 255) / 256;
}
struct Luxury {
    int world = 0, tile = -1;
    bool settle = false, possible = false;
    int improvements() const { return monopoly_threshold(world) - int(settle); }
};
struct Goods {
    int total = 0, lux = 0, horses = 0, singletons = 0, monopolies = 0;
    int center = -1; // 逐格筛选的命中格，0 是有效坐标。
    std::array<int, 55> counts{}, added{};
    std::array<Luxury, 55> luxury{};
    int most_common() const;
    bool passes(const Options &o) const;
    std::string text() const;
    std::string luxury_text(const Map &m) const;
};
int distance(const Map &m, int tile, const Wonder &w);
Goods measure_layer(const Map &, const Wonder *, const Options &, int center, std::span<const std::int8_t>,
                    std::vector<int> *counted = nullptr);
// 天然层的四环内查询复用邻格表和全图分母，避免每个候选格都重新扫全图。
Goods measure_window(const Map &, const Engine::Rings &, const Options &, std::span<const int> world);
Goods measure(const Map &m, const Wonder *w, const Options &o, const StartResult &s);
struct CheckValue {
    int count = 0, kind = -1; // 同种最多时记录达标品种。
    std::uint64_t kinds = 0; // 孤品与可垄断行按资源编号保留命中的品种。
};
using CheckValues = std::array<CheckValue, ResourceCheck::limit>;
Goods best_window(const Map &, std::span<const Engine::Rings>, const Options &, const StartResult &,
                  CheckValues *values = nullptr);
bool check_fixed_terrain(const Engine &, const Map &, const Options &, const Rim &, CheckValues &);
std::string describe_checks(const Options &, const CheckValues &);
bool check_luxuries(const Map &, const Options &);
bool check_resources(const Engine &, const Map &, const Options &, const StartResult &, const Wonder *,
                     const CheckValues &fixed, Goods &display, std::string &detail);
} // 命名空间 seedlab::cli
