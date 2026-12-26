#pragma once
#include "cli.hpp"

namespace seedlab::cli {
inline constexpr std::size_t recipe_limit = 128 * 1024;
struct Recipe {
    Options options;
    std::string summary;
};
// 方案只生成受支持的筛选参数。资源、领袖与种子都来自文本，不读取网页表单。
Recipe compile_recipe(std::string_view text);
} // 命名空间 seedlab::cli
