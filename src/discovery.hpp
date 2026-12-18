#pragma once
#include "seedlab.hpp"

// 仅供离线测试目标使用。所有地块编号均为零基，缺失值用 -1，绝不与零产出混用。
namespace seedlab::discovery {
enum Board {
    Wood,
    Gap,
    Food,
    Production,
    Gold,
    Science,
    Culture,
    Faith,
    Total,
    BestThree,
    Luxury,
    Mix0,
    Mix1,
    Mix2,
    Mix3,
    Boards
};
using Position = std::array<int, 4>;
struct Peak {
    int value = -1, ties = 0;
    Position pos{-1, -1, -1, -1};
    void offer(int value, Position pos, bool minimize = false);
    bool operator==(const Peak &) const = default;
};
struct Metrics {
    std::array<Peak, Boards> best{}, nearby{};
    std::array<std::vector<int>, Boards> counts;
    // 精确份数，不按 3+ 合并。索引 0 是有效的无奢侈城址，三环最多 36 个产地。
    std::array<Peak, 37> joint{};
    TileYield reveal_delta{};
    int centers{}, usable{}, triples{};
};
struct WonderInfo {
    int id, tile;
    Rim rim;
};
struct Geography {
    std::vector<WonderInfo> wonders;
    std::vector<Position> pairs; // 距离、第一占格、第二占格、保留位
    Layer nearby;
};
struct Cell {
    TileYield visible{};
    int food_production{-1};
    bool luxury{}, center{};
};
struct Site {
    int luxury{}, score{-1};
    std::array<int, 3> tiles{-1, -1, -1};
    bool operator==(const Site &) const = default;
};
// 两个阶段分别只读取已完成的图层。切换资源设置时只复用奇观终点的值。
Geography geography(const Engine &, const Map &);
struct Analyzer {
    std::vector<Cell> cells;
    Metrics analyze(const Engine &, const Map &, const Geography &, bool histogram = true,
                    std::vector<Site> *trace = nullptr);
    // 人工边界夹具也调用同一套聚合逻辑。
    Metrics aggregate(std::span<const Engine::Rings>, const Geography &, bool histogram,
                      std::vector<Site> *trace = nullptr) const;
    void verify(const Map &, const Geography &, const Metrics &) const;
};
} // 命名空间 seedlab::discovery
