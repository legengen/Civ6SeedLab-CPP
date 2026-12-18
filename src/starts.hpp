#pragma once
#include "internal.hpp"

namespace seedlab::starts {
// 文明下标与完整名单同序，海洋席位在确定海域可用后单独处理。
Ints resolve(const StartConfig &, int ai, StartResult &, StartTrace *);
// 仅研究探针调用。输入为已抽出的活跃城邦，输出与名单逐席对应，不改写城邦选点次序。
Ints assign_city_states(const Grid &, const Map &, const StartResult &, std::span<const std::string_view>);
void assign(const Grid &, const Map &, const Config &, const Ints &land_civs, StartResult &, StartTrace *);
} // 命名空间 seedlab::starts
