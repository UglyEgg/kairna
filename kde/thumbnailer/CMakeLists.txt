cmake_minimum_required(VERSION 3.16)
project(kairna_thumbnailer LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Svg)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6KIO REQUIRED)

add_executable(kairna-thumbnailer src/main.cpp src/thumbnailrender.cpp)
target_link_libraries(kairna-thumbnailer PRIVATE Qt6::Core Qt6::Gui)

target_include_directories(kairna-thumbnailer PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../common
)

configure_file(src/dwarfsthumbnail.json.in dwarfsthumbnail.json @ONLY)

kcoreaddons_add_plugin(dwarfsthumbnail
    SOURCES src/dwarfsthumbnail.cpp src/thumbnailrender.cpp
    INSTALL_NAMESPACE "kf6/thumbcreator")
target_link_libraries(dwarfsthumbnail PRIVATE KF6::KIOGui)
target_compile_definitions(dwarfsthumbnail PRIVATE
    KAIRNA_THUMBNAIL_METADATA_FILE="${CMAKE_CURRENT_BINARY_DIR}/dwarfsthumbnail.json")

set(icon_dir "${CMAKE_CURRENT_SOURCE_DIR}/../mime/icons")
foreach(target kairna-thumbnailer dwarfsthumbnail)
    target_link_libraries(${target} PRIVATE Qt6::Svg)
    qt_add_resources(${target} "kairna_documents"
        PREFIX "/kairna/mime" BASE "${icon_dir}"
        FILES "${icon_dir}/application-x-erofs.svg"
              "${icon_dir}/application-vnd.squashfs.svg"
              "${icon_dir}/application-x-erofs-16.svg"
              "${icon_dir}/application-vnd.squashfs-16.svg"
              "${icon_dir}/application-x-erofs-22.svg"
              "${icon_dir}/application-vnd.squashfs-22.svg"
              "${icon_dir}/application-x-dwarfs.svg"
              "${icon_dir}/application-x-dwarfs-16.svg"
              "${icon_dir}/application-x-dwarfs-22.svg")
endforeach()

install(TARGETS kairna-thumbnailer RUNTIME DESTINATION bin)
install(FILES dwarfs-thumbnailer.desktop DESTINATION share/thumbnailers)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(tst_native_thumbnail tests/tst_native_thumbnail.cpp)
    target_link_libraries(tst_native_thumbnail PRIVATE Qt6::Gui Qt6::Test KF6::KIOGui KF6::CoreAddons)
    target_compile_definitions(tst_native_thumbnail PRIVATE
        KAIRNA_THUMBNAIL_PLUGIN="$<TARGET_FILE:dwarfsthumbnail>")
    add_dependencies(tst_native_thumbnail dwarfsthumbnail)
    add_test(NAME native_thumbnail COMMAND tst_native_thumbnail)
    set_tests_properties(native_thumbnail PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 15)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME thumbnail_render COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/../../tests/thumbnail.py $<TARGET_FILE:kairna-thumbnailer>)
endif()
