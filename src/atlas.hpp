#pragma once
#include "goods.hpp"
#include <iosfwd>

namespace seedlab::cli {
// 分母不按洲切割。陆地产地按地图内部洲号分组，展示时才映射成真实大陆名。
struct LandStock {
    std::array<int, 55> copies{};
    std::array<bool, 55> settle{};
    int singletons{}, potential{};
};
struct LuxurySurvey {
    std::array<int, 55> world{}, water{};
    LandStock land;
    std::vector<int> unique_plots; // 每种全球孤品只有一处；不纳入水上或被隐藏的产地。
    std::vector<LandStock> regions;
    int qualifying(int minimum) const;
    std::string description(const Map &) const;
};
LuxurySurvey survey(const Map &, std::span<const std::int8_t> layer, bool natural = false);
void write_atlas(std::ostream &, const Engine &, const Map &, const StartResult &, bool natural,
                 int radius);
} // 命名空间 seedlab::cli
