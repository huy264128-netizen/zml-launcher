cmake_minimum_required(VERSION 3.20)
project(zml_assistant_transcript LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Test)
enable_testing()

set(transcript_sources
    ../../include/Gui/AssistantTranscript.hpp
    ../../include/Gui/AssistantApprovalMenu.hpp
    ../../src/Gui/AssistantTranscript.cpp
    ../../src/Gui/AssistantToolHistory.cpp
    ../../src/Gui/AssistantApprovalMenu.cpp)
add_executable(assistant_transcript_test AssistantTranscriptTest.cpp
    ../../src/Agent/Context.cpp ${transcript_sources})
target_include_directories(assistant_transcript_test PRIVATE ../../include ../../src/Gui)
target_link_libraries(assistant_transcript_test PRIVATE Qt6::Widgets Qt6::Test)

foreach(scale 1 1.5 2)
    add_test(NAME assistant_transcript_${scale} COMMAND assistant_transcript_test)
    set_tests_properties(assistant_transcript_${scale} PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;QT_SCALE_FACTOR=${scale}")
endforeach()

# 构建已接线的实际聊天页，共用内存钥匙串及实例工具，避免在副本上重复应用交接补丁。
option(ZML_TRANSCRIPT_PAGE_TEST "Run integration tests against the launcher chat page" OFF)
if(ZML_TRANSCRIPT_PAGE_TEST)
    add_subdirectory(../settings-assistant settings)
endif()
