# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# Reader-only closure. Upstream does not install this internal interface.
set(erofs_src "${KAIRNA_EROFS_SOURCE}")
if(NOT EXISTS "${erofs_src}/lib/super.c")
  message(FATAL_ERROR "Prepare the pinned EROFS sources using packaging/build-reader.sh")
endif()
set(erofs_obj "${CMAKE_CURRENT_BINARY_DIR}/kairna-erofs")
file(MAKE_DIRECTORY "${erofs_obj}")
file(WRITE "${erofs_obj}/config.h" "/* Configuration supplied by the private C target. */\n")
set(erofs_units config io super namei data zmap decompress dir bitops metabox global
                cache xattr compress fragments compressor)
add_library(kairna-erofs STATIC "${CMAKE_CURRENT_LIST_DIR}/erofsbridge.c")
foreach(unit IN LISTS erofs_units)
  target_sources(kairna-erofs PRIVATE "${erofs_src}/lib/${unit}.c")
endforeach()
target_include_directories(kairna-erofs PRIVATE "${erofs_obj}" "${erofs_src}/include")
target_compile_definitions(kairna-erofs PRIVATE HAVE_MEMRCHR HAVE_LINUX_TYPES_H HAVE_ENDIAN_H
    HAVE_SYS_SYSMACROS_H HAVE_STRUCT_STAT_ST_ATIM HAVE_LIBZSTD HAVE_ZLIB HAVE_LIBLZMA
    LZ4_ENABLED PACKAGE_VERSION="1.9.4")
set_source_files_properties("${erofs_src}/lib/io.c" "${erofs_src}/lib/namei.c" PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE)
target_compile_options(kairna-erofs PRIVATE -ffunction-sections -fdata-sections)
target_link_options(kairna-erofs INTERFACE -Wl,--gc-sections)
find_package(ZLIB REQUIRED)
find_package(LibLZMA REQUIRED)
find_library(KAIRNA_LZ4 NAMES lz4 REQUIRED)
find_path(KAIRNA_LZ4_HEADERS lz4.h REQUIRED)
find_library(KAIRNA_ZSTD NAMES zstd REQUIRED)
target_include_directories(kairna-erofs PRIVATE "${KAIRNA_LZ4_HEADERS}")
target_link_libraries(kairna-erofs PRIVATE "${KAIRNA_LZ4}" "${KAIRNA_ZSTD}" LibLZMA::LibLZMA ZLIB::ZLIB)
