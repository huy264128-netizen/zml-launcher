cmake_minimum_required(VERSION 3.20)
project(zml_assistant_diagnostics LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
enable_testing()
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network Widgets Test)

# 不使用用户的设置、密钥服务或启动会话。接线测试另用现有的模拟设置服务。
option(ZML_DIAGNOSTICS_INTEGRATED "Test the integrated ChatPage using the in-memory keychain" OFF)
if(ZML_DIAGNOSTICS_INTEGRATED)
  # 子目录也注册了 CTest 项目，默认构建必须同时生成这些测试程序。
  add_subdirectory(../settings-assistant assistant)
  set(support assistant_fixture)
  add_executable(crash_chat_test ChatDiagnosisTest.cpp)
  target_link_libraries(crash_chat_test PRIVATE assistant_fixture Qt6::Test)
  add_test(NAME crash_chat_test COMMAND crash_chat_test)
  set_tests_properties(crash_chat_test PROPERTIES TIMEOUT 45
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
else()
  set(support diagnostics_support)
  add_library(diagnostics_support STATIC
    ../../src/Agent/InstanceAccess.cpp ../../src/Agent/InstanceLogs.cpp
    ../../src/Agent/InstanceDiagnostics.cpp ../../src/Agent/InstanceCrashEvidence.cpp
    ../../src/Gui/GameLogParser.cpp
    ../../src/Agent/ToolSpec.cpp ../../src/Agent/Agent.cpp ../../include/Agent/Agent.hpp
    ../../src/Agent/ChatGptAuth.cpp ../../include/Agent/ChatGptAuth.hpp
    ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp ../../src/Agent/Stream.cpp)
  if(WIN32)
    target_sources(diagnostics_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(diagnostics_support PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
      _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  else()
    target_sources(diagnostics_support PRIVATE ../../src/File/linux/HardLink.cpp)
  endif()
  target_include_directories(diagnostics_support PUBLIC ../../include)
  target_link_libraries(diagnostics_support PUBLIC Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network)
endif()

add_executable(crash_diagnostics_test CrashDiagnosticsTest.cpp)
target_link_libraries(crash_diagnostics_test PRIVATE ${support} Qt6::Test)
add_test(NAME crash_diagnostics_test COMMAND crash_diagnostics_test)
set_tests_properties(crash_diagnostics_test PROPERTIES TIMEOUT 40)
