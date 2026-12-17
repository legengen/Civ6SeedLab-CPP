#include "rules.hpp"
#include "goods.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace seedlab::cli::rules {
namespace {
using namespace std::literals;
using enum Metric;
struct Operator {
    std::string_view token;
    Op op;
    int precedence;
};
constexpr Operator operators[] = {{"||", Op::either, 1}, {"&&", Op::both, 2}, {"==", Op::eq, 3},
                                  {"!=", Op::ne, 3},     {"<=", Op::le, 4},   {">=", Op::ge, 4},
                                  {"<", Op::lt, 4},      {">", Op::gt, 4},    {"+", Op::add, 5},
                                  {"-", Op::sub, 5},     {"*", Op::mul, 6}};
int ring(std::string_view name) {
    constexpr std::string_view digits[] = {"零", "一", "二", "三", "四", "五",
                                           "六", "七", "八", "九", "十"};
    for (int i = 1; i <= 10; ++i)
        if (name == digits[i]) return i;
    int n = 0;
    auto [end, ec] = std::from_chars(name.data(), name.data() + name.size(), n);
    if (ec != std::errc{} || end != name.data() + name.size() || n < 1 || n > 128)
        throw std::invalid_argument("环数应为 1 至 128，例如 三环、第3环、2至5环");
    return n;
}
Field resolve(const Options &o, std::string_view text) {
    auto error = [&](std::string msg) -> void {
        throw std::invalid_argument("「" + std::string(text) + "」" + msg);
    };
    if (text == "地图宽度") return {width};
    if (text == "地图高度") return {height};
    auto key = text;
    const bool global = key.starts_with("全图.");
    if (global) key.remove_prefix("全图."sv.size());
    int center = -1;
    if (global && key.find('.') != key.npos) error("全图不能指定中心或环数");
    if (auto dot = key.find('.'); dot != key.npos) {
        auto name = key.substr(0, dot);
        if (name == "出生点")
            center = 0;
        else if (name == "主奇观" || name == "第二奇观") {
            center = name == "主奇观" ? o.wonder : o.second;
            if (!center) error("需要先选择" + std::string(name));
        } else {
            for (int i = 6; i <= 45; ++i)
                if (!name.empty() && name == wonder_name(i)) center = i;
        }
        if (center >= 0) key.remove_prefix(dot + 1);
    }
    if (global && (key == "奇观间距" || key == "AI" || key == "淡水" || key.ends_with("距离")))
        error("此项不能使用全图中心");
    auto needs_player = [&] {
        if (!o.with_starts()) error("需要选择领袖或随机文明");
    };
    if (center == 0) needs_player();
    if (text == "城邦数") {
        needs_player();
        return {minors, 0, Stage::start};
    }
    if (center == 0 && (key == "X" || key == "Y")) return {key == "X" ? x : y, 0, Stage::start};
    if (key == "存在") {
        if (center <= 0) error("需要指定奇观名");
        return {exists, center};
    }
    if (key == "奇观间距" && center < 0) {
        if (!o.second) error("需要同时选择主奇观和第二奇观");
        Field f{gap, o.wonder};
        f.id = o.second;
        return f;
    }
    if ((key == "AI" && center < 0) || (key == "淡水" && center <= 0)) {
        needs_player();
        return {key == "AI" ? ai : fresh, 0, Stage::start};
    }
    if (key == "距离" || key == "出生距离" || key == "第二距离" || key == "到主奇观距离" ||
        key == "到第二奇观距离" || key == "最近城邦距离" || key == "最近AI距离") {
        needs_player();
        const auto type = key == "最近城邦距离" ? city : key == "最近AI距离" ? rival : distance;
        if (key == "第二距离" || key == "到第二奇观距离" || key == "到主奇观距离") {
            if (center > 0) error("请使用 出生点.到主奇观距离 或 奇观名.出生距离");
            center = key == "到主奇观距离" ? o.wonder : o.second;
            if (!center) error("需要选择对应的奇观");
        } else if (center < 0)
            center = o.wonder;
        if (center == 0 && (type == distance || text == key)) error("需要选择主奇观或明确指定统计中心");
        return {type, center, Stage::start};
    }
    Field f{land};
    bool scoped = false;
    if (auto dot = key.find('.'); dot != key.npos) {
        auto part = key.substr(0, dot);
        if (!part.ends_with("环")) error("无法识别中心或环数");
        part.remove_suffix("环"sv.size());
        if (part.starts_with("第")) {
            part.remove_prefix("第"sv.size());
            f.from = f.to = ring(part);
        } else if (auto pos = part.find("至"); pos != part.npos) {
            f.from = ring(part.substr(0, pos));
            f.to = ring(part.substr(pos + "至"sv.size()));
            if (f.from > f.to) error("起始环大于结束环");
        } else
            f.to = ring(part);
        scoped = true;
        key.remove_prefix(dot + 1);
    }
    constexpr std::pair<std::string_view, Metric> terrain[] = {
        {"陆地", land},      {"丘陵", hills},         {"森林", woods},
        {"树林", woods},     {"雨林", rain},          {"森林或雨林", forest},
        {"林丘", tree_hill}, {"带树丘陵", tree_hill}, {"草原森林丘陵", grass_forest_hill},
        {"草原", grass},     {"平原", plains},        {"冻土", tundra},
        {"雪地", snow},      {"沙漠", desert}};
    for (auto [name, metric] : terrain)
        if (key == name) {
            if (global) error("全图只支持资源统计");
            f.metric = metric;
            f.center = center >= 0 ? center : o.wonder;
            if (!f.center) {
                if (center < 0) error("需要选择主奇观或写明统计中心");
                f.stage = Stage::start;
            }
            return f;
        }
    f.global = global;
    f.center = global ? 0 : center >= 0 ? center : o.around_start ? 0 : o.wonder;
    if (!global && !f.center && !o.with_starts()) error("请写明统计中心或选择主奇观");
    if (!scoped) {
        f.from = o.from;
        f.to = o.radius;
    }
    auto strip = [&](std::string_view prefix) {
        if (!key.starts_with(prefix)) return false;
        key.remove_prefix(prefix.size());
        return true;
    };
    f.water = o.water;
    if (strip("陆地"))
        f.water = false;
    else if (strip("含水"))
        f.water = true;
    f.layer = o.natural ? Layer::retained : Layer::final;
    if (strip("原始"))
        f.layer = Layer::original;
    else if (strip("天然"))
        f.layer = Layer::retained;
    else if (strip("开局")) {
        needs_player();
        f.layer = Layer::final;
    }
    if (!o.with_starts()) f.layer = Layer::original;
    f.stage = (global || f.center) && f.layer == Layer::original ? Stage::natural : Stage::start;
    if (key == "资源" || key == "资源总数")
        f.metric = goods;
    else if (key == "奢侈" || key == "奢侈资源")
        f.metric = luxury;
    else if (key == "孤品")
        f.metric = singletons;
    else if (key == "可垄断")
        f.metric = monopolies;
    else if (key == "战略资源")
        f.metric = strategic;
    else if (key == "加成资源")
        f.metric = bonus;
    else if (key == "粮食")
        f.metric = food;
    else if (key == "生产力")
        f.metric = production;
    else if (key == "总产出")
        f.metric = yield;
    else {
        f.metric = resource;
        for (int i = 0; i < 54; ++i)
            if (!key.empty() && key == resource_name(i)) f.id = i;
        if (f.id < 0) error("不是有效字段或资源名");
    }
    if (global && (f.metric == food || f.metric == production || f.metric == yield))
        error("全图只支持资源统计");
    return f;
}

// 优先级解析只发生在任务启动时。程序不含用户指针、循环、反射或外部调用。
struct Parser {
    Program &p;
    const Options &options;
    std::string_view input;
    std::size_t offset = 0;
    void spaces() {
        auto n = input.find_first_not_of(" \t\r\n");
        input.remove_prefix(std::min(n, input.size()));
    }
    bool take(std::string_view s) {
        spaces();
        if (!input.starts_with(s)) return false;
        input.remove_prefix(s.size());
        return true;
    }
    int emit(Instruction node) {
        if (p.code.size() - offset >= Program::limit)
            throw std::invalid_argument("每条公式最多 128 条指令");
        p.code.push_back(node);
        return int(p.code.size() - 1);
    }
    void check(int i, bool boolean) {
        if (p.code[i].boolean != boolean)
            throw std::invalid_argument(boolean ? "这里需要条件或比较式" : "这里需要数值");
    }
    int atom(int depth) {
        if (take("(")) {
            int a = parse(1, depth + 1);
            if (!take(")")) throw std::invalid_argument("缺少右括号");
            return a;
        }
        if (input.starts_with('!') || input.starts_with('-')) {
            bool logical = input.front() == '!';
            input.remove_prefix(1);
            int a = parse(7, depth + 1);
            check(a, logical);
            return emit({logical ? Op::logical_not : Op::neg, a, -1, -1, logical});
        }
        // 3环、2至3环也可省略中心，不能把开头的数字当作常量。
        const auto suffix = input.substr(std::min(input.size(), input.find_first_not_of("0123456789")));
        if (!input.empty() && input[0] >= '0' && input[0] <= '9' && !suffix.starts_with("环") &&
            !suffix.starts_with("至")) {
            double x = 0;
            auto [end, ec] =
                std::from_chars(input.data(), input.data() + input.size(), x, std::chars_format::fixed);
            if (ec != std::errc{} || x > 2147483647) throw std::invalid_argument("数字超出范围");
            input.remove_prefix(std::size_t(end - input.data()));
            return emit({Op::number, -1, -1, -1, false, x});
        }
        // 名录中“伊卡-吉尔地下水坑”含半角减号，优先匹配该名称。
        auto rest = input;
        if (rest.starts_with(wonder_name(39))) rest.remove_prefix(wonder_name(39).size());
        auto len =
            input.size() - rest.size() + std::min(rest.size(), rest.find_first_of(" \t\r\n(),!+-*/<>=&|"));
        if (!len) throw std::invalid_argument("缺少字段、数字或左括号");
        auto name = input.substr(0, len);
        input.remove_prefix(len);
        if (take("(")) {
            bool choose = name == "if";
            if (!choose && name != "abs" && name != "min" && name != "max")
                throw std::invalid_argument("只支持 min、max、abs、if 函数");
            int a = parse(1, depth + 1), b = -1, c = -1;
            check(a, choose);
            auto arg = [&] {
                if (!take(",")) throw std::invalid_argument("缺少函数参数或逗号");
                return parse(1, depth + 1);
            };
            if (name != "abs") {
                b = arg();
                if (!choose) check(b, false);
            }
            if (choose) {
                c = arg();
                check(c, p.code[b].boolean);
            }
            if (!take(")")) throw std::invalid_argument("函数参数个数错误或缺少右括号");
            return emit({choose          ? Op::choose
                         : name == "abs" ? Op::abs
                         : name == "min" ? Op::min
                                         : Op::max,
                         a, b, c, choose && p.code[b].boolean});
        }
        if (name == "true" || name == "false")
            return emit({Op::number, -1, -1, -1, true, name == "true" ? 1. : 0.});
        auto field = resolve(options, name);
        auto it = std::find(p.fields.begin(), p.fields.end(), field);
        int index = int(it - p.fields.begin());
        if (it == p.fields.end()) {
            p.fields.push_back(field);
        }
        return emit({Op::field, index, -1, -1, field.metric == exists || field.metric == fresh});
    }
    int parse(int precedence, int depth) {
        if (depth > 32) throw std::invalid_argument("嵌套超过 32 层");
        int a = atom(depth);
        for (;;) {
            spaces();
            auto it = std::find_if(std::begin(operators), std::end(operators),
                                   [&](auto op) { return input.starts_with(op.token); });
            if (it == std::end(operators) || it->precedence < precedence) return a;
            bool logical = it->op == Op::both || it->op == Op::either;
            input.remove_prefix(it->token.size());
            int b = parse(it->precedence + 1, depth + 1);
            check(a, logical);
            check(b, logical);
            a = emit({it->op, a, b, -1, it->precedence <= 4});
        }
    }
    int compile(bool condition) {
        if (input.size() > 2048) throw std::invalid_argument("每条公式最多 2048 字节");
        spaces();
        if (input.empty()) throw std::invalid_argument("公式为空");
        offset = p.code.size();
        int root = parse(1, 0);
        check(root, condition);
        if (!input.empty()) throw std::invalid_argument("无法解析剩余内容「" + std::string(input) + "」");
        return root;
    }
};
} // 匿名命名空间
Program::Program(const Options &o, std::string_view condition, std::string_view points) {
    auto compile = [&](std::string_view s, bool is_filter) {
        try {
            return Parser{*this, o, s}.compile(is_filter);
        } catch (const std::invalid_argument &e) {
            throw std::invalid_argument(std::string(is_filter ? "筛选条件错误，" : "评分公式错误，") +
                                        e.what());
        }
    };
    if (!condition.empty()) filter = compile(condition, true);
    if (!points.empty()) score = compile(points, false);
    improvement_limit = o.max_improvements;
}

