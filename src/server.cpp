#include "preview_tiles.hpp"
#include "atlas.hpp"
#include "cli.hpp"
#include "tasks.hpp"
#include "recipe.hpp"
#include "goods.hpp"
#include "web_page.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cctype>
#include <climits>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <crt_externs.h>
#include <spawn.h>
#include <sys/wait.h>
#endif
#endif

namespace seedlab::cli {
namespace {
using Clock = std::chrono::steady_clock;
#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket invalid_socket = INVALID_SOCKET;
void close_socket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket invalid_socket = -1;
void close_socket(Socket s) { close(s); }
#endif
constexpr std::size_t max_request = 1 << 20;
#ifdef _WIN32
struct Runtime {
    Runtime() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("无法初始化本机网络服务");
    }
    ~Runtime() { WSACleanup(); }
};
#elif defined(__APPLE__)
// 只在监听成功后调用系统浏览器。不经过 shell，也不把监听端口和任务库传给子进程。
bool open_url(std::string &url) {
    posix_spawnattr_t attr;
    if (posix_spawnattr_init(&attr) != 0) return false;
    char program[] = "/usr/bin/open";
    char *args[]{program, url.data(), nullptr};
    pid_t pid{};
    const bool launched = posix_spawnattr_setflags(&attr, POSIX_SPAWN_CLOEXEC_DEFAULT) == 0 &&
                          posix_spawn(&pid, program, nullptr, &attr, args, *_NSGetEnviron()) == 0;
    posix_spawnattr_destroy(&attr);
    if (!launched) return false;
    int status{};
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif
struct Request {
    std::string method, target, body, host, origin;
};
std::string lower(std::string value) {
    for (char &c : value) c = char(std::tolower(static_cast<unsigned char>(c)));
    return value;
}
std::string decode(std::string_view value) {
    std::string out;
    out.reserve(value.size());
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '+') out.push_back(' ');
        else if (value[i] == '%') {
            if (i + 2 >= value.size()) throw std::invalid_argument("表单编码不完整");
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                c = char(std::tolower(static_cast<unsigned char>(c)));
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                return -1;
            };
            int a = hex(value[i + 1]), b = hex(value[i + 2]);
            if (a < 0 || b < 0) throw std::invalid_argument("表单编码无效");
            out.push_back(char((a << 4) | b));
            i += 2;
        } else out.push_back(value[i]);
    }
    return out;
}
std::map<std::string, std::string> form_values(std::string_view text) {
    std::map<std::string, std::string> values;
    while (!text.empty()) {
        auto end = text.find('&');
        auto part = text.substr(0, end);
        auto equal = part.find('=');
        auto key = decode(part.substr(0, equal));
        auto value = equal == part.npos ? std::string{} : decode(part.substr(equal + 1));
        if (!values.emplace(std::move(key), std::move(value)).second)
            throw std::invalid_argument("表单字段重复");
        if (end == text.npos) break;
        text.remove_prefix(end + 1);
    }
    return values;
}
std::string json(std::string_view text) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += hex[c >> 4];
                    out += hex[c & 15];
                } else out.push_back(char(c));
        }
    }
    out.push_back('"');
    return out;
}
std::string json_error(std::string_view message) { return "{\"error\":" + json(message) + "}"; }
bool send_all(Socket socket, std::string_view data) {
    while (!data.empty()) {
#ifdef _WIN32
        int sent = send(socket, data.data(), int(std::min<std::size_t>(data.size(), INT_MAX)), 0);
#else
        auto sent = send(socket, data.data(), data.size(), MSG_NOSIGNAL);
#endif
        if (sent <= 0) return false;
        data.remove_prefix(std::size_t(sent));
    }
    return true;
}
void respond(Socket socket, int code, std::string_view type, std::string_view body,
             std::string_view extra = {}) {
    std::string reason = code == 200 ? "OK" : code == 202 ? "Accepted" :
                         code == 400 ? "Bad Request" : code == 404 ? "Not Found" :
                         code == 409 ? "Conflict" : code == 500 ? "Internal Server Error" : "Error";
    std::ostringstream head;
    head << "HTTP/1.1 " << code << ' ' << reason << "\r\nContent-Type: " << type
         << "\r\nContent-Length: " << body.size() << "\r\nCache-Control: no-store"
         << "\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n" << extra << "\r\n";
    send_all(socket, head.str());
    send_all(socket, body);
}
bool receive_request(Socket socket, Request &request) {
    std::string data;
    std::array<char, 8192> buffer{};
    std::size_t header_end = std::string::npos, content_length = 0;
    while (data.size() <= max_request) {
        if (header_end != std::string::npos && data.size() >= header_end + 4 + content_length) break;
        auto got = recv(socket, buffer.data(), int(buffer.size()), 0);
        if (got <= 0) return false;
        data.append(buffer.data(), std::size_t(got));
        if (header_end == std::string::npos) {
            header_end = data.find("\r\n\r\n");
            if (header_end != std::string::npos) {
                if (header_end > 16384) return false;
                auto first_end = data.find("\r\n");
                if (first_end == std::string::npos) return false;
                std::istringstream first(data.substr(0, first_end));
                std::string version;
                if (!(first >> request.method >> request.target >> version) ||
                    !version.starts_with("HTTP/1."))
                    return false;
                std::size_t cursor = first_end + 2;
                while (cursor < header_end) {
                    auto end = data.find("\r\n", cursor);
                    if (end == std::string::npos || end > header_end) break;
                    auto line = std::string_view(data).substr(cursor, end - cursor);
                    auto colon = line.find(':');
                    if (colon == line.npos) return false;
                    const auto name = lower(std::string(line.substr(0, colon)));
                    auto value = line.substr(colon + 1);
                    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                        value.remove_prefix(1);
                    if (name == "host") request.host = value;
                    if (name == "origin") request.origin = value;
                    if (name == "content-length") {
                        std::size_t parsed = 0;
                        auto [last, error] =
                            std::from_chars(value.data(), value.data() + value.size(), parsed);
                        if (error != std::errc{} || last != value.data() + value.size()) return false;
                        content_length = parsed;
                    }
                    cursor = end + 2;
                }
                if (content_length > max_request - header_end - 4) return false;
            }
        }
    }
    if (header_end == std::string::npos || data.size() < header_end + 4 + content_length) return false;
    request.body.assign(data, header_end + 4, content_length);
    return true;
}
using Values = std::map<std::string, std::string>;
Options scan_values(Values values, bool preview = false) {
    std::vector<std::string> args{"seedlab", "scan"};
    const bool has_leader =
        values.contains("leaders") || (values.contains("leader") && !values.at("leader").empty());
    constexpr std::pair<std::string_view, std::string_view> fields[] = {
        {"first", "--first"},
        {"count", "--count"},
        {"threads", "--threads"},
        {"seed-list", "--seed-list"},
        {"map", "--map"},
        {"size", "--size"},
        {"temperature", "--temperature"},
        {"age", "--age"},
        {"rainfall", "--rainfall"},
        {"sea", "--sea"},
        {"resources", "--resources"},
        {"start", "--start"},
        {"ley", "--ley"},
        {"leader", "--leader"},
        {"game", "--game"},
        {"ai", "--ai"},
        {"minors", "--minors"},
        {"exclude-wonders", "--exclude-wonders"},
        {"exclude-city-states", "--exclude-city-states"},
        {"wonder", "--wonder"},
        {"second", "--second"},
        {"max-gap", "--max-gap"},
        {"hills", "--hills"},
        {"forest", "--forest"},
        {"both", "--both"},
        {"from", "--from"},
        {"radius", "--radius"},
        {"lux", "--lux"},
        {"horses", "--horses"},
        {"cluster-singletons", "--cluster-singletons"},
        {"cluster-radius", "--cluster-radius"},
        {"continent-singletons", "--continent-singletons"},
        {"min-continents", "--min-continents"},
        {"singletons", "--singletons"},
        {"monopolies", "--monopolies"},
        {"monopoly-resource", "--monopoly-resource"},
        {"report-luxury", "--report-luxury"},
        {"max-improvements", "--max-improvements"},
        {"report", "--report"},
        {"min-res", "--min-res"},
        {"same-resource", "--same-resource"},
        {"checks", "--checks"},
        {"hemisphere", "--hemisphere"},
        {"center-plot", "--center-plot"},
        {"resource", "--resource"},
        {"min", "--min"},
        {"targets", "--targets"},
        {"max-distance", "--max-distance"},
        {"second-distance", "--second-distance"},
        {"min-city-gap", "--min-city-gap"},
        {"around", "--around"},
        {"games", "--games"},
        {"leaders", "--leaders"},
        {"prefer", "--prefer"},
        {"keep", "--keep"},
        {"ai-list", "--ai-list"},
        {"minor-list", "--minor-list"},
        {"resource-list", "--resource-list"},
        {"start-list", "--start-list"},
        {"ley-list", "--ley-list"},
        {"pre-min-res", "--pre-min-res"},
        {"pre-lux", "--pre-lux"},
        {"pre-singletons", "--pre-singletons"},
        {"pre-monopolies", "--pre-monopolies"}};
    for (auto [key, flag] : fields) {
        auto it = values.find(std::string(key));
        if (!has_leader && (key == "game" || key == "ai" || key == "minors")) {
            if (it != values.end()) values.erase(it);
            continue;
        }
        if (it != values.end() && !it->second.empty()) {
            args.emplace_back(flag);
            args.push_back(it->second);
            values.erase(it);
        }
    }
    for (auto [key, flag] : {std::pair<std::string_view, std::string_view>{"flex", "--flex"},
                             {"natural", "--natural"}, {"water", "--water"}, {"lock-player", "--lock-player"}}) {
        auto it = values.find(std::string(key));
        if (it != values.end()) {
            if (it->second == "1" || it->second == "true" || it->second == "on") args.emplace_back(flag);
            values.erase(it);
        }
    }
    if (!values.empty()) throw std::invalid_argument("未知表单字段：" + values.begin()->first);
    auto options = parse_scan_options(args, preview);
    if (options.seeds.size() > 10000) throw std::invalid_argument("网页种子清单最多 10000 张");
    return options;
}
Options scan_from_form(std::string_view body, bool preview = false) {
    return scan_values(form_values(body), preview);
}
// 生成参数只能写在外层。组内参数复用普通筛选的解析和校验，不能暗中换图或发起反查。
Options manual_options(std::string_view body) {
    auto values = form_values(body);
    if (!values.contains("scheme1")) return scan_values(std::move(values));
    constexpr std::string_view shared[] = {"first", "count", "seed-list", "threads", "map", "size", "temperature",
        "age", "sea", "rainfall", "resources", "start", "ley", "exclude-wonders"};
    Values common;
    for (auto key : shared) {
        auto node = values.extract(std::string(key));
        if (!node.empty()) common.insert(std::move(node));
    }
    Options result;
    for (int i = 1; !values.empty(); ++i) {
        if (i > 16) throw std::invalid_argument("每次最多同时筛选 16 个方案");
        auto node = values.extract("scheme" + std::to_string(i));
        if (node.empty()) throw std::invalid_argument("方案编号必须连续，筛选条件需写入组内：" + values.begin()->first);
        auto scheme = form_values(node.mapped());
        auto name = scheme["name"];
        scheme.erase("name");
        if (name.empty() || name.size() > 96 || name.front() == ' ' || name.back() == ' ' ||
            name.find_first_of("=+-@") == 0 || name.find_first_of(",\"|") != name.npos ||
            std::ranges::any_of(name, [](unsigned char c) {return c < 32;}))
            throw std::invalid_argument("请检查方案 " + std::to_string(i) + " 的名称，不能含逗号、双引号、竖线或以公式开头");
        for (const auto &other : result.schemes)
            if (other.name == name) throw std::invalid_argument("方案名称重复：" + name);
        if (scheme.empty() || scheme.size() > 8) throw std::invalid_argument(name + " 需要 1 到 8 组条件");
        auto &item = result.schemes.emplace_back(Scheme{name, {}});
        for (int j = 1; !scheme.empty(); ++j) {
            auto group = scheme.extract("group" + std::to_string(j));
            if (group.empty()) throw std::invalid_argument(name + " 的条件组编号必须从 1 开始连续排列");
            try {
                auto params = form_values(group.mapped());
                for (const auto &[key, value] : params)
                    if (std::ranges::find(shared, key) != std::end(shared))
                        throw std::invalid_argument("不可覆盖共享地图设置：" + key);
                if (!params.contains("leader") && !params.contains("report")) params["report"] = "auto";
                params.insert(common.begin(), common.end());
                auto o = scan_values(std::move(params));
                if (o.plan.games || !o.targets.empty()) throw std::invalid_argument("请在查出生点页反查");
                const auto &size = map_size(o.config.size);
                if (o.with_starts() && (o.start.ai > size.max_ai || o.start.minors > size.max_minors))
                    throw std::invalid_argument("AI 或城邦数超过共享地图尺寸上限，请调整人数或地图尺寸");
                if (!result.count) {
                    result.config = o.config;
                    result.threads = o.threads;
                    result.count = o.count;
                    result.first = o.first;
                    result.seeds = std::move(o.seeds);
                    if (!result.seeds.empty() && std::set(result.seeds.begin(), result.seeds.end()).size() != result.seeds.size())
                        throw std::invalid_argument("多方案种子清单中有重复地图，请先去重");
                    // 其余组不再重复解析一万张种子的清单。
                    if (common.erase("seed-list")) common["count"] = std::to_string(result.count);
                }
                item.groups.push_back(std::move(o));
            } catch (const std::invalid_argument &e) {
                throw std::invalid_argument(name + " · 条件组 " + std::to_string(j) + "：" + e.what());
            }
        }
    }
    return result;
}
void write_city(std::ostream &out, const CityState &city, int tile = -1) {
    out << "{\"key\":" << json(city.key) << ",\"name\":" << json(city.name)
        << ",\"category\":" << json(city.category);
    if (tile >= 0) out << ",\"tile\":" << tile;
    out << '}';
}
void write_cities(std::ostream &out, const Engine &engine, const StartResult &s, const Options &o) {
    out << '[';
    // 只为完整开局推断身份，选址不足时不能把部分名单和坐标拼接。
    if (o.with_starts() && int(s.minor_starts.size()) == o.start.minors) {
        const auto cities = engine.predict_cities(s, o.excluded_cities);
        for (std::size_t i = 0; i < cities.seats.size(); ++i) {
            if (i) out << ',';
            write_city(out, cities.roster[i], cities.seats[i]);
        }
    }
    out << ']';
}
// 网页和命令行共用引擎名录。略过编号空位及不能单独筛选的地脉。
std::string catalog_json(unsigned short discovery_port) {
    std::ostringstream out;
    out << "{\"discoveryPort\":" << discovery_port << ",\"maps\":[";
    bool first = true;
    for (const auto &map : map_scripts()) {
        if (!first) out << ',';
        out << "{\"key\":" << json(map.key) << ",\"name\":" << json(map.name) << '}';
        first = false;
    }
    out << "],\"sizes\":[";
    first = true;
    for (const auto &s : map_sizes()) {
        if (!first) out << ',';
        out << "{\"id\":" << s.id << ",\"name\":" << json(s.name) << ",\"width\":" << s.width
            << ",\"height\":" << s.height << ",\"ai\":" << s.ai << ",\"maxAI\":" << s.max_ai
            << ",\"minors\":" << s.minors << ",\"maxMinors\":" << s.max_minors << '}';
        first = false;
    }
    out << "],\"leaders\":[";
    first = true;
    for (const auto &leader : leader_pool()) {
        if (!first) out << ',';
        out << "{\"key\":" << json(leader.key) << ",\"name\":" << json(leader.name)
            << ",\"civilization\":" << json(leader.civilization_name) << '}';
        first = false;
    }
    out << "],\"cityStates\":[";
    first = true;
    for (const auto &city : city_state_pool()) {
        if (!first) out << ',';
        write_city(out, city);
        first = false;
    }
    out << "],\"wonders\":[";
    first = true;
    for (int id = 6; id <= 45; ++id) {
        auto name = wonder_name(id);
        if (name.empty()) continue;
        if (!first) out << ',';
        out << "{\"id\":" << id << ",\"name\":" << json(name) << '}';
        first = false;
    }
    out << "],\"resources\":[";
    first = true;
    for (int id = 0; id <= 53; ++id) {
        auto name = resource_name(id);
        if (name.empty()) continue;
        if (!first) out << ',';
        out << "{\"id\":" << id << ",\"name\":" << json(name) << ",\"group\":\"" << resource_group(id) << "\"}";
        first = false;
    }
    out << "]}";
    return out.str();
}
// 查看结果时按需重建单张地图。独立引擎不占用扫描线程的地图或随机流。
std::string preview_json(Options o, bool atlas, bool detail) {
    Engine engine(o.config);
    engine.generate(o.first);
    const auto &map = engine.populate();
    StartResult starts;
    if (o.with_starts()) {
        starts = engine.predict_starts(o.start);
        if (starts.overlapping_starts)
            throw std::invalid_argument("城邦回退与主文明同格，请调整人数或种子");
        if (starts.player() < 0) throw std::invalid_argument("本图无法分配玩家出生点");
    }
    // 复用筛选时的口径，预览隐藏补放时仍保留真实全图分母。
    const auto *wonder = o.wonder && !o.around_start ? map.find(o.wonder) : nullptr;
    if (o.wonder && !o.around_start && !wonder) throw std::invalid_argument("地图没有指定主奇观");
    o.luxury_report = true;
    std::vector<int> counted;
    const auto goods = measure_layer(map, o.preview_center < 0 ? wonder : nullptr, o,
                                     o.preview_center < 0 ? starts.player() : o.preview_center,
                                     starts.estimated_resource.empty() ? map.resource : starts.estimated_resource,
                                     atlas && !o.whole_map() ? &counted : nullptr);
    // 切换明细范围不启动扫描，也不发送数千个格子的底图。
    if (detail) {
        return "{\"total\":" + std::to_string(goods.total) + ",\"lux\":" + std::to_string(goods.lux) +
               ",\"text\":" + json(goods.text()) + "}";
    }
    std::ostringstream out;
    out << "{\"map\":" << json(map_info(map.script).key)
        << ",\"wrapX\":" << (wraps_x(map.script) ? "true" : "false") << ",\"width\":" << map.width
        << ",\"height\":" << map.height << ",\"player\":" << starts.player() << ",\"opponents\":[";
    for (std::size_t i = 1; i < starts.seats.size(); ++i) {
        if (i > 1) out << ',';
        out << "{\"tile\":" << starts.seats[i] << ",\"civilization\":" << json(starts.leaders[i].civilization_name)
            << ",\"leader\":" << json(starts.leaders[i].name) << '}';
    }
    out << "],\"cities\":[";
    for (std::size_t i = 0; i < starts.minor_starts.size(); ++i) {
        if (i) out << ',';
        out << starts.minor_starts[i];
    }
    out << "],\"cityStates\":";
    write_cities(out, engine, starts, o);
    // 统计开局复现与缩略图共用本次预测和资源层，不再另外启动查询或重复生成地图。
    if (o.with_starts() && o.around_start && o.preview_center < 0 && !atlas) {
        const auto &leader = starts.leaders.front();
        const bool fallback = std::ranges::find(starts.major_fallback, starts.player()) != starts.major_fallback.end();
        out << ",\"opening\":{\"seed\":" << o.first << ",\"game\":" << o.start.game_seed
            << ",\"leader\":" << json(o.start.leader == "RANDOM" ? "RANDOM" : leader.key)
            << ",\"name\":" << json(leader.name) << ",\"civilization\":" << json(leader.civilization_name)
            << ",\"ai\":" << o.start.ai << ",\"minors\":" << o.start.minors << ",\"fallback\":" << fallback
            << ",\"total\":" << goods.total << ",\"lux\":" << goods.lux << ",\"horses\":" << goods.horses
            << ",\"detail\":" << json(goods.text()) << '}';
    }
    out << ",\"luxuries\":[";
    bool first = true;
    for (int id = 0; id < int(goods.luxury.size()); ++id) {
        const auto &r = goods.luxury[id];
        if (!r.world) continue;
        if (!first) out << ',';
        first = false;
        out << "{\"id\":" << id << ",\"world\":" << r.world << ",\"local\":" << goods.counts[id]
            << ",\"required\":" << monopoly_threshold(r.world) << ",\"tile\":" << r.tile
            << ",\"improvements\":" << r.improvements() << ",\"possible\":" << (r.possible ? "true" : "false") << '}';
    }
    out << ']';
    if (atlas) {
        // 只有预览需要格号，批量筛选和历史记录仍只保存中心与环数。
        out << ",\"counted\":[";
        for (std::size_t i = 0; i < counted.size(); ++i) {
            if (i) out << ',';
            out << counted[i];
        }
        out << ']';
        out << ",\"atlas\":";
        write_atlas(out, engine, map, starts, o.natural, o.cluster_radius);
        // 只传发生补偿或清格的位置。即使预览隐藏补放，也能在前端还原两层做差分。
        if (!starts.estimated_resource.empty()) {
            out << ",\"resourceEdits\":[";
            bool comma = false;
            for (int i = 0; i < map.count(); ++i) {
                if (map.resource[i] == starts.estimated_resource[i]) continue;
                if (comma) out << ',';
                out << '[' << i << ',' << int(map.resource[i]) << ',' << int(starts.estimated_resource[i]) << ']';
                comma = true;
            }
            out << ']';
        }
    }
    out << ",\"tiles\":[";
    write_preview_tiles(out, engine, map, starts.estimated_resource, o.natural);
    out << "]}";
    return out.str();
}
// 按需核对一套开局。复用天然层，五次以内独立分配，绝不拿上次的补偿结果接着算。
std::string city_variants_json(Options o) {
    if (!o.with_starts() || o.count != 1 || !o.seeds.empty())
        throw std::invalid_argument("城邦对照只接受一套固定开局");
    const int base = o.start.minors;
    const int limit = std::min(map_size(o.config.size).max_minors,
                               int(city_state_pool().size()) - std::popcount(o.excluded_cities));
    if (base > limit) throw std::invalid_argument("城邦数量超过该地图上限");
    Engine engine(o.config);
    engine.generate(o.first);
    const auto &map = engine.populate();
    const auto original = engine.predict_prepared(o.start);
    if (original.overlapping_starts) throw std::invalid_argument("基准开局城邦回退与主文明同格");
    if (original.player() < 0 || int(original.minor_starts.size()) != base)
        throw std::invalid_argument("基准开局未能完整分配");
    std::ostringstream out;
    out << '[';
    for (int delta : {0, -1, 1, -2, 2}) {
        o.start.minors = base + delta;
        if (o.start.minors < 0 || o.start.minors > limit) continue;
        if (delta) out << ',';
        const auto other = delta ? engine.predict_prepared(o.start) : StartResult{};
        const auto &s = delta ? other : original;
        out << "{\"minors\":" << o.start.minors;
        if (s.overlapping_starts || s.player() < 0 || s.seats.size() != original.seats.size() ||
            int(s.minor_starts.size()) != o.start.minors) {
            out << ",\"player\":-1}";
            continue;
        }
        int moved = 0, changed = 0;
        for (std::size_t i = 1; i < s.seats.size(); ++i) moved += s.seats[i] != original.seats[i];
        for (int i = 0; i < map.count(); ++i) changed += s.estimated_resource[i] != original.estimated_resource[i];
        out << ",\"player\":" << s.player() << ",\"movedAI\":" << moved << ",\"resourceChanges\":" << changed
            << ",\"cityStates\":";
        write_cities(out, engine, s, o);
        out << '}';
    }
    out << ']';
    return out.str();
}
// 服务线程只管理所选任务和停止请求。重启后没有活动线程，未完成任务自动呈现为已暂停。
struct Workspace {
    TaskStore &store;
    std::string kind, id;
    std::atomic<bool> running{};
    SearchStats stats;
    Config scan_config; // 本次调度的配置；仅用于展示设备自动门槛。
    std::stop_source cancel;
    Clock::time_point started;
    double elapsed{};
    std::string failure;
    std::thread worker;
    Workspace(TaskStore &s, std::string k) : store(s), kind(std::move(k)), id(store.current(kind)) {}
    ~Workspace() {
        cancel.request_stop();
        if (worker.joinable()) worker.join();
    }
    void launch(Task task, Options options) {
        if (worker.joinable()) worker.join();
        id = task.id;
        scan_config = options.config;
        cancel = std::stop_source{};
        failure.clear();
        const auto &safe = task.progress.safe;
        stats.candidates = safe.candidates;
        stats.scheduled = safe.scheduled;
        stats.trials = safe.trials;
        stats.passed = safe.passed;
        elapsed = task.progress.seconds;
        started = Clock::now();
        running = true;
        try {
            worker = std::thread([this, t = std::move(task), o = std::move(options)] {
                try {
                    run_task(store, t, o, cancel, stats);
                } catch (const std::exception &e) {
                    failure = e.what();
                    try {
                        store.fail(t.id, failure);
                    } catch (...) { /* 磁盘已满时仍向页面报告错误。 */
                    }
                }
                running = false;
            });
        } catch (...) {
            running = false;
            throw;
        }
    }
};
std::string status_json(Workspace &ws) {
    // 先取运行标记。看到结束时，写线程已经提交最后一笔事务。
    bool running = ws.running;
    auto t = ws.store.get(ws.id, ws.kind);
    auto &p = t.progress;
    auto &s = p.live;
    if (running) {
        s.candidates = ws.stats.candidates;
        s.scheduled = ws.stats.scheduled;
        s.trials = ws.stats.trials;
        s.passed = ws.stats.passed;
        p.seconds = ws.elapsed + std::chrono::duration<double>(Clock::now() - ws.started).count();
    } else if (!ws.failure.empty())
        t.error = ws.failure;
    const bool paused = !running && p.safe.maps < t.total;
    std::ostringstream out;
    out << std::boolalpha << "{\"running\":" << running << ",\"jobId\":" << json(t.id)
        << ",\"title\":" << json(t.title) << ",\"revision\":" << t.revision
        << ",\"stopping\":" << (running && ws.cancel.stop_requested())
        << ",\"finished\":" << (!running && !t.id.empty()) << ",\"cancelled\":" << paused
        << ",\"canResume\":" << (paused && t.engine == task_engine) << ",\"canAppend\":"
        << (!running && t.total && !t.list && t.total < seed_space && t.engine == task_engine)
        << ",\"checkpoint\":" << p.safe.maps << ",\"safeRows\":" << p.safe.rows << ",\"nextSeed\":";
    if (t.list || !t.total || p.safe.maps == seed_space)
        out << "null";
    else
        out << static_cast<std::int32_t>(std::uint32_t(t.first) + std::uint32_t(p.safe.maps));
    if (ws.kind == "scan") {
        out << ",\"backend\":" << json(t.compute.active) << ",\"backendRequested\":" << json(t.compute.requested)
            << ",\"backendDetail\":" << json(t.compute.reason) << ",\"autoMin\":" << auto_minimum(ws.scan_config)
            << ",\"gpuCache\":" << compute_cache_version();
    }
    if (!t.schemes.empty()) {
        out << ",\"schemes\":[";
        for (const auto &scheme : t.schemes) {
            if (&scheme != &t.schemes.front()) out << ',';
            out << "{\"name\":" << json(scheme.name) << ",\"groups\":" << scheme.groups << ",\"hits\":" << scheme.hits << '}';
        }
        out << ']';
    }
    out << ",\"completed\":" << s.maps << ",\"total\":" << t.total << ",\"hits\":" << s.hits
        << ",\"rate\":" << p.rate << ",\"keepAll\":" << t.keep_all << ",\"perMap\":" << t.per_map
        << ",\"prefer\":" << json(t.prefer) << ",\"candidates\":" << s.candidates
        << ",\"scheduled\":" << s.scheduled << ",\"trials\":" << s.trials << ",\"passed\":" << s.passed
        << ",\"elapsed\":" << p.seconds << ",\"rowTotal\":" << s.rows << ",\"header\":" << json(t.header)
        << ",\"file\":" << json(t.id.empty() || running ? "" : t.id + ".csv")
        << ",\"error\":" << json(t.error) << '}';
    return out.str();
}
std::uint64_t count_value(const Values &params, const std::string &key, std::uint64_t fallback = 0) {
    const auto it = params.find(key);
    if (it == params.end()) return fallback;
    const auto &s = it->second;
    std::uint64_t result{};
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), result);
    if (ec != std::errc{} || end != s.data() + s.size() || result > INT64_MAX)
        throw std::invalid_argument("无效的数量：" + key);
    return result;
}
std::string distribution_json(TaskStore &store, const Task &t, const Values &params) {
    const auto rows = count_value(params, "rows", t.progress.live.rows);
    const auto offset = count_value(params, "offset");
    const auto limit = std::clamp<std::uint64_t>(count_value(params, "limit", 40), 1, 200);
    std::optional<std::uint64_t> group;
    if (params.contains("group")) group = count_value(params, "group");
    std::optional<std::pair<int, int>> point;
    if (params.contains("x") || params.contains("y")) {
        const auto x = count_value(params, "x", 128), y = count_value(params, "y", 128);
        if (x >= 128 || y >= 128) throw std::invalid_argument("请指定完整的出生点坐标");
        point.emplace(int(x), int(y));
    }
    const auto data = store.distribution(t, rows, group, point, offset, unsigned(limit));
    std::ostringstream out;
    out << std::boolalpha << "{\"jobId\":" << json(t.id) << ",\"revision\":" << t.revision
        << ",\"rowTotal\":" << rows << ",\"keepAll\":" << t.keep_all << ",\"indexed\":" << data.indexed;
    if (data.indexed == rows) {
        out << ",\"group\":" << data.group;
        if (point) {
            out << ",\"offset\":" << offset << ",\"rows\":[";
            for (std::size_t i = 0; i < data.rows.size(); ++i) {
                if (i) out << ',';
                out << json(data.rows[i]);
            }
        } else {
            out << ",\"header\":" << json(t.header) << ",\"sample\":" << json(data.sample)
                << ",\"layers\":[";
            for (const auto &layer : data.layers) {
                if (&layer != &data.layers.front()) out << ',';
                out << "{\"group\":" << layer.group << ",\"count\":" << layer.count
                    << ",\"seed\":" << layer.seed << ",\"resources\":" << layer.resources
                    << ",\"start\":" << layer.opening << ",\"ley\":" << layer.ley << '}';
            }
            out << "],\"points\":[";
            for (const auto &p : data.points) {
                if (&p != &data.points.front()) out << ',';
                out << '[' << p.x << ',' << p.y << ',' << p.count << ']';
            }
        }
        out << ']';
    }
    out << '}';
    return out.str();
}
std::string new_id(const std::string &kind) {
    static std::uint64_t last{};
    auto stamp = std::chrono::duration_cast<std::chrono::microseconds>(
                     std::chrono::system_clock::now().time_since_epoch())
                     .count();
    last = std::max(last + 1, std::uint64_t(stamp));
    return kind + "-" + std::to_string(last);
}
// 保留原始表单及规则描述。追加时只改变连续区间长度，重新经过同一套解析及上限检查。
void extend(Task &t, std::uint64_t extra) {
    if (t.list || !extra || extra > seed_space - t.total)
        throw std::invalid_argument("仅可追加连续区间，且累计不能超过 2³² 张");
    t.total += extra;
    bool plan = t.kind == "plan";
    auto &text = t.form;
    for (std::size_t pos = 0; pos < text.size();) {
        auto end = text.find(plan ? '\n' : '&', pos);
        std::string_view line = std::string_view(text).substr(pos, end - pos);
        auto eq = line.find('=');
        if (eq != line.npos) {
            auto key = line.substr(0, eq);
            if (plan) {
                key = key.substr(0, key.find_last_not_of(" \t\r") + 1);
                if (!key.empty()) key.remove_prefix(key.find_first_not_of(" \t\r"));
            }
            if (plan ? key == "地图种子" : decode(key) == "count") {
                text.replace(pos + eq + 1, line.size() - eq - 1,
                             (plan ? " " + std::to_string(t.first) + "+" : "") + std::to_string(t.total));
                return;
            }
        }
        if (end == text.npos) break;
        pos = end + 1;
    }
    throw std::invalid_argument("找不到任务的连续区间");
}
void start_scan(Workspace &ws, const std::string &body, bool restart, const Values &query) {
    Task t;
    if (restart) {
        const auto params = form_values(body);
        t = ws.store.get(ws.id, ws.kind, true);
        if (t.id.empty() || t.engine != task_engine)
            throw std::invalid_argument("此任务不能续跑，请使用当前版本新建任务");
        if (params.contains("append")) extend(t, count_value(params, "append"));
        if (t.progress.safe.maps >= t.total) throw std::invalid_argument("此任务已完成，请追加扫描数量");
    } else {
        t.kind = ws.kind;
        t.form = body;
        t.id = new_id(ws.kind);
    }
    // 执行偏好和游戏参数分离。暂停后可以切换 CPU / GPU 再续跑，不必新建任务。
    if (ws.kind == "scan") {
        auto &mode = t.compute.requested;
        if (mode.empty()) mode = "auto";
        if (query.contains("backend")) mode = query.at("backend");
        if (mode != "auto" && mode != "cpu" && mode != "gpu")
            throw std::invalid_argument("计算方式应为 auto、cpu 或 gpu");
    } else if (query.contains("backend")) {
        throw std::invalid_argument("只有手动筛选可以选择计算方式");
    }
    Options o;
    if (ws.kind == "plan") {
        auto r = compile_recipe(t.form);
        o = std::move(r.options);
        if (!restart) t.title = r.summary.substr(0, r.summary.find('\n'));
    } else {
        o = ws.kind == "scan" ? manual_options(t.form) : scan_from_form(t.form);
        if (ws.kind == "starts" && (o.seeds.empty() || !o.plan.games))
            throw std::invalid_argument("请提供固定的地图种子清单和要尝试的游戏种子数");
        if (!restart) {
            t.title =
                std::string(map_size(o.config.size).name) + std::string(map_info(o.config.script).name);
            if (!o.schemes.empty()) {
                for (const auto &s : o.schemes) t.schemes.push_back({s.name, s.groups.size()});
                t.title += " · " + o.schemes.front().name;
                if (o.schemes.size() > 1) t.title += " 等 " + std::to_string(o.schemes.size()) + " 个方案";
            }
            if (!o.targets.empty()) t.title += " · 坐标反查";
            if (o.wonder) t.title += " · " + std::string(wonder_name(o.wonder));
            if (o.second) t.title += " + " + std::string(wonder_name(o.second));
            if (o.with_starts() && !o.plan.games)
                t.title += " · " + std::string(o.start.leader == "RANDOM" ? "随机文明" : find_leader(o.start.leader).name);
            if (o.local_window()) t.title += o.window == WindowCenter::settle ? " · 可坐城格周围" : " · 任意地块周围";
            if (o.same_resource) t.title += " · 同种资源 ≥ " + std::to_string(o.same_resource);
            if (o.cluster_singletons)
                t.title += " · " + std::to_string(o.cluster_radius) + " 环 " + std::to_string(o.cluster_singletons) + " 孤";
            if (o.config.excluded_wonders) t.title += " · 自选奇观池";
            if (o.excluded_cities) t.title += " · 自选城邦池";
            t.title += " · " + std::to_string(o.seed(0));
        }
    }
    if (o.plan.trials_per_map() > INT64_MAX / o.count)
        throw std::invalid_argument("反查组合过多，请缩小范围");
    if (restart) {
        if (o.count != t.total || csv_header(o) != t.header || t.progress.safe.maps >= o.count)
            throw std::invalid_argument("配置与断点不兼容，无法续跑");
        const auto skip = t.progress.safe.maps;
        if (t.list)
            o.seeds.erase(o.seeds.begin(), o.seeds.begin() + skip);
        else
            o.first = o.seed(skip);
        if (o.targets.size() > 1) o.targets.erase(o.targets.begin(), o.targets.begin() + skip);
        o.count -= skip;
        o.threads = unsigned(std::min<std::uint64_t>(o.threads, o.count));
        ws.store.restart(t);
    } else {
        t.first = o.seed(0);
        t.total = o.count;
        t.list = !o.seeds.empty();
        t.per_map = o.plan.trials_per_map();
        t.keep_all = o.plan.keep_all();
        t.header = csv_header(o);
        t.prefer = !o.schemes.empty() ? "schemes" : o.program ? "score" : o.plan.games ? o.plan.prefer : o.cluster_singletons ? "cluster" : "";
        ws.store.create(t);
    }
    if (t.kind == "plan") {
        // 可分享的文本副本不参与恢复，续跑仅信任库中的原始方案。
        std::ofstream copy(ws.store.folder / (t.id + ".txt"), std::ios::binary);
        copy << t.form;
    }
    ws.launch(std::move(t), std::move(o));
}
// 缺省是完整结果；0 是每张图一行的总览；正数是方案的独立分页。
int scheme_index(const Task &t, const Values &query) {
    if (!query.contains("scheme")) return -1;
    auto id = count_value(query, "scheme");
    if (t.schemes.empty() || id > t.schemes.size()) throw std::invalid_argument("找不到筛选方案");
    return int(id);
}
std::uint64_t scheme_total(const Task &t, int scheme) {
    if (scheme < 0) return t.progress.live.rows;
    return scheme == 0 ? t.progress.live.hits : t.schemes[scheme - 1].hits;
}
void download(Socket socket, TaskStore &store, const Task &t, int scheme) {
    // 使用连接关闭分隔响应。按提交顺序读取固定快照，不把整个 CSV 放进内存。
    std::string head = "HTTP/1.1 200 OK\r\nContent-Type: text/csv; charset=utf-8\r\nContent-Disposition: "
                       "attachment; filename=\"" +
                       t.id + ".csv\"\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n\xef\xbb\xbf" +
                       t.header + "\n";
    if (!send_all(socket, head)) return;
    const auto total = scheme_total(t, scheme);
    for (std::uint64_t i = 0; i < total;) {
        auto page = store.page(t.id, i, unsigned(std::min<std::uint64_t>(500, total - i)), false, scheme);
        if (page.empty()) return;
        std::string data;
        for (const auto &line : page) {
            data += line;
            data += '\n';
        }
        if (!send_all(socket, data)) return;
        i += page.size();
    }
}
void handle(Socket socket, Workspace &maps, Workspace &starts, Workspace &recipes, unsigned short discovery_port) {
    Request request;
    if (!receive_request(socket, request)) {
        respond(socket, 400, "application/json; charset=utf-8", json_error("HTTP 请求不完整"));
        return;
    }
    // 所有任务都在本机。阻止其他网页跨站提交暂停、覆盖、删除等操作。
    if (request.method == "POST" && !request.origin.empty() && request.origin != "http://" + request.host) {
        respond(socket,400,"application/json; charset=utf-8",json_error("请从当前本机服务页面操作任务"));
        return;
    }
    auto question = request.target.find('?');
    std::string route = request.target.substr(0, question);
    constexpr std::string_view reverse_prefix = "/api/reverse/";
    constexpr std::string_view recipe_prefix = "/api/plan/";
    const bool reverse = route.starts_with(reverse_prefix), recipe = route.starts_with(recipe_prefix);
    if (reverse || recipe) {
        route.replace(0, reverse ? reverse_prefix.size() : recipe_prefix.size(), "/api/");
        if (route != "/api/scan" && route != "/api/status" && route != "/api/stop" &&
            route != "/api/best" && route != "/api/download" && route != "/api/results" &&
            route != "/api/conditions" && route != "/api/resume" && route != "/api/open" &&
            route != "/api/rename" && route != "/api/delete" && !(recipe && route == "/api/check") &&
            !(recipe && route == "/api/centers") && !(reverse && route == "/api/distribution")) {
            respond(socket, 404, "application/json; charset=utf-8", json_error("未知的任务入口"));
            return;
        }
    }
    auto &workspace = recipe ? recipes : reverse ? starts : maps;
    auto &store = workspace.store;
    try {
        const auto query = question == std::string::npos
                               ? Values{}
                               : form_values(std::string_view(request.target).substr(question + 1));
        auto send_json = [&](const std::string &payload, int code = 200) {
            respond(socket, code, "application/json; charset=utf-8", payload);
        };
        auto conflict = [&](const std::string &message) { send_json(json_error(message), 409); };
        auto matches = [&](const Values &params) {
            return !workspace.id.empty() && params.contains("jobId") &&
                   workspace.id == params.at("jobId") &&
                   (!params.contains("revision") ||
                    count_value(params, "revision") == store.get(workspace.id, workspace.kind).revision);
        };
        if (request.method == "GET" && route == "/") {
            respond(socket, 200, "text/html; charset=utf-8", web_page::index_html);
        } else if (request.method == "GET" && route == "/theme.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::theme_js);
        } else if (request.method == "GET" && route == "/theme.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::theme_css);
        } else if (request.method == "GET" && route == "/studio.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::studio_js);
        } else if (request.method == "GET" && route == "/studio.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::studio_css);
        } else if (request.method == "GET" && route == "/workspace.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::workspace_js);
        } else if (request.method == "GET" && route == "/workspace.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::workspace_css);
        } else if (request.method == "GET" && route == "/tasks.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::tasks_js);
        } else if (request.method == "GET" && route == "/tasks.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::tasks_css);
        } else if (request.method == "GET" && route == "/plan.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::plan_js);
        } else if (request.method == "GET" && route == "/plan-example.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::plan_example);
        } else if (request.method == "GET" && route == "/tile-example.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::tile_example);
        } else if (request.method == "GET" && route == "/site-example.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::site_example);
        } else if (request.method == "GET" && route == "/plan-guide.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::plan_guide);
        } else if (recipe && request.method == "POST" && route == "/api/check") {
            const auto plan = compile_recipe(request.body);
            respond(socket, 200, "application/json; charset=utf-8",
                    "{\"summary\":" + json(plan.summary) +
                        ",\"maps\":" + std::to_string(plan.options.count) +
                        ",\"perMap\":" + std::to_string(plan.options.plan.trials_per_map()) + "}");
        } else if (request.method == "GET" && route == "/panels.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::panels_css);
        } else if (request.method == "GET" && route == "/panels.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::panels_js);
        } else if (request.method == "GET" && route == "/schemes.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::schemes_js);
        } else if (request.method == "GET" && route == "/schemes.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::schemes_css);
        } else if (request.method == "GET" && route == "/atlas.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::atlas_css);
        } else if (request.method == "GET" && route == "/atlas.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::atlas_js);
        } else if (request.method == "GET" && route == "/preview.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::preview_js);
        } else if (request.method == "GET" && route == "/reverse.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::reverse_js);
        } else if (request.method == "GET" && route == "/starts.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::starts_js);
        } else if (request.method == "POST" &&
                   (route == "/api/preview" || route == "/api/atlas" || route == "/api/result-detail")) {
            respond(socket, 200, "application/json; charset=utf-8",
                    preview_json(scan_from_form(request.body, true), route == "/api/atlas", route == "/api/result-detail"));
        } else if (request.method == "POST" && route == "/api/city-variants") {
            respond(socket, 200, "application/json; charset=utf-8",
                    city_variants_json(scan_from_form(request.body, true)));
        } else if (request.method == "POST" && route == "/api/starts") {
            respond(socket, 200, "text/csv; charset=utf-8", scan_starts(scan_from_form(request.body)));
        } else if (request.method == "GET" && route == "/api/compute") {
            const auto info = compute_info();
            std::ostringstream out;
            out << std::boolalpha << "{\"available\":" << info.available << ",\"device\":" << json(info.device)
                << ",\"reason\":" << json(info.reason) << ",\"autoMin\":" << info.auto_min
                << ",\"gpuCache\":" << compute_cache_version() << ",\"maps\":{";
            // 与实际调度共用阈值表，网页不重复维护环绕类型、脚本白名单和设备批量阈值。
            if (info.available) {
                bool first = true;
                for (const auto &map : map_scripts()) {
                    if (!first) out << ',';
                    first = false;
                    out << json(map.key) << ":{\"cpuLand\":" << cpu_land_prefix(map.script) << ",\"autoMin\":[";
                    for (const auto &size : map_sizes()) {
                        if (size.id) out << ',';
                        out << auto_minimum({.size = size.id, .script = map.script});
                    }
                    out << "]}";
                }
            }
            out << "}}";
            send_json(out.str());
        } else if (request.method == "GET" && route == "/api/catalog") {
            static const auto catalog = catalog_json(discovery_port);
            respond(socket, 200, "application/json; charset=utf-8", catalog);
        } else if (request.method == "GET" && route == "/api/focus") {
            const auto id = store.current("last");
            send_json("{\"kind\":" +
                      json(!id.empty() && starts.id == id    ? "starts"
                           : !id.empty() && recipes.id == id ? "plan"
                                                             : "scan") +
                      "}");
        } else if (request.method == "POST" && route == "/api/focus") {
            const auto params = form_values(request.body);
            const auto kind = params.at("kind");
            store.focus(kind == "starts" ? starts.id : kind == "plan" ? recipes.id : maps.id);
            send_json("{}");
        } else if (request.method == "GET" && route == "/api/schemes") {
            std::string data = "[";
            for (const auto &[name, value] : store.templates()) {
                if (data.size() > 1) data += ',';
                data += "{\"name\":" + json(name) + ",\"form\":" + json(value) + "}";
            }
            send_json(data + ']');
        } else if (request.method == "POST" && route == "/api/schemes/save") {
            const auto params = form_values(request.body);
            // 尺寸只用于校验默认人数和可用城邦池，不写入可复用的方案。
            if (!params.contains("scheme1") || params.size() != 1 + params.count("size"))
                throw std::invalid_argument("一次保存一个方案");
            const auto options = manual_options("count=1&" + request.body);
            store.save_template(options.schemes.front().name, params.at("scheme1"));
            send_json("{\"ok\":true}");
        } else if (request.method == "POST" && route == "/api/schemes/delete") {
            store.save_template(form_values(request.body).at("name"), {});
            send_json("{\"ok\":true}");
        } else if (request.method == "POST" && route == "/api/schemes/check") {
            if (manual_options(request.body).schemes.empty()) throw std::invalid_argument("请添加方案");
            send_json("{\"ok\":true}");
        } else if (request.method == "GET" && route == "/api/history") {
            const auto offset = count_value(query, "offset");
            auto tasks = store.history(offset, 31);
            std::ostringstream out;
            out << std::boolalpha << "{\"more\":" << (tasks.size() > 30) << ",\"tasks\":[";
            for (std::size_t i = 0; i < tasks.size() && i < 30; ++i) {
                const auto &t = tasks[i];
                auto &w = t.kind == "plan" ? recipes : t.kind == "starts" ? starts : maps;
                if (i) out << ',';
                out << "{\"jobId\":" << json(t.id) << ",\"kind\":" << json(t.kind)
                    << ",\"title\":" << json(t.title) << ",\"updated\":" << t.updated
                    << ",\"total\":" << t.total << ",\"completed\":" << t.progress.safe.maps
                    << ",\"rowTotal\":" << t.progress.live.rows << ",\"active\":" << (w.id == t.id)
                    << ",\"running\":" << (w.id == t.id && w.running) << ",\"busy\":" << bool(w.running)
                    << ",\"error\":" << json(t.error) << '}';
            }
            out << "]}";
            send_json(out.str());
        } else if (request.method == "GET" && route == "/api/status") {
            send_json(status_json(workspace));
        } else if (request.method == "GET" && route == "/api/conditions") {
            const auto t = store.get(workspace.id, workspace.kind, true);
            send_json("{\"jobId\":" + json(t.id) + ",\"form\":" + json(t.form) + "}");
        } else if (request.method == "GET" && reverse && route == "/api/distribution") {
            if (!query.contains("revision") || !matches(query)) {
                conflict("反查任务已切换或续跑，请重新打开出生点分布");
                return;
            }
            send_json(distribution_json(store, store.get(workspace.id, workspace.kind), query));
        } else if (recipe && request.method == "GET" && route == "/api/centers") {
            // 同一张图按图内排名连续落库。按原序号取坐标，跨评分页预览时无需重跑或复制整组 CSV。
            if (!query.contains("revision") || !matches(query)) return conflict("任务已切换，请刷新结果。");
            const auto t = store.get(workspace.id, workspace.kind);
            const auto offset = count_value(query, "offset"), limit = count_value(query, "limit");
            if (!t.header.ends_with(",命中地块,图内排名,本图保留") || !limit || limit > 6996 ||
                offset > t.progress.live.rows || limit > t.progress.live.rows - offset)
                throw std::invalid_argument("请指定有效的逐格结果范围");
            const auto rows = store.page(t.id, offset, unsigned(limit), false);
            // 范围即使在表内，也可能横跨两张图。逐图原子写入，首尾排名和组大小必须完整。
            const auto count = std::to_string(limit);
            if (rows.size() != limit || !rows.front().ends_with(",1," + count) ||
                !rows.back().ends_with("," + count + "," + count))
                throw std::invalid_argument("请指定同一张地图的全部保留中心");
            std::ostringstream out;
            out << "{\"centers\":[";
            for (std::size_t i = 0; i < rows.size(); ++i) {
                // 末三列固定为单个 x:y、图内排名、本图保留，均无需 CSV 引号。
                auto line = std::string_view(rows[i]);
                for (int n = 0; n < 2; ++n) line = line.substr(0, line.rfind(','));
                if (i) out << ',';
                out << json(line.substr(line.rfind(',') + 1));
            }
            out << "]}";
            send_json(out.str());
        } else if (request.method == "GET" && (route == "/api/results" || route == "/api/best")) {
            const bool ranked = route == "/api/best";
            const auto t = store.get(workspace.id, workspace.kind);
            const int scheme = scheme_index(t, query);
            if (ranked && scheme >= 0) throw std::invalid_argument("请按方案查询普通结果");
            const auto offset = std::min(count_value(query, "offset"), scheme_total(t, scheme));
            const auto limit =
                std::clamp<std::uint64_t>(count_value(query, "limit", ranked ? 250 : 200), 1, 500);
            const bool sites = recipe && t.header.ends_with(",命中地块,图内排名,本图保留");
            std::vector<std::uint64_t> sequences;
            const auto rows = store.page(t.id, offset, unsigned(limit), ranked, scheme, sites ? &sequences : nullptr);
            std::ostringstream out;
            out << "{\"jobId\":" << json(t.id) << ",\"revision\":" << t.revision << ",\"offset\":" << offset
                << ",\"rows\":[";
            for (std::size_t i = 0; i < rows.size(); ++i) {
                if (i) out << ',';
                out << json(rows[i]);
            }
            if (sites) {
                out << "],\"sequences\":[";
                for (std::size_t i = 0; i < sequences.size(); ++i) {
                    if (i) out << ',';
                    out << sequences[i];
                }
            }
            out << "],\"next\":" << offset + rows.size() << '}';
            send_json(out.str());
        } else if (request.method == "GET" && route == "/api/download") {
            auto id = query.contains("jobId") ? query.at("jobId") : workspace.id;
            if (id.empty()) throw std::invalid_argument("请先选择任务");
            const auto t = store.get(id, workspace.kind);
            download(socket, store, t, scheme_index(t, query));
        } else if (request.method == "POST" && (route == "/api/scan" || route == "/api/resume")) {
            if (workspace.running) {
                conflict("本工作区已有任务正在运行");
                return;
            }
            if (route == "/api/resume" && !matches(form_values(request.body))) {
                conflict("任务已更新，请刷新页面");
                return;
            }
            start_scan(workspace, request.body, route == "/api/resume", query);
            send_json(status_json(workspace), 202);
        } else if (request.method == "POST" && route == "/api/stop") {
            if (!matches(form_values(request.body))) {
                conflict("任务已切换，请刷新页面");
                return;
            }
            if (workspace.running) workspace.cancel.request_stop();
            send_json(status_json(workspace));
        } else if (request.method == "POST" &&
                   (route == "/api/open" || route == "/api/rename" || route == "/api/delete")) {
            const auto params = form_values(request.body);
            if (!params.contains("jobId") || params.at("jobId").empty())
                throw std::invalid_argument("请选择任务");
            auto t = store.get(params.at("jobId"), workspace.kind);
            if (route == "/api/rename") {
                if (!params.contains("title") ||
                    params.at("title").find_first_not_of(" \n\r\t") == std::string::npos ||
                    params.at("title").size() > 180)
                    throw std::invalid_argument("名称不能为空且最多 180 字节");
                store.rename(t, params.at("title"));
            } else if (route == "/api/open") {
                if (workspace.running && workspace.id != t.id) {
                    conflict("请先暂停本工作区的任务");
                    return;
                }
                if (workspace.id != t.id) {
                    store.activate(t);
                    workspace.id = t.id;
                    workspace.scan_config = {};
                    workspace.failure.clear();
                }
            } else {
                if (workspace.running && workspace.id == t.id) {
                    conflict("请先暂停任务");
                    return;
                }
                store.erase(t);
                if (workspace.id == t.id) {
                    workspace.id.clear();
                    workspace.scan_config = {};
                    workspace.failure.clear();
                }
            }
            send_json("{\"ok\":true}");
        } else {
            respond(socket, 404, "application/json; charset=utf-8", json_error("没有这个本机服务入口"));
        }
    } catch (const std::exception &e) {
        respond(socket, 400, "application/json; charset=utf-8", json_error(e.what()));
    }
}
} // 匿名命名空间
int run_server(unsigned short port, bool open_browser, unsigned short discovery_port) {
#ifdef _WIN32
    Runtime runtime;
#endif
    Socket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == invalid_socket) throw std::runtime_error("无法创建本机服务端口");
    int enabled = 1;
