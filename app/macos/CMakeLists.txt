# Valtz.app -- the SwiftUI front end.
#
# Built by CMake (Ninja or Xcode generator) as a MACOSX_BUNDLE. Swift
# talks to the core only through ValtzBridge (Swift/C++ interop).
#
# Dev builds run in place and find libvpipe through the absolute build
# RPATH CMake records. A distributable bundle -- libvpipe (and Sparkle,
# optionally LGPL FFmpeg) in Contents/Frameworks, `valtzctl` in
# Contents/Helpers, rpaths rewritten, everything signed -- is made from
# it by bundle-app.sh: the `valtz-dist` target (top-level CMakeLists.txt)
# runs it ad hoc, a release with a Developer ID.

set(VALTZ_BUNDLE_ID "com.tgous.valtz" CACHE STRING "Valtz bundle id")

# CFBundleVersion is VALTZ_APP_BUILD, the source tree's commit count (the
# top-level CMakeLists.txt): the number the core stamps into its files too.

# Sparkle auto-update. Optional, and off unless a framework is supplied:
# a 15 MB binary dependency only a published build needs, so
# fetch-sparkle.sh gets it out of tree and this points at it. Without it
# the app builds and runs and never offers an update.
set(VALTZ_SPARKLE_DIR "" CACHE PATH
    "Directory containing Sparkle.framework (see fetch-sparkle.sh)")
# The feed: an asset of the LATEST GitHub release, so publishing a release
# is what moves it.
set(VALTZ_APP_FEED_URL
    "https://github.com/tgo-app-dev/valtz/releases/latest/download/appcast.xml"
    CACHE STRING "Sparkle appcast URL")
# The public half of Valtz's OWN EdDSA pair -- not vpipe's: one app's
# key leaking or rotating leaves the other's updates alone. Its private
# half is in the release Mac's keychain under the account "valtz"
# (`generate_keys --account valtz`), never in this tree; the release
# reads the public half from there, passes it in, and refuses one that
# disagrees with this. Empty until that key is made, and then auto-update
# is LEFT OUT: an updater that cannot verify an update installs none.
set(VALTZ_APP_ED_PUBKEY "" CACHE STRING
    "Sparkle EdDSA public key: Valtz's own (generate_keys --account valtz)")
set(VALTZ_SPARKLE OFF CACHE INTERNAL "Sparkle built in")
if(VALTZ_SPARKLE_DIR)
  if(NOT EXISTS "${VALTZ_SPARKLE_DIR}/Sparkle.framework")
    message(FATAL_ERROR
      "VALTZ_SPARKLE_DIR=${VALTZ_SPARKLE_DIR} has no Sparkle.framework. "
      "Run app/macos/fetch-sparkle.sh and pass the directory it prints.")
  endif()
  if(VALTZ_APP_ED_PUBKEY)
    set(VALTZ_SPARKLE ON CACHE INTERNAL "Sparkle built in")
    message(STATUS "valtz: auto-update     Sparkle from ${VALTZ_SPARKLE_DIR}")
  else()
    message(WARNING
      "VALTZ_SPARKLE_DIR is set but VALTZ_APP_ED_PUBKEY is empty: auto-"
      "update is left out, since Sparkle verifies every update against "
      "that key. Pass -DVALTZ_APP_ED_PUBKEY=<the public half of "
      "`generate_keys --account valtz`>.")
  endif()
else()
  message(STATUS "valtz: auto-update     off (no VALTZ_SPARKLE_DIR)")
endif()

