cmake_minimum_required(VERSION 3.20)
project(zml_player_services_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network)
find_package(LibArchive REQUIRED)
enable_testing()

set(update_sources ../../src/Update/LauncherUpdater.cpp ../../include/Update/LauncherUpdater.hpp
    ../../src/Update/ReleasePackage.cpp ../../src/Download/DownloadTask.cpp ../../include/Download/DownloadManager.hpp)
add_executable(update_fixture UpdateFixture.cpp)
add_executable(running_update RunningUpdate.cpp ${update_sources})
target_include_directories(running_update PRIVATE ../../include ../../src/Update)
target_link_libraries(running_update PRIVATE Qt6::Network Qt6::Concurrent LibArchive::LibArchive)
add_dependencies(running_update update_fixture)
add_test(NAME running_update COMMAND running_update)
set_tests_properties(running_update PROPERTIES TIMEOUT 40)
if(WIN32 AND MINGW AND ZML_STATIC_LIBARCHIVE)
    find_package(ZLIB REQUIRED)
    target_compile_definitions(running_update PRIVATE LIBARCHIVE_STATIC NOMINMAX)
    target_link_libraries(running_update PRIVATE ZLIB::ZLIB bcrypt xmllite)
    target_link_options(running_update PRIVATE -static -static-libgcc -static-libstdc++)
endif()
option(ZML_RUNNING_UPDATE_ONLY "Build just the running executable test without Qt Test" OFF)
if(ZML_RUNNING_UPDATE_ONLY)
    return()
endif()

find_package(Qt6 6.9 REQUIRED COMPONENTS Gui NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
function(player_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE ../../include)
    target_link_libraries(${name} PRIVATE Qt6::Widgets Qt6::Network Qt6::Test)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 35
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")
endfunction()

player_test(server_status ServerStatusTest.cpp
    ../../src/AppContext/ServerStatus.cpp ../../include/AppContext/ServerStatus.hpp
    ../../src/AppContext/ServerBookmarks.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Gui/ServerDialog.cpp ../../include/Gui/ServerDialog.hpp)
target_link_libraries(server_status PRIVATE Qt6Keychain::Qt6Keychain)
target_compile_definitions(server_status PRIVATE ZML_SERVER_TESTS)

player_test(player_skin SkinTest.cpp
    ../../src/Account/OAuth.cpp ../../include/Account/OAuth.hpp ../../src/Account/Profile.cpp
    ../../src/Account/SkinService.cpp ../../include/Account/SkinService.hpp)
target_compile_definitions(player_skin PRIVATE ZML_AUTH_TESTS)
target_link_libraries(player_skin PRIVATE Qt6::NetworkAuth Qt6Keychain::Qt6Keychain)

player_test(launcher_update UpdateTest.cpp ${update_sources})
target_compile_definitions(launcher_update PRIVATE ZML_UPDATE_TESTS ZML_RELEASE_VERSION="1.2.0"
    ZML_UPDATE_FIXTURE="$<TARGET_FILE:update_fixture>")
target_link_libraries(launcher_update PRIVATE Qt6::Concurrent LibArchive::LibArchive)
add_dependencies(launcher_update update_fixture)
