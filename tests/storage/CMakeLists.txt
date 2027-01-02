cmake_minimum_required(VERSION 3.20)
project(zml_storage_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
option(ZML_STORAGE_SMOKE_ONLY "Build the console file-system smoke test without Qt Test" OFF)
option(ZML_STATIC_LIBARCHIVE "Use the static zlib-only Windows SDK libarchive" OFF)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Widgets)
find_package(LibArchive REQUIRED)
enable_testing()

add_executable(storage_test
  ../../include/Storage/StorageAudit.hpp
  ../../src/Storage/StorageAudit.cpp
  ../../src/Storage/StorageFiles.cpp
  ../../src/Storage/StorageReferences.cpp
  ../../src/Storage/StorageSnapshots.cpp
  ../../src/Storage/StorageReclaim.cpp
  ../../src/ModLibrary/InstanceMods.cpp
  ../../src/ModLibrary/ModMetadata.cpp)
if(ZML_STORAGE_SMOKE_ONLY)
  target_sources(storage_test PRIVATE StorageSmoke.cpp)
else()
  find_package(Qt6 6.9 REQUIRED COMPONENTS Test)
  target_link_libraries(storage_test PRIVATE Qt6::Test)
  target_sources(storage_test PRIVATE StorageTest.cpp
    ../../src/ModLibrary/ModLibrary.cpp
    ../../src/ModLibrary/ModHashIndex.cpp
    # 用现有生产实现创建历史，避免仅测试手写的快照样本。
    ../../src/GameInstance/InstanceLifecycle.cpp
    ../../src/GameInstance/InstanceLifecycleFiles.cpp
    ../../src/GameInstance/InstanceLifecyclePrism.cpp ../../src/GameInstance/version.cpp
    ../../src/JvmArgManager/JvmArgParser.cpp ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/GameInstance/InstanceLifecycleArchive.cpp
    ../../src/GameInstance/InstanceSnapshots.cpp
    ../../src/GameInstance/InstanceSnapshotSettings.cpp)
endif()
if(WIN32)
  target_sources(storage_test PRIVATE ../../src/File/win/HardLink.cpp)
  target_compile_definitions(storage_test PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
    _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
  target_sources(storage_test PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_include_directories(storage_test PRIVATE ../../include)
target_link_libraries(storage_test PRIVATE Qt6::Core Qt6::Concurrent Qt6::Widgets
  LibArchive::LibArchive)
if(ZML_STATIC_LIBARCHIVE)
  find_package(ZLIB REQUIRED)
  target_compile_definitions(storage_test PRIVATE LIBARCHIVE_STATIC)
  target_link_libraries(storage_test PRIVATE ZLIB::ZLIB)
  if(WIN32)
    target_link_libraries(storage_test PRIVATE bcrypt xmllite)
  endif()
endif()
if(MINGW)
  target_link_options(storage_test PRIVATE -static -static-libgcc -static-libstdc++)
endif()

option(ZML_STORAGE_WITH_INSTANCE_OPERATIONS "Also test instance trash and restore operations" OFF)
if(ZML_STORAGE_WITH_INSTANCE_OPERATIONS AND NOT ZML_STORAGE_SMOKE_ONLY)
  # 子项目同时注册了 CTest 项，启用联测时默认构建这些测试程序。
  add_subdirectory(../instance-operations "${CMAKE_CURRENT_BINARY_DIR}/operations")
  target_link_libraries(storage_test PRIVATE operations_support)
  add_dependencies(storage_test instance_operations_lock)
  target_compile_definitions(storage_test PRIVATE ZML_STORAGE_WITH_INSTANCE_OPERATIONS
    ZML_STORAGE_LOCK_HELPER="$<TARGET_FILE:instance_operations_lock>")
endif()

add_test(NAME storage_test COMMAND storage_test)
set(profile "${CMAKE_CURRENT_BINARY_DIR}/test-profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/config" "${profile}/runtime")
file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
set_tests_properties(storage_test PROPERTIES TIMEOUT 120 ENVIRONMENT
  "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_CACHE_HOME=${profile}/cache;XDG_DATA_HOME=${profile}/data;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TEMP=${profile}/tmp;TMP=${profile}/tmp")
