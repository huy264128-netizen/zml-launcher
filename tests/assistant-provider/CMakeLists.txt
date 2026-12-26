cmake_minimum_required(VERSION 3.20)
project(zml_assistant_provider_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent Gui Network Test)
enable_testing()

# Independent of desktop profiles, system keychain, launchers and live models.
add_library(provider_fixture STATIC
    ../../include/Agent/Agent.hpp ../../include/Agent/ModelFetcher.hpp
    ../../include/Agent/ChatGptAuth.hpp
    ../../src/Agent/Agent.cpp ../../src/Agent/Model.cpp
    ../../src/Agent/ModelFetcher.cpp ../../src/Agent/Stream.cpp
    ../../src/Agent/ChatGptAuth.cpp ../../src/Agent/Context.cpp)
target_include_directories(provider_fixture PUBLIC ../../include)
target_link_libraries(provider_fixture PUBLIC Qt6::Concurrent Qt6::Gui Qt6::Network)
add_executable(provider_test ProviderTest.hpp ProviderTest.cpp)
target_link_libraries(provider_test PRIVATE provider_fixture Qt6::Test)
add_test(NAME provider_protocol COMMAND provider_test)
set_tests_properties(provider_protocol PROPERTIES TIMEOUT 45)

# Use the integrated settings and chat page with an in-memory keychain.
option(ZML_PROVIDER_UI "Run the integration tests using the fake keychain" OFF)
if(ZML_PROVIDER_UI)
    find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets NetworkAuth)
    add_subdirectory(../settings-assistant settings)
    add_executable(provider_ui_test ProviderUiTest.hpp ProviderUiTest.cpp
        ../../include/Gui/AssistantSettingsSection.hpp ../../src/Gui/AssistantSettingsSection.cpp)
    target_link_libraries(provider_ui_test PRIVATE assistant_fixture Qt6::Test)
    # Also exercise real translated buttons if Qt Linguist is installed.
    find_program(PROVIDER_LRELEASE NAMES lrelease6 lrelease-qt6)
    set(provider_ts "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/zml_en.ts")
    if(PROVIDER_LRELEASE AND EXISTS "${provider_ts}")
        set(provider_qm "${CMAKE_CURRENT_BINARY_DIR}/provider_en.qm")
        add_custom_command(OUTPUT "${provider_qm}"
            COMMAND "${PROVIDER_LRELEASE}" -silent -nounfinished "${provider_ts}" -qm "${provider_qm}"
            DEPENDS "${provider_ts}" VERBATIM)
        target_sources(provider_ui_test PRIVATE "${provider_qm}")
        target_compile_definitions(provider_ui_test PRIVATE ZML_PROVIDER_TEST_QM="${provider_qm}")
    endif()
    foreach(scale 1 1.5 2)
        add_test(NAME provider_ui_${scale} COMMAND provider_ui_test)
        set_tests_properties(provider_ui_${scale} PROPERTIES TIMEOUT 60
            ENVIRONMENT "QT_SCALE_FACTOR=${scale}")
    endforeach()
endif()
