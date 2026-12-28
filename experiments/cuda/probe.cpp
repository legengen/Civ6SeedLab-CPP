#include "maps/generator.hpp"
#include "pipeline.hpp"
#include "reverse.hpp"
#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>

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
        std::copy_n(prefix->calls, 5, m.calls.begin());
        e.rng = {prefix->climateState, prefix->calls[4]};
        return m;
    }
    static Random rng(const Engine &engine) { return engine.impl->rng; }
    static void volcanoes(Engine &engine, const lakes::Geography *geo) {
        auto &e = *engine.impl;
        if (!geo) {
            e.continents();
            e.volcanoes();
            return;
        }
        if (geo->count < 0 || geo->count > lakes::Continents + 1 || geo->changes < 0 || geo->changes > e.n)
            throw std::runtime_error("无效的大陆分区结果");
        auto &m = e.map;
        // 大陆空间划分不读取随机数或实际编号。编号洗牌仍由 CPU 从气候终态准确接续。
        e.draw_continent_ids();
        m.continent_ids.resize(geo->count);
        std::copy_n(geo->continent, e.n + 2, m.continent.begin());
        std::copy_n(geo->lake, e.n, m.lake.begin());
        std::copy_n(geo->boundary, e.n, m.boundary.begin());
        m.boundary[e.n] = m.boundary[e.off] = m.lake[e.n] = m.lake[e.off] = 0;
        m.volcanoes.clear();
        std::fill(e.bytes[0].begin(), e.bytes[0].end(), 0);
        Engine::Impl::VolcanoPools pools;
        for (int k = 0; k < geo->changes; ++k) {
            const int word = geo->actions[k], i = word % lakes::ActionStep;
            if (i >= e.n) throw std::runtime_error("无效的边界动作格号");
            switch (word - i) {
            case lakes::Hill:
                m.elevation[i] = 1;
                break;
            case lakes::Mountain:
                m.elevation[i] = 2;
                break;
            case lakes::Erupt:
                e.place_volcano(i);
                break;
            case lakes::Inland:
                pools.at(m.continent[i]).push_back(i);
                break;
            default:
                throw std::runtime_error("无效的边界动作");
            }
        }
        e.rng = {geo->state, geo->calls};
        e.complete_volcanoes(e.volcano_target(geo->land), pools);
    }
    static const Map &finish(Engine &engine) {
        return engine.impl->finish_after_volcanoes(engine.impl->cfg.excluded_wonders);
    }
};
} // 命名空间 seedlab
namespace {
using namespace seedlab;
using namespace lakes;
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
    rng.skip(snap.calls[2] - snap.calls[1]);
    if (rng.state != snap.coastState) throw std::runtime_error("沿海降山终态不符");
    rng.skip(snap.calls[3] - snap.calls[2]);
    if (rng.state != snap.lonelyState) throw std::runtime_error("孤峰终态不符");
    for (int k = 0; k < 3; ++k) {
        Field f(W, H, 64, 3);
        f.fill(rng);
        test(f, raw[10 * n + 3 * i + k], "气候分形");
    }
}
void verify_map(Engine &cpu, Engine &mixed, std::int32_t seed, const Snapshot &snap, const Geography &geo) {
    const auto &a = CudaProbe::terrain(cpu, seed, nullptr);
    const auto &b = CudaProbe::terrain(mixed, seed, &snap);
    compare(a.land, b.land, "海陆");
    compare(a.elevation, b.elevation, "海拔");
    compare(a.biome, b.biome, "气候");
    if (CudaProbe::rng(cpu).state != snap.climateState ||
        !std::equal(a.calls.begin(), a.calls.begin() + 5, b.calls.begin()))
        throw std::runtime_error("气候终态或前五段抽数不符");
    CudaProbe::volcanoes(cpu, nullptr);
    CudaProbe::volcanoes(mixed, &geo);
    compare(a.continent, b.continent, "河流前大陆");
    compare(a.lake, b.lake, "河流前湖泊");
    compare(a.boundary, b.boundary, "河流前边界");
    compare(a.elevation, b.elevation, "河流前海拔");
    compare(a.volcanoes, b.volcanoes, "河流前火山");
    if (std::count(a.land.begin(), a.land.begin() + N, 1) != geo.land ||
        std::count_if(a.boundary.begin(), a.boundary.begin() + N, [](int d) { return d != 0; }) !=
            geo.edge ||
        a.continent_ids != b.continent_ids ||
        !std::equal(a.calls.begin(), a.calls.begin() + 8, b.calls.begin()) ||
        CudaProbe::rng(cpu).state != CudaProbe::rng(mixed).state)
        throw std::runtime_error("大陆或火山终态不符");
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
// 在已经交付第一批时停止。三槽此前均已提交，只允许排空另外两批，不能跳过或重复。
void verify_scheduler(Device &gpu) {
    Config cfg;
    gpu.configure(cfg.temperature, cfg.sea, cfg.world_age);
    std::array<U, Slots> rows{};
    {
        Workers<U> pool(cfg, 4, 2, false,
                        [](Engine &, Stage, std::int32_t seed, const Snapshot *s, const Geography *) {
                            if (!s) throw std::runtime_error("缺少已提交的地图");
                            return U(seed);
                        });
        int done = 0;
        pipeline(
            pool, gpu, Stage::terrain, 0xfffffffeu, 10, 1,
            [&](std::uint64_t k, std::size_t n) { return std::span(rows).subspan(k % Slots, n); },
            [&](std::uint64_t k) {
                if (k != U(done) || rows[k % Slots] != 0xfffffffeu + U(done))
                    throw std::runtime_error("停止时发布顺序不符");
                ++done;
            },
            [&] { return done != 0; });
        if (done != Slots) throw std::runtime_error("停止未准确排空在途批次");
    }
    // 工作线程失败须唤醒生产者，退出前先回收其他读者。这里不向设备提交失败样本。
    struct Failure {};
    try {
        Workers<U> pool(cfg, 2, 1, false,
                        [](Engine &, Stage, std::int32_t, const Snapshot *, const Geography *) -> U {
                            throw Failure{};
                        });
        pool.publish(0, Stage::terrain, 0, rows);
        pool.drain();
    } catch (const Failure &) {
        return;
    }
    throw std::runtime_error("工作线程错误未传递");
}
void verify(Device &gpu, int count, int batch) {
    verify_scheduler(gpu);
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
            gpu.configure(temp, sea, cfg.world_age);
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
                gpu.submit(0, base, n, true, done < 6 ? &raw : nullptr);
                auto results = gpu.wait(0);
                for (int i = 0; i < n; ++i) {
                    const auto seed = std::int32_t(base + i);
                    try {
                        if (!raw.empty()) {
                            verify_fields(base + i, results.terrain[i], raw, i, n);
                            ++fields;
                        }
                        verify_map(cpu, mixed, seed, results.terrain[i], results.geography[i]);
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
constexpr int DefaultBatch = 192;
constexpr std::string_view stages[] = {"terrain", "volcanoes", "wonders", "starts", "horses"};
struct Options {
    int count = 4096, batch = DefaultBatch, threads = 16, rounds = 4, verify = 0;
    int chunk = 2;
    bool profile = false;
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
                throw std::invalid_argument(
                    "--stage 应为 terrain、volcanoes、wonders、starts、horses 或 all");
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
        else if (name == "--chunk" && value > 0 && value <= 4096)
            o.chunk = value;
        else if (name == "--profile" && (value == 0 || value == 1))
            o.profile = value != 0;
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
Digest process(Engine &engine, Stage stage, std::int32_t seed, const Snapshot *snap, const Geography *geo) {
    if (stage == Stage::terrain || stage == Stage::volcanoes || snap)
        CudaProbe::terrain(engine, seed, snap);
    if (stage == Stage::terrain) return {CudaProbe::rng(engine).state, 0};
    if (stage == Stage::volcanoes || snap) CudaProbe::volcanoes(engine, geo);
    if (stage == Stage::volcanoes) return {CudaProbe::rng(engine).state, 0};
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
// 计时含首批提交、回传和尾批排空。生产者在主线程使用 CUDA 上下文，锁内不操作驱动。
double measure(Workers<Digest> &pool, Device *gpu, Stage stage, U first, const Options &o,
               std::span<Digest> out) {
    const int batch = o.batch, count = int(out.size());
    PipelineStats stats;
    const auto begin = Clock::now();
    if (!gpu)
        pool.publish(0, stage, first, out);
    else
        stats = pipeline(
            pool, *gpu, stage, first, count, batch,
            [&](std::uint64_t k, std::size_t n) { return out.subspan(k * batch, n); }, [](std::uint64_t) {},
            [] { return false; });
    const auto busy = pool.drain();
    const auto duration = Clock::now() - begin;
    if (o.profile) {
        using Ms = std::chrono::duration<double, std::milli>;
        std::cerr << stages[int(stage)] << (gpu ? " hybrid" : " cpu") << " count=" << count
                  << " ms=" << Ms(duration).count()
                  << " worker_pct=" << 100.0 * busy.count() / duration.count() / o.threads
                  << " wait_ms=" << Ms(stats.wait).count()
                  << " backpressure_ms=" << Ms(stats.backpressure).count()
                  << " kernels_ms=" << stats.device.kernels_ms << " d2h_ms=" << stats.device.download_ms
                  << '\n';
    }
    return count / std::chrono::duration<double>(duration).count();
}
void benchmark(Device &gpu, const Options &o) {
    Config cfg;
    gpu.configure(cfg.temperature, cfg.sea, cfg.world_age);
    std::vector<Digest> ref(o.count), actual(o.count);
    // 异常时先退出线程池，再销毁结果向量及设备缓冲。
    Workers<Digest> pool(cfg, o.threads, o.chunk, o.profile, process);
    auto warm = std::min(o.count, 2 * o.batch);
    std::cout << "stage,threads,batch,count,first,round,backend,maps_per_sec,checksum,wonders,hits\n";
    for (auto stage : {Stage::terrain, Stage::volcanoes, Stage::wonders, Stage::starts, Stage::horses}) {
        auto name = stages[int(stage)];
        if (o.stage != "all" && o.stage != name) continue;
        measure(pool, nullptr, stage, 0u - warm, o, std::span(ref).first(warm));
        measure(pool, &gpu, stage, 0u - warm, o, std::span(actual).first(warm));
        if (!std::equal(ref.begin(), ref.begin() + warm, actual.begin()))
            throw std::runtime_error("预热不一致");
        for (int r = 0; r < o.rounds; ++r) {
            for (int side = 0; side < 2; ++side) {
                const bool mixed = (side + r) % 2;
                auto &v = mixed ? actual : ref;
                const double speed = measure(pool, mixed ? &gpu : nullptr, stage, U(o.first), o, v);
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
std::atomic_bool interrupted{};
static_assert(std::atomic_bool::is_always_lock_free);
void stop_scan(int) {
    interrupted.store(true, std::memory_order_relaxed);
}
// 实际扫描只跑混合后端。每槽最多暂存一批 CSV 行，与扫描总张数无关。
int scan(const cli::Options &o) {
    if (o.config.script != MapScript::Lakes || o.config.size != 5)
        throw std::invalid_argument("CUDA 扫描仅支持巨大千湖");
    if (!o.seeds.empty() || o.plan.games || !o.schemes.empty() || !o.targets.empty())
        throw std::invalid_argument("CUDA 扫描仅支持连续种子普通筛选，请使用 --first 和 --count");
    const int batch = int(std::min<std::uint64_t>(DefaultBatch, o.count));
    Device gpu(batch);
    gpu.configure(o.config.temperature, o.config.sea, o.config.world_age);
    std::array<std::vector<std::string>, Slots> rows;
    Workers<std::string> pool(
        o.config, int(o.threads), 2, false,
        [&](Engine &engine, Stage, std::int32_t seed, const Snapshot *snap, const Geography *geo) {
            CudaProbe::terrain(engine, seed, snap);
            CudaProbe::volcanoes(engine, geo);
            return cli::scan_generated(engine, CudaProbe::finish(engine), seed, o);
        });
    std::ofstream csv;
    if (!o.csv.empty()) {
        if (std::filesystem::exists(o.csv)) throw std::runtime_error("结果文件已存在，请换一个文件名");
        csv.open(o.csv, std::ios::binary);
        if (!csv) throw std::runtime_error("无法创建结果文件");
        csv << "\xef\xbb\xbf";
    }
    std::ostream &out = csv.is_open() ? csv : std::cout;
    out << cli::csv_header(o) << '\n';
    std::signal(SIGINT, stop_scan);
    std::uint64_t hits = 0, completed = 0;
    auto last = Clock::now();
    const auto begin = last;
    auto report = [&](const char *what) {
        last = Clock::now();
        const double seconds = std::chrono::duration<double>(last - begin).count();
        std::cerr << what << "，扫描 " << completed << '/' << o.count << "，命中 " << hits << "，"
                  << (seconds ? completed / seconds : 0) << " 张/秒\n";
    };
    pipeline(
        pool, gpu, Stage::wonders, U(o.first), o.count, batch,
        [&](std::uint64_t k, std::size_t n) {
            auto &slot = rows[k % Slots];
            slot.resize(n);
            return std::span(slot);
        },
        [&](std::uint64_t k) {
            const auto &slot = rows[k % Slots];
            for (const auto &row : slot)
                if (!row.empty()) {
                    out << row;
                    ++hits;
                }
            out.flush();
            if (!out) throw std::runtime_error("写入结果失败");
            completed += slot.size();
            if (Clock::now() - last >= std::chrono::seconds(2)) report("进行中");
        },
        [] { return interrupted.load(std::memory_order_relaxed); });
    report(completed == o.count ? "完成" : "已中止");
    return completed == o.count ? 0 : 130;
}
} // 匿名命名空间
int main(int argc, char **argv) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "scan")
            return scan(seedlab::cli::parse_scan_command(argc, argv));
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout
                << "巨大千湖 CUDA 实验：\n"
                   "  cuda_probe scan --first 190000 --count 8192 --threads 16 --wonder 45 --csv hits.csv\n"
                   "  cuda_probe --verify 257 --batch 63\n"
                   "  cuda_probe --stage all --count 8192 --threads 16 --batch 192 --chunk 2 --rounds 2 "
                   "--profile 1\n"
                   "scan 复用普通连续种子筛选参数，不支持清单或反查；不带 scan 则做 CPU 对照。\n";
            return 0;
        }
        const auto o = parse(argc, argv);
        auto t = Clock::now();
        Device gpu(o.batch, o.profile);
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
