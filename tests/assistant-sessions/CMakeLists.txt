cmake_minimum_required(VERSION 3.20)
project(zml_chat_session_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
enable_testing()
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Network Concurrent Test)

add_library(chat_sessions STATIC
    ../../include/Gui/ChatSessionList.hpp ../../src/Gui/ChatSessionList.cpp
    ../../src/Agent/ChatSessions.cpp ../../src/Agent/InstanceAccess.cpp
    ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp)
if(WIN32)
    target_sources(chat_sessions PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(chat_sessions PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(chat_sessions PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(chat_sessions PUBLIC ../settings-assistant/fakes ../../include)
target_link_libraries(chat_sessions PUBLIC Qt6::Widgets Qt6::Network Qt6::Concurrent)

function(session_test name file)
    add_executable(${name} ${file})
    target_link_libraries(${name} PRIVATE chat_sessions Qt6::Test)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endfunction()
session_test(session_store_test ChatSessionsTest.cpp)
session_test(session_list_test ChatSessionListTest.cpp)
add_test(NAME session_list_high_dpi COMMAND session_list_test)
set_tests_properties(session_list_high_dpi PROPERTIES TIMEOUT 60
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=2;QT_IM_MODULE=compose;QT_IM_MODULES=compose")

# 构建已接线的实际聊天页，共用内存钥匙串及实例工具，避免在副本上重复应用交接补丁。
option(ZML_SESSION_PAGE_TEST "Run integration tests against the launcher chat page" OFF)
if(ZML_SESSION_PAGE_TEST)
    add_subdirectory(../settings-assistant settings)
endif()
