# valtz_core -- the C++20 model-controller layer.
#
# macOS-native by design: CommonCrypto for hashing, ImageIO and
# AVFoundation for media, Metal/IOKit for hardware probing, Network /
# dns_sd for peers. Objective-C++ (.mm) is confined to the files that
# talk to Objective-C frameworks; every public header is plain C++.

set(VALTZ_CORE_SOURCES
  src/base/finder.mm
  src/base/hash.cc
  src/base/id.cc
  src/base/log.cc
  src/base/paths.cc
  src/base/result.cc
  src/base/text.cc
  src/base/tree-copy.cc
  src/base/url-fetch.mm
  src/base/version.cc
  src/cache/cache-store.cc
  src/db/lmdb.cc
  src/media/adjust.cc
  src/media/beats.cc
  src/media/bookmarks.cc
  src/media/shots.cc
  src/media/frame-read.mm
  src/media/camera.mm
  src/media/capture.mm
  src/media/color.cc
  src/media/crop.cc
  src/media/exif.mm
  src/media/format.cc
  src/media/keyframes.cc
  src/media/mesh3d.cc
  src/media/program-scene.cc
  src/media/shader-msl.cc
  src/media/shader-check.mm
  src/media/scene.cc
  src/media/splats.cc
  src/media/photo-cloud.cc
  src/media/cutout.mm
  src/media/model-input.mm
  src/media/markup.mm
  src/media/movie.mm
  src/media/pdf.mm
  src/media/probe.mm
  src/media/procedural.cc
  src/media/refmod.cc
  src/media/reverb.mm
  src/media/sound.mm
  src/media/space.cc
  src/media/stamp.mm
  src/media/valtz-mark.cc
  src/media/text-flow.cc
  src/media/thumbnail.mm
  src/media/timing.cc
  src/project/blob-store.cc
  src/project/bookmark.mm
  src/project/migrate.cc
  src/project/project.cc
  src/project/project-file.cc
  src/project/project-graph.cc
  src/project/records.cc
  src/project/undo.cc
  src/project/workspace.cc
  src/models/catalog.cc
  src/models/capabilities.cc
  src/models/hardware.mm
  src/models/model-check.cc
  src/models/drawthings.cc
  src/models/model-store.cc
  src/models/read-speed.cc
  src/models/tuning.cc
  src/assist/assistant.cc
  src/assist/drama3.cc
  src/assist/magi2.cc
  src/assist/vidu.cc
  src/assist/micro.cc
  src/assist/moss-image.cc
  src/assist/rewrite-prompts.cc
  src/assist/segments.cc
  src/assist/shot-plan.cc
  src/assist/attention-map.cc
  src/assist/video-plan.cc
  src/assist/transcript.cc
  src/assist/video-summary.cc
  src/agent/agent.cc
  src/agent/compaction.cc
  src/agent/cloud.mm
  src/serve/http.cc
  src/serve/mcp.cc
  src/serve/settings.cc
  src/serve/wire.cc
  src/ext/extension.cc
  src/fleet/far-lend.cc
  src/fleet/far-compute.mm
  # the lender's end of far memory over RDMA, shared with the plugin
  ${PROJECT_SOURCE_DIR}/vpipe-plugin/src/far-rdma.cc
  src/fleet/fleet-config.cc
  src/fleet/fleet.mm
  src/fleet/model-share.cc
  src/fleet/thunderbolt.cc
  src/engine/engine.cc
  src/engine/tensor.cc
  src/engine/null-engine.cc
  src/controller/agent.cc
  src/controller/agent-tools.cc
  src/controller/download-plan.cc
  src/controller/onboarding.cc
  src/controller/asset-ops.cc
  src/controller/atlas.cc
  src/controller/compositions.cc
  src/controller/scenes.cc
  src/controller/scratch.cc
  src/controller/valtz-mark.cc
  src/controller/procedural.cc
  src/controller/split.cc
  src/controller/fleet-models.cc
  src/controller/controller.cc
  src/controller/event-bus.cc
  src/controller/generate-nodes.cc
  src/controller/tunings.cc
  src/controller/plans.cc
  src/controller/video-plans.cc
  src/controller/training.cc
  src/controller/serve.cc
  src/controller/serve-provider.cc
  src/controller/job-queue.cc
  src/controller/job-timing.cc
  src/controller/locations.cc
  src/controller/log-book.cc
)

