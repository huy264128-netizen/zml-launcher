cmake_minimum_required(VERSION 3.20)
project(zml_offline_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
include(../../cmake/ZmlJni.cmake)
enable_testing()
set(game_log_sources
    ../../src/Gui/GameLogParser.cpp
    ../../src/Gui/GameLogWidget.cpp ../../include/Gui/GameLogWidget.hpp)
add_executable(game_log_test GameLogTest.cpp ${game_log_sources})
target_include_directories(game_log_test PRIVATE ../../include)
target_link_libraries(game_log_test PRIVATE Qt6::Widgets Qt6::Test)
add_test(NAME offline_gameLog COMMAND game_log_test)
set_tests_properties(offline_gameLog PROPERTIES TIMEOUT 30
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")
file(GLOB storage_sources CONFIGURE_DEPENDS ../../src/CloudStorage/*.cpp ../../include/CloudStorage/*.hpp)
add_executable(offline_test OfflineTest.cpp ${storage_sources}
    ../../src/AppContext/ServerBookmarks.cpp ../../src/Gui/ServerDialog.cpp ../../include/Gui/ServerDialog.hpp
    ../../src/AppContext/ServerStatus.cpp ../../include/AppContext/ServerStatus.hpp
    ../../src/Account/SkinService.cpp ../../include/Account/SkinService.hpp 
    ../../src/Update/LauncherUpdater.cpp ../../include/Update/LauncherUpdater.hpp
    ../../src/Update/ReleasePackage.cpp 
    ../../src/Gui/LaunchDiagnosticsDialog.cpp ../../include/Gui/LaunchDiagnosticsDialog.hpp
     
     
    ../../src/Gui/JavaRuntimeDialog.cpp ../../include/Gui/JavaRuntimeDialog.hpp
    ../../src/JavaRuntime/JavaRuntimeInstaller.cpp ../../include/JavaRuntime/JavaRuntimeInstaller.hpp
    ../../src/JavaRuntime/JavaPackage.cpp ../../src/JavaRuntime/JavaArchive.cpp
    
    ../../include/Agent/Agent.hpp ../../include/Agent/AssistantSettings.hpp
    ../../include/Agent/ChatGptAuth.hpp ../../include/Agent/ModelFetcher.hpp
    ../../src/Agent/AssistantSettings.cpp ../../src/Agent/Agent.cpp
    ../../src/Agent/ChatGptAuth.cpp ../../src/Agent/ModelFetcher.cpp
    ../../src/Agent/Stream.cpp ../../src/Agent/Context.cpp ../../src/Agent/Model.cpp
    ../../src/Agent/HistoryAssistant.cpp ../../src/Agent/HistoryAssistantState.cpp
    ../../src/Agent/HistoryAssistantSync.cpp
    ../../src/Agent/InstanceCatalog.cpp ../../src/Agent/InstanceTools.cpp
    ../../src/Agent/VersionAssistant.cpp ../../src/Agent/VersionAssistantLocal.cpp
    ../../src/Agent/VersionAssistantSettings.cpp ../../src/Agent/VersionAssistantInstall.cpp
    ../../src/Agent/VersionAssistantCatalog.cpp
    ../../src/Agent/InstanceDiagnostics.cpp ../../src/Agent/InstanceCrashEvidence.cpp
    ../../src/Agent/InstanceAccess.cpp ../../src/Agent/InstanceLogs.cpp
    ../../src/Agent/InstanceInventory.cpp ../../src/Agent/InstanceModTools.cpp
    ../../src/Agent/ResourceAssistant.cpp ../../src/Agent/ResourceAssistantCatalog.cpp
    ../../src/Agent/ResourceAssistantChanges.cpp ../../src/Agent/ResourceAssistantPreviews.cpp
    ../../src/Agent/InstanceActions.cpp ../../src/Agent/InstanceRuntime.cpp
    ../../src/Agent/DownloadAssistant.cpp ../../src/Agent/StorageAssistant.cpp
    ../../src/Agent/ConfigAssistant.cpp ../../src/Agent/ConfigDocument.cpp
    ../../src/Agent/ConfigPlan.cpp ../../src/Agent/ConfigTransaction.cpp
    ../../src/Agent/InstanceFiles.cpp ../../src/Agent/ToolSpec.cpp
     ../../src/Gui/InstanceSyncDialog.cpp
    ../../src/Gui/JvmArgumentsPage.cpp ../../src/Gui/JvmArgumentViews.cpp ../../src/JvmArgManager/JvmProbe.cpp
    ${game_log_sources}
    ../../src/GameInstance/DotMinecraftLaunch.cpp ../../src/GameRunner/InstanceLaunch.cpp
    ../../src/GameInstance/InstanceNodes.cpp
    ../../src/GameInstance/InstanceStorage.cpp
    ../../src/InstallVersion/Modpack.cpp
    ../../src/InstallVersion/PackImport.cpp ../../src/File/ResourceZip.cpp
    ../../src/ModSource/CurseForgeSource.cpp ../../src/Gui/CurseForgeSettings.cpp
    ../../src/InstallVersion/ManagedInstall.cpp ../../include/InstallVersion/ManagedInstall.hpp
    ../../src/InstallVersion/ForgeInstaller.cpp
    ../../src/InstallVersion/LegacyLoaders.cpp
    ../../src/InstallVersion/GameInstaller.cpp ../../src/InstallVersion/GameInstallation.cpp
    ../../include/InstallVersion/GameInstaller.hpp
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/AppContext/JvmScanner.cpp ../../src/Account/Profile.cpp
    ../../src/Account/OAuth.cpp ../../include/Account/OAuth.hpp
    ../../src/GameInstance/instance.cpp ../../src/GameInstance/dotMinecraft.cpp
    ../../src/GameInstance/version.cpp ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgs.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp
    ../../src/GameRunner/AbstractGameRunner.cpp ../../src/GameRunner/JvmGameRunner.cpp
    ../../include/GameRunner/JniProcessGameRunner.hpp
    ../../src/GameRunner/JniProcessGameRunner.cpp
    ../../src/IO/PacketStream.cpp
    ../../src/GameRunner/NativeImageGameRunner.cpp ../../src/GameRunner/NativeImagePlan.cpp
    ../../include/GameRunner/NativeImageGameRunner.hpp ../../include/GameInstance/LaunchMode.hpp
    ../../src/GameRunner/JniGameRunner.cpp ../../src/GameRunner/OfflineLaunchController.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp ../../include/GameRunner/JvmGameRunner.hpp
    ../../include/GameRunner/JniGameRunner.hpp ../../include/GameRunner/OfflineLaunchController.hpp
    ../../src/Gui/DownloadListWidget.cpp ../../include/Gui/DownloadListWidget.hpp
    ../../src/Gui/DownloadTaskWidget.cpp ../../include/Gui/DownloadTaskWidget.hpp
    ../../src/Gui/InstanceTreeWidget.cpp ../../include/Gui/InstanceTreeWidget.hpp
    ../../src/Gui/InstalledModsWidget.cpp ../../include/Gui/InstalledModsWidget.hpp
    ../../src/Gui/InstanceResourcesWidget.cpp ../../include/Gui/InstanceResourcesWidget.hpp
    ../../src/Gui/InstalledModsModel.cpp ../../include/Gui/InstalledModsModel.hpp
    ../../src/Gui/ModDependencyView.cpp ../../include/Gui/ModDependencyView.hpp
    ../../src/Gui/ResourceDownloadPage.cpp ../../include/Gui/ResourceDownloadPage.hpp
    ../../src/ModLibrary/ModInstaller.cpp
    ../../src/ModLibrary/InstanceResources.cpp ../../src/ModLibrary/ResourceInstaller.cpp
    ../../src/Download/DownloadRange.cpp ../../src/ModLibrary/ModProbe.cpp
    ../../src/ModSource/ModResolver.cpp ../../src/ModSource/ModrinthSource.cpp
    ../../src/ModLibrary/InstanceModManager.cpp
    ../../src/Gui/InstanceManagementPage.cpp ../../include/Gui/InstanceManagementPage.hpp
    ../../src/Gui/instance-icons/instance_icons.qrc
    ../../src/Gui/InstanceLifecycleDialog.cpp ../../include/Gui/InstanceLifecycleDialog.hpp
    ../../src/Gui/PackExportDialog.cpp ../../include/Gui/PackExportDialog.hpp
    ../../src/InstallVersion/PackExport.cpp ../../src/InstallVersion/PackExportFiles.cpp
    ../../src/InstallVersion/PackExportModrinth.cpp
    ../../src/Gui/InstanceSnapshotDiff.cpp
    ../../src/GameInstance/InstanceLifecycle.cpp ../../src/GameInstance/InstanceLifecycleFiles.cpp
    ../../src/GameInstance/InstanceLifecyclePrism.cpp
    ../../src/GameInstance/InstanceLifecycleArchive.cpp
    ../../src/GameInstance/InstanceSnapshots.cpp ../../src/GameInstance/InstanceSnapshotSettings.cpp
    ../../src/Gui/RuntimeMonitorWidget.cpp ../../include/Gui/RuntimeMonitorWidget.hpp
    ../../src/GameRunner/RunSessionManager.cpp ../../include/GameRunner/RunSessionManager.hpp
    ../../src/Gui/RunSessionsWidget.cpp ../../include/Gui/RunSessionsWidget.hpp
    ../../src/Gui/HomePage.cpp ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp ../../src/Gui/TopBar.cpp
    ../../include/Gui/HomePage.hpp ../../include/Gui/TopBar.hpp)
file(GLOB mod_update_sources CONFIGURE_DEPENDS ../../src/ModUpdate/*.cpp)
file(GLOB integration_sources CONFIGURE_DEPENDS
    ../../src/GameInstance/InstanceOperations*.cpp
    ../../src/Automation/*.cpp ../../include/Automation/*.hpp
    ../../src/PackMigration/*.cpp ../../include/PackMigration/*.hpp
    ../../src/Storage/*.cpp ../../include/Storage/*.hpp)
target_sources(offline_test PRIVATE ${integration_sources}
    ../../src/Gui/LauncherPages.cpp ../../src/Gui/InstanceManagementTools.cpp
    ../../src/Gui/SettingsPage.cpp ../../include/Gui/SettingsPage.hpp
    ../../src/Gui/LauncherTheme.cpp
    ../../src/Gui/ThemePage.cpp ../../include/Gui/ThemePage.hpp
    ../../src/Gui/GeneralSettingsSection.cpp ../../include/Gui/GeneralSettingsSection.hpp
    ../../src/Gui/JavaSettingsSection.cpp ../../include/Gui/JavaSettingsSection.hpp
    ../../src/Gui/AccountsSettingsSection.cpp ../../include/Gui/AccountsSettingsSection.hpp
    ../../src/Gui/DownloadsSettingsSection.cpp ../../include/Gui/DownloadsSettingsSection.hpp
    ../../src/Gui/MirrorSettingsSection.cpp ../../include/Gui/MirrorSettingsSection.hpp
    ../../src/Download/MirrorRanker.cpp ../../include/Download/MirrorRanker.hpp
    ../../src/Gui/AssistantSettingsSection.cpp ../../include/Gui/AssistantSettingsSection.hpp
    ../../src/Gui/CloudSettingsSection.cpp ../../include/Gui/CloudSettingsSection.hpp
    ../../src/Gui/StorageSettingsSection.cpp ../../include/Gui/StorageSettingsSection.hpp
    ../../src/Gui/UpdatesSettingsSection.cpp ../../include/Gui/UpdatesSettingsSection.hpp
    ../../src/Gui/ChatPage.cpp ../../include/Gui/ChatPage.hpp
    ../../src/Agent/ChatSessions.cpp
    ../../src/Gui/ChatSessionList.cpp ../../include/Gui/ChatSessionList.hpp
    ../../src/Gui/AssistantCard.cpp ../../include/Gui/AssistantCard.hpp
    ../../include/Gui/AssistantTranscript.hpp ../../src/Gui/AssistantTranscript.cpp
    ../../src/Gui/AssistantToolHistory.cpp
    ../../include/Gui/AssistantApprovalMenu.hpp ../../src/Gui/AssistantApprovalMenu.cpp
    ../../src/Gui/DownloadCenterWidget.cpp ../../include/Gui/DownloadCenterWidget.hpp
    ../../src/Gui/InstanceOperationsMenu.cpp
    ../../src/Gui/InstanceAutomationDialog.cpp ../../include/Gui/InstanceAutomationDialog.hpp
     
    ../../src/Gui/PackMigrationDialog.cpp ../../include/Gui/PackMigrationDialog.hpp)
target_sources(offline_test PRIVATE
    ${mod_update_sources} ../../src/Gui/ModUpdatesDialog.cpp ../../include/Gui/ModUpdatesDialog.hpp
    ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceMods.cpp)
if(WIN32)
    target_sources(offline_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(offline_test PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(offline_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_sources(offline_test PRIVATE
    ../../src/Agent/ModAssistant.cpp ../../src/Agent/ModAssistantCatalog.cpp
    ../../src/Agent/ModAssistantImpact.cpp ../../src/Agent/ModAssistantUpdates.cpp)
target_include_directories(offline_test PRIVATE ../../include)
target_link_libraries(offline_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network Qt6::NetworkAuth Qt6::Widgets Qt6::Test
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive ZLIB::ZLIB)
zml_enable_jni(offline_test)
get_filename_component(java_real "${Java_JAVA_EXECUTABLE}" REALPATH)
get_filename_component(java_bin "${java_real}" DIRECTORY)
get_filename_component(java_home "${java_bin}" DIRECTORY)
target_compile_definitions(offline_test PRIVATE ZML_AUTH_TESTS ZML_RESOURCE_TESTS ZML_UPDATE_TESTS ZML_OFFLINE_JAVA="${java_home}"
    ZML_OFFLINE_JAR="${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/classes"
    COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8
        -d "${CMAKE_CURRENT_BINARY_DIR}/classes" "${CMAKE_CURRENT_SOURCE_DIR}/OfflineFixture.java"
    COMMAND "${Java_JAR_EXECUTABLE}" cf "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar"
        -C "${CMAKE_CURRENT_BINARY_DIR}/classes" .
    DEPENDS OfflineFixture.java VERBATIM)
add_custom_target(offline_fixture DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/fixture.jar")
add_dependencies(offline_test offline_fixture)
# 使用和启动器相同的资源路径与 LauncherTranslations，不修改源词表。
find_program(ZML_OFFLINE_LRELEASE NAMES lrelease6 lrelease-qt6 lrelease)
if(ZML_OFFLINE_LRELEASE)
    set(assistant_ts "${CMAKE_CURRENT_SOURCE_DIR}/../../translations/zml_en.ts")
    set(assistant_qm "${CMAKE_CURRENT_BINARY_DIR}/zml_en.qm")
    add_custom_command(OUTPUT "${assistant_qm}"
        COMMAND "${ZML_OFFLINE_LRELEASE}" -nounfinished "${assistant_ts}" -qm "${assistant_qm}"
        DEPENDS "${assistant_ts}" VERBATIM)
    qt_add_resources(offline_test offline_translations PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${assistant_qm}")
    target_compile_definitions(offline_test PRIVATE ZML_OFFLINE_TRANSLATIONS)
endif()
foreach(case integrationInstances integrationStorage integrationDownloads integrationAutomation
    integrationSessions integrationResourceInstall integrationRecovery integrationModProtection
    assistantVersionOptions assistantVersionRuntime assistantVersionJava
    assistantVersionRepair assistantVersionInstall assistantVersionSafety assistantVersionChat
    assistantVersionBound assistantVersionCustomClient assistantVersionClientRace
    assistantVersionInterrupt assistantVersionDrift assistantVersionAssets assistantVersionLoaders
    integrationPinnedMigration integrationPacks integrationSources integrationSettings integrationSettingsDrafts modpackSearch
    resourceStorage resourcePage resourceCards modDependencyCards curseModPage quiltInstall cursePackImport prismImport mmcLaunchRepair modpackImport installedMods modHashIndex microsoftAuthChain javaOverrideSelection autoJavaSelection instanceManagement managementInstallation managedVersions homeLayout runtimeMonitor nestedTabs instanceTreeDragDrop instanceTreeSelection instanceTreeFilters instanceTreeWidget instanceTreeDialogs instanceNodeEdits instanceFolders invalidInstanceFolders launchInstance accountsAndInstances settingsPersistence controllerLifecycle cancelPreparation preparationErrors
    instanceLifecycleUi instanceLifecycleCopyUi instanceSyncUi uiLaunch uiMissingFiles uiInstanceDirectory windowControls jniLaunch serverBookmarks quickPlay launchDiagnostics
    launcherSettings gettingStarted assistantSettings assistantDiagnostics assistantInstances assistantRuntime assistantMods
    assistantSessions assistantWorkflow assistantNavigation assistantTaskResults assistantModrinth assistantResources assistantDownloads
    editJvmArguments settingsFailures instancePrimeRun instanceGraalVM nativeImageModes nativeImageDependencies nativeImageNetty nativeImageNeoForge nativeImageErrors
    playerServices
    javaRuntimeSettings javaRuntimeConsent javaRuntimeLaunch refreshDuringPreparation cancelOnlineLaunch)
    add_test(NAME offline_${case} COMMAND offline_test ${case})
    set_tests_properties(offline_${case} PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")
endforeach()
set_tests_properties(offline_integrationInstances offline_integrationStorage offline_integrationDownloads
    offline_integrationAutomation offline_integrationSessions offline_integrationResourceInstall
    offline_assistantVersionChat
    offline_integrationRecovery offline_integrationModProtection
    offline_integrationPinnedMigration offline_integrationPacks offline_integrationSources
    offline_integrationSettings offline_integrationSettingsDrafts offline_assistantMods offline_assistantSessions
    offline_assistantWorkflow offline_assistantNavigation offline_assistantTaskResults offline_assistantModrinth offline_assistantResources offline_assistantDownloads
    PROPERTIES TIMEOUT 90 LABELS "integration")
set_property(TEST offline_nativeImageErrors offline_nativeImageModes offline_instanceGraalVM APPEND PROPERTY ENVIRONMENT "GRAALVM_HOME=" "JAVA_HOME=")
set_tests_properties(offline_javaRuntimeLaunch PROPERTIES TIMEOUT 120)
option(ZML_TEST_KEYCHAIN "Use an isolated Linux Secret Service for Microsoft account tests" OFF)
if(ZML_TEST_KEYCHAIN)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(GNOME_KEYRING gnome-keyring-daemon REQUIRED)
    find_program(DBUS_RUN_SESSION dbus-run-session REQUIRED)
    add_test(NAME offline_accountKeychain COMMAND Python3::Interpreter
        ${CMAKE_CURRENT_SOURCE_DIR}/keychain.py $<TARGET_FILE:offline_test>)
    set_tests_properties(offline_accountKeychain PROPERTIES TIMEOUT 45)
endif()
add_test(NAME offline_nativeImageRoundTrip COMMAND offline_test nativeImageRoundTrip)
set_tests_properties(offline_nativeImageRoundTrip PROPERTIES TIMEOUT 1050 RUN_SERIAL TRUE
    SKIP_REGULAR_EXPRESSION "SKIP.*ZML_GRAALVM_HOME"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;GRAALVM_HOME=;JAVA_HOME=")
