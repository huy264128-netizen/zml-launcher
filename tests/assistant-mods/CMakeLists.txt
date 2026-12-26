cmake_minimum_required(VERSION 3.20)
project(zml_assistant_mod_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Widgets Test)
find_package(LibArchive REQUIRED)
enable_testing()

get_filename_component(zml "../.." ABSOLUTE)

# 共享文件尚未合并时仅在构建目录接线。已合并时直接测试工作树。
set(wire "${zml}")
file(READ "${zml}/include/Agent/InstanceTools.hpp" declarations)
if(NOT declarations MATCHES "modExtensions")
    find_program(PATCH_COMMAND patch REQUIRED)
    set(wire "${CMAKE_CURRENT_BINARY_DIR}/wired")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/stage")
    set(diff "${zml}/docs/assistant-next-wave/06.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${diff}")
    set(shared_files include/Agent/InstanceTools.hpp src/Agent/InstanceTools.cpp
        src/Agent/InstanceModTools.cpp src/Agent/InstanceModTools_p.hpp
        src/Agent/InstanceCatalog.cpp src/ModUpdate/CurseForgeMods.cpp
        src/Gui/ChatPage.cpp tests/agent/CMakeLists.txt tests/offline/CMakeLists.txt
        tests/settings-assistant/CMakeLists.txt tests/agent/InstanceToolTest.cpp
        tests/offline/OfflineTest.cpp)
    foreach(path IN LISTS shared_files)
        configure_file("${zml}/${path}" "${stage}/${path}" COPYONLY)
    endforeach()
    execute_process(COMMAND "${PATCH_COMMAND}" -p1 --batch --forward --fuzz=0 -i "${diff}"
        WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)
    # 接线不完整时保留上一次构建，成功后只更新内容发生变化的文件。
    foreach(path IN LISTS shared_files)
        configure_file("${stage}/${path}" "${wire}/${path}" COPYONLY)
    endforeach()
endif()

# 复用正式来源、索引、事务和 PackMigration 的兼容性检查，不注册其他套件的用例。
file(GLOB extras CONFIGURE_DEPENDS "${zml}/src/Agent/ModAssistant*.cpp")
file(GLOB services CONFIGURE_DEPENDS "${zml}/src/ModUpdate/*.cpp"
    "${zml}/src/ModSource/*.cpp" "${zml}/src/PackMigration/*.cpp"
    "${zml}/src/GameInstance/InstanceLifecycle*.cpp")
list(REMOVE_ITEM services "${zml}/src/ModUpdate/CurseForgeMods.cpp")
add_library(assistant_mod_support STATIC
    ${extras} ${services}
    ../settings-assistant/fakes/qt6keychain/keychain.h
    ${wire}/src/Agent/InstanceCatalog.cpp
    ${wire}/src/Agent/InstanceTools.cpp ${wire}/src/Agent/InstanceModTools.cpp
    ${wire}/src/ModUpdate/CurseForgeMods.cpp ${wire}/src/Gui/ChatPage.cpp
    ../../include/Gui/ChatPage.hpp ../../include/Gui/AssistantCard.hpp
    ../../src/Gui/AssistantCard.cpp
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
    ../../src/Agent/InstanceFiles.cpp ../../src/Agent/ToolSpec.cpp)
# 同一工作树中其他入口可能先合并或后合并。仅在实际调用这些组件时链接它们。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${zml}/src/Gui/ChatPage.cpp" "${zml}/src/Agent/InstanceTools.cpp")
file(READ "${zml}/src/Gui/ChatPage.cpp" chat_page)
file(READ "${zml}/src/Agent/InstanceTools.cpp" instance_tools)
if(chat_page MATCHES "AssistantTranscript")
    target_sources(assistant_mod_support PRIVATE
        ../../include/Gui/AssistantTranscript.hpp ../../src/Gui/AssistantTranscript.cpp
        ../../src/Gui/AssistantToolHistory.cpp
        ../../include/Gui/AssistantApprovalMenu.hpp ../../src/Gui/AssistantApprovalMenu.cpp)
endif()
if(chat_page MATCHES "ChatSessionList")
    target_sources(assistant_mod_support PRIVATE
        ../../src/Agent/ChatSessions.cpp
        ../../include/Gui/ChatSessionList.hpp ../../src/Gui/ChatSessionList.cpp)
endif()
if(instance_tools MATCHES "addCrashDiagnostics")
    target_sources(assistant_mod_support PRIVATE
        ../../src/Agent/InstanceDiagnostics.cpp ../../src/Agent/InstanceCrashEvidence.cpp
        ../../src/Gui/GameLogParser.cpp)
endif()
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
    ../settings-assistant/fakes ${wire}/include ${wire}/src/Agent ${zml}/include
    ${zml}/src/Agent ${zml}/src/ModUpdate)
if(NOT wire STREQUAL zml)
    set_property(SOURCE ${wire}/src/Gui/ChatPage.cpp APPEND PROPERTY
        INCLUDE_DIRECTORIES "${zml}/src/Gui")
endif()
target_link_libraries(assistant_mod_support PUBLIC Qt6::Concurrent Qt6::Network
    Qt6::Widgets LibArchive::LibArchive)
add_executable(assistant_mod_test ModAssistantTest.cpp InstanceFixture.cpp)
target_link_libraries(assistant_mod_test PRIVATE assistant_mod_support Qt6::Test)
add_executable(assistant_mod_regression ${wire}/tests/agent/InstanceToolTest.cpp)
target_include_directories(assistant_mod_regression PRIVATE ../agent)
target_link_libraries(assistant_mod_regression PRIVATE assistant_mod_support Qt6::Test)

set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/runtime")
if(UNIX)
    file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()
add_test(NAME assistant_mod_tools COMMAND assistant_mod_test)
add_test(NAME assistant_mod_regression COMMAND assistant_mod_regression
    localModIsolation blockReplacedFileAtReview chatModActions chatModFailures)
set_tests_properties(assistant_mod_tools assistant_mod_regression PROPERTIES TIMEOUT 150 ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TMP=${profile}/tmp;TEMP=${profile}/tmp;NO_PROXY=127.0.0.1,localhost;no_proxy=127.0.0.1,localhost;ZML_AGENT_SCREENSHOTS=")
