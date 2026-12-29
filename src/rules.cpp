#include "rules.hpp"
#include "goods.hpp"
#include "metric_limits.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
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
void set_ring(Field &f, std::string_view part) {
    if (!part.ends_with("环")) throw std::invalid_argument("无法识别中心或环数");
    part.remove_suffix("环"sv.size());
    if (part.starts_with("第")) {
        part.remove_prefix("第"sv.size());
        f.from = f.to = ring(part);
    } else if (auto pos = part.find("至"); pos != part.npos) {
        f.from = ring(part.substr(0, pos));
        f.to = ring(part.substr(pos + "至"sv.size()));
        if (f.from > f.to) throw std::invalid_argument("起始环大于结束环");
    } else
        f.to = ring(part);
}
Field resolve(const Options &o, std::string_view text) {
    auto error = [&](std::string msg) -> void {
        throw std::invalid_argument("「" + std::string(text) + "」" + msg);
    };
    if (text == "地图宽度") return {width};
    if (text == "地图高度") return {height};
    auto key = text;
    const bool site = key.starts_with("中心.");
    if (site) {
        if (!o.local_window()) error("需要 搜索对象 = 全部可坐城格 或 全部地块");
        key.remove_prefix("中心."sv.size());
        if (!key.substr(0, key.find('.')).ends_with("环")) error("应写 中心.三环.资源 等范围指标");
    }
    const bool global = key.starts_with("全图.");
    if (global) key.remove_prefix("全图."sv.size());
    int center = -1;
    if (global && key.find('.') != key.npos) error("全图不能指定中心或环数");
    if (auto dot = key.find('.'); !site && dot != key.npos) {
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
        set_ring(f, part);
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
            f.metric = metric;
            if (global) {
                f.global = true;
                return f;
            }
            f.center = site ? -1 : center >= 0 ? center : o.wonder;
            if (site) f.stage = Stage::natural;
            if (!f.center) {
                if (center < 0) error("需要选择主奇观或写明统计中心");
                f.stage = Stage::start;
            }
            return f;
        }
    f.global = global;
    f.center = site ? -1 : global ? 0 : center >= 0 ? center : o.around_start ? 0 : o.wonder;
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
    else if (key == "同种资源最多")
        f.metric = same;
    else if (key == "资源种数")
        f.metric = kinds;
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
        error("请用 地块.求和(格.粮食) 等逐格函数统计全图产出");
    return f;
}