if(VALTZ_HAVE_VPIPE)
  list(APPEND VALTZ_CORE_SOURCES
    src/engine/vpipe/vpipe-engine.cc
    src/engine/vpipe/checkpoint-reader.cc
    src/engine/vpipe/encoding-cache.cc
    src/engine/vpipe/graph-builder.cc
    src/engine/vpipe/guide-clean.cc
    src/engine/vpipe/host-exchange.cc
    src/engine/vpipe/flex-json.cc
    src/engine/vpipe/job-progress.cc
    src/engine/vpipe/moving-cloud.cc
    src/engine/vpipe/photo-views.cc
  )
endif()

# Text compiled in (resources/embed.cc.in) as valtz::resources::<symbol>:
# the model catalog, Valtz's own enhancement skills (resources/skills/),
# and the prompt-writing skills a model's makers publish under a license
# that lets Valtz ship them (3rd-party/, with their licenses). A maker's
# text that may not ship -- Qwen-Image 2.1's rewriters, non-commercial --
# is a download instead (Settings > Capabilities; Controller::skill_text).
function(valtz_embed source symbol out)
  file(READ "${source}" VALTZ_EMBED_CONTENT)
  set(VALTZ_EMBED_SOURCE "${source}")
  set(VALTZ_EMBED_SYMBOL ${symbol})
  configure_file(resources/embed.cc.in
    "${CMAKE_CURRENT_BINARY_DIR}/${out}" @ONLY)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${source}")
  set(VALTZ_CORE_SOURCES ${VALTZ_CORE_SOURCES}
    "${CMAKE_CURRENT_BINARY_DIR}/${out}" PARENT_SCOPE)
endfunction()
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/model-catalog.json"
  kModelCatalogJson model-catalog-data.cc)
# YuE2's song writer: Valtz's own, from the ComfyUI guide and the
# authors' examples (DESIGN §9).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/yue2-song.md"
  kYue2SongSkill yue2-song-skill.cc)
# MiniMax-Music3's song writer: Valtz's own, the description in the three
# sections the model was trained on and its lyrics' tags (DESIGN §4d).
valtz_embed(
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/minimax-music3.md"
  kMinimaxMusic3Skill minimax-music3-skill.cc)
# ACE Music's song writer: Valtz's own, after acemusic.ai's help on
# writing a song's style and lyrics (DESIGN §4d).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/ace-music.md"
  kAceMusicSkill ace-music-skill.cc)
# MOSS-SoundEffect's sound designer: Valtz's own, after the model card's
# description of its captions (DESIGN §4d).
valtz_embed(
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/moss-soundeffect.md"
  kMossSoundEffectSkill moss-soundeffect-skill.cc)
# The agent's guide to the editor's tools: Valtz's own (DESIGN §9b).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/valtz-agent.md"
  kValtzAgentSkill valtz-agent-skill.cc)
# A chat's guide: looking at the project and adding to its assets, the
# editor's tools left to the one agent that changes it (DESIGN §9b).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/valtz-chat.md"
  kValtzChatSkill valtz-chat-skill.cc)
# A planner's guide: a video prompt set up as a multi-shot plan, nothing
# made (DESIGN §4aa).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/valtz-plan.md"
  kValtzPlanSkill valtz-plan-skill.cc)
# A procedural session's guide: programs written and drawn in a sandboxed
# page (DESIGN §4t).
valtz_embed(
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/valtz-procedural.md"
  kValtzProceduralSkill valtz-procedural-skill.cc)
# MOSS-TTS's voice director: Valtz's own, from the model's prompt fields
# (TTS-Audio-Suite's MOSS_TTS_PROMPT_FIELDS_GUIDE; DESIGN §4g).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/moss-tts.md"
  kMossTtsSkill moss-tts-skill.cc)
# Drama 3's script writer: Valtz's own instructions, then Fish Audio's
# guide to directing the model as its makers publish it (CC BY 4.0,
# 3rd-party/fish-audio-drama3), read as plain text (assist/drama3.h).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/drama3.md"
  kDrama3Skill drama3-skill.cc)
valtz_embed("${PROJECT_SOURCE_DIR}/3rd-party/fish-audio-drama3/drama-3.mdx"
  kDrama3Guide drama3-guide.cc)
# Qwen-Image's prompt writer, generate and edit: Valtz's own (DESIGN §9),
# what Enhance uses unless QwenLM's rewriters have been downloaded.
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/qwen-image-t2i.md"
  kQwenImageT2iSkill qwen-image-t2i-skill.cc)
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/qwen-image-edit.md"
  kQwenImageEditSkill qwen-image-edit-skill.cc)
