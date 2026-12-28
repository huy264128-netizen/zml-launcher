cmake_minimum_required(VERSION 3.20)
project(zml_settings_page_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOGEN_PARALLEL 1)
find_package(Qt6 6.9 REQUIRED COMPONENTS Widgets Test)
enable_testing()

add_executable(settings_page_test SettingsPageTest.cpp
    ../../src/Gui/LauncherStyle.cpp
    ../../include/Gui/SettingsPage.hpp ../../src/Gui/SettingsPage.cpp
    ../../include/Gui/TopBar.hpp ../../src/Gui/TopBar.cpp
    ../../src/Gui/TabManager.cpp ../../src/Gui/MainWindow.cpp)
target_include_directories(settings_page_test PRIVATE ../../include)
target_link_libraries(settings_page_test PRIVATE Qt6::Widgets Qt6::Test)
qt_add_resources(settings_page_test material_buttons PREFIX "/" BASE ../..
    FILES ../../assets/material-buttons.qss)

foreach(scale 1 1.5 2)
    add_test(NAME settings_page_${scale} COMMAND settings_page_test)
    set_tests_properties(settings_page_${scale} PROPERTIES TIMEOUT 45
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_SCALE_FACTOR=${scale}")
endforeach()
