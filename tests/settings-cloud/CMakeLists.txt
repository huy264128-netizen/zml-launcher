cmake_minimum_required(VERSION 3.20)
project(zml_settings_cloud_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Test Concurrent NetworkAuth)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# Exercise the same AppContext, storage manager and window as the launcher.
add_library(cloud_settings_support STATIC
    ../../include/Agent/AssistantSettings.hpp
    ../../include/CloudStorage/StorageManager.hpp
    ../../include/Gui/SettingsPage.hpp ../../include/Gui/TopBar.hpp)
foreach(unit Account/Profile Agent/AssistantSettings Agent/Model
        AppContext/AppContext AppContext/ConfigManager
        CloudStorage/StorageManager CloudStorage/StorageAccount CloudStorage/StorageCapabilities
        CloudStorage/StorageProbe CloudStorage/StorageOAuth CloudStorage/S3List
        GameInstance/dotMinecraft GameInstance/instance GameInstance/InstanceNodes
        GameInstance/version GameInstance/VersionLaunch
        JvmArgManager/JvmArgConfig JvmArgManager/JvmArgs JvmArgManager/JvmArgParser
        ModLibrary/InstanceMods ModLibrary/ModHashIndex ModLibrary/ModLibrary ModLibrary/ModMetadata
        Gui/SettingsPage Gui/TabManager Gui/MainWindow Gui/TopBar)
    target_sources(cloud_settings_support PRIVATE ../../src/${unit}.cpp)
endforeach()
if(WIN32)
    target_sources(cloud_settings_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(cloud_settings_support PUBLIC _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX)
else()
    target_sources(cloud_settings_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(cloud_settings_support PUBLIC ../../include)
target_link_libraries(cloud_settings_support PUBLIC Qt6::Widgets Qt6::Concurrent Qt6::NetworkAuth
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

add_executable(settings_cloud_test CloudSettingsSectionTest.cpp
    ../../include/Gui/CloudSettingsSection.hpp ../../src/Gui/CloudSettingsSection.cpp)
target_link_libraries(settings_cloud_test PRIVATE cloud_settings_support Qt6::Test)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/google-desktop.json" CONTENT
    [[{"client_id":"fixture-google-app","client_secret":"fixture-google-secret"}]])
qt_add_resources(settings_cloud_test google_oauth PREFIX "/oauth"
    BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${CMAKE_CURRENT_BINARY_DIR}/google-desktop.json")
foreach(scale 1 1.5 2)
    add_test(NAME settings_cloud_${scale} COMMAND settings_cloud_test)
    set_tests_properties(settings_cloud_${scale} PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=${scale}")
endforeach()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(CLOUD_DBUS dbus-run-session)
    find_program(CLOUD_KEYRING gnome-keyring-daemon)
    find_program(CLOUD_PYTHON python3)
    find_program(CLOUD_OPENSSL openssl)
    if(CLOUD_DBUS AND CLOUD_KEYRING AND CLOUD_PYTHON AND CLOUD_OPENSSL)
        add_test(NAME settings_cloud_private COMMAND "${CLOUD_PYTHON}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/private.py" $<TARGET_FILE:settings_cloud_test> "${CLOUD_OPENSSL}")
        set_tests_properties(settings_cloud_private PROPERTIES TIMEOUT 60)
    endif()
endif()
