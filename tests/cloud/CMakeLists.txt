cmake_minimum_required(VERSION 3.20)
project(zml_storage_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
enable_testing()
file(GLOB storage_sources CONFIGURE_DEPENDS ../../src/CloudStorage/*.cpp ../../include/CloudStorage/*.hpp)
find_package(LibArchive REQUIRED)
add_library(storage_support STATIC ${storage_sources}
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(storage_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(storage_support PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(storage_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_link_libraries(storage_support PUBLIC LibArchive::LibArchive)
target_include_directories(storage_support PUBLIC ../../include)
target_link_libraries(storage_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network
    Qt6::NetworkAuth Qt6Keychain::Qt6Keychain)

add_executable(storage_test StorageTest.cpp)
target_link_libraries(storage_test PRIVATE storage_support Qt6::Test Qt6::Widgets)
add_test(NAME cloud_storage COMMAND storage_test)
set_tests_properties(cloud_storage PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")

add_executable(instance_sync_test InstanceSyncTest.cpp ../../src/Gui/InstanceSyncDialog.cpp)
target_link_libraries(instance_sync_test PRIVATE storage_support Qt6::Test Qt6::Widgets)
add_test(NAME cloud_instance_sync COMMAND instance_sync_test)
set_tests_properties(cloud_instance_sync PROPERTIES TIMEOUT 90
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")

add_executable(sync_drive_test SyncDriveTest.cpp)
target_link_libraries(sync_drive_test PRIVATE storage_support Qt6::Test)
add_test(NAME cloud_sync_drives COMMAND sync_drive_test)
set_tests_properties(cloud_sync_drives PROPERTIES TIMEOUT 45)

option(ZML_TEST_KEYCHAIN "Run isolated Linux Secret Service integration tests" OFF)
if(ZML_TEST_KEYCHAIN)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(GNOME_KEYRING gnome-keyring-daemon REQUIRED)
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_executable(storage_keychain_test KeychainTest.cpp)
    target_link_libraries(storage_keychain_test PRIVATE storage_support Qt6::Test)
    add_test(NAME cloud_keychain COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/keychain.py
        $<TARGET_FILE:storage_keychain_test>)
    set_tests_properties(cloud_keychain PROPERTIES TIMEOUT 40)
    find_program(OPENSSL_CLI openssl REQUIRED)
    add_test(NAME cloud_sync_webdav COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/webdav.py
        $<TARGET_FILE:instance_sync_test> ${OPENSSL_CLI})
    add_test(NAME cloud_sync_s3 COMMAND Python3::Interpreter -B ${CMAKE_CURRENT_SOURCE_DIR}/s3.py
        $<TARGET_FILE:instance_sync_test> ${OPENSSL_CLI})
    set_tests_properties(cloud_sync_webdav cloud_sync_s3 PROPERTIES TIMEOUT 150)
endif()
