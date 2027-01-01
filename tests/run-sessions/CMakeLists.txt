cmake_minimum_required(VERSION 3.20)
project(zml_run_session_tests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOGEN_PARALLEL 2)
find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets Test)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Java 17 REQUIRED COMPONENTS Development)
include(../../cmake/ZmlJni.cmake)
enable_testing()

# Exercise the real page, controller, installer and worker entry points with a local DownloadManager.
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_library(session_core STATIC)
target_sources(session_core INTERFACE "${root}/src/Gui/instance-icons/instance_icons.qrc")
option(ZML_SESSION_LEGACY "Also build the existing offline GUI suite" OFF)
# The home page includes the instance editor, resource pages and their services.
foreach(module Account Agent AppContext Automation CloudStorage GameInstance GameRunner Gui
               InstallVersion JavaRuntime JvmArgManager ModLibrary ModSource ModUpdate PackMigration Storage Update)
    file(GLOB sources CONFIGURE_DEPENDS "${root}/src/${module}/*.cpp" "${root}/include/${module}/*.hpp")
    list(FILTER sources EXCLUDE REGEX "/JvmtiSnapshot.cpp$")
    target_sources(session_core PRIVATE ${sources})
endforeach()
foreach(unit Download/DownloadTask Download/DownloadManager Download/DownloadRange
             Download/MirrorRanker File/ResourceZip IO/PacketStream)
    foreach(file src/${unit}.cpp include/${unit}.hpp)
        if(EXISTS "${root}/${file}")
            target_sources(session_core PRIVATE "${root}/${file}")
        endif()
    endforeach()
endforeach()
if(WIN32)
    target_sources(session_core PRIVATE ../../src/File/win/HardLink.cpp)
    target_compile_definitions(session_core PUBLIC _WIN32_WINNT=0x0A00 WINVER=0x0A00)
else()
    target_sources(session_core PRIVATE ../../src/File/linux/HardLink.cpp)
endif()
# A changed source list must also rebuild moc when switching the optional regression target on or off.
get_target_property(session_sources session_core SOURCES)
string(SHA256 session_fingerprint "${session_sources}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/session_sources.hpp" CONTENT "// @session_fingerprint@\n" @ONLY)
target_sources(session_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/session_sources.hpp")
target_include_directories(session_core PUBLIC ../../include)
target_link_libraries(session_core PUBLIC Qt6::Core Qt6::Concurrent Qt6::Gui Qt6::Network Qt6::NetworkAuth
    Qt6::Widgets Qt6Keychain::Qt6Keychain LibArchive::LibArchive ZLIB::ZLIB)
target_compile_definitions(session_core PUBLIC ZML_AUTH_TESTS ZML_RESOURCE_TESTS ZML_UPDATE_TESTS)
zml_enable_jni(session_core)
get_filename_component(javac "${Java_JAVAC_EXECUTABLE}" REALPATH)
get_filename_component(bin "${javac}" DIRECTORY)
get_filename_component(jdk "${bin}" DIRECTORY)

function(java_fixture target source)
    set(jar "${CMAKE_CURRENT_BINARY_DIR}/${target}.jar")
    set(classes "${CMAKE_CURRENT_BINARY_DIR}/${target}-classes")
    add_custom_command(OUTPUT "${jar}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${classes}"
        COMMAND "${Java_JAVAC_EXECUTABLE}" --release 8 -Xlint:-options -encoding UTF-8
            -d "${classes}" "${CMAKE_CURRENT_SOURCE_DIR}/${source}"
        COMMAND "${Java_JAR_EXECUTABLE}" cf "${jar}" -C "${classes}" .
        DEPENDS "${source}" VERBATIM)
    add_custom_target(${target}_jar DEPENDS "${jar}")
    add_dependencies(${target} ${target}_jar)
    target_compile_definitions(${target} PRIVATE ZML_OFFLINE_JAVA="${jdk}" ZML_OFFLINE_JAR="${jar}")
    target_link_libraries(${target} PRIVATE session_core Qt6::Test)
endfunction()

add_executable(run_sessions_test RunSessionTest.cpp ../../src/Main/JniHostCli.cpp)
java_fixture(run_sessions_test RunFixture.java)
add_test(NAME run_sessions COMMAND run_sessions_test)
set_tests_properties(run_sessions PROPERTIES TIMEOUT 180
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=;QT_STYLE_OVERRIDE=Fusion")

# The existing harness starts a private Secret Service in a temporary HOME and also checks denial.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(SESSION_DBUS dbus-run-session)
    find_program(SESSION_KEYRING gnome-keyring-daemon)
    find_program(SESSION_PYTHON python3)
    if(SESSION_DBUS AND SESSION_KEYRING AND SESSION_PYTHON)
        add_test(NAME run_session_keychain COMMAND "${SESSION_PYTHON}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../offline/keychain.py" $<TARGET_FILE:run_sessions_test>)
        set_tests_properties(run_session_keychain PROPERTIES TIMEOUT 60)
    endif()
endif()

# Reuse this private build to run existing launch regressions without changing the shared test suite.
if(ZML_SESSION_LEGACY)
    add_executable(session_legacy_test ../offline/OfflineTest.cpp)
    java_fixture(session_legacy_test ../offline/OfflineFixture.java)
    set(legacy_cases
        homeLayout runtimeMonitor nestedTabs launchInstance accountsAndInstances controllerLifecycle
        cancelPreparation preparationErrors uiLaunch uiMissingFiles uiInstanceDirectory windowControls jniLaunch
        quickPlay launchDiagnostics launcherSettings editJvmArguments settingsFailures nativeImageModes
        nativeImageErrors javaRuntimeConsent javaRuntimeLaunch refreshDuringPreparation cancelOnlineLaunch
        autoJavaSelection managementInstallation serverBookmarks instanceManagement instanceTreeSelection
        settingsPersistence javaRuntimeSettings assistantDiagnostics assistantRuntime)
    # The legacy executable does not replace HOME before creating QApplication.
    set(legacy_home "${CMAKE_CURRENT_BINARY_DIR}/legacy-home")
    file(MAKE_DIRECTORY "${legacy_home}/runtime" "${legacy_home}/tmp")
    file(CHMOD "${legacy_home}" "${legacy_home}/runtime" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    set(legacy_env "QT_QPA_PLATFORM=offscreen" "QT_QPA_PLATFORMTHEME=" "QT_STYLE_OVERRIDE=Fusion"
        "HOME=${legacy_home}" "TMPDIR=${legacy_home}/tmp" "XDG_RUNTIME_DIR=${legacy_home}/runtime"
        "XDG_CONFIG_HOME=${legacy_home}/config" "XDG_CACHE_HOME=${legacy_home}/cache"
        "XDG_DATA_HOME=${legacy_home}/data" "DBUS_SESSION_BUS_ADDRESS=unix:path=${legacy_home}/no-bus"
        "ZML_GRAALVM_HOME=" "GRAALVM_HOME=" "ZML_OFFLINE_RUNTIME=${jdk}")
    # Keep a fresh mock DownloadManager per function, as in the original offline project.
    foreach(case IN LISTS legacy_cases)
        add_test(NAME run_session_legacy_${case} COMMAND session_legacy_test ${case})
        set_tests_properties(run_session_legacy_${case} PROPERTIES TIMEOUT 120 ENVIRONMENT "${legacy_env}")
    endforeach()
endif()
