#pragma once

#ifndef SEEDLAB_ENABLE_PROFILING
#define SEEDLAB_PROFILE_SCOPE(stage) ((void)0)
#else
#include <array>
#include <chrono>
#include <cstdint>
#include <utility>

namespace seedlab::diagnostics {
enum class Stage {
    plots,
    tectonics,
    lonely_mountains,
    climate,
    continents,
    volcanoes,
    rivers,
    lakes,
    water_bodies,
    cover,
    wonders,
    resources,
    starts,
    count
};
struct Sample {
    std::uint64_t calls{};
    std::chrono::steady_clock::duration elapsed{};
};
// 每个工作线程只写自己的槽。对齐相邻槽，避免在热路径上共享缓存行。
struct alignas(64) Profile {
    std::array<Sample, static_cast<unsigned>(Stage::count)> stages{};
    void merge(const Profile &other) {
        for (unsigned i = 0; i < stages.size(); ++i) {
            stages[i].calls += other.stages[i].calls;
            stages[i].elapsed += other.stages[i].elapsed;
        }
    }
};

class StageTimer;
class ProfileSession {
    friend class StageTimer;
    static inline thread_local ProfileSession *active = nullptr;
    ProfileSession *previous;
    Profile *profile;
    StageTimer *top = nullptr;

  public:
    explicit ProfileSession(Profile *target)
        : previous(std::exchange(active, target ? this : nullptr)), profile(target) {}
    ProfileSession(const ProfileSession &) = delete;
    ProfileSession &operator=(const ProfileSession &) = delete;
    ~ProfileSession() { active = previous; }
};

// 只累计自身耗时。例如海陆脚本内部调用的板块、孤山不能再算进海陆。
class StageTimer {
    using Clock = std::chrono::steady_clock;
    ProfileSession *session = ProfileSession::active;
    Stage stage;
    StageTimer *parent;
    Clock::time_point begin;
    Clock::duration children{};

  public:
    explicit StageTimer(Stage key) : stage(key) {
        if (!session) return;
        parent = std::exchange(session->top, this);
        begin = Clock::now();
    }
    StageTimer(const StageTimer &) = delete;
    StageTimer &operator=(const StageTimer &) = delete;
    ~StageTimer() {
        if (!session) return;
        const auto elapsed = Clock::now() - begin;
        session->top = parent;
        if (parent) parent->children += elapsed;
        auto &sample = session->profile->stages[static_cast<unsigned>(stage)];
        ++sample.calls;
        sample.elapsed += elapsed - children;
    }
};
} // 命名空间 seedlab::diagnostics
#define SEEDLAB_PROFILE_SCOPE(stage)                                                                       \
    ::seedlab::diagnostics::StageTimer stage_timer {                                                       \
        ::seedlab::diagnostics::Stage::stage                                                               \
    }
#endif
