cmake_minimum_required(VERSION 3.20)
project(zml_settings_updates_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# 链接真实 AppContext 及其配置依赖。测试使用空账号、空游戏目录列表。
add_executable(settings_updates_fixture ../player-services/UpdateFixture.cpp)
add_executable(settings_updates_test UpdatesSettingsSectionTest.cpp
    ../../include/Gui/UpdatesSettingsSection.hpp ../../src/Gui/UpdatesSettingsSection.cpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../include/Update/LauncherUpdater.hpp ../../src/Update/LauncherUpdater.cpp
    ../../src/Update/ReleasePackage.cpp
    ../../include/Download/DownloadManager.hpp ../../src/Download/DownloadTask.cpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/dotMinecraft.cpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp)
if(WIN32)
    target_sources(settings_updates_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(settings_updates_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(settings_updates_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(settings_updates_test PRIVATE ../../include)
target_link_libraries(settings_updates_test PRIVATE Qt6::Concurrent Qt6::NetworkAuth
    Qt6::Widgets Qt6::Test Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
target_compile_definitions(settings_updates_test PRIVATE ZML_UPDATE_TESTS ZML_RELEASE_VERSION="1.2.0"
    ZML_UPDATE_FIXTURE="$<TARGET_FILE:settings_updates_fixture>")
add_dependencies(settings_updates_test settings_updates_fixture)

foreach(scale 1 1.5 2)
    add_test(NAME settings_updates_${scale} COMMAND settings_updates_test)
    set_tests_properties(settings_updates_${scale} PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;QT_SCALE_FACTOR=${scale}")
endforeach()
