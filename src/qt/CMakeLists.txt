find_package(Qt6 REQUIRED COMPONENTS Network Multimedia)
add_subdirectory(visit)
add_subdirectory(games)
add_subdirectory(pmx)
add_library(perch_qt_ui STATIC DesktopPet.cpp DesktopSession.cpp ../avatar/Character.cpp ../plugin/PluginManager.cpp ../plugin/PluginSettingsWindow.cpp QtRenderer.cpp PetMotion.cpp VmdMotion.cpp VmdMusicLibrary.cpp VmdMusicClock.cpp VmdMusicWindow.cpp VmdMusicTargets.cpp MotionPreparation.cpp ../GeneratedMotion.cpp)
target_include_directories(perch_qt_ui PRIVATE "${PROJECT_SOURCE_DIR}/src/third_party/directxmath")
if(NOT MSVC)
  target_include_directories(perch_qt_ui PRIVATE "${PROJECT_SOURCE_DIR}/src/third_party/directxmath/annotations")
endif()
set_target_properties(perch_qt_ui PROPERTIES AUTOMOC ON)
if(WIN32)
  target_sources(perch_qt_ui PRIVATE WindowSurfacesWindows.cpp)
  target_link_libraries(perch_qt_ui PUBLIC dwmapi user32 shell32)
else()
  find_package(Qt6 REQUIRED COMPONENTS DBus)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
  target_sources(perch_qt_ui PRIVATE WindowSurfacesLinux.cpp)
  qt_add_resources(perch_qt_ui perch_kwin PREFIX "/perch" FILES WindowSurfacesKWin.js)
  target_link_libraries(perch_qt_ui PUBLIC Qt6::DBus PkgConfig::XCB)
endif()
target_sources(perch_qt_ui PRIVATE
  ../third_party/TgaLoader.cpp ../Planner.cpp ../Calendar.cpp ../Memory.cpp ../Bond.cpp ../VoicevoxCore.cpp ../Text.cpp
  services/OriginalSettings.cpp services/DesktopTools.cpp services/DesktopToolsAlbum.cpp services/DesktopToolsAlarms.cpp services/DesktopToolsPlanner.cpp services/DesktopToolsSettings.cpp services/DesktopToolsHotkey.cpp services/DesktopToolsPlatform.cpp services/GraphicsDevice.cpp
  services/Conversation.cpp services/ConversationApi.cpp services/ConversationNetwork.cpp services/ConversationVoice.cpp)
target_link_libraries(perch_qt_ui PUBLIC MMP::PluginSDK perch_pmx Qt6::Network Qt6::Multimedia Qt6::Concurrent)
target_sources(perch_qt_ui PRIVATE services/Visits.cpp)
target_link_libraries(perch_qt_ui PUBLIC perch_visit perch_visit_games)
if(WIN32)
  target_link_libraries(perch_qt_ui PRIVATE crypt32 ole32 oleaut32)
endif()
target_compile_definitions(perch_qt_ui PUBLIC QT_NO_KEYWORDS)
target_include_directories(perch_qt_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PROJECT_SOURCE_DIR}/src/avatar ${PROJECT_SOURCE_DIR}/src/plugin)
target_link_libraries(perch_qt_ui PUBLIC MMP::Runtime3D Qt6::Widgets Qt6::Gui)
if(MSVC)
  target_compile_options(perch_qt_ui PUBLIC /utf-8 /bigobj)
endif()

