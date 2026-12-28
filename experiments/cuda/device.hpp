#pragma once
#include "layout.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace lakes {
// 只允许驱动、编译或设备故障触发 CPU 续算，筛选规则和存储错误仍需交给用户处理。
struct DeviceError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
#ifdef SEEDLAB_CUDA_WEB
struct Adapter {
    int ordinal = -1;
    std::string name, reason;
};
const Adapter &adapter();
bool compiled_kernel();
#endif
inline constexpr int Slots = 3;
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
    explicit Device(int capacity, bool profiling = false);
    ~Device();
    void configure(int temperature, int sea, int world_age);
    void verify_draws();
    // 三个槽交替使用。获取的只读视图在下一次提交同一槽时失效。
    void submit(int slot, U first, int count, bool continents, std::vector<Noise> *fields = nullptr);
    Delivery wait(int slot, Timing *timing = nullptr);
};
} // 命名空间 lakes
