#pragma once
#include "metric_limits.hpp"
#include "seedlab.hpp"
#include <iosfwd>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>

namespace seedlab::discovery::stats {
// 缺失不等于 0。超出双精度精确整数范围时交给参考实现，不能直接拿舍入后的值排榜。
inline constexpr double missing = std::numeric_limits<double>::quiet_NaN();
struct ReferenceRequired : std::exception {};
struct Sample {
    int tile, wonder;
    std::array<double, MaxColumns> values{};
};
struct Rows {
    std::uint64_t seq;
    std::string ref;
    std::vector<Sample> samples;
};

// 编译一次、各线程只读。原始规则列由采集器填写；地图摘要和受益区则在这里按需投影。
struct Program {
    struct Detail;
    std::shared_ptr<const Detail> code;
    int batch;
    bool needs_ref = false, saves_hits = false;
    std::uint64_t remaining;
    Program(std::istream &, int columns, int facts);
    void collect(Rows &, const Map &, const Engine &) const;
};

// 只消费本机已经保存的同址数值，不构建地图引擎。
void replay(std::istream &, std::ostream &);

// 只在整图边界切块。输出为内部紧凑数组，标签、种子、全局公式由接收方还原。
class Reducer {
    struct State;
    std::unique_ptr<State> state;
    const Program &program;
    std::uint64_t remaining;

  public:
    explicit Reducer(const Program &);
    ~Reducer();
    bool append(std::ostream &, const Rows &);
    void flush(std::ostream &);
};
} // 命名空间 seedlab::discovery::stats
