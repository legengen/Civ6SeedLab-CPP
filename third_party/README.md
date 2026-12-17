# SQLite 嵌入式依赖

`sqlite-amalgamation-3550000.zip` 是 [SQLite 官方发布的 3.55.0 源码合并包](https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip)，保留原始压缩包用于离线构建。SQLite 的[公共领域说明](https://www.sqlite.org/copyright.html)适用于该依赖。

SHA3-256 为 `d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214`。CMake 在配置时核验，解压到构建目录，仅编译 `sqlite3.c`，禁用动态扩展加载。更新依赖时同步更新 `CMakeLists.txt` 中的包名、目录名和校验值。
