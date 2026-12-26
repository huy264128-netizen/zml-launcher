cmake_minimum_required(VERSION 3.20)
project(zml_automation_launcher_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 2)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
enable_testing()

# Reuse the actual HomePage, controller and isolated Java fixture from the run session tests.
# Keep every build product under this test's own build root.
add_subdirectory(../../run-sessions sessions)
get_filename_component(javac "${Java_JAVAC_EXECUTABLE}" REALPATH)
get_filename_component(bin "${javac}" DIRECTORY)
get_filename_component(jdk "${bin}" DIRECTORY)
add_executable(automation_launcher_test LauncherAutomationTest.cpp)
target_link_libraries(automation_launcher_test PRIVATE session_core Qt6::Test)
add_dependencies(automation_launcher_test run_sessions_test_jar)
target_compile_definitions(automation_launcher_test PRIVATE
  AUTOMATION_JAVA="${jdk}" AUTOMATION_JAR="${CMAKE_CURRENT_BINARY_DIR}/sessions/run_sessions_test.jar")
add_test(NAME automation_launcher COMMAND automation_launcher_test)
set_tests_properties(automation_launcher PROPERTIES TIMEOUT 90
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")
