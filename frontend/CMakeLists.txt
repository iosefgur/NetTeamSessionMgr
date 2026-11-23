cmake_minimum_required(VERSION 3.22)
project(NetTeamSessionMgrFrontend VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VISIO_BUILD_TESTS "Build the QtTest unit tests" ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Network WebSockets)

function(visio_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

# ---------------------------------------------------------------------------
# visio_core: pure algorithms (A* orthogonal router, path simplification,
# smart-guide snapping math). Plain C++17, no GUI dependency, unit-testable.
# ---------------------------------------------------------------------------
add_library(visio_core STATIC
  src/core/Geometry.h
  src/core/OrthoRouter.h
  src/core/OrthoRouter.cpp
  src/core/GuideSnap.h
  src/core/GuideSnap.cpp
  src/core/Arrange.h
  src/core/Arrange.cpp
  src/core/Layout.h
  src/core/Layout.cpp
  src/core/LineJumps.h
  src/core/LineJumps.cpp
)
target_include_directories(visio_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
visio_set_warnings(visio_core)

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
# visio_app: everything except main(), so GUI-level tests can link it.
add_library(visio_app STATIC
  src/io/ZipArchive.h
  src/io/ZipArchive.cpp
  src/io/VectorModel.h
  src/io/VectorModel.cpp
  src/io/SceneCapture.h
  src/io/SceneCapture.cpp
  src/io/SvgFormat.h
  src/io/SvgFormat.cpp
  src/io/EmfFormat.h
  src/io/EmfFormat.cpp
  src/io/DxfFormat.h
  src/io/DxfFormat.cpp
  src/io/ImportCommon.h
  src/io/ImportCommon.cpp
  src/io/CsvFormat.h
  src/io/CsvFormat.cpp
  src/io/VisioFormat.h
  src/io/VisioFormat.cpp
  src/model/GraphTypes.h
  src/model/LibraryHistory.h
  src/model/LibraryHistory.cpp
  src/model/NodeDefaults.h
  src/model/ObjectSearch.h
  src/model/ValidationRules.h
  src/model/ValidationRules.cpp
  src/model/Clipboard.h
  src/model/Clipboard.cpp
  src/model/Pages.h
  src/model/Pages.cpp
  src/model/DataGraphics.h
  src/model/DataGraphics.cpp
  src/model/Report.h
  src/model/Report.cpp
  src/model/Validator.h
  src/model/Validator.cpp
  src/model/ObjectSearch.cpp
  src/model/StencilLibrary.h
  src/model/StencilLibrary.cpp
  src/net/AuthClient.h
  src/net/AuthClient.cpp
  src/net/SyncClient.h
  src/net/SyncClient.cpp
  src/canvas/CoreAdapters.h
  src/canvas/TextStyle.h
  src/canvas/VisioScene.h
  src/canvas/VisioScene.cpp
  src/canvas/VisioNodeItem.h
  src/canvas/VisioNodeItem.cpp
  src/canvas/VisioEdgeItem.h
  src/canvas/VisioEdgeItem.cpp
  src/undo/GraphCommands.h
  src/undo/GraphCommands.cpp
  src/undo/PageCommands.h
  src/undo/PageCommands.cpp
  src/undo/EditLock.h
  src/undo/EditLock.cpp
  src/undo/UndoCoordinator.h
  src/undo/UndoCoordinator.cpp
  src/ui/BulkEditDialog.h
  src/ui/BulkEditDialog.cpp
  src/ui/ConnectDialog.h
  src/ui/ConnectDialog.cpp
  src/ui/FindPane.h
  src/ui/ProblemsPane.h
  src/ui/ProblemsPane.cpp
  src/ui/RulesDialog.h
  src/ui/RulesDialog.cpp
  src/ui/FindPane.cpp
  src/ui/FormatDialogs.h
  src/ui/FormatDialogs.cpp
  src/ui/LoginDialog.h
  src/ui/LoginDialog.cpp
  src/ui/Icons.h
  src/ui/Icons.cpp
  src/ui/PropertyTable.h
  src/ui/PropertyTable.cpp
  src/ui/ShapeDataDialog.h
  src/ui/ShapeDataDialog.cpp
  src/ui/LayersDialog.h
  src/ui/LayersDialog.cpp
  src/ui/DataGraphicsDialog.h
  src/ui/DataGraphicsDialog.cpp
  src/ui/ReportDialog.h
  src/ui/ReportDialog.cpp
  src/ui/HelpWindow.h
  src/ui/HelpWindow.cpp
  src/ui/InlineTextEditor.h
  src/ui/InlineTextEditor.cpp
  src/ui/StencilItemDialog.h
  src/ui/StencilItemDialog.cpp
  src/ui/Ribbon.h
  src/ui/Ribbon.cpp
  src/ui/StencilPalette.h
  src/ui/StencilPalette.cpp
  src/ui/CanvasView.h
  src/ui/CanvasView.cpp
  src/ui/MainWindow.h
  src/ui/MainWindow.cpp
)
target_include_directories(visio_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(visio_app PUBLIC visio_core Qt6::Widgets Qt6::Network Qt6::WebSockets)
# Qt6::CorePrivate: QZipReader/QZipWriter for the Visio (.vsdx) packages (io/ZipArchive only).
target_link_libraries(visio_app PRIVATE Qt6::CorePrivate)
visio_set_warnings(visio_app)

# Help > User Manual: docs/USER_MANUAL.md and its screenshots, compiled in as :/manual/...
set(VISIO_DOCS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../docs)
file(GLOB VISIO_MANUAL_IMAGES CONFIGURE_DEPENDS ${VISIO_DOCS_DIR}/images/*.png)
qt_add_resources(visio_app "user_manual"
  PREFIX "/manual"
  BASE ${VISIO_DOCS_DIR}
  FILES ${VISIO_DOCS_DIR}/USER_MANUAL.md ${VISIO_MANUAL_IMAGES})

add_executable(visio_designer WIN32 src/main.cpp)
target_link_libraries(visio_designer PRIVATE visio_app)
visio_set_warnings(visio_designer)
# Application icon (resources/icons, rendered from app.svg by make_icons.py): window /
# taskbar icon as Qt resources; on Windows also embedded in the exe with its file details.
qt_add_resources(visio_designer "app_icons"
  PREFIX "/icons"
  BASE resources/icons
  FILES resources/icons/app_16.png resources/icons/app_24.png resources/icons/app_32.png
        resources/icons/app_48.png resources/icons/app_64.png resources/icons/app_128.png
        resources/icons/app_256.png)
if(WIN32)
  target_sources(visio_designer PRIVATE resources/visio_designer.rc)
endif()
# The app lives in its own folder (build/app) together with its deployed Qt
# runtime, so the test executables in build/ keep using Qt from its install
# directory (a platforms/ folder next to them breaks the offscreen tests).
set_target_properties(visio_designer PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/app")

# Windows: copy the Qt DLLs and plugins (platforms/qwindows.dll, styles, ...)
# next to the exe after every build, so it starts without Qt on PATH.
# windeployqt picks debug or release Qt libraries to match the build.
if(WIN32)
  get_target_property(_qmake_location Qt6::qmake IMPORTED_LOCATION)
  get_filename_component(_qt_bin_dir "${_qmake_location}" DIRECTORY)
  find_program(WINDEPLOYQT_EXECUTABLE NAMES windeployqt6 windeployqt HINTS "${_qt_bin_dir}" REQUIRED)
  add_custom_command(TARGET visio_designer POST_BUILD
    COMMAND "${WINDEPLOYQT_EXECUTABLE}" --no-translations --no-system-d3d-compiler --no-opengl-sw
            --no-compiler-runtime --verbose 0 "$<TARGET_FILE:visio_designer>"
    COMMENT "windeployqt: copying Qt runtime next to visio_designer.exe"
    VERBATIM)
endif()

# ---------------------------------------------------------------------------
# Tests (ctest --test-dir frontend/build --output-on-failure)
# ---------------------------------------------------------------------------
if(VISIO_BUILD_TESTS)
  enable_testing()
  find_package(Qt6 REQUIRED COMPONENTS Test)

  set(tst_orthorouter_LIBS visio_core)
  set(tst_guidesnap_LIBS visio_core)
  set(tst_arrange_LIBS visio_core)
  set(tst_lifecycle_LIBS visio_app)
  set(tst_search_LIBS visio_app)
  set(tst_nodedefaults_LIBS visio_app)
  set(tst_paintbounds_LIBS visio_app)
  set(tst_remotedrag_LIBS visio_app Qt6::GuiPrivate)
  set(tst_undo_e2e_LIBS visio_app)
  set(tst_perf_LIBS visio_app)
  set(tst_canvaspan_LIBS visio_app)
  set(tst_fileformats_LIBS visio_app)
  set(tst_findperf_LIBS visio_app)
  set(tst_connect_LIBS visio_app)
  set(tst_validation_LIBS visio_app)
  set(tst_clipboard_LIBS visio_app)
  set(tst_pages_LIBS visio_app)
  set(tst_layout_LIBS visio_app)
  set(tst_datagraphics_LIBS visio_app)
  set(tst_editing_LIBS visio_app)
  set(tst_help_LIBS visio_app)
  set(tst_links_LIBS visio_app)
  foreach(test_name tst_orthorouter tst_guidesnap tst_arrange tst_lifecycle tst_search tst_nodedefaults tst_paintbounds tst_remotedrag tst_undo_e2e tst_perf tst_canvaspan tst_fileformats tst_findperf tst_connect tst_validation tst_clipboard tst_pages tst_layout tst_datagraphics tst_editing tst_help tst_links)
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE ${${test_name}_LIBS} Qt6::Test)
    visio_set_warnings(${test_name})
    add_test(NAME ${test_name} COMMAND ${test_name})
    if(WIN32)
      # Let ctest find the Qt DLLs without a windeployqt step.
      set_tests_properties(${test_name} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>;QT_QPA_PLATFORM=set:offscreen")
    endif()
  endforeach()

  # Screenshots of docs/USER_MANUAL.md (not a test): manual_shots <ws://server> <out dir>
  add_executable(manual_shots tools/manual_shots.cpp)
  target_link_libraries(manual_shots PRIVATE visio_app Qt6::Test)
  visio_set_warnings(manual_shots)
endif()
