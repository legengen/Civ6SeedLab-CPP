#pragma once
#include "seedlab.hpp"
#include <istream>
#include <utility>

namespace seedlab::cli::rules {
// 开局对象的额外采集协议。预览和批量探针共用解析与求解，网页不另写寻路算法。
struct OpeningSpec {
    StartConfig start;
    std::string condition, priority;
    int radius = 3, max_colonies = -1;
    static OpeningSpec read(std::istream &);
    static std::array<std::uint32_t, 4> reference(const StartResult &s) {
        return {s.state, s.calls, s.roster_state, static_cast<std::uint32_t>(s.player())};
    }
};

enum class Domain { ring, tiles, wonders, rivals, minors, candidates, cities, colonies, coverage };

// 路程按六邻边计。低位是通行层与出发方，高位是互相独立的闭境假设。
class Spatial {
  public:
    enum Route { sea = 1, opponents = 2, close_minors = 4, close_capital = 8 };
    enum Conflict { capital = 1, major = 2, minor = 4 };
    Spatial(const Map &, std::span<const Engine::Rings>, const StartResult &);
    const std::vector<int> &distances(int route);
    int island(int tile);
    int conflicts(int tile);
    bool valid_capital() const;
    void pack(std::vector<std::pair<double, int>> &order, int max_colonies);
    std::span<const int> region(int radius, bool water);
    std::vector<int> candidates, cities;
    bool planned = false;

  private:
    const Map &map;
    std::span<const Engine::Rings> rings;
    const StartResult &start;
    std::array<std::vector<int>, 16> paths;
    std::vector<int> components, queue, covered;
    std::vector<unsigned char> occupied, closed;
    void mark(std::vector<unsigned char> &, int, int);
    void boundaries();
};
} // 命名空间 seedlab::cli::rules
