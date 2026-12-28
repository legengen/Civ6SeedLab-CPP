#include "statistics.hpp"
#include "discovery.hpp"
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <istream>
#include <map>
#include <numeric>
#include <optional>
#include <ostream>
#include <sstream>

namespace seedlab::discovery::stats {
namespace {
using Count = std::uint64_t;
using Values = std::span<const double>;
constexpr int MaxTotals = 16, MaxViews = 20;
constexpr int ResourceBase = 30, TileFields = ResourceBase + 55;

[[noreturn]] void invalid() {
    throw std::invalid_argument("原生统计计划无效，请检查探针和服务版本");
}
int number(std::istream &in, int lo, int hi) {
    int n;
    if (!(in >> n) || n < lo || n > hi) invalid();
    return n;
}
// Python 的原始列可能被读作任意精度整数。大数和溢出不冒险用 double 决定命中或名次。
double exact(double value) {
    if (std::abs(value) >= 0x1p53) throw ReferenceRequired{};
    return value;
}

enum class Op {
    literal,
    column,
    neg,
    logical_not,
    absolute,
    root,
    log,
    add,
    sub,
    mul,
    div,
    lt,
    le,
    gt,
    ge,
    eq,
    ne,
    both,
    either,
    minimum,
    maximum
};
constexpr std::string_view tokens[]{"n",   "v",   "neg", "not", "abs", "sqrt", "log10",
                                    "add", "sub", "mul", "div", "lt",  "le",   "gt",
                                    "ge",  "eq",  "ne",  "and", "or",  "min",  "max"};
struct Node {
    Op op;
    int arg = 0;
    double literal = 0;
};
// 前缀树的左孩子紧邻父节点，右孩子的下标在加载时确定。没有跳转、循环或外部调用。
struct Formula {
    std::vector<Node> code;
    std::vector<int> deps;
    void read(std::istream &in, int width) {
        std::string token;
        // Python 限制 128 个语法树节点；多元逻辑展开为二元后指令数可能多于节点数。
        if (!(in >> token) || code.size() >= 256) invalid();
        auto it = std::ranges::find(tokens, token);
        if (it == std::end(tokens)) invalid();
        const auto op = static_cast<Op>(it - tokens);
        auto index = code.size();
        code.push_back({op});
        if (op == Op::literal) {
            double x;
            if (!(in >> x) || !std::isfinite(x) || std::abs(x) > 1e15) invalid();
            code[index].literal = x;
        } else if (op == Op::column) {
            code[index].arg = number(in, 0, width - 1);
            deps.push_back(code[index].arg);
        } else {
            read(in, width);
            if (op >= Op::add) {
                code[index].arg = int(code.size());
                read(in, width);
            }
        }
    }
    double eval(Values row, int i) const {
        const Node &n = code[i];
        if (n.op == Op::literal) return n.literal;
        if (n.op == Op::column) return row[n.arg];
        const double a = eval(row, i + 1);
        if (std::isnan(a)) return missing;
        switch (n.op) {
        case Op::neg:
            return -a;
        case Op::logical_not:
            return !a;
        case Op::absolute:
            return std::abs(a);
        case Op::root:
            return a < 0 ? missing : std::sqrt(a);
        case Op::log:
            return a <= 0 ? missing : std::log10(a);
        case Op::both:
            if (!a) return 0;
            break;
        case Op::either:
            if (a) return 1;
            break;
        default:
            break;
        }
        const double b = eval(row, n.arg);
        if (std::isnan(b)) return missing;
        switch (n.op) {
        case Op::add:
            return exact(a + b);
        case Op::sub:
            return exact(a - b);
        case Op::mul:
            return exact(a * b);
        case Op::div:
            return b == 0 ? missing : exact(a / b);
        case Op::lt:
            return a < b;
        case Op::le:
            return a <= b;
        case Op::gt:
            return a > b;
        case Op::ge:
            return a >= b;
        case Op::eq:
            return a == b;
        case Op::ne:
            return a != b;
        case Op::both:
        case Op::either:
            return b != 0;
        case Op::minimum:
            return std::min(a, b);
        case Op::maximum:
            return std::max(a, b);
        default:
            invalid();
        }
    }
    double operator()(Values row) const {
        // 与 Formula.__call__ 一致：引用的列只要有缺值就未知；运算域错误则遵循逻辑短路。
        for (int i : deps)
            if (std::isnan(row[i])) return missing;
        return eval(row, 0);
    }
};
enum class Kind { rank, grouped, hist, summary, front, matches };
struct Axis {
    int index, direction;
};
struct View {
    Kind kind;
    int limit;
    bool unique;
    std::vector<Axis> axes;
    Formula filter;
};
enum class Source { columns, summary, benefits };
enum class Denominator { maps, selected_maps, objects };
enum class Aggregate { count, sum, maximum, minimum };
} // 匿名命名空间

struct Program::Detail {
    Source source;
    int width, raw, facts, wonder, stop;
    Denominator denominator;
    std::vector<Formula> columns, derived, tests, totals;
    std::vector<Aggregate> operations;
    Formula filter;
    std::vector<View> views;
};

Program::Program(std::istream &input, int columns, int facts) {
    std::string line, tag;
    if (!std::getline(input, line) || line.size() > 262144) invalid();
    std::istringstream in(line);
    if (!(in >> tag) || tag != "R1") invalid();
    auto p = std::make_shared<Detail>();
    batch = number(in, 1, 512);
    p->source = Source(number(in, 0, 2));
    p->facts = facts;
    p->wonder = number(in, 0, 45);
    p->raw = number(in, 1, MaxColumns);
    p->width = number(in, p->raw, MaxColumns);
    p->denominator = Denominator(number(in, 0, 2));
    const int tests = number(in, 0, MaxViews), totals = number(in, 0, MaxTotals),
              views = number(in, 0, MaxViews - tests);
    p->stop = number(in, -1, views - 1);
    if (!(in >> remaining) || remaining > (Count{1} << 32) || (p->stop >= 0) != (remaining != 0)) invalid();
    if (p->source == Source::columns) {
        if (columns != p->raw || facts) invalid();
    } else {
        const bool benefits = p->source == Source::benefits;
        if (columns || (benefits ? facts != 8 : facts > 7)) invalid();
        for (int i = 0; i < p->raw; ++i) {
            if (benefits) p->operations.push_back(Aggregate(number(in, 0, 3)));
            p->columns.emplace_back().read(in, benefits ? TileFields : 4);
        }
    }
    for (int i = p->raw; i < p->width; ++i) p->derived.emplace_back().read(in, i);
    if (number(in, 0, 1)) p->filter.read(in, p->width);
    for (int i = 0; i < tests; ++i) p->tests.emplace_back().read(in, p->width);
    for (int i = 0; i < totals; ++i) p->totals.emplace_back().read(in, p->width);
    for (int i = 0; i < views; ++i) {
        auto &v = p->views.emplace_back();
        v.kind = Kind(number(in, 0, 5));
        v.limit = number(in, 1, 100);
        v.unique = number(in, 0, 1);
        const int dims = number(in, 0, 3);
        const int required = v.kind == Kind::grouped ? 2 : v.kind == Kind::matches ? 0 : 1;
        if (v.kind == Kind::front ? dims < 2 : dims != required) invalid();
        needs_ref |= v.kind != Kind::summary && v.kind != Kind::hist;
        saves_hits |= v.kind == Kind::matches;
        if (i == p->stop && v.kind != Kind::matches) invalid();
        for (int k = 0; k < dims; ++k) {
            int id = number(in, -p->width, p->width);
            if (!id) invalid();
            v.axes.push_back({std::abs(id) - 1, id > 0 ? 1 : -1});
        }
        if (number(in, 0, 1)) v.filter.read(in, p->width);
    }
    if (in >> tag) invalid();
    code = std::move(p);
}

namespace {
// 字段位置与 discovery_metrics.py 的 MAP_FIELDS、TILE_FIELDS 对齐。只读当前终点，绝不补抽随机数。
std::array<double, 4> summary_fields(const Map &m, const Engine &e, int facts) {
    std::array<double, 4> fields{0, 0, double(m.wonders.size()), missing};
    if (facts & 1)
        for (int i = 0; i < m.count(); ++i) fields[1] += m.can_settle(i);
    if (facts & 2) fields[0] = double(singleton_origins(m).size());
    if (facts & 4) {
        const auto geo = geography(e, m, true, false);
        for (const auto &pair : geo.pairs)
            if (std::isnan(fields[3]) || pair[0] < fields[3]) fields[3] = pair[0];
    }
    return fields;
}
std::array<double, TileFields> benefit_fields(const Map &m, const Engine &e, const Benefit &b) {
    std::array<double, TileFields> fields{};
    const int i = b.tile, resource = m.resource[i];
    const auto group = resource_group(resource);
    const auto yields = e.tile_info(i).yields(resource, true);
    fields[m.biome[i]] = 1;
    fields[7 + m.feature[i]] = 1;
    std::copy(yields.begin(), yields.end(), fields.begin() + 17);
    fields[23] = m.elevation[i] == 1;
    fields[24] = fields[23] && (m.feature[i] == 5 || m.feature[i] == 6);
    fields[25] = b.contacts;
    fields[26] = yields[0] + yields[1];
    fields[27] = std::accumulate(yields.begin(), yields.end(), 0);
    fields[28] = std::accumulate(b.bonus.begin(), b.bonus.end(), 0);
    if (group == 'B' || group == 'L') fields[29] = fields[ResourceBase + resource] = 1;
    return fields;
}
} // 匿名命名空间

void Program::collect(Rows &rows, const Map &m, const Engine &e) const {
    const auto &p = *code;
    if (p.source == Source::summary) {
        const auto fields = summary_fields(m, e, p.facts);
        auto &s = rows.samples.emplace_back(Sample{-1, 0});
        for (int i = 0; i < p.raw; ++i) s.values[i] = p.columns[i](fields);
        return;
    }
    const auto geo = geography(e, m, false, true);
    for (const auto &w : geo.wonders) {
        if (w.benefits.empty() || (p.wonder && p.wonder != w.id)) continue;
        auto &s = rows.samples.emplace_back(Sample{w.tile, w.id});
        std::array<double, MaxColumns> corrections{};
        bool first = true;
        for (const auto &b : w.benefits) {
            const auto fields = benefit_fields(m, e, b);
            for (int i = 0; i < p.raw; ++i) {
                double x = p.columns[i](fields);
                auto &value = s.values[i];
                if (std::isnan(x)) {
                    value = missing;
                    continue;
                }
                switch (p.operations[i]) {
                case Aggregate::count:
                    value += x != 0;
                    break;
                case Aggregate::sum: {
                    // 受益区的和还要参与精确比较。保留每步舍入余量，不能将十个 0.1 判断为小于 1。
                    const double next = exact(value + x);
                    corrections[i] +=
                        std::abs(value) >= std::abs(x) ? (value - next) + x : (x - next) + value;
                    value = next;
                    break;
                }
                case Aggregate::maximum:
                    value = first ? x : std::max(value, x);
                    break;
                case Aggregate::minimum:
                    value = first ? x : std::min(value, x);
                    break;
                }
            }
            first = false;
        }
        for (int i = 0; i < p.raw; ++i)
            if (p.operations[i] == Aggregate::sum) s.values[i] = exact(s.values[i] + corrections[i]);
    }
}

namespace {
struct Candidate {
    double score;
    Count seq;
    Sample sample;
    bool better(const Candidate &other) const {
        if (score != other.score) return score > other.score;
        if (seq != other.seq) return seq < other.seq;
        return sample.tile < other.sample.tile;
    }
};
struct Ranking {
    std::vector<Candidate> heap;
    std::optional<Candidate> winner;
    void add(const Candidate &c, int limit) {
        auto cmp = [](const auto &a, const auto &b) { return a.better(b); };
        if (int(heap.size()) < limit)
            heap.push_back(c);
        else {
            if (!c.better(heap.front())) return;
            std::pop_heap(heap.begin(), heap.end(), cmp);
            heap.back() = c;
        }
        std::push_heap(heap.begin(), heap.end(), cmp);
    }
};
using Point = std::array<double, 3>;
struct PeakRow {
    Candidate row;
    Count ties = 1;
};
struct Bucket {
    std::map<double, Ranking> ranks;
    std::map<double, Count> histogram;
    std::map<Point, PeakRow> front;
    std::vector<Candidate> matches;
    Count count = 0, hit_maps = 0;
    double low = 0, high = 0, mean = 0;
    void offer(const Point &p, const Candidate &c) {
        // 先查相同向量，只有确定不被支配时才删除旧点。第三维缺省为 0。
        if (auto it = front.find(p); it != front.end()) {
            ++it->second.ties;
            if (c.better(it->second.row)) it->second.row = c;
            return;
        }
        for (auto it = front.lower_bound(p); it != front.end(); ++it) {
            const auto &q = it->first;
            if (q[1] >= p[1] && q[2] >= p[2]) return;
        }
        for (auto it = front.begin(); it != front.end() && it->first <= p;) {
            const auto &q = it->first;
            if (q[1] <= p[1] && q[2] <= p[2])
                it = front.erase(it);
            else
                ++it;
        }
        front.emplace(p, PeakRow{c});
        if (front.size() > 4096) throw std::invalid_argument("前沿点过多，请缩小统计范围或减少维度");
    }
    void add(const View &v, Count seq, const Sample &s) {
        const auto &row = s.values;
        if (!v.filter.code.empty()) {
            const double ok = v.filter(row);
            if (!ok || std::isnan(ok)) return;
        }
        if (v.kind == Kind::matches) {
            if (matches.empty() || matches.back().seq != seq) ++hit_maps;
            matches.push_back({0, seq, s});
            return;
        }
        const Axis axis = v.axes.back();
        double x = row[axis.index];
        if (std::isnan(x)) return;
        if (v.kind == Kind::summary) {
            if (!count++)
                low = high = mean = x;
            else {
                low = std::min(low, x);
                high = std::max(high, x);
                mean = mean * (double(count - 1) / count) + x / count;
            }
        } else if (v.kind == Kind::hist) {
            ++histogram[x];
            if (histogram.size() > 10000)
                throw std::invalid_argument("分布超过 10000 个不同值，请换用离散指标");
        } else if (v.kind == Kind::front) {
            Point p{};
            int k = 0;
            for (auto [id, d] : v.axes) {
                if (std::isnan(row[id])) return;
                p[k++] = row[id] * d;
            }
            offer(p, {x * axis.direction, seq, s});
        } else {
            const double group = v.kind == Kind::grouped ? row[v.axes.front().index] : 0;
            if (std::isnan(group)) return;
            auto &rank = ranks[group];
            if (ranks.size() > 250) throw std::invalid_argument("分组超过 250 档，请使用离散指标");
            const Candidate candidate{x * axis.direction, seq, s};
            if (!v.unique)
                rank.add(candidate, v.limit);
            else if (!rank.winner || candidate.better(*rank.winner))
                rank.winner = candidate;
        }
    }
};
struct Test {
    Count hits = 0, denom = 0;
    bool hit = false, unknown = false;
};
} // 匿名命名空间

struct Reducer::State {
    const Program::Detail &p;
    Count offset = 0, n = 0, objects = 0, selected = 0, sum_count = 0;
    std::vector<double> sums;
    std::vector<Test> tests;
    std::vector<Bucket> buckets;
    std::vector<std::string> refs;
    explicit State(const Program::Detail &p)
        : p(p), sums(p.totals.size()), tests(p.tests.size()), buckets(p.views.size()) {}
    bool add(const Rows &rows) {
        const auto seq = rows.seq;
        if (!n) offset = seq;
        if (seq != offset + n) throw std::invalid_argument("归约输入的序号不连续");
        ++n;
        objects += rows.samples.size();
        if (!rows.ref.empty()) refs.push_back(rows.ref);
        bool seen = false, filter_unknown = false;
        for (auto &test : tests) test.hit = test.unknown = false;
        for (auto sample : rows.samples) {
            auto &row = sample.values;
            for (int i = 0; i < p.raw; ++i) exact(row[i]);
            for (int i = p.raw; i < p.width; ++i) row[i] = p.derived[i - p.raw](row);
            if (!p.filter.code.empty()) {
                const auto result = p.filter(row);
                if (std::isnan(result)) {
                    filter_unknown = true;
                    continue;
                }
                if (!result) continue;
            }
            seen = true;
            ++selected;
            if (!sums.empty()) {
                std::array<double, MaxTotals> next;
                bool valid = true;
                for (std::size_t i = 0; i < sums.size(); ++i) {
                    next[i] = p.totals[i](row);
                    if (std::isnan(next[i])) {
                        valid = false;
                        break;
                    }
                }
                if (valid) {
                    for (std::size_t i = 0; i < sums.size(); ++i) sums[i] = exact(sums[i] + next[i]);
                    ++sum_count;
                }
            }
            for (std::size_t i = 0; i < tests.size(); ++i) {
                auto &test = tests[i];
                const auto x = p.tests[i](row);
                if (std::isnan(x))
                    test.unknown = true;
                else if (p.denominator == Denominator::objects) {
                    test.hits += x != 0;
                    ++test.denom;
                } else if (x)
                    test.hit = true;
            }
            for (std::size_t i = 0; i < buckets.size(); ++i) buckets[i].add(p.views[i], seq, sample);
        }
        for (std::size_t i = 0; i < buckets.size(); ++i) {
            if (p.views[i].unique)
                for (auto &[_, rank] : buckets[i].ranks)
                    if (rank.winner) {
                        rank.add(*rank.winner, p.views[i].limit);
                        rank.winner.reset();
                    }
        }
        // 有任一真值即可确定本图命中；全是假但混有未知时，不能计入该条件的分母。
        if (p.denominator != Denominator::objects && (seen || p.denominator == Denominator::maps))
            for (auto &test : tests)
                if (test.hit || !(test.unknown || filter_unknown)) {
                    test.hits += test.hit;
                    ++test.denom;
                }
        if (p.stop < 0) return false;
        const auto &hits = buckets[p.stop].matches;
        return !hits.empty() && hits.back().seq == seq;
    }
    void write(std::ostream &out) {
        out << std::setprecision(17) << "{\"offset\":" << offset << ",\"n\":" << n
            << ",\"objects\":" << objects << ",\"selected\":" << selected << ",\"sumCount\":" << sum_count
            << ",\"sums\":[";
        for (std::size_t i = 0; i < sums.size(); ++i) out << (i ? "," : "") << sums[i];
        out << "],\"tests\":[";
        for (std::size_t i = 0; i < tests.size(); ++i)
            out << (i ? "," : "") << '[' << tests[i].hits << ',' << tests[i].denom << ']';
        out << "],\"views\":[";
        std::vector<bool> used(n);
        for (std::size_t i = 0; i < buckets.size(); ++i) {
            auto &b = buckets[i];
            const auto &v = p.views[i];
            out << (i ? ",[" : "[");
            bool first = true;
            auto comma = [&] {
                if (!first) out << ',';
                first = false;
            };
            auto emit = [&](const Candidate &c, Count ties = 0) {
                comma();
                used[c.seq - offset] = true;
                out << '[' << c.seq << ',' << c.sample.tile << ',' << c.sample.wonder << ',' << ties;
                for (int j = 0; j < p.width; ++j) {
                    out << ',';
                    const double x = c.sample.values[j];
                    if (std::isnan(x))
                        out << "null";
                    else
                        out << x;
                }
                out << ']';
            };
            if (v.kind == Kind::hist) {
                for (auto [x, count] : b.histogram) {
                    comma();
                    out << '[' << x << ',' << count << ']';
                }
            } else if (v.kind == Kind::summary) {
                if (b.count) out << b.count << ',' << b.low << ',' << b.high << ',' << b.mean;
            } else if (v.kind == Kind::front) {
                for (auto it = b.front.rbegin(); it != b.front.rend(); ++it)
                    emit(it->second.row, it->second.ties);
            } else if (v.kind == Kind::matches) {
                out << b.hit_maps;
                first = false;
                for (const auto &c : b.matches) emit(c);
            } else {
                auto write_rank = [&](Ranking &r) {
                    std::sort_heap(r.heap.begin(), r.heap.end(),
                                   [](const auto &a, const auto &b) { return a.better(b); });
                    for (const auto &c : r.heap) emit(c);
                };
                if (v.axes.front().direction > 0) {
                    for (auto it = b.ranks.rbegin(); it != b.ranks.rend(); ++it) write_rank(it->second);
                } else
                    for (auto &[_, rank] : b.ranks) write_rank(rank);
            }
            out << ']';
        }
        out << "],\"refs\":{";
        bool first = true;
        for (Count i = 0; i < n; ++i)
            if (used[i]) {
                if (!first) out << ',';
                first = false;
                out << '"' << offset + i << "\":" << refs[i];
            }
        out << "}}\n";
    }
};

Reducer::Reducer(const Program &p) : program(p), remaining(p.remaining) {
}
Reducer::~Reducer() = default;
bool Reducer::append(std::ostream &out, const Rows &rows) {
    if (!state) state = std::make_unique<State>(*program.code);
    const bool stop = state->add(rows) && --remaining == 0;
    if (stop || state->n == Count(program.batch)) flush(out);
    return stop;
}
void Reducer::flush(std::ostream &out) {
    if (state) {
        state->write(out);
        state.reset();
    }
}

void replay(std::istream &in, std::ostream &out) {
    // 每张图一个紧凑的 double 矩阵，首列为格号。投影下标由已验证的历史列定义生成。
    // 输入只在同一主机上的两个进程之间传递，不改变磁盘或远端的格式。
    static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
    const int raw = number(in, 1, MaxColumns);
    if (in.get() != '\n') invalid();
    Program program(in, raw, 0);
    if (program.remaining) invalid();
    Reducer reducer(program);
    Rows rows;
    std::vector<double> buffer;
    for (int m = 0; m < program.batch; ++m) {
        if (!(in >> rows.seq)) invalid();
        const int width = number(in, 1, 1024), stride = number(in, 2, MaxColumns + 1),
                  count = number(in, 0, 65536);
        std::array<int, MaxColumns> projection;
        for (int i = 0; i < raw; ++i) projection[i] = number(in, 1, stride - 1);
        if (in.get() != '\n') invalid();
        buffer.resize(stride * count);
        if (count && !in.read(reinterpret_cast<char *>(buffer.data()),
                              std::streamsize(buffer.size() * sizeof(double))))
            invalid();
        rows.ref = "{\"width\":" + std::to_string(width) + "}";
        rows.samples.clear();
        rows.samples.reserve(count);
        for (int i = 0; i < count; ++i) {
            const auto *row = buffer.data() + i * stride;
            if (!(row[0] >= 0 && row[0] < 65536 && row[0] == std::trunc(row[0]))) invalid();
            auto &sample = rows.samples.emplace_back(Sample{int(row[0]), 0});
            for (int k = 0; k < raw; ++k) sample.values[k] = row[projection[k]];
        }
        reducer.append(out, rows);
    }
    if (in.peek() != std::char_traits<char>::eof()) invalid();
}
} // 命名空间 seedlab::discovery::stats
