#include "cli.hpp"
#include "recipe.hpp"
#include "goods.hpp"
#include "web_page.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cctype>
#include <climits>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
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
constexpr std::size_t result_cache = 3000;
struct Runtime {
#ifdef _WIN32
    Runtime() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("无法初始化本机网络服务");
    }
    ~Runtime() { WSACleanup(); }
#else
    Runtime() = default;
#endif
};
struct Request {
    std::string method, target, body;
};
struct JobState {
    std::mutex mutex;
    bool running = false, finished = false, cancelled = false, keep_all = false;
    std::uint64_t completed = 0, hits = 0, total = 0, next_row = 0, first_row = 0;
    double rate = 0;
    std::string error, header, prefer, scan_form;
    SearchStats stats;
    std::uint64_t per_map = 0;
    std::vector<RankedRow> best;
    std::filesystem::path file;
    std::deque<std::string> rows;
    Clock::time_point started{}, ended{};
    std::stop_source cancel;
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
                if (!(first >> request.method >> request.target >> version) || !version.starts_with("HTTP/1."))
                    return false;
                std::size_t cursor = first_end + 2;
                while (cursor < header_end) {
                    auto end = data.find("\r\n", cursor);
                    if (end == std::string::npos || end > header_end) break;
                    auto line = std::string_view(data).substr(cursor, end - cursor);
                    auto colon = line.find(':');
                    if (colon != line.npos && lower(std::string(line.substr(0, colon))) == "content-length") {
                        auto value = line.substr(colon + 1);
                        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
                            value.remove_prefix(1);
                        std::size_t parsed = 0;
                        auto [last, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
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
Options scan_from_form(std::string_view body, bool preview = false) {
    auto values = form_values(body);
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
        {"singletons", "--singletons"},
        {"monopolies", "--monopolies"},
        {"monopoly-resource", "--monopoly-resource"},
        {"max-improvements", "--max-improvements"},
        {"min-res", "--min-res"},
        {"resource", "--resource"},
        {"min", "--min"},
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
                             {"natural", "--natural"}, {"water", "--water"}}) {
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
std::filesystem::path result_path(std::string_view kind) {
    auto folder = std::filesystem::current_path() / "seedlab-results";
    std::filesystem::create_directories(folder);
    auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                     std::chrono::system_clock::now().time_since_epoch()).count();
    for (;;) {
        auto path = folder / (std::string(kind) + "-" + std::to_string(stamp++) + ".csv");
        if (!std::filesystem::exists(path) &&
            (kind != "plan" || !std::filesystem::exists(std::filesystem::path(path).replace_extension(".txt"))))
            return path;
    }
}
void append_result_rows(JobState &state, std::string_view text) {
    while (!text.empty()) {
        auto end = text.find('\n');
        auto row = text.substr(0, end);
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        if (!row.empty()) {
            state.rows.emplace_back(row);
            ++state.next_row;
            if (state.rows.size() > result_cache) {
                state.rows.pop_front();
                ++state.first_row;
            }
        }
        if (end == text.npos) break;
        text.remove_prefix(end + 1);
    }
}
// 网页和命令行共用引擎名录。略过编号空位及不能单独筛选的地脉。
std::string catalog_json() {
    std::ostringstream out;
    out << "{\"maps\":[";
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
// 只在点开结果时重建单张地图。独立引擎不占用扫描线程的地图或随机流。
std::string preview_json(Options o) {
    Engine engine(o.config);
    engine.generate(o.first);
    const auto &map = engine.populate();
    StartResult starts;
    if (o.with_starts()) {
        starts = engine.predict_starts(o.start);
        if (starts.player() < 0) throw std::invalid_argument("本图无法分配玩家出生点");
    }
    std::ostringstream out;
    out << "{\"map\":" << json(map_info(map.script).key) << ",\"width\":" << map.width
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
    // 复用筛选时的口径，预览隐藏补放时仍保留真实全图分母。
    const auto *wonder = o.wonder && !o.around_start ? map.find(o.wonder) : nullptr;
    if (o.wonder && !o.around_start && !wonder) throw std::invalid_argument("地图没有指定主奇观");
    o.luxury_report = true;
    const auto goods = measure(map, wonder, o, starts);
    out << "],\"luxuries\":[";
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
    out << "],\"tiles\":[";
    for (int i = 0; i < map.count(); ++i) {
        int rivers = 0;
        for (int edge = 0; edge < 3; ++edge)
            if (map.rivers[3 * i + edge] >= 0) rivers |= 1 << edge;
        const int resource = starts.estimated_resource.empty() ? map.resource[i] : starts.estimated_resource[i];
        const bool added = resource >= 0 && resource != map.resource[i];
        const int shown = o.natural && added ? -1 : resource;
        const auto tile = engine.tile_info(i);
        // 保持原八项位置不变。补充淡水、沿河、沿海、临湖、静态坐城资格和六维产出。
        const int flags = tile.fresh | (tile.river << 1) | (tile.coastal << 2) | (tile.by_lake << 3) |
                          (tile.settle << 4);
        auto write_yields = [&](const TileYield &values) {
            out << ",[" << values[0];
            for (std::size_t k = 1; k < values.size(); ++k) out << ',' << values[k];
            out << ']';
        };
        if (i) out << ',';
        out << '[' << int(map.biome[i]) << ',' << int(map.elevation[i]) << ',' << int(map.feature[i]) << ','
            << int(map.lake[i]) << ',' << rivers << ',' << int(map.wonder[i]) << ','
            << shown << ',' << (added && !o.natural) << ',' << flags << ','
            << (6 - std::count(tile.neighbors.begin(), tile.neighbors.end(), 0));
        write_yields(tile.yields(shown));
        if (resource_group(shown) == 'S') write_yields(tile.yields(shown, true));
        out << ']';
    }
    out << "]}";
    return out.str();
}
std::string status_json(JobState &state) {
    std::lock_guard lock(state.mutex);
    const auto end = state.running ? Clock::now() : state.ended;
    double elapsed = state.started.time_since_epoch().count()
                         ? std::chrono::duration<double>(end - state.started).count()
                         : 0;
    std::ostringstream out;
    out << "{\"running\":" << (state.running ? "true" : "false")
        << ",\"jobId\":" << json(state.file.stem().string())
        << ",\"stopping\":" << (state.running && state.cancel.stop_requested() ? "true" : "false")
        << ",\"finished\":" << (state.finished ? "true" : "false")
        << ",\"cancelled\":" << (state.cancelled ? "true" : "false") << ",\"completed\":" << state.completed
        << ",\"total\":" << state.total << ",\"hits\":" << state.hits << ",\"rate\":" << state.rate
        << ",\"keepAll\":" << (state.keep_all ? "true" : "false")
        << ",\"perMap\":" << state.per_map << ",\"prefer\":" << json(state.prefer)
        << ",\"candidates\":" << state.stats.candidates << ",\"scheduled\":" << state.stats.scheduled
        << ",\"trials\":" << state.stats.trials << ",\"passed\":" << state.stats.passed
        << ",\"elapsed\":" << elapsed << ",\"rowTotal\":" << state.next_row
        << ",\"header\":" << json(state.header)
        << ",\"file\":" << json(!state.file.empty() && state.finished ? state.file.filename().string() : "")
        << ",\"error\":" << json(state.error) << '}';
    return out.str();
}
// 各工作区可以同时运行，进度、停止令牌、结果缓存和 CSV 各自独立。
struct Workspace {
    JobState state;
    std::thread worker;
    ~Workspace() {
        state.cancel.request_stop();
        if (worker.joinable()) worker.join();
    }
};
void handle(Socket socket, Workspace &maps, Workspace &starts, Workspace &recipes) {
    Request request;
    if (!receive_request(socket, request)) {
        respond(socket, 400, "application/json; charset=utf-8", json_error("HTTP 请求不完整"));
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
            !(recipe && (route == "/api/check" || route == "/api/conditions"))) {
            respond(socket, 404, "application/json; charset=utf-8", json_error("未知的任务入口"));
            return;
        }
    }
    auto &workspace = recipe ? recipes : reverse ? starts : maps;
    auto &state = workspace.state;
    auto &worker = workspace.worker;
    try {
        if (request.method == "GET" && route == "/") {
            respond(socket, 200, "text/html; charset=utf-8", web_page::index_html);
        } else if (request.method == "GET" && route == "/plan.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::plan_js);
        } else if (request.method == "GET" && route == "/plan-example.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::plan_example);
        } else if (request.method == "GET" && route == "/tile-example.txt") {
            respond(socket, 200, "text/plain; charset=utf-8", web_page::tile_example);
        } else if (recipe && request.method == "POST" && route == "/api/check") {
            const auto plan = compile_recipe(request.body);
            respond(socket, 200, "application/json; charset=utf-8",
                    "{\"summary\":" + json(plan.summary) + ",\"maps\":" + std::to_string(plan.options.count) +
                    ",\"perMap\":" + std::to_string(plan.options.plan.trials_per_map()) + "}");
        } else if (request.method == "GET" && route == "/panels.css") {
            respond(socket, 200, "text/css; charset=utf-8", web_page::panels_css);
        } else if (request.method == "GET" && route == "/panels.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::panels_js);
        } else if (request.method == "GET" && route == "/preview.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::preview_js);
        } else if (request.method == "GET" && route == "/reverse.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::reverse_js);
        } else if (request.method == "GET" && route == "/starts.js") {
            respond(socket, 200, "text/javascript; charset=utf-8", web_page::starts_js);
        } else if (request.method == "POST" && route == "/api/preview") {
            respond(socket, 200, "application/json; charset=utf-8", preview_json(scan_from_form(request.body, true)));
        } else if (request.method == "POST" && route == "/api/starts") {
            respond(socket, 200, "text/csv; charset=utf-8", scan_starts(scan_from_form(request.body)));
        } else if (request.method == "GET" && route == "/api/catalog") {
            static const auto catalog = catalog_json();
            respond(socket, 200, "application/json; charset=utf-8", catalog);
        } else if (request.method == "GET" && route == "/api/status") {
            respond(socket, 200, "application/json; charset=utf-8", status_json(state));
        } else if (request.method == "GET" && route == "/api/conditions") {
            // 种子清单可能很长，仅在切换批次时读取一次，避免每次进度轮询都返回。
            std::string payload;
            {
                std::lock_guard lock(state.mutex);
                payload = "{\"jobId\":" + json(state.file.stem().string()) + ",\"form\":" + json(state.scan_form) + '}';
            }
            respond(socket, 200, "application/json; charset=utf-8", payload);
        } else if (request.method == "POST" && route == "/api/stop") {
            // 只允许停止页面上看到的批次，旧标签页或重复请求不能误停下一轮。
            const auto values = form_values(request.body);
            const auto id = values.find("jobId");
            bool current;
            {
                std::lock_guard lock(state.mutex);
                current = id != values.end() && !id->second.empty() && id->second == state.file.stem().string();
                if (current && state.running) state.cancel.request_stop();
            }
            if (current)
                respond(socket, 200, "application/json; charset=utf-8", status_json(state));
            else
                respond(socket, 409, "application/json; charset=utf-8", json_error("任务已切换，请刷新页面"));
        } else if (request.method == "GET" && route == "/api/best") {
            std::ostringstream out;
            {
                std::lock_guard lock(state.mutex);
                out << "{\"jobId\":" << json(state.file.stem().string()) << ",\"next\":" << state.next_row
                    << ",\"rows\":[";
                bool comma = false;
                for (const auto &item : state.best) {
                    if (comma) out << ',';
                    out << json(item.csv);
                    comma = true;
                }
            }
            out << "]}";
            respond(socket, 200, "application/json; charset=utf-8", out.str());
        } else if (request.method == "GET" && route == "/api/results") {
            std::uint64_t offset = 0, limit = 200;
            if (question != std::string::npos) {
                auto query = form_values(std::string_view(request.target).substr(question + 1));
                if (auto it = query.find("offset"); it != query.end()) offset = std::stoull(it->second);
                if (auto it = query.find("limit"); it != query.end()) limit = std::clamp<std::uint64_t>(std::stoull(it->second), 1, 500);
            }
            std::lock_guard lock(state.mutex);
            offset = std::min(std::max(offset, state.first_row), state.next_row);
            std::ostringstream out;
            out << "{\"jobId\":" << json(state.file.stem().string()) << ",\"offset\":" << offset << ",\"rows\":[";
            bool comma = false;
            auto next = offset;
            for (std::uint64_t i = offset; i < state.next_row && i < offset + limit; ++i) {
                if (comma) out << ',';
                comma = true;
                out << json(state.rows[std::size_t(i - state.first_row)]);
                next = i + 1;
            }
            out << "],\"next\":" << next << '}';
            respond(socket, 200, "application/json; charset=utf-8", out.str());
        } else if (request.method == "GET" && route == "/api/download") {
            std::filesystem::path file;
            bool running;
            {
                std::lock_guard lock(state.mutex);
                file = state.file;
                running = state.running;
            }
            if (running || file.empty() || !std::filesystem::exists(file)) {
                respond(socket, 409, "application/json; charset=utf-8", json_error("扫描结束后即可下载 CSV"));
                return;
            }
            std::ifstream input(file, std::ios::binary);
            auto size = std::filesystem::file_size(file);
            std::ostringstream head;
            head << "HTTP/1.1 200 OK\r\nContent-Type: text/csv; charset=utf-8\r\nContent-Length: " << size
                 << "\r\nContent-Disposition: attachment; filename=\"" << file.filename().string()
                 << "\"\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
            send_all(socket, head.str());
            std::array<char, 65536> block{};
            while (input) {
                input.read(block.data(), block.size());
                auto n = input.gcount();
                if (n > 0 && !send_all(socket, std::string_view(block.data(), std::size_t(n)))) break;
            }
        } else if (request.method == "POST" && route == "/api/scan") {
            auto options = recipe ? compile_recipe(request.body).options : scan_from_form(request.body);
            if (reverse && (options.seeds.empty() || !options.plan.games))
                throw std::invalid_argument("请提供固定的地图种子清单和要尝试的游戏种子数");
            {
                std::lock_guard lock(state.mutex);
                if (state.running) {
                    respond(socket, 409, "application/json; charset=utf-8", json_error("已有扫描任务正在运行"));
                    return;
                }
            }
            if (worker.joinable()) worker.join();
            options.csv = result_path(recipe ? "plan" : reverse ? "starts" : "scan");
            if (recipe) {
                // 保存本批原始方案，用户可将它和同名 CSV 一起分享或重新导入。
                auto file = options.csv;
                std::ofstream saved(file.replace_extension(".txt"), std::ios::binary);
                saved << request.body;
                saved.close();
                if (!saved) throw std::runtime_error("无法保存本批规则方案");
            }
            const auto total = options.count;
            const auto header = csv_header(options);
            {
                std::lock_guard lock(state.mutex);
                state.cancel = std::stop_source{};
                state.running = true;
                state.finished = false;
                state.cancelled = false;
                state.completed = state.hits = state.next_row = state.first_row = 0;
                state.total = options.count;
                state.per_map = options.plan.trials_per_map();
                state.keep_all = options.plan.keep_all();
                state.prefer = recipe ? "score" : options.plan.games ? options.plan.prefer : "";
                state.stats.candidates = state.stats.scheduled = state.stats.trials = state.stats.passed =
                    0;
                state.best.clear();
                state.rate = 0;
                state.error.clear();
                state.header = header;
                state.file = options.csv;
                if (!reverse) state.scan_form = request.body;
                state.rows.clear();
                state.started = Clock::now();
            }
            worker = std::thread([&state, options = std::move(options), token = state.cancel.get_token()] {
                int result = 0;
                std::string failure;
                try {
                    result = batch(
                        options,
                        [&](const ScanUpdate &update) {
                            std::lock_guard lock(state.mutex);
                            state.completed = update.completed;
                            state.hits = update.hits;
                            state.rate = update.rate;
                            append_result_rows(state, update.rows);
                            // 独立于最近记录缓存。相同优先级按地图输入顺序、图内排名依次保留。
                            for (const auto &row : update.ranked) {
                                auto &best = state.best;
                                auto pos = std::upper_bound(
                                    best.begin(), best.end(), row.rank,
                                    [](const Rank &key, const RankedRow &r) { return key < r.rank; });
                                if (pos == best.end() && best.size() >= 250) continue;
                                best.insert(pos, row);
                                if (best.size() > 250) best.pop_back();
                            }
                        },
                        token, &state.stats);
                } catch (const std::exception &e) {
                    failure = e.what();
                } catch (...) {
                    failure = "扫描任务遇到未知错误";
                }
                std::lock_guard lock(state.mutex);
                state.ended = Clock::now();
                state.running = false;
                state.finished = true;
                state.cancelled = result == 130;
                state.error = std::move(failure);
            });
            std::string payload = "{\"jobId\":" + json(state.file.stem().string()) +
                                  ",\"total\":" + std::to_string(total) + ",\"header\":" + json(header) + '}';
            respond(socket, 202, "application/json; charset=utf-8", payload);
        } else {
            respond(socket, 404, "application/json; charset=utf-8", json_error("没有这个本机服务入口"));
        }
    } catch (const std::exception &e) {
        respond(socket, 400, "application/json; charset=utf-8", json_error(e.what()));
    }
}
} // 匿名命名空间
int run_server(unsigned short port, bool open_browser) {
    Runtime runtime;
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
    (void)open_browser;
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
    auto url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/";
    std::cout << "文明 VI 种子实验室已启动：" << url << "\n按 Ctrl+C 结束服务。\n" << std::flush;
#ifdef _WIN32
    if (open_browser && reinterpret_cast<INT_PTR>(ShellExecuteA(nullptr, "open", url.c_str(), nullptr,
                                                               nullptr, SW_SHOWNORMAL)) <= 32)
        std::cerr << "未能自动打开浏览器，请手动访问上面的地址。\n";
#endif
    Workspace maps, starts, recipes;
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
        handle(client, maps, starts, recipes);
        close_socket(client);
    }
    close_socket(listener);
    return 0;
}
} // namespace seedlab::cli
