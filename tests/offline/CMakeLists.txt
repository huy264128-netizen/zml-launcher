cmake_minimum_required(VERSION 3.20)
project(zml_offline_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
include(../../cmake/ZmlJni.cmake)
enable_testing()
add_executable(offline_test OfflineTest.cpp
    ../../src/GameInstance/DotMinecraftLaunch.cpp ../../src/GameRunner/InstanceLaunch.cpp
    ../../src/GameInstance/InstanceNodes.cpp
    ../../src/GameInstance/InstanceStorage.cpp
    ../../src/InstallVersion/ForgeInstaller.cpp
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
    ../../src/GameRunner/JniGameRunner.cpp ../../src/GameRunner/OfflineLaunchController.cpp
    ../../include/GameRunner/AbstractGameRunner.hpp ../../include/GameRunner/JvmGameRunner.hpp
    ../../include/GameRunner/JniGameRunner.hpp ../../include/GameRunner/OfflineLaunchController.hpp
    ../../src/Gui/DownloadListWidget.cpp ../../include/Gui/DownloadListWidget.hpp
    ../../src/Gui/DownloadTaskWidget.cpp ../../include/Gui/DownloadTaskWidget.hpp
    ../../src/Gui/InstanceTreeWidget.cpp ../../include/Gui/InstanceTreeWidget.hpp
    ../../src/Gui/InstanceManagementPage.cpp ../../include/Gui/InstanceManagementPage.hpp
    ../../src/Gui/HomePage.cpp ../../src/Gui/MainWindow.cpp ../../src/Gui/TabManager.cpp ../../src/Gui/TopBar.cpp
    ../../include/Gui/HomePage.hpp ../../include/Gui/TopBar.hpp)
target_sources(offline_test PRIVATE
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
target_include_directories(offline_test PRIVATE ../../include)
target_link_libraries(offline_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network Qt6::NetworkAuth Qt6::Widgets Qt6::Test
    Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
zml_enable_jni(offline_test)
get_filename_component(java_real "${Java_JAVA_EXECUTABLE}" REALPATH)
get_filename_component(java_bin "${java_real}" DIRECTORY)
get_filename_component(java_home "${java_bin}" DIRECTORY)
target_compile_definitions(offline_test PRIVATE ZML_AUTH_TESTS ZML_OFFLINE_JAVA="${java_home}"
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
foreach(case modHashIndex microsoftAuthChain autoJavaSelection instanceManagement managementInstallation managedVersions homeLayout nestedTabs instanceTreeDragDrop instanceTreeSelection instanceTreeWidget instanceTreeDialogs instanceNodeEdits instanceFolders invalidInstanceFolders launchInstance accountsAndInstances settingsPersistence controllerLifecycle cancelPreparation preparationErrors
    uiLaunch uiMissingFiles uiInstanceDirectory windowControls jniLaunch)
    add_test(NAME offline_${case} COMMAND offline_test ${case})
    set_tests_properties(offline_${case} PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")
endforeach()