set(VALTZ_APP_SOURCES
  Sources/ValtzApp.swift
  Sources/Snapshot/AppDelegate+Snapshot.swift
  Sources/Snapshot/FakeDrag.swift
  Sources/Snapshot/Script+Agent.swift
  Sources/Snapshot/Script+Assets.swift
  Sources/Snapshot/Script+Scene3D.swift
  Sources/Snapshot/Script+Atlas.swift
  Sources/Snapshot/Script+Layers.swift
  Sources/Snapshot/Script+Looks.swift
  Sources/Snapshot/Script+Planner.swift
  Sources/Snapshot/Script+Prompt.swift
  Sources/Snapshot/Script+Settings.swift
  Sources/Snapshot/Script+Setup.swift
  Sources/Snapshot/Script+Summary.swift
  Sources/Snapshot/Script+Tasks.swift
  Sources/Snapshot/Script+Timeline.swift
  Sources/Snapshot/Script+Windows.swift
  Sources/Snapshot/ValtzApp+Snapshot.swift
  Sources/Core/CoreService.swift
  Sources/Core/Updater.swift
  Sources/Core/EditorWindows.swift
  Sources/Core/FileHistory.swift
  Sources/Core/Fleet.swift
  Sources/Core/Server.swift
  Sources/Core/MachineMonitor.swift
  Sources/Core/MarkupDTO.swift
  Sources/Core/SettingsDTO.swift
  Sources/Core/L10n.swift
  Sources/Core/DTO.swift
  Sources/AppModel.swift
  Sources/Model/AppModel+Adjustments.swift
  Sources/Model/AppModel+Anonymous.swift
  Sources/Model/AppModel+Bookmarks.swift
  Sources/Model/AppModel+VideoPlan.swift
  Sources/Model/AppModel+Document.swift
  Sources/Model/AppModel+Events.swift
  Sources/Model/AppModel+Generation.swift
  Sources/Model/AppModel+Keyframes.swift
  Sources/Model/AppModel+Layers.swift
  Sources/Model/AppModel+Machine.swift
  Sources/Model/AppModel+Memory.swift
  Sources/Model/AppModel+Projects.swift
  Sources/Model/AppModel+Scene3D.swift
  Sources/Model/AppModel+SceneTimeline.swift
  Sources/Model/AppModel+References.swift
  Sources/Model/AppModel+Stage.swift
  Sources/Model/AppModel+StagedMedia.swift
  Sources/Model/AppModel+TitleBar.swift
  Sources/Model/AppModel+Tuning.swift
  Sources/Model/AppModelTypes.swift
  Sources/Views/RootView.swift
  Sources/Views/CapabilitiesView.swift
  Sources/Views/HelperView.swift
  Sources/Views/UpscalingView.swift
  Sources/Views/TemporalResamplingView.swift
  Sources/Views/StorageView.swift
  Sources/Views/StorageLocations.swift
  Sources/Views/SettingsView.swift
  Sources/Views/SettingsNavigation.swift
  Sources/Views/SettingsMarks.swift
  Sources/Views/TitleBar.swift
  Sources/Views/VideoEncodingRows.swift
  Sources/Views/AppKitPopover.swift
  Sources/Views/ColorPanelPlacer.swift
  Sources/Views/ShortcutHints.swift
  Sources/Views/Onboarding.swift
  Sources/Views/Tour.swift
  Sources/Views/FleetView.swift
  Sources/Views/ServerView.swift
  Sources/Views/FleetPolicyViews.swift
  Sources/Views/FleetServing.swift
  Sources/Views/PermissionsView.swift
  Sources/Views/ExperimentalView.swift
  Sources/Views/InspectorView.swift
  Sources/Views/CanvasSize.swift
  Sources/Views/CompositionInfo.swift
  Sources/Views/SceneObjectInfo.swift
  Sources/Views/AudioTrackChooser.swift
  Sources/Views/TilePlayer.swift
  Sources/Views/GenShelf.swift
  Sources/Views/AtlasTitleBar.swift
  Sources/Views/AtlasCards.swift
  Sources/Views/ProjectOutput.swift
  Sources/Views/AssetsSection.swift
  Sources/Views/AtlasView.swift
  Sources/Views/AtlasGenerate.swift
  Sources/Views/AtlasPlacement.swift
  Sources/Views/ProjectFile.swift
  Sources/Views/TitleBarZoom.swift
  Sources/Views/AtlasPlayback.swift
  Sources/Views/DroppedMedia.swift
  Sources/Views/MemoryPopover.swift
  Sources/Views/FleetPopover.swift
  Sources/Views/StatusBar.swift
  Sources/Views/MarkupBar.swift
  Sources/Views/PromptBar.swift
  Sources/Views/LogView.swift
  Sources/Views/TrainerModel.swift
  Sources/Views/TrainerView.swift
  Sources/Views/TrainerTitleBar.swift
  Sources/Simple/SimpleView.swift
  Sources/Simple/ComposerStack.swift
  Sources/Simple/CropTrim.swift
  Sources/Simple/Timeline.swift
  Sources/Simple/ValueControls.swift
  Sources/Simple/Keyframes.swift
  Sources/Simple/TuningPanel.swift
  Sources/Simple/TuningRows.swift
  Sources/Simple/TuningHost.swift
  Sources/Simple/Markup.swift
  Sources/Simple/MarkupTextEditor.swift
  Sources/Simple/MarkupConnectors.swift
  Sources/Simple/MarkupRender.swift
  Sources/Simple/PromptEditor.swift
  Sources/Simple/PromptMarkdown.swift
  Sources/Simple/PromptStudio.swift
  Sources/Simple/SuggestionPane.swift
  Sources/Simple/AgentChat.swift
  Sources/Simple/AgentTabs.swift
  Sources/Simple/CodeBlock.swift
  Sources/Simple/GenerationMemory.swift
  Sources/Simple/GenMode.swift
  Sources/Simple/Planner.swift
  Sources/Simple/PlanFromPrompt.swift
  Sources/Simple/PlannerBlockEditor.swift
  Sources/Simple/PlannerTimeline.swift
  Sources/Simple/PlannerView.swift
  Sources/Simple/PlanAttention.swift
  Sources/Simple/PlanReel.swift
  Sources/Simple/EditorSections.swift
  Sources/Simple/BatchMenu.swift
  Sources/Simple/CodeEditor.swift
  Sources/Simple/DialCurve.swift
  Sources/Simple/AgentModel.swift
  Sources/Simple/AgentViews.swift
  Sources/Simple/Procedural.swift
  Sources/Simple/ReferenceRow.swift
  Sources/Simple/Adjustments.swift
  Sources/Simple/ColorMixer.swift
  Sources/Simple/ColorGrading.swift
  Sources/Simple/AudioPanel.swift
  Sources/Simple/SettingsSearch.swift
  Sources/Simple/AttachCapture.swift
  Sources/Simple/VoiceOver.swift
  Sources/Simple/Capture.swift
  Sources/Simple/ClipTime.swift
  Sources/Viewer/CompareBar.swift
  Sources/Viewer/CompareCanvas.swift
  Sources/Viewer/GPUPicture.swift
  Sources/Viewer/StackCompositor.swift
  Sources/Viewer/AudioWaveform.swift
  Sources/Viewer/GenCrop.swift
  Sources/Viewer/GenStage.swift
  Sources/Viewer/Scene3D/SceneCamera.swift
  Sources/Viewer/Scene3D/SceneMetalView.swift
  Sources/Viewer/Scene3D/ScenePlan.swift
  Sources/Viewer/Scene3D/SceneRenderer.swift
  Sources/Viewer/Scene3D/SceneShaded.swift
  Sources/Viewer/Scene3D/SceneShaders.swift
  Sources/Viewer/Scene3D/SceneThumbnails.swift
  Sources/Viewer/Scene3D/SceneViewState.swift
  Sources/Viewer/Scene3D/SceneViewport.swift
  Sources/Viewer/GenTrim.swift
  Sources/Viewer/GenContinue.swift
  Sources/Viewer/MotionViews.swift
  Sources/Viewer/ClipZoom.swift
  Sources/Viewer/ClipMarkup.swift
  Sources/Viewer/MarkupOverlay.swift
  Sources/Viewer/ViewerView.swift
  Sources/Viewer/AudioScrubber.swift
  Sources/Viewer/Guides.swift
  Sources/Viewer/GuideMarks.swift
  Sources/Viewer/StageScrubber.swift
)

