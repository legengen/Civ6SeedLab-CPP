#include "device.hpp"
#include "maps/generator.hpp"
#include "reverse.hpp"
#include <atomic>
#include <barrier>
#include <charconv>
#include <chrono>
#include <iostream>
#include <thread>

namespace seedlab {
struct CudaProbe {
    static const Map &terrain(Engine &engine, std::int32_t seed, const lakes::Snapshot *prefix) {
        auto &e = *engine.impl;
        if (e.cfg.script != MapScript::Lakes || e.w != lakes::W || e.h != lakes::H)
            throw std::invalid_argument("仅支持巨大千湖");
        e.begin_generation(seed);
        auto &m = e.map;
        if (!prefix) {
            e.generator->generate(m, e.rng);
            return m;
        }
        m.landmass = {};
        std::copy_n(prefix->land, e.n + 2, m.land.begin());
        std::copy_n(prefix->elevation, e.n + 2, m.elevation.begin());
        std::copy_n(prefix->biome, e.n + 2, m.biome.begin());
        std::copy_n(prefix->calls, 3, m.calls.begin());
        e.rng = {prefix->coastState, prefix->calls[2]};
        e.generator->lonely_mountains(m, e.rng, 11);
        if (e.rng.calls != prefix->calls[3] || e.rng.state != prefix->lonelyState)
            throw std::runtime_error("孤峰随机数接续错误：" + std::to_string(seed));
        m.calls[4] = prefix->calls[4];
        e.rng = {prefix->climateState, prefix->calls[4]};
        return m;
    }
    static Random rng(const Engine &engine) { return engine.impl->rng; }
    static const Map &finish(Engine &engine) {
        return engine.impl->finish_generation(engine.impl->cfg.excluded_wonders);
    }
};
} // 命名空间 seedlab
namespace {
using namespace seedlab;
using namespace lakes;
using Clock = std::chrono::steady_clock;
const StartConfig qin{"QIN", 93300000};

template <class T> void compare(const T &a, const T &b, std::string_view label) {
    auto diff = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    if (diff.first != a.end() || diff.second != b.end())
        throw std::runtime_error(std::string(label) +
                                 " 首处差异下标=" + std::to_string(diff.first - a.begin()));
}
void verify_fields(U seed, const Snapshot &snap, const std::vector<Noise> &raw, int i, int n) {
    Random rng{seed};
    auto test = [](const Field &f, const Noise &v, const char *label) {
        compare(std::span<const B>(f.z), std::span<const B>(v.z, f.z.size()), label);
    };
    for (int k = 0; k < 5; ++k) {
        Field field(W, H, k ? 64 : 32, k == 1 ? 4 : k == 2 ? 5 : 3);
        field.fill(rng);
        test(field, raw[5 * i + k], "分形");
    }
    for (int k = 3; k < 5; ++k) {
        Field field(W, H, 64, 3);
        std::copy_n(raw[5 * i + k].z, field.z.size(), field.z.begin());
        field.ridge(rng, Plates, 10, 5);
        test(field, raw[5 * n + 5 * i + k], "山脊");
    }
    if (rng.calls != snap.calls[1]) throw std::runtime_error("山脊抽数不符");
    rng = {snap.lonelyState, snap.calls[3]};
    for (int k = 0; k < 3; ++k) {
        Field f(W, H, 64, 3);
        f.fill(rng);
        test(f, raw[10 * n + 3 * i + k], "气候分形");
    }
}
void verify_map(Engine &cpu, Engine &mixed, std::int32_t seed, const Snapshot &snap) {
    const auto &a = CudaProbe::terrain(cpu, seed, nullptr);
    const auto &b = CudaProbe::terrain(mixed, seed, &snap);
    compare(a.land, b.land, "海陆");
    compare(a.elevation, b.elevation, "海拔");
    compare(a.biome, b.biome, "气候");
    if (CudaProbe::rng(cpu).state != snap.climateState ||
        !std::equal(a.calls.begin(), a.calls.begin() + 5, b.calls.begin()))
        throw std::runtime_error("气候终态或前五段抽数不符");
    CudaProbe::finish(cpu);
    CudaProbe::finish(mixed);
    auto layers = [&] {
        compare(a.land, b.land, "海陆");
        compare(a.elevation, b.elevation, "海拔");
        compare(a.biome, b.biome, "气候");
        compare(a.continent, b.continent, "大陆");
        compare(a.continent_ids, b.continent_ids, "大陆编号");
        compare(a.boundary, b.boundary, "大陆边界");
        compare(a.volcanoes, b.volcanoes, "火山");
        compare(a.lake, b.lake, "湖");
        compare(a.rivers, b.rivers, "河流");
        compare(a.wet, b.wet, "临水");
        compare(a.fresh, b.fresh, "淡水");
        compare(a.feature, b.feature, "地貌");
        compare(a.wonder, b.wonder, "奇观");
    };
    layers();
    if (a.calls != b.calls || a.state != b.state || a.wonders.size() != b.wonders.size() ||
        a.effective_rainfall != b.effective_rainfall)
        throw std::runtime_error("奇观终点不符");
    for (std::size_t k = 0; k < a.wonders.size(); ++k) {
        if (a.wonders[k].id != b.wonders[k].id) throw std::runtime_error("奇观顺序不符");
        compare(a.wonders[k].tiles(), b.wonders[k].tiles(), "奇观占格");
    }
    const auto x = cpu.predict_starts(qin), y = mixed.predict_starts(qin);
    layers();
    compare(a.resource, b.resource, "天然资源");
    compare(a.lowland, b.lowland, "低地");
    compare(x.land_starts, y.land_starts, "出生区域");
    compare(x.seats, y.seats, "主要文明");
    compare(x.minor_starts, y.minor_starts, "城邦");
    compare(x.estimated_resource, y.estimated_resource, "开局资源");
    compare(x.major_fallback, y.major_fallback, "文明回退");
    compare(x.minor_fallback, y.minor_fallback, "城邦回退");
    if (a.resource_calls != b.resource_calls || a.resource_state != b.resource_state ||
        x.state != y.state || x.roster_state != y.roster_state || x.calls != y.calls ||
        x.player_ties != y.player_ties || x.ocean_start != y.ocean_start ||
        x.overlapping_starts != y.overlapping_starts || x.leaders.size() != y.leaders.size())
        throw std::runtime_error("开局终态不符");
    for (std::size_t k = 0; k < x.leaders.size(); ++k)
        if (x.leaders[k].key != y.leaders[k].key) throw std::runtime_error("领袖顺序不符");
}
void verify(Device &gpu, int count, int batch) {
    int tested = 0, fields = 0;
    for (int temp = 1; temp <= 3; ++temp)
        for (int sea = 1; sea <= 3; ++sea) {
            Config cfg;
            cfg.temperature = temp;
            cfg.sea = sea;
            cfg.world_age = temp;
            cfg.rainfall = 1 + (temp + sea) % 4;
            cfg.resources = sea;
            cfg.start = temp;
            gpu.configure(temp, sea);
            if (!tested) gpu.verify_draws();
            Engine cpu(cfg), mixed(cfg);
            // 覆盖有符号与无符号回绕、重复输入、超出一个批次的尾数，以及不相交的常规种子段。
            for (int done = 0; done < count;) {
                constexpr U edges[] = {0x7fffffffu, 0x80000000u, 0xffffffffu, 0u, 0u};
                const U base = done < 5 ? edges[done] : 610000u + 1000000u * (3 * temp + sea) + done;
                const int n = std::min({batch, count - done,
                                        done < 4    ? 2 - done % 2
                                        : done == 4 ? 1
                                                    : batch});
                std::vector<Noise> raw;
                gpu.submit(0, base, n, done < 6 ? &raw : nullptr);
                auto results = gpu.wait(0);
                for (int i = 0; i < n; ++i) {
                    const auto seed = std::int32_t(base + i);
                    try {
                        if (!raw.empty()) {
                            verify_fields(base + i, results[i], raw, i, n);
                            ++fields;
                        }
                        verify_map(cpu, mixed, seed, results[i]);
                    } catch (const std::exception &e) {
                        throw std::runtime_error("种子=" + std::to_string(seed) +
                                                 " 气温=" + std::to_string(temp) +
                                                 " 海平面=" + std::to_string(sea) + " " + e.what());
                    }
                    ++tested;
                }
                done += n;
            }
        }
    std::cout << "verified=" << tested << " field_sets=" << fields << " configs=9\n";
}

// 用与 scan 相同的开局判定和资源统计，跳过 CSV 序列化。缺少目标奇观的地图不做开局。
const cli::Options horses = [] {
    cli::Options o;
    o.start = {"TOMYRIS", 93300000, 11, 18};
    o.wonder = 45;
    o.max_distance = 6;
    o.goods = true;
    o.radius = o.horses = 10;
    return o;
}();
enum class Stage { terrain, wonders, starts, horses };
constexpr std::string_view stages[] = {"terrain", "wonders", "starts", "horses"};
struct Options {
    int count = 4096, batch = 512, threads = 16, rounds = 4, verify = 0;
    std::int32_t first = 190000;
    std::string_view stage = "all";
};
Options parse(int argc, char **argv) {
    Options o;
    for (int k = 1; k < argc; k += 2) {
        if (k + 1 == argc) throw std::invalid_argument("选项缺少值");
        const std::string_view name = argv[k], val = argv[k + 1];
        if (name == "--stage") {
            if (val != "all" && std::find(std::begin(stages), std::end(stages), val) == std::end(stages))
                throw std::invalid_argument("--stage 应为 terrain、wonders、starts、horses 或 all");
            o.stage = val;
            continue;
        }
        int value;
        auto end = val.data() + val.size();
        auto [ptr, err] = std::from_chars(val.data(), end, value);
        if (err != std::errc() || ptr != end) throw std::invalid_argument("无效整数：" + std::string(val));
        if (name == "--first")
            o.first = value;
        else if (name == "--verify" && value > 0 && value <= 100000)
            o.verify = value;
        else if (name == "--count" && value > 0 && value <= 10000000)
            o.count = value;
        else if (name == "--batch" && value > 0 && value <= 4096)
            o.batch = value;
        else if (name == "--threads" && value > 0 && value <= 128)
            o.threads = value;
        else if (name == "--rounds" && value > 0 && value <= 100)
            o.rounds = value;
        else
            throw std::invalid_argument("未知选项或数值越界：" + std::string(name));
    }
    return o;
}
struct Digest {
    U checksum{}, wonders{}, hits{};
    bool operator==(const Digest &) const = default;
};
Digest process(Engine &engine, Stage stage, std::int32_t seed, const Snapshot *snap) {
    if (stage == Stage::terrain || snap) CudaProbe::terrain(engine, seed, snap);
    if (stage == Stage::terrain) return {CudaProbe::rng(engine).state, 0};
    const auto &map = snap ? CudaProbe::finish(engine) : engine.generate(seed);
    Digest result{map.state, U(map.wonders.size())};
    if (stage == Stage::starts) {
        auto s = engine.predict_starts(qin);
        result.checksum = s.state + U(s.player());
    }
    if (stage == Stage::horses) {
        if (const auto *w = map.find(horses.wonder)) {
            auto s = engine.predict_starts(horses.start);
            auto match = cli::evaluate(engine, map, horses, w, nullptr, horses.config, horses.start, s, {});
            result.checksum = s.state + U(s.player());
            result.hits = match.has_value();
        }
    }
    return result;
}
// 两条路径共用相同的常驻工作线程。CPU 基准可一次领取全部输入，混合路径按已回传的批次领取。
class Workers {
    std::vector<Engine> engines;
    std::vector<std::thread> workers;
    std::vector<std::exception_ptr> errors;
    std::barrier<> gate;
    std::atomic<int> cursor{0};
    std::span<Digest> output;
    std::span<const Snapshot> input;
    Stage stage{};
    U first{};
    void run(int index) {
        while (true) {
            gate.arrive_and_wait();
            if (output.empty()) return;
            try {
                for (;;) {
                    const int begin = cursor.fetch_add(2, std::memory_order_relaxed);
                    if (begin >= int(output.size())) break;
                    for (int i = begin; i < std::min(begin + 2, int(output.size())); ++i)
                        output[i] = process(engines[index], stage, std::int32_t(first + i),
                                            input.empty() ? nullptr : &input[i]);
                }
            } catch (...) {
                errors[index] = std::current_exception();
            }
            gate.arrive_and_wait();
        }
    }

