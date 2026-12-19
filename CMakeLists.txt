cmake_minimum_required(VERSION 3.21)
project(SilentHunter3Coop LANGUAGES CXX)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Configure the project for Windows x86 (use -A Win32 in VS2022).")
endif()

enable_language(RC)

add_library(sh3_time STATIC time_control.cpp mission_clock.cpp)
target_compile_features(sh3_time PUBLIC cxx_std_17)

add_executable(sh3_probe probe.cpp)
target_link_libraries(sh3_probe PRIVATE sh3_time)

add_executable(sh3_panel WIN32 panel.cpp live_session.cpp live_link.cpp lan_transport.cpp lan_dialog.rc game_input.cpp)
set_target_properties(sh3_panel PROPERTIES OUTPUT_NAME sh3_sync_panel_v4)
target_compile_definitions(sh3_panel PRIVATE UNICODE _UNICODE)
target_link_libraries(sh3_panel PRIVATE sh3_time shell32 comctl32 ws2_32 iphlpapi bcrypt)

if(MSVC)
    foreach(target sh3_time sh3_probe sh3_panel)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    endforeach()
endif()

