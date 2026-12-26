cmake_minimum_required(VERSION 3.20)
project(zml_assistant_settings_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent Network NetworkAuth Widgets Test)
find_package(LibArchive REQUIRED)
enable_testing()

# Real AppContext, ChatPage, settings service and HTTP client. Only the keychain
# jobs are replaced. Never link the desktop keychain into this test process.
file(GLOB update_sources CONFIGURE_DEPENDS ../../src/ModUpdate/*.cpp)
add_library(assistant_fixture STATIC
    fakes/qt6keychain/keychain.h
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../include/Gui/ChatPage.hpp ../../src/Gui/ChatPage.cpp
    ../../include/Gui/AssistantCard.hpp ../../src/Gui/AssistantCard.cpp
    ../../include/Agent/AssistantSettings.hpp ../../src/Agent/AssistantSettings.cpp
    ../../include/Agent/Agent.hpp ../../src/Agent/Agent.cpp
    ../../include/Agent/ChatGptAuth.hpp ../../src/Agent/ChatGptAuth.cpp
    ../../include/Agent/ModelFetcher.hpp ../../src/Agent/ModelFetcher.cpp
    ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp ../../src/Agent/Stream.cpp
    ../../src/Agent/ToolSpec.cpp ../../src/Agent/InstanceTools.cpp
    ../../src/Agent/InstanceAccess.cpp ../../src/Agent/InstanceLogs.cpp
    ../../src/Agent/InstanceModTools.cpp ../../src/Agent/InstanceFiles.cpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp ../../src/GameInstance/dotMinecraft.cpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/InstanceNodes.cpp
    ../../src/GameInstance/version.cpp ../../src/GameInstance/VersionLaunch.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/JvmArgManager/JvmArgs.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/InstanceModManager.cpp ../../src/ModSource/ModrinthSource.cpp
    ../../src/InstallVersion/Modpack.cpp ${update_sources}
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp)
if(WIN32)
    target_sources(assistant_fixture PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(assistant_fixture PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(assistant_fixture PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(assistant_fixture BEFORE PUBLIC fakes ../../include)
target_link_libraries(assistant_fixture PUBLIC Qt6::Concurrent Qt6::Network
    Qt6::NetworkAuth Qt6::Widgets LibArchive::LibArchive)

add_executable(settings_assistant_test AssistantSettingsSectionTest.cpp
    ../../include/Gui/AssistantSettingsSection.hpp ../../src/Gui/AssistantSettingsSection.cpp)
target_link_libraries(settings_assistant_test PRIVATE assistant_fixture Qt6::Test)
foreach(scale 1 1.5 2)
    add_test(NAME settings_assistant_${scale} COMMAND settings_assistant_test)
    set_tests_properties(settings_assistant_${scale} PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_SCALE_FACTOR=${scale}")
endforeach()
