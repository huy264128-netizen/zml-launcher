cmake_minimum_required(VERSION 3.20)
project(zml_installer_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Test)
find_package(Java 17 REQUIRED COMPONENTS Development)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()
add_compile_definitions(ZML_FIXTURE_TESTS)
add_library(install_test_support STATIC
    ../../src/AppContext/ConfigManager.cpp
    ../../src/AppContext/JvmScanner.cpp
    ../../src/InstallVersion/ManagedInstall.cpp ../../include/InstallVersion/ManagedInstall.hpp
    ../../src/InstallVersion/GameInstaller.cpp
    ../../src/InstallVersion/ForgeInstaller.cpp
    ../../src/InstallVersion/LegacyLoaders.cpp
    ../../src/InstallVersion/GameInstallation.cpp
    ../../include/InstallVersion/GameInstaller.hpp
    ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/Download/DownloadTask.cpp
    ../../include/Download/DownloadManager.hpp)
target_include_directories(install_test_support PUBLIC ../../include)
target_link_libraries(install_test_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Gui Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
add_executable(manifest_test ManifestTest.cpp)
target_link_libraries(manifest_test PRIVATE install_test_support Qt6::Test)
add_test(NAME manifest_test COMMAND manifest_test)
set_tests_properties(manifest_test PROPERTIES TIMEOUT 30)

add_executable(install_test InstallTest.cpp
    ../../src/GameRunner/AbstractGameRunner.cpp ../../src/GameRunner/JvmGameRunner.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp ../../include/GameRunner/JvmGameRunner.hpp
    ../../src/Download/AriaManager.cpp ../../src/Download/AriaInstaller.cpp
    ../../include/Download/AriaManager.hpp ../../include/Download/AriaInstaller.hpp)
if(WIN32)
    target_sources(install_test PRIVATE ../../src/Download/win/AriaInstaller.cpp)
else()
    target_sources(install_test PRIVATE ../../src/Download/linux/AriaInstaller.cpp)
endif()
target_link_libraries(install_test PRIVATE install_test_support Qt6::Test Qt6::Network)
get_filename_component(java_real "${Java_JAVA_EXECUTABLE}" REALPATH)
get_filename_component(java_bin "${java_real}" DIRECTORY)
get_filename_component(java_home "${java_bin}" DIRECTORY)
target_compile_definitions(install_test PRIVATE ZML_INSTALL_JAVA="${java_home}"
    ZML_PATCHER_CLASS="${CMAKE_CURRENT_BINARY_DIR}/classes/optifine/Patcher.class"
    ZML_INSTALL_JAR="${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
    ZML_PROCESSOR_JAR="${CMAKE_CURRENT_BINARY_DIR}/processor.jar")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar" "${CMAKE_CURRENT_BINARY_DIR}/processor.jar"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/classes"
    COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8
        -d "${CMAKE_CURRENT_BINARY_DIR}/classes" "${CMAKE_CURRENT_SOURCE_DIR}/InstallFixture.java" "${CMAKE_CURRENT_SOURCE_DIR}/LoaderProcessorFixture.java"
        "${CMAKE_CURRENT_SOURCE_DIR}/Patcher.java"
    COMMAND "${Java_JAR_EXECUTABLE}" cf "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
        -C "${CMAKE_CURRENT_BINARY_DIR}/classes" .
    COMMAND "${Java_JAR_EXECUTABLE}" cfe "${CMAKE_CURRENT_BINARY_DIR}/processor.jar" LoaderProcessorFixture
        -C "${CMAKE_CURRENT_BINARY_DIR}/classes" .
    DEPENDS InstallFixture.java LoaderProcessorFixture.java Patcher.java VERBATIM)
add_custom_target(install_fixture DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar" "${CMAKE_CURRENT_BINARY_DIR}/processor.jar")
add_dependencies(install_test install_fixture)
add_test(NAME install_test COMMAND install_test)
set_tests_properties(install_test PROPERTIES TIMEOUT 30)
