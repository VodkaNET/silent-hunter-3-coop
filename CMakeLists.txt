cmake_minimum_required(VERSION 3.21)
project(SilentHunter3Coop VERSION 0.36.1 LANGUAGES CXX)
configure_file(panel_version.h.in panel_version.h @ONLY)

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Configure the project for Windows x86 (use -A Win32 in VS2022).")
endif()

enable_language(RC)

add_library(sh3_time STATIC time_control.cpp mission_clock.cpp)
target_compile_features(sh3_time PUBLIC cxx_std_17)

add_executable(sh3_probe probe.cpp native_lan_probe.cpp)
target_link_libraries(sh3_probe PRIVATE sh3_time shell32)

add_executable(sh3_profile_file_trace native_profile_file_trace.cpp)
target_compile_features(sh3_profile_file_trace PRIVATE cxx_std_17)
target_link_libraries(sh3_profile_file_trace PRIVATE advapi32 tdh)

set(imgui_dir third_party/imgui)
add_library(sh3_imgui STATIC
    ${imgui_dir}/imgui.cpp
    ${imgui_dir}/imgui_draw.cpp
    ${imgui_dir}/imgui_tables.cpp
    ${imgui_dir}/imgui_widgets.cpp
    ${imgui_dir}/backends/imgui_impl_win32.cpp
    ${imgui_dir}/backends/imgui_impl_dx11.cpp)
target_include_directories(sh3_imgui PUBLIC ${imgui_dir} ${imgui_dir}/backends)
target_link_libraries(sh3_imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)

add_executable(sh3_panel WIN32 panel.cpp ui_text.cpp discord_presence.cpp panel_graphics.cpp panel_tabs.cpp panel_footer.cpp panel_images.cpp player_panel.cpp panel_assets.rc
    live_session.cpp game_exit.cpp live_link.cpp lan_transport.cpp patrol_share.cpp mission_cleanup.cpp player_profile.cpp game_input.cpp career.cpp career_panel.cpp ally_camera.cpp career_picker.cpp career_saves.cpp combat_log.cpp guest_saves.cpp career_renown.cpp career_return.cpp native_patrol.cpp patrol_watch.cpp port_save.cpp armament.cpp lan_score_image.cpp realism.cpp game_overlay.cpp)
set_target_properties(sh3_panel PROPERTIES OUTPUT_NAME sh3_sync_panel_v${PROJECT_VERSION})
target_compile_definitions(sh3_panel PRIVATE UNICODE _UNICODE)
target_include_directories(sh3_panel PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
set_property(SOURCE panel_assets.rc APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_BINARY_DIR}/panel_version.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/silent-hunter-iii.png"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/silent-hunter-iii.ico")
target_link_libraries(sh3_panel PRIVATE sh3_time wevtapi sh3_imgui shell32 comdlg32 ws2_32 iphlpapi bcrypt msimg32 windowscodecs ole32 windowsapp)

if(MSVC)
    foreach(target sh3_time sh3_probe sh3_panel sh3_profile_file_trace)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    endforeach()
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(sh3_language_tests tests/ui_language_tests.cpp ui_text.cpp panel_tabs.cpp panel_footer.cpp)
    target_include_directories(sh3_language_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
    target_compile_features(sh3_language_tests PRIVATE cxx_std_17)
    target_link_libraries(sh3_language_tests PRIVATE sh3_imgui)
    if(MSVC)
        target_compile_options(sh3_language_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME sh3_interface_language COMMAND sh3_language_tests)

    add_executable(sh3_mouse_tests tests/mouse_tests.cpp game_input.cpp ally_camera.cpp)
    target_link_libraries(sh3_mouse_tests PRIVATE sh3_time)
    target_compile_features(sh3_mouse_tests PRIVATE cxx_std_17)
    target_include_directories(sh3_mouse_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(sh3_mouse_tests PRIVATE UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(sh3_mouse_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME sh3_mouse_sensitivity COMMAND sh3_mouse_tests)

    add_executable(sh3_discord_tests tests/discord_tests.cpp discord_presence.cpp)
    target_compile_features(sh3_discord_tests PRIVATE cxx_std_17)
    target_include_directories(sh3_discord_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(sh3_discord_tests PRIVATE windowsapp)
    if(MSVC)
        target_compile_options(sh3_discord_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME sh3_discord_ipc COMMAND sh3_discord_tests)
    set_tests_properties(sh3_discord_ipc PROPERTIES TIMEOUT 40)

    add_executable(sh3_career_tests tests/career_tests.cpp ui_text.cpp career_panel.cpp ally_camera.cpp career_picker.cpp career_saves.cpp combat_log.cpp guest_saves.cpp panel_graphics.cpp panel_images.cpp lan_score_image.cpp
        career.cpp career_renown.cpp career_return.cpp native_patrol.cpp patrol_watch.cpp port_save.cpp armament.cpp realism.cpp
        live_link.cpp live_session.cpp game_exit.cpp lan_transport.cpp patrol_share.cpp mission_cleanup.cpp player_profile.cpp)
    target_include_directories(sh3_career_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(sh3_career_tests PRIVATE sh3_time wevtapi ws2_32 iphlpapi bcrypt
        sh3_imgui shell32 comdlg32 msimg32 windowscodecs ole32 windowsapp)
    target_compile_definitions(sh3_career_tests PRIVATE UNICODE _UNICODE SH3_ARMAMENT_TEST)
    if(MSVC)
        target_compile_options(sh3_career_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_executable(sh3_room_tests tests/room_tests.cpp live_link.cpp lan_transport.cpp player_profile.cpp)
    target_include_directories(sh3_room_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(sh3_room_tests PRIVATE sh3_time ws2_32 iphlpapi bcrypt)
    if(MSVC)
        target_compile_options(sh3_room_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME sh3_career_return COMMAND sh3_career_tests --return)
    add_test(NAME sh3_patrol_watch COMMAND sh3_career_tests --watch)
    add_test(NAME sh3_lan_realism COMMAND sh3_career_tests --realism)
    add_test(NAME sh3_crew_armament COMMAND sh3_career_tests --crew)
    add_test(NAME sh3_room_eight COMMAND sh3_room_tests)
    add_test(NAME sh3_lobby_loadout COMMAND sh3_career_tests --lobby)
    add_test(NAME sh3_stock_lobby COMMAND sh3_career_tests --stock-lobby)
    add_test(NAME sh3_port_lobby COMMAND sh3_career_tests --port-lobby)
    set_tests_properties(sh3_stock_lobby sh3_port_lobby sh3_lobby_loadout PROPERTIES TIMEOUT 30)
    set_tests_properties(sh3_stock_lobby sh3_port_lobby sh3_lobby_loadout sh3_room_eight PROPERTIES RUN_SERIAL TRUE)
    add_test(NAME sh3_career_port_cycle COMMAND sh3_career_tests)
    add_test(NAME sh3_combat_log COMMAND sh3_career_tests --combat)
    add_test(NAME sh3_saved_careers COMMAND sh3_career_tests --browser)
    add_test(NAME sh3_career_renown COMMAND sh3_career_tests --renown-debug)
endif()
