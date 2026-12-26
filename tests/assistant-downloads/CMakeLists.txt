cmake_minimum_required(VERSION 3.20)
project(zml_assistant_download_tests LANGUAGES CXX)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_CURRENT_BINARY_DIR)
    message(FATAL_ERROR "Use a separate build directory for the assistant download tests")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Test Widgets)
find_package(LibArchive REQUIRED)
enable_testing()
option(ZML_DOWNLOAD_ASSISTANT_ENTRY "Exercise the Linux launcher main() and loopback aria2" OFF)
get_filename_component(root "../.." ABSOLUTE)
set(source "${root}")

# 未合入时只在构建目录接线。合入后不再需要 patch 和单独的翻译增量。
file(READ "${root}/src/Agent/InstanceCatalog.cpp" catalog)
if(NOT catalog MATCHES "detail::downloadTools")
    find_program(patcher patch REQUIRED)
    set(wiring "${root}/docs/assistant-next-wave/09.patch")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wiring}")
    set(source "${CMAKE_CURRENT_BINARY_DIR}/wired")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/patch-input")
    file(GLOB_RECURSE inputs CONFIGURE_DEPENDS RELATIVE "${root}"
        "${root}/src/*.cpp" "${root}/src/*.h" "${root}/src/*.hpp" "${root}/src/*.inc"
        "${root}/include/*" "${root}/tests/*.hpp" "${root}/tests/*.h"
        "${root}/tests/agent/*.cpp" "${root}/tests/assistant-mods/*"
        "${root}/tests/assistant-versions/VersionStub.cpp" "${root}/tests/settings-assistant/fakes/*")
    list(APPEND inputs tests/offline/CMakeLists.txt tests/offline/OfflineTest.cpp)
    file(STRINGS "${wiring}" changed REGEX "^--- a/")
    list(TRANSFORM changed REPLACE "^--- a/" "")
    foreach(file IN LISTS inputs)
        if(file IN_LIST changed)
            configure_file("${root}/${file}" "${stage}/${file}" COPYONLY)
        else()
            configure_file("${root}/${file}" "${source}/${file}" COPYONLY)
        endif()
    endforeach()
    execute_process(COMMAND "${patcher}" --batch --fuzz=0 -p1 -i "${wiring}"
        WORKING_DIRECTORY "${stage}" COMMAND_ERROR_IS_FATAL ANY)
    foreach(file IN LISTS changed)
        configure_file("${stage}/${file}" "${source}/${file}" COPYONLY)
    endforeach()
endif()

# 复用正式实例工具和原测试的内存钥匙串。没有在测试中链接回收提交实现。
add_subdirectory("${source}/tests/assistant-mods" mods)
add_executable(assistant_download_test DownloadAssistantTest.cpp
    "${source}/tests/assistant-mods/InstanceFixture.cpp"
    "${source}/src/Agent/StorageAssistant.cpp"
    "${source}/src/Storage/StorageAudit.cpp" "${source}/src/Storage/StorageFiles.cpp"
    "${source}/src/Storage/StorageReferences.cpp" "${source}/src/Storage/StorageSnapshots.cpp"
    "${source}/src/Download/MirrorRanker.cpp" "${source}/include/Download/MirrorRanker.hpp"
    "${source}/src/Download/AriaManager.cpp" "${source}/include/Download/AriaManager.hpp"
    "${source}/src/Download/AriaInstaller.cpp" "${source}/include/Download/AriaInstaller.hpp")
if(WIN32)
    target_sources(assistant_download_test PRIVATE "${source}/src/Download/win/AriaInstaller.cpp")
else()
    target_sources(assistant_download_test PRIVATE "${source}/src/Download/linux/AriaInstaller.cpp")
