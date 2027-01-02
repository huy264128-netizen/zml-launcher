cmake_minimum_required(VERSION 3.20)
project(zml_modupdate_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Widgets Test)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
enable_testing()

file(GLOB update_sources CONFIGURE_DEPENDS ../../src/ModUpdate/*.cpp)
add_library(update_support STATIC ${update_sources}
    ../../src/Gui/ModUpdatesDialog.cpp ../../include/Gui/ModUpdatesDialog.hpp
    ../../src/ModSource/ModrinthSource.cpp ../../src/ModSource/CurseForgeSource.cpp
    ../../src/InstallVersion/PackImport.cpp ../../src/File/ResourceZip.cpp
    ../../src/Gui/CurseForgeSettings.cpp
    ../../src/InstallVersion/Modpack.cpp
    ../../src/GameInstance/version.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/ModLibrary/ModProbe.cpp ../../src/Download/DownloadRange.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceModManager.cpp)
if(WIN32)
    target_sources(update_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(update_support PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(update_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(update_support PUBLIC ../../include)
target_link_libraries(update_support PRIVATE ZLIB::ZLIB)
target_link_libraries(update_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Gui
    Qt6::Network Qt6::Widgets LibArchive::LibArchive)
add_executable(modupdate_test UpdatesTest.cpp)
target_link_libraries(modupdate_test PRIVATE update_support Qt6::Test)
foreach(case candidateSelection sourceIntegrity serviceFailures constraints disabledAndUnknown
    manifestConstraints manifestMismatch bulkRollbackAndUndo historyReplacement indexFailure instanceIdentity staleRuntimeAndSource
    staleAndCancelled pausedCancellation digestAndIdentity localPack unsafePaths dialogMods dialogPacks)
    add_test(NAME update_${case} COMMAND modupdate_test ${case})
    # Keep headless tests independent of desktop input method services and their DBus state.
    set_tests_properties(update_${case} PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endforeach()
