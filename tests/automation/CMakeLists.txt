cmake_minimum_required(VERSION 3.20)
project(zml_automation_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Test Widgets)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

file(GLOB cloud_sources CONFIGURE_DEPENDS ../../src/CloudStorage/*.cpp ../../include/CloudStorage/*.hpp)
add_library(automation_support STATIC ${cloud_sources}
  ../../src/AppContext/ConfigManager.cpp
  ../../src/GameInstance/version.cpp
  ../../src/GameInstance/InstanceLifecycle.cpp
  ../../src/GameInstance/InstanceLifecycleArchive.cpp
  ../../src/GameInstance/InstanceLifecycleFiles.cpp
  ../../src/GameInstance/InstanceLifecyclePrism.cpp
  ../../src/JvmArgManager/JvmArgParser.cpp ../../src/JvmArgManager/JvmArgs.cpp
  ../../src/GameInstance/InstanceSnapshots.cpp
  ../../src/GameInstance/InstanceSnapshotSettings.cpp
  ../../src/ModLibrary/InstanceMods.cpp
  ../../src/ModLibrary/InstanceModManager.cpp
  ../../src/ModLibrary/ModLibrary.cpp
  ../../src/ModLibrary/ModHashIndex.cpp
  ../../src/ModLibrary/ModMetadata.cpp
  ../../src/Gui/InstanceSyncDialog.cpp)
if(WIN32)
  target_sources(automation_support PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(automation_support PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
  target_sources(automation_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(automation_support PUBLIC ../../include)
target_link_libraries(automation_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network
  Qt6::NetworkAuth Qt6::Widgets Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

file(GLOB automation_tests CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(automation_test ${automation_tests} AutomationTest.hpp
  ../../include/Automation/InstanceAutomation.hpp
  ../../src/Automation/AutomationPolicy.cpp
  ../../src/Automation/InstanceAutomation.cpp
  ../../src/Automation/AutomationSnapshots.cpp
  ../../src/Automation/AutomationSync.cpp
  ../../include/Gui/InstanceAutomationDialog.hpp
  ../../src/Gui/InstanceAutomationDialog.cpp)
target_link_libraries(automation_test PRIVATE automation_support Qt6::Test)
option(ZML_TEST_AUTOMATION_STORAGE "Verify retention with the storage audit and preview" OFF)
if(ZML_TEST_AUTOMATION_STORAGE)
  target_compile_definitions(automation_test PRIVATE ZML_TEST_AUTOMATION_STORAGE)
  target_sources(automation_support PRIVATE
    ../../src/Storage/StorageAudit.cpp
    ../../src/Storage/StorageFiles.cpp
    ../../src/Storage/StorageReferences.cpp
    ../../src/Storage/StorageSnapshots.cpp
    ../../src/Storage/StorageReclaim.cpp)
endif()
add_test(NAME automation COMMAND automation_test)
set_tests_properties(automation PROPERTIES TIMEOUT 100
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;HOME=${CMAKE_CURRENT_BINARY_DIR}/profile;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/profile/config;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/profile/data;DBUS_SESSION_BUS_ADDRESS=disabled:")

option(ZML_TEST_AUTOMATION_TIMER "Also exercise the real minute timer" OFF)
if(ZML_TEST_AUTOMATION_TIMER)
  add_test(NAME automation_timer COMMAND automation_test wallClockSchedule)
  get_property(isolated_environment TEST automation PROPERTY ENVIRONMENT)
  set_tests_properties(automation_timer PROPERTIES TIMEOUT 115
    ENVIRONMENT "${isolated_environment};ZML_AUTOMATION_TIMER=1")
endif()

option(ZML_TEST_KEYCHAIN "Use an isolated Linux Secret Service and loopback WebDAV" OFF)
if(ZML_TEST_KEYCHAIN)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  find_program(GNOME_KEYRING gnome-keyring-daemon REQUIRED)
  find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
  find_program(OPENSSL_CLI openssl REQUIRED)
  add_test(NAME automation_webdav COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/webdav_test.py
      $<TARGET_FILE:automation_test> ${OPENSSL_CLI})
  set_tests_properties(automation_webdav PROPERTIES TIMEOUT 120)
endif()
