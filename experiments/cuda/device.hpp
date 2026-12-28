#pragma once
#include "layout.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <vector>
namespace lakes {
class Device {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    explicit Device(int capacity);
    ~Device();
    void configure(int temperature, int sea);
    void verify_draws();
    // 两个槽交替使用。获取的只读视图在下一次提交同一槽时失效。
    void submit(int slot, U first, int count, std::vector<Noise> *fields = nullptr);
    std::span<const Snapshot> wait(int slot);
};
} // 命名空间 lakes
