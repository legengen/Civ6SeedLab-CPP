#include "presentation/profile.hpp"
#include <iomanip>
#include <ostream>
#include <sstream>

namespace seedlab::cli {
void print_profile(std::ostream &out, std::span<const diagnostics::Profile> workers, std::uint64_t maps) {
    using namespace std::chrono;
    constexpr std::array names{"plots",
                               "tectonics",
                               "lonely_mountains",
                               "climate",
                               "continents",
                               "volcanoes",
                               "rivers",
                               "lakes",
                               "water_bodies",
                               "cover",
                               "wonders",
                               "resources",
                               "starts",
                               "resource_extras",
                               "resource_neighbors",
                               "resource_lowlands",
                               "resource_index",
                               "resource_luxuries",
                               "resource_strategics",
                               "resource_bonus",
                               "resource_cleanup",
                               "start_flags",
                               "start_fertility",
                               "start_regions",
                               "start_partition",
                               "start_choose",
                               "start_assign",
                               "continent_split",
                               "continent_spread",
                               "continent_water",
                               "river_scores",
                               "river_sources",
                               "wonder_masks",
                               "wonder_shapes",
                               "wonder_place"};
    diagnostics::Profile total;
    static_assert(names.size() == total.stages.size());
    for (const auto &worker : workers) total.merge(worker);
    // 沿用原有一级阶段口径，details 是其中的明细，不额外增加 worker_ns 或父阶段调用数。
    using diagnostics::Stage;
    constexpr unsigned first_detail = static_cast<unsigned>(Stage::resource_extras);
    for (unsigned i = first_detail; i < names.size(); ++i) {
        const auto stage = static_cast<Stage>(i);
        const auto parent = stage < Stage::start_flags       ? Stage::resources
                            : stage < Stage::continent_split ? Stage::starts
                            : stage < Stage::river_scores    ? Stage::continents
                            : stage < Stage::wonder_masks    ? Stage::rivers
                                                             : Stage::wonders;
        total.stages[static_cast<unsigned>(parent)].elapsed += total.stages[i].elapsed;
    }
    std::int64_t ns = 0;
    for (unsigned i = 0; i < first_detail; ++i)
        ns += duration_cast<nanoseconds>(total.stages[i].elapsed).count();
    std::ostringstream json;
    json << std::fixed << std::setprecision(3) << "{\"maps\":" << maps << ",\"worker_ns\":" << ns
         << ",\"stages\":[";
    bool first = true;
    for (unsigned i = 0; i < names.size(); ++i) {
        if (i == first_detail) {
            json << "],\"details\":[";
            first = true;
        }
        const auto &s = total.stages[i];
        if (!s.calls) continue;
        const auto time = duration_cast<nanoseconds>(s.elapsed).count();
        if (!first) json << ',';
        first = false;
        json << "{\"name\":\"" << names[i] << "\",\"calls\":" << s.calls << ",\"ns\":" << time
             << ",\"us_per_map\":" << (maps ? time / 1000.0 / maps : 0)
             << ",\"percent\":" << (ns ? 100.0 * time / ns : 0) << '}';
    }
    out << json.str() << "]}\n";
}
} // 命名空间 seedlab::cli