endif()
target_include_directories(assistant_download_test PRIVATE "${source}/src" "${source}/tests")
target_link_libraries(assistant_download_test PRIVATE assistant_mod_support Qt6::Test)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(DownloadAssistantTest.cpp "${source}/src/Agent/StorageAssistant.cpp"
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wpedantic;-Wno-missing-field-initializers")
endif()

set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/runtime")
if(UNIX)
    file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()
foreach(case IN ITEMS contract ownership managedInstall pagination errorPrivacy approval reviewDrift
        staleIdentity managerLifetime affinity storageUsage storageLinks storageRestrictions
        storageScope storageCancellation storageDrift mirrorLoopback retryLoopback retryTimeout)
    add_test(NAME assistant_download_${case} COMMAND assistant_download_test ${case})
    set_tests_properties(assistant_download_${case} PROPERTIES TIMEOUT 75
        SKIP_REGULAR_EXPRESSION "SKIP +:.*preinstalled aria2c"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;XDG_STATE_HOME=${profile}/state;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TMP=${profile}/tmp;TEMP=${profile}/tmp;ALL_PROXY=;all_proxy=;http_proxy=;https_proxy=;HTTP_PROXY=;HTTPS_PROXY=;NO_PROXY=127.0.0.1,localhost;no_proxy=127.0.0.1,localhost;DBUS_SESSION_BUS_ADDRESS=unix:path=${profile}/runtime/no-session;DBUS_SYSTEM_BUS_ADDRESS=unix:path=${profile}/runtime/no-system")
endforeach()

if(ZML_DOWNLOAD_ASSISTANT_ENTRY)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "The launcher fixture uses an isolated Linux XDG profile")
    endif()
    if(NOT source STREQUAL root)
        file(GLOB_RECURSE app_inputs CONFIGURE_DEPENDS RELATIVE "${root}"
            "${root}/src/*.java" "${root}/src/*.qrc" "${root}/src/*.png"
            "${root}/src/*.ui" "${root}/cmake/*")
        list(APPEND app_inputs CMakeLists.txt LICENSE
            tests/offline/GameLogTest.cpp tests/offline/OfflineFixture.java
            tests/download/CMakeLists.txt tests/download/BackendTest.cpp tests/download/WidgetTest.cpp
            tests/download/ConsumerTest.cpp
            tests/assistant-entry/CMakeLists.txt tests/assistant-entry/LauncherEntryTest.cpp
            tests/assistant-entry/entry.py)
        if(EXISTS "${root}/assets/zml.png")
            list(APPEND app_inputs assets/zml.png)
        endif()
        foreach(file IN LISTS app_inputs)
            configure_file("${root}/${file}" "${source}/${file}" COPYONLY)
        endforeach()
        find_program(converter NAMES lconvert6 lconvert-qt6 lconvert HINTS /usr/lib/qt6/bin REQUIRED)
        set(base "${root}/translations/zml_en.ts")
        set(delta "${root}/docs/assistant-next-wave/09.ts")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${base}" "${delta}")
        execute_process(COMMAND "${converter}" -i "${base}" "${delta}" -o "${stage}/zml_en.ts"
            COMMAND_ERROR_IS_FATAL ANY)
        configure_file("${stage}/zml_en.ts" "${source}/translations/zml_en.ts" COPYONLY)
    endif()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(Qt6Keychain_DIR "${source}/tests/settings-assistant/fakes")
    add_subdirectory("${source}" launcher)
    target_sources(zml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/DownloadEntryTest.cpp")
    target_include_directories(zml PRIVATE "${source}/src" "${source}/tests")
    target_link_libraries(zml PRIVATE Qt6::Test)
    set_target_properties(zml PROPERTIES OUTPUT_NAME download_entry_test)
    foreach(lang IN ITEMS zh_CN en)
        add_test(NAME assistant_download_entry_${lang} COMMAND Python3::Interpreter -I
            "${CMAKE_CURRENT_SOURCE_DIR}/entry.py" "$<TARGET_FILE:zml>" "${lang}")
        set_tests_properties(assistant_download_entry_${lang} PROPERTIES TIMEOUT 90
            LABELS integration SKIP_RETURN_CODE 77)
    endforeach()
endif()
