#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace seedlab {
// 资源评分只有 7 档邻接和 100 种抽签。按原 double 结果排序后压缩为序号，
// 不作定点舍入：不同表达式得到的极近分值和真正同分都要保持原比较结果。
struct ResourceRank {
    std::array<std::array<std::uint16_t, 100>, 7> keys;
    explicit ResourceRank(double scale) {
        std::array<double, 700> scores{};
        for (int j = 0; j < 700; ++j) scores[j] = 500 / ((1 + j / 100) * scale) + j % 100;
        auto ordered = scores;
        std::sort(ordered.begin(), ordered.end());
        for (int j = 0; j < 700; ++j) {
            const auto it = std::lower_bound(ordered.begin(), ordered.end(), scores[j]);
            keys[j / 100][j % 100] = static_cast<std::uint16_t>(it - ordered.begin());
        }
    }
};
} // 命名空间 seedlab
