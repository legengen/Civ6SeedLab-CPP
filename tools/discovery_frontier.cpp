// 独立的只读查询器。输入是全局筛选后的对象行；不链接生成引擎、不打开任务数据库。
#include "metric_limits.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
constexpr int MaxDims = 8, MaxCols = seedlab::discovery::stats::MaxColumns, Meta = 4;
using Count = std::uint64_t;
using Row = std::array<double, MaxCols + Meta>;
using Point = std::array<double, MaxDims>;
struct Entry {
    Point p;
    Row row;
    Count ties = 1;
};
struct Bound {
    int index;
    double low, high;
};

struct Query {
    int cols{}, dims{};
    std::array<int, MaxDims> axis{};
    std::vector<Bound> bounds;
    std::vector<Entry> front;
    Count total = 0, missing = 0, selected = 0;

    bool header() {
        std::string line, tag;
        if (!std::getline(std::cin, line)) return false;
        std::istringstream in(line);
        int n;
        if (!(in >> tag >> cols >> dims >> n) || tag != "F1" || cols < 2 || cols > MaxCols || dims < 2 ||
            dims > std::min(MaxDims, cols) || n < 0 || n > cols)
            return false;
        for (int i = 0; i < dims; ++i)
            if (!(in >> axis[i]) || axis[i] == 0 || axis[i] < -cols || axis[i] > cols) return false;
        for (int i = 0; i < n; ++i) {
            auto &b = bounds.emplace_back();
            if (!(in >> b.index >> b.low >> b.high) || b.index < 0 || b.index >= cols || b.low > b.high)
                return false;
        }
        return !(in >> tag);
    }

    // 先判定缺失，再判断阈值。加了上下限但不在坐标轴上的列也参与有效性检查。
    bool add(const Row &row) {
        ++total;
        Point p{};
        bool pass = true;
        for (const auto &b : bounds) {
            double x = row[Meta + b.index];
            if (!std::isfinite(x)) {
                ++missing;
                return true;
            }
            pass &= x >= b.low && x <= b.high;
        }
        for (int i = 0; i < dims; ++i) {
            const auto a = axis[i];
            const auto x = row[Meta + std::abs(a) - 1];
            if (!std::isfinite(x)) {
                ++missing;
                return true;
            }
            p[i] = a < 0 ? -x : x;
        }
        if (!pass) return true;
        ++selected;
        // 已保留向量互不支配。新行一旦支配某项，就不可能再被另一项支配，可原位交换删除。
        for (std::size_t j = 0; j < front.size();) {
            auto &old = front[j];
            bool greater = false, less = false;
            for (int i = 0; i < dims; ++i) {
                greater |= p[i] > old.p[i];
                less |= p[i] < old.p[i];
                if (greater && less) break;
            }
            if (!greater) {
                if (!less) {
                    ++old.ties;
                    if (std::tie(row[0], row[1], row[2]) < std::tie(old.row[0], old.row[1], old.row[2]))
                        old.row = row;
                }
                // 经常支配新行的点移到前方，加速下一次短路。
                if (j > 3) std::swap(front[j], front[j / 2]);
                return true;
            }
            if (less) {
                ++j;
            } else {
                old = front.back();
                front.pop_back();
            }
        }
        if (front.size() == 4096) return false;
        front.push_back({p, row});
        return true;
    }

    void write() {
        std::sort(front.begin(), front.end(), [](const Entry &a, const Entry &b) { return a.p > b.p; });
        std::cout << std::setprecision(17) << "{\"total\":" << total << ",\"missing\":" << missing
                  << ",\"selected\":" << selected << ",\"points\":[";
        bool first = true;
        for (const auto &e : front) {
            std::cout << (first ? "[" : ",[") << e.ties;
            first = false;
            for (int i = 0; i < Meta + cols; ++i) {
                if (std::isfinite(e.row[i]))
                    std::cout << ',' << e.row[i];
                else
                    std::cout << ",null";
            }
            std::cout << ']';
        }
        std::cout << "]}\n";
    }
};
} // 命名空间

int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    std::ios::sync_with_stdio(false);
    std::cin.tie(nullptr);
    Query q;
    if (!q.header()) return 1;
    Row row{};
    const auto stride = static_cast<std::streamsize>((q.cols + Meta) * sizeof(double));
    while (std::cin.read(reinterpret_cast<char *>(row.data()), stride)) {
        if (!q.add(row)) return 2;
    }
    if (!std::cin.eof() || std::cin.gcount()) return 1;
    q.write();
}
