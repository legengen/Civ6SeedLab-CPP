#pragma once
#include "bridge.hpp"
#include "diagnostics/profile.hpp"
#include "seedlab.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace mapgpu {
using seedlab::Engine;
using Clock = std::chrono::steady_clock;
enum class Stage { terrain, volcanoes, wonders, starts, horses };
// 一个槽从提交、回传到最后一个 CPU 读者归还才可复用。分完并不等于读完。
// 同一批的慢图仍在计算时，空闲线程可从 FIFO 中的下一批继续领取。
template <class Row> class Workers {
    using Process = std::function<Row(Engine &, Stage, std::int32_t, const Snapshot *, const Geography *)>;
    const Process process;
    struct Batch {
        int slot;
        Stage stage;
        U first;
        std::span<Row> out;
        Delivery input;
        std::span<Snapshot> prefix{};
    };
    std::vector<Engine> engines;
    std::vector<std::thread> workers;
    std::mutex mutex;
    std::condition_variable ready, released;
    std::deque<Batch> queue;
    std::array<int, Slots> remaining{};
    std::exception_ptr error;
    bool stopping{};
    const int chunk;
    const bool profile;
#ifdef SEEDLAB_ENABLE_PROFILING
    std::vector<seedlab::diagnostics::Profile> profiles;
#endif
    Clock::duration busy{};

    void run(int index) {
#ifdef SEEDLAB_ENABLE_PROFILING
        seedlab::diagnostics::ProfileSession session(profile ? &profiles[index] : nullptr);
#endif
        std::unique_lock lock(mutex);
        for (;;) {
            ready.wait(lock, [&] { return stopping || !queue.empty(); });
            if (stopping) return;
            auto &front = queue.front();
            const auto job = front;
            const int size = int(job.prefix.empty() ? job.out.size() : job.prefix.size());
            const int n = std::min(size, chunk);
            if (n == size)
                queue.pop_front();
            else {
                front.first += n;
                if (!front.prefix.empty())
                    front.prefix = front.prefix.subspan(n);
                else
                    front.out = front.out.subspan(n);
                if (!front.input.terrain.empty()) front.input.terrain = front.input.terrain.subspan(n);
                if (!front.input.geography.empty())
                    front.input.geography = front.input.geography.subspan(n);
            }
            lock.unlock();
            const auto start = profile ? Clock::now() : Clock::time_point{};
            try {
                for (int i = 0; i < n; ++i) {
                    const auto seed = std::int32_t(job.first + i);
                    if (!job.prefix.empty())
                        seedlab::GpuBridge::prepare(engines[index], seed, job.prefix[i]);
                    else
                        job.out[i] =
                            process(engines[index], job.stage, seed,
                                    job.input.terrain.empty() ? nullptr : &job.input.terrain[i],
                                    job.input.geography.empty() ? nullptr : &job.input.geography[i]);
                }
            } catch (...) {
                lock.lock();
                if (!error) error = std::current_exception();
                stopping = true;
                released.notify_one();
                ready.notify_all();
                return;
            }
            const auto elapsed = profile ? Clock::now() - start : Clock::duration{};
            lock.lock();
            busy += elapsed;
            remaining[job.slot] -= n;
            if (!remaining[job.slot]) released.notify_one();
        }
    }
    void stop() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        ready.notify_all();
        for (auto &t : workers) t.join();
    }

  public:
    Workers(const seedlab::Config &cfg, int threads, int chunk, bool profile, Process task)
        : process(std::move(task)), chunk(chunk), profile(profile) {
#ifdef SEEDLAB_ENABLE_PROFILING
        if (profile) profiles.resize(threads);
#endif
        engines.reserve(threads);
        for (int i = 0; i < threads; ++i) engines.emplace_back(cfg);
        workers.reserve(threads);
        try {
            for (int i = 0; i < threads; ++i) workers.emplace_back([this, i] { run(i); });
        } catch (...) {
            stop();
            throw;
        }
    }
    ~Workers() { stop(); }
