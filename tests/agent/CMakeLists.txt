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
add_library(assistant_test_support STATIC
    ../../include/Agent/Agent.hpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/AssistantSettings.cpp ../../src/Agent/Agent.cpp
    ../../src/Agent/Stream.cpp ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp)
target_compile_features(assistant_test_support PUBLIC cxx_std_23)
target_include_directories(assistant_test_support PUBLIC ../../include)
target_link_libraries(assistant_test_support PUBLIC Qt6::Core Qt6::Network Qt6::Concurrent
    Qt6Keychain::Qt6Keychain)
add_executable(agent_run_test AgentTest.cpp
    ../../src/Gui/ChatPage.cpp ../../src/Gui/AssistantSettingsDialog.cpp
    ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp
    ../../src/Gui/TopBar.cpp ../../include/Gui/TopBar.hpp
    ../../src/Agent/ToolSpec.cpp ../../src/Agent/InstanceTools.cpp)
target_link_libraries(agent_run_test PRIVATE assistant_test_support Qt6::Test Qt6::Widgets)
add_test(NAME agent_run_test COMMAND agent_run_test)
set_tests_properties(agent_run_test PROPERTIES TIMEOUT 40
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")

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
