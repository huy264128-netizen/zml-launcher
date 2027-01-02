cmake_minimum_required(VERSION 3.20)

project(zml LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.9 REQUIRED COMPONENTS Core Concurrent Gui Network NetworkAuth Widgets)
find_package(Qt6Keychain CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(ZLIB REQUIRED)

# Shared sources: src/<module>/*.cpp
file(GLOB ZML_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.cpp")

file(GLOB UI_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.ui")

file(GLOB HEADER_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*/*.hpp")

list(REMOVE_ITEM ZML_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/Render/RhiWallpaper.cpp")
list(APPEND ZML_SOURCES ${UI_FILES} ${HEADER_FILES})

# Add sources from the current platform's directory.
if(WIN32)
  file(GLOB PLATFORM_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*/win/*.cpp")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  file(GLOB PLATFORM_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*/linux/*.cpp")
else()
  message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()
list(APPEND ZML_SOURCES ${PLATFORM_SOURCES})

# Keep configuration usable while the source tree is still being created.
if(ZML_SOURCES)
  qt_add_executable(zml ${ZML_SOURCES} src/Gui/instance-icons/instance_icons.qrc)
  include(cmake/ZmlRenderer.cmake)
  zml_enable_renderer(zml src/Gui/MainWindow.cpp)
  set(ZML_GOOGLE_OAUTH_JSON "$ENV{ZML_GOOGLE_OAUTH_JSON}" CACHE FILEPATH "Google desktop OAuth client JSON to embed in zml")
  if(ZML_GOOGLE_OAUTH_JSON)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ZML_GOOGLE_OAUTH_JSON}")
    file(READ "${ZML_GOOGLE_OAUTH_JSON}" google_json)
    foreach(field client_id client_secret)
      string(JSON value ERROR_VARIABLE error GET "${google_json}" installed "${field}")
      if(error OR NOT value MATCHES "^[A-Za-z0-9._-]+$")
        message(FATAL_ERROR "Invalid Google desktop OAuth ${field}")
      endif()
      set(google_${field} "${value}")
    endforeach()
    set(google_resource "${CMAKE_CURRENT_BINARY_DIR}/google-desktop.json")
    file(CONFIGURE OUTPUT "${google_resource}" CONTENT
      [[{"client_id":"@google_client_id@","client_secret":"@google_client_secret@"}]] @ONLY)
    file(CHMOD "${google_resource}" PERMISSIONS OWNER_READ OWNER_WRITE)
    qt_add_resources(zml google_oauth PREFIX "/oauth"
      BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${google_resource}")
  endif()
  qt_add_resources(zml launcher_icon PREFIX "/" FILES assets/zml.png)
  qt_add_resources(zml material_buttons PREFIX "/" FILES assets/material-buttons.qss)
  # 只编译登记过的三件套，外部 ZIP 和示例截图不进入资源表。
  set(zml_theme_ids
      zml.cloud-white zml.apricot-paper zml.material-mint
      zml.midnight-oled zml.arctic-frost zml.neon-cyber
      zml.meadow-blocks zml.amber-terminal zml.sakura-notes)
  set(theme_files)
  foreach(id IN LISTS zml_theme_ids)
    foreach(part theme.qss logo.png theme.json)
      list(APPEND theme_files "${CMAKE_CURRENT_SOURCE_DIR}/assets/themes/${id}/${part}")
    endforeach()
  endforeach()
  qt_add_resources(zml launcher_themes PREFIX "/themes"
      BASE "${CMAKE_CURRENT_SOURCE_DIR}/assets/themes" FILES ${theme_files})
  set(ZML_EN_TS "${CMAKE_CURRENT_SOURCE_DIR}/translations/zml_en.ts")
  if(CMAKE_CROSSCOMPILING)
    # The static Windows SDK has Qt Base but no target LinguistTools package.
    find_program(ZML_LRELEASE NAMES lrelease6 lrelease
        HINTS "${QT_HOST_PATH}/bin" "${QT_HOST_PATH}/lib/qt6/bin" /usr/lib/qt6/bin
        REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(ZML_EN_QM "${CMAKE_CURRENT_BINARY_DIR}/zml_en.qm")
    add_custom_command(OUTPUT "${ZML_EN_QM}"
        COMMAND "${ZML_LRELEASE}" -nounfinished "${ZML_EN_TS}" -qm "${ZML_EN_QM}"
        DEPENDS "${ZML_EN_TS}" VERBATIM)
    qt_add_resources(zml translations PREFIX "/i18n"
        BASE "${CMAKE_CURRENT_BINARY_DIR}" FILES "${ZML_EN_QM}")
  else()
    find_package(Qt6 6.9 REQUIRED COMPONENTS LinguistTools)
    # Always extract both platforms and the private headers, including inline views.
    file(GLOB ZML_TRANSLATION_SOURCES CONFIGURE_DEPENDS
        "src/*/*.hpp" "src/*/linux/*.cpp" "src/*/win/*.cpp")
    qt_add_translations(TARGETS zml SOURCE_TARGETS zml
        TS_FILES "${ZML_EN_TS}" SOURCES ${ZML_TRANSLATION_SOURCES}
        RESOURCE_PREFIX "/i18n"
        LUPDATE_OPTIONS -source-language zh_CN -locations none -no-obsolete
        LRELEASE_OPTIONS -nounfinished)
  endif()
  set(ZML_RELEASE_VERSION "0.0.0" CACHE STRING "Stable version without v, or 0.0.0 for development builds")
  if(NOT ZML_RELEASE_VERSION MATCHES "^(0|[1-9][0-9]*)[.](0|[1-9][0-9]*)[.](0|[1-9][0-9]*)$")
    message(FATAL_ERROR "ZML_RELEASE_VERSION must be a numeric major.minor.patch version")
  elseif(CMAKE_MATCH_1 GREATER 999999999 OR CMAKE_MATCH_2 GREATER 999999999 OR CMAKE_MATCH_3 GREATER 999999999)
    message(FATAL_ERROR "Each ZML_RELEASE_VERSION component may have up to nine digits")
  endif()
  set_property(SOURCE src/Update/LauncherUpdater.cpp APPEND PROPERTY COMPILE_DEFINITIONS
        "ZML_RELEASE_VERSION=\"${ZML_RELEASE_VERSION}\"")
  # Only publish the version marker after a successful link, so reconfiguring alone
  # cannot label an old executable with a new version during a package-only run.
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/zml-version.pending" CONTENT "${ZML_RELEASE_VERSION}\n")
  add_custom_command(TARGET zml POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_BINARY_DIR}/zml-version.pending"
              "$<TARGET_FILE_DIR:zml>/zml-version.txt" VERBATIM)
  if(WIN32)
    set_target_properties(zml PROPERTIES WIN32_EXECUTABLE TRUE)
    set(ZML_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/zml-icon.rc")
    file(CONFIGURE OUTPUT "${ZML_ICON_RC}"
        CONTENT "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/assets/zml.ico\"\n")
    set_source_files_properties("${ZML_ICON_RC}" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/zml.ico")
    target_sources(zml PRIVATE "${ZML_ICON_RC}")
    target_compile_definitions(zml PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    if(MSVC)
      target_compile_options(zml PRIVATE /utf-8 /permissive- /Zc:__cplusplus)
    endif()
  endif()
  include(cmake/ZmlJni.cmake)
  zml_enable_jni(zml)
  # Keep automoc up to date when headers are added through the glob.
  set_property(TARGET zml APPEND PROPERTY AUTOGEN_TARGET_DEPENDS ${HEADER_FILES})
  target_include_directories(zml PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_link_libraries(zml PRIVATE
        Qt6::Core
        Qt6::Concurrent
        Qt6::Gui
        Qt6::Network
        Qt6::NetworkAuth
        Qt6::Widgets
        LibArchive::LibArchive ZLIB::ZLIB
        Qt6Keychain::Qt6Keychain)
  option(ZML_STATIC_LIBARCHIVE "Use the static zlib-only LibArchive built by the Windows SDK script" OFF)
  if(ZML_STATIC_LIBARCHIVE)
    # FindLibArchive does not propagate dependencies of a static archive.
    target_compile_definitions(zml PRIVATE LIBARCHIVE_STATIC)
    if(WIN32)
      # Static LibArchive's writer table can also reference the system XmlLite API.
      target_link_libraries(zml PRIVATE bcrypt xmllite)
    endif()
  endif()
  if(WIN32 AND MINGW)
    option(ZML_STATIC_MINGW_RUNTIME "Link MinGW runtime libraries statically" ON)
    if(ZML_STATIC_MINGW_RUNTIME)
      target_link_options(zml PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
  endif()
  include(GNUInstallDirs)
  include(cmake/ZmlSandbox.cmake)
  install(TARGETS zml RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES assets/zml.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
  endif()
  install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/zml")
  install(FILES include/MaoTL/LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/zml" RENAME MaoTL-LICENSE)
endif()
