cmake_minimum_required(VERSION 3.20)
project(zml_agent_tests LANGUAGES CXX)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Test)
enable_testing()
set(CMAKE_AUTOMOC ON)
add_executable(agent_test ContextTest.cpp ../../src/Agent/Context.cpp)
target_compile_features(agent_test PRIVATE cxx_std_23)
target_include_directories(agent_test PRIVATE ../../include)
target_link_libraries(agent_test PRIVATE Qt6::Core Qt6::Test)
add_test(NAME agent_test COMMAND agent_test)

find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Network Concurrent)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
add_library(assistant_test_support STATIC
    ../../include/Agent/Agent.hpp ../../include/Agent/AssistantSettings.hpp
    ../../include/Agent/ChatGptAuth.hpp ../../include/Agent/ModelFetcher.hpp
    ../../src/Agent/AssistantSettings.cpp ../../src/Agent/Agent.cpp
    ../../src/Agent/ChatGptAuth.cpp ../../src/Agent/ModelFetcher.cpp
    ../../src/Agent/Stream.cpp ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp)
target_compile_features(assistant_test_support PUBLIC cxx_std_23)
target_include_directories(assistant_test_support PUBLIC ../../include)
target_link_libraries(assistant_test_support PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::Concurrent
    Qt6Keychain::Qt6Keychain)
file(GLOB update_sources CONFIGURE_DEPENDS ../../src/ModUpdate/*.cpp)
add_library(instance_test_support STATIC ../../include/Gui/ChatPage.hpp
    ../../include/Gui/AssistantCard.hpp ../../src/Gui/AssistantCard.cpp
    ../../include/Gui/AssistantTranscript.hpp ../../src/Gui/AssistantTranscript.cpp
    ../../src/Gui/AssistantToolHistory.cpp
    ../../include/Gui/AssistantApprovalMenu.hpp ../../src/Gui/AssistantApprovalMenu.cpp
    ../../src/Gui/ChatPage.cpp
    ../../src/Agent/ChatSessions.cpp
    ../../src/Gui/ChatSessionList.cpp ../../include/Gui/ChatSessionList.hpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../src/Gui/TopBar.cpp ../../include/Gui/TopBar.hpp
    ../../src/Agent/ToolSpec.cpp ../../src/Agent/InstanceTools.cpp
    ../../src/Agent/InstanceDiagnostics.cpp ../../src/Agent/InstanceCrashEvidence.cpp
    ../../src/Gui/GameLogParser.cpp
    ../../src/Agent/InstanceAccess.cpp ../../src/Agent/InstanceLogs.cpp
    ../../src/Agent/ConfigAssistant.cpp ../../src/Agent/ConfigDocument.cpp
    ../../src/Agent/ConfigPlan.cpp ../../src/Agent/ConfigTransaction.cpp
    ../../src/Agent/InstanceFiles.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp ../../src/Agent/InstanceModTools.cpp
    ${update_sources} ../../src/ModSource/ModrinthSource.cpp
    ../../src/InstallVersion/Modpack.cpp ../../src/GameInstance/version.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/ModLibrary/ModProbe.cpp ../../src/Download/DownloadRange.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceModManager.cpp)
if(WIN32)
    target_sources(instance_test_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(instance_test_support PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(instance_test_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_link_libraries(instance_test_support PRIVATE ZLIB::ZLIB)
target_link_libraries(instance_test_support PUBLIC assistant_test_support Qt6::Widgets LibArchive::LibArchive)
target_sources(instance_test_support PRIVATE
    ../../src/Agent/ModAssistant.cpp ../../src/Agent/ModAssistantCatalog.cpp
    ../../src/Agent/ModAssistantImpact.cpp ../../src/Agent/ModAssistantUpdates.cpp
    ../../src/ModSource/CurseForgeSource.cpp ../../src/File/ResourceZip.cpp
    ../../src/InstallVersion/PackImport.cpp)
target_compile_definitions(instance_test_support PUBLIC ZML_RESOURCE_TESTS)
add_executable(agent_run_test AgentTest.cpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp)
target_link_libraries(agent_run_test PRIVATE instance_test_support Qt6::Test)
add_executable(instance_tool_test InstanceToolTest.cpp)
target_link_libraries(instance_tool_test PRIVATE instance_test_support Qt6::Test)
add_test(NAME instance_tool_test COMMAND instance_tool_test)
add_test(NAME agent_run_test COMMAND agent_run_test)
add_executable(crash_diagnostics_test ../assistant-diagnostics/CrashDiagnosticsTest.cpp)
target_link_libraries(crash_diagnostics_test PRIVATE instance_test_support Qt6::Test)
add_test(NAME crash_diagnostics_test COMMAND crash_diagnostics_test)
add_executable(crash_chat_test ../assistant-diagnostics/ChatDiagnosisTest.cpp)
target_link_libraries(crash_chat_test PRIVATE instance_test_support Qt6::Test)
add_test(NAME crash_chat_test COMMAND crash_chat_test)
set_tests_properties(agent_run_test instance_tool_test crash_diagnostics_test crash_chat_test PROPERTIES TIMEOUT 75
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")

option(ZML_TEST_KEYCHAIN "Run assistant settings with an isolated Linux Secret Service" OFF)
if(ZML_TEST_KEYCHAIN)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(GNOME_KEYRING gnome-keyring-daemon REQUIRED)
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_executable(assistant_keychain_test KeychainTest.cpp)
    target_link_libraries(assistant_keychain_test PRIVATE assistant_test_support Qt6::Test)
    add_test(NAME assistant_keychain COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/../cloud/keychain.py $<TARGET_FILE:assistant_keychain_test>)
    set_tests_properties(assistant_keychain PROPERTIES TIMEOUT 40)
endif()

add_subdirectory(../agent-tasks agent-tasks)
