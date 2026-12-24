# Boost.Process v2 requires a compiled library in newer Boost releases.
if(Boost_VERSION VERSION_GREATER_EQUAL 1.87 AND NOT TARGET Boost::process)
  message(FATAL_ERROR "Install Boost.Process development libraries for this Boost version")
endif()
# SPDX-License-Identifier: GPL-3.0-or-later
# Included at the end of the pinned DwarFS project by project-hook.cmake.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
add_executable(kairna-reader "${CMAKE_CURRENT_LIST_DIR}/main.cpp")
target_compile_features(kairna-reader PRIVATE cxx_std_23)
target_link_libraries(kairna-reader PRIVATE Qt6::Core dwarfs_tool dwarfs_reader dwarfs_extractor mkdwarfs_main dwarfsck_main dwarfsextract_main dwarfs_main ${DWARFS_FMT_LIB})
target_compile_options(kairna-reader PRIVATE -Wall -Wextra -Wpedantic)
install(TARGETS kairna-reader RUNTIME DESTINATION libexec COMPONENT kairna-reader)
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" DESTINATION share/licenses/kairna/dwarfs
        COMPONENT kairna-reader)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/LICENSES/"
        DESTINATION share/licenses/kairna/dwarfs COMPONENT kairna-reader)

set_target_properties(kairna-reader PROPERTIES OUTPUT_NAME kairna-engine)
include("${CMAKE_CURRENT_LIST_DIR}/../cli/CMakeLists.txt")
