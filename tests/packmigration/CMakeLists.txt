cmake_minimum_required(VERSION 3.20)
project(zml_packmigration_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

add_library(migration_support STATIC
    ../../src/ModUpdate/CurseForgeManifest.cpp
    ../../src/ModUpdate/CurseForgeSession.cpp
    ../../src/ModUpdate/PackUpdates.cpp
    ../../src/ModUpdate/Transaction.cpp
    ../../src/ModUpdate/UpdateHistory.cpp
    ../../src/ModUpdate/UpdateOperation.cpp
    ../../src/ModUpdate/UpdatePlan.cpp
    ../../src/ModSource/ModrinthSource.cpp
    ../../src/ModSource/CurseForgeSource.cpp
    ../../src/Gui/CurseForgeSettings.cpp
    ../../src/ModSource/ModResolver.cpp
    ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceModManager.cpp
    ../../src/GameInstance/InstanceLifecycle.cpp
    ../../src/GameInstance/InstanceLifecycleFiles.cpp
    ../../src/GameInstance/InstanceLifecyclePrism.cpp
    ../../src/GameInstance/InstanceLifecycleArchive.cpp
    ../../src/GameInstance/InstanceSnapshots.cpp
    ../../src/GameInstance/InstanceSnapshotSettings.cpp
    ../../src/GameInstance/instance.cpp
    ../../src/GameInstance/version.cpp
    ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/InstallVersion/Modpack.cpp
    ../../src/InstallVersion/PackImport.cpp
    ../../src/File/ResourceZip.cpp
    ../../src/InstallVersion/ManagedInstall.cpp ../../include/InstallVersion/ManagedInstall.hpp
    ../../src/InstallVersion/GameInstaller.cpp ../../include/InstallVersion/GameInstaller.hpp
    ../../src/InstallVersion/ForgeInstaller.cpp
    ../../src/InstallVersion/LegacyLoaders.cpp
    ../../src/InstallVersion/GameInstallation.cpp
    # AppContext 空账号容器的 RTTI，供 UBSan 检查析构路径。测试不初始化账号服务。
    ../../src/Account/Profile.cpp
    ../../src/AppContext/ConfigManager.cpp
    ../../src/AppContext/JvmScanner.cpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp)
if(WIN32)
  target_sources(migration_support PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(migration_support PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
      _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
  target_sources(migration_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(migration_support PUBLIC ../../include)
target_link_libraries(migration_support PUBLIC Qt6::Core Qt6::Concurrent
    Qt6::Gui Qt6::Network Qt6::Widgets LibArchive::LibArchive Qt6Keychain::Qt6Keychain)
file(GLOB migration_sources CONFIGURE_DEPENDS
    ../../src/PackMigration/*.cpp ../../include/PackMigration/*.hpp)
add_library(pack_migration STATIC ${migration_sources})
target_sources(pack_migration PRIVATE ../../src/Gui/PackMigrationDialog.cpp ../../include/Gui/PackMigrationDialog.hpp)
target_link_libraries(pack_migration PUBLIC migration_support)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(pack_migration PRIVATE -Wall -Wextra -Wpedantic)
endif()
add_executable(packmigration_test MigrationTest.cpp)
target_link_libraries(packmigration_test PRIVATE pack_migration Qt6::Test)
set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/temp" "${profile}/runtime")
if(UNIX)
  file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
endif()
set(test_environment
    "QT_QPA_PLATFORM=offscreen" "QT_QPA_PLATFORMTHEME=" "QT_STYLE_OVERRIDE=Fusion"
    "QT_IM_MODULE=compose" "QT_IM_MODULES=compose" "HOME=${profile}"
    "XDG_CONFIG_HOME=${profile}/config" "XDG_CACHE_HOME=${profile}/cache"
    "XDG_DATA_HOME=${profile}/data" "XDG_RUNTIME_DIR=${profile}/runtime"
    "TMPDIR=${profile}/temp" "TEMP=${profile}/temp" "TMP=${profile}/temp")
foreach(case previewChanges managedInstallAndReuse localDataAndUndo failedTransferAndRetry staleOrLocked
    runtimeFailures occupiedManagedName stoppedInstallAndLateDownload unsupportedAndIncompatible
    preCommitConflict unmanagedSourceAndVanilla destroyDuringDownload invalidBaselineAndArchiveLease
    pathSafetyAndPrivateData undoGuards nextSameRuntimeUpdate resolvedCurseForge resolvedImportOverrides dialogFlow dialogCancellation)
  add_test(NAME migration_${case} COMMAND packmigration_test ${case})
  set_tests_properties(migration_${case} PROPERTIES TIMEOUT 45
      ENVIRONMENT "${test_environment}")
endforeach()
