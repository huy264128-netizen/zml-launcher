cmake_minimum_required(VERSION 3.20)
project(zml_settings_general_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# 使用真实的配置事务和游戏目录加载路径，不启动首页、下载器或登录会话。
add_executable(settings_general_test
    ../../src/Gui/LauncherTheme.cpp ../../src/File/ResourceZip.cpp
    ../../src/Gui/ThemePage.cpp ../../include/Gui/ThemePage.hpp
    ../../src/Gui/GeneralSettingsSection.cpp ../../include/Gui/GeneralSettingsSection.hpp
    ../../src/Gui/SettingsPage.cpp ../../include/Gui/SettingsPage.hpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../src/Gui/TopBar.cpp ../../include/Gui/TopBar.hpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/GameInstance/dotMinecraft.cpp ../../src/GameInstance/InstanceNodes.cpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp ../../include/GameInstance/LaunchMode.hpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    GeneralSettingsTest.cpp)
if(WIN32)
    target_sources(settings_general_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(settings_general_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(settings_general_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(settings_general_test PRIVATE ../../include)
target_link_libraries(settings_general_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Network
    Qt6::NetworkAuth Qt6::Widgets Qt6::Test Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

if(NOT CMAKE_CROSSCOMPILING)
    find_package(Qt6 6.9 REQUIRED COMPONENTS LinguistTools)
    qt_add_lrelease(TS_FILES ../../translations/zml_en.ts
        QM_FILES_OUTPUT_VARIABLE translations OPTIONS -nounfinished)
    qt_add_resources(settings_general_test translations PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES ${translations})
    target_compile_definitions(settings_general_test PRIVATE ZML_TEST_TRANSLATIONS)
endif()

foreach(scale 1 1.25 1.5 2)
    add_test(NAME settings_general_${scale} COMMAND settings_general_test)
    set_tests_properties(settings_general_${scale} PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;QT_SCALE_FACTOR=${scale}")
endforeach()
