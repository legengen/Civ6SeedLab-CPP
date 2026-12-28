#include "device.hpp"
#include "internal.hpp"
#include "kernel.hpp"
#include <cuda.h>
#include <iostream>
#include <nvrtc.h>
#include <string>
#ifdef SEEDLAB_CUDA_WEB
#include "dynamic.hpp"
#include <atomic>
#endif

namespace lakes {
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
    std::vector<char> compile(CUdevice device) {
        int major, minor;
        check(cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, device));
        check(cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, device));
        std::string arch = "--gpu-architecture=sm_" + std::to_string(major * 10 + minor);
        const char *options[] = {arch.c_str(), "--std=c++17", "--fmad=false"};
        check(nvrtcCreateProgram(&code, source, "lakes.cu", 0, nullptr, nullptr));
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

Tables make_tables(int temp) {
    Tables table{};
    // 每种跨度用状态 0 和 1 的差构造仿射系数，按下标直接定位；不在设备上重复求幂。
    auto jumps = [](auto &array, int step) {
        seedlab::Random zero{0}, one{1};
        for (auto &pair : array) {
            pair = {one.state - zero.state, zero.state};
            zero.skip(step);
            one.skip(step);
        }
    };
    jumps(table.draws, 1);
    jumps(table.ridge, Plates);
    for (int x = -160; x <= 160; ++x) {
        for (int y = -64; y <= 64; ++y) {
            if (!x && !y) continue;
            const double v = .866025 * y;
            const double p[] = {.5 * x + v, double(x), .5 * x - v, -.5 * x - v, double(-x), -.5 * x - v};
            table.directions[(x + 160) * 129 + y + 64] = B(1 + (std::max_element(p, p + 6) - p));
        }
    }
    const bool hot = temp == 1, cold = temp == 3;
    const double limits[] = {.8 + (hot ? .05 : 0),
                             .65 + (hot    ? .1
                                    : cold ? -.1 * 1.5
                                           : 0),
                             .1 - (hot || cold ? .05 : 0), .2,
                             hot    ? .6
                             : cold ? .4
                                    : .5};
    for (int y = 0; y < H; ++y) {
        double base = std::abs(H / 2 - y) / double(H / 2);
        for (int k = 0; k < 5; ++k) {
            int &v = table.zones[y][k];
            while (v < 256 && std::clamp(base + (128 - v) / 1275., 0., 1.) >= limits[k]) ++v;
        }
    }
    return table;
}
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
#ifdef SEEDLAB_CUDA_WEB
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
static std::atomic_bool cached{};
bool compiled_kernel() {
    return cached.load();
}
#endif
struct Device::Impl {
    int capacity{}, temperature{}, sea{}, age{};
    CUdevice device{};
    CUcontext context{};
    CUmodule module{};
    CUfunction prepare{}, fields{}, ridges{}, sample{}, terrain{}, lonely{}, climate{};
    CUfunction areas{}, split{}, finish{}, border{};
    CUdeviceptr tables{};
    Slot slots[Slots];
    ~Impl() {
        for (auto &slot : slots) slot.close();
        if (tables) cuMemFree(tables);
        if (module) cuModuleUnload(module);
        if (context) cuDevicePrimaryCtxRelease(device);
    }
};
Device::Device(int capacity, bool profiling) : impl(std::make_unique<Impl>()) {
    auto &d = *impl;
    if (capacity < 1 || capacity > 4096) throw std::invalid_argument("批次应为 1–4096");
    d.capacity = capacity;
#ifdef SEEDLAB_CUDA_WEB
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
#ifdef SEEDLAB_CUDA_WEB
    // 一个服务进程始终使用检测到的同一设备，只缓存二进制；任务结束仍释放显存和上下文。
    static const auto binary = Program{}.compile(d.device);
    cached = true;
#else
    auto binary = Program{}.compile(d.device);
#endif
    check(cuModuleLoadData(&d.module, binary.data()));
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
    check(cuMemAlloc(&d.tables, sizeof(Tables)));
    for (auto &slot : d.slots) slot.alloc(capacity, profiling);
}
Device::~Device() = default;
void Device::configure(int temperature, int sea, int world_age) {
    auto &d = *impl;
    if (temperature < 1 || temperature > 3 || sea < 1 || sea > 3 || world_age < 1 || world_age > 3)
        throw std::invalid_argument("错误的千湖配置");
    for (const auto &slot : d.slots)
        if (slot.count) throw std::logic_error("切换配置前需先完成当前批次");
    auto table = make_tables(temperature);
    check(cuMemcpyHtoD(d.tables, &table, sizeof(table)));
    d.temperature = temperature;
    d.sea = sea;
    d.age = std::array{0, 5, 3, 2}[world_age];
}
void Device::verify_draws() {
    auto &d = *impl;
    auto &s = d.slots[0];
    if (s.count || !d.sea) throw std::logic_error("随机数自检前应配置好空闲设备");
    CUfunction fn;
    check(cuModuleGetFunction(&fn, d.module, "probeDraws"));
    // 复用一个闲置的工作槽，不为自检另分配显存。
    std::array<U, Large + 1 + Sites> states;
    static_assert(sizeof(states) <= sizeof(Work));
    for (U seed : {0u, 1u, 0xffffffffu, 0x80000000u, 0x7fffffffu, 190000u}) {
        s.run(fn, (Large + Threads) / Threads, 1, 1, d.tables, seed);
        check(cuStreamSynchronize(s.stream));
        check(cuMemcpyDtoH(states.data(), s.maps, sizeof(states)));
        seedlab::Random serial{seed};
        for (int i = 0; i <= Large; ++i) {
            if (states[i] != serial.state) throw std::runtime_error("分形抽数偏移不一致");
            serial.next(256);
        }
        serial = {seed};
        for (int i = 0; i < Sites; ++i) {
            if (states[Large + 1 + i] != serial.state) throw std::runtime_error("山脊抽数偏移不一致");
            for (int j = 0; j < Plates; ++j) serial.next(3);
        }
    }
}
void Device::submit(int slot, U first, int count, bool continents, std::vector<Noise> *capture) {
    auto &d = *impl;
    if (slot < 0 || slot >= Slots || count < 1 || count > d.capacity || d.slots[slot].count || !d.sea)
        throw std::logic_error("无效的 CUDA 批次或槽位");
    auto &s = d.slots[slot];
    s.count = count;
    if (s.begin) check(cuEventRecord(s.begin, s.stream));
    s.run(d.prepare, (count + Threads - 1) / Threads, 1, 1, d.tables, first, count);
    s.run(d.fields, 5, count, 1, d.tables, 0);
    s.capture(capture, 5);
    s.run(d.ridges, Sites / Threads, count, 2, d.tables);
    s.capture(capture, 5);
    s.run(d.sample, 5, count, 1, 0, d.sea, d.temperature);
    s.run(d.terrain, count, 1, 1, d.tables, s.results);
    s.run(d.lonely, count, 1, 1, d.tables, s.results);
    s.run(d.fields, 3, count, 1, d.tables, 1);
    s.capture(capture, 3);
    s.run(d.sample, 3, count, 1, 1, d.sea, d.temperature);
    s.run(d.climate, count, 1, 1, d.tables, s.results);
    s.continents = continents;
    auto bytes = count * sizeof(Snapshot);
    if (continents) {
        const auto output = s.results + bytes;
        s.run(d.areas, count, 1, 1, s.results, output);
        s.run(d.split, count, 1, 1, s.results, output);
        s.run(d.finish, count, 1, 1, s.results, output);
        s.run(d.border, count, 1, 1, s.results, output, d.tables, d.age);
        bytes += count * sizeof(Geography);
    }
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
} // 命名空间 lakes
