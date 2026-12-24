# SPDX-License-Identifier: GPL-3.0-or-later
find_package(Qt6 6.4 REQUIRED COMPONENTS Core DBus)
find_package(tomlplusplus REQUIRED)
set(CTL_SOURCE "${CMAKE_CURRENT_LIST_DIR}")
file(READ "${CTL_SOURCE}/../../resources/mkdwarfs_schema_v0_15_10.json" CTL_SCHEMA)
file(READ "${CTL_SOURCE}/../../packaging/etc/kairna/config.toml" CTL_PROFILES)
configure_file("${CTL_SOURCE}/resources.cpp.in" "${CMAKE_BINARY_DIR}/ctl-resources.cpp" @ONLY)
add_executable(kairna
  "${CTL_SOURCE}/main.cpp" "${CTL_SOURCE}/arguments.cpp" "${CTL_SOURCE}/core.cpp"
  "${CTL_SOURCE}/config.cpp" "${CTL_SOURCE}/operations.cpp" "${CTL_SOURCE}/recommend.cpp"
  "${CTL_SOURCE}/schema.cpp" "${CTL_SOURCE}/diagnostics.cpp" "${CMAKE_BINARY_DIR}/ctl-resources.cpp")
target_include_directories(kairna PRIVATE "${CTL_SOURCE}")
target_compile_features(kairna PRIVATE cxx_std_23)
target_compile_options(kairna PRIVATE -Wall -Wextra -Wpedantic)
find_library(KAIRNA_LZ4_LIBRARY NAMES lz4 REQUIRED)
target_link_libraries(kairna PRIVATE ${KAIRNA_LZ4_LIBRARY} Qt6::Core Qt6::DBus tomlplusplus::tomlplusplus PkgConfig::ZSTD)
install(TARGETS kairna RUNTIME DESTINATION bin COMPONENT kairna-reader)

file(STRINGS "${CTL_SOURCE}/../../VERSION" CTL_VERSION LIMIT_COUNT 1)
target_compile_definitions(kairna PRIVATE CTL_VERSION="${CTL_VERSION}")
