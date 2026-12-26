cmake_minimum_required(VERSION 3.20)
project(zml_settings_downloads_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# 真实 AppContext 限定到空的临时配置目录，验证本页不会写启动器偏好或完成引导。
add_library(downloads_test_context STATIC
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/dotMinecraft.cpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(downloads_test_context PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(downloads_test_context PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(downloads_test_context PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(downloads_test_context PUBLIC ../../include)
target_link_libraries(downloads_test_context PUBLIC Qt6::Concurrent Qt6::NetworkAuth
    Qt6::Widgets Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

add_executable(settings_downloads_test DownloadsSettingsTest.cpp
    ../../include/Gui/DownloadsSettingsSection.hpp ../../src/Gui/DownloadsSettingsSection.cpp
    ../../src/Gui/MirrorSettingsSection.cpp ../../include/Gui/MirrorSettingsSection.hpp
    ../../src/Download/MirrorRanker.cpp ../../include/Download/MirrorRanker.hpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../src/Gui/TabManager.cpp ../../src/Gui/MainWindow.cpp
    ../../include/Gui/DownloadCenterWidget.hpp ../../src/Gui/DownloadCenterWidget.cpp
    ../../include/Gui/DownloadListWidget.hpp ../../src/Gui/DownloadListWidget.cpp
    ../../include/Gui/DownloadTaskWidget.hpp ../../src/Gui/DownloadTaskWidget.cpp
    ../../include/Download/DownloadManager.hpp ../../src/Download/DownloadTask.cpp
    ../../src/ModSource/CurseForgeSource.cpp)
target_link_libraries(settings_downloads_test PRIVATE downloads_test_context Qt6::Test)
target_compile_definitions(settings_downloads_test PRIVATE ZML_RESOURCE_TESTS)
foreach(scale 1 1.5 2)
    add_test(NAME settings_downloads_${scale} COMMAND settings_downloads_test)
    set_tests_properties(settings_downloads_${scale} PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;QT_SCALE_FACTOR=${scale};DBUS_SESSION_BUS_ADDRESS=disabled:")
endforeach()
