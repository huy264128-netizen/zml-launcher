cmake_minimum_required(VERSION 3.20)
project(zml_settings_accounts LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Concurrent NetworkAuth Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# Use the real context, including the modules referenced by readConfig().
add_library(accounts_context STATIC
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp ../../src/Account/OAuth.cpp ../../include/Account/OAuth.hpp
    ../../src/Account/SkinService.cpp ../../include/Account/SkinService.hpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/GameInstance/dotMinecraft.cpp ../../src/GameInstance/instance.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/InstanceStorage.cpp
    ../../src/GameInstance/version.cpp ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(accounts_context PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(accounts_context PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(accounts_context PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(accounts_context PUBLIC ../../include)
target_compile_definitions(accounts_context PUBLIC ZML_AUTH_TESTS)
target_link_libraries(accounts_context PUBLIC Qt6::Widgets Qt6::Concurrent Qt6::NetworkAuth
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

add_executable(settings_accounts_test AccountsSettingsTest.cpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../src/Gui/TopBar.cpp ../../include/Gui/TopBar.hpp
    ../../src/Gui/SettingsPage.cpp ../../include/Gui/SettingsPage.hpp
    ../../src/Gui/AccountsSettingsSection.cpp ../../include/Gui/AccountsSettingsSection.hpp)
target_link_libraries(settings_accounts_test PRIVATE accounts_context Qt6::Test)
foreach(scale 1 1.5 2)
    set(home "${CMAKE_CURRENT_BINARY_DIR}/profile-${scale}")
    file(MAKE_DIRECTORY "${home}/tmp" "${home}/config" "${home}/runtime")
    file(CHMOD "${home}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    add_test(NAME settings_accounts_${scale} COMMAND settings_accounts_test)
    set_tests_properties(settings_accounts_${scale} PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=${scale};QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${home};XDG_CONFIG_HOME=${home}/config;XDG_DATA_HOME=${home}/data;XDG_CACHE_HOME=${home}/cache;XDG_RUNTIME_DIR=${home}/runtime;TMPDIR=${home}/tmp;TMP=${home}/tmp;TEMP=${home}/tmp;DBUS_SESSION_BUS_ADDRESS=unix:path=${home}/missing;NO_PROXY=127.0.0.1,localhost")
endforeach()
