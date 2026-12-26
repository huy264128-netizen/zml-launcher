cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(zml_agent_task_tests LANGUAGES CXX)
    enable_testing()
    find_package(Qt6 6.9 REQUIRED COMPONENTS Core Network Gui Concurrent Test)
    add_library(task_agent_support STATIC
        ../../include/Agent/Agent.hpp ../../src/Agent/Agent.cpp
        ../../include/Agent/ChatGptAuth.hpp ../../src/Agent/ChatGptAuth.cpp
        ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp ../../src/Agent/Stream.cpp)
    set_target_properties(task_agent_support PROPERTIES AUTOMOC ON)
    target_compile_features(task_agent_support PUBLIC cxx_std_23)
    target_include_directories(task_agent_support PUBLIC ../../include)
    target_link_libraries(task_agent_support PUBLIC Qt6::Core Qt6::Gui Qt6::Concurrent Qt6::Network)
else()
    add_library(task_agent_support ALIAS assistant_test_support)
endif()

set(CMAKE_AUTOMOC ON)
add_executable(task_store_test TaskStoreTest.cpp)
target_compile_features(task_store_test PRIVATE cxx_std_23)
target_include_directories(task_store_test PRIVATE ../../include)
target_link_libraries(task_store_test PRIVATE Qt6::Test)
add_test(NAME task_store_test COMMAND task_store_test)
add_executable(agent_task_test AgentTaskTest.cpp ../../src/Agent/ToolSpec.cpp)
target_link_libraries(agent_task_test PRIVATE task_agent_support Qt6::Test)
add_test(NAME agent_task_test COMMAND agent_task_test)
set_tests_properties(task_store_test agent_task_test PROPERTIES TIMEOUT 60)

if(TARGET instance_test_support)
    # 与启动器使用相同的聊天入口和后台采样别名。
    add_executable(task_chat_test TaskChatTest.cpp)
    target_link_libraries(task_chat_test PRIVATE instance_test_support Qt6::Test)
    add_test(NAME task_chat_test COMMAND task_chat_test)
    set_tests_properties(task_chat_test PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endif()
