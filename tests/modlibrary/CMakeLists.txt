cmake_minimum_required(VERSION 3.20)
project(zml_modlibrary_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
enable_testing()
add_executable(modlibrary_test ModLibraryTest.cpp ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModHashIndex.cpp)
if(WIN32)
  target_sources(modlibrary_test PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(modlibrary_test PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  if(MINGW)
    target_link_options(modlibrary_test PRIVATE -static)
  endif()
else()
  target_sources(modlibrary_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(modlibrary_test PRIVATE ../../include)
target_link_libraries(modlibrary_test PRIVATE Qt6::Core Qt6::Concurrent)
add_test(NAME modlibrary_test COMMAND modlibrary_test)

set(CMAKE_AUTOMOC ON)
add_executable(modinstall_test ModInstallTest.cpp
    ../../include/Download/DownloadManager.hpp
    ../../src/Download/DownloadTask.cpp
    ../../src/ModLibrary/ModInstaller.cpp
    ../../src/ModLibrary/InstanceModManager.cpp
    ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModHashIndex.cpp
    ../../src/ModLibrary/ModMetadata.cpp
    ../../src/ModLibrary/InstanceMods.cpp
    ../../src/Download/DownloadRange.cpp ../../src/ModLibrary/ModProbe.cpp
    ../../src/ModSource/ModResolver.cpp
    ../../src/ModSource/ModrinthSource.cpp)
if(WIN32)
  target_sources(modinstall_test PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(modinstall_test PRIVATE _WIN32_WINNT=0x0A00 WINVER=0x0A00)
  if(MINGW)
    target_link_options(modinstall_test PRIVATE -static)
  endif()
else()
  target_sources(modinstall_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(modinstall_test PRIVATE ../../include)
target_link_libraries(modinstall_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Network LibArchive::LibArchive ZLIB::ZLIB)
add_test(NAME modinstall_test COMMAND modinstall_test)
set_tests_properties(modinstall_test PROPERTIES TIMEOUT 40)
