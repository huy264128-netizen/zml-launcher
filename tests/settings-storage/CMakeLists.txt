cmake_minimum_required(VERSION 3.20)
project(zml_settings_storage_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Concurrent Network NetworkAuth Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

add_executable(settings_storage_test StorageSettingsTest.cpp
    ../../include/Gui/StorageSettingsSection.hpp ../../src/Gui/StorageSettingsSection.cpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../src/Gui/TabManager.cpp ../../src/Gui/MainWindow.cpp
    ../../src/Storage/StorageAudit.cpp ../../src/Storage/StorageFiles.cpp
    ../../src/Storage/StorageReferences.cpp ../../src/Storage/StorageSnapshots.cpp
    ../../src/Storage/StorageReclaim.cpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/GameInstance/dotMinecraft.cpp ../../src/GameInstance/instance.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp)
if(WIN32)
    target_sources(settings_storage_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(settings_storage_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(settings_storage_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(settings_storage_test PRIVATE ../../include)
target_link_libraries(settings_storage_test PRIVATE Qt6::Widgets Qt6::Concurrent Qt6::Test
    Qt6::Network Qt6::NetworkAuth Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

foreach(scale 1 1.5 2)
    add_test(NAME settings_storage_${scale} COMMAND settings_storage_test)
    set_tests_properties(settings_storage_${scale} PROPERTIES TIMEOUT 90 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=${scale};QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endforeach()
