cmake_minimum_required(VERSION 3.20)
project(zml_assistant_mod_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Widgets Test)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
enable_testing()

get_filename_component(zml "../.." ABSOLUTE)

# 复用正式来源、索引、事务和 PackMigration 的兼容性检查，不注册其他套件的用例。
file(GLOB extras CONFIGURE_DEPENDS "${zml}/src/Agent/ModAssistant*.cpp")
file(GLOB services CONFIGURE_DEPENDS "${zml}/src/ModUpdate/*.cpp"
    "${zml}/src/ModSource/*.cpp" "${zml}/src/PackMigration/*.cpp"
    "${zml}/src/GameInstance/InstanceLifecycle*.cpp")
add_library(assistant_mod_support STATIC
    ${extras} ${services}
    ../settings-assistant/fakes/qt6keychain/keychain.h
    ../../src/Agent/InstanceCatalog.cpp
    ../../src/Agent/ResourceAssistant.cpp ../../src/Agent/ResourceAssistantCatalog.cpp
    ../../src/Agent/ResourceAssistantChanges.cpp ../../src/Agent/ResourceAssistantPreviews.cpp
    ../../src/ModLibrary/InstanceResources.cpp ../../src/ModLibrary/ResourceInstaller.cpp
    ../../src/InstallVersion/PackExport.cpp ../../src/InstallVersion/PackExportFiles.cpp
    ../../src/InstallVersion/PackExportModrinth.cpp
    ../../src/Agent/DownloadAssistant.cpp
    ../../src/Agent/InstanceTools.cpp ../../src/Agent/InstanceModTools.cpp
    ../../src/Gui/ChatPage.cpp
    ../../include/Gui/ChatPage.hpp ../../include/Gui/AssistantCard.hpp
    ../../src/Gui/AssistantCard.cpp
    ../../src/ModLibrary/ModProbe.cpp ../../src/Download/DownloadRange.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceModManager.cpp
    ../../src/GameInstance/InstanceSnapshots.cpp ../../src/GameInstance/InstanceSnapshotSettings.cpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/InstallVersion/Modpack.cpp ../../src/InstallVersion/PackImport.cpp
    ../../src/File/ResourceZip.cpp
    ../../src/InstallVersion/ManagedInstall.cpp ../../include/InstallVersion/ManagedInstall.hpp
    ../../src/InstallVersion/GameInstaller.cpp ../../include/InstallVersion/GameInstaller.hpp
    ../../src/InstallVersion/ForgeInstaller.cpp ../../src/InstallVersion/LegacyLoaders.cpp
    ../../src/InstallVersion/GameInstallation.cpp
    ../../src/Account/Profile.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/AppContext/JvmScanner.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../include/Agent/Agent.hpp ../../include/Agent/AssistantSettings.hpp
    ../../include/Agent/ChatGptAuth.hpp ../../include/Agent/ModelFetcher.hpp
    ../../src/Agent/AssistantSettings.cpp ../../src/Agent/Agent.cpp
    ../../src/Agent/ChatGptAuth.cpp ../../src/Agent/ModelFetcher.cpp
    ../../src/Agent/Stream.cpp ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp
    ../../src/Agent/InstanceAccess.cpp ../../src/Agent/InstanceLogs.cpp
    ../../src/Agent/ConfigAssistant.cpp ../../src/Agent/ConfigDocument.cpp
    ../../src/Agent/ConfigPlan.cpp ../../src/Agent/ConfigTransaction.cpp
    ../../src/Agent/InstanceFiles.cpp ../../src/Agent/ToolSpec.cpp)
target_sources(assistant_mod_support PRIVATE
    ../assistant-versions/VersionStub.cpp
    ../../include/Gui/AssistantTranscript.hpp ../../src/Gui/AssistantTranscript.cpp
    ../../src/Gui/AssistantToolHistory.cpp
    ../../include/Gui/AssistantApprovalMenu.hpp ../../src/Gui/AssistantApprovalMenu.cpp
    ../../src/Agent/ChatSessions.cpp
    ../../include/Gui/ChatSessionList.hpp ../../src/Gui/ChatSessionList.cpp
    ../../src/Agent/InstanceDiagnostics.cpp ../../src/Agent/InstanceCrashEvidence.cpp
    ../../src/Gui/GameLogParser.cpp)
if(WIN32)
    target_sources(assistant_mod_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(assistant_mod_support PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(assistant_mod_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(SOURCE ${extras} APPEND PROPERTY COMPILE_OPTIONS
        -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
endif()
# 仅允许回环模拟来源和内存密钥环，测试进程不链接桌面密钥服务。
target_compile_definitions(assistant_mod_support PUBLIC ZML_RESOURCE_TESTS)
target_include_directories(assistant_mod_support PUBLIC
    ../settings-assistant/fakes ../../include ../../src/Agent ../../src/ModUpdate)
target_link_libraries(assistant_mod_support PRIVATE ZLIB::ZLIB)
target_link_libraries(assistant_mod_support PUBLIC Qt6::Concurrent Qt6::Network
    Qt6::Widgets LibArchive::LibArchive)
add_executable(assistant_mod_test ModAssistantTest.cpp InstanceFixture.cpp)
target_link_libraries(assistant_mod_test PRIVATE assistant_mod_support Qt6::Test)
add_executable(assistant_mod_regression ../agent/InstanceToolTest.cpp)
target_include_directories(assistant_mod_regression PRIVATE ../agent)
target_link_libraries(assistant_mod_regression PRIVATE assistant_mod_support Qt6::Test)

set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/runtime")
if(UNIX)
    file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()
add_test(NAME assistant_mod_tools COMMAND assistant_mod_test)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(assistant_probe_fixture ProbeLoopback.cpp)
    target_link_libraries(assistant_probe_fixture PRIVATE assistant_mod_support)
    add_test(NAME assistant_mod_manifest_restart COMMAND Python3::Interpreter -I
        "${CMAKE_CURRENT_SOURCE_DIR}/probe_loopback.py" "$<TARGET_FILE:assistant_probe_fixture>")
    set_tests_properties(assistant_mod_manifest_restart PROPERTIES TIMEOUT 70 LABELS integration)
endif()
add_test(NAME assistant_mod_regression COMMAND assistant_mod_regression
    localModIsolation blockReplacedFileAtReview chatModActions chatModFailures)
set_tests_properties(assistant_mod_tools assistant_mod_regression PROPERTIES TIMEOUT 150 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TMP=${profile}/tmp;TEMP=${profile}/tmp;NO_PROXY=127.0.0.1,localhost;no_proxy=127.0.0.1,localhost;ZML_AGENT_SCREENSHOTS=")
