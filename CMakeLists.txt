cmake_minimum_required(VERSION 3.16)
project(obsbot-control LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin" CACHE PATH "Application output directory")
option(OBSBOT_BUILD_GTK_GUI "Build the GNOME camera controls" ON)
option(OBSBOT_BUILD_OBS_SOURCE "Build the Meet SE 2 direct USB source for OBS Studio" OFF)

option(BUILD_TESTING "Build hardware-independent regression tests" OFF)
include(CTest)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    include(CheckPIESupported)
    check_pie_supported()
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    add_compile_options(-fstack-protector-strong -fstack-clash-protection
        "$<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3>")
    add_link_options(-Wl,-z,relro,-z,now)
endif()

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(PROFILE_DEPS REQUIRED IMPORTED_TARGET glib-2.0 yaml-0.1)

# Keep the Linux implementation separate so camera-test can supply simulated video I/O.
add_library(obsbot-v4l2 STATIC src/common/V4l2Backend.cpp)
add_library(obsbot-linux-video OBJECT src/common/VideoSystem.cpp)
set_target_properties(obsbot-v4l2 obsbot-linux-video PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(obsbot-v4l2 PUBLIC src/common)
target_link_libraries(obsbot-v4l2 PUBLIC Threads::Threads)

add_library(obsbot-profiles STATIC
    src/common/CameraProfile.cpp
    src/common/MeetSe2Profile.cpp
    src/common/V4l2Profile.cpp
    src/common/Settings.cpp
)
target_link_libraries(obsbot-profiles PUBLIC obsbot-v4l2 PRIVATE PkgConfig::PROFILE_DEPS)

if(BUILD_TESTING)
    add_executable(settings-test tests/SettingsTest.cpp)
    target_link_libraries(settings-test PRIVATE obsbot-profiles PkgConfig::PROFILE_DEPS)
    add_test(NAME settings COMMAND settings-test)
    set_tests_properties(settings PROPERTIES TIMEOUT 30)

    add_executable(camera-test tests/CameraTest.cpp tests/SimulatedCamera.cpp src/cli/Commands.cpp)
    set_target_properties(settings-test camera-test PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/tests")
    target_link_libraries(camera-test PRIVATE obsbot-profiles PkgConfig::PROFILE_DEPS)
    target_include_directories(camera-test PRIVATE src/cli)
    foreach(scenario discovery controls meet2 meet-se2 cli)
        add_test(NAME camera-${scenario} COMMAND camera-test ${scenario})
        set_tests_properties(camera-${scenario} PROPERTIES TIMEOUT 30)
    endforeach()
endif()

add_executable(obsbot-cli src/cli/main.cpp src/cli/Commands.cpp)
target_link_libraries(obsbot-cli PRIVATE obsbot-profiles obsbot-linux-video)
install(TARGETS obsbot-cli RUNTIME DESTINATION bin)

if(OBSBOT_BUILD_GTK_GUI)
    pkg_check_modules(GTK_GUI REQUIRED IMPORTED_TARGET gtk4 libadwaita-1>=1.5 gstreamer-video-1.0)
    add_executable(obsbot-gtk
        src/gtk/main.cpp
        src/gtk/CameraWindow.cpp
        src/gtk/SleepBackground.cpp
        src/gtk/CameraControls.cpp
        src/gtk/CameraPreview.cpp
    )
    target_link_libraries(obsbot-gtk PRIVATE obsbot-profiles obsbot-linux-video PkgConfig::GTK_GUI)
    install(TARGETS obsbot-gtk RUNTIME DESTINATION bin)
    install(FILES obsbot-control.desktop DESTINATION share/applications)
    install(FILES resources/icons/camera.svg DESTINATION share/icons/hicolor/scalable/apps RENAME obsbot-control.svg)
endif()

if(OBSBOT_BUILD_OBS_SOURCE)
    find_package(libobs CONFIG REQUIRED)
    find_package(Qt6 REQUIRED COMPONENTS Gui)
    add_library(obsbot-meet-se2 MODULE src/obs/MeetSe2Source.cpp src/obs/MeetSe2Preview.cpp)
    target_link_libraries(obsbot-meet-se2 PRIVATE OBS::libobs Qt6::Gui obsbot-v4l2 obsbot-linux-video)
    set_target_properties(obsbot-meet-se2 PROPERTIES PREFIX "")
endif()