  public:
    explicit Workers(int n) : engines(n), errors(n), gate(n + 1) {
        workers.reserve(n);
        try {
            for (int i = 0; i < n; ++i) workers.emplace_back([this, i] { run(i); });
        } catch (...) {
            for (int i = int(workers.size()); i < n; ++i) gate.arrive_and_drop();
            stop();
            throw;
        }
    }

  private:
    void stop() {
        output = {};
        gate.arrive_and_wait();
        for (auto &t : workers) t.join();
    }

  public:
    ~Workers() { stop(); }
    void dispatch(Stage target, U start, std::span<Digest> out, std::span<const Snapshot> snapshots = {}) {
        cursor = 0;
        first = start;
        output = out;
        input = snapshots;
        stage = target;
        gate.arrive_and_wait();
        gate.arrive_and_wait();
        for (auto &error : errors)
            if (error) std::rethrow_exception(error);
    }
};
// 计时从第一批提交到最后一个工作线程完成。没有提前把本轮地图生成到显存。
double measure(Workers &pool, Device *gpu, Stage stage, U first, int batch, std::span<Digest> out) {
    const auto begin = Clock::now();
    if (!gpu)
        pool.dispatch(stage, first, out);
    else {
        const int count = int(out.size());
        auto submit = [&](int k) {
            if (k * batch < count)
                gpu->submit(k % 2, first + k * batch, std::min(batch, count - k * batch));
        };
        submit(0);
        for (int k = 0; k * batch < count; ++k) {
            submit(k + 1);
            const auto inputs = gpu->wait(k % 2);
            pool.dispatch(stage, first + k * batch, out.subspan(k * batch, inputs.size()), inputs);
        }
    }
    return out.size() / std::chrono::duration<double>(Clock::now() - begin).count();
}
void benchmark(Device &gpu, const Options &o) {
    Config cfg;
    gpu.configure(cfg.temperature, cfg.sea);
    Workers pool(o.threads);
    std::vector<Digest> ref(o.count), actual(o.count);
    auto warm = std::min(o.count, 2 * o.batch);
    std::cout << "stage,threads,batch,count,first,round,backend,maps_per_sec,checksum,wonders,hits\n";
    for (auto stage : {Stage::terrain, Stage::wonders, Stage::starts, Stage::horses}) {
        auto name = stages[int(stage)];
        if (o.stage != "all" && o.stage != name) continue;
        measure(pool, nullptr, stage, 0u - warm, o.batch, std::span(ref).first(warm));
        measure(pool, &gpu, stage, 0u - warm, o.batch, std::span(actual).first(warm));
        if (!std::equal(ref.begin(), ref.begin() + warm, actual.begin()))
            throw std::runtime_error("预热不一致");
        for (int r = 0; r < o.rounds; ++r) {
            for (int side = 0; side < 2; ++side) {
                const bool mixed = (side + r) % 2;
                auto &v = mixed ? actual : ref;
                const double speed = measure(pool, mixed ? &gpu : nullptr, stage, U(o.first), o.batch, v);
                Digest sum;
                for (auto x : v) {
                    sum.checksum += x.checksum;
                    sum.wonders += x.wonders;
                    sum.hits += x.hits;
                }
                std::cout << name << ',' << o.threads << ',' << o.batch << ',' << o.count << ',' << o.first
                          << ',' << r + 1 << ',' << (mixed ? "hybrid" : "cpu") << ',' << speed << ','
                          << sum.checksum << ',' << sum.wonders << ',' << sum.hits << std::endl;
            }
            compare(ref, actual, "批量逐种子校验");
        }
    }
}
} // 匿名命名空间
int main(int argc, char **argv) {
    try {
        const auto o = parse(argc, argv);
        auto t = Clock::now();
        Device gpu(o.batch);
        std::cerr << "init_ms=" << std::chrono::duration<double, std::milli>(Clock::now() - t).count()
                  << '\n';
        if (o.verify)
            verify(gpu, o.verify, o.batch);
        else
            benchmark(gpu, o);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