Session::Session(const Program &p, const Engine &e, const Map &m) : program(p), engine(e), map(m) {
}
Session::Value Session::measure(const Field &f) const {
    constexpr Value missing{0, State::missing};
    if (f.metric == Metric::width) return {double(map.width)};
    if (f.metric == Metric::height) return {double(map.height)};
    if (f.metric == Metric::minors) return {double(start->minor_starts.size())};
    if (f.metric == Metric::x) return {double(start->player() % map.width)};
    if (f.metric == Metric::y) return {double(start->player() / map.width)};
    auto *w = f.center ? map.find(f.center) : nullptr;
    if (f.metric == Metric::exists) return {w ? 1. : 0.};
    if (f.center && !w) return missing;
    if (f.global || f.metric == Metric::singletons || f.metric == Metric::monopolies) {
        // 全图分母包含水上资源。局部圈数、资源层及改良预算与普通筛选共用实现。
        Options options;
        options.from = f.from;
        options.radius = f.to;
        options.water = f.water;
        options.natural = f.layer == Layer::retained;
        options.luxury_report = true;
        options.max_improvements = program.improvement_limit;
        const int player = !w && !f.global ? start->player() : -1;
        auto counts = cli::measure_layer(
            map, w, options, player, f.layer == Layer::original ? map.resource : start->estimated_resource);
        if (f.metric == Metric::singletons) return {double(counts.singletons)};
        if (f.metric == Metric::monopolies) return {double(counts.monopolies)};
        if (f.metric == Metric::goods) return {double(counts.total)};
        if (f.metric == Metric::luxury) return {double(counts.lux)};
        if (f.metric == Metric::resource) return {double(counts.counts[f.id])};
        int amount = 0;
        for (int id = 0; id < 54; ++id)
            if (resource_group(id) == (f.metric == Metric::strategic ? 'S' : 'B'))
                amount += counts.counts[id];
        return {double(amount)};
    }
    int origin = w ? w->plots[0] : start->player();
    auto dist = [&](int i) {
        int d = map.distance(origin, i);
        if (w)
            for (int j : w->tiles().subspan(1)) d = std::min(d, map.distance(j, i));
        return d;
    };
    if (f.metric == Metric::ai) return {double(start->seats.size() - 1)};
    if (f.metric == Metric::fresh) return {engine.fresh_water(origin) ? 1. : 0.};
    if (f.metric == Metric::distance) return {double(dist(start->player()))};
    if (f.metric == Metric::city || f.metric == Metric::rival || f.metric == Metric::gap) {
        std::span<const int> targets;
        if (f.metric == Metric::gap) {
            const Wonder *second = map.find(f.id);
            if (!second) return missing;
            targets = second->tiles();
        } else
            targets = f.metric == Metric::city ? std::span<const int>(start->minor_starts)
                                               : std::span<const int>(start->seats).subspan(1);
        int best = map.count();
        for (int tile : targets)
            if (tile >= 0) best = std::min(best, dist(tile));
        if (best == map.count()) return missing;
        return {double(best)};
    }
    // 用最近占格定环。围绕第一格取覆盖整个奇观的矩形，跨东西边界时每列仍只访问一次。
    int extent = f.to;
    if (w)
        for (int j : w->tiles()) extent = std::max(extent, f.to + map.distance(origin, j));
    const int width = map.width, cols = std::min(2 * extent + 1, width);
    const int first = (origin % width - extent % width + width) % width;
    int count = 0;
    for (int y = std::max(0, origin / width - extent);
         y <= std::min(map.height - 1, origin / width + extent); ++y) {
        for (int k = 0; k < cols; ++k) {
            int i = y * width + (first + k) % width;
            if (map.wonder[i] || (!map.land[i] && !f.water) || map.elevation[i] == 2 ||
                map.feature[i] == 1 || map.feature[i] == 3)
                continue;
            int d = dist(i);
            if (d < f.from || d > f.to) continue;
            const bool hill = map.elevation[i] == 1, tree = map.feature[i] == 6,
                       jungle = map.feature[i] == 5;
            switch (f.metric) {
            case Metric::land:
                ++count;
                break;
            case Metric::hills:
                count += hill;
                break;
            case Metric::woods:
                count += tree;
                break;
            case Metric::rain:
                count += jungle;
                break;
            case Metric::forest:
                count += tree || jungle;
                break;
            case Metric::tree_hill:
                count += hill && (tree || jungle);
                break;
            case Metric::grass_forest_hill:
                count += hill && tree && map.biome[i] == 2;
                break;
            case Metric::grass:
                count += map.biome[i] == 2;
                break;
            case Metric::plains:
                count += map.biome[i] == 3;
                break;
            case Metric::desert:
                count += map.biome[i] == 4;
                break;
            case Metric::tundra:
                count += map.biome[i] == 5;
                break;
            case Metric::snow:
                count += map.biome[i] == 6;
                break;
            default: {
                int id = f.layer == Layer::original ? map.resource[i] : start->estimated_resource[i];
                if ((f.layer == Layer::retained && id != map.resource[i]) || id == 54) id = -1;
                if (f.metric == Metric::food || f.metric == Metric::production ||
                    f.metric == Metric::yield) {
                    auto [food, prod] = engine.tile_yields(i, id);
                    count += f.metric == Metric::food         ? food
                             : f.metric == Metric::production ? prod
                                                              : food + prod;
                } else if (id >= 0) {
                    char group = resource_group(id);
                    count += f.metric == Metric::goods || (f.metric == Metric::resource && id == f.id) ||
                             (f.metric == Metric::luxury && group == 'L') ||
                             (f.metric == Metric::bonus && group == 'B') ||
                             (f.metric == Metric::strategic && group == 'S');
                }
            }
            }
        }
    }
    return {double(count)};
}

