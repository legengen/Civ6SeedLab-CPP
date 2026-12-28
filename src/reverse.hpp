#pragma once
#include "cli.hpp"
#include "goods.hpp"
#include <optional>

namespace seedlab::cli {
// 仅保存重新开局和显示所需的数据，避免为每组候选复制整张地图与所有席位。
struct Match {
    Config settings;
    StartConfig start;
    Leader leader;
    Goods goods;
    int player{}, first{}, second{}, city{}, ties{};
    bool fallback{}, ocean{};
    Rank rank{};
    std::uint64_t order{};
    double points{};
    std::vector<int> selected_tiles{};
    std::string check_detail{};
};
struct SearchResult {
    std::vector<Match> best;
    std::uint64_t trials{}, passed{};
    bool complete = true;
};
std::optional<std::pair<int, int>> player_distances(const Map &, const Options &, int player,
                                                     const Wonder *, const Wonder *, TargetPlots = {});
int nearest_city(const Map &, const Wonder &, const StartResult &);
std::optional<Match> evaluate(const Engine &, const Map &, const Options &, const Wonder *, const Wonder *,
                              const Config &, const StartConfig &, const StartResult &, const CheckValues &, TargetPlots = {});
SearchResult reverse_search(Engine &, const Map &, const Options &, const Wonder *, const Wonder *,
                            const CheckValues &, TargetPlots, SearchStats &, const std::function<bool()> &stopped,
                            const std::function<void(const SearchResult &)> &emit);
} // 命名空间 seedlab::cli
