cmake_minimum_required(VERSION 3.22)
project(NetTeamSessionMgrFrontend VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VISIO_BUILD_TESTS "Build the QtTest unit tests" ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets WebSockets)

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
)
target_include_directories(visio_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
visio_set_warnings(visio_core)

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
# visio_app: everything except main(), so GUI-level tests can link it.
add_library(visio_app STATIC
  src/model/GraphTypes.h
  src/model/LibraryHistory.h
  src/model/LibraryHistory.cpp
  src/model/ObjectSearch.h
  src/model/ObjectSearch.cpp
  src/model/StencilLibrary.h
  src/model/StencilLibrary.cpp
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
  src/undo/UndoCoordinator.h
  src/undo/UndoCoordinator.cpp
  src/ui/FindPane.h
  src/ui/FindPane.cpp
  src/ui/FormatDialogs.h
  src/ui/FormatDialogs.cpp
  src/ui/Icons.h
  src/ui/Icons.cpp
  src/ui/PropertyTable.h
  src/ui/PropertyTable.cpp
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
target_link_libraries(visio_app PUBLIC visio_core Qt6::Widgets Qt6::WebSockets)
visio_set_warnings(visio_app)

add_executable(visio_designer WIN32 src/main.cpp)
target_link_libraries(visio_designer PRIVATE visio_app)
visio_set_warnings(visio_designer)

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
  set(tst_paintbounds_LIBS visio_app)
  set(tst_remotedrag_LIBS visio_app Qt6::GuiPrivate)
  set(tst_undo_e2e_LIBS visio_app)
  foreach(test_name tst_orthorouter tst_guidesnap tst_arrange tst_lifecycle tst_search tst_paintbounds tst_remotedrag tst_undo_e2e)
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
endif()
