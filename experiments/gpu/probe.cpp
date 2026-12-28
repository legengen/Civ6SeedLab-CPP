#include "pipeline.hpp"
#include "areas.hpp"
#ifdef SEEDLAB_ENABLE_PROFILING
#include "presentation/profile.hpp"
#endif
#include "reverse.hpp"
#include <charconv>
#include <chrono>
#include <iostream>

namespace {
using namespace seedlab;
using namespace mapgpu;
const StartConfig qin{"QIN", 93300000};

template <class T> void compare(const T &a, const T &b, std::string_view label) {
    auto diff = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    if (diff.first != a.end() || diff.second != b.end())
        throw std::runtime_error(std::string(label) +
                                 " 首处差异下标=" + std::to_string(diff.first - a.begin()));
}
void verify_fields(const Config &cfg, const Plan &plan, U seed, const Snapshot &snap,
                   const std::vector<Noise> &raw, int i, int n) {
    const auto &size = map_size(cfg.size);
    const int W = size.width, H = size.height;
    const bool plateau = plan.entry == Plateau, wrap = wraps_x(cfg.script);
    const auto edge = wrap ? Field::Edge::wrap : Field::Edge::open;
    Random rng{seed};
    auto test = [](const Field &f, const Noise &v, const char *label) {
        compare(std::span<const B>(f.z), std::span<const B>(v.z, f.z.size()), label);
    };
    if (plan.entry == Land) {
        rng.skip(snap.calls[0]);
        if (rng.state != snap.inputState) throw std::runtime_error("造陆前缀终态不符");
    } else if (plan.entry == Basin) {
        Field ocean(plan.localWidth, plan.localHeight, 64, 1);
        const int grain = 1 + rng.next(2);
        ocean.fill(rng, Field::Edge::polar, grain);
        test(ocean, raw[5 * i], "内海局部分形");
    } else {
        for (int k = 0; k < 3; ++k) {
            Field field(W, H, plan.layers[k].height, plan.layers[k].grain);
            field.fill(rng, plateau ? Field::Edge::open : edge);
            test(field, raw[5 * i + k], "底图分形");
        }
    }
    if (rng.calls != snap.calls[0]) throw std::runtime_error("造陆抽数不符");
    if (!plateau) {
        for (int k = 3; k < 5; ++k) {
            Field field(W, H, 64, 3);
            field.fill(rng, edge);
            test(field, raw[5 * i + k], "构造分形");
        }
    }
    const auto &r = plan.entry == Land ? snap.relief : plan.relief;
    for (int k = plateau ? 2 : 3; k < (plateau ? 3 : 5); ++k) {
        Field field(W, H, plateau ? 32 : 64, 3);
        std::copy_n(raw[5 * i + k].z, field.z.size(), field.z.begin());
        field.ridge(rng, r.plates, r.ridge, r.weight, wrap && !plateau);
        test(field, raw[5 * n + 5 * i + k], "山脊");
    }
    if (rng.calls != snap.calls[1]) throw std::runtime_error("山脊抽数不符");
    rng.skip(snap.calls[2] - snap.calls[1]);
    if (rng.state != snap.coastState) throw std::runtime_error("沿海降山终态不符");
    rng.skip(snap.calls[3] - snap.calls[2]);
    if (rng.state != snap.lonelyState) throw std::runtime_error("孤峰终态不符");
    if (!plan.temperature) rng.next(3);
    const int fields = plan.radial ? 2 : 3;
    for (int k = 0; k < fields; ++k) {
        Field f(W, H, 64, 3);
        f.fill(rng, edge);
        test(f, raw[10 * n + fields * i + k], "气候分形");
    }
}
#ifdef SEEDLAB_CUDA_DRAINAGE
// 不只核验最终河道：即使一格在样本中没走到，也要逐格核对初始分区、临水和评分。
void verify_drainage(const Grid &grid, const Map &a, const Geography &geo) {
    if (geo.changes == ReplayBorder || a.script == MapScript::Highlands || a.script == MapScript::InlandSea)
        return;
    Layer kind(grid.n);
    Ints labels(grid.n), sizes(grid.n);
    for (int i = 0; i < grid.n; ++i) kind[i] = !a.land[i] ? 0 : a.elevation[i] == 2 ? 2 : 1;
    label_areas(grid, kind, labels, sizes);
    auto height = [&](int i) { return a.land[i] ? a.elevation[i] + 2 : 1; };
    for (int i = 0; i < grid.n; ++i) {
        int score = 20 * height(i);
        bool water = false, lake = false;
        for (int j : grid.links[i]) {
            if (j == grid.off) {
                score += 40;
                continue;
            }
            water |= !a.land[j];
            lake |= bool(a.lake[j]);
            score += height(j) + 4 * (a.biome[j] == 4 && !a.elevation[j]);
        }
        const int packed = (i == labels[i] ? ActionStep + sizes[i] : labels[i]) |
                           (water << 14) | ((kind[i] == 1 && lake) << 15);
        if (packed != geo.riverZones[i] || score != geo.riverScores[i])
            throw std::runtime_error("河源静态层不符，格号=" + std::to_string(i));
    }
}
#endif
void verify_map(Engine &cpu, Engine &mixed, std::int32_t seed, const Snapshot &snap, const Geography &geo,
                const StartConfig &start) {
    const auto &a = GpuBridge::terrain(cpu, seed, nullptr);
    const auto &b = GpuBridge::terrain(mixed, seed, &snap);
    const int N = a.count();
    if (a.landmass.attempts != b.landmass.attempts || a.landmass.land != b.landmass.land ||
        a.landmass.largest != b.landmass.largest)
        throw std::runtime_error("造陆统计不符");
    compare(a.land, b.land, "海陆");
    compare(a.elevation, b.elevation, "海拔");
    compare(a.biome, b.biome, "气候");
    if (GpuBridge::rng(cpu).state != snap.climateState ||
        !std::equal(a.calls.begin(), a.calls.begin() + 5, b.calls.begin()))
        throw std::runtime_error("气候终态或前五段抽数不符");
    GpuBridge::volcanoes(cpu, nullptr);
#ifdef SEEDLAB_METAL
    // 核验全部候选的顺序，即使漏掉的格子恰好被前一座火山阻挡也能发现。
    // CPU 已算出边界，混合端此时仍是抽签前的原始海拔。
    int k = 0;
    for (int i : GpuBridge::grid(cpu).columns) {
        if (!a.land[i] || (!a.boundary[i] && (b.elevation[i] != 2 || a.continent[i] < 0))) continue;
        if (k >= geo.candidateCount || geo.candidates[k] != i)
            throw std::runtime_error("边界候选顺序不符，格号=" + std::to_string(i));
        ++k;
    }
    if (k != geo.candidateCount) throw std::runtime_error("边界候选数量不符");
#endif
    GpuBridge::volcanoes(mixed, &geo);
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
        GpuBridge::rng(cpu).state != GpuBridge::rng(mixed).state)
        throw std::runtime_error("大陆或火山终态不符");
#ifdef SEEDLAB_CUDA_DRAINAGE
    verify_drainage(GpuBridge::grid(cpu), a, geo);
#endif
    GpuBridge::finish(cpu);
    GpuBridge::finish(mixed, &geo);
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
    const auto x = cpu.predict_starts(start), y = mixed.predict_starts(start);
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
// 在已经交付第一批时停止。此前已预取全部槽，只允许排空余下批次，不能跳过或重复。
void verify_scheduler(Device &gpu, const Config &cfg) {
    gpu.configure(cfg);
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
void verify(Device &gpu, const Config &config, int count, int batch, bool matrix = false) {
    if (!matrix) verify_scheduler(gpu, config);
    int tested = 0, fields = 0;
    for (int temp = 1; temp <= 3; ++temp)
        for (int sea = 1; sea <= 3; ++sea) {
            auto cfg = config;
            cfg.temperature = temp;
            cfg.sea = sea;
            cfg.world_age = 1 + (temp + sea) % 3;
            cfg.rainfall = 1 + (temp * 3 + sea) % 4;
            cfg.resources = sea;
            cfg.start = temp;
            cfg.ley = (temp + sea) % 2 == 0;
            if (sea == 1) cfg.excluded_wonders = 1ull << 15;
            const StartConfig start{temp == 1 ? "TOMYRIS" : temp == 2 ? "QIN" : "KUPE", 93300000 + sea};
            gpu.configure(cfg);
            const auto plan = make_plan(cfg);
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
                auto input = gpu.input(0, n);
                for (int i = 0; i < int(input.size()); ++i)
                    GpuBridge::prepare(mixed, std::int32_t(base + i), input[i]);
                gpu.submit(0, base, n, true, done < 6 ? &raw : nullptr);
                auto results = gpu.wait(0);
                for (int i = 0; i < n; ++i) {
                    const auto seed = std::int32_t(base + i);
                    try {
                        if (!raw.empty()) {
                            verify_fields(cfg, plan, base + i, results.terrain[i], raw, i, n);
                            ++fields;
                        }
                        verify_map(cpu, mixed, seed, results.terrain[i], results.geography[i], start);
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
    std::cout << "map=" << map_info(config.script).key << " size=" << config.size << " verified=" << tested
              << " field_sets=" << fields << " configs=9\n";
}

// 用与 scan 相同的开局判定和资源统计，跳过 CSV 序列化。缺少目标奇观的地图不做开局。
cli::Options horse_options(const Config &cfg) {
    cli::Options o;
    o.config = cfg;
    o.start = {"TOMYRIS", 93300000, map_size(cfg.size).ai, map_size(cfg.size).minors};
    o.wonder = 45;
    o.max_distance = 6;
    o.goods = true;
    o.around_start = true;
    o.radius = o.horses = 10;
    return o;
}
constexpr std::string_view stages[] = {"terrain", "volcanoes", "wonders", "starts", "horses"};
struct Options {
    Config config;
    int matrix = 0;
    int count = 4096, batch = default_batch(), threads = 16, rounds = 4, verify = 0;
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
        if (name == "--map") {
            o.config.script = parse_map_script(val);
            continue;
        }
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
        if (name == "--size")
            o.config.size = map_size(value).id;
        else if (name == "--matrix" && value > 0 && value <= 100000)
            o.matrix = value;
        else if (name == "--first")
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
Digest process(const cli::Options &horses, Engine &engine, Stage stage, std::int32_t seed,
               const Snapshot *snap, const Geography *geo) {
    if (stage == Stage::terrain || stage == Stage::volcanoes || snap)
        GpuBridge::terrain(engine, seed, snap);
    if (stage == Stage::terrain) return {GpuBridge::rng(engine).state, 0};
    if (stage == Stage::volcanoes || snap) GpuBridge::volcanoes(engine, geo);
    if (stage == Stage::volcanoes) return {GpuBridge::rng(engine).state, 0};
    const auto &map = snap ? GpuBridge::finish(engine, geo) : engine.generate(seed);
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
// 计时含首批提交、回传和尾批排空。生产者在主线程使用 GPU 上下文，锁内不操作驱动。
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
                  << " prepare_wait_ms=" << Ms(stats.prepare).count()
                  << " backpressure_ms=" << Ms(stats.backpressure).count()
                  << " kernels_ms=" << stats.device.kernels_ms << " d2h_ms=" << stats.device.download_ms
                  << '\n';
#ifdef SEEDLAB_ENABLE_PROFILING
        const auto total = pool.take_profile();
        cli::print_profile(std::cerr, std::span(&total, 1), count);
#endif
    }
    return count / std::chrono::duration<double>(duration).count();
}
void benchmark(Device &gpu, const Options &o) {
    const auto &cfg = o.config;
    gpu.configure(cfg);
    std::vector<Digest> ref(o.count), actual(o.count);
    // 异常时先退出线程池，再销毁结果向量及设备缓冲。
    Workers<Digest> pool(
        cfg, o.threads, o.chunk, o.profile,
        [horses = horse_options(cfg)](Engine &e, auto... args) { return process(horses, e, args...); });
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
} // 匿名命名空间
int main(int argc, char **argv) {
    try {
        if (argc >= 2 && std::string_view(argv[1]) == "scan")
            return seedlab::cli::gpu_scan(seedlab::cli::parse_scan_command(argc, argv));
        if (argc == 2 && std::string_view(argv[1]) == "--help") {
            std::cout << "多地图 GPU 实验：\n"
                         "  "
                      << argv[0]
                      << " scan --first 190000 --count 8192 --threads 16 --wonder 45 --csv hits.csv\n"
                         "  "
                      << argv[0]
                      << " --map lakes --size 5 --verify 257 --batch 63\n"
                         "  --matrix 5 逐图、逐尺寸核验（每项九种气候组合）\n"
                         "  "
                      << argv[0]
                      << " --stage all --count 8192 --threads 16 --batch 192 --chunk 2 --rounds 2 "
                         "--profile 1\n"
                         "scan 复用普通连续种子筛选参数，不支持清单或反查；不带 scan 则做 CPU 对照。\n";
            return 0;
        }
        const auto o = parse(argc, argv);
        auto t = Clock::now();
        if (o.matrix) {
            int checked = 0;
            for (const auto &size : map_sizes()) {
                for (bool wrap : {true, false}) {
                    Config cfg;
                    cfg.size = size.id;
                    cfg.script = wrap ? MapScript::Lakes : MapScript::InlandSea;
                    Device gpu(cfg, o.batch);
                    for (const auto &map : map_scripts()) {
                        if (wraps_x(map.script) != wrap) continue;
                        cfg.script = map.script;
                        try {
                            verify(gpu, cfg, o.matrix, o.batch, true);
                            ++checked;
                        } catch (const std::exception &e) {
                            throw std::runtime_error(std::string(map.key) +
                                                     " size=" + std::to_string(size.id) + " " + e.what());
                        }
                    }
                }
            }
            std::cout << "matrix=" << checked << " verified=" << checked * 9 * o.matrix << '\n';
            return 0;
        }
        Device gpu(o.config, o.batch, o.profile);
        std::cerr << "init_ms=" << std::chrono::duration<double, std::milli>(Clock::now() - t).count()
                  << '\n';
        if (o.verify)
            verify(gpu, o.config, o.verify, o.batch);
        else
            benchmark(gpu, o);
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