#ifdef _WIN32
    // Windows 的 SO_REUSEADDR 允许多个进程绑定同一地址，浏览器可能连到旧版本。
    if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&enabled),
                   sizeof(enabled)) != 0) {
        close_socket(listener);
        throw std::runtime_error("无法独占本机服务端口");
    }
    int length = sizeof(sockaddr_in);
#else
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled));
    socklen_t length = sizeof(sockaddr_in);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port ? port : 8765);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    auto *local = reinterpret_cast<sockaddr *>(&address);
    int result = bind(listener, local, sizeof(address));
    if (!port && result != 0) {
#ifdef _WIN32
        const int error = WSAGetLastError();
        bool occupied = error == WSAEADDRINUSE || error == WSAEACCES;
#else
        bool occupied = errno == EADDRINUSE;
#endif
        if (occupied) {
            // 由系统在绑定时分配空闲端口，避免先探测再启动之间的竞争。
            address.sin_port = 0;
            result = bind(listener, local, sizeof(address));
        }
    }
    if (result != 0 || listen(listener, 16) != 0 || getsockname(listener, local, &length) != 0) {
        close_socket(listener);
        throw std::runtime_error("本机端口无法监听，请检查端口是否被占用");
    }
    TaskStore store;
    Workspace maps(store,"scan"), starts(store,"starts"), recipes(store,"plan");
    auto url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
    std::cout << "文明 VI 种子实验室已启动：" << url << "\n按 Ctrl+C 结束服务。\n" << std::flush;
#ifdef _WIN32
    if (open_browser && reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", url.c_str(), nullptr,
                                                               nullptr, SW_SHOWNORMAL)) <= 32)
        std::cerr << "未能自动打开浏览器，请手动访问上面的地址。\n";
#elif defined(__APPLE__)
    if (open_browser && !open_url(url))
        std::cerr << "未能自动打开浏览器，请手动访问上面的地址。\n";
#else
    (void)open_browser;
#endif
    for (;;) {
        Socket client = accept(listener, nullptr, nullptr);
        if (client == invalid_socket) break;
#ifdef _WIN32
        DWORD timeout = 5000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
#else
        timeval timeout{5, 0};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
        handle(client, maps, starts, recipes, discovery_port);
        close_socket(client);
    }
    close_socket(listener);
    return 0;
}
} // namespace seedlab::cli
