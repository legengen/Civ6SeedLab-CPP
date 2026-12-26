#pragma once
#include "seedlab.hpp"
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
    resource,
    food,
    production,
    yield
};
enum class Layer { original, final, retained };
struct Field {
    Metric metric;
    int center = 0; // 0 为出生点，正数为名录中的奇观编号。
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
    Reduce kind{};
    int expr = -1, where = -1, limit = 1;
    bool nested = false;
};
enum class Attribute {
    continent,
    wonder,
    wonder_id,
    resource_id,
    singleton,
    world_count,
    x,
    y,
    distance,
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
    int improvement_limit = 2;
    Program(const Options &, std::string_view condition, std::string_view points);
};

// 只读程序在整个任务内共享，缓存随单张地图创建。切换玩家时仅失效出生阶段的字段。
class Session {
  public:
    Session(const Program &, const Engine &, const Map &);
    bool permits(Stage, const StartResult * = nullptr);
    std::optional<double> points();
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
    Stage stage = Stage::terrain;
    std::bitset<2 * Program::limit> valid;
    std::array<Value, 2 * Program::limit> cache{};
    struct Cursor {
        int tile = -1;
        std::optional<TileInfo> info;
    };
    struct Result {
        Value value{};
        bool valid = false;
        std::vector<int> tiles;
    };
    std::array<Cursor, 2> cursors;
    std::vector<Result> aggregates;
    std::array<std::vector<int>, 2> frequencies;
    int selected = -1;
    Value evaluate(int);
    Value attribute(Cursor &, const Property &);
    Value aggregate(const Area &, std::vector<int> *selected_tiles);
    Value measure(const Field &) const;
};
} // 命名空间 rules
} // 命名空间 seedlab::cli
