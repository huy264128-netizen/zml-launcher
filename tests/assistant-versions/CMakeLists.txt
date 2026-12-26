cmake_minimum_required(VERSION 3.20)
project(zml_version_entry LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    message(FATAL_ERROR "Use a separate build directory on Linux for the isolated launcher fixture")
endif()
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()

get_filename_component(root "../.." ABSOLUTE)
set(source "${root}")
file(READ "${root}/src/Agent/InstanceCatalog.cpp" catalog)
# 未合入时只在构建目录接线，原工作树及正式翻译表保持不变。
if(NOT catalog MATCHES "detail::versionTools")
    find_program(patcher patch REQUIRED)
    find_program(converter NAMES lconvert6 lconvert-qt6 lconvert HINTS /usr/lib/qt6/bin REQUIRED)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/wired")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/patch-input")
    set(wiring "${root}/docs/assistant-next-wave/07.patch")
    set(delta "${root}/docs/assistant-next-wave/07.ts")
    set(base "${root}/translations/zml_en.ts")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wiring}" "${delta}" "${base}")
    file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${root}"
        "${root}/src/*.cpp" "${root}/src/*.h" "${root}/src/*.hpp" "${root}/src/*.inc"
        "${root}/src/*.java" "${root}/src/*.qrc" "${root}/src/*.png" "${root}/src/*.ui"
        "${root}/include/*" "${root}/cmake/*" "${root}/tests/*.hpp" "${root}/tests/*.h"
        "${root}/tests/offline/*.cpp" "${root}/tests/offline/*.java" "${root}/tests/offline/*.qrc"
        "${root}/tests/assistant-versions/*.cpp" "${root}/tests/settings-assistant/fakes/*")
    list(APPEND inputs CMakeLists.txt LICENSE tests/offline/CMakeLists.txt tests/assistant-mods/CMakeLists.txt
        tests/assistant-mods/InstanceFixture.cpp tests/assistant-mods/ModAssistantTest.cpp tests/agent/InstanceToolTest.cpp)
    foreach(item IN LISTS inputs)
        configure_file("${root}/${item}" "${stage}/${item}" COPYONLY)
    endforeach()
    execute_process(COMMAND "${patcher}" --batch --fuzz=0 -p1 -i "${wiring}"
        WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)
    foreach(item IN LISTS inputs)
        configure_file("${stage}/${item}" "${source}/${item}" COPYONLY)
    endforeach()
    file(MAKE_DIRECTORY "${source}/translations")
    execute_process(COMMAND "${converter}" -i "${base}" "${delta}" -o "${stage}/zml_en.ts"
        COMMAND_ERROR_IS_FATAL ANY)
    configure_file("${stage}/zml_en.ts" "${source}/translations/zml_en.ts" COPYONLY)
endif()

# 使用正式 main()、主题、翻译、设置和页面注册。仅本测试目标添加 Qt 启动回调及内存钥匙串。
set(Qt6Keychain_DIR "${source}/tests/settings-assistant/fakes")
add_subdirectory("${source}" launcher)
target_sources(zml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/VersionEntryTest.cpp")
target_link_libraries(zml PRIVATE Qt6::Test)
set_target_properties(zml PROPERTIES OUTPUT_NAME version_entry_test)
foreach(language zh_CN en)
    add_test(NAME assistant_version_entry_${language} COMMAND Python3::Interpreter -I
        "${CMAKE_CURRENT_SOURCE_DIR}/entry.py" "$<TARGET_FILE:zml>" "${language}")
    set_tests_properties(assistant_version_entry_${language} PROPERTIES TIMEOUT 75 LABELS integration)
endforeach()