# valtz-icon: renders the Valtz mark with the app's own Metal renderer
# (Sources/Mark). The build uses it to make the app icon.
set(VALTZ_MARK_SOURCES
  Sources/Mark/MarkGeometry.swift
  Sources/Mark/MarkRenderer.swift
  Sources/Mark/MarkShaders.swift
  Sources/Mark/MarkTrace.swift
)
add_executable(valtz-icon
  "${PROJECT_SOURCE_DIR}/tools/valtz-icon/main.swift"
  ${VALTZ_MARK_SOURCES})
# Its module name spelled out: a Swift module is an identifier, which
# "valtz-icon" is not -- CMake 4 makes one of it, 3.29 to 3.31 pass it to
# swiftc as it is, which refuses it.
set_target_properties(valtz-icon PROPERTIES Swift_LANGUAGE_VERSION 6
                                            Swift_MODULE_NAME valtz_icon)
target_link_libraries(valtz-icon PRIVATE
  "-framework Metal" "-framework CoreGraphics" "-framework ImageIO")

# valtz-mark: the Valtz mark as media (core media/valtz-mark.h) -- File ›
# Insert Valtz Mark's clip and still, drawn by the same renderer, in a
# process of its own the core starts (valtzctl's too). In
# Contents/Helpers; the core told where the build's is.
add_executable(valtz-mark
  "${PROJECT_SOURCE_DIR}/tools/valtz-mark/main.swift"
  ${VALTZ_MARK_SOURCES})
