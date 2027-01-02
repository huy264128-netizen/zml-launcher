# Only the renderer uses Qt's version-specific private RHI headers. qsb runs
# on the host, including when cross-compiling the static Windows executable.
option(ZML_ENABLE_RHI "Enable accelerated wallpaper if Qt RHI and qsb are available" ON)
function(zml_enable_renderer target consumer)
  if(NOT ZML_ENABLE_RHI)
    message(STATUS "ZML wallpaper: CPU (RHI disabled)")
    return()
  endif()
  find_package(Qt6GuiPrivate QUIET CONFIG)
  find_program(ZML_QSB NAMES qsb qsb6 HINTS
      "${QT_HOST_PATH}/bin" "${QT_HOST_PATH}/lib/qt6/bin" /usr/lib/qt6/bin
      NO_CMAKE_FIND_ROOT_PATH)
  if(NOT TARGET Qt6::GuiPrivate OR NOT ZML_QSB)
    message(STATUS "ZML wallpaper: CPU (missing Qt GuiPrivate or host qsb)")
    return()
  endif()
  execute_process(COMMAND "${ZML_QSB}" --version OUTPUT_VARIABLE version
      ERROR_VARIABLE version RESULT_VARIABLE result)
  string(FIND "${version}" "${Qt6Core_VERSION_MAJOR}.${Qt6Core_VERSION_MINOR}." match)
  if(NOT result EQUAL 0 OR match LESS 0)
    message(STATUS "ZML wallpaper: CPU (qsb must match the target Qt major.minor)")
    return()
  endif()

  set(renderer "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/Render")
  set(output "${CMAKE_CURRENT_BINARY_DIR}/shaders")
  foreach(stage vert frag)
    set(shader "wallpaper.${stage}")
    add_custom_command(OUTPUT "${output}/${shader}.qsb"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${output}"
        COMMAND "${ZML_QSB}" --glsl "150,300 es" --hlsl 50
                -o "${output}/${shader}.qsb" "${renderer}/shaders/${shader}"
        DEPENDS "${renderer}/shaders/${shader}" "${ZML_QSB}" VERBATIM)
    list(APPEND shaders "${output}/${shader}.qsb")
  endforeach()
  qt_add_resources(${target} wallpaper_shaders PREFIX "/render" BASE "${output}" FILES ${shaders})
  add_library(zml_rhi OBJECT "${renderer}/RhiWallpaper.cpp")
  target_link_libraries(zml_rhi PRIVATE Qt6::GuiPrivate Qt6::Widgets)
  target_sources(${target} PRIVATE $<TARGET_OBJECTS:zml_rhi>)
  set_property(SOURCE "${consumer}" "${renderer}/RhiWallpaper.cpp"
      APPEND PROPERTY COMPILE_DEFINITIONS ZML_USE_RHI)
  message(STATUS "ZML wallpaper: RHI + CPU, qsb: ${ZML_QSB}")
endfunction()
