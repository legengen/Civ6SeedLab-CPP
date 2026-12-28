#include "device.hpp"
#include "kernel.hpp"
#include "tables.hpp"
#include <cuda.h>
#include <iostream>
#include <nvrtc.h>
#include <string>
namespace mapgpu {
constexpr char compile_standard[] = "--std=c++17", compile_math[] = "--fmad=false";
}
#ifdef SEEDLAB_GPU_WEB
#include "dynamic.hpp"
#include "cache.hpp"
#include <atomic>
#endif

namespace mapgpu {
namespace {
static_assert(sizeof(U) == 4 && sizeof(B) == 1 && Sites % Threads == 0);
void check(CUresult status) {
    if (status == CUDA_SUCCESS) return;
    const char *reason = nullptr;
    cuGetErrorString(status, &reason);
    throw DeviceError(std::string("CUDA：") + (reason ? reason : std::to_string(status)));
}
void check(nvrtcResult status) {
    if (status != NVRTC_SUCCESS) throw DeviceError(nvrtcGetErrorString(status));
}
struct Program {
    nvrtcProgram code{};
    ~Program() {
        if (code) nvrtcDestroyProgram(&code);
    }
    std::vector<char> compile(CUdevice device, const seedlab::Config &cfg) {
        int major, minor;
        check(cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device));
        check(cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device));
        std::string arch = "--gpu-architecture=sm_" + std::to_string(major * 10 + minor);
        const char *options[] = {arch.c_str(), compile_standard, compile_math};
        const auto code_text = kernel_source(cfg, source);
        check(nvrtcCreateProgram(&code, code_text.c_str(), "maps.cu", 0, nullptr, nullptr));
        auto status = nvrtcCompileProgram(code, int(std::size(options)), options);
        std::size_t size;
        check(nvrtcGetProgramLogSize(code, &size));
        if (size > 1) {
            std::vector<char> log(size);
            check(nvrtcGetProgramLog(code, log.data()));
            std::cerr << log.data();
        }
        check(status);
        check(nvrtcGetCUBINSize(code, &size));
        std::vector<char> binary(size);
        check(nvrtcGetCUBIN(code, binary.data()));
        return binary;
    }
};

