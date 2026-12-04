# Configure resources separately for each executable, sharing the project version.
function(webzy_configure_windows_resource output internal_name description)
  foreach(component MAJOR MINOR PATCH)
    if(PROJECT_VERSION_${component} GREATER 65535)
      message(FATAL_ERROR "Windows VERSIONINFO components must fit in 16 bits: ${PROJECT_VERSION}")
    endif()
  endforeach()
  set(WEBZY_WINDOWS_ICON "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../pkg/webzy.ico")
  # Use an absolute forward-slash path (works with GNU and LLVM windres).
  get_filename_component(WEBZY_WINDOWS_ICON "${WEBZY_WINDOWS_ICON}" ABSOLUTE)
  set(WEBZY_WINDOWS_INTERNAL_NAME "${internal_name}")
  set(WEBZY_WINDOWS_DESCRIPTION "${description}")
  configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../pkg/windows-version.rc.in" "${output}" @ONLY)
endfunction()

function(webzy_add_windows_resource target description)
  set(resource "${CMAKE_CURRENT_BINARY_DIR}/${target}-version.rc")
  webzy_configure_windows_resource("${resource}" "${target}" "${description}")
  # Windres does not reliably emit dependencies for external ICON data.
  set_property(SOURCE "${resource}" APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../pkg/webzy.ico")
  target_sources(${target} PRIVATE "${resource}")
endfunction()
