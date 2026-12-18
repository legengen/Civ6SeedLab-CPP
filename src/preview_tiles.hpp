#pragma once
#include "seedlab.hpp"
#include <algorithm>
#include <ostream>

namespace seedlab {
// 正式筛选器与探索看板共用地块序列。未提供开局补偿时，始终使用天然资源层。
inline void write_preview_tiles(std::ostream &out, const Engine &engine, const Map &map,
                                std::span<const std::int8_t> estimated = {}, bool natural = true) {
    for (int i = 0; i < map.count(); ++i) {
        int rivers = 0;
        for (int edge = 0; edge < 3; ++edge)
            if (map.rivers[3 * i + edge] >= 0) rivers |= 1 << edge;
        const int resource = estimated.empty() ? map.resource[i] : estimated[i];
        const bool added = resource >= 0 && resource != map.resource[i];
        const int shown = natural && added ? -1 : resource;
        const auto tile = engine.tile_info(i);
        // 保持原八项位置不变。补充淡水、沿河、沿海、临湖、静态坐城资格和六维产出。
        const int flags =
            tile.fresh | (tile.river << 1) | (tile.coastal << 2) | (tile.by_lake << 3) | (tile.settle << 4);
        auto write_yields = [&](const TileYield &values) {
            out << ",[" << values[0];
            for (std::size_t k = 1; k < values.size(); ++k) out << ',' << values[k];
            out << ']';
        };
        if (i) out << ',';
        out << '[' << int(map.biome[i]) << ',' << int(map.elevation[i]) << ',' << int(map.feature[i]) << ','
            << int(map.lake[i]) << ',' << rivers << ',' << int(map.wonder[i]) << ',' << shown << ','
            << (added && !natural) << ',' << flags << ','
            << (6 - std::count(tile.neighbors.begin(), tile.neighbors.end(), 0));
        write_yields(tile.yields(shown));
        if (resource_group(shown) == 'S') write_yields(tile.yields(shown, true));
        out << ']';
    }
}
} // 命名空间 seedlab
