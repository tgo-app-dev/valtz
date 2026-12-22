# Third-Party Licenses

Valtz itself is licensed under the Mozilla Public License 2.0; see the
root `LICENSE` and `NOTICE` files.

Two groups appear below. The first covers software **redistributed in
binary form inside the macOS application bundle** (`Valtz.app`): its
obligations travel with every copy of the app, and its license texts
ship inside the bundle under `Contents/Resources/Licenses` (and beside
the app in the disk image). The second covers source vendored in this
repository or compiled into Valtz.

Each component's license text is in the file named beside it; this
document is the index, not a substitute for those texts.

---

# Redistributed in the macOS application bundle

## vpipe

The execution engine, bundled as `Contents/Frameworks/libvpipe.0.dylib`.
Home page: <https://github.com/tgo-app-dev/vpipe>.

**License: Apache License, Version 2.0.** Its `LICENSE`, `NOTICE` and
`THIRD_PARTY_LICENSES.md` (the software vpipe itself bundles or links,
LMDB among it) ship in `Contents/Resources/Licenses/vpipe/`, copied from
the vpipe installation the app was built against (`share/doc/vpipe`).

## Sparkle

The auto-update framework, bundled as `Contents/Frameworks/Sparkle.framework`
when the app is built with `-DVALTZ_SPARKLE_DIR` (see
`app/macos/fetch-sparkle.sh`). Home page: <https://sparkle-project.org/>.

**License: MIT.** Text: `app/macos/licenses/MIT-Sparkle.txt`.

## FFmpeg (and LAME)

Bundled as shared libraries in `Contents/Frameworks` in a `-with-ffmpeg`
release, as vpipe's own with-ffmpeg release bundles it; a `-slim`
release leaves it to the host, if present. vpipe loads FFmpeg with
dlopen and never links against it. Home page: <https://ffmpeg.org/>.

