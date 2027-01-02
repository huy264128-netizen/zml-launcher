cmake_minimum_required(VERSION 3.20)
project(zml_jvm_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()
add_executable(jvm_args_test JvmArgsTest.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmProbe.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp
    ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/GameInstance/instance.cpp
    ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp)
target_include_directories(jvm_args_test PRIVATE ../../include)
target_link_libraries(jvm_args_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Test Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
add_test(NAME jvm_args_test COMMAND jvm_args_test)
if(WIN32)
    target_sources(jvm_args_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(jvm_args_test PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(jvm_args_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