set_target_properties(valtz-mark PROPERTIES Swift_LANGUAGE_VERSION 6
                                            Swift_MODULE_NAME valtz_mark)
target_link_libraries(valtz-mark PRIVATE
  "-framework Metal" "-framework CoreGraphics" "-framework ImageIO"
  "-framework CoreText" "-framework CoreVideo" "-framework CoreMedia"
  "-framework AVFoundation" "-framework UniformTypeIdentifiers")
add_dependencies(valtz_core valtz-mark)
set_property(SOURCE "${PROJECT_SOURCE_DIR}/core/src/media/valtz-mark.cc"
  TARGET_DIRECTORY valtz_core APPEND PROPERTY COMPILE_DEFINITIONS
  "VALTZ_MARK_HELPER_BUILD_PATH=\"$<TARGET_FILE:valtz-mark>\"")

# Bundle resources (Contents/Resources). The mark in the app is drawn
# live by Sources/Mark, so there is no bitmap of it here.
set(VALTZ_APP_RESOURCES)

# The asset catalog -- today only the app's accent color (a near-black;
# near-white in the dark appearance), which AppKit and SwiftUI controls
# use for highlights instead of the system blue. Compiled with actool, as
# Xcode would; Info.plist names it (NSAccentColorName).
set(VALTZ_XCASSETS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Assets.xcassets")
set(VALTZ_ASSETS_CAR "${CMAKE_CURRENT_BINARY_DIR}/assets/Assets.car")
file(GLOB_RECURSE VALTZ_XCASSETS_FILES CONFIGURE_DEPENDS
     "${VALTZ_XCASSETS}/*.json")
add_custom_command(OUTPUT "${VALTZ_ASSETS_CAR}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/assets"
  COMMAND xcrun actool "${VALTZ_XCASSETS}"
          --compile "${CMAKE_CURRENT_BINARY_DIR}/assets"
          --platform macosx
          --minimum-deployment-target ${CMAKE_OSX_DEPLOYMENT_TARGET}
          --accent-color AccentColor
          --output-partial-info-plist "${CMAKE_CURRENT_BINARY_DIR}/assets/partial.plist"
          --output-format human-readable-text >/dev/null
  DEPENDS ${VALTZ_XCASSETS_FILES}
  COMMENT "Compiling Assets.xcassets")
list(APPEND VALTZ_APP_RESOURCES "${VALTZ_ASSETS_CAR}")

# App icon: RENDERED at build time by valtz-icon, from the same geometry
# and shaders the app draws its mark with -- each size natively, at its
# own level of detail (no sprocket holes below 64 px), on the macOS icon
# grid. VALTZ_RENDER_ICON=OFF falls back to scaling the painted master
# (Resources/AppIcon-1024.png), for a build machine without a GPU.
option(VALTZ_RENDER_ICON "Render the app icon with Metal (valtz-icon)" ON)
set(VALTZ_ICON_SRC "${CMAKE_CURRENT_SOURCE_DIR}/Resources/AppIcon-1024.png")
set(VALTZ_ICONSET "${CMAKE_CURRENT_BINARY_DIR}/AppIcon.iconset")
set(VALTZ_ICNS "${CMAKE_CURRENT_BINARY_DIR}/AppIcon.icns")
set(VALTZ_ICON_CMDS)
foreach(size 16 32 128 256 512)
  math(EXPR size2 "${size} * 2")
  foreach(pair "${size};icon_${size}x${size}.png"
               "${size2};icon_${size}x${size}@2x.png")
    list(GET pair 0 px)
    list(GET pair 1 name)
    # The 16 pt icon (16 px, and 32 px at 2x) is a flat white V: the
    # ribbon's shading does not survive that size.
    set(flat "")
    if(size EQUAL 16)
      set(flat --flat)
    endif()
    if(VALTZ_RENDER_ICON)
      list(APPEND VALTZ_ICON_CMDS COMMAND "$<TARGET_FILE:valtz-icon>"
           --size ${px} ${flat} --out "${VALTZ_ICONSET}/${name}")
    else()
      list(APPEND VALTZ_ICON_CMDS COMMAND sips -z ${px} ${px}
           "${VALTZ_ICON_SRC}" --out "${VALTZ_ICONSET}/${name}" >/dev/null)
    endif()
  endforeach()
endforeach()
if(VALTZ_RENDER_ICON)
  set(VALTZ_ICON_DEPENDS valtz-icon)
else()
  set(VALTZ_ICON_DEPENDS "${VALTZ_ICON_SRC}")
endif()
add_custom_command(OUTPUT "${VALTZ_ICNS}"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${VALTZ_ICONSET}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${VALTZ_ICONSET}"
  ${VALTZ_ICON_CMDS}
  COMMAND iconutil -c icns "${VALTZ_ICONSET}" -o "${VALTZ_ICNS}"
  DEPENDS ${VALTZ_ICON_DEPENDS}
  COMMENT "Generating AppIcon.icns")
list(APPEND VALTZ_APP_RESOURCES "${VALTZ_ICNS}")

set_source_files_properties(${VALTZ_APP_RESOURCES} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources)

# Third-party text compiled into the core travels with its license and
# the notice that license requires (3rd-party/minimax-h3).
set(VALTZ_H3_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/minimax-h3/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/minimax-h3/NOTICE")
set_source_files_properties(${VALTZ_H3_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/MiniMax-H3)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_H3_LICENSE})
# MOSS-Image's prompt-enhancer skill (Apache-2.0, 3rd-party/moss-image).
set(VALTZ_MOSS_IMAGE_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/moss-image/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/moss-image/NOTICE")
set_source_files_properties(${VALTZ_MOSS_IMAGE_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/MOSS-Image)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_MOSS_IMAGE_LICENSE})
# MAGI-2-preview's prompt enhancement (Apache-2.0, 3rd-party/magi2).
set(VALTZ_MAGI2_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/magi2/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/magi2/NOTICE")
set_source_files_properties(${VALTZ_MAGI2_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/MAGI-2-preview)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_MAGI2_LICENSE})
# Fish Audio's Drama 3 guide (CC BY 4.0, 3rd-party/fish-audio-drama3).
set(VALTZ_DRAMA3_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/fish-audio-drama3/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/fish-audio-drama3/NOTICE")
set_source_files_properties(${VALTZ_DRAMA3_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/Fish-Audio-Drama-3)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_DRAMA3_LICENSE})
# The piano the sonic logo is played on (CC BY 3.0,
# 3rd-party/salamander-grand-piano).
set(VALTZ_PIANO_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/salamander-grand-piano/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/salamander-grand-piano/NOTICE")
set_source_files_properties(${VALTZ_PIANO_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/Salamander-Grand-Piano)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_PIANO_LICENSE})

# The libraries the programs Valtz draws are served (DESIGN §4t), each
# with its license and notice: three.js (MIT), Babylon.js (Apache-2.0).
set(VALTZ_THREE_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/three/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/three/NOTICE")
set_source_files_properties(${VALTZ_THREE_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/three.js)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_THREE_LICENSE})
set(VALTZ_BABYLON_LICENSE
  "${PROJECT_SOURCE_DIR}/3rd-party/babylonjs/LICENSE"
  "${PROJECT_SOURCE_DIR}/3rd-party/babylonjs/NOTICE"
  "${PROJECT_SOURCE_DIR}/3rd-party/babylonjs/NOTICE.md")
set_source_files_properties(${VALTZ_BABYLON_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/Babylon.js)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_BABYLON_LICENSE})
# Compiled into the core (a program's shaders made Metal, DESIGN §6c):
# glslang (BSD-3-Clause, Apache-2.0, MIT and others, its file names each)
# and SPIRV-Cross (Apache-2.0).
set(VALTZ_GLSLANG_LICENSE "${PROJECT_SOURCE_DIR}/extern/glslang/LICENSE.txt")
set_source_files_properties(${VALTZ_GLSLANG_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/glslang)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_GLSLANG_LICENSE})
set(VALTZ_SPIRV_CROSS_LICENSE
  "${PROJECT_SOURCE_DIR}/extern/SPIRV-Cross/LICENSE")
