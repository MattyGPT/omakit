cmake_minimum_required(VERSION 3.21)
project(omakit VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omakit_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omakit_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omakit_core STATIC ${omakit_sources})
target_include_directories(omakit_core PUBLIC src)
target_link_libraries(omakit_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_definitions(omakit_core PUBLIC OMAKIT_VERSION="${PROJECT_VERSION}")
target_compile_options(omakit_core PUBLIC -Wall -Wextra)

add_executable(omakit src/main.cpp src/resources.qrc)
target_link_libraries(omakit PRIVATE omakit_core)

# The tests load the real Main.qml, so omakit_tests carries the resources too.
enable_testing()

add_executable(omakit_tests tests/omakit_tests.cpp src/resources.qrc)
target_link_libraries(omakit_tests PRIVATE omakit_core Qt6::Test)
add_test(NAME omakit_tests COMMAND omakit_tests)
set_tests_properties(omakit_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_executable(reconciler_tests tests/reconciler_tests.cpp)
target_link_libraries(reconciler_tests PRIVATE omakit_core Qt6::Test)
add_test(NAME reconciler_tests COMMAND reconciler_tests)
set_tests_properties(reconciler_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_executable(planner_tests tests/planner_tests.cpp)
target_link_libraries(planner_tests PRIVATE omakit_core Qt6::Test)
add_test(NAME planner_tests COMMAND planner_tests)
set_tests_properties(planner_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_executable(queue_tests tests/queue_tests.cpp)
target_link_libraries(queue_tests PRIVATE omakit_core Qt6::Test)
add_test(NAME queue_tests COMMAND queue_tests)
set_tests_properties(queue_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

add_test(NAME cli_tests COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_cli.py $<TARGET_FILE:omakit>)
set_tests_properties(cli_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omakit RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omakit.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omakit.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omakit)
