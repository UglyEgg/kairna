# Boost.Process v2 requires a compiled library in newer Boost releases.
if(Boost_VERSION VERSION_GREATER_EQUAL 1.87 AND NOT TARGET Boost::process)
  message(FATAL_ERROR "Install Boost.Process development libraries for this Boost version")
endif()
# SPDX-License-Identifier: GPL-3.0-or-later
# Included at the end of the pinned DwarFS project by project-hook.cmake.
find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
find_package(PkgConfig REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
pkg_check_modules(ISOFs REQUIRED IMPORTED_TARGET libisofs-1>=1.5.4 libudfread>=1.1.2)
pkg_check_modules(KAIRNA_FUSE REQUIRED IMPORTED_TARGET fuse3)
pkg_check_modules(YAML REQUIRED IMPORTED_TARGET yaml-0.1)
pkg_check_modules(SQUASH REQUIRED libsquashfs1>=1.3.2)
include("${CMAKE_CURRENT_LIST_DIR}/erofs.cmake")
add_executable(kairna-reader "${CMAKE_CURRENT_LIST_DIR}/main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/erofsreader.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/isoreader.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/cramreader.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/erofswriter.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/squashreader.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/squashwriter.cpp")
target_include_directories(kairna-reader SYSTEM PRIVATE ${SQUASH_INCLUDE_DIRS})
target_link_directories(kairna-reader PRIVATE ${SQUASH_STATIC_LIBRARY_DIRS})
target_link_libraries(kairna-reader PRIVATE OpenSSL::Crypto PkgConfig::KAIRNA_FUSE ${SQUASH_STATIC_LIBRARIES})
target_compile_features(kairna-reader PRIVATE cxx_std_23)
target_link_libraries(kairna-reader PRIVATE kairna-erofs PkgConfig::ISOFs PkgConfig::YAML ZLIB::ZLIB Qt6::Core dwarfs_tool dwarfs_reader dwarfs_extractor mkdwarfs_main dwarfsck_main dwarfsextract_main dwarfs_main ${DWARFS_FMT_LIB})
target_compile_options(kairna-reader PRIVATE -Wall -Wextra -Wpedantic)
install(TARGETS kairna-reader RUNTIME DESTINATION libexec COMPONENT kairna-reader)
install(FILES "${CMAKE_SOURCE_DIR}/LICENSE" DESTINATION share/licenses/kairna/dwarfs
        COMPONENT kairna-reader)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/LICENSES/"
        DESTINATION share/licenses/kairna/dwarfs COMPONENT kairna-reader)

set_target_properties(kairna-reader PROPERTIES OUTPUT_NAME kairna-engine)
include("${CMAKE_CURRENT_LIST_DIR}/../cli/CMakeLists.txt")
