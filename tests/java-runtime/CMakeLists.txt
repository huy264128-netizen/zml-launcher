cmake_minimum_required(VERSION 3.20)
project(zml_java_runtime_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()
add_executable(java_runtime_test JavaRuntimeTest.cpp
    ../../src/Account/Profile.cpp
    ../../src/AppContext/JvmScanner.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/JavaRuntime/JavaRuntimeInstaller.cpp ../../include/JavaRuntime/JavaRuntimeInstaller.hpp
    ../../src/JavaRuntime/JavaPackage.cpp ../../src/JavaRuntime/JavaArchive.cpp)
target_include_directories(java_runtime_test PRIVATE ../../include ../../src/JavaRuntime)
target_link_libraries(java_runtime_test PRIVATE Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Test
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
add_test(NAME java_runtime_test COMMAND java_runtime_test)
set_tests_properties(java_runtime_test PROPERTIES TIMEOUT 45)
