#pragma once
#include "maps/generator.hpp"
#include "pipeline.hpp"

// 独立对照程序和网页使用同一份接续逻辑，禁止为网页另写一套随机流。
namespace seedlab {
struct GpuBridge {
    static const Map &terrain(Engine &engine, std::int32_t seed, const lakes::Snapshot *prefix) {
        auto &e = *engine.impl;
        if (e.cfg.script != MapScript::Lakes || e.w != lakes::W || e.h != lakes::H)
            throw std::invalid_argument("仅支持巨大千湖");
        e.begin_generation(seed);
        auto &m = e.map;
        if (!prefix) {
            e.generator->generate(m, e.rng);
            return m;
        }
        m.landmass = {};
        std::copy_n(prefix->land, e.n + 2, m.land.begin());
        std::copy_n(prefix->elevation, e.n + 2, m.elevation.begin());
        std::copy_n(prefix->biome, e.n + 2, m.biome.begin());
        std::copy_n(prefix->calls, 5, m.calls.begin());
        e.rng = {prefix->climateState, prefix->calls[4]};
        return m;
    }
    static Random rng(const Engine &engine) { return engine.impl->rng; }
    static void volcanoes(Engine &engine, const lakes::Geography *geo) {
        auto &e = *engine.impl;
        if (!geo) {
            e.continents();
            e.volcanoes();
            return;
        }
        if (geo->count < 0 || geo->count > lakes::Continents + 1 || geo->changes < lakes::ReplayBorder ||
            geo->changes > e.n)
            throw std::runtime_error("无效的大陆分区结果");
        auto &m = e.map;
        // 大陆空间划分不读取随机数或实际编号。编号洗牌仍由 CPU 从气候终态准确接续。
        e.draw_continent_ids();
        m.continent_ids.resize(geo->count);
        std::copy_n(geo->continent, e.n + 2, m.continent.begin());
        std::copy_n(geo->lake, e.n, m.lake.begin());
        std::copy_n(geo->boundary, e.n, m.boundary.begin());
        m.boundary[e.n] = m.boundary[e.off] = m.lake[e.n] = m.lake[e.off] = 0;
        // 不支持双精度的设备遇到整数临界值时，仅在 CPU 重算边界和火山。
        if (geo->changes == lakes::ReplayBorder) {
            e.volcanoes();
            return;
        }
        m.volcanoes.clear();
        std::fill(e.bytes[0].begin(), e.bytes[0].end(), 0);
        Engine::Impl::VolcanoPools pools;
        for (int k = 0; k < geo->changes; ++k) {
            const int word = geo->actions[k], i = word % lakes::ActionStep;
            if (i >= e.n) throw std::runtime_error("无效的边界动作格号");
            switch (word - i) {
            case lakes::Hill:
                m.elevation[i] = 1;
                break;
            case lakes::Mountain:
                m.elevation[i] = 2;
                break;
            case lakes::Erupt:
                e.place_volcano(i);
                break;
            case lakes::Inland:
                pools.at(m.continent[i]).push_back(i);
                break;
            default:
                throw std::runtime_error("无效的边界动作");
            }
        }
        e.rng = {geo->state, geo->calls};
        e.complete_volcanoes(e.volcano_target(geo->land), pools);
    }
    static const Map &finish(Engine &engine) {
        return engine.impl->finish_after_volcanoes(engine.impl->cfg.excluded_wonders);
    }
};
} // 命名空间 seedlab
