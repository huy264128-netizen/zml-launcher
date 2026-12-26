cmake_minimum_required(VERSION 3.20)
project(zml_mod_dependency_audit_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Widgets Test)
find_package(LibArchive REQUIRED)
enable_testing()

add_executable(mod_dependency_audit_test ModDependencyAuditTest.cpp
    ../../src/Gui/InstalledModsWidget.cpp ../../include/Gui/InstalledModsWidget.hpp
    ../../src/Gui/InstalledModsModel.cpp ../../include/Gui/InstalledModsModel.hpp
    ../../src/ModLibrary/ModMetadata.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceModManager.cpp)
if(WIN32)
    target_sources(mod_dependency_audit_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(mod_dependency_audit_test PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(mod_dependency_audit_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(mod_dependency_audit_test PRIVATE ../../include)
target_link_libraries(mod_dependency_audit_test PRIVATE
    Qt6::Core Qt6::Concurrent Qt6::Widgets Qt6::Test LibArchive::LibArchive)
foreach(case idsAndChains cyclesAndDuplicates batchProjection unknownMetadata
        versionsAndConflicts platformRecords staleAndCancelled
        widgetBatch widgetUninstall iconManifests widgetJarIcons widgetCards widgetCheckBox widgetStale widgetLocks
        widgetToggle widgetSwitch widgetPartialFailure widgetPlatform
        widgetSharedLink widgetContextMenu branchedProviders longChain
        widgetReadOnlyActions definiteBeforeUnknown)
    add_test(NAME dependency_${case} COMMAND mod_dependency_audit_test ${case})
    set_tests_properties(dependency_${case} PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endforeach()
