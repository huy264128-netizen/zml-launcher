cmake_minimum_required(VERSION 3.20)
project(zml_packexport_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network Test Widgets)
find_package(LibArchive REQUIRED)
enable_testing()

add_library(packexport_support STATIC
    ../../src/InstallVersion/PackExport.cpp
    ../../src/InstallVersion/PackExportFiles.cpp
    ../../src/InstallVersion/PackExportModrinth.cpp
    ../../src/Gui/PackExportDialog.cpp ../../include/Gui/PackExportDialog.hpp
    ../../src/InstallVersion/PackImport.cpp ../../src/InstallVersion/Modpack.cpp
    ../../src/File/ResourceZip.cpp
    ../../src/ModSource/CurseForgeSource.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(packexport_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(packexport_support PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(packexport_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(packexport_support PUBLIC ../../include ../../src/InstallVersion)
target_compile_definitions(packexport_support PUBLIC ZML_PACK_EXPORT_TESTS)
target_link_libraries(packexport_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Network
    Qt6::Widgets LibArchive::LibArchive)

foreach(target PackExportTest PackExportDialogTest)
    add_executable(${target} ${target}.cpp)
    target_link_libraries(${target} PRIVATE packexport_support Qt6::Test)
    set(profile "${CMAKE_CURRENT_BINARY_DIR}/${target}-profile")
    file(MAKE_DIRECTORY "${profile}/tmp")
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES TIMEOUT 90 ENVIRONMENT
        "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;TMPDIR=${profile}/tmp")
endforeach()