// 组合出发方、通行层和闭境情景。非开局任务不能引用未预测的席位。
std::optional<Property> spatial_property(std::string_view key, bool &boolean) {
    using enum Attribute;
    auto field = [&](Attribute type, bool flag, int arg = 0) -> std::optional<Property> {
        boolean = flag;
        return Property{type, arg, Layer::original, Stage::start};
    };
    if (key == "同陆块") return field(same_island, true);
    if (key == "异大陆") return field(abroad, true);
    if (key == "首都冲突") return field(conflict, true, Spatial::capital);
    if (key == "文明冲突") return field(conflict, true, Spatial::major);
    if (key == "城邦冲突") return field(conflict, true, Spatial::minor);
    auto strip = [&](std::string_view prefix) {
        if (!key.starts_with(prefix)) return false;
        key.remove_prefix(prefix.size());
        return true;
    };
    int flags = 0;
    if (strip("城邦闭境"))
        flags = Spatial::close_minors;
    else if (strip("首都闭境"))
        flags = Spatial::close_capital;
    else if (strip("联合闭境"))
        flags = Spatial::close_minors | Spatial::close_capital;
    if (strip("对手"))
        flags |= Spatial::opponents;
    else if (flags & Spatial::close_capital)
        return {};
    if (strip("陆海"))
        flags |= Spatial::sea;
    else if (!strip("陆路"))
        return {};
    if (key == "步数") return field(steps, false, flags);
    if (key == "可达") return field(reachable, true, flags);
    return {};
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
    int level = 0;
    bool in_wonders = false;
    int tile_property(std::string_view name) {
        const int slot = name.starts_with("中心.") ? 2 : name.starts_with("邻格.") ? 1 : 0;
        if (slot != 2 && slot >= level) throw std::invalid_argument("格或邻格只能在对应的逐格函数内使用");
        name.remove_prefix(slot == 2 ? "中心."sv.size() : slot == 1 ? "邻格."sv.size() : "格."sv.size());
        bool invert = false;
        // 资源名只在比较的右侧作为常量。保留“马”等单独使用时的旧范围语义。
        std::string comparison;
        if (name.ends_with("资源") &&
            (name == "资源" || name == "原始资源" || name == "天然资源" || name == "开局资源")) {
            invert = take("!=");
            if (!invert && !take("==")) throw std::invalid_argument("请写 格.资源 == 马 或 格.有资源");
            spaces();
            auto id = input.substr(0, input.find_first_of(" \t\r\n(),!+-*/<>=&|"));
            input.remove_prefix(id.size());
            bool found = false;
            for (int i = 0; i < 54; ++i) found |= !id.empty() && resource_name(i) == id;
            if (!found) throw std::invalid_argument("资源比较需要名录中的资源名称");
            comparison = std::string(name.substr(0, name.size() - "资源"sv.size())) + std::string(id);
            name = comparison;
        }
        bool boolean = true;
        // 允许按名查询特定奇观，无须 Agent 猜测内部编号。裸写格.奇观仍是布尔量。
        int wonder = 0;
        if (name == "奇观" && ((invert = take("!=")) || take("=="))) {
            for (int id = 6; id <= 45; ++id) {
                auto label = wonder_name(id);
                if (!label.empty() && take(label)) {
                    wonder = id;
                    break;
                }
            }
            if (!wonder) throw std::invalid_argument("奇观比较需要名录中的奇观全名");
        }
        if (name == "奇观次序") {
            if (!in_wonders || slot != 0) throw std::invalid_argument("格.奇观次序仅用于自然奇观集合");
            p.properties.push_back({Attribute::wonder_rank, 0, Layer::original, Stage::start});
            return emit({Op::tile, int(p.properties.size()) - 1, 0, -1, false});
        }
        auto extra = p.opening ? spatial_property(name, boolean) : std::nullopt;
        auto prop = extra ? *extra : property(options, name, boolean);
        if (wonder) prop.arg = wonder;
        if (slot == 2 && p.opening) prop.stage = Stage::start;
        p.properties.push_back(prop);
        auto idx = emit({Op::tile, int(p.properties.size()) - 1, slot, -1, boolean});
        return invert ? emit({Op::logical_not, idx, -1, -1, true}) : idx;
    }
    int reduce(std::string_view name, int depth) {
        const auto split = name.rfind('.');
        auto scope = name.substr(0, split), fn = name.substr(split + 1);
        Area a;
        if (fn == "存在")
            a.kind = Reduce::any;
        else if (fn == "计数")
            a.kind = Reduce::count;
        else if (fn == "求和")
            a.kind = Reduce::sum;
        else if (fn == "最大值")
            a.kind = Reduce::maximum;
        else if (fn == "最小值")
            a.kind = Reduce::minimum;
        else if (fn == "前N求和")
            a.kind = Reduce::top;
        else if (fn == "第N小")
            a.kind = Reduce::nth;
        else if (fn == "去重计数")
            a.kind = Reduce::distinct;
        else
            throw std::invalid_argument("未知的逐格函数「" + std::string(fn) + "」");
        if (!level && (!p.collection || !p.sites) && (scope == "地块" || scope == "全图"))
            a.domain = Domain::tiles;
        if (p.opening && !level) {
            if (scope == "自然奇观") a.domain = Domain::wonders;
            if (scope == "文明") a.domain = Domain::rivals;
            if (scope == "城邦") a.domain = Domain::minors;
            if (scope == "候选") a.domain = Domain::candidates;
            if (scope == "布局") a.domain = Domain::cities;
            if (scope == "分城") a.domain = Domain::colonies;
            if (scope == "覆盖区") a.domain = Domain::coverage;
        }
        if (a.domain == Domain::tiles) {
            a.scope.stage = Stage::natural;
        } else if (a.domain != Domain::ring) {
            if (a.domain != Domain::rivals && a.domain != Domain::minors &&
                a.domain != Domain::wonders && p.candidate < 0)
                throw std::invalid_argument("请先定义分城条件，布局不会默认选择城址");
            a.scope.stage = Stage::start;
        } else if (!scope.ends_with("环")) {
            throw std::invalid_argument("逐格查询需要环数；文明、城邦及布局集合只用于文明开局的外层");
        } else if (level) {
            if (level != 1 || !scope.starts_with("格."))
                throw std::invalid_argument("只允许嵌套一层 格.一环 等邻域");
            a.nested = true;
            set_ring(a.scope, scope.substr("格."sv.size()));
            if (a.scope.to > 3) throw std::invalid_argument("内层邻域最多三环");
        } else if ((p.sites || p.opening) && scope.starts_with("中心.")) {
            a.scope.stage = p.opening ? Stage::start : Stage::natural;
            a.scope.center = -1;
            a.per_site = true;
            set_ring(a.scope, scope.substr("中心."sv.size()));
        } else {
            if (scope.starts_with("格.") || scope.starts_with("邻格."))
                throw std::invalid_argument("外层需要指定奇观或出生点");
            a.scope = resolve(options, std::string(scope) + ".陆地");
        }
        a.scope.water = options.water;
        if (a.kind == Reduce::top || a.kind == Reduce::nth) {
            spaces();
            auto [end, ec] = std::from_chars(input.data(), input.data() + input.size(), a.limit);
            input.remove_prefix(std::size_t(end - input.data()));
            if (ec != std::errc{} || a.limit < 1 || a.limit > 64 || !take(","))
                throw std::invalid_argument("前N求和或第N小需要 1 到 64 的整数及地块数值式");
        }
        auto begin = p.code.size();
        if (!level) in_wonders = a.domain == Domain::wonders;
        ++level;
        a.expr = parse(1, depth + 1);
        const bool predicate = a.kind == Reduce::any || a.kind == Reduce::count;
        check(a.expr, predicate);
        if (!predicate && take(",")) {
            a.where = parse(1, depth + 1);
            check(a.where, true);
        }
        --level;
        if (!level) in_wonders = false;
        if (!take(")")) throw std::invalid_argument("逐格函数参数个数错误或缺少右括号");
        // 编译时合并依赖。查开局资源的表达式不能在天然层读到上一组的席位。
        for (std::size_t j = begin; j < p.code.size(); ++j) {
            auto &ins = p.code[j];
            auto &stage = a.scope.stage;
            if (ins.op == Op::tile) stage = std::max(stage, p.properties[ins.a].stage);
            if (ins.op == Op::field) stage = std::max(stage, p.fields[ins.a].stage);
            if (ins.op == Op::aggregate) stage = std::max(stage, p.areas[ins.a].scope.stage);
            if ((ins.op == Op::tile && ins.b == 2) || (ins.op == Op::field && p.fields[ins.a].center < 0))
                a.per_site = true;
        }
        if (a.domain == Domain::tiles && a.per_site && !p.collection)
            throw std::invalid_argument("全图集合不能逐中心重复计算，请在集合外比较中心，或使用 中心.三环.计数(...)");
        p.areas.push_back(a);
        return emit({Op::aggregate, int(p.areas.size()) - 1, -1, -1, a.kind == Reduce::any});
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
            // 部分 Mac 工具链没有浮点 from_chars。只在编译方案时解析固定小数，禁止指数写法。
            auto n = input.size() - suffix.size();
            if (suffix.starts_with('.')) {
                ++n;
                while (n < input.size() && input[n] >= '0' && input[n] <= '9') ++n;
            }
            std::istringstream number{std::string(input.substr(0, n))};
            number.imbue(std::locale::classic());
            if (!(number >> x) || x > 2147483647) throw std::invalid_argument("数字超出范围");
            input.remove_prefix(n);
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
            if (name.find('.') != name.npos) return reduce(name, depth);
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
        if (name.starts_with("格.") || name.starts_with("邻格.") ||
            ((p.sites || p.opening) && name.starts_with("中心.") && name.find('.') == name.rfind('.')))
            return tile_property(name);
        // 常用简写与显式计数共用同一条编译路径。
        if (name.ends_with(".淡水格") || name.ends_with(".可坐城淡水格") || name.ends_with(".可坐城格")) {
            auto restInput = input;
            input = name.ends_with(".淡水格")     ? "格.淡水)"
                    : name.ends_with(".可坐城格") ? "格.可坐城)"
                                                  : "格.可坐城 && 格.淡水)";
            auto result = reduce(std::string(name.substr(0, name.rfind('.'))) + ".计数", depth);
            input = restInput;
            return result;
        }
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
    int compile(bool condition, bool column = false) {
        if (input.size() > 2048) throw std::invalid_argument("每条公式最多 2048 字节");
        spaces();
        if (input.empty()) throw std::invalid_argument("公式为空");
        offset = p.code.size();
        int root = parse(1, 0);
        // 统计列接受真值（写为 1/0）和数值，保留原先过滤必须为布尔、评分必须为数字的限制。
        if (!column) check(root, condition);
        if (!input.empty()) throw std::invalid_argument("无法解析剩余内容「" + std::string(input) + "」");
        return root;
    }
};
} // 匿名命名空间
Program::Program(const Options &o, std::string_view condition, std::string_view points,
                 std::string_view center_condition)
    : sites(o.local_window()), water(o.water) {
    auto compile = [&](std::string_view s, bool is_filter, const char *label) {
        try {
            return Parser{*this, o, s}.compile(is_filter);
        } catch (const std::invalid_argument &e) {
            throw std::invalid_argument(std::string(label) + "错误，" + e.what());
        }
    };
    if (!center_condition.empty()) center_filter = compile(center_condition, true, "中心条件");
    if (!condition.empty()) filter = compile(condition, true, "筛选条件");
    if (!points.empty()) score = compile(points, false, "评分公式");
    if (fields.size() > site_fields.size()) throw std::invalid_argument("规则方案的独立字段超过上限");
    for (std::size_t i = 0; i < fields.size(); ++i)
        if (fields[i].center < 0) site_fields.set(i);
    improvement_limit = o.max_improvements;
}

