#pragma once
#include "maps/generator.hpp"
#include "plan.hpp"

// 独立对照程序和网页使用同一份接续逻辑，禁止为网页另写一套随机流。
namespace seedlab {
struct GpuBridge {
    static void prepare(Engine &engine, std::int32_t seed, mapgpu::Snapshot &out) {
        auto &e = *engine.impl;
        if (mapgpu::entry(e.cfg.script) != mapgpu::Land) throw std::logic_error("设备造陆不需要 CPU 前缀");
        e.begin_generation(seed);
        auto &m = e.map;
        const auto spec = e.generator->prepare_land(m, e.rng);
        out.attempts = m.landmass.attempts;
        out.landCount = m.landmass.land;
        out.largest = m.landmass.largest;
        out.inputState = e.rng.state;
        std::copy_n(m.land.data(), e.n + 2, out.land);
        out.calls[0] = m.calls[0];
        out.relief = mapgpu::relief(spec);
    }
    static const Map &terrain(Engine &engine, std::int32_t seed, const mapgpu::Snapshot *prefix) {
        auto &e = *engine.impl;
        e.begin_generation(seed);
        auto &m = e.map;
        if (!prefix) {
            e.generator->generate(m, e.rng);
            return m;
        }
        m.landmass = {prefix->attempts, prefix->landCount, prefix->largest};
        std::copy_n(prefix->land, e.n + 2, m.land.begin());
        std::copy_n(prefix->elevation, e.n + 2, m.elevation.begin());
        std::copy_n(prefix->biome, e.n + 2, m.biome.begin());
        std::copy_n(prefix->calls, 5, m.calls.begin());
        e.rng = {prefix->climateState, prefix->calls[4]};
        return m;
    }
    static const Grid &grid(const Engine &engine) { return *engine.impl; }
    static Random rng(const Engine &engine) { return engine.impl->rng; }
    static void volcanoes(Engine &engine, const mapgpu::Geography *geo) {
        auto &e = *engine.impl;
        // 高地和内海的逆向河道需要边界火山改写之前的原始高度。
        if (e.generator->rules.rivers == MapGenerator::Rivers::coast) e.bytes[5] = e.map.elevation;
        if (!geo) {
            e.continents();
            e.volcanoes();
            return;
        }
#ifdef SEEDLAB_METAL
        const bool valid = geo->candidateCount >= 0 && geo->candidateCount <= e.n;
#else
        const bool valid = geo->changes >= mapgpu::ReplayBorder && geo->changes <= e.n;
#endif
        if (!valid || geo->count < 0 || geo->count > map_size(e.cfg.size).continents + 1)
            throw std::runtime_error("无效的大陆分区结果");
        auto &m = e.map;
        // 大陆空间划分不读取随机数或实际编号。编号洗牌仍由 CPU 从气候终态准确接续。
        e.draw_continent_ids();
        m.continent_ids.resize(geo->count);
        std::copy_n(geo->continent, e.n + 2, m.continent.begin());
        std::copy_n(geo->lake, e.n, m.lake.begin());
        std::copy_n(geo->boundary, e.n, m.boundary.begin());
        m.boundary[e.n] = m.boundary[e.off] = m.lake[e.n] = m.lake[e.off] = 0;
#ifdef SEEDLAB_METAL
        e.border_volcanoes(geo->land, geo->edge, {geo->candidates, std::size_t(geo->candidateCount)});
#else
        // 整数临界值处仅在 CPU 重算边界和火山。
        if (geo->changes == mapgpu::ReplayBorder) {
            e.volcanoes();
            return;
        }
        m.volcanoes.clear();
        std::fill(e.bytes[0].begin(), e.bytes[0].end(), 0);
        Engine::Impl::VolcanoPools pools;
        for (int k = 0; k < geo->changes; ++k) {
            const int word = geo->actions[k], i = word % mapgpu::ActionStep;
            if (i >= e.n) throw std::runtime_error("无效的边界动作格号");
            switch (word - i) {
            case mapgpu::Hill:
                m.elevation[i] = 1;
                break;
            case mapgpu::Mountain:
                m.elevation[i] = 2;
                break;
            case mapgpu::Erupt:
                e.place_volcano(i);
                break;
            case mapgpu::Inland:
                pools.at(m.continent[i]).push_back(i);
                break;
            default:
                throw std::runtime_error("无效的边界动作");
            }
        }
        e.rng = {geo->state, geo->calls};
        e.complete_volcanoes(e.volcano_target(geo->land), pools);
#endif
    }
    static const Map &finish(Engine &engine, const mapgpu::Geography *geo = nullptr) {
        auto &e = *engine.impl;
        RiverInput input{};
#ifdef SEEDLAB_CUDA_DRAINAGE
        if (geo && geo->changes != mapgpu::ReplayBorder && e.generator->rules.rivers != MapGenerator::Rivers::coast)
            input = {geo->riverZones, geo->riverScores};
#else
        (void)geo;
#endif
        return e.finish_after_volcanoes(e.cfg.excluded_wonders, input);
    }
};
} // 命名空间 seedlab
