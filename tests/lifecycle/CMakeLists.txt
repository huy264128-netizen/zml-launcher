cmake_minimum_required(VERSION 3.20)
project(zml_lifecycle_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Test Widgets Network)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()
add_executable(lifecycle_test LifecycleTest.cpp
  ../../src/Gui/InstanceLifecycleDialog.cpp ../../include/Gui/InstanceLifecycleDialog.hpp
  ../../src/Gui/InstanceSnapshotDiff.cpp
  ../../src/Gui/PackExportDialog.cpp ../../include/Gui/PackExportDialog.hpp
  ../../src/InstallVersion/PackExport.cpp ../../src/InstallVersion/PackExportFiles.cpp
  ../../src/InstallVersion/PackExportModrinth.cpp ../../src/File/ResourceZip.cpp
  ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
  ../../src/GameInstance/instance.cpp ../../src/AppContext/ConfigManager.cpp
  ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/GameInstance/VersionLaunch.cpp
  ../../src/JvmArgManager/JvmArgs.cpp ../../src/JvmArgManager/JvmArgParser.cpp
  ../../src/GameInstance/InstanceLifecycle.cpp
  ../../src/GameInstance/InstanceLifecycleFiles.cpp
  ../../src/GameInstance/InstanceLifecyclePrism.cpp ../../src/GameInstance/version.cpp
  ../../src/GameInstance/InstanceLifecycleArchive.cpp
  ../../src/GameInstance/InstanceSnapshots.cpp
  ../../src/GameInstance/InstanceSnapshotSettings.cpp
  ../../src/ModLibrary/InstanceMods.cpp
  ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
  target_sources(lifecycle_test PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(lifecycle_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
  target_sources(lifecycle_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(lifecycle_test PRIVATE ../../include)
target_compile_definitions(lifecycle_test PRIVATE ZML_FIXTURE_TESTS)
target_link_libraries(lifecycle_test PRIVATE Qt6Keychain::Qt6Keychain Qt6::Core Qt6::Concurrent Qt6::Test
  Qt6::Widgets Qt6::Network LibArchive::LibArchive)
add_test(NAME lifecycle_test COMMAND lifecycle_test)
set_tests_properties(lifecycle_test PROPERTIES TIMEOUT 90
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;HOME=${CMAKE_CURRENT_BINARY_DIR}/profile;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/profile/config")