struct Slot {
    CUstream stream{};
    CUevent begin{}, copied_from{}, done{};
    CUdeviceptr maps{}, results{};
    Snapshot *host{};
    bool continents{};
    int count{};
    void alloc(int n, bool profiling) {
        if (profiling) {
            check(cuEventCreate(&begin, CU_EVENT_DEFAULT));
            check(cuEventCreate(&copied_from, CU_EVENT_DEFAULT));
        }
        // 主机生产者休眠等回传，把逻辑核留给消费线程。
        check(cuEventCreate(&done, CU_EVENT_BLOCKING_SYNC | (profiling ? 0 : CU_EVENT_DISABLE_TIMING)));
        check(cuStreamCreate(&stream, CU_STREAM_NON_BLOCKING));
        // 两个阶段的工作区生命期不重叠。回传是当前批次的连续地形数组，后面紧接可选的大陆数组。
        static_assert(sizeof(Snapshot) % alignof(Geography) == 0);
        const auto bytes = n * (sizeof(Snapshot) + sizeof(Geography));
        check(cuMemAlloc(&maps, n * std::max(sizeof(Work), sizeof(Areas))));
        check(cuMemAlloc(&results, bytes));
        check(cuMemAllocHost(reinterpret_cast<void **>(&host), bytes));
    }
    void close() {
        if (stream) cuStreamSynchronize(stream);
        if (begin) cuEventDestroy(begin);
        if (copied_from) cuEventDestroy(copied_from);
        if (done) cuEventDestroy(done);
        if (host) cuMemFreeHost(host);
        if (maps) cuMemFree(maps);
        if (results) cuMemFree(results);
        if (stream) cuStreamDestroy(stream);
    }
    template <typename... Args> void run(CUfunction fn, int x, int y, int z, Args... args) {
        void *params[] = {&maps, &args...};
        check(cuLaunchKernel(fn, x, y, z, Threads, 1, 1, 0, stream, params, nullptr));
    }
    // 只在逐样本对照时拷回中间层。正常跑分不保留噪声场。
    void capture(std::vector<Noise> *dest, int fields) {
        if (!dest) return;
        check(cuStreamSynchronize(stream));
        const auto offset = dest->size();
        dest->resize(offset + count * fields);
        for (int i = 0; i < count; ++i)
            check(cuMemcpyDtoH(dest->data() + offset + i * fields,
                               maps + i * sizeof(Work) + offsetof(Work, noise), fields * sizeof(Noise)));
    }
};
} // 匿名命名空间
#ifdef SEEDLAB_GPU_WEB
// 首次访问只检查驱动、可见设备和编译器支持的架构；不建上下文、不分配显存、不编译。
const Adapter &adapter() {
    static const Adapter found = []() -> Adapter {
        try {
            load_driver();
            int count = 0;
            auto result = cuInit(0);
            if (result != CUDA_ERROR_NO_DEVICE) {
                check(result);
                check(cuDeviceGetCount(&count));
            }
            if (!count) return {-1, {}, "未检测到可用的 NVIDIA CUDA 显卡"};
            load_compiler();
            int n;
            check(nvrtcGetNumSupportedArchs(&n));
            std::vector<int> archs(n);
            check(nvrtcGetSupportedArchs(archs.data()));
            for (int i = 0; i < count; ++i) {
                CUdevice device;
                int major, minor;
                check(cuDeviceGet(&device, i));
                check(cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device));
                check(cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device));
                if (std::ranges::find(archs, major * 10 + minor) == archs.end()) continue;
                char name[128]{};
                check(cuDeviceGetName(name, sizeof(name), device));
                return {i, name, {}};
            }
            return {-1, {}, "当前 NVRTC 不支持本机显卡架构"};
        } catch (const DeviceError &e) {
            return {-1, {}, e.what()};
        }
    }();
    return found;
}
unsigned auto_threshold(const seedlab::Config &cfg) {
    if (compiled_variants.load() & (1u << variant(cfg))) return 2048u;
    // 冷启动 NVRTC 切换尺寸也要重新编译。小图单张用时更短，需更大的批量摊薄启动成本。
    if (cfg.size <= 1) return 131072u;
    if (cfg.size <= 3) return 65536u;
    return entry(cfg.script) == Land ? 49152u : 32768u;
}
#endif
int default_batch() {
    return 192;
}
struct Device::Impl {
    int capacity{};
    std::size_t topology{};
    Plan plan{};
    CUdevice device{};
    CUcontext context{};
    CUmodule module{};
    CUfunction prepare{}, fields{}, ridges{}, sample{}, terrain{}, lonely{}, climate{};
    CUfunction areas{}, split{}, finish{}, border{}, drainage{};
    CUdeviceptr tables{};
    Slot slots[Slots];
    ~Impl() {
        for (auto &slot : slots) slot.close();
        if (tables) cuMemFree(tables);
        if (module) cuModuleUnload(module);
        if (context) cuDevicePrimaryCtxRelease(device);
    }
};
Device::Device(const seedlab::Config &cfg, int capacity, bool profiling) : impl(std::make_unique<Impl>()) {
    auto &d = *impl;
    if (capacity < 1 || capacity > 4096) throw std::invalid_argument("批次应为 1–4096");
    d.capacity = capacity;
#ifdef SEEDLAB_GPU_WEB
    const auto &gpu = adapter();
    if (gpu.ordinal < 0) throw DeviceError(gpu.reason);
    check(cuDeviceGet(&d.device, gpu.ordinal));
#else
    check(cuInit(0));
    check(cuDeviceGet(&d.device, 0));
#endif
    char name[128];
    check(cuDeviceGetName(name, sizeof(name), d.device));
    std::cerr << "CUDA: " << name << '\n';
    check(cuDevicePrimaryCtxRetain(&d.context, d.device));
    check(cuCtxSetCurrent(d.context));
    d.topology = variant(cfg);
    const auto &binary = cached_program<std::vector<char>>(cfg, [&] {
#ifdef SEEDLAB_GPU_WEB
        const CudaCache cache(cfg, d.device);
        auto data = cache.load();
        CUmodule cached{};
        if (!data.empty() && cuModuleLoadData(&cached, data.data()) == CUDA_SUCCESS) {
            d.module = cached;
            std::cerr << "CUDA cache: disk\n";
            return std::make_unique<std::vector<char>>(std::move(data));
        }
#endif
        auto compiled = std::make_unique<std::vector<char>>(Program{}.compile(d.device, cfg));
#ifdef SEEDLAB_GPU_WEB
        check(cuModuleLoadData(&d.module, compiled->data()));
        cache.store(*compiled);
        std::cerr << "CUDA cache: compile\n";
#endif
        return compiled;
    });
    if (!d.module) check(cuModuleLoadData(&d.module, binary.data()));
    check(cuModuleGetFunction(&d.prepare, d.module, "prepare"));
    check(cuModuleGetFunction(&d.fields, d.module, "fields"));
    check(cuModuleGetFunction(&d.ridges, d.module, "ridges"));
    check(cuModuleGetFunction(&d.sample, d.module, "sampleFields"));
    check(cuModuleGetFunction(&d.terrain, d.module, "terrain"));
    check(cuModuleGetFunction(&d.lonely, d.module, "lonely"));
    check(cuModuleGetFunction(&d.climate, d.module, "climate"));
    check(cuModuleGetFunction(&d.areas, d.module, "labelAreas"));
    check(cuModuleGetFunction(&d.split, d.module, "splitContinents"));
    check(cuModuleGetFunction(&d.finish, d.module, "finishContinents"));
    check(cuModuleGetFunction(&d.border, d.module, "borderVolcanoes"));
    check(cuModuleGetFunction(&d.drainage, d.module, "riverInputs"));
    check(cuMemAlloc(&d.tables, sizeof(Tables)));
    for (auto &slot : d.slots) slot.alloc(capacity, profiling);
}
Device::~Device() = default;
void Device::configure(const seedlab::Config &cfg) {
    auto &d = *impl;
    if (variant(cfg) != d.topology) throw std::invalid_argument("切换尺寸或边界需要重新选择设备内核");
    for (const auto &slot : d.slots)
        if (slot.count) throw std::logic_error("切换配置前需先完成当前批次");
    const auto table = make_tables(cfg);
    check(cuMemcpyHtoD(d.tables, &table, sizeof(table)));
    d.plan = table.plan;
}
std::span<Snapshot> Device::input(int slot, int count) {
    auto &d = *impl;
    if (slot < 0 || slot >= Slots || count < 1 || count > d.capacity || d.slots[slot].count ||
        !d.plan.coastRange)
        throw std::logic_error("无效的设备输入槽");
    if (d.plan.entry != Land) return {};
    return {d.slots[slot].host, std::size_t(count)};
}
void Device::verify_draws() {
    auto &d = *impl;
    auto &s = d.slots[0];
    if (s.count || !d.plan.coastRange) throw std::logic_error("随机数自检前应配置好空闲设备");
    CUfunction fn;
    check(cuModuleGetFunction(&fn, d.module, "probeDraws"));
    // 复用一个闲置的工作槽，不为自检另分配显存。
    verify_jumps([&](U seed, auto &states) {
        static_assert(sizeof(states) <= sizeof(Work));
        s.run(fn, (OpenField + Threads) / Threads, 1, 1, d.tables, seed);
        check(cuStreamSynchronize(s.stream));
        check(cuMemcpyDtoH(states.data(), s.maps, sizeof(states)));
    });
}
void Device::submit(int slot, U first, int count, bool continents, std::vector<Noise> *capture) {
    auto &d = *impl;
    if (slot < 0 || slot >= Slots || count < 1 || count > d.capacity || d.slots[slot].count ||
        !d.plan.coastRange)
        throw std::logic_error("无效的 CUDA 批次或槽位");
    auto &s = d.slots[slot];
    s.count = count;
    if (s.begin) check(cuEventRecord(s.begin, s.stream));
    auto bytes = count * sizeof(Snapshot);
    if (d.plan.entry == Land) check(cuMemcpyHtoDAsync(s.results, s.host, bytes, s.stream));
    dispatch(
        d.plan, d, d.tables, s.results, s.results + bytes, first, count, continents,
        [&](auto... args) { s.run(args...); }, [&](int fields) { s.capture(capture, fields); });
    // 高地和内海用逆向河流。普通脚本只在设备上准备不抽签的静态层。
    if (continents && d.plan.entry != Basin && d.plan.entry != Plateau)
        s.run(d.drainage, count, 1, 1, s.results, s.results + bytes);
    s.continents = continents;
    if (continents) bytes += count * sizeof(Geography);
    if (s.copied_from) check(cuEventRecord(s.copied_from, s.stream));
    check(cuMemcpyDtoHAsync(s.host, s.results, bytes, s.stream));
    check(cuEventRecord(s.done, s.stream));
}
Delivery Device::wait(int slot, Timing *timing) {
    if (slot < 0 || slot >= Slots || !impl->slots[slot].count)
        throw std::logic_error("没有待回传的 CUDA 批次");
    auto &s = impl->slots[slot];
    check(cuEventSynchronize(s.done));
    if (timing && s.begin) {
        float compute, copy;
        check(cuEventElapsedTime(&compute, s.begin, s.copied_from));
        check(cuEventElapsedTime(&copy, s.copied_from, s.done));
        timing->kernels_ms += compute;
        timing->download_ms += copy;
    }
    const std::size_t n = std::exchange(s.count, 0);
    return {{s.host, n}, {reinterpret_cast<const Geography *>(s.host + n), s.continents ? n : 0}};
}
} // 命名空间 mapgpu