# FLUX.3 Image Klein's caption writer, generate and edit: Valtz's own,
# from vpipe's guide to the model (BFL's prompt upsampler is not used).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/flux3-klein-t2i.md"
  kFlux3KleinT2iSkill flux3-klein-t2i-skill.cc)
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/flux3-klein-edit.md"
  kFlux3KleinEditSkill flux3-klein-edit-skill.cc)
# Ideogram 4.6's prompt writer: Valtz's own, after Ideogram's public
# prompting guide (docs.ideogram.ai) -- prose, or its JSON caption.
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/ideogram46-t2i.md"
  kIdeogram46T2iSkill ideogram46-t2i-skill.cc)
# Its edits: Ideogram's instruction caption, after its repository's
# prompting guide (which picture is edited, what changes, what stays).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/ideogram46-edit.md"
  kIdeogram46EditSkill ideogram46-edit-skill.cc)
# MiniMax-H3-Image's: Valtz's own, after the task prompts of MiniMax's
# prompt expander for it (MiniMax-H3-Image-PE: the helper's, where the
# expander does not run).
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/minimax-h3-image-t2i.md"
  kMinimaxH3ImageT2iSkill minimax-h3-image-t2i-skill.cc)
valtz_embed("${CMAKE_CURRENT_SOURCE_DIR}/resources/skills/minimax-h3-image-edit.md"
  kMinimaxH3ImageEditSkill minimax-h3-image-edit-skill.cc)
# MiniMax H3's prompt-writing skill, as its makers publish it (MiniMax
# H3 Community License, 3rd-party/minimax-h3): the base guide (FL2VA)
# and the full-reference one (Ref2VA).
set(VALTZ_H3_SKILL
  "${PROJECT_SOURCE_DIR}/3rd-party/minimax-h3/skills/h3-prompt-writing")
valtz_embed("${VALTZ_H3_SKILL}/SKILL.md" kMinimaxH3Skill
  minimax-h3-skill.cc)
valtz_embed("${VALTZ_H3_SKILL}/references/base-en.txt" kMinimaxH3BaseGuide
  minimax-h3-base-guide.cc)
valtz_embed("${VALTZ_H3_SKILL}/references/ref-en.txt" kMinimaxH3RefGuide
  minimax-h3-ref-guide.cc)
# MOSS-Image's prompt-enhancer skill, as its makers publish it
# (Apache-2.0, 3rd-party/moss-image): its caption and layout drafts,
# compiled by Valtz (assist/moss-image.h) as its script compiles them.
set(VALTZ_MOSS_IMAGE_SKILL
  "${PROJECT_SOURCE_DIR}/3rd-party/moss-image/skills/moss-image-prompt-enhancer")
valtz_embed("${VALTZ_MOSS_IMAGE_SKILL}/SKILL.md" kMossImageSkill
  moss-image-skill.cc)
valtz_embed("${VALTZ_MOSS_IMAGE_SKILL}/references/layout.md"
  kMossImageLayoutGuide moss-image-layout-guide.cc)
# MAGI-2-preview's prompt enhancement, as its makers publish it
# (Apache-2.0, 3rd-party/magi2): its templates for a clip from words and
# one opening on a picture, sent as their enhancer sends them, the reply
# rendered by Valtz (assist/magi2.h) as their pe_markdown.py renders it.
set(VALTZ_MAGI2_PE "${PROJECT_SOURCE_DIR}/3rd-party/magi2/prompt_enhancement")
valtz_embed("${VALTZ_MAGI2_PE}/prompts/t2v.md" kMagi2T2vGuide
  magi2-t2v-guide.cc)
valtz_embed("${VALTZ_MAGI2_PE}/prompts/i2v.md" kMagi2I2vGuide
  magi2-i2v-guide.cc)

add_library(valtz_core STATIC ${VALTZ_CORE_SOURCES}
  $<TARGET_OBJECTS:valtz_lmdb>)
add_library(valtz::core ALIAS valtz_core)