set_source_files_properties(${VALTZ_SPIRV_CROSS_LICENSE} PROPERTIES
  MACOSX_PACKAGE_LOCATION Resources/Licenses/SPIRV-Cross)
list(APPEND VALTZ_APP_RESOURCES ${VALTZ_SPIRV_CROSS_LICENSE})

# ---- Localization (DESIGN §10b) ------------------------------------------
#
# One String Catalog, Resources/Localizable.xcstrings, holds every UI
# string in every language -- the app's own, and the core's message keys
# (core/include/valtz/base/message.h). Xcode would compile it; with Ninja
# the build does the same with Apple's tool: `xcstringstool compile` into
# <lang>.lproj/Localizable.strings(dict), copied into the bundle.
#
# The catalog is kept up to date from the code: swiftc emits the strings
# each source passes to a localizing API (-emit-localized-strings), and
#   cmake --build --preset dev --target valtz-update-strings
# merges them into the catalog in the source tree (new keys added, keys
# no longer used marked stale). Run it after changing UI text; it is not
# part of the ordinary build, which never writes the source tree.
#
# VALTZ_LOCALIZATIONS lists the languages the bundle declares
# (CFBundleLocalizations); a language needs its translations in the
# catalog to appear.
set(VALTZ_LOCALIZATIONS "en;zh-Hans" CACHE STRING
    "Languages Valtz.app declares (BCP-47)")