**License: GNU Lesser General Public License, version 2.1 or later.**
Text: `app/macos/licenses/LGPL-2.1.txt`. Only an LGPL-only build is
bundled -- configured `--disable-gpl --disable-nonfree
--disable-version3` (vpipe's `apps/macos-app/build-lgpl-ffmpeg.sh`);
`app/macos/check-ffmpeg.sh` refuses any other, and one of another
version than the FFmpeg libvpipe was compiled against. The bundle's
`Contents/Resources/Licenses/FFmpeg/NOTICE.txt` names the exact version,
states that its source is unmodified, offers the complete corresponding
source (vpipe's pinned tarball for that version, with the script that
built it), and says how to substitute another build (`VPIPE_FFMPEG_DIR`).

**LAME** (libmp3lame, MP3 encoding), when the FFmpeg build includes it:
**GNU LGPL, version 2.1 or later**; its notice in the same folder
(`app/macos/licenses/LAME.txt`). Source: <https://lame.sourceforge.io/>.

## three.js

`3rd-party/three/` -- three.js r186 (npm "three" 0.186.1): its build and a
chosen set of its addons, unmodified, served from the Mac to the programs
Valtz draws (the app: `Contents/Resources/procedural/three`).
Home page: <https://threejs.org>.

**License: MIT.** Texts: `3rd-party/three/LICENSE` and `NOTICE`, which
also ship in the app (`Contents/Resources/Licenses/three.js`).

## Babylon.js

`3rd-party/babylonjs/babylon.js` -- Babylon.js 9.32.0 (npm "babylonjs"),
its UMD build, unmodified, served from the Mac to the programs Valtz
draws that name it (the app: `Contents/Resources/procedural/babylonjs`).
Home page: <https://www.babylonjs.com>.

**License: Apache License 2.0.** Texts: `3rd-party/babylonjs/LICENSE`,
`NOTICE` and the package's own `NOTICE.md`, which also ship in the app
(`Contents/Resources/Licenses/Babylon.js`).

---

# Vendored in, or compiled into, Valtz

## LMDB

`extern/lmdb` (git submodule, LMDB 0.9.35), compiled into the core.
Home page: <https://www.symas.com/lmdb>.

**License: OpenLDAP Public License, version 2.8.** Texts:
`extern/lmdb/libraries/liblmdb/LICENSE` and `.../COPYRIGHT`.

## glslang

`extern/glslang` (git submodule, the Vulkan SDK 1.4.370.0 tag, glslang
16.7.0), compiled into the core: a program's GLSL made SPIR-V on its way
to Metal (`core/src/media/shader-msl.cc`). Its tools, tests, HLSL front
end and optimizer are not built.
Home page: <https://github.com/KhronosGroup/glslang>.

**Licenses: BSD-3-Clause, BSD-2-Clause, MIT, Apache-2.0** and others,
file by file, as `extern/glslang/LICENSE.txt` lists them (its texts in
`extern/glslang/LICENSES/`); its generated parser is GPL-3.0-or-later
WITH the Bison exception 2.2, which leaves the program it is built into
under its own terms. `LICENSE.txt` ships in the app
(`Contents/Resources/Licenses/glslang`).

## SPIRV-Cross

`extern/SPIRV-Cross` (git submodule, the Vulkan SDK 1.4.370.0 tag),
compiled into the core: SPIR-V written as Metal's shading language.
Its CLI, tests and other targets are not built.
Home page: <https://github.com/KhronosGroup/SPIRV-Cross>.

**License: Apache-2.0.** Text: `extern/SPIRV-Cross/LICENSE`, which ships
in the app (`Contents/Resources/Licenses/SPIRV-Cross`).

## JSON for Modern C++ (nlohmann/json)

`3rd-party/nlohmann/json.hpp`, a vendored single header.
Home page: <https://github.com/nlohmann/json>.

**License: MIT.** Text: `3rd-party/nlohmann/LICENSE.MIT`.

## MiniMax H3 prompt-writing skill

`3rd-party/minimax-h3/` (SKILL.md and its guides), unmodified, compiled
into the core.

**License: MiniMax H3 Community License.** Texts:
`3rd-party/minimax-h3/LICENSE` and `NOTICE`, which also ship in the app
(`Contents/Resources/Licenses/MiniMax-H3`).

## MOSS-Image prompt-enhancer skill

`3rd-party/moss-image/skills/moss-image-prompt-enhancer/` (SKILL.md, its
layout reference, and the compiler script Valtz's own code follows),
unmodified; the two texts are compiled into the core.

**License: Apache License 2.0.** Texts: `3rd-party/moss-image/LICENSE`
and `NOTICE`, which also ship in the app
(`Contents/Resources/Licenses/MOSS-Image`).

## MAGI-2-preview prompt enhancement

`3rd-party/magi2/prompt_enhancement/` -- SandAI's MAGI-2-preview prompt
enhancement (<https://github.com/SandAI-org/MAGI-2-preview>, at a pinned
commit): its two templates, compiled into the core, and the Python
(enhancer.py, pe_markdown.py, pe_schemas.py) Valtz's own code follows,
unmodified.

**License: Apache License 2.0.** Texts: `3rd-party/magi2/LICENSE` and
`NOTICE`, which also ship in the app
(`Contents/Resources/Licenses/MAGI-2-preview`).

## Fish Audio's Drama 3 guide

`3rd-party/fish-audio-drama3/drama-3.mdx` -- "Drama 3", Fish Audio's
guide to directing its Drama 3 text-to-speech model, from its
documentation (<https://github.com/fishaudio/docs>, at a pinned commit)
-- unmodified, compiled into the core; Valtz's prompt enhancer reads it
as plain text, its web service's sections left out (the NOTICE says
how).

**License: Creative Commons Attribution 4.0 International.** Texts:
`3rd-party/fish-audio-drama3/LICENSE` and `NOTICE`, which also ship in
the app (`Contents/Resources/Licenses/Fish-Audio-Drama-3`).

## Salamander Grand Piano

Valtz's sonic logo (`core/resources/valtz-sonic-logo.m4a`, compiled into
the core) is played on six recordings of **Salamander Grand Piano V3** by
**Alexander Holm** (<https://archive.org/details/SalamanderGrandPianoV3>),
changed: pitched, trimmed, mixed, equalized and given a hall (the NOTICE
says how). The instrument itself is not included.

**License: Creative Commons Attribution 3.0 Unported.** Texts:
`3rd-party/salamander-grand-piano/LICENSE` and `NOTICE`, which also ship
in the app (`Contents/Resources/Licenses/Salamander-Grand-Piano`).

---

# Downloaded on request

## Qwen-Image 2.1 prompt rewriters

QwenLM's instructions for writing Qwen-Image 2.1 prompts and edit
instructions (`prompt_rewrite/prompts` in
<https://github.com/QwenLM/Qwen-Image-2.1>, at a pinned commit). Neither
this repository nor the app contains them: Settings › Capabilities offers
them as a download under Qwen-Image 2.1, and Valtz's prompt enhancer
follows them once downloaded (its own Qwen-Image guide otherwise).

**License: Qwen Research License -- NON-COMMERCIAL use only.** Its text
is downloaded with them.

# Model weights

Valtz ships no model weights. Each model it offers is downloaded by the
person using it, from its publisher, under the publisher's own license
-- several of which restrict commercial use (YuE2's are CC BY-NC 4.0, for
one; Fish Audio Drama 3's, the Fish Audio Community License, allow it
only under USD 500,000 of annual revenue). The catalog names each model's source, and its license where it
records one (`core/resources/model-catalog.json`).

Songs may be made with **ACE Music** (<https://acemusic.ai>): ACE Music
V1 Flash by TimeDomain, Inc., downloaded under the ACE Music v1 Flash
Community License Agreement -- its LICENSE comes with the download.
Commercial use is permitted; past USD 500,000 of annual revenue, or for
a service whose main purpose is generating music, TimeDomain's separate
license is needed, and neither the model nor its songs may be used to
train another model.