Program::Program(const Options &o, bool enumerate, std::string_view condition,
                 std::span<const std::string> columns, const OpeningSpec *spec)
    : sites(enumerate), collection(true), opening(spec != nullptr), water(o.water) {
    if (o.with_starts() != opening || (sites && opening) || columns.empty() ||
        columns.size() > discovery::stats::MaxColumns)
        throw std::invalid_argument("统计对象无效或指标不在 1 至 " +
                                    std::to_string(discovery::stats::MaxColumns) + " 项内");
    if (spec) {
        radius = spec->radius;
        max_colonies = spec->max_colonies;
        // 候选表达式位于逐格上下文，只能继续下钻邻格，禁止自引用布局。
        auto site_rule = [&](std::string_view text, bool predicate) {
            try {
                Parser parser{*this, o, text};
                parser.level = 1;
                return parser.compile(predicate);
            } catch (const std::invalid_argument &err) {
                throw std::invalid_argument(std::string(predicate ? "分城条件：" : "分城优先：") +
                                            err.what());
            }
        };
        if (!spec->condition.empty()) candidate = site_rule(spec->condition, true);
        if (!spec->priority.empty()) priority = site_rule(spec->priority, false);
    }
    try {
        filter = Parser{*this, o, condition}.compile(true);
        for (const auto &expression : columns) {
            const auto begin = code.size();
            const int root = Parser{*this, o, expression}.compile(false, true);
            outputs.push_back(root);
            if (!sites || code[root].op != Op::aggregate) continue;
            const int index = code[root].a;
            auto &a = areas[index];
            if (a.scope.center != -1 || a.scope.to > 4) continue;
            // 仅对无过滤、直接读取当前格产出的整数聚合使用预计算环。任意公式仍走通用路径。
            const auto &expr = code[a.expr];
            if (a.kind != Reduce::nth && a.kind != Reduce::distinct && a.where < 0 && expr.op == Op::tile &&
                expr.b == 0 && properties[expr.a].type == Attribute::yield) {
                const auto &prop = properties[expr.a];
                auto slot = std::find_if(ring_yields.begin(), ring_yields.end(), [&](int id) {
                    const auto &old = properties[id];
                    return old.arg == prop.arg && old.visible == prop.visible && old.layer == prop.layer;
                });
                a.yield_slot = int(slot - ring_yields.begin());
                if (slot == ring_yields.end()) ring_yields.push_back(expr.a);
                continue;
            }
            if (a.kind != Reduce::count) continue;
            // 引用中心的谓词不能跨城址缓存。复杂查询仍走通用路径。
            if (std::any_of(code.begin() + begin, code.end(), [](const auto &op) {
                    return op.op == Op::tile && op.b == 2;
                })) continue;
            const auto length = [](int radius) { return 3 * radius * (radius + 1); };
            ring_counts.push_back({index, length(a.scope.from - 1), length(a.scope.to)});
        }
    } catch (const std::invalid_argument &err) {
        const auto label = filter < 0 ? std::string("对象条件") : "第" + std::to_string(outputs.size() + 1) + "项指标";
        throw std::invalid_argument(label + "：" + err.what());
    }
    if (fields.size() > 2 * limit) throw std::invalid_argument("统计方案的独立字段超过上限");
}