set(VALTZ_STRINGS_SRC "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Localizable.xcstrings")
set(VALTZ_LOC_DIR "${CMAKE_CURRENT_BINARY_DIR}/loc")
set(VALTZ_LOC_STAMP "${VALTZ_LOC_DIR}/compiled.stamp")
set(VALTZ_STRINGSDATA_DIR "${CMAKE_CURRENT_BINARY_DIR}/stringsdata")
add_custom_command(OUTPUT "${VALTZ_LOC_STAMP}"
  COMMAND ${CMAKE_COMMAND} -E rm -rf "${VALTZ_LOC_DIR}/lproj"
  COMMAND xcrun xcstringstool compile "${VALTZ_STRINGS_SRC}"
          --output-directory "${VALTZ_LOC_DIR}/lproj"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${VALTZ_LOC_DIR}/lproj"
  COMMAND ${CMAKE_COMMAND} -E touch "${VALTZ_LOC_STAMP}"
  DEPENDS "${VALTZ_STRINGS_SRC}"
  COMMENT "Compiling Localizable.xcstrings")
add_custom_target(valtz-loc DEPENDS "${VALTZ_LOC_STAMP}")
# The strings of the sources the app is built from, by name: a deleted
# source's file stays in the build tree, and its strings would come back.
set(VALTZ_STRINGSDATA "")
foreach(src IN LISTS VALTZ_APP_SOURCES VALTZ_MARK_SOURCES
        ITEMS Sources/Mark/MarkView.swift)
  if(src MATCHES "\\.swift$")
    get_filename_component(stem "${src}" NAME_WE)
    list(APPEND VALTZ_STRINGSDATA "${VALTZ_STRINGSDATA_DIR}/${stem}.stringsdata")
  endif()
endforeach()
add_custom_target(valtz-update-strings
  COMMAND xcrun xcstringstool sync "${VALTZ_STRINGS_SRC}"
          --stringsdata ${VALTZ_STRINGSDATA}
  DEPENDS Valtz
  COMMENT "Updating Localizable.xcstrings from the Swift sources"
  VERBATIM)
string(REPLACE ";" "</string><string>" VALTZ_LOCALIZATIONS_PLIST
       "${VALTZ_LOCALIZATIONS}")

configure_file(Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)

add_executable(Valtz MACOSX_BUNDLE ${VALTZ_APP_SOURCES}
  ${VALTZ_MARK_SOURCES} Sources/Mark/MarkView.swift
  ${VALTZ_APP_RESOURCES})
target_link_libraries(Valtz PRIVATE valtz_bridge)
target_compile_options(Valtz PRIVATE
  "$<$<COMPILE_LANGUAGE:Swift>:-parse-as-library>"
  "$<$<COMPILE_LANGUAGE:Swift>:SHELL:-emit-localized-strings -emit-localized-strings-path ${VALTZ_STRINGSDATA_DIR}>")
file(MAKE_DIRECTORY "${VALTZ_STRINGSDATA_DIR}")
set_target_properties(Valtz PROPERTIES
  Swift_LANGUAGE_VERSION 6
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${VALTZ_BUNDLE_ID}"
  XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
    "${CMAKE_CURRENT_SOURCE_DIR}/Valtz.entitlements")

