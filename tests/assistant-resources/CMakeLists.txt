cmake_minimum_required(VERSION 3.20)
project(zml_assistant_resource_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Test Widgets)
find_package(LibArchive REQUIRED)
enable_testing()
get_filename_component(root "../.." ABSOLUTE)
set(source "${root}")

# 合入前只在构建目录拼接正式入口。合入后直接使用源码，不再要求 patch 程序。
file(READ "${root}/src/Agent/InstanceCatalog.cpp" catalog)
if(NOT catalog MATCHES "detail::resources::tools")
    if(CMAKE_CURRENT_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        message(FATAL_ERROR "Use a separate build directory for assistant-resources")
    endif()
    find_program(patcher patch REQUIRED)
    set(wiring "${root}/docs/assistant-next-wave/08.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wiring}")
    set(source "${CMAKE_CURRENT_BINARY_DIR}/wired")
    file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${root}"
        "${root}/src/*.cpp" "${root}/src/*.h" "${root}/src/*.hpp" "${root}/src/*.inc"
        "${root}/include/*" "${root}/tests/agent/*" "${root}/tests/assistant-mods/*"
        "${root}/tests/settings-assistant/fakes/*")
    list(APPEND inputs tests/curseforge-updates/Scene.hpp tests/resources/MockApi.hpp
        tests/modupdates/Fixture.hpp tests/offline/CMakeLists.txt tests/offline/OfflineTest.cpp)
    # 先在另一个副本套用补丁，避免每次配置都改写所有公共头的时间戳。
    set(staging "${CMAKE_CURRENT_BINARY_DIR}/patch-input")
    file(STRINGS "${wiring}" changes REGEX "^--- a/")
    list(TRANSFORM changes REPLACE "^--- a/" "")
    foreach(input IN LISTS inputs)
        if(input IN_LIST changes)
            configure_file("${root}/${input}" "${staging}/${input}" COPYONLY)
        else()
            configure_file("${root}/${input}" "${source}/${input}" COPYONLY)
        endif()
    endforeach()
    execute_process(COMMAND "${patcher}" --batch --fuzz=0 -p1 -i "${wiring}"
        WORKING_DIRECTORY "${staging}" COMMAND_ERROR_IS_FATAL ANY)
    foreach(input IN LISTS changes)
        configure_file("${staging}/${input}" "${source}/${input}" COPYONLY)
    endforeach()
endif()

# 与模组专项复用同一正式来源、索引、实例服务、模拟下载器和内存密钥环。
add_subdirectory("${source}/tests/assistant-mods" "${CMAKE_CURRENT_BINARY_DIR}/mods")
add_executable(resource_assistant_test ResourceAssistantTest.cpp
    "${source}/src/Agent/InstanceInventory.cpp"
    "${source}/src/Agent/HistoryAssistant.cpp")
target_link_libraries(resource_assistant_test PRIVATE assistant_mod_support Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_property(TARGET resource_assistant_test APPEND PROPERTY COMPILE_OPTIONS
        -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)
endif()

set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/runtime")
if(UNIX)
    file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()
foreach(scenario IN ITEMS toolContract catalogDependencies catalogValidation
        distributionAndVersion installGuards stagedDownload cancelBackend remoteKinds
        dependencyDrift packManifests localImports worldBoundaries
        archiveScope migrationPreview scopeAndIdentity)
    add_test(NAME resource_assistant_${scenario} COMMAND resource_assistant_test ${scenario})
    set_tests_properties(resource_assistant_${scenario} PROPERTIES TIMEOUT 90
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TMP=${profile}/tmp;TEMP=${profile}/tmp;NO_PROXY=127.0.0.1,localhost;no_proxy=127.0.0.1,localhost;DBUS_SESSION_BUS_ADDRESS=unix:path=${profile}/runtime/no-session;DBUS_SYSTEM_BUS_ADDRESS=unix:path=${profile}/runtime/no-system")
endforeach()

option(ZML_RESOURCE_LAUNCHER "Exercise main() with an isolated Linux profile" OFF)
if(ZML_RESOURCE_LAUNCHER)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The resource entry fixture requires Linux XDG paths")
    endif()
    if(NOT source STREQUAL root)
        # 入口测试在同一个副本构建正式主程序，只有测试进程加入启动回调。
        file(GLOB_RECURSE launcher_inputs CONFIGURE_DEPENDS RELATIVE "${root}"
            "${root}/src/*.java" "${root}/src/*.qrc" "${root}/src/*.png"
            "${root}/src/*.ui" "${root}/cmake/*")
        list(APPEND launcher_inputs CMakeLists.txt LICENSE)
        foreach(input IN LISTS launcher_inputs)
            configure_file("${root}/${input}" "${source}/${input}" COPYONLY)
        endforeach()
        set(delta "${root}/docs/assistant-next-wave/08.ts")
        set(base "${root}/translations/zml_en.ts")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${base}" "${delta}")
        find_program(lconvert NAMES lconvert6 lconvert-qt6 lconvert REQUIRED)
        file(MAKE_DIRECTORY "${source}/translations")
        execute_process(COMMAND "${lconvert}" -i "${base}" "${delta}" -o
            "${staging}/zml_en.ts" COMMAND_ERROR_IS_FATAL ANY)
        configure_file("${staging}/zml_en.ts" "${source}/translations/zml_en.ts" COPYONLY)
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(Qt6Keychain_DIR "${source}/tests/settings-assistant/fakes")
    add_subdirectory("${source}" "${CMAKE_CURRENT_BINARY_DIR}/launcher")
    target_sources(zml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/ResourceEntryTest.cpp")
    target_link_libraries(zml PRIVATE Qt6::Test)
    set_target_properties(zml PROPERTIES OUTPUT_NAME resource_entry_test)
    foreach(lang zh_CN en)
        add_test(NAME resource_entry_${lang} COMMAND Python3::Interpreter -I
            "${CMAKE_CURRENT_SOURCE_DIR}/entry.py" "$<TARGET_FILE:zml>" "${lang}")
        set_tests_properties(resource_entry_${lang} PROPERTIES TIMEOUT 70 LABELS integration)
    endforeach()
endif()
