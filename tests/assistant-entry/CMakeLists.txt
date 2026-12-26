cmake_minimum_required(VERSION 3.20)
project(zml_assistant_entry_tests LANGUAGES CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The isolated launcher profile in this test uses Linux XDG paths")
endif()
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
enable_testing()

# Build the actual main(), translations and registered pages. Only this test
# project adds a Qt startup callback and substitutes the in-memory secret store.
get_filename_component(Qt6Keychain_DIR "../settings-assistant/fakes" ABSOLUTE)
add_subdirectory(../.. launcher)
target_sources(zml PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/LauncherEntryTest.cpp")
target_link_libraries(zml PRIVATE Qt6::Test)
set_target_properties(zml PROPERTIES OUTPUT_NAME assistant_entry_test)
foreach(lang zh_CN en)
    add_test(NAME assistant_entry_${lang} COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/entry.py" "$<TARGET_FILE:zml>" "${lang}")
    set_tests_properties(assistant_entry_${lang} PROPERTIES TIMEOUT 80 LABELS integration)
    add_test(NAME assistant_guide_${lang} COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/entry.py" "$<TARGET_FILE:zml>" "${lang}" guide)
    set_tests_properties(assistant_guide_${lang} PROPERTIES TIMEOUT 80 LABELS integration)
endforeach()