qt_add_executable(perch_qt main.cpp)
find_package(Git QUIET)
set(perch_build_revision "source")
set(perch_source_revision "source")
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse --short HEAD
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" OUTPUT_VARIABLE perch_git_revision
    RESULT_VARIABLE perch_git_status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(perch_git_status EQUAL 0 AND perch_git_revision)
    set(perch_build_revision "${perch_git_revision}")
    execute_process(COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
      WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" OUTPUT_VARIABLE perch_source_revision
      OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
endif()
string(TOLOWER "${CMAKE_SYSTEM_NAME}" perch_package_platform)
set(perch_build_info "${CMAKE_CURRENT_BINARY_DIR}/build-info-${perch_package_platform}.json")
file(WRITE "${perch_build_info}"
  "{\"sourceRevision\":\"${perch_source_revision}\",\"version\":\"${PROJECT_VERSION}\",\"platform\":\"${CMAKE_SYSTEM_NAME}\"}\n")
install(FILES "${perch_build_info}" DESTINATION .)
target_compile_definitions(perch_qt PRIVATE
  PERCH_APP_VERSION="${PROJECT_VERSION}" PERCH_BUILD_REVISION="${perch_build_revision}")
if(WIN32)
  # An external qt.conf next to both executables would redirect the Linux
  # frontend away from its system platform plugins as well.
  qt_add_resources(perch_qt perch_windows_paths PREFIX "/qt/etc"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/windows" FILES "${CMAKE_CURRENT_SOURCE_DIR}/windows/qt.conf")
endif()
set_target_properties(perch_qt PROPERTIES OUTPUT_NAME "MikuMikuPerch" WIN32_EXECUTABLE TRUE)
target_link_libraries(perch_qt PRIVATE perch_qt_ui Qt6::Concurrent)
add_custom_target(perch_qt_assets
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/res/idle" "$<TARGET_FILE_DIR:perch_qt>/res/idle"
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/shaders/mmd" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt"
  VERBATIM)
add_dependencies(perch_qt perch_qt_assets)
install(TARGETS perch_qt RUNTIME DESTINATION .)
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" DESTINATION .)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/shaders/mmd/" DESTINATION shaders/qt)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/res/idle" DESTINATION res)

install(FILES "${PROJECT_SOURCE_DIR}/src/third_party/saba/LICENSE" DESTINATION licenses RENAME Saba-MIT.txt)
install(FILES "${PROJECT_SOURCE_DIR}/licenses/DirectXMath-LICENSE.txt" DESTINATION licenses)
add_test(NAME original_model_fixture COMMAND "${Python3_EXECUTABLE}"
  "${PROJECT_SOURCE_DIR}/tests/tools/make_pmx_fixture.py" "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx")
set_tests_properties(original_model_fixture PROPERTIES FIXTURES_SETUP OriginalModel)
add_executable(perch_visits_test "${PROJECT_SOURCE_DIR}/tests/qt/VisitsTests.cpp")
target_link_libraries(perch_visits_test PRIVATE perch_qt_ui)
foreach(scenario frame lifecycle pair destroy bounds drop)
  add_test(NAME visit_desktop_${scenario} COMMAND perch_visits_test ${scenario})
  set_tests_properties(visit_desktop_${scenario} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endforeach()
if(UNIX AND NOT APPLE)
  add_test(NAME visit_desktop_wayland COMMAND perch_visits_test wayland)
  set_tests_properties(visit_desktop_wayland PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=wayland" SKIP_RETURN_CODE 77 TIMEOUT 30 RUN_SERIAL TRUE)
endif()
foreach(pair IN ITEMS "motion;PetMotionTests" "surfaces;WindowPerch" "tools;DesktopToolsTests" "conversation;ConversationTests" "banter;BanterTests")
  list(GET pair 0 feature)
  list(GET pair 1 source)
  add_executable(original_${feature}_test "${PROJECT_SOURCE_DIR}/tests/qt/${source}.cpp")
  target_link_libraries(original_${feature}_test PRIVATE perch_qt_ui)
  add_dependencies(original_${feature}_test perch_qt)
endforeach()
set(idle "$<TARGET_FILE_DIR:perch_qt>/res/idle")
add_test(NAME original_motions COMMAND original_motion_test "${idle}")
add_test(NAME original_perching COMMAND original_surfaces_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
add_test(NAME original_tools COMMAND original_tools_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
add_test(NAME original_conversation COMMAND original_conversation_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "${idle}")
set_tests_properties(original_perching original_tools PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 150)
set_tests_properties(original_conversation PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 90)

install(FILES "${PROJECT_SOURCE_DIR}/licenses/Bullet-LICENSE.txt" DESTINATION licenses)
if(UNIX AND NOT APPLE)
  set_target_properties(perch_qt PROPERTIES INSTALL_RPATH "\$ORIGIN/lib")

endif()

add_executable(original_render_test "${PROJECT_SOURCE_DIR}/tests/qt/OriginalModelTests.cpp")
target_link_libraries(original_render_test PRIVATE perch_qt_ui)
add_dependencies(original_render_test perch_qt)
add_test(NAME original_model_render COMMAND original_render_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx"
  "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
set_tests_properties(original_model_render PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 90)

if(UNIX AND NOT APPLE)
  add_executable(perch_wayland_frame_test "${PROJECT_SOURCE_DIR}/tests/qt/WaylandFrameTests.cpp")
  target_link_libraries(perch_wayland_frame_test PRIVATE perch_qt_ui)
  add_dependencies(perch_wayland_frame_test perch_qt)
  add_test(NAME original_wayland_frames COMMAND perch_wayland_frame_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx"
    "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
  add_test(NAME original_x11_frames COMMAND perch_wayland_frame_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx"
    "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
  set_tests_properties(original_wayland_frames PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=wayland" SKIP_RETURN_CODE 77 TIMEOUT 60 RUN_SERIAL TRUE)
  set_tests_properties(original_x11_frames PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=xcb" SKIP_RETURN_CODE 77 TIMEOUT 60)
  set_tests_properties(original_wayland_frames original_x11_frames PROPERTIES FIXTURES_REQUIRED OriginalModel)
endif()

install(FILES "${PROJECT_SOURCE_DIR}/licenses/Original-Qt-dependencies.md" DESTINATION licenses)

add_test(NAME original_banter COMMAND original_banter_test "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
set_tests_properties(original_banter PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 90)

target_sources(perch_qt_ui PRIVATE services/Updates.cpp)
add_executable(original_updates_test "${PROJECT_SOURCE_DIR}/tests/qt/UpdatesTests.cpp")
target_link_libraries(original_updates_test PRIVATE perch_qt_ui)
add_test(NAME original_updates COMMAND original_updates_test)
set_tests_properties(original_updates PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

add_executable(original_pose_reset_test "${PROJECT_SOURCE_DIR}/tests/qt/PoseResetTests.cpp")
target_link_libraries(original_pose_reset_test PRIVATE perch_qt_ui)
add_dependencies(original_pose_reset_test perch_qt)
add_test(NAME original_pose_reset COMMAND original_pose_reset_test
  "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
set_tests_properties(original_pose_reset PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)

add_executable(original_physics_reset_test "${PROJECT_SOURCE_DIR}/tests/qt/PhysicsResetTests.cpp")
target_link_libraries(original_physics_reset_test PRIVATE perch_qt_ui)
add_dependencies(original_physics_reset_test perch_qt)
add_test(NAME original_physics_fixture COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/tools/make_pmx_fixture.py"
  "${CMAKE_CURRENT_BINARY_DIR}/physics-fixture/mascot.pmx" --physics)
set_tests_properties(original_physics_fixture PROPERTIES FIXTURES_SETUP PhysicsModel)
add_test(NAME original_physics_reset COMMAND original_physics_reset_test
  "${CMAKE_CURRENT_BINARY_DIR}/physics-fixture/mascot.pmx")
set_tests_properties(original_physics_reset PROPERTIES FIXTURES_REQUIRED PhysicsModel
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

if(MSVC)
  target_compile_options(original_updates_test PRIVATE /utf-8 /bigobj)
  target_compile_options(original_pose_reset_test PRIVATE /utf-8 /bigobj)
endif()

add_executable(original_settings_test "${PROJECT_SOURCE_DIR}/tests/qt/OriginalSettingsTests.cpp")
target_link_libraries(original_settings_test PRIVATE perch_qt_ui)
add_dependencies(original_settings_test perch_qt)
add_test(NAME original_settings COMMAND original_settings_test
  "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "${idle}")
set_tests_properties(original_settings PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 90)

add_executable(original_interaction_test "${PROJECT_SOURCE_DIR}/tests/qt/InteractionTests.cpp")
target_link_libraries(original_interaction_test PRIVATE perch_qt_ui)
add_dependencies(original_interaction_test perch_qt)
foreach(scenario IN ITEMS wheel limits click tray backing)
  add_test(NAME original_interaction_${scenario} COMMAND original_interaction_test ${scenario}
    "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
  set_tests_properties(original_interaction_${scenario} PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)
endforeach()

add_executable(original_session_test "${PROJECT_SOURCE_DIR}/tests/qt/DesktopSessionTests.cpp")
target_link_libraries(original_session_test PRIVATE perch_qt_ui)
add_dependencies(original_session_test perch_qt)
foreach(scenario IN ITEMS loaded pending alias replace api modal defaults startup_order pending_cancel pending_failure)
  add_test(NAME original_session_${scenario} COMMAND original_session_test ${scenario}
    "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
  set_tests_properties(original_session_${scenario} PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)
endforeach()

add_executable(original_secretary_test "${PROJECT_SOURCE_DIR}/tests/qt/SecretaryTests.cpp")
target_link_libraries(original_secretary_test PRIVATE perch_qt_ui)
add_dependencies(original_secretary_test perch_qt)
foreach(scenario IN ITEMS todo disabled focus tomorrow future idle busy alarm_snooze alarm_wait todo_failure alarm_failure)
  add_test(NAME original_secretary_${scenario} COMMAND original_secretary_test ${scenario}
    "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
  set_tests_properties(original_secretary_${scenario} PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)
endforeach()

add_executable(original_idle_test "${PROJECT_SOURCE_DIR}/tests/qt/IdleTests.cpp")
target_link_libraries(original_idle_test PRIVATE perch_qt_ui)
add_dependencies(original_idle_test perch_qt)
foreach(scenario IN ITEMS speaking input motion unknown disabled sit wake travel sleep_walk album state gravity clip)
  add_test(NAME original_idle_${scenario} COMMAND original_idle_test ${scenario}
    "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt" "${idle}")
  set_tests_properties(original_idle_${scenario} PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)
endforeach()

add_executable(original_persona_test "${PROJECT_SOURCE_DIR}/tests/qt/PersonaTests.cpp")
target_link_libraries(original_persona_test PRIVATE perch_qt_ui)
add_dependencies(original_persona_test perch_qt)
foreach(scenario IN ITEMS name ja en zh_CN)
  add_test(NAME original_persona_${scenario} COMMAND original_persona_test ${scenario} "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx")
  set_tests_properties(original_persona_${scenario} PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 30)
endforeach()

add_executable(original_material_test "${PROJECT_SOURCE_DIR}/tests/qt/OriginalMaterialTests.cpp")
target_link_libraries(original_material_test PRIVATE perch_qt_ui)
add_dependencies(original_material_test perch_qt)
add_test(NAME original_material_fixture COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/tools/make_pmx_fixture.py"
  "${CMAKE_CURRENT_BINARY_DIR}/material-fixture/material.pmx" --materials)
set_tests_properties(original_material_fixture PROPERTIES FIXTURES_SETUP MaterialModel)
add_test(NAME original_materials COMMAND original_material_test "${CMAKE_CURRENT_BINARY_DIR}/material-fixture/material.pmx"
  "$<TARGET_FILE_DIR:perch_qt>/shaders/qt" "${CMAKE_CURRENT_BINARY_DIR}/material-proof")
set_tests_properties(original_materials PROPERTIES FIXTURES_REQUIRED MaterialModel TIMEOUT 90)

add_executable(original_vmd_foot_test "${PROJECT_SOURCE_DIR}/tests/qt/VmdFootTests.cpp")
target_link_libraries(original_vmd_foot_test PRIVATE perch_qt_ui)
add_dependencies(original_vmd_foot_test perch_qt)
add_test(NAME original_ik_model_fixture COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/tools/make_pmx_fixture.py"
  "${CMAKE_CURRENT_BINARY_DIR}/ik-fixture/mascot.pmx" --leg-ik)
set_tests_properties(original_ik_model_fixture PROPERTIES FIXTURES_SETUP IKModel)
add_test(NAME original_vmd_feet COMMAND original_vmd_foot_test
  "${CMAKE_CURRENT_BINARY_DIR}/ik-fixture/mascot.pmx" "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "${idle}")
set_tests_properties(original_vmd_feet PROPERTIES FIXTURES_REQUIRED "IKModel;OriginalModel" ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(original_vmd_music_test "${PROJECT_SOURCE_DIR}/tests/qt/VmdMusicTests.cpp")
target_link_libraries(original_vmd_music_test PRIVATE perch_qt_ui)
add_test(NAME original_vmd_music COMMAND original_vmd_music_test)
set_tests_properties(original_vmd_music PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)
add_test(NAME original_vmd_music_audio COMMAND original_vmd_music_test audio)
set_tests_properties(original_vmd_music_audio PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" SKIP_RETURN_CODE 77 TIMEOUT 60)
add_test(NAME original_vmd_music_menu COMMAND original_vmd_music_test menu
  "${CMAKE_CURRENT_BINARY_DIR}/mascot.pmx" "$<TARGET_FILE_DIR:perch_qt>/shaders/qt")
set_tests_properties(original_vmd_music_menu PROPERTIES FIXTURES_REQUIRED OriginalModel TIMEOUT 60)
foreach(scenario IN ITEMS audio_loaded audio_cancel audio_stalled)
  add_test(NAME original_vmd_music_${scenario} COMMAND original_vmd_music_test ${scenario})
  set_tests_properties(original_vmd_music_${scenario} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" SKIP_RETURN_CODE 77 TIMEOUT 60)
endforeach()

set(FIXTURE_ID "fixture.good")
set(FIXTURE_PROVIDER "fixture.software")
set(FIXTURE_API 1)
set(FIXTURE_MODE good)
set(FIXTURE_IID "org.mikumiku.perch.Plugin/1.0")
set(raster_package "${CMAKE_CURRENT_BINARY_DIR}/test-plugins/fixture.good")
file(MAKE_DIRECTORY "${raster_package}")
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixturePlugin.hpp.in" "${raster_package}/FixturePlugin.hpp" @ONLY)
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixturePlugin.cpp.in" "${raster_package}/FixturePlugin.cpp" @ONLY)
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixtureMetadata.json.in" "${raster_package}/FixtureMetadata.json" @ONLY)
configure_file("${raster_package}/FixtureMetadata.json" "${raster_package}/plugin.json" COPYONLY)
add_library(mmp_test_raster MODULE "${raster_package}/FixturePlugin.cpp" "${raster_package}/FixturePlugin.hpp")
set_target_properties(mmp_test_raster PROPERTIES AUTOMOC ON LIBRARY_OUTPUT_DIRECTORY "${raster_package}/$<0:>" RUNTIME_OUTPUT_DIRECTORY "${raster_package}/$<0:>")
target_link_libraries(mmp_test_raster PRIVATE MMP::PluginSDK Qt6::Widgets)
set(FIXTURE_ID "fixture.seated")
set(FIXTURE_PROVIDER "fixture.seated")
set(FIXTURE_MODE seated)
set(seated_package "${CMAKE_CURRENT_BINARY_DIR}/test-plugins/fixture.seated")
file(MAKE_DIRECTORY "${seated_package}")
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixturePlugin.hpp.in" "${seated_package}/FixturePlugin.hpp" @ONLY)
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixturePlugin.cpp.in" "${seated_package}/FixturePlugin.cpp" @ONLY)
configure_file("${PROJECT_SOURCE_DIR}/tests/plugins/registry/fixtures/FixtureMetadata.json.in" "${seated_package}/FixtureMetadata.json" @ONLY)
configure_file("${seated_package}/FixtureMetadata.json" "${seated_package}/plugin.json" COPYONLY)
add_library(mmp_test_seated MODULE "${seated_package}/FixturePlugin.cpp" "${seated_package}/FixturePlugin.hpp")
set_target_properties(mmp_test_seated PROPERTIES AUTOMOC ON LIBRARY_OUTPUT_DIRECTORY "${seated_package}/$<0:>" RUNTIME_OUTPUT_DIRECTORY "${seated_package}/$<0:>")
target_link_libraries(mmp_test_seated PRIVATE MMP::PluginSDK Qt6::Widgets)
add_executable(mmp_desktop_avatar_test "${PROJECT_SOURCE_DIR}/tests/plugins/DesktopAvatarTests.cpp")
target_link_libraries(mmp_desktop_avatar_test PRIVATE perch_qt_ui)
add_dependencies(mmp_desktop_avatar_test mmp_test_raster mmp_test_seated perch_qt)
add_test(NAME mmp_2d_desktop COMMAND mmp_desktop_avatar_test "${CMAKE_CURRENT_BINARY_DIR}/test-plugins")
set_tests_properties(mmp_2d_desktop PROPERTIES TIMEOUT 60)

add_executable(mmp_motion_boundary_test "${PROJECT_SOURCE_DIR}/tests/plugins/MotionBoundaryTests.cpp")
target_link_libraries(mmp_motion_boundary_test PRIVATE perch_qt_ui)
add_test(NAME mmp_motion_boundary COMMAND mmp_motion_boundary_test)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_test(NAME mmp_host_release_script COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/plugins/ReleaseScriptTests.py")
endif()

add_executable(mmp_host_integration_test "${PROJECT_SOURCE_DIR}/tests/plugins/HostIntegrationTests.cpp")
target_link_libraries(mmp_host_integration_test PRIVATE perch_qt_ui)
add_dependencies(mmp_host_integration_test perch_qt)
