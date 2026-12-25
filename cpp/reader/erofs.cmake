# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# Pinned reader and writer. Upstream does not install this internal interface.
set(erofs_src "${KAIRNA_EROFS_SOURCE}")
if(NOT EXISTS "${erofs_src}/lib/super.c")
  message(FATAL_ERROR "Prepare the pinned EROFS sources using packaging/build-reader.sh")
endif()
set(erofs_obj "${CMAKE_CURRENT_BINARY_DIR}/kairna-erofs")
file(MAKE_DIRECTORY "${erofs_obj}")
file(WRITE "${erofs_obj}/config.h" "/* Configuration supplied by the private C target. */\n")
set(erofs_units config io super namei data zmap decompress dir bitops metabox global
                cache xattr fragments compressor exclude compress_hints
                xxhash sha256 dedupe uuid_unparse uuid tar block_list rebuild
                diskbuf dedupe_ext vmdk importer base64 compressor_lz4 compressor_lz4hc
                compressor_liblzma kite_deflate compressor_deflate compressor_libzstd gzran)
add_library(kairna-erofs STATIC "${CMAKE_CURRENT_LIST_DIR}/erofsbridge.c")
# Both embedded libraries define xxh32. Bind every EROFS caller to its own implementation.
target_compile_definitions(kairna-erofs PRIVATE xxh32=kairna_erofs_xxh32)
# Only the engine's validated build operation invokes the embedded tool.
target_sources(kairna-erofs PRIVATE "${erofs_src}/mkfs/main.c" "${CMAKE_CURRENT_LIST_DIR}/erofs_no_blobs.c")
set_source_files_properties("${erofs_src}/mkfs/main.c" PROPERTIES COMPILE_DEFINITIONS main=kairna_erofs_mkfs)
foreach(unit IN LISTS erofs_units)
  target_sources(kairna-erofs PRIVATE "${erofs_src}/lib/${unit}.c")
endforeach()
target_include_directories(kairna-erofs PRIVATE "${erofs_obj}" "${erofs_src}/include")
target_compile_definitions(kairna-erofs PRIVATE HAVE_MEMRCHR HAVE_LINUX_TYPES_H HAVE_ENDIAN_H
    HAVE_SYS_SYSMACROS_H HAVE_STRUCT_STAT_ST_ATIM HAVE_LIBZSTD HAVE_ZLIB HAVE_LIBLZMA
    LZ4_ENABLED LZ4HC_ENABLED HAVE_SYS_RANDOM_H HAVE_GETRANDOM PACKAGE_VERSION="1.9.4")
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

# Instrument only the pinned, single-threaded writer in the build directory.
# Keep the source archive intact and fail on upstream changes to the hooks.
function(kairna_erofs_observe unit anchor callback)
    set(input "${erofs_src}/lib/${unit}.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(READ "${input}" body)
    string(FIND "${body}" "${anchor}" first)
    string(FIND "${body}" "${anchor}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Check erofs-utils progress hook in ${unit}.c")
    endif()
    string(REPLACE "${anchor}" "${callback}\n\t${anchor}" patched "${body}")
    set(out "${erofs_obj}/${unit}.c")
    file(CONFIGURE OUTPUT "${out}" CONTENT "@patched@" @ONLY)
    target_sources(kairna-erofs PRIVATE "${out}")
endfunction()
target_include_directories(kairna-erofs PRIVATE "${erofs_src}/lib")
kairna_erofs_observe(inode [=[erofs_info("file %s dumped]=] [=[
    if (!ret && S_ISREG(inode->i_mode)) {
        extern void kairna_erofs_completed(unsigned long long, unsigned long long, unsigned long long);
        kairna_erofs_completed(inode->dev, inode->i_ino[1], inode->i_size);
    }]=])
kairna_erofs_observe(compress "ctx->remaining -= rx;" [=[
    extern void kairna_erofs_input(unsigned long long);
    kairna_erofs_input(rx);]=])
