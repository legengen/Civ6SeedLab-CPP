#pragma once
#include "seedlab.hpp"
#include <bitset>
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
    int center = 0; // 0 为出生点，其余为名录中的奇观编号。
    Stage stage = Stage::terrain;
    int from = 1, to = 1, id = -1;
    Layer layer = Layer::original;
    bool water = false, global = false;
    bool operator==(const Field &) const = default;
};
enum class Op {
    number,
    field,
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
    Value evaluate(int);
    Value measure(const Field &) const;
};
} // 命名空间 rules
} // 命名空间 seedlab::cli
