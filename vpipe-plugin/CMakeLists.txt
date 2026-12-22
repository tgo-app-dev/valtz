# valtz-vpipe -- the vpipe plugin Valtz exchanges data through.
#
# A vpipe plugin like any other: built with the installed SDK's
# vpipe_add_plugin (a dlopen-only MODULE linked to libvpipe, no RPATH:
# it is only ever loaded into a process that already has libvpipe), and
# loaded by the Valtz engine through the session config's `plugins`
# list. The app bundle carries it in Contents/PlugIns (app/macos).
#
# valtz_vpipe_contract is the vocabulary both sides compile
# (include/valtz-vpipe/exchange.h): the plugin and valtz_core's engine.

add_library(valtz_vpipe_contract INTERFACE)
target_include_directories(valtz_vpipe_contract INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/include")

vpipe_add_plugin(valtz-vpipe SOURCES
  src/plugin.cc
  src/beat-buffer.cc
  src/sink-stage.cc
  src/source-stage.cc
  src/tap-stage.cc
  src/depth-map-stage.cc
  src/mirror-pose-stage.cc
  src/mirror-pose.cc
  src/mirror-record.cc
  src/pose-tidy-stage.cc
  src/pose-tidy.cc
  src/clay-stage.cc
  src/clay.cc
  src/clay-mask.mm
  src/scene-cut.cc
  src/frame-fit.cc
  src/shot-detect.cc
  src/camera-motion.cc
  src/shot-stage.cc
  src/summary-stage.cc
  src/tp-transport.cc
  src/far-memory.cc
  src/far-rdma.cc
  src/tp-rdma.cc)
target_include_directories(valtz-vpipe PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(valtz-vpipe PRIVATE valtz_vpipe_contract
  "-framework CoreFoundation" "-framework CoreVideo" "-framework Vision"
  "-framework Foundation")
# The clay's person mask (Vision) is Objective-C++, ARC.
set_source_files_properties(src/clay-mask.mm PROPERTIES
  COMPILE_OPTIONS "-fobjc-arc")
# The clay's arithmetic is a frame's pixels several times over: optimized
# in every build (unoptimized, a 768p frame took 2.4 s).
set_source_files_properties(src/clay.cc PROPERTIES COMPILE_OPTIONS "-O2")
# RDMA's verbs (tp-rdma.cc) WEAKLY: a macOS without librdma loads the
# plugin all the same, and valtz-tp says it has no RDMA.
target_link_options(valtz-vpipe PRIVATE "LINKER:-weak-lrdma")
target_compile_definitions(valtz-vpipe PRIVATE
  VALTZ_VERSION="${PROJECT_VERSION}")
valtz_target_warnings(valtz-vpipe)
