# 远端使用同一份 CMake 源文件清单，不在部署脚本另列地图。仅打包探针真正依赖的头文件。
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(worker_headers include/seedlab.hpp src/internal.hpp src/maps/generator.hpp src/starts.hpp
                   src/leader_data.hpp src/city_data.hpp src/discovery.hpp
                   src/options.hpp src/goods.hpp src/rules.hpp src/spatial.hpp src/statistics.hpp
                   src/metric_limits.hpp)
foreach(target IN ITEMS seedlab_core seedlab_rules discovery discovery_probe)
  get_target_property(units ${target} SOURCES)
  list(APPEND worker_units ${units})
endforeach()
add_custom_target(seedlab_distributed ALL
  COMMAND "${Python3_EXECUTABLE}" -B -X utf8 "${CMAKE_CURRENT_SOURCE_DIR}/bundle.py"
          "$<TARGET_FILE:discovery_probe>" "$<TARGET_FILE:discovery_map>" ${worker_units} ${worker_headers}
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  DEPENDS seedlab discovery_probe discovery_map
  COMMENT "打包同一版本的 Mac 统计探针源码"
  VERBATIM)
if(BUILD_TESTING)
  add_test(NAME discovery_remote COMMAND "${Python3_EXECUTABLE}" -B -X utf8
           "${PROJECT_SOURCE_DIR}/tests/discovery_remote.py" $<TARGET_FILE:discovery_probe>)
  set_tests_properties(discovery_remote PROPERTIES TIMEOUT 120)
endif()
