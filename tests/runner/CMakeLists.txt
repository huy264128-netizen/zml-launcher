cmake_minimum_required(VERSION 3.20)
project(zml_runner_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Gui Test)
find_package(Qt6Keychain CONFIG REQUIRED)
enable_testing()
add_executable(game_runner_test GameRunnerTest.cpp
    ../../src/GameRunner/AbstractGameRunner.cpp
    ../../src/GameRunner/JvmGameRunner.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp
    ../../include/GameRunner/JvmGameRunner.hpp)
target_include_directories(game_runner_test PRIVATE ../../include)
target_link_libraries(game_runner_test PRIVATE Qt6::Core Qt6::Gui Qt6::Test Qt6Keychain::Qt6Keychain)
add_test(NAME game_runner_test COMMAND game_runner_test)
set_tests_properties(game_runner_test PROPERTIES TIMEOUT 30)
