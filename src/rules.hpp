#pragma once
#include "seedlab.hpp"
#include "spatial.hpp"
#include <bitset>
#include <memory>
#include <optional>

namespace seedlab::cli {
struct Options;
namespace rules {
// 按生成顺序排。未到达的阶段返回“待定”，与最终缺少奇观等情况分开处理。
enum class Stage { terrain, natural, start };
enum class Metric {
    exists,
    gap,
    distance,
    city,
    rival,
    ai,
    minors,
    x,
    y,
    width,
    height,
    fresh,
    land,
    hills,
    woods,
    rain,
    forest,
    tree_hill,
    grass_forest_hill,
    grass,
    plains,
    tundra,
    snow,
    desert,
    goods,
    luxury,
    singletons,
    monopolies,
    bonus,
    strategic,
    same,
    kinds,
    resource,
    food,
    production,
    yield
};
enum class Layer { original, final, retained };
struct Field {
    Metric metric;
    int center = 0; // -1 为当前枚举中心，0 为出生点，正数为名录中的奇观编号。
    Stage stage = Stage::terrain;
    int from = 1, to = 1, id = -1;
    Layer layer = Layer::original;
    bool water = false, global = false;
    bool operator==(const Field &) const = default;
};
// 每个聚合有自己的范围和表达式。内层以外层格为中心，最多查询三环。
enum class Reduce { any, count, sum, maximum, minimum, top, nth, distinct };
struct Area {
    Field scope{Metric::land};
    Domain domain = Domain::ring;
    Reduce kind{};
    int expr = -1, where = -1, limit = 1;
    bool nested = false;
    bool per_site = false; // 换中心后重算；不依赖中心的全图/奇观表达式只计算一次。
    int yield_slot = -1; // 城址的纯产出聚合可跨相邻中心复用同格数值。
};
enum class Attribute {
    steps,
    reachable,
    conflict,
    same_island,
    abroad,
    continent,
    wonder,
    wonder_id,
    wonder_rank,
    resource_id,
    singleton,
    world_count,
    x,
    y,
    distance,
    wonder_distance,
    adjacent,
    land,
    lake,
    river,
    coast,
    by_lake,
    fresh,
    settle,
    biome,
    feature,
    flat,
    mountain,
    hill,
    trees,
    wooded_hill,
    luxury,
    strategic,
    bonus,
    has_resource,
    resource,
    yield
};
struct Property {
    Attribute type;
    int arg = 0;
    Layer layer = Layer::original;
    Stage stage = Stage::terrain;
    bool visible = false;
};
Property property(const Options &, std::string_view, bool &boolean);
enum class Op {
    number,
    field,
    tile,
    aggregate,
    neg,
    logical_not,
    mul,
    add,
    sub,
    lt,
    le,
    gt,
    ge,
    eq,
    ne,
    both,
    either,
    min,
    max,
    abs,
    choose
};
// 操作数是已编译指令的下标。逻辑和条件指令按需跳过整棵子表达式。
struct Instruction {
    Op op;
    int a = -1, b = -1, c = -1;
    bool boolean = false;
    double literal = 0;
};
struct Program {
    static constexpr int limit = 128;
    std::vector<Instruction> code;
    std::vector<Field> fields;
    std::vector<Property> properties;
    std::vector<Area> areas;
    int filter = -1, score = -1;
    int center_filter = -1;
    std::bitset<2 * limit> site_fields;
    // 统计任务共享字段与逐格指令。可坐城格的中心是独立游标，不伪装成玩家。
    bool sites = false;
    bool collection = false, opening = false, water = false;
    int candidate = -1, priority = -1, radius = 3, max_colonies = -1;
    std::vector<int> outputs;
    // 仅用于城址周边直接计数。相同地图位置的谓词结果可以在不同城址间复用。
    struct RingCount {
        int area, first, end;
    };
    std::vector<RingCount> ring_counts;
    std::vector<int> ring_yields;
    Program(const Options &, bool sites, std::string_view condition, std::span<const std::string> columns,
            const OpeningSpec * = nullptr);
    int improvement_limit = 2;
    Program(const Options &, std::string_view condition, std::string_view points,
            std::string_view center_condition = {});
};

struct SiteHit {
    int tile;
    double score;
};

// 只读程序在整个任务内共享，缓存随单张地图创建。切换玩家时仅失效出生阶段的字段。
class Session {
  public:
    Session(const Program &, const Engine &, const Map &);
    bool permits(Stage, const StartResult * = nullptr);
    std::optional<double> points();
    bool select_object(int tile);
    std::vector<SiteHit> rank_sites(const Options &);
    std::span<const int> resource_totals(bool final);
    bool select_opening(const StartResult &);
    Spatial &layout();
    std::optional<double> column(int root);
    const std::vector<int> &selected_tiles() const;

  private:
    enum class State { known, pending, missing };
    struct Value {
        double number;
        State state = State::known;
    };
    const Program &program;
    const Engine &engine;
    const Map &map;
    const StartResult *start = nullptr;
    std::shared_ptr<Spatial> spatial; // 只在开局采集创建；旧反查需要复制未选席的会话。
    Stage stage = Stage::terrain;
    std::bitset<2 * Program::limit> valid;
    std::array<Value, 2 * Program::limit> cache{};
    struct Cursor {
        int tile = -1;
        std::optional<TileInfo> info;
        int wonder_rank = 0; // 自然奇观集合按出生距离排序，其他集合为 0。
    };
    struct Result {
        Value value{};
        bool valid = false;
        std::vector<int> tiles;
    };
    std::array<Cursor, 3> cursors;
    std::vector<int> ranked_wonders; // 每座的最近占格，多个指标复用。
    std::vector<Result> aggregates;
    std::vector<std::int8_t> tile_counts;
    std::vector<int> tile_yields;
    std::array<std::vector<int>, 2> frequencies;
    void count_rings(int tile);
    Value yield_ring(const Area &);
    int selected = -1;
    Value evaluate(int);
    Value attribute(Cursor &, const Property &);
    Value aggregate(const Area &, std::vector<int> *selected_tiles);
    Value measure(const Field &);
};
} // 命名空间 rules
} // 命名空间 seedlab::cli
