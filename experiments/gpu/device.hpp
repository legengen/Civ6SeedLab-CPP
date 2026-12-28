#pragma once
#include "layout.hpp"
#include "seedlab.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace mapgpu {
// 只允许驱动、编译或设备故障触发 CPU 续算，筛选规则和存储错误仍需交给用户处理。
struct DeviceError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
#ifdef SEEDLAB_GPU_WEB
struct Adapter {
    int ordinal = -1;
    std::string name, reason;
};
const Adapter &adapter();
// 阈值由后端按编译与缓存状态给出，不假定某种编译器或内存类型。
unsigned auto_threshold(const seedlab::Config &cfg);
#endif
// Metal 的统一内存允许多保留一批结果，减少 CPU 造陆重试导致的设备断粮。
#ifdef SEEDLAB_METAL
inline constexpr int Slots = 4;
#else
inline constexpr int Slots = 3;
#endif
// 每个可执行文件只链接一个设备实现，避免工作线程内逐格动态分派。
int default_batch();
struct Timing {
    double kernels_ms{}, download_ms{};
};
struct Delivery {
    std::span<const Snapshot> terrain;
    std::span<const Geography> geography;
};
class Device {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    Device(const seedlab::Config &, int capacity, bool profiling = false);
    ~Device();
    void configure(const seedlab::Config &);
    // 只在已回收的槽上申请，空视图代表设备直接从种子生成海陆。
    std::span<Snapshot> input(int slot, int count);
    void verify_draws();
    // 各槽交替使用。获取的只读视图在下一次提交同一槽时失效。
    void submit(int slot, U first, int count, bool continents, std::vector<Noise> *fields = nullptr);
    Delivery wait(int slot, Timing *timing = nullptr);
};
} // 命名空间 mapgpu
