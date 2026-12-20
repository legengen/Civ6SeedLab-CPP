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
    WonderTotal,
    WonderFoodProduction,
    WonderThree,
    Boards
};
using Position = std::array<int, 4>;
struct Peak {
    int value = -1, ties = 0;
    Position pos{-1, -1, -1, -1};
    void offer(int value, Position pos, bool minimize = false);
    bool operator==(const Peak &) const = default;
};
// 与 Geography::wonders 同序。在选出全图冠军前就分开记录，不能只对全图前 K 做分类。
struct WonderPeaks {
    Peak total, food, three, wood;
    bool operator==(const WonderPeaks &) const = default;
};
// 孤品是天然层全世界仅有一处的陆地奢侈品。固定 18 榜的编号和分母保持不变。
struct Singletons {
    std::vector<std::array<int, 3>> origins; // 资源编号、地块、是否可以直接坐城
    Peak ring, local, direct;                // 一至三环最多、含中心最多、压住孤品时的最佳三格粮锤
    std::array<Peak, 29> joint{};            // 含中心的精确种数 → 同址最佳三格粮锤
    bool operator==(const Singletons &) const = default;
};
struct Metrics {
    Singletons singles;
    std::array<Peak, Boards> best{}, nearby{};
    std::vector<WonderPeaks> by_wonder;
    std::array<std::vector<int>, Boards> counts;
    // 精确份数，不按 3+ 合并。索引 0 是有效的无奢侈城址，三环最多 36 个产地。
    std::array<Peak, 37> joint{};
    TileYield reveal_delta{};
    int centers{}, usable{}, triples{};
};
struct Benefit {
    int tile, contacts;
    TileYield bonus;
};
struct WonderInfo {
    int id, tile;
    // 每座奇观独立去重，只保留从它获得正增量的普通陆格。
    std::vector<Benefit> benefits;
};
struct Geography {
    std::vector<WonderInfo> wonders;
    std::vector<Position> pairs; // 距离、第一占格、第二占格、保留位
    Layer nearby;
};
struct Cell {
    TileYield visible{};
    int food_production{-1};
    bool luxury{}, center{}, wood_hill{}, singleton{};
    std::uint8_t ring_singles{};
};
struct Site {
    int luxury{}, score{-1};
    std::array<int, 3> tiles{-1, -1, -1};
    bool operator==(const Site &) const = default;
};
// 两个阶段分别只读取已完成的图层。切换资源设置时只复用奇观终点的值。
bool ordinary_land(const Map &, int);
// 按资源编号升序返回陆地孤品及其静态可坐城标记，完整明细和原生归约共用。
std::vector<std::array<int, 3>> singleton_origins(const Map &);
Geography geography(const Engine &, const Map &, bool pairs = true, bool benefits = true);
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
