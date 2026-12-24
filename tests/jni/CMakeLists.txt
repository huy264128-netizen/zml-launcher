cmake_minimum_required(VERSION 3.20)
project(zml_jni_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Gui Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
find_package(LibArchive REQUIRED)
include(../../cmake/ZmlJni.cmake)
enable_testing()
add_compile_definitions(ZML_FIXTURE_TESTS)

add_executable(jni_runner_test JniGameRunnerTest.cpp
    ../../src/GameRunner/AbstractGameRunner.cpp
    ../../include/GameRunner/JniProcessGameRunner.hpp
    ../../src/GameRunner/JniProcessGameRunner.cpp
    ../../src/IO/PacketStream.cpp
    ../../src/GameRunner/JniGameRunner.cpp
    ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp
    ../../include/GameRunner/JniGameRunner.hpp)
zml_enable_jni(jni_runner_test)
target_include_directories(jni_runner_test PRIVATE ../../include)
target_link_libraries(jni_runner_test PRIVATE Qt6::Core Qt6::Gui Qt6::Test Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
get_filename_component(java_real "${Java_JAVA_EXECUTABLE}" REALPATH)
get_filename_component(java_bin "${java_real}" DIRECTORY)
get_filename_component(java_home "${java_bin}" DIRECTORY)
target_compile_definitions(jni_runner_test PRIVATE
    ZML_TEST_JAVA_HOME="${java_home}"
    ZML_TEST_CLASSES="${CMAKE_CURRENT_BINARY_DIR}/fixture"
    ZML_TEST_JAR="${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixture/RunnerFixture.class"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/fixture"
    COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8
        -d "${CMAKE_CURRENT_BINARY_DIR}/fixture" "${CMAKE_CURRENT_SOURCE_DIR}/RunnerFixture.java"
    DEPENDS RunnerFixture.java VERBATIM)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
    COMMAND "${Java_JAR_EXECUTABLE}" cf "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
        -C "${CMAKE_CURRENT_BINARY_DIR}/fixture" .
    DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/fixture/RunnerFixture.class" VERBATIM)
add_custom_target(jni_fixture DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_dependencies(jni_runner_test jni_fixture)

# 每项独立进程，因为嵌入式 JVM 只能初始化一次。
foreach(case monitoring host hostPackets hostControl hostInvalid hostTimeout normal exception missingClass cooperativeStop backgroundThreads stopAfterMainReturns invalidOptions validation
             destruction systemExit guardedExit)
    add_test(NAME jni_${case} COMMAND jni_runner_test ${case})
    set_tests_properties(jni_${case} PROPERTIES TIMEOUT 20)
endforeach()