Session::Session(const Program &p, const Engine &e, const Map &m)
    : program(p), engine(e), map(m), aggregates(p.areas.size()),
      tile_counts(p.ring_counts.size() * m.count(), -1),
      tile_yields(p.ring_yields.size() * m.count(), -1) {
}
Session::Value Session::measure(const Field &f) {
    constexpr Value missing{0, State::missing};
    if (f.metric == Metric::width) return {double(map.width)};
    if (f.metric == Metric::height) return {double(map.height)};
    if (f.metric == Metric::minors) return {double(start->minor_starts.size())};
    if (f.metric == Metric::x) return {double(start->player() % map.width)};
    if (f.metric == Metric::y) return {double(start->player() / map.width)};
    auto *w = f.center > 0 ? map.find(f.center) : nullptr;
    if (f.metric == Metric::exists) return {w ? 1. : 0.};
    if (f.center > 0 && !w) return missing;
    const int site = f.center < 0 ? cursors[2].tile : -1;
    const bool global_terrain = f.global && f.metric >= Metric::land && f.metric <= Metric::desert;
    if ((f.global && !global_terrain) || f.metric == Metric::singletons || f.metric == Metric::monopolies ||
        f.metric == Metric::same || f.metric == Metric::kinds) {
        // 全图分母包含水上资源。局部圈数、资源层及改良预算与普通筛选共用实现。
        Options options;
        options.from = f.from;
        options.radius = f.to;
        options.water = f.water;
        options.natural = f.layer == Layer::retained;
        options.luxury_report = true;
        options.max_improvements = program.improvement_limit;
        const int center = site >= 0 ? site : !w && !f.global ? start->player() : -1;
        auto counts =
            site >= 0 && f.to <= 4
                ? cli::measure_window(map, engine.neighborhoods()[site], options, resource_totals(false))
                : cli::measure_layer(map, w, options, center,
                                     f.layer == Layer::original ? map.resource : start->estimated_resource);
        if (f.metric == Metric::same) return {double(counts.counts[counts.most_common()])};
        if (f.metric == Metric::kinds)
            return {double(
                std::count_if(counts.counts.begin(), counts.counts.end(), [](int n) { return n > 0; }))};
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
    int origin = w ? w->plots[0] : site >= 0 ? site : global_terrain ? -1 : start->player();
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
    int count = 0;
    auto eligible = [&](int i) {
        return (map.land[i] || f.water) && !map.wonder[i] && map.elevation[i] != 2 &&
               map.feature[i] != 1 && map.feature[i] != 3;
    };
    auto visit = [&](int i) {
        const bool hill = map.elevation[i] == 1, tree = map.feature[i] == 6, jungle = map.feature[i] == 5;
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
            if (f.metric == Metric::food || f.metric == Metric::production || f.metric == Metric::yield) {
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
    };
    if (global_terrain) {
        // 全图地形是原始陆格计数，不套用邻域对奇观、山脉等地块的排除规则。
        for (int i = 0; i < map.count(); ++i)
            if (map.land[i]) visit(i);
    } else if (site >= 0 && f.to <= 4) {
        const auto &ring = engine.neighborhoods()[site];
        const int end = 3 * f.to * (f.to + 1);
        for (int k = 3 * (f.from - 1) * f.from; k < end; ++k)
            if (ring[k] < map.count() && eligible(ring[k])) visit(ring[k]);
    } else {
        // 多格奇观取最近占格；大半径也只访问每列一次。
        int extent = f.to;
        if (w)
            for (int j : w->tiles()) extent = std::max(extent, f.to + map.distance(origin, j));
        const int width = map.width, cols = std::min(2 * extent + 1, width);
        const int first = (origin % width - extent % width + width) % width;
        for (int y = std::max(0, origin / width - extent);
             y <= std::min(map.height - 1, origin / width + extent); ++y) {
            for (int k = 0; k < cols; ++k) {
                int i = y * width + (first + k) % width;
                if (!eligible(i)) continue;
                int d = dist(i);
                if (d >= f.from && d <= f.to) visit(i);
            }
        }
    }
    return {double(count)};
}

Session::Value Session::evaluate(int index) {
    const auto &op = program.code[index];
    if (op.op == Op::number) return {op.literal};
    if (op.op == Op::tile) {
        const auto &prop = program.properties[op.a];
        if (stage < prop.stage) return {0, State::pending};
        return attribute(cursors[op.b], prop);
    }
    if (op.op == Op::aggregate) {
        const auto &area = program.areas[op.a];
        if (stage < area.scope.stage) return {0, State::pending};
        if (area.nested) return aggregate(area, nullptr);
        auto &result = aggregates[op.a];
        if (!result.valid) {
            result.tiles.clear();
            result.value = area.yield_slot >= 0
                               ? yield_ring(area)
                               : aggregate(area, !program.sites && program.outputs.empty() ? &result.tiles : nullptr);
            result.valid = true;
        }
        if (result.value.state == State::known && !result.tiles.empty() &&
            (selected < 0 || (area.kind != Reduce::count && area.kind != Reduce::any &&
                              (program.areas[selected].kind == Reduce::count ||
                               program.areas[selected].kind == Reduce::any))))
            selected = op.a;
        return result.value;
    }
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
    selected = -1;
    if (candidate) {
        frequencies[1].clear();
        for (std::size_t i = 0; i < aggregates.size(); ++i)
            if (program.areas[i].scope.stage == Stage::start) aggregates[i].valid = false;
        for (std::size_t i = 0; i < program.fields.size(); ++i)
            if (program.fields[i].stage == Stage::start) valid.reset(i);
    }
    if (program.filter < 0) return true;
    auto result = evaluate(program.filter);
    return result.state == State::pending || (result.state == State::known && result.number != 0);
}
bool Session::select_opening(const StartResult &s) {
    if (s.player() < 0) return false;
    cursors[2] = {s.player(), {}};
    ranked_wonders.clear();
    spatial = std::make_shared<Spatial>(map, engine.neighborhoods(), s);
    return permits(Stage::start, &s);
}

Spatial &Session::layout() {
    if (!spatial) throw std::logic_error("尚未选定有效的文明开局");
    auto &space = *spatial;
    if (!space.planned && program.candidate >= 0 && space.valid_capital()) {
        std::vector<std::pair<double, int>> order;
        for (int i = 0; i < map.count(); ++i) {
            if (!map.can_settle(i) || space.conflicts(i)) continue;
            cursors[0] = {i, {}};
            auto pass = evaluate(program.candidate);
            if (pass.state != State::known || !pass.number) continue;
            auto priority = program.priority < 0 ? Value{0} : evaluate(program.priority);
            if (priority.state == State::known) order.emplace_back(-priority.number, i);
        }
        space.pack(order, program.max_colonies);
    }
    return space;
}

bool Session::select_object(int tile) {
    cursors[2] = {tile, {}};
    // 统计列有预计算环，沿用逐次失效。正式规则保留与中心无关的全图、奇观聚合。
    valid &= ~program.site_fields;
    for (std::size_t i = 0; i < aggregates.size(); ++i)
        if (program.collection || program.areas[i].per_site) aggregates[i].valid = false;
    if (program.center_filter >= 0) {
        stage = Stage::natural;
        const auto test = evaluate(program.center_filter);
        if (test.state != State::known || !test.number) return false;
    }
    if (!permits(Stage::natural)) return false;
    if (!program.ring_counts.empty()) count_rings(tile);
    return true;
}

std::vector<SiteHit> Session::rank_sites(const Options &o) {
    // 地图已生成至天然层。跳过文明、城邦和补放；同分时格号小的优先。
    std::vector<SiteHit> hits;
    for (int i = 0; i < map.count(); ++i) {
        if ((!o.water && !map.land[i]) || (o.window == WindowCenter::settle && !map.can_settle(i)))
            continue;
        if (!select_object(i)) continue;
        const auto score = points();
        if (!score) continue;
        if (o.site_keep == 1 && !hits.empty()) {
            if (*score > hits.front().score) hits.front() = {i, *score};
        } else {
            hits.push_back({i, *score});
        }
    }
    if (hits.size() < 2) return hits;
    auto better = [](const SiteHit &a, const SiteHit &b) {
        return a.score != b.score ? a.score > b.score : a.tile < b.tile;
    };
    const auto limit = o.site_keep ? std::min(hits.size(), std::size_t(o.site_keep)) : hits.size();
    if (o.site_spacing <= 1) {
        std::partial_sort(hits.begin(), hits.begin() + limit, hits.end(), better);
        hits.resize(limit);
        return hits;
    }
    // 必须先按分数排全体，再按六角距离去重，不能先截取前 K 导致漏掉其他区域。
    std::sort(hits.begin(), hits.end(), better);
    std::size_t kept = 0;
    for (const auto candidate : hits) {
        if (std::any_of(hits.begin(), hits.begin() + kept, [&](const SiteHit &chosen) {
                return map.distance(candidate.tile, chosen.tile) < o.site_spacing;
            }))
            continue;
        hits[kept++] = candidate;
        if (kept == limit) break;
    }
    hits.resize(kept);
    return hits;
}
std::optional<double> Session::column(int root) {
    auto value = evaluate(root);
    return value.state == State::known ? std::optional<double>(value.number) : std::nullopt;
}
std::optional<double> Session::points() {
    if (program.score < 0) return 0;
    const int filter_tile = selected;
    selected = -1;
    auto result = evaluate(program.score);
    if (selected < 0) selected = filter_tile;
    if (result.state != State::known) return std::nullopt;
    if (!std::isfinite(result.number)) throw std::invalid_argument("评分超出数值范围");
    return result.number;
}
} // 命名空间 seedlab::cli::rules
