# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.24)

file(READ "${CMAKE_CURRENT_LIST_DIR}/../kf6-plugin/VERSION" KAIRNA_MANAGER_VERSION)
string(STRIP "${KAIRNA_MANAGER_VERSION}" KAIRNA_MANAGER_VERSION)
project(kairna_manager VERSION "${KAIRNA_MANAGER_VERSION}" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(ECM 6.0 REQUIRED NO_MODULE)
list(APPEND CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../common)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets DBus Concurrent)
find_package(KF6CoreAddons REQUIRED)
find_package(KF6XmlGui REQUIRED)
find_package(KF6GuiAddons REQUIRED)
find_package(KF6I18n REQUIRED)
find_package(KF6Service REQUIRED)
find_package(KF6Config REQUIRED)
find_package(KF6KIO REQUIRED)
find_package(KF6JobWidgets REQUIRED)
find_package(KF6Notifications REQUIRED)
find_package(KF6WidgetsAddons REQUIRED)
find_package(KF6IconThemes 6.3 REQUIRED)

set(PLUGIN_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../kf6-plugin/src")
set(TRAY_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../tray/src")

# These are the same source components consumed by Dolphin and the tray. Keep
# this an internal static target: it shares implementation without creating a
# public library ABI that the project would have to support independently.
qt_add_resources(HELP_RESOURCES ../common/help.qrc)
add_library(kairna-manager-ui STATIC
    ../common/applicationhelp.cpp
    src/managerwindow.cpp
    src/comparison.cpp
    src/operation.cpp
    src/operation.h
    src/managerwindow.h
    src/imagebrowserwidget.cpp
    src/imagebrowserwidget.h
    src/photopreview.cpp
    ${PLUGIN_SRC}/extractionfeedback.cpp
    ${PLUGIN_SRC}/extractionfeedback.h
    ../common/operationstatus.cpp
    ../common/operationstatus.h
    src/visualizationwidgets.cpp
    src/visualizationwidgets.h
    ${PLUGIN_SRC}/backendquery.h
    ${PLUGIN_SRC}/bannerwidget.cpp
    ${PLUGIN_SRC}/builddialog.cpp
    ${PLUGIN_SRC}/buildfeedback.cpp
    ${PLUGIN_SRC}/checksumdialog.cpp
    ${PLUGIN_SRC}/detailsdialog.cpp
    ${PLUGIN_SRC}/kairnajob.cpp
    ${PLUGIN_SRC}/kairnajson.cpp
    ${PLUGIN_SRC}/kairnamodel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../common/kairnarunner.cpp
    ${PLUGIN_SRC}/envelopetext.cpp
    ${PLUGIN_SRC}/integritycheckdialog.cpp
    ${PLUGIN_SRC}/logging.cpp
    ${PLUGIN_SRC}/mountscache.cpp
    ${PLUGIN_SRC}/notifications.cpp
    ${PLUGIN_SRC}/profileeditordialog.cpp
    ${PLUGIN_SRC}/recommendation.cpp
    ${PLUGIN_SRC}/trayagentjob.cpp

    ${TRAY_SRC}/settingsdialog.cpp
    ${TRAY_SRC}/fileassociations.cpp
)
set_target_properties(kairna-manager-ui PROPERTIES AUTOMOC ON)
# Link the resource object directly into each executable so static linking cannot discard it.
target_sources(kairna-manager-ui INTERFACE ${HELP_RESOURCES})
target_include_directories(kairna-manager-ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../common
    ${PLUGIN_SRC}
    ${TRAY_SRC}
)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../tray/VERSION" KAIRNA_TRAY_VERSION LIMIT_COUNT 1)
target_compile_definitions(kairna-manager-ui PRIVATE QT_NO_KEYWORDS
    KAIRNA_TRAY_VERSION="${KAIRNA_TRAY_VERSION}"
    KAIRNA_PLUGIN_VERSION="${KAIRNA_MANAGER_VERSION}"
    KAIRNA_DBUS_API_MAJOR=1)
target_link_libraries(kairna-manager-ui PUBLIC
    Qt6::Core Qt6::Widgets Qt6::DBus Qt6::Concurrent
    KF6::Service KF6::ConfigCore KF6::GuiAddons KF6::XmlGui KF6::CoreAddons KF6::I18n KF6::JobWidgets KF6::Notifications
    KF6::KIOCore KF6::KIOWidgets KF6::KIOFileWidgets KF6::WidgetsAddons
)

qt_add_executable(kairna-manager src/main.cpp)
target_link_libraries(kairna-manager PRIVATE kairna-manager-ui KF6::IconThemes)
qt_add_resources(kairna-manager "utility-branding"
    PREFIX "/kairna/branding"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/../tray/resources"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/../tray/resources/kairna-app.svg"
)
target_compile_definitions(kairna-manager PRIVATE
    KAIRNA_MANAGER_VERSION="${KAIRNA_MANAGER_VERSION}")

install(TARGETS kairna-manager RUNTIME DESTINATION ${KDE_INSTALL_BINDIR})

include(../common/translations.cmake)
install(FILES quest.entropy.kairna.Manager.desktop
    DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES quest.entropy.kairna.Manager.metainfo.xml
    DESTINATION ${KDE_INSTALL_METAINFODIR})

option(BUILD_TESTING "Build the test suite" ON)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    add_executable(tst_manager_window tests/tst_manager_window.cpp)
    target_link_libraries(tst_manager_window PRIVATE kairna-manager-ui Qt6::Test)
    find_program(DBUS_RUN_SESSION_EXECUTABLE dbus-run-session REQUIRED)
    set(MANAGER_TEST_HOME "${CMAKE_CURRENT_BINARY_DIR}/manager-test-home")
    file(MAKE_DIRECTORY "${MANAGER_TEST_HOME}" "${MANAGER_TEST_HOME}/runtime")
    file(CHMOD "${MANAGER_TEST_HOME}" "${MANAGER_TEST_HOME}/runtime"
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    set(MANAGER_TEST_BUS "${CMAKE_CURRENT_BINARY_DIR}/manager-test-bus.conf")
    file(WRITE "${MANAGER_TEST_BUS}" "<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth><policy context='default'><allow own='*'/><allow send_destination='*'/><allow receive_sender='*'/></policy></busconfig>")
    add_test(NAME tst_manager_window COMMAND ${CMAKE_COMMAND} -E env
        --unset=DBUS_SESSION_BUS_ADDRESS
        "HOME=${MANAGER_TEST_HOME}" "XDG_CONFIG_HOME=${MANAGER_TEST_HOME}/config"
        "XDG_DATA_HOME=${MANAGER_TEST_HOME}/data" "XDG_CACHE_HOME=${MANAGER_TEST_HOME}/cache"
        "XDG_STATE_HOME=${MANAGER_TEST_HOME}/state" "XDG_RUNTIME_DIR=${MANAGER_TEST_HOME}/runtime"
        "KAIRNA_TEST_PRIVATE_BUS=1" "QT_QPA_PLATFORM=offscreen"
        ${DBUS_RUN_SESSION_EXECUTABLE} --config-file=${MANAGER_TEST_BUS} -- $<TARGET_FILE:tst_manager_window>)
    set_tests_properties(tst_manager_window PROPERTIES TIMEOUT 45)
    add_executable(tst_imagebrowserwidget tests/tst_imagebrowserwidget.cpp)
    target_link_libraries(tst_imagebrowserwidget PRIVATE kairna-manager-ui Qt6::Test)
    add_test(NAME tst_imagebrowserwidget COMMAND tst_imagebrowserwidget)
    add_executable(tst_extractionfeedback tests/tst_extractionfeedback.cpp)
    target_link_libraries(tst_extractionfeedback PRIVATE kairna-manager-ui Qt6::Test)
    add_test(NAME tst_extractionfeedback COMMAND tst_extractionfeedback)
    set(MANAGER_TEST_CONFIG "${CMAKE_CURRENT_BINARY_DIR}/test-config")
    file(MAKE_DIRECTORY "${MANAGER_TEST_CONFIG}")
    set_tests_properties(tst_imagebrowserwidget tst_extractionfeedback PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;XDG_CONFIG_HOME=${MANAGER_TEST_CONFIG};DBUS_SESSION_BUS_ADDRESS=unix:path=${CMAKE_CURRENT_BINARY_DIR}/no-session-bus"
        TIMEOUT 30)
endif()