#ifdef SEEDLAB_ENABLE_PROFILING
    // 必须在 drain 后调用；线程会在下一轮继续写各自的槽，预热与各轮互不累加。
    seedlab::diagnostics::Profile take_profile() {
        seedlab::diagnostics::Profile total;
        for (auto &p : profiles) total.merge(std::exchange(p, {}));
        return total;
    }
#endif
    bool available(int slot) {
        std::lock_guard lock(mutex);
        if (error) std::rethrow_exception(error);
        return !remaining[slot];
    }
    void wait(int slot) {
        std::unique_lock lock(mutex);
        released.wait(lock, [&] { return error || !remaining[slot]; });
        if (error) std::rethrow_exception(error);
    }
    void prepare(int slot, U first, std::span<Snapshot> prefix) {
        if (prefix.empty()) return;
        {
            std::lock_guard lock(mutex);
            if (error) std::rethrow_exception(error);
            if (remaining[slot]) throw std::logic_error("设备输入槽尚未归还");
            remaining[slot] = int(prefix.size());
            queue.push_back({slot, Stage::terrain, first, {}, {}, prefix});
        }
        ready.notify_all();
    }
    void publish(int slot, Stage stage, U first, std::span<Row> out, Delivery input = {}) {
        {
            std::lock_guard lock(mutex);
            if (error) std::rethrow_exception(error);
            const auto geo_size = stage == Stage::terrain ? 0 : input.terrain.size();
            if (remaining[slot] || out.empty() ||
                (!input.terrain.empty() && input.terrain.size() != out.size()) ||
                input.geography.size() != geo_size)
                throw std::logic_error("无效的流水线批次");
            remaining[slot] = int(out.size());
            queue.push_back({slot, stage, first, out, input});
        }
        ready.notify_all();
    }
    Clock::duration drain() {
        for (int i = 0; i < Slots; ++i) wait(i);
        return std::exchange(busy, Clock::duration{});
    }
};

struct PipelineStats {
    Timing device;
    Clock::duration wait{}, backpressure{}, prepare{};
};
// 四个递增游标：已预取、已提交给显卡、已交给工作线程、已按种子顺序发布。最多 Slots 批在途。
// 一旦要求停止，只排空已经预取的批次。生产者是唯一操作驱动和输出流的线程。
template <class Row, class Output, class Publish, class Stop>
PipelineStats pipeline(Workers<Row> &pool, Device &gpu, Stage stage, U first, std::uint64_t count,
                       int batch, Output output, Publish publish, Stop stop) {
    PipelineStats stats;
    const auto batches = (count + batch - 1) / batch;
    std::uint64_t scheduled = 0, submitted = 0, received = 0, retired = 0;
    const auto size = [&](auto k) { return int(std::min<std::uint64_t>(batch, count - k * batch)); };
    while (retired < batches) {
        if (scheduled < batches && scheduled - retired < Slots && !stop()) {
            const int slot = int(scheduled % Slots);
            pool.prepare(slot, first + U(scheduled * batch), gpu.input(slot, size(scheduled)));
            ++scheduled;
        } else if (submitted < scheduled &&
                   (received == submitted || pool.available(int(submitted % Slots)))) {
            const int slot = int(submitted % Slots);
            const auto t = Clock::now();
            pool.wait(slot);
            stats.prepare += Clock::now() - t;
            gpu.submit(slot, first + U(submitted * batch), size(submitted), stage != Stage::terrain);
            ++submitted;
        } else if (retired < received && (received == submitted || pool.available(int(retired % Slots)))) {
            auto t = Clock::now();
            pool.wait(int(retired % Slots));
            stats.backpressure += Clock::now() - t;
            publish(retired++);
        } else if (received < submitted) {
            const int slot = int(received % Slots);
            auto t = Clock::now();
            auto input = gpu.wait(slot, &stats.device);
            stats.wait += Clock::now() - t;
            pool.publish(slot, stage, first + U(received * batch), output(received, input.terrain.size()),
                         input);
            ++received;
        } else {
            break; // 提前停止，且已排空
        }
    }
    return stats;
}
} // 命名空间 mapgpu
