cmake_minimum_required(VERSION 3.20)
project(zml_assistant_history_tests LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "Use an out-of-source Linux build for the isolated launcher tests")
endif()
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()
get_filename_component(root "../.." ABSOLUTE)
set(source "${root}")

# 接线前只在构建目录生成已接入 10 的副本。合入后沿用生产代码和英文总表。
file(READ "${root}/src/Agent/InstanceActions.cpp" actions)
if(NOT actions MATCHES "maintenance::bind")
    find_program(patch_tool patch REQUIRED)
    find_program(converter NAMES lconvert6 lconvert-qt6 lconvert HINTS /usr/lib/qt6/bin REQUIRED)
    set(source "${CMAKE_CURRENT_BINARY_DIR}/wired")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/stage")
    set(patch "${root}/docs/assistant-next-wave/10.patch")
    set(delta "${root}/docs/assistant-next-wave/10.ts")
    set(base "${root}/translations/zml_en.ts")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${patch}" "${delta}" "${base}")
    file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${root}"
        "${root}/src/*.cpp" "${root}/src/*.hpp" "${root}/src/*.inc" "${root}/src/*.h"
        "${root}/src/*.java" "${root}/src/*.qrc" "${root}/src/*.png"
        "${root}/src/*.ui" "${root}/include/*" "${root}/cmake/*"
        "${root}/tests/settings-assistant/fakes/*")
    file(STRINGS "${patch}" shared REGEX "^--- a/")
    list(TRANSFORM shared REPLACE "^--- a/" "")
    list(APPEND inputs CMakeLists.txt LICENSE assets/zml.png ${shared})
    list(REMOVE_DUPLICATES inputs)
    foreach(path IN LISTS inputs)
        if(path IN_LIST shared)
            configure_file("${root}/${path}" "${stage}/${path}" COPYONLY)
        else()
            configure_file("${root}/${path}" "${source}/${path}" COPYONLY)
        endif()
    endforeach()
    execute_process(COMMAND "${patch_tool}" --batch --fuzz=0 -p1 -i "${patch}"
        WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)
    foreach(path IN LISTS shared)
        configure_file("${stage}/${path}" "${source}/${path}" COPYONLY)
    endforeach()
    execute_process(COMMAND "${converter}" -i "${base}" "${delta}" -o "${stage}/zml_en.ts"
        COMMAND_ERROR_IS_FATAL ANY)
    configure_file("${stage}/zml_en.ts" "${source}/translations/zml_en.ts" COPYONLY)
endif()
set(Qt6Keychain_DIR "${source}/tests/settings-assistant/fakes")
add_subdirectory("${source}" launcher)
target_sources(zml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/HistoryEntryTest.cpp")
target_link_libraries(zml PRIVATE Qt6::Test)
set_target_properties(zml PROPERTIES OUTPUT_NAME assistant_history_entry_test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(SOURCE "${source}/src/Agent/HistoryAssistant.cpp"
        "${source}/src/Agent/HistoryAssistantState.cpp" "${source}/src/Agent/HistoryAssistantSync.cpp"
        TARGET_DIRECTORY zml APPEND PROPERTY COMPILE_OPTIONS
        -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
endif()

function(history_test scenario language)
    set(name "assistant_history_${scenario}_${language}")
    add_test(NAME "${name}" COMMAND Python3::Interpreter -I "${CMAKE_CURRENT_SOURCE_DIR}/entry.py"
        "$<TARGET_FILE:zml>" "${language}" "${scenario}")
    set_tests_properties("${name}" PROPERTIES TIMEOUT 90 LABELS integration)
endfunction()
foreach(lang zh_CN en)
    history_test(launcher "${lang}")
endforeach()
foreach(scenario contract versionChanges backupScope configurationRestore fullRestore
        worldRestore archivedWorld unsafeHistory rollback syncRoundTrip syncStale syncConflict
        syncCancel modTrust syncFailure syncRollback manualReservation
        baselineOnly multipleHeads bindingIdentity detachedOwner statusLifetime)
    history_test("${scenario}" zh_CN)
endforeach()
