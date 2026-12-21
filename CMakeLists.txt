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

# Shared sources: src/<module>/*.cpp
file(GLOB ZML_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.cpp")

file(GLOB UI_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*/*.ui")

file(GLOB HEADER_FILES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/include/*/*.hpp")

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
  qt_add_executable(zml ${ZML_SOURCES})
  if(WIN32)
    set_target_properties(zml PROPERTIES WIN32_EXECUTABLE TRUE)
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
        LibArchive::LibArchive
        Qt6Keychain::Qt6Keychain)
  option(ZML_STATIC_LIBARCHIVE "Use the static zlib-only LibArchive built by the Windows SDK script" OFF)
  if(ZML_STATIC_LIBARCHIVE)
    # FindLibArchive does not propagate dependencies of a static archive.
    find_package(ZLIB REQUIRED)
    target_compile_definitions(zml PRIVATE LIBARCHIVE_STATIC)
    target_link_libraries(zml PRIVATE ZLIB::ZLIB)
    if(WIN32)
      target_link_libraries(zml PRIVATE bcrypt)
    endif()
  endif()
  if(WIN32 AND MINGW)
    option(ZML_STATIC_MINGW_RUNTIME "Link MinGW runtime libraries statically" ON)
    if(ZML_STATIC_MINGW_RUNTIME)
      target_link_options(zml PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
  endif()
  include(GNUInstallDirs)
  install(TARGETS zml RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
  install(FILES LICENSE DESTINATION "${CMAKE_INSTALL_DATADIR}/zml")
endif()
