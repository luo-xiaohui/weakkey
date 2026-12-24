cmake_minimum_required(VERSION 3.21)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" WEAKKEY_RELEASE_VERSION)
string(STRIP "${WEAKKEY_RELEASE_VERSION}" WEAKKEY_RELEASE_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
project(WeakKeyNative VERSION ${WEAKKEY_RELEASE_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(WEAKKEY_BUILD_UI "Build Qt 6 native desktop application" ON)
option(WEAKKEY_BUILD_TESTS "Build CTest unit and regression test suite" ON)

# Helper compiler flags
function(weakkey_apply_warnings target_name)
  if(MSVC)
    target_compile_options(${target_name} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/utf-8;/permissive-;/Zc:__cplusplus>")
    target_compile_definitions(${target_name} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(${target_name} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-Wconversion;-Wsign-conversion>")
  endif()
endfunction()

# ==============================================================================
# Layer 1: weakkey_core (100% Pure ISO C++20, ZERO Qt dependencies)
# ==============================================================================
add_library(weakkey_core STATIC
  src/storage/mini_json.cpp
  src/core/keyboard_layout.cpp
  src/core/key_domain.cpp
  src/core/deterministic_math.cpp
  src/core/word_bank.cpp
  src/core/pinyin_tables.cpp
  src/core/zh_word_bank.cpp
  src/core/zh_fmm_annotator.cpp
  src/core/zh_error_classifier.cpp
  src/core/metrics_engine.cpp
  src/core/adaptive_engine.cpp
  src/core/session_generator.cpp
  src/core/custom_text_generator.cpp
  src/core/typing_controller.cpp
)
target_include_directories(weakkey_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
weakkey_apply_warnings(weakkey_core)

# ==============================================================================
# Layer 2: weakkey_storage (Pure C++20 + SQLite3 RAII + JSON/CSV codec)
# ==============================================================================
include(cmake/WeakKeySQLite.cmake)

add_library(weakkey_storage STATIC
  src/storage/sqlite_repository.cpp
  src/storage/backup_codec.cpp
  src/storage/import_service.cpp
  src/core/wordlist_codec.cpp
)
target_include_directories(weakkey_storage PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(weakkey_storage PUBLIC weakkey_core ${WEAKKEY_SQLITE_TARGET})
target_compile_definitions(weakkey_storage PRIVATE WEAKKEY_VERSION="${PROJECT_VERSION}")
weakkey_apply_warnings(weakkey_storage)

# ==============================================================================
# Layer 3: weakkey_ui (Qt 6 Widgets + QPainter custom visualization engine)
# ==============================================================================
if(WEAKKEY_BUILD_UI)
  if(APPLE AND NOT "$ENV{QT_ROOT_DIR}" STREQUAL "")
    list(PREPEND CMAKE_PREFIX_PATH "$ENV{QT_ROOT_DIR}")
  elseif(APPLE AND NOT Qt6_DIR)
    foreach(_qt_prefix "/opt/homebrew/opt/qtbase" "/opt/homebrew/opt/qt" "/usr/local/opt/qtbase" "/usr/local/opt/qt")
      if(EXISTS "${_qt_prefix}")
        list(PREPEND CMAKE_PREFIX_PATH "${_qt_prefix}")
      endif()
    endforeach()
  endif()
  find_package(Qt6 REQUIRED COMPONENTS Widgets)

  add_library(weakkey_widgets STATIC
    src/ui/theme_manager.cpp
    src/ui/i18n.cpp
    src/ui/display_formatter.cpp
    src/ui/records_table_model.cpp
    src/ui/widgets/typing_canvas.cpp
    src/ui/widgets/keyboard_heatmap.cpp
    src/ui/widgets/deck_picker_popover.cpp
    src/ui/widgets/scatter_plot.cpp
    src/ui/widgets/trend_chart.cpp
    src/ui/widgets/mini_sparkline.cpp
    src/ui/main_window.cpp
    src/ui/demo_data.cpp
    src/ui/views/practice_view.cpp
    src/ui/views/stats_view.cpp
    src/ui/views/stats_view_errors.cpp
    src/ui/views/stats_view_overview.cpp
    src/ui/views/stats_view_records.cpp
    src/ui/views/stats_view_weakness.cpp
    src/ui/views/stats_view_weakness_v3.cpp
    src/ui/dialogs/detail_dialog.cpp
    src/ui/dialogs/data_dialog.cpp
    src/ui/dialogs/about_dialog.cpp
    src/ui/dialogs/custom_text_dialog.cpp
    src/ui/dialogs/lexicon_manager_dialog.cpp
    src/ui/dialogs/lexicon_import_dialog.cpp
    src/ui/text_decoding.cpp
  )
  target_include_directories(weakkey_widgets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(weakkey_widgets PUBLIC weakkey_storage Qt6::Widgets)
  if(APPLE)
    target_link_libraries(weakkey_widgets PRIVATE "-framework CoreFoundation")
  endif()
  weakkey_apply_warnings(weakkey_widgets)

  set(WEAKKEY_APP_SOURCES src/main.cpp src/ui/automation.cpp)
  if(APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.icns")
    set(WEAKKEY_MAC_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.icns")
    set_source_files_properties("${WEAKKEY_MAC_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    list(APPEND WEAKKEY_APP_SOURCES "${WEAKKEY_MAC_ICON}")
  endif()
  if(APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.png")
    set(WEAKKEY_ABOUT_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.png")
    set_source_files_properties("${WEAKKEY_ABOUT_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    list(APPEND WEAKKEY_APP_SOURCES "${WEAKKEY_ABOUT_ICON}")
  endif()

  add_executable(WeakKey WIN32 MACOSX_BUNDLE ${WEAKKEY_APP_SOURCES})
  function(weakkey_embed_demo target)
    qt_add_resources(${target} "demo_sessions_${target}"
      PREFIX "/demo"
      BASE "tests/fixtures"
      FILES tests/fixtures/ui_demo.json
    )
  endfunction()
  weakkey_embed_demo(WeakKey)
  target_compile_definitions(WeakKey PRIVATE WEAKKEY_VERSION="${PROJECT_VERSION}")
  if(WIN32)
    enable_language(RC)
    configure_file(resources/windows/WeakKey.manifest.in WeakKey.manifest @ONLY)
    configure_file(resources/windows/WeakKey.rc.in WeakKey.rc @ONLY)
    target_sources(WeakKey PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/WeakKey.rc")
    if(MSVC)
      target_link_options(WeakKey PRIVATE /MANIFEST:NO)
      set_property(TARGET WeakKey PROPERTY VS_GLOBAL_GenerateManifest false)
    endif()
    install(TARGETS WeakKey RUNTIME DESTINATION .)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.png")
      add_custom_command(TARGET WeakKey POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/resources/AppIcon.png" "$<TARGET_FILE_DIR:WeakKey>/AppIcon.png")
      install(FILES resources/AppIcon.png DESTINATION .)
    endif()
  endif()
  if(APPLE)
    install(TARGETS WeakKey BUNDLE DESTINATION .)
  endif()
  target_include_directories(WeakKey PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_link_libraries(WeakKey PRIVATE weakkey_widgets)
  weakkey_apply_warnings(WeakKey)

  set_target_properties(weakkey_widgets PROPERTIES AUTOMOC ON)
  set_target_properties(WeakKey PROPERTIES
    AUTOMOC ON
    MACOSX_BUNDLE_BUNDLE_NAME "WeakKey"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.luo-xiaohui.weakkey"
    MACOSX_BUNDLE_ICON_FILE "AppIcon.icns"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
  )
endif()

# ==============================================================================
# Automated Tests (CTest)
# ==============================================================================
if(WEAKKEY_BUILD_TESTS)
  enable_testing()
  if(WEAKKEY_BUILD_UI)
    add_executable(test_desktop_ui tests/test_desktop_ui.cpp)
    target_link_libraries(test_desktop_ui PRIVATE weakkey_widgets)
    target_compile_definitions(test_desktop_ui PRIVATE WEAKKEY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    weakkey_embed_demo(test_desktop_ui)
    weakkey_apply_warnings(test_desktop_ui)
    add_test(NAME desktop_ui COMMAND test_desktop_ui)
    add_test(NAME desktop_backup_volumes COMMAND test_desktop_ui --volumes)
    add_test(NAME desktop_replay COMMAND test_desktop_ui --replay)
    add_test(NAME desktop_scopes_and_keys COMMAND test_desktop_ui --keys)
    set(WEAKKEY_DESKTOP_TESTS desktop_ui desktop_backup_volumes desktop_replay desktop_scopes_and_keys)
    if(WIN32)
      file(TO_CMAKE_PATH "$ENV{SystemRoot}/Fonts" WEAKKEY_WIN_FONTS_DIR)
      set_tests_properties(${WEAKKEY_DESKTOP_TESTS} PROPERTIES
        TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_FONTDIR=${WEAKKEY_WIN_FONTS_DIR}"
      )
    else()
      set_tests_properties(${WEAKKEY_DESKTOP_TESTS} PROPERTIES TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
  endif()

  add_executable(test_core_algorithms tests/test_core_algorithms.cpp)
  target_link_libraries(test_core_algorithms PRIVATE weakkey_core)
  weakkey_apply_warnings(test_core_algorithms)
  add_test(NAME core_algorithms COMMAND test_core_algorithms)
  set_tests_properties(core_algorithms PROPERTIES TIMEOUT 10)

  add_executable(test_storage_and_regression tests/test_storage_and_regression.cpp)
  target_link_libraries(test_storage_and_regression PRIVATE weakkey_storage)
  target_compile_definitions(test_storage_and_regression PRIVATE
    WEAKKEY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  )
  weakkey_apply_warnings(test_storage_and_regression)
  add_test(NAME storage_and_regression COMMAND test_storage_and_regression)
  set_tests_properties(storage_and_regression PROPERTIES TIMEOUT 30)

  foreach(name IN ITEMS training_isolation backup_compatibility math_and_domain zh_error_classifier wordlist_codec)
    add_executable(test_${name} tests/test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE weakkey_storage)
    target_compile_definitions(test_${name} PRIVATE WEAKKEY_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    weakkey_apply_warnings(test_${name})
    add_test(NAME ${name} COMMAND test_${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 30)
  endforeach()
endif()
