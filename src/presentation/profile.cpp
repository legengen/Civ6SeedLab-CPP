#include "presentation/profile.hpp"
#include <iomanip>
#include <ostream>
#include <sstream>

namespace seedlab::cli {
void print_profile(std::ostream &out, std::span<const diagnostics::Profile> workers, std::uint64_t maps) {
    using namespace std::chrono;
    constexpr std::array names{"plots",        "tectonics", "lonely_mountains", "climate",
                               "continents",   "volcanoes", "rivers",           "lakes",
                               "water_bodies", "cover",     "wonders",          "resources",
                               "starts"};
    diagnostics::Profile total;
    static_assert(names.size() == total.stages.size());
    for (const auto &worker : workers) total.merge(worker);
    std::int64_t ns = 0;
    for (const auto &s : total.stages) ns += duration_cast<nanoseconds>(s.elapsed).count();
    std::ostringstream json;
    json << std::fixed << std::setprecision(3) << "{\"maps\":" << maps << ",\"worker_ns\":" << ns
         << ",\"stages\":[";
    bool first = true;
    for (unsigned i = 0; i < names.size(); ++i) {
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
