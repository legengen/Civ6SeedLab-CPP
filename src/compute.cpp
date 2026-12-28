#include "compute.hpp"
#ifdef SEEDLAB_GPU_WEB
#include "pipeline.hpp"
#include <iterator>
#endif

namespace seedlab::cli {
unsigned auto_minimum(const Config &cfg) {
#ifdef SEEDLAB_GPU_WEB
    return mapgpu::auto_threshold(cfg);
#else
    (void)cfg;
    return 0;
#endif
}
unsigned compute_cache_version() {
#ifdef SEEDLAB_GPU_WEB
    return mapgpu::compiled_variants.load();
#else
    return 0;
#endif
}
bool cpu_land_prefix(MapScript script) {
#ifdef SEEDLAB_GPU_WEB
    return mapgpu::entry(script) == mapgpu::Land;
#else
    (void)script;
    return true;
#endif
}
ComputeInfo compute_info(const Config &cfg) {
#ifdef SEEDLAB_GPU_WEB
    const auto &gpu = mapgpu::adapter();
    return {gpu.ordinal >= 0, gpu.name, gpu.reason, auto_minimum(cfg)};
#else
    (void)cfg;
    return {false, {}, "此版本仅支持 CPU", 0};
#endif
}
namespace {
std::string cpu_reason(const Options &o, const std::string &requested) {
    if (requested == "cpu") return {};
    if (!o.seeds.empty() || o.plan.games || !o.targets.empty() || o.program)
        return "GPU 暂仅支持连续手动筛选";
    const auto info = compute_info(o.config);
    if (!info.available) return info.reason;
    if (requested == "auto" && o.count < info.auto_min)
        return "本次不足 " + std::to_string(info.auto_min) + " 张，省去显卡启动开销";
    return {};
}
#ifdef SEEDLAB_GPU_WEB
void hybrid_scan(const Options &o, const ProgressCallback &publish, std::stop_token cancel,
                 const std::string &requested, const ComputeUpdate &report) {
    using namespace mapgpu;
    const auto begin = Clock::now();
    std::uint64_t completed = 0, hits = 0;
    const auto rate = [&](auto n) {
        return n / std::max(1e-9, std::chrono::duration<double>(Clock::now() - begin).count());
    };
    report({requested, "initializing", adapter().name});
    try {
        const int batch_size = int(std::min<std::uint64_t>(default_batch(), o.count));
        Device gpu(o.config, batch_size);
        gpu.configure(o.config);
        if (cancel.stop_requested()) return;
        // 出错也先析构工作线程，再释放其读取的设备缓冲区与批次结果。
        std::array<std::vector<MapRows>, Slots> slots;
        Workers<MapRows> pool(o.config, int(o.threads), 2, false,
                              [screen = make_screener(o)](Engine &e, Stage, std::int32_t seed,
                                                          const Snapshot *snap, const Geography *geo) {
                                  GpuBridge::terrain(e, seed, snap);
                                  GpuBridge::volcanoes(e, geo);
                                  return screen(e, GpuBridge::finish(e, geo), seed);
                              });
        report({requested, "gpu", adapter().name});
        pipeline(
            pool, gpu, Stage::wonders, U(o.first), o.count, batch_size,
            [&](std::uint64_t k, std::size_t n) {
                auto &slot = slots[k % Slots];
                slot.resize(n);
                return std::span(slot);
            },
            [&](std::uint64_t k) {
                auto &slot = slots[k % Slots];
                MapRows rows;
                for (auto &map : slot) {
                    if (map.empty()) continue;
                    ++hits; // 多个方案命中同一张图只计一次，结果行全部保留。
                    std::move(map.begin(), map.end(), std::back_inserter(rows));
                }
                completed += slot.size();
                publish({completed, hits, o.count, rate(completed), {}, false, rows, completed});
            },
            [&] { return cancel.stop_requested(); });
        publish({completed, hits, o.count, rate(completed), {}, true});
    } catch (const DeviceError &e) {
        // 丢弃未发布的槽，只从连续前缀之后恢复。存储或筛选异常不能误当成设备故障重试。
        report(
            {requested, completed ? "gpu-cpu" : "cpu", std::string("GPU 不可用，转为 CPU：") + e.what()});
        if (cancel.stop_requested() || completed == o.count) return;
        auto tail = o;
        tail.first = o.seed(completed);
        tail.count -= completed;
        tail.threads = unsigned(std::min<std::uint64_t>(o.threads, tail.count));
        batch(
            tail,
            [&](ScanUpdate u) {
                u.completed += completed;
                u.hits += hits;
                u.total = o.count;
                u.rate = rate(u.completed);
                if (u.checkpoint) u.checkpoint += completed;
                publish(u);
            },
            cancel);
    }
}
#endif
} // 匿名命名空间
void web_scan(const Options &o, const ProgressCallback &publish, std::stop_token cancel, SearchStats &stats,
              const std::string &requested, const ComputeUpdate &report) {
    const auto reason = cpu_reason(o, requested);
#ifdef SEEDLAB_GPU_WEB
    if (requested != "cpu" && reason.empty()) return hybrid_scan(o, publish, cancel, requested, report);
#endif
    report({requested, "cpu", reason});
    batch(o, publish, cancel, &stats);
}
} // 命名空间 seedlab::cli
