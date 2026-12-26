cmake_minimum_required(VERSION 3.20)
project(zml_curseforge_updates LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Widgets Test)
find_package(LibArchive REQUIRED)
enable_testing()

# 复用原有事务与 Modrinth 测试，所有带模拟授权的网络请求只允许访问回环地址。
add_subdirectory(../modupdates modupdates)
target_compile_definitions(update_support PUBLIC ZML_RESOURCE_TESTS)
add_executable(curseforge_source_test ../resources/SourceTest.cpp)
target_link_libraries(curseforge_source_test PRIVATE update_support Qt6::Test)
add_test(NAME curseforge_sources COMMAND curseforge_source_test)
set_tests_properties(curseforge_sources PROPERTIES TIMEOUT 40)

function(register_curseforge_tests name)
    add_executable(${name} ${name}.cpp)
    target_link_libraries(${name} PRIVATE update_support Qt6::Test)
    foreach(case IN LISTS ARGN)
        add_test(NAME cf_${case} COMMAND ${name} ${case})
        set_tests_properties(cf_${case} PROPERTIES TIMEOUT 45
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
    endforeach()
endfunction()

register_curseforge_tests(ModTests sourceAndSettings candidates dependencyTransactionAndUndoDialog
    automaticManifestSelection restrictionsAndStaleMetadata dependenciesAndLocalReuse cancelOutstandingRequest
    confirmationAndSourceIsolation disabledConflictAndTargetIdentity dependencyOnlyAndRetainedConflict
    rollbackAndCancellation modrinthParity)
register_curseforge_tests(PackTests migrationEvidence legacyImportAndAssociation updateAndUndo
    optionalFilesAndDependencyChecks legacyOptionalResources unrecordedConflicts
    packRestrictions collisionsAndRuntime packRollback
    staleAndUnrecorded batchAndManagedDependencies missingFixedProjectAndDisabledResource)

# 只有启用整合包迁移测试时才需要迁移夹具和 Qt6Keychain。
option(ZML_CF_TEST_MIGRATION "Check the CurseForge handoff and the next in-place update" OFF)
if(ZML_CF_TEST_MIGRATION)
    add_subdirectory(../packmigration packmigration)
    target_compile_definitions(migration_support PUBLIC ZML_RESOURCE_TESTS)
    add_executable(MigrationBridge MigrationBridge.cpp ../../src/ModUpdate/CurseForgePack.cpp)
    target_link_libraries(MigrationBridge PRIVATE pack_migration Qt6::Test)
    add_test(NAME cf_migrationRoundTrip COMMAND MigrationBridge)
    set_tests_properties(cf_migrationRoundTrip PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
endif()
