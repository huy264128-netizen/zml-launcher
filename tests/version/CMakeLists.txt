cmake_minimum_required(VERSION 3.20)
project(zml_version_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Gui Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
enable_testing()
add_compile_definitions(ZML_FIXTURE_TESTS)
add_executable(version_test VersionTest.cpp
    ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/GameRunner/AbstractGameRunner.cpp
    ../../src/GameRunner/JvmGameRunner.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp
    ../../include/GameRunner/JvmGameRunner.hpp)
target_include_directories(version_test PRIVATE ../../include)
target_link_libraries(version_test PRIVATE Qt6::Core Qt6::Gui Qt6::Test
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
get_filename_component(java_real "${Java_JAVA_EXECUTABLE}" REALPATH)
get_filename_component(java_bin "${java_real}" DIRECTORY)
get_filename_component(java_home "${java_bin}" DIRECTORY)
target_compile_definitions(version_test PRIVATE ZML_REAL_JAVA_HOME="${java_home}"
    ZML_FIXTURE_JAR="${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/classes"
    COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8
        -d "${CMAKE_CURRENT_BINARY_DIR}/classes" "${CMAKE_CURRENT_SOURCE_DIR}/../jni/RunnerFixture.java"
    COMMAND "${Java_JAR_EXECUTABLE}" cf "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
        -C "${CMAKE_CURRENT_BINARY_DIR}/classes" .
    DEPENDS ../jni/RunnerFixture.java VERBATIM)
add_custom_target(version_fixture DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_dependencies(version_test version_fixture)
add_test(NAME version_test COMMAND version_test)
set_tests_properties(version_test PROPERTIES TIMEOUT 30)
