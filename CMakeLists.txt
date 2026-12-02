cmake_minimum_required(VERSION 3.20)
set(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SOURCE}/VERSION")
include(cmake/version.cmake)
project(webzy VERSION ${WEBZY_VERSION} LANGUAGES CXX)
configure_file(pkg/appinfo.json.in "${CMAKE_CURRENT_BINARY_DIR}/appinfo.json" @ONLY)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/webzy-version.txt" "${PROJECT_VERSION}\n")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WEBZY_OFFICIAL_RELEASE "Build an official stable release without local Git suffix" OFF)
option(WEBZY_BUILD_TESTS "Build unit tests" ON)
option(WEBZY_SANITIZE "Build with AddressSanitizer + UBSan (desktop debugging)" OFF)

option(WEBZY_TSAN "Build with ThreadSanitizer (desktop debugging)" OFF)
if(WEBZY_SANITIZE AND WEBZY_TSAN)
  message(FATAL_ERROR "AddressSanitizer and ThreadSanitizer cannot be combined")
endif()
if(WEBZY_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
elseif(WEBZY_TSAN)
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

find_package(Threads REQUIRED)

# Platform-independent core: protocol logic, Plex client, UI screens, app. No SDL, no libcurl.
add_library(webzy_core STATIC
  src/net/websocket.cpp src/owp/room_code.cpp src/owp/clock.cpp src/owp/reconcile.cpp src/owp/protocol.cpp src/owp/party.cpp src/owp/matching.cpp src/owp/relay_list.cpp src/watch_together/plex_resolver.cpp src/watch_together/emby_resolver.cpp src/watch_together/controller.cpp src/screens/party_room.cpp
  src/util/json.cpp src/util/log.cpp src/platform/webos_input.cpp src/media/ass_overlay.cpp
  src/plex/parse.cpp src/plex/connectivity.cpp src/plex/plex_tv.cpp src/plex/plex_server.cpp src/plex/plex_server_livetv.cpp src/plex/plex_server_vod.cpp src/plex/livetv_parse.cpp
  src/emby/auth.cpp src/emby/catalog.cpp src/screens/emby_library.cpp src/screens/emby_player.cpp src/screens/emby_account.cpp src/app/app.cpp src/app/storage.cpp src/app/settings.cpp src/app/update.cpp
  src/ui/image_cache.cpp src/ui/widgets.cpp src/ui/options_menu.cpp
  src/screens/common.cpp src/screens/boot_login.cpp src/screens/profile.cpp src/screens/home.cpp src/screens/library.cpp
  src/screens/detail.cpp src/screens/player.cpp src/screens/search.cpp src/screens/live_tv.cpp src/screens/live_player.cpp src/screens/settings.cpp src/screens/update.cpp)
target_include_directories(webzy_core PUBLIC src)
target_compile_definitions(webzy_core PUBLIC WEBZY_BUILD_VERSION="${PROJECT_VERSION}")
target_compile_options(webzy_core PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(webzy_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})

if(WEBZY_BUILD_TESTS)
  enable_testing()
  add_executable(webzy_tests tests/test_main.cpp tests/test_plex.cpp tests/test_livetv.cpp tests/test_owp_protocol.cpp tests/test_websocket.cpp tests/test_party.cpp tests/test_matching.cpp tests/test_plex_resolver.cpp tests/test_app.cpp tests/test_webos_input.cpp)
  target_include_directories(webzy_tests PRIVATE tests)
  target_link_libraries(webzy_tests PRIVATE webzy_core)
  # Upstream conformance tables are vendored in tests/vectors (Apache-2.0, see NOTICE there).
  add_test(NAME webzy_tests COMMAND webzy_tests ${CMAKE_SOURCE_DIR}/tests/vectors)
  add_executable(webzy_party_traces tests/party_trace.cpp)
  target_link_libraries(webzy_party_traces PRIVATE webzy_core)
  option(WEBZY_STRICT_PARTY_TRACES "Require full upstream party conformance in CTest" ON)
  if(WEBZY_STRICT_PARTY_TRACES)
    add_test(NAME webzy_party_traces COMMAND webzy_party_traces ${CMAKE_SOURCE_DIR}/tests/vectors/party.json)
  endif()
  if(NOT WEBZY_TARGET_WEBOS AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(webzy_fontcheck tests/test_system_font.cpp)
    target_include_directories(webzy_fontcheck PRIVATE src)
    target_link_libraries(webzy_fontcheck PRIVATE ${CMAKE_DL_LIBS})
    add_library(webzy_fake_starfish SHARED tests/fake_starfish_firmware.cpp)
    set_target_properties(webzy_fake_starfish PROPERTIES OUTPUT_NAME playerAPIs SOVERSION 1 LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/fake-starfish")
    add_executable(webzy_native_engine_tests tests/test_starfish_engine.cpp tests/fake_packet_demux.cpp src/platform/webos/starfish_engine.cpp)
    target_link_libraries(webzy_native_engine_tests PRIVATE webzy_core ${CMAKE_DL_LIBS})
    target_link_options(webzy_native_engine_tests PRIVATE -Wl,--export-dynamic)
    add_dependencies(webzy_native_engine_tests webzy_fake_starfish)
    add_test(NAME webzy_native_engine_tests COMMAND webzy_native_engine_tests)
    set_tests_properties(webzy_native_engine_tests PROPERTIES ENVIRONMENT "LD_LIBRARY_PATH=${CMAKE_BINARY_DIR}/fake-starfish" TIMEOUT 90)
  endif()
endif()

if(WEBZY_TARGET_WEBOS)
  set(PKG_CONFIG_USE_CMAKE_PREFIX_PATH FALSE)
endif()
find_package(PkgConfig QUIET)

# A dependency only counts as usable when pkg-config found it AND every include directory it names
# exists. A half-installed or half-removed -dev package otherwise makes CMake fail the whole generate
# step ("Imported target includes non-existent path"), even for targets that never use it.
function(webzy_usable prefix out)
  set(ok ${${prefix}_FOUND})
  if(ok)
    foreach(d ${${prefix}_INCLUDE_DIRS})
      if(NOT EXISTS "${d}")
        message(WARNING "${prefix}: pkg-config reports include directory ${d}, which does not exist "
                        "(broken or partly removed -dev package?). Ignoring ${prefix}.")
        set(ok FALSE)
      endif()
    endforeach()
  endif()
  set(${out} ${ok} PARENT_SCOPE)
endfunction()

if(PkgConfig_FOUND)
  pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
  pkg_search_module(GLES2 QUIET IMPORTED_TARGET glesv2 gles2)
  pkg_check_modules(SDL2_TTF QUIET IMPORTED_TARGET SDL2_ttf)
  pkg_check_modules(SDL2_IMAGE QUIET IMPORTED_TARGET SDL2_image)
  if(NOT WEBZY_TARGET_WEBOS)
    pkg_check_modules(LIBCURL QUIET IMPORTED_TARGET libcurl)
    pkg_check_modules(MPV QUIET IMPORTED_TARGET mpv)
    pkg_check_modules(OPENSSL QUIET IMPORTED_TARGET openssl)
  endif()
  webzy_usable(SDL2 SDL2_OK)
  webzy_usable(GLES2 GLES2_OK)
  webzy_usable(SDL2_TTF SDL2_TTF_OK)
  webzy_usable(SDL2_IMAGE SDL2_IMAGE_OK)
  if(NOT WEBZY_TARGET_WEBOS)
    webzy_usable(LIBCURL LIBCURL_OK)
    webzy_usable(MPV MPV_OK)
    webzy_usable(OPENSSL OPENSSL_OK)
  endif()
endif()

# Host-compile the TV updater transport when the existing TLS dependencies are available.
# This is part of conformance, never an actual installer/network invocation.
if(TARGET webzy_native_engine_tests AND LIBCURL_OK AND OPENSSL_OK)
  target_sources(webzy_native_engine_tests PRIVATE src/platform/webos/update_install.cpp)
  target_link_libraries(webzy_native_engine_tests PRIVATE PkgConfig::LIBCURL PkgConfig::OPENSSL)
endif()

# Native builds always use the separately compiled OpenSSL 3 and libcurl, not the SDK TLS ABI.
if(WEBZY_TARGET_WEBOS)
  set(WEBZY_TLS_PREFIX "" CACHE PATH "Private ARM OpenSSL 3 and libcurl prefix")
  foreach(file include/openssl/ssl.h include/curl/curl.h lib/libssl.so.3 lib/libcrypto.so.3 lib/libcurl.so.4)
    if(NOT WEBZY_TLS_PREFIX OR NOT EXISTS "${WEBZY_TLS_PREFIX}/${file}")
      message(FATAL_ERROR "Missing private TLS dependency ${file}. Use scripts/build-webos.sh.")
    endif()
  endforeach()
  add_library(PkgConfig::OPENSSL INTERFACE IMPORTED)
  set_target_properties(PkgConfig::OPENSSL PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${WEBZY_TLS_PREFIX}/include"
    INTERFACE_LINK_LIBRARIES "${WEBZY_TLS_PREFIX}/lib/libssl.so.3;${WEBZY_TLS_PREFIX}/lib/libcrypto.so.3")
  add_library(PkgConfig::LIBCURL INTERFACE IMPORTED)
  set_target_properties(PkgConfig::LIBCURL PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${WEBZY_TLS_PREFIX}/include"
    INTERFACE_LINK_LIBRARIES "${WEBZY_TLS_PREFIX}/lib/libcurl.so.4;PkgConfig::OPENSSL")
  set(LIBCURL_OK TRUE)
  set(OPENSSL_OK TRUE)
endif()

# Relay connectivity check (TLS + WebSocket + protocol). A separate target that needs only OpenSSL:
#   cmake --build build/desktop --target webzy_wscheck
if(NOT WEBZY_TARGET_WEBOS AND OPENSSL_OK)
  add_executable(webzy_wscheck EXCLUDE_FROM_ALL src/tools/wscheck.cpp src/net/socket_transport.cpp)
  target_link_libraries(webzy_wscheck PRIVATE webzy_core PkgConfig::OPENSSL)
endif()

# Read-only Plex media matching diagnostic; no SDL or mpv required.
if(NOT WEBZY_TARGET_WEBOS AND LIBCURL_OK)
  add_executable(webzy_resolvecheck EXCLUDE_FROM_ALL src/tools/resolvecheck.cpp src/net/curl_http.cpp)
  target_link_libraries(webzy_resolvecheck PRIVATE webzy_core PkgConfig::LIBCURL)
endif()

# HTTP range reader test is independent of FFmpeg and SDL.
if(NOT WEBZY_TARGET_WEBOS AND LIBCURL_OK)
  add_executable(webzy_rangecheck EXCLUDE_FROM_ALL src/tools/rangecheck.cpp src/media/http_range.cpp)
  target_include_directories(webzy_rangecheck PRIVATE src)
  target_link_libraries(webzy_rangecheck PRIVATE PkgConfig::LIBCURL)
  add_executable(webzy_hlscheck EXCLUDE_FROM_ALL src/tools/hlscheck.cpp src/media/hls_stream.cpp)
  target_include_directories(webzy_hlscheck PRIVATE src)
  target_link_libraries(webzy_hlscheck PRIVATE PkgConfig::LIBCURL Threads::Threads)
endif()
# Optional desktop FFmpeg test, independent of SDL/mpv.
if(NOT WEBZY_TARGET_WEBOS AND PkgConfig_FOUND)
  pkg_check_modules(AVDEMUX QUIET IMPORTED_TARGET libavformat libavcodec libswresample libavutil)
  webzy_usable(AVDEMUX AVDEMUX_OK)
  if(AVDEMUX_OK AND LIBCURL_OK)
    add_executable(webzy_demuxcheck EXCLUDE_FROM_ALL src/tools/demuxcheck.cpp src/media/packet_demux.cpp src/media/http_range.cpp src/media/hls_stream.cpp)
    target_include_directories(webzy_demuxcheck PRIVATE src)
    target_link_libraries(webzy_demuxcheck PRIVATE PkgConfig::AVDEMUX PkgConfig::LIBCURL)
  endif()
endif()

# Shared SDL application, with firmware SDL on the TV and mpv only on desktop.
if(WEBZY_TARGET_WEBOS)
  foreach(dep SDL2 SDL2_TTF SDL2_IMAGE LIBCURL OPENSSL GLES2)
    if(NOT ${dep}_OK)
      message(FATAL_ERROR "Missing target ${dep}. Run scripts/diag-ndk.sh; see docs/building.md. Do not use host development libraries.")
    endif()
  endforeach()
endif()
  if(SDL2_OK AND SDL2_TTF_OK AND SDL2_IMAGE_OK AND LIBCURL_OK AND (WEBZY_TARGET_WEBOS OR MPV_OK))
    if(WEBZY_BUILD_TESTS AND NOT WEBZY_TARGET_WEBOS)
      add_executable(webzy_unicode_rendercheck EXCLUDE_FROM_ALL tests/test_sdl_unicode.cpp src/platform/sdl_renderer.cpp)
      target_include_directories(webzy_unicode_rendercheck PRIVATE src)
      target_link_libraries(webzy_unicode_rendercheck PRIVATE PkgConfig::SDL2 PkgConfig::SDL2_TTF PkgConfig::SDL2_IMAGE ${CMAKE_DL_LIBS})
    endif()
    add_executable(webzy src/platform/desktop_main.cpp src/platform/sdl_renderer.cpp src/net/curl_http.cpp)
    add_custom_target(webzy_build_id ALL
      COMMAND ${CMAKE_COMMAND} "-DBASE=${PROJECT_VERSION}" "-DRELEASE=${WEBZY_OFFICIAL_RELEASE}"
        "-DSOURCE=${CMAKE_SOURCE_DIR}" "-DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/webzy_build_id.h"
        -P ${CMAKE_SOURCE_DIR}/cmake/build-id.cmake
      BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/webzy_build_id.h VERBATIM)
    add_dependencies(webzy webzy_build_id)
    target_include_directories(webzy PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
    add_custom_command(TARGET webzy POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_SOURCE_DIR}/pkg/webzy.png $<TARGET_FILE_DIR:webzy>/largeIcon.png)
    target_link_libraries(webzy PRIVATE webzy_core PkgConfig::SDL2 PkgConfig::SDL2_TTF PkgConfig::SDL2_IMAGE PkgConfig::LIBCURL)
    if(OPENSSL_OK)
      target_sources(webzy PRIVATE src/net/socket_transport.cpp)
      target_compile_definitions(webzy PRIVATE WEBZY_HAVE_OWP_SOCKET)
      target_link_libraries(webzy PRIVATE PkgConfig::OPENSSL)
    endif()
    if(NOT WEBZY_TARGET_WEBOS AND OPENSSL_OK AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
      target_sources(webzy PRIVATE src/platform/desktop_update.cpp)
      target_compile_definitions(webzy PRIVATE WEBZY_DESKTOP_UPDATER)
    endif()
    if(WEBZY_TARGET_WEBOS)
      target_compile_definitions(webzy PRIVATE WEBZY_WEBOS)
      target_sources(webzy PRIVATE src/platform/webos/starfish_preflight.cpp src/platform/webos/feed_probe.cpp src/platform/webos/update_install.cpp)
      set(WEBZY_DEMUX_PREFIX "" CACHE PATH "Required locally-built ARM FFmpeg prefix")
      if(NOT WEBZY_DEMUX_PREFIX)
        message(FATAL_ERROR "TV playback requires ARM FFmpeg; use scripts/build-webos.sh")
      endif()
      foreach(lib avformat avcodec swresample avutil)
        if(NOT EXISTS "${WEBZY_DEMUX_PREFIX}/lib/lib${lib}.a")
          message(FATAL_ERROR "Missing ARM FFmpeg library ${lib}; run scripts/build-ffmpeg-webos.sh")
        endif()
        target_link_libraries(webzy PRIVATE "${WEBZY_DEMUX_PREFIX}/lib/lib${lib}.a")
      endforeach()
      target_sources(webzy PRIVATE src/media/packet_demux.cpp src/media/http_range.cpp src/media/hls_stream.cpp src/platform/webos/starfish_engine.cpp)
      target_include_directories(webzy PRIVATE "${WEBZY_DEMUX_PREFIX}/include")
      target_compile_definitions(webzy PRIVATE WEBZY_HAVE_DEMUX)
      target_link_options(webzy PRIVATE -Wl,--export-dynamic)
      target_link_libraries(webzy PRIVATE m atomic)

      target_link_libraries(webzy PRIVATE ${CMAKE_DL_LIBS})
      target_link_libraries(webzy PRIVATE PkgConfig::GLES2)
      # Keep compiler runtime independent of the firmware's libstdc++ version.
      target_link_options(webzy PRIVATE -static-libstdc++ -static-libgcc "-Wl,--disable-new-dtags" "-Wl,-rpath-link,${WEBZY_TLS_PREFIX}/lib")
      set_target_properties(webzy PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "$ORIGIN/lib")
    elseif(MPV_OK)
      target_sources(webzy PRIVATE src/platform/mpv_engine.cpp)
      target_compile_definitions(webzy PRIVATE WEBZY_HAVE_MPV)
      target_link_libraries(webzy PRIVATE PkgConfig::MPV)
    endif()
  else()
    message(WARNING "Desktop app not built. Usable: SDL2=${SDL2_OK} SDL2_ttf=${SDL2_TTF_OK} SDL2_image=${SDL2_IMAGE_OK} libcurl=${LIBCURL_OK} mpv=${MPV_OK}.\n"
                    "  sudo apt install --reinstall libsdl2-dev libsdl2-ttf-dev libsdl2-image-dev libcurl4-openssl-dev libmpv-dev fonts-dejavu-core")
  endif()
