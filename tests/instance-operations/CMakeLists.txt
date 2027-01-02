cmake_minimum_required(VERSION 3.20)
project(zml_instance_operations LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
enable_testing()

file(GLOB operations CONFIGURE_DEPENDS ../../src/GameInstance/InstanceOperations*.cpp
    ../../src/Gui/InstanceOperations*.cpp)
add_library(operations_support STATIC ${operations}
    ../../src/Gui/InstanceTreeWidget.cpp ../../include/Gui/InstanceTreeWidget.hpp
    ../../src/GameInstance/InstanceLifecycle.cpp ../../src/GameInstance/InstanceLifecycleFiles.cpp
    ../../src/GameInstance/InstanceLifecyclePrism.cpp
    ../../src/GameInstance/InstanceLifecycleArchive.cpp ../../src/GameInstance/InstanceSnapshots.cpp
    ../../src/GameInstance/InstanceSnapshotSettings.cpp
    ../../src/GameInstance/InstanceNodes.cpp ../../src/GameInstance/InstanceStorage.cpp
    ../../src/GameInstance/dotMinecraft.cpp ../../src/GameInstance/instance.cpp
    ../../src/GameInstance/version.cpp ../../src/GameInstance/VersionLaunch.cpp
    ../../src/AppContext/AppContext.cpp ../../src/AppContext/ConfigManager.cpp
    ../../src/Account/Profile.cpp
    ../../src/Agent/AssistantSettings.cpp ../../include/Agent/AssistantSettings.hpp
    ../../src/Agent/Model.cpp
    ../../src/CloudStorage/StorageManager.cpp ../../include/CloudStorage/StorageManager.hpp
    ../../src/CloudStorage/StorageAccount.cpp ../../src/CloudStorage/StorageCapabilities.cpp
    ../../src/CloudStorage/StorageOAuth.cpp ../../src/CloudStorage/StorageProbe.cpp
    ../../src/CloudStorage/S3List.cpp
    ../../src/JvmArgManager/JvmArgConfig.cpp ../../src/JvmArgManager/JvmArgParser.cpp
    ../../src/JvmArgManager/JvmArgs.cpp
    ../../src/ModLibrary/ModHashIndex.cpp ../../src/ModLibrary/InstanceMods.cpp
    ../../src/ModLibrary/ModMetadata.cpp)
if(WIN32)
    target_sources(operations_support PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(operations_support PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(operations_support PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
target_compile_definitions(operations_support PUBLIC ZML_INSTANCE_OPERATIONS_TESTS)
target_include_directories(operations_support PUBLIC ../../include)
target_link_libraries(operations_support PUBLIC Qt6::Core Qt6::Concurrent Qt6::Network
    Qt6::NetworkAuth Qt6::Widgets Qt6Keychain::Qt6Keychain LibArchive::LibArchive)

add_executable(instance_operations_test InstanceOperationsTest.cpp)
add_executable(instance_operations_lock HoldLock.cpp)
target_link_libraries(instance_operations_lock PRIVATE operations_support)
add_dependencies(instance_operations_test instance_operations_lock)
target_compile_definitions(instance_operations_test PRIVATE
    ZML_INSTANCE_LOCK_HELPER="$<TARGET_FILE:instance_operations_lock>")
target_link_libraries(instance_operations_test PRIVATE operations_support Qt6::Test)
option(ZML_TEST_STORAGE_AUDIT "Verify trash references with the storage audit module" OFF)
if(ZML_TEST_STORAGE_AUDIT)
    target_sources(instance_operations_test PRIVATE
        ../../src/Storage/StorageAudit.cpp ../../src/Storage/StorageFiles.cpp
        ../../src/Storage/StorageReferences.cpp ../../src/Storage/StorageSnapshots.cpp
        ../../src/Storage/StorageReclaim.cpp)
    target_compile_definitions(instance_operations_test PRIVATE ZML_TEST_STORAGE_AUDIT)
endif()
add_test(NAME instance_operations COMMAND instance_operations_test)
set(profile "${CMAKE_CURRENT_BINARY_DIR}/profile")
file(MAKE_DIRECTORY "${profile}/tmp" "${profile}/config" "${profile}/runtime")
file(CHMOD "${profile}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
set_tests_properties(instance_operations PROPERTIES TIMEOUT 90
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion;QT_IM_MODULE=compose;QT_IM_MODULES=compose;HOME=${profile};XDG_CONFIG_HOME=${profile}/config;XDG_DATA_HOME=${profile}/data;XDG_CACHE_HOME=${profile}/cache;XDG_RUNTIME_DIR=${profile}/runtime;TMPDIR=${profile}/tmp;TEMP=${profile}/tmp;TMP=${profile}/tmp")