target_include_directories(valtz_core PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(valtz_core PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
  # far memory's wire (fleet/far-lend.cc), shared with the plugin
  "${PROJECT_SOURCE_DIR}/vpipe-plugin/include")
# RDMA's verbs (far-rdma.cc) WEAKLY, as the plugin's: a macOS without
# librdma runs all the same, its lender over TCP alone.
target_link_options(valtz_core INTERFACE "LINKER:-weak-lrdma")
# The system's SQLite: a Draw Things checkpoint's table of contents
# (models/drawthings.h).
target_link_libraries(valtz_core
  PUBLIC valtz_json Threads::Threads
  PRIVATE valtz_lmdb sqlite3 valtz_shaders)
target_link_libraries(valtz_core PUBLIC
  "-framework Foundation"
  "-framework CoreFoundation"
  "-framework CoreGraphics"
  "-framework CoreImage"
  "-framework CoreText"
  "-framework ColorSync"
  "-framework CoreVideo"
  "-framework CoreMedia"
  "-framework AVFoundation"
  "-framework VideoToolbox"
  "-framework AudioToolbox"
  "-framework CoreAudio"
  "-framework Accelerate"
  "-framework ImageIO"
  "-framework UniformTypeIdentifiers"
  "-framework Metal"
  "-framework IOSurface"
  "-framework IOKit"
  "-framework DiskArbitration"
  "-framework Vision"
  "-framework Network"
  "-framework Security"
  "-framework ScreenCaptureKit")
# PRIVATE: definitions on a PUBLIC interface would reach swiftc, where
# -D takes no value.
# The sonic logo's recording, taken in by .incbin (media/valtz-mark.cc).
set(VALTZ_SONIC_LOGO
  "${CMAKE_CURRENT_SOURCE_DIR}/resources/valtz-sonic-logo.m4a")
set_property(SOURCE src/media/valtz-mark.cc APPEND PROPERTY
  COMPILE_DEFINITIONS "VALTZ_SONIC_LOGO=\"${VALTZ_SONIC_LOGO}\"")
set_property(SOURCE src/media/valtz-mark.cc APPEND PROPERTY
  OBJECT_DEPENDS "${VALTZ_SONIC_LOGO}")

target_compile_definitions(valtz_core PRIVATE
  VALTZ_VERSION="${PROJECT_VERSION}"
  VALTZ_BUILD="${VALTZ_APP_BUILD}"
  $<$<BOOL:${VALTZ_HAVE_VPIPE}>:VALTZ_HAVE_VPIPE=1>)
set_source_files_properties(
  src/media/camera.mm src/media/capture.mm
  src/fleet/fleet.mm src/fleet/far-compute.mm src/agent/cloud.mm
  src/media/exif.mm src/media/markup.mm src/media/model-input.mm
  src/media/movie.mm src/media/pdf.mm src/media/reverb.mm
  src/media/stamp.mm src/media/frame-read.mm
  src/media/probe.mm src/media/thumbnail.mm
  src/models/hardware.mm src/project/bookmark.mm src/base/url-fetch.mm
  src/base/finder.mm src/media/cutout.mm src/media/shader-check.mm
  PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

if(VALTZ_HAVE_VPIPE)
  target_link_libraries(valtz_core PUBLIC vpipe::vpipe)
  # The engine loads valtz-vpipe.so (vpipe-plugin/) into its session. A
  # dev build also finds it in the build tree, so valtzctl and the tests
  # run in place; the app carries its own copy in Contents/PlugIns.
  target_link_libraries(valtz_core PRIVATE valtz_vpipe_contract)
  add_dependencies(valtz_core valtz-vpipe)
  set_property(SOURCE src/engine/vpipe/host-exchange.cc APPEND PROPERTY
    COMPILE_DEFINITIONS
    "VALTZ_VPIPE_PLUGIN_BUILD_PATH=\"$<TARGET_FILE:valtz-vpipe>\"")
endif()

# A program drawn (media/procedural.h) runs in valtz-procedural, a
# process of its own: a dev build finds it, and the libraries it serves
# the page (3rd-party/three, 3rd-party/babylonjs), in the build and
# source trees; the app carries both.
add_dependencies(valtz_core valtz-procedural)
set_property(SOURCE src/media/procedural.cc APPEND PROPERTY
  COMPILE_DEFINITIONS
  "VALTZ_PROCEDURAL_HELPER_BUILD_PATH=\"$<TARGET_FILE:valtz-procedural>\""
  "VALTZ_PROCEDURAL_LIBS_SOURCE_PATH=\"${PROJECT_SOURCE_DIR}/3rd-party\"")

valtz_target_warnings(valtz_core)
