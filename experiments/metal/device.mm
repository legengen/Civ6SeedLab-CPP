#include "kernel.hpp"
#include "tables.hpp"
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <utility>

namespace lakes {
namespace {
using Buffer = id<MTLBuffer>;
using Command = id<MTLCommandBuffer>;
using Encoder = id<MTLComputeCommandEncoder>;
using Kernel = id<MTLComputePipelineState>;
std::atomic_bool ready{};

[[noreturn]] void failure(const char *label, NSError *error) {
    throw DeviceError(std::string("Metal ") + label + (error ? error.localizedDescription.UTF8String : ""));
}
id<MTLDevice> detect() {
    if (std::getenv("SEEDLAB_DISABLE_METAL")) throw DeviceError("已禁用 Metal");
    auto device = MTLCreateSystemDefaultDevice();
    if (!device || !device.hasUnifiedMemory || ![device supportsFamily:MTLGPUFamilyApple7])
        throw DeviceError("Metal 加速需要 Apple Silicon");
    return device;
}
struct Program {
    id<MTLDevice> device;
    Kernel draws, prepare, fields, ridges, sample, terrain, lonely, climate, areas, split, finish, border;
    Program() : device(detect()) {
        NSError *error = nil;
        auto lib = [device newLibraryWithSource:@(source) options:nil error:&error];
        if (!lib) failure("编译失败：", error);
        auto make = [&](NSString *name) {
            auto fn = [lib newFunctionWithName:name];
            if (!fn) throw DeviceError(std::string("Metal 缺少内核：") + name.UTF8String);
            NSError *err = nil;
            auto kernel = [device newComputePipelineStateWithFunction:fn error:&err];
            if (!kernel) failure("创建流水线失败：", err);
            if (kernel.threadExecutionWidth != 32 || kernel.maxTotalThreadsPerThreadgroup < Threads ||
                kernel.staticThreadgroupMemoryLength > device.maxThreadgroupMemoryLength)
                throw DeviceError("Metal 设备不满足线程组要求");
            return kernel;
        };
        draws = make(@"probeDraws");
        prepare = make(@"prepare");
        fields = make(@"fields");
        ridges = make(@"ridges");
        sample = make(@"sampleFields");
        terrain = make(@"terrain");
        lonely = make(@"lonely");
        climate = make(@"climate");
        areas = make(@"labelAreas");
        split = make(@"splitContinents");
        finish = make(@"finishContinents");
        border = make(@"borderVolcanoes");
        ready = true;
    }
    Buffer allocate(std::size_t bytes) const {
        auto b = [device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
        if (!b) throw DeviceError("Metal 统一内存分配失败");
        return b;
    }
};
const Program &program() {
    static const Program compiled;
    return compiled;
}
struct Slot {
    Buffer terrain, geo;
    Command command;
    int count{};
    bool continents{};
};
struct Dispatch {
    id<MTLCommandQueue> queue;
    Command command;
    Encoder encoder;
    explicit Dispatch(id<MTLCommandQueue> q) : queue(q) { begin(); }
    void begin() {
        command = [queue commandBuffer];
        encoder = [command computeCommandEncoder];
        if (!encoder) throw DeviceError("Metal 创建命令缓冲区失败");
    }
    void bind(int k, Buffer buffer) { [encoder setBuffer:buffer offset:0 atIndex:k]; }
    void bind(int k, int scalar) { [encoder setBytes:&scalar length:sizeof(scalar) atIndex:k]; }
    void bind(int k, unsigned scalar) { [encoder setBytes:&scalar length:sizeof(scalar) atIndex:k]; }
    template <class... Args> void run(Kernel kernel, int x, int y, int z, Args... args) {
        [encoder setComputePipelineState:kernel];
        int k = 0;
        (bind(k++, args), ...);
        [encoder dispatchThreadgroups:MTLSizeMake(x, y, z)
                threadsPerThreadgroup:MTLSizeMake(Threads, 1, 1)];
    }
    Command commit() {
        [encoder endEncoding];
        [command commit];
        return command;
    }
    static void wait(Command cmd) {
        [cmd waitUntilCompleted];
        if (cmd.status != MTLCommandBufferStatusCompleted) failure("计算失败：", cmd.error);
    }
};
}
#ifdef SEEDLAB_GPU_WEB
const Adapter &adapter() {
    static const Adapter info = []() -> Adapter {
        @autoreleasepool {
            try {
                return {0, std::string("Metal · ") + detect().name.UTF8String, {}};
            } catch (const DeviceError &e) {
                return {-1, {}, e.what()};
            }
        }
    }();
    return info;
}
unsigned auto_threshold() {
    return ready.load() ? 1024u : 16384u;
}
#endif
int default_batch() {
    return 96;
}
struct Device::Impl {
    const Program &p;
    id<MTLCommandQueue> queue;
    Buffer tables, work;
    Slot slots[Slots];
    int capacity, sea{}, temperature{}, age{};
    bool profiling;
    Impl(int capacity, bool profiling)
        : p(program()), queue([p.device newCommandQueue]), capacity(capacity), profiling(profiling) {
        if (!queue) throw DeviceError("Metal 创建命令队列失败");
        std::cerr << "Metal: " << p.device.name.UTF8String << '\n';
        tables = p.allocate(sizeof(Tables));
        // 同一队列中的批次串行复用临时区；只有结果需要保留至最后一个 CPU 消费者读完。
        work = p.allocate(capacity * std::max(sizeof(Work), sizeof(Areas)));
        for (auto &s : slots) {
            s.terrain = p.allocate(capacity * sizeof(Snapshot));
            s.geo = p.allocate(capacity * sizeof(Geography));
        }
    }
    ~Impl() {
        @autoreleasepool {
            for (auto &s : slots)
                if (s.command) [s.command waitUntilCompleted];
        }
    }
};
Device::Device(int capacity, bool profiling) {
    if (capacity < 1 || capacity > 4096) throw std::invalid_argument("批次应为 1–4096");
    @autoreleasepool {
        impl = std::make_unique<Impl>(capacity, profiling);
    }
}
Device::~Device() = default;
void Device::configure(int temperature, int sea, int world_age) {
    auto &d = *impl;
    if (temperature < 1 || temperature > 3 || sea < 1 || sea > 3 || world_age < 1 || world_age > 3)
        throw std::invalid_argument("错误的千湖配置");
    for (const auto &s : d.slots)
        if (s.count) throw std::logic_error("切换配置前需先完成当前批次");
    const auto tab = make_tables(temperature);
    std::memcpy(d.tables.contents, &tab, sizeof(tab));
    d.temperature = temperature;
    d.sea = sea;
    d.age = std::array{0, 5, 3, 2}[world_age];
}
void Device::verify_draws() {
    auto &d = *impl;
    if (!d.sea || std::ranges::any_of(d.slots, [](const auto &s) { return s.count != 0; }))
        throw std::logic_error("随机数自检前应配置好空闲设备");
    verify_jumps([&](U seed, auto &states) {
        @autoreleasepool {
            Dispatch cmd(d.queue);
            cmd.run(d.p.draws, (Large + Threads) / Threads, 1, 1, d.work, d.tables, seed);
            Dispatch::wait(cmd.commit());
            std::memcpy(states.data(), d.work.contents, sizeof(states));
        }
    });
}
void Device::submit(int slot, U first, int count, bool continents, std::vector<Noise> *capture) {
    auto &d = *impl;
    if (slot < 0 || slot >= Slots || count < 1 || count > d.capacity || d.slots[slot].count || !d.sea)
        throw std::logic_error("无效的 Metal 批次或槽位");
    @autoreleasepool {
        auto &s = d.slots[slot];
        const auto &p = d.p;
        Dispatch cmd(d.queue);
        // 原始分形只供自检。正式扫描不在中间阶段等待 CPU，也不复制输出。
        auto snapshot = [&](int fields) {
            if (!capture) return;
            Dispatch::wait(cmd.commit());
            const auto *work = static_cast<const Work *>(d.work.contents);
            for (int i = 0; i < count; ++i)
                capture->insert(capture->end(), work[i].noise, work[i].noise + fields);
            cmd.begin();
        };
        cmd.run(p.prepare, (count + Threads - 1) / Threads, 1, 1, d.work, d.tables, first, count);
        cmd.run(p.fields, 5, count, 1, d.work, d.tables, 0);
        snapshot(5);
        cmd.run(p.ridges, Sites / Threads, count, 2, d.work, d.tables);
        snapshot(5);
        cmd.run(p.sample, 5, count, 1, d.work, 0, d.sea, d.temperature);
        cmd.run(p.terrain, count, 1, 1, d.work, d.tables, s.terrain);
        cmd.run(p.lonely, count, 1, 1, d.work, d.tables, s.terrain);
        cmd.run(p.fields, 3, count, 1, d.work, d.tables, 1);
        snapshot(3);
        cmd.run(p.sample, 3, count, 1, d.work, 1, d.sea, d.temperature);
        cmd.run(p.climate, count, 1, 1, d.work, d.tables, s.terrain);
        if (continents) {
            cmd.run(p.areas, count, 1, 1, d.work, s.terrain, s.geo);
            cmd.run(p.split, count, 1, 1, d.work, s.terrain, s.geo);
            cmd.run(p.finish, count, 1, 1, d.work, s.terrain, s.geo);
            cmd.run(p.border, count, 1, 1, d.work, s.terrain, s.geo, d.tables, d.age);
        }
        s.continents = continents;
        s.count = count;
        s.command = cmd.commit();
    }
}
Delivery Device::wait(int slot, Timing *timing) {
    if (slot < 0 || slot >= Slots || !impl->slots[slot].count)
        throw std::logic_error("没有待交付的 Metal 批次");
    @autoreleasepool {
        auto &s = impl->slots[slot];
        Dispatch::wait(s.command);
        if (timing && impl->profiling)
            timing->kernels_ms += 1000. * (s.command.GPUEndTime - s.command.GPUStartTime);
        s.command = nil;
        const std::size_t n = std::exchange(s.count, 0);
        return {{static_cast<const Snapshot *>(s.terrain.contents), n},
                {static_cast<const Geography *>(s.geo.contents), s.continents ? n : 0}};
    }
}
} // 命名空间 lakes
