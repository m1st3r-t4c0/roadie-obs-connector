cmake_minimum_required(VERSION 3.28)
project(roadie-signal VERSION 1.3.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# Use official packages, or the explicitly prepared local host SDK.
set(ROADIE_OBS_SOURCE_DIR "" CACHE PATH "Matching OBS source tree for local host SDK")
if(ROADIE_OBS_SOURCE_DIR)
  include(cmake/HostSdk.cmake)
else()
  find_package(libobs 30 REQUIRED)
  find_package(obs-frontend-api REQUIRED)
endif()
find_package(Qt6 6.5.3 REQUIRED COMPONENTS Widgets)
set(OBS_BROWSER_PANEL_INCLUDE_DIR "" CACHE PATH "Directory containing the matching browser-panel.hpp")
if(NOT EXISTS "${OBS_BROWSER_PANEL_INCLUDE_DIR}/browser-panel.hpp")
  message(FATAL_ERROR "Supply OBS_BROWSER_PANEL_INCLUDE_DIR from the matching obs-browser source/SDK; no substitute ABI declarations are used.")
endif()
set(ROADIE_SIGNAL_ORIGIN "https://dashboard.roadie.gg" CACHE STRING "Trusted Signal origin; use a separate build for local development")
if(NOT ROADIE_SIGNAL_ORIGIN MATCHES "^https://[A-Za-z0-9.-]+(:[0-9]+)?$" AND
   NOT ROADIE_SIGNAL_ORIGIN MATCHES "^http://(localhost|127\\.0\\.0\\.1)(:[0-9]+)?$")
  message(FATAL_ERROR "Signal origin must be an HTTPS origin or a loopback HTTP development origin, without a path.")
endif()
# The optional second dock. Off until the user turns it on from the Tools menu; empty removes it.
set(ROADIE_SIGNAL_STAGING_ORIGIN "https://staging.roadie.gg" CACHE STRING "Trusted staging Signal origin; empty builds without the staging dock")
if(ROADIE_SIGNAL_STAGING_ORIGIN AND
   NOT ROADIE_SIGNAL_STAGING_ORIGIN MATCHES "^https://[A-Za-z0-9.-]+(:[0-9]+)?$" AND
   NOT ROADIE_SIGNAL_STAGING_ORIGIN MATCHES "^http://(localhost|127\\.0\\.0\\.1)(:[0-9]+)?$")
  message(FATAL_ERROR "Staging Signal origin must be empty, an HTTPS origin or a loopback HTTP development origin, without a path.")
endif()
if(ROADIE_SIGNAL_STAGING_ORIGIN STREQUAL ROADIE_SIGNAL_ORIGIN)
  message(FATAL_ERROR "Staging Signal origin must differ from the Signal origin.")
endif()

# 1.0.0 (roadie docs/specs/obs-plugin.md §24): two binaries.
# - roadie-signal, the loader: what OBS loads. Small, libobs only, and almost never changes.
# - roadie-signal-core, the core: the plugin itself, which the loader loads and the streamer can
#   update with one press. The installer's core sits in the plugin's data folder, never beside the
#   loader, so OBS never loads it as a second plugin.
add_library(roadie-signal-core MODULE src/plugin.cpp src/obs-request.cpp src/obs-request.hpp src/versions.cpp src/versions.hpp src/scene-events.cpp src/scene-events.hpp src/signal-dock.cpp src/signal-dock.hpp src/script-gate.hpp src/script-guard.cpp src/script-guard.hpp src/safety.cpp src/safety.hpp src/safety-logic.hpp src/fault-fence.cpp src/fault-fence.hpp src/audio-tap.cpp src/audio-tap.hpp src/stream-health.cpp src/stream-health.hpp src/encoder-frames.hpp src/crash-reports.cpp src/crash-reports.hpp src/crash-compact.hpp src/obs-commands.cpp src/obs-commands.hpp src/obs-layout.cpp src/obs-layout.hpp src/core-update.cpp src/core-update.hpp src/update-key.hpp src/update-verify.cpp src/update-verify.hpp src/media-logic.hpp src/media-reading.hpp src/media-session.cpp src/media-session.hpp src/muffle-logic.hpp src/muffle-filter.cpp src/muffle-filter.hpp)
target_include_directories(roadie-signal-core PRIVATE "${OBS_BROWSER_PANEL_INCLUDE_DIR}")
target_link_libraries(roadie-signal-core PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Widgets)
add_library(roadie-signal MODULE src/loader/loader.cpp)
target_link_libraries(roadie-signal PRIVATE OBS::libobs)
# Two numbers (t4c0, 2026-11-08). The project version is the Roadie connector, the core the dock's
# Update button downloads. The OBS plugin, the loader people install by hand, keeps its own number and
# changes only when a change needs a reinstall.
set(ROADIE_SIGNAL_LOADER_VERSION "1.0.1")
target_compile_definitions(roadie-signal PRIVATE ROADIE_SIGNAL_VERSION="${ROADIE_SIGNAL_LOADER_VERSION}")
target_compile_definitions(roadie-signal-core PRIVATE ROADIE_SIGNAL_VERSION="${PROJECT_VERSION}")
foreach(target roadie-signal roadie-signal-core)
  target_compile_definitions(${target} PRIVATE ROADIE_SIGNAL_ORIGIN="${ROADIE_SIGNAL_ORIGIN}" ROADIE_SIGNAL_STAGING_ORIGIN="${ROADIE_SIGNAL_STAGING_ORIGIN}")
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    # 1.1.5 (#428): every build writes a PDB beside the DLL, so a crash report's frames in our DLLs
    # can be named (release.mjs keeps it with the release; the ZIPs never carry it). /Zi and /DEBUG
    # leave the code as it was: /OPT:REF and /OPT:ICF keep the linker's release defaults, and
    # /PDBALTPATH stores only the PDB's file name in the DLL, never the build machine's path.
    target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/Zi>)
    target_link_options(${target} PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF;/INCREMENTAL:NO;/PDBALTPATH:$<TARGET_PDB_FILE_NAME:${target}>>")
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
      # libobs' public headers use anonymous structs in unions; keep the log about our code.
      target_compile_options(${target} PRIVATE -Wno-gnu-anonymous-struct -Wno-nested-anon-types)
    endif()
  endif()
  set_target_properties(${target} PROPERTIES PREFIX "")
endforeach()
if(WIN32)
  # The update signature is checked with Windows' own crypto (CNG); no library of ours.
  target_link_libraries(roadie-signal-core PRIVATE bcrypt)
  # 1.3.0 (music trivia): Windows' media controls through C++/WinRT, whose headers and WindowsApp
  # import library ship with the Windows SDK. Windows only; the media session is a stub elsewhere.
  target_link_libraries(roadie-signal-core PRIVATE windowsapp)
  install(TARGETS roadie-signal RUNTIME DESTINATION obs-plugins/64bit LIBRARY DESTINATION obs-plugins/64bit)
  install(TARGETS roadie-signal-core RUNTIME DESTINATION data/obs-plugins/roadie-signal/core LIBRARY DESTINATION data/obs-plugins/roadie-signal/core)
elseif(APPLE)
  # OBS on macOS loads <name>.plugin/Contents/MacOS/<name> from
  # ~/Library/Application Support/obs-studio/plugins. libobs, obs-frontend-api
  # and Qt resolve through OBS.app's own Frameworks at load time.
  set_target_properties(roadie-signal PROPERTIES
    BUNDLE TRUE
    BUNDLE_EXTENSION plugin
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "gg.roadie.signal"
    MACOSX_BUNDLE_BUNDLE_NAME "roadie-signal"
    MACOSX_BUNDLE_BUNDLE_VERSION "${ROADIE_SIGNAL_LOADER_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${ROADIE_SIGNAL_LOADER_VERSION}"
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "@executable_path/../Frameworks")
  # quit-crash fix v2 asks AppKit whether a native modal dialog is open. The update signature is
  # checked with macOS's own Security framework.
  target_link_libraries(roadie-signal-core PRIVATE objc "-framework Security" "-framework CoreFoundation")
  # Not yet built on a Mac (CtrlGremlin, Roadie to-do #294): the core is a plain .dylib that the
  # loader finds in the bundle's Resources/core, OBS's data folder for the plugin.
  set_target_properties(roadie-signal-core PROPERTIES SUFFIX ".dylib"
    BUILD_WITH_INSTALL_RPATH TRUE INSTALL_RPATH "@executable_path/../Frameworks")
  add_custom_command(TARGET roadie-signal POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:roadie-signal>/Resources/core"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:roadie-signal-core>" "$<TARGET_BUNDLE_CONTENT_DIR:roadie-signal>/Resources/core/")
  add_dependencies(roadie-signal roadie-signal-core)
  install(TARGETS roadie-signal LIBRARY DESTINATION . BUNDLE DESTINATION .)
else()
  message(FATAL_ERROR "This build layout targets Windows x64 and macOS. Other platforms need a verified packaging path.")
endif()
