#pragma once
#include "seedlab.hpp"
#include <iosfwd>

namespace seedlab::cli {
// plots 是本次调查的全球陆地孤品（各品种恰好一格），不是按洲各自统计的孤品。
struct Cluster {
    int center = -1, radius{}, sum{}, land_total{}, continents{};
    std::vector<int> plots;
};
Cluster best_cluster(const Map &, std::span<const Engine::Rings>, std::span<const int> plots, int radius,
                     int minimum);
void write_expansion(std::ostream &, const Map &, std::span<const Engine::Rings>,
                     std::span<const int> plots, int radius);
} // 命名空间 seedlab::cli