# The compiled strings ride in Contents/Resources/<lang>.lproj. Relink (and
# so re-copy and re-sign) when only the catalog changed.
add_dependencies(Valtz valtz-loc)
set_property(TARGET Valtz APPEND PROPERTY LINK_DEPENDS "${VALTZ_LOC_STAMP}")
add_custom_command(TARGET Valtz POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${VALTZ_LOC_DIR}/lproj"
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Resources"
  COMMENT "Copying localizations into Valtz.app"
  VERBATIM)

# The engine's vpipe plugin (vpipe-plugin/) rides in Contents/PlugIns,
# where the engine looks first. Nested code is signed before the bundle
# that seals it.
if(TARGET valtz-vpipe)
  add_dependencies(Valtz valtz-vpipe)
  # Relink (and so re-copy and re-sign) when only the plugin changed.
  set_property(TARGET Valtz APPEND PROPERTY
    LINK_DEPENDS "$<TARGET_FILE:valtz-vpipe>")
  add_custom_command(TARGET Valtz POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/PlugIns"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:valtz-vpipe>"
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/PlugIns/"
    COMMAND codesign --force --sign - --options runtime
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/PlugIns/$<TARGET_FILE_NAME:valtz-vpipe>"
    COMMENT "Copying valtz-vpipe.so into Valtz.app"
    VERBATIM)
endif()

# Sparkle, when built in: `import Sparkle` cannot even be parsed without
# the framework, so the Swift sources guard it with `#if VALTZ_SPARKLE`
# and the same sources build both ways. A dev build carries the framework
# in Contents/Frameworks so it runs as built; bundle-app.sh replaces it.
if(VALTZ_SPARKLE)
  target_compile_definitions(Valtz PRIVATE VALTZ_SPARKLE)
  target_compile_options(Valtz PRIVATE
    "$<$<COMPILE_LANGUAGE:Swift>:SHELL:-F ${VALTZ_SPARKLE_DIR}>")
  target_link_options(Valtz PRIVATE
    "SHELL:-F ${VALTZ_SPARKLE_DIR}" "SHELL:-framework Sparkle")
  set_property(TARGET Valtz APPEND PROPERTY
    BUILD_RPATH "@executable_path/../Frameworks")
  add_custom_command(TARGET Valtz POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Frameworks"
    COMMAND ${CMAKE_COMMAND} -E rm -rf
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Frameworks/Sparkle.framework"
    # cp -R, not copy_directory: a framework is a symlink farm.
    COMMAND cp -R "${VALTZ_SPARKLE_DIR}/Sparkle.framework"
            "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Frameworks/"
    COMMENT "Copying Sparkle.framework into Valtz.app"
    VERBATIM)
endif()

# Programs drawn (DESIGN §4t): valtz-procedural in Contents/Helpers --
# beside valtzctl, which bundle-app.sh adds -- and Valtz's copies of
# three.js and Babylon.js in Contents/Resources/procedural, where the
# core finds them (media/procedural.h). Nested code signed before the
# bundle.
add_dependencies(Valtz valtz-procedural valtz-mark)
set_property(TARGET Valtz APPEND PROPERTY
  LINK_DEPENDS "$<TARGET_FILE:valtz-procedural>")
add_custom_command(TARGET Valtz POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E make_directory
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Helpers"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:valtz-procedural>"
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Helpers/"
  COMMAND codesign --force --sign - --options runtime
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Helpers/valtz-procedural"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          "$<TARGET_FILE:valtz-mark>"
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Helpers/"
  COMMAND codesign --force --sign - --options runtime
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Helpers/valtz-mark"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${PROJECT_SOURCE_DIR}/3rd-party/three"
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Resources/procedural/three"
  COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
          "${PROJECT_SOURCE_DIR}/3rd-party/babylonjs"
          "$<TARGET_BUNDLE_CONTENT_DIR:Valtz>/Resources/procedural/babylonjs"
  COMMENT "Copying valtz-procedural and its libraries into Valtz.app"
  VERBATIM)

# Ad-hoc sign after linking so the hardened-runtime entitlements (library
# validation off, for dlopen'd FFmpeg and vpipe plugins) are exercised in
# dev builds the same way they will be in release.
add_custom_command(TARGET Valtz POST_BUILD
  COMMAND codesign --force --sign - --options runtime
          --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/Valtz.entitlements"
          "$<TARGET_BUNDLE_DIR:Valtz>"
  COMMENT "Ad-hoc signing Valtz.app"
  VERBATIM)