Session::Value Session::evaluate(int index) {
    const auto &op = program.code[index];
    if (op.op == Op::number) return {op.literal};
    if (op.op == Op::field) {
        const auto &field = program.fields[op.a];
        if (stage < field.stage) return {0, State::pending};
        if (!valid[op.a]) {
            cache[op.a] = measure(field);
            valid.set(op.a);
        }
        return cache[op.a];
    }
    auto a = evaluate(op.a);
    if (op.op == Op::either || op.op == Op::both) {
        // 未计算的一侧不能当作假。即便左侧待定，右侧也有机会提前判定整个条件。
        const double decisive = op.op == Op::either ? 1 : 0;
        if (a.state == State::known && a.number == decisive) return a;
        auto b = evaluate(op.b);
        if (b.state == State::known && b.number == decisive) return b;
        if (a.state == State::pending || b.state == State::pending) return {0, State::pending};
        return a.state != State::known ? a : b;
    }
    if (a.state != State::known) return a;
    if (op.op == Op::choose) return evaluate(a.number ? op.b : op.c);
    if (op.op == Op::neg) return {-a.number};
    if (op.op == Op::logical_not) return {double(!a.number)};
    if (op.op == Op::abs) return {std::abs(a.number)};
    auto b = evaluate(op.b);
    if (b.state != State::known) return b;
    double x = a.number, y = b.number;
    auto finite = [](double value) -> Value {
        if (!std::isfinite(value)) throw std::invalid_argument("公式运算超出数值范围");
        return {value};
    };
    switch (op.op) {
    case Op::add:
        return finite(x + y);
    case Op::sub:
        return finite(x - y);
    case Op::mul:
        return finite(x * y);
    case Op::min:
        return {std::min(x, y)};
    case Op::max:
        return {std::max(x, y)};
    case Op::lt:
        return {double(x < y)};
    case Op::le:
        return {double(x <= y)};
    case Op::gt:
        return {double(x > y)};
    case Op::ge:
        return {double(x >= y)};
    case Op::eq:
        return {double(x == y)};
    case Op::ne:
        return {double(x != y)};
    default:
        throw std::logic_error("无效的规则指令");
    }
}
bool Session::permits(Stage next, const StartResult *candidate) {
    stage = next;
    start = candidate;
    if (candidate)
        for (std::size_t i = 0; i < program.fields.size(); ++i)
            if (program.fields[i].stage == Stage::start) valid.reset(i);
    if (program.filter < 0) return true;
    auto result = evaluate(program.filter);
    return result.state == State::pending || (result.state == State::known && result.number != 0);
}
std::optional<double> Session::points() {
    if (program.score < 0) return 0;
    auto result = evaluate(program.score);
    if (result.state != State::known) return std::nullopt;
    if (!std::isfinite(result.number)) throw std::invalid_argument("评分超出数值范围");
    return result.number;
}
} // 命名空间 seedlab::cli::rules
