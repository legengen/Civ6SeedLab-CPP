#pragma once
#include "internal.hpp"

namespace seedlab::starts {
// 文明下标与完整名单同序，海洋席位在确定海域可用后单独处理。
Ints resolve(const StartConfig &, int ai, StartResult &);
void assign(const Grid &, const Map &, const Config &, const Ints &land_civs, StartResult &, StartTrace *);
} // 命名空间 seedlab::starts
