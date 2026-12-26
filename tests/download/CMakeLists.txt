cmake_minimum_required(VERSION 3.20)
project(zml_download_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Widgets Network Test)
enable_testing()

add_library(download_backend STATIC
    ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp
    ../../src/Download/AriaManager.cpp ../../include/Download/AriaManager.hpp
    ../../src/Download/AriaInstaller.cpp ../../include/Download/AriaInstaller.hpp)
if(WIN32)
    target_sources(download_backend PRIVATE ../../src/Download/win/AriaInstaller.cpp)
else()
    target_sources(download_backend PRIVATE ../../src/Download/linux/AriaInstaller.cpp)
endif()
target_include_directories(download_backend PUBLIC ../../include)
target_link_libraries(download_backend PUBLIC Qt6::Core Qt6::Network)

add_executable(download_backend_test BackendTest.cpp)
target_link_libraries(download_backend_test PRIVATE download_backend Qt6::Test)
add_test(NAME download_backend COMMAND download_backend_test)
set_tests_properties(download_backend PROPERTIES TIMEOUT 120)

add_library(download_views STATIC
    ../../src/Gui/DownloadCenterWidget.cpp ../../include/Gui/DownloadCenterWidget.hpp
    ../../src/Gui/DownloadListWidget.cpp ../../include/Gui/DownloadListWidget.hpp
    ../../src/Gui/DownloadTaskWidget.cpp ../../include/Gui/DownloadTaskWidget.hpp
    ../../src/Gui/TabManager.cpp ../../src/Gui/MainWindow.cpp
    ../../src/Gui/TopBar.cpp ../../include/Gui/TopBar.hpp)
target_link_libraries(download_views PUBLIC download_backend Qt6::Widgets)
add_executable(download_widget_test WidgetTest.cpp)
target_link_libraries(download_widget_test PRIVATE download_views Qt6::Test)
add_test(NAME download_widget COMMAND download_widget_test)
set(offscreen "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose")
set_tests_properties(download_widget PROPERTIES TIMEOUT 50 ENVIRONMENT "${offscreen}")

# Always exercise the production consumers. The historical patch is already in the tree.
option(ZML_DOWNLOAD_CONSUMERS "Test existing installer, Java, updates and resources" ON)
option(ZML_DOWNLOAD_INTEGRATED "Exercise download cancellation and retry in the source tree" ON)
option(ZML_DOWNLOAD_LONG_TESTS "Exercise real 30 s and 120 s pause deadlines" OFF)
if(ZML_DOWNLOAD_LONG_TESTS OR ZML_DOWNLOAD_WIRING)
    set(ZML_DOWNLOAD_INTEGRATED ON)
endif()
if(NOT ZML_DOWNLOAD_CONSUMERS)
    return()
endif()
find_package(Qt6 6.9 REQUIRED COMPONENTS Concurrent)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(consumers
    src/InstallVersion/GameInstallation.cpp src/InstallVersion/GameInstaller.cpp
    src/JavaRuntime/JavaRuntimeInstaller.cpp src/Update/LauncherUpdater.cpp
    src/ModLibrary/ModInstaller.cpp src/ModLibrary/ResourceInstaller.cpp
    src/ModUpdate/UpdateOperation.cpp)
list(TRANSFORM consumers PREPEND "${root}/")

add_executable(download_consumer_test ConsumerTest.cpp ${consumers}
    ../../src/AppContext/ConfigManager.cpp ../../src/AppContext/JvmScanner.cpp
    ../../src/Account/Profile.cpp
    ../../src/InstallVersion/ForgeInstaller.cpp ../../src/InstallVersion/LegacyLoaders.cpp
    ../../src/InstallVersion/Modpack.cpp ../../include/InstallVersion/GameInstaller.hpp
    ../../src/GameInstance/version.cpp ../../src/GameInstance/VersionLaunch.cpp
    ../../src/JvmArgManager/JvmArgs.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JavaRuntime/JavaPackage.cpp ../../src/JavaRuntime/JavaArchive.cpp
    ../../include/JavaRuntime/JavaRuntimeInstaller.hpp
    ../../src/Update/ReleasePackage.cpp ../../include/Update/LauncherUpdater.hpp
    ../../src/ModLibrary/InstanceResources.cpp ../../src/File/ResourceZip.cpp
    ../../src/ModLibrary/ModProbe.cpp ../../src/Download/DownloadRange.cpp
    ../../src/ModLibrary/ModLibrary.cpp ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/InstanceMods.cpp ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceModManager.cpp ../../src/ModSource/ModrinthSource.cpp
    ../../src/ModUpdate/ModUpdates.cpp ../../src/ModUpdate/PackUpdates.cpp
    ../../src/ModUpdate/Transaction.cpp ../../src/ModUpdate/UpdateHistory.cpp
    ../../src/ModUpdate/UpdatePlan.cpp)
if(WIN32)
    target_sources(download_consumer_test PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(download_consumer_test PRIVATE NOMINMAX _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(download_consumer_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(download_consumer_test PRIVATE
    ../../src/InstallVersion ../../src/ModUpdate ../../src/JavaRuntime ../../src/Update)
target_compile_definitions(download_consumer_test PRIVATE ZML_UPDATE_TESTS ZML_RELEASE_VERSION="1.2.0")
if(ZML_DOWNLOAD_INTEGRATED)
    target_compile_definitions(download_consumer_test PRIVATE ZML_DOWNLOAD_WIRING)
endif()
target_link_libraries(download_consumer_test PRIVATE ZLIB::ZLIB)
target_link_libraries(download_consumer_test PRIVATE download_views Qt6::Concurrent
    Qt6::Test Qt6Keychain::Qt6Keychain LibArchive::LibArchive)
add_test(NAME download_consumers COMMAND download_consumer_test)
set_tests_properties(download_consumers PROPERTIES ENVIRONMENT "${offscreen}")
if(ZML_DOWNLOAD_LONG_TESTS)
    target_compile_definitions(download_consumer_test PRIVATE ZML_DOWNLOAD_LONG_TESTS)
    set_tests_properties(download_consumers PROPERTIES TIMEOUT 210)
else()
    set_tests_properties(download_consumers PROPERTIES TIMEOUT 60)
endif()
