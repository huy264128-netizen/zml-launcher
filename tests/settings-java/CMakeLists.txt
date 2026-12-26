cmake_minimum_required(VERSION 3.20)
project(zml_settings_java_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

# 复用 AppContext 的配置、扫描和登记实现。下载后端只在测试中替换。
add_library(settings_java_support STATIC
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/AppContext/JvmScanner.cpp ../../src/Account/Profile.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/JavaRuntime/JavaRuntimeInstaller.cpp ../../include/JavaRuntime/JavaRuntimeInstaller.hpp
    ../../src/JavaRuntime/JavaPackage.cpp ../../src/JavaRuntime/JavaArchive.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/GameInstance/dotMinecraft.cpp ../../src/GameInstance/instance.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(settings_java_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(settings_java_support PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(settings_java_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(settings_java_support PUBLIC ../../include)
target_link_libraries(settings_java_support PUBLIC Qt6::Concurrent Qt6::Network Qt6::NetworkAuth
    Qt6::Widgets Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

add_executable(settings_java_test JavaSettingsSectionTest.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../src/Gui/TabManager.cpp ../../src/Gui/MainWindow.cpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../include/Gui/JavaSettingsSection.hpp ../../src/Gui/JavaSettingsSection.cpp)
target_link_libraries(settings_java_test PRIVATE settings_java_support Qt6::Test)

foreach(scale 1 1.5 2)
    set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile-${scale}")
    file(MAKE_DIRECTORY "${profile}/runtime" "${profile}/tmp" "${profile}/config")
    file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    add_test(NAME settings_java_${scale} COMMAND settings_java_test)
    set_tests_properties(settings_java_${scale} PROPERTIES TIMEOUT 60 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=${scale};QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_DATA_HOME=${profile}/data;XDG_CACHE_HOME=${profile}/cache;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TEMP=${profile}/tmp;TMP=${profile}/tmp;DBUS_SESSION_BUS_ADDRESS=disabled:")
endforeach()
