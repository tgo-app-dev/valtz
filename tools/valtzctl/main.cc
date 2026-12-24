// valtzctl -- drive the Valtz controller from a terminal.
//
//   valtzctl hw                               machine + tier
//   valtzctl caps                             capability matrix
//   valtzctl models                           catalog + install state
//   valtzctl probe <file>                     media probe
//   valtzctl new <project.valtz> [name]       create a project
//   valtzctl info <project.valtz>             assets, versions, staleness
//   valtzctl paths                            where Valtz keeps things
//   valtzctl import <project.valtz> [--copy|--link] [--audio-track N] <file>...
//   valtzctl import --tracks <file>
//                                             import (default: link video
//                                             in place, copy the rest)
//   valtzctl links <project.valtz>            re-check linked originals
//   valtzctl thumb <project.valtz> <asset-id> [px]
//   valtzctl generate <project.valtz> <prompt> [--model id] [--steps n]
//                     [--seed n] [--size WxH] [--no-preview]
//   valtzctl video <project.valtz> <prompt> [--size WxH] [--frames n]
//                  [--steps n] [--no-turbo] [--first <picture>]
//                  [--last <picture>] [--tune k=v,...]
//   valtzctl tuning <model-id> [--speed|--quality] [--edit]
//                   [--size WxH] [--tune k=v,...]   Favor's options, at a
//                   clip's size (past 768P its two passes)
//   valtzctl enhance <prompt> [--video [--frames n] | --audio
//                    [--seconds s]] [--partial]   the suggestion as it
//                    is written; --lang en|zh, --form json|plain
//   valtzctl intent <text> [--image name]...
//   valtzctl download <model-id> [--from <source>|fleet:<member>[@8bit]]
//   valtzctl sources [<name>]       where downloads come from
//   valtzctl versions [<id> [<version>|auto]]   a model's versions
//   valtzctl wired [auto|<GB>]      the wired memory limit
//   valtzctl ext [list] | enable <id> | disable <id>
//   valtzctl ext pack <manifest.json> <package.valtzext> | show <pkg>
//                | check <pkg>      extension packages (DESIGN §8a)

#include "valtz/assist/attention-map.h"
#include "valtz/base/text.h"
#include "valtz/controller/controller.h"
#include "valtz/fleet/far-lend.h"
#include "valtz-vpipe/far-wire.h"
#include "valtz/media/camera.h"
#include "valtz/ext/extension.h"
#include "valtz/media/model-input.h"
#include "valtz/media/movie.h"
#include "valtz/media/probe.h"
#include "valtz/media/mesh3d.h"
#include "valtz/media/procedural.h"
#include "valtz/media/program-scene.h"
#include "valtz/serve/http.h"
#include "valtz/serve/mcp.h"
#include "valtz/serve/settings.h"
#include "valtz/base/paths.h"

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cmath>
#include <cstdio>
#include <chrono>
#include <thread>
#include <time.h>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <format>
#include <ranges>
#include <fstream>
#include <iostream>
#include <iterator>
#include <deque>
#include <map>
#include <mutex>
#include <readpassphrase.h>
#include <sstream>
#include <set>
#include <string>
#include <vector>

using namespace valtz;
namespace fs = std::filesystem;

namespace {

int
usage()
{
  std::fputs(
      "usage: valtzctl <command> [args]\n"
      "  hw | caps | models\n"
      "  far-lend [--gb N|auto] [--port P] [--key HEX] [--seconds S]\n"
      "         [--files <models root>]  (its copies of a model's files\n"
      "         read for the user off this drive too)\n"
      "         (this Mac's memory lent to another's expert cache, over\n"
      "         Thunderbolt: held until stopped)\n"
      "  far-bench '<valtz-far params json>' [--mb 4,16,64] [--rounds 20]\n"
      "         [--parallel 6]  (memory lent, measured: written, read)\n"
      "  tp-bench '<tensor_parallel json>' [--mb 1,16,64] [--rounds 20]\n"
      "         (a split's link measured, no model: the other Mac runs\n"
      "         the other rank)\n"
      "  families             (Settings > Capabilities: each model family,\n"
      "         its features -- [x] made here -- and every resource it\n"
      "         runs with, where it is: valtz, vpipe or a link)\n"
      "  storage [--sort size|created|name] [--asc|--desc]\n"
      "         (Settings > Storage: what Valtz keeps on the internal\n"
      "         SSD -- models, projects, cache -- each sized, with when it\n"
      "         was made; each list in the order asked, largest first by\n"
      "         default)\n"
      "  link <model-id> <file|folder> | unlink <model-id> [--drawthings]\n"
      "         (a model kept somewhere else -- ComfyUI's, Draw Things',\n"
      "         anywhere -- used from there; its files checked first: the\n"
      "         model found in or around the folder linked, a wrong or\n"
      "         broken one refused. Draw Things .ckpts of its DiT, text\n"
      "         encoder, VAE -- Qwen-Image 2.1, MiniMax H3; a folder of\n"
      "         them -- link those parts alone, the configs and tokenizer\n"
      "         where the model is; --drawthings undoes that)\n"
      "  check <model-id> [file|folder]  (its files checked as a link's\n"
      "         are -- that path's, else where it is installed)\n"
      "  read-speed <model-id> [--seconds S]  (Capabilities' Test Read\n"
      "         Speed: how fast its files come off where it is, read as\n"
      "         the engine loads them (vpipe's pread_into), past the\n"
      "         memory cache -- S seconds of reads at most, 10)\n"
      "  compress <model-id> --bits 8|4 [--keep-original]\n"
      "         (Settings > Capabilities' compress button: the download\n"
      "         replaced by a copy quantized to 8 or 4 bits, its DiT then\n"
      "         its text encoder; download it again for the original.\n"
      "         --keep-original: the copy in use BESIDE the download, to\n"
      "         try first)\n"
      "  compress <model-id> --use compressed|original\n"
      "  compress <model-id> --keep compressed|original\n"
      "         (the two kept: which one runs; one kept, the other\n"
      "         deleted)\n"
      "  micro [model=<id>|auto|off] [names=on|off] [refine=on|off]\n"
      "        [enhance=on|off]\n"
      "         (Settings > Agentic Helper > Micro Agent: the small model\n"
      "         -- LFM3-VL 2B -- naming prompts and their results,\n"
      "         rewriting a Ref2VA clip's words for its 2K pass, and,\n"
      "         asked, enhancing in the helper's place; kept)\n"
      "  micro ask <text> [--image <file>]...   (asked as its tasks are)\n"
      "  plan-writing [people=on|off] [summary=on|off]\n"
      "               [transcript=on|off] [separate=on|off] [tempo=on|off]\n"
      "               [subtitles=on|off] [text=on|off]\n"
      "               [every=auto|<seconds>|<n>/s|<n>f] [size=standard|high|\n"
      "               highest|default] [language=en|zh]\n"
      "         (Settings > Agentic Helper > Plan Writing: Write Plan from\n"
      "         Video's parts, each on or off, and what each needs here;\n"
      "         separate: the voice taken out of the music before it is\n"
      "         heard; every / size: how often and how large the shots\n"
      "         are watched -- auto two frames of the shortest shot,\n"
      "         default the Video Summary's size; language: the plan's\n"
      "         subjects, places, actions, camera and lighting in English\n"
      "         or Simplified Chinese; kept)\n"
      "  assistant [<model-id>|auto] [--keep <seconds>]\n"
      "            [--drafter mtp|dflash] [--bits 8|4]\n"
      "            [--video-every <seconds>|<n>/s|auto]\n"
      "            [--video-size standard|high|highest]\n"
      "            [--context <tokens>|auto]\n"
      "         (Settings > Agentic Helper: the helpers, which is chosen\n"
      "         and which runs, each one's sampler; with an id, that one\n"
      "         chosen -- kept for the app and every later run; --keep:\n"
      "         how long it stays loaded after a request, 0 not at all;\n"
      "         --drafter: what it drafts with -- its MTP head, or a\n"
      "         DFlash 2 drafter held at --bits; --video-every: a video\n"
      "         summary's seconds a frame (0.125-60, or 8/s, 4/s, ...),\n"
      "         auto: by the clip's length, about 80 frames of a short\n"
      "         one -- 40 where memory moves under 200 GB/s -- one a\n"
      "         second (every 2) of a long one; --video-size: its\n"
      "         frames' size, standard 576x320, high 864x480, highest\n"
      "         1152x640 (portrait: turned); --context: its context at\n"
      "         most -- auto, its own as this Mac's memory holds it)\n"
      "  status [--thermal]   (the machine's load, as the app's status bar\n"
      "         shows it: ANE, GPU, memory; --thermal adds whether the GPU\n"
      "         is held back, from a 600 ms sample)\n"
      "  <command> ... --memory   (as it ends: what the engine holds in\n"
      "         memory -- the models kept warm, checkpoints, K/V -- as the\n"
      "         status bar's RAM popover shows it)\n"
      "  probe <file>\n"
      "  new <project.valtz> [name]\n"
      "  info <project.valtz>\n"
      "  paths\n"
      "  onboarding plan [image] [video] [voice] [music] [agent]   (the "
      "intro's setup: starters, downloads, room)\n"
      "  locations [projects|models|cache <dir>|--default [--move|--keep|\n"
      "         --drop]]   (Settings > General > Storage: where the projects,\n"
      "         models and cache are kept -- the models moved there, or kept\n"
      "         where they are and still used; the cache moved, kept or\n"
      "         dropped. A move across drives is copied, counted, then the\n"
      "         old files deleted)\n"
      "  import <project.valtz> [--copy|--link] [--audio-track N] <file>...\n"
      "                          (--audio-track: of a movie with several\n"
      "                          audio tracks, that one alone, from 0)\n"
      "  import --tracks <file>  its audio tracks, as an import reads them\n"
      "  links <project.valtz>\n"
      "  thumb <project.valtz> <asset-id> [px]\n"
      "  recipe <project.valtz> <asset-id>\n"
      "         (what made a derived asset; its timing)\n"
      "  folders <project.valtz>  (the asset list's folders)\n"
      "  folder <project.valtz> add <name> | rename <id> <name> | rm <id>\n"
      "  mv <project.valtz> <asset-id> <folder-id|top>\n"
      "  rename <project.valtz> <asset-id> <name>  (its name in the list;\n"
      "         a prompt's is then kept as its words change, \"\" names it\n"
      "         from its words again)\n"
      "  save <project.valtz> [--as <new.valtz>] | revert <project.valtz>\n"
      "  file <project.valtz> [info | move <path> | tags <a,b> | lock |\n"
      "       unlock | autosave off|generation|5m|1m |\n"
      "       duplicate <path>]   its file: renamed or moved, tagged,\n"
      "       locked, auto-saved (the app's), copied as a project of\n"
      "       its own\n"
      "         (the working copy written to its package, or read back\n"
      "         from it; every command saves as it ends, but --unsaved)\n"
      "  undo <project.valtz> | redo <project.valtz>  (its history of\n"
      "         changes, kept in its working copy between runs)\n"
      "  changes <project.valtz>  (dirty, the history, what the open\n"
      "         found: resumed changes, missing extensions)\n"
      "  rm <project.valtz> <asset-id>  (refused while it is in use)\n"
      "  modify <project.valtz> <asset-id> [name]  (an edited copy to\n"
      "         change instead: a composition of one layer showing it; a\n"
      "         composition or a markup copied)\n"
      "  capture <project.valtz> <asset-id> [--layers 1,2] [name]\n"
      "         (its layers and looks, frozen in a composition)\n"
      "  guide <project.valtz> <clip-id> <seconds> [--model id] [name]\n"
      "  latent <project.valtz> <clip-id> [<tail frames>...]   its kept\n"
      "         latents, and whether each tail is carried by them\n"
      "         (a continuation's guide: the clip's last seconds, rounded\n"
      "         up to a length the model takes -- 17n + 5 frames for H3 --\n"
      "         on a timeline of their own; --continue it)\n"
      "  inpaint-mask <project.valtz> <clip-id> [name]\n"
      "         (an inpaint mask to draw: a timeline of the clip with a\n"
      "         markup over its length -- `layers ... shape|stroke` on it;\n"
      "         what is drawn is made again by `video --mask` it)\n"
      "  grab <project.valtz> <clip-id> <frame> [name]\n"
      "         (a still of the clip's frame: a still composition showing\n"
      "         it from that mark-in)\n"
      "  place <project.valtz> <asset-id> [layer]  (into the project's\n"
      "         composition: layer 0, a new take -- or a layer; another\n"
      "         kind than the project's is not placed)\n"
      "  instantiate <project.valtz> <asset-id> [onto-asset-id] [--at L]\n"
      "         [--offset F]  (a NEW layer showing it, on onto -- else the\n"
      "         project's composition -- above L, or in L when blank; at\n"
      "         timeline frame F; refused into itself)\n"
      "  insert-mark <project.valtz> [onto-comp-id] [--offset F]\n"
      "         (File > Insert Valtz Mark: the mark and its sonic logo on\n"
      "         onto -- else the project's composition, else a 960x544\n"
      "         timeline made for it -- a new layer at frame / page F: a\n"
      "         timeline the clip, a still the mark, a sound the chord)\n"
      "  land <project.valtz> <asset-id> [onto-comp-id] [--at L]\n"
      "         [--offset F | --end | --new-page]\n"
      "         [--fit center|fit|canvas]\n"
      "         (a result landing, as the app places a generation's: a new\n"
      "         layer of onto -- the composition active at Start -- else\n"
      "         a composition of its own, the project's when it has none;\n"
      "         --end: a clip on a timeline after its content, as\n"
      "         Settings' At the End; --new-page: a picture on a still on\n"
      "         a page of its own after the last, as Settings' On a New\n"
      "         Page; --fit: a size other than the canvas's -- centred at\n"
      "         its own (the default), scaled to fit inside, or the canvas\n"
      "         made its size -- as Settings' Size Mismatch)\n"
      "  compose <project.valtz> still|timeline <W>x<H> [--rate N[/D]]\n"
      "         [--project] [name]  (a new composition -- 0x0: sound\n"
      "         alone; --project, or none yet: the project's)\n"
      "  composition <project.valtz> [<comp-id>]  (the project's\n"
      "         composition, or that one made it)\n"
      "  transition <project.valtz> <comp-id> <from> <to>\n"
      "         cut|dissolve|dip-black|dip-white|none  (where two layers\n"
      "         overlap in time; from ends first)\n"
      "  flatten <project.valtz> <asset-id> --asset [name]  (a flat asset\n"
      "         of it, as drawn: a picture, a movie, a sound)\n"
      "  history <project.valtz>  (the generation history: each edit's\n"
      "          base as the model got it, each result, oldest first)\n"
      "  atlas <project.valtz> [--json]  (the project as a graph, left to\n"
      "         right: each asset, the op that made it from its inputs,\n"
      "         a composition's layers into it; column by column, leaves\n"
      "         -- removable -- marked)\n"
      "  gen <project.valtz> [list]  (the Atlas's generate nodes)\n"
      "  gen <project.valtz> add image|video|audio <asset-id...>  (a\n"
      "         generate node: a text its prompt, the rest its row)\n"
      "  gen <project.valtz> link|unlink <node> <asset-id>; order <node>\n"
      "         <asset-id...> (its row); set <node> model=<id>,\n"
      "         preference=speed|balanced|quality,custom=true,width=,\n"
      "         height=,seconds=,seed=,plan=; tune <node> k=v,... (Favor's\n"
      "         Custom, as --tune); start <node> [--no-wait];\n"
      "         duplicate <node>; remove <node>\n"
      "  tunes <project.valtz> [list [<model-id>]]  (Favor's Custom\n"
      "         values saved as TUNE assets: each one's model)\n"
      "  tunes <project.valtz> save <model-id> [--speed|--quality]\n"
      "         [--tune k=v,...] [--lora f[:s]] [--name N]  (Custom as\n"
      "         settled for that model, kept in the Tunes folder)\n"
      "  tunes <project.valtz> show <asset-id> [<model-id>]  (its values;\n"
      "         refused for another model's)\n"
      "  scene <project.valtz> new [name] [--empty] | show <scene> [--json]\n"
      "        | add <scene> cube|cylinder|capsule|cone|sphere|camera|light|\n"
      "          group|<mesh or gaussians asset> [--at x,y,z] [--parent id]\n"
      "        | op <scene> '<json>' | plan <scene>\n"
      "        a 3-D composition (DESIGN 6c): objects in a tree, keyed\n"
      "        (export it with --format glb|ply)\n"
      "  plan <project.valtz> new [name] [--fps 24|25|30000/1001]\n"
      "         [--size WxH] [--ref <asset|file>]...  (a MULTI-SHOT PLAN:\n"
      "         its subjects, actions, camera, guides and segments)\n"
      "  plan <project.valtz> list | show <plan> [--json] |\n"
      "         edit <plan> '<op>' | '[<op>, ...]'  (assist::edit_plan's\n"
      "         ops, one command) | prompt <plan> <segment> |\n"
      "         enhance <plan> <segment> [--lang en|zh] | make <plan> <segment> |\n"
      "         start <plan> [--landing library|timeline|tray] |\n"
      "         assemble <plan>  (segments made in order, each continued\n"
      "         from the take before, then put together on a timeline)\n"
      "  auto   (what the model field's Auto picks, per modality and op)\n"
      "  ext [list]           (extension packages found at launch: each\n"
      "         one's state, what it brings, what was withheld and why)\n"
      "  ext enable <id> | disable <id>  (taken at the next launch)\n"
      "  ext pack <manifest.json> <package.valtzext>  (the manifest, as\n"
      "         authored, written into the package as manifest.cbor)\n"
      "  ext show <package.valtzext|manifest.cbor>  (the manifest as JSON)\n"
      "  ext check <package.valtzext>  (whether this Valtz takes it, and\n"
      "         the manifest as it reads it: upgraded, models withheld)\n"
      "  adjust <project.valtz> <comp-id> [k=v,...]\n"
      "         (the Adjust panel's values on a composition's layer 0 --\n"
      "         applied where it is drawn; none clears them)\n"
      "  crop <project.valtz> <comp-id> [k=v,...] [--layer L]\n"
      "         (the Crop panel: scale, offset_x, offset_y -- canvas widths\n"
      "         / heights, + right / down --, rotate -- degrees, +\n"
      "         clockwise --, pad_r, pad_g, pad_b, pad_a; on the picture's\n"
      "         own canvas -- with --layer, that layer placed on the\n"
      "         stack's frame (0 is layer 0). Applied when a model reads\n"
      "         it or it is exported; none clears it)\n"
      "  keys <project.valtz> <comp-id> adjust|crop|rotate|clip|speed|audio\n"
      "       [--layer L] [--follow-speed on|off]\n"
      "       [--room pre_delay=S,size=0..1]\n"
      "       [--field bass_mono=Hz,crossfeed=0..1] [<frame>:k=v,...]...\n"
      "         (a layer's track: keyframes from its own start, linear\n"
      "         between -- or a key's interp=hold|spline on to the\n"
      "         next, adjust, crop and rotate; adjust keys as for\n"
      "         adjust; crop keys offset_x,\n"
      "         offset_y, scale_x, scale_y (pad_* in any is its\n"
      "         background); rotate keys rotate=degrees; clip keys\n"
      "         clip_t,clip_r,clip_b,clip_l=0..1 (each edge's share cut\n"
      "         off, a pixel kept each way); speed keys\n"
      "         rate=1.5; audio keys volume=0..4,pitch=semitones,\n"
      "         eq_0..eq_9=dB, reverb_mix=0..1 (dry .. all room),\n"
      "         reverb_decay=RT60 s, reverb_damping=0..1, pan=-1..1,\n"
      "         width=0..2, distance=1..16 m. None clears the track;\n"
      "         layer 0 without --layer.\n"
      "         audio --follow-speed on|off: its pitch follows its\n"
      "         speed, as a tape's, or is held; --room: its reverb's\n"
      "         pre-delay (s) and size; --field: its bass mono (a\n"
      "         corner, Hz; 0 off) and crossfeed -- with keys or alone)\n"
      "  trim <project.valtz> <comp-id> [--layer L] [<in> <out>|none]\n"
      "       [--offset F] [--duration F]\n"
      "         (a layer's marks in its source -- frames, a sound's\n"
      "         milliseconds; in a still, the frame shown -- where it\n"
      "         starts on the timeline, how long it runs; 0: its span)\n"
      "  canvas <project.valtz> <asset-id> <W>x<H>|own [--anchor A]\n"
      "          (Canvas Size: the stack on a canvas W x H, anchored at\n"
      "          tl t tr l c r bl b br -- c by default; own: its own)\n"
      "  timeline <project.valtz> <comp-id> <frames>  (0: its layers')\n"
      "  rate <project.valtz> <comp-id> <fps>  (25, 30000/1001: a\n"
      "         timeline's frame rate; what it holds kept where it plays)\n"
      "  program <file.js> -o <out.png|out.mov> [--size WxH]\n"
      "          [--seconds s] [--fps n] [--seed n] [--asset <file>]...\n"
      "          (a PROGRAM drawn: JavaScript in a sandboxed WKWebView --\n"
      "          no project; each --asset a file it reads by name)\n"
      "  program <file.js> -o <out.glb> --scene [--seconds s] [--fps n]\n"
      "          (its three.js scene TAKEN -- intercepted as it renders --\n"
      "          and written as glTF: meshes, cameras, lights, motion)\n"
      "  program <project.valtz> <file.js|program-id> [--size WxH]\n"
      "          [--seconds s] [--fps n] [--seed n] [--name n]\n"
      "          [--asset <file|asset-id>]... [--scene]\n"
      "          (kept as a program, drawn as a picture -- or a clip of\n"
      "          s seconds -- made from it; what the page said. --scene:\n"
      "          its three.js scene made a 3-D composition of Valtz's own,\n"
      "          moving over s seconds)\n"
      "  generate <project.valtz> <prompt> [--model id] [--steps n]\n"
      "        [--transparent]   (a transparent background: Qwen-Image 2.1)\n"
      "           [--seed n] [--size WxH] [--no-preview]\n"
      "           [--speed|--quality] [--tune k=v,...] [--repeat n]\n"
      "           [--base <file|asset-id>] [--ref <file|asset-id>]...\n"
      "           [--mode auto|edit|generate] [--adjust k=v,...]\n"
      "           [--tp '<json>'] (an H3 picture's DiT split: one rank,\n"
      "           as video's --tp)\n"
      "           (files are imported first; --base is the picture to\n"
      "           edit, resampled to the output; --ref pictures are\n"
      "           drawn from as they are -- with only refs, the model\n"
      "           composes a new picture from them; --adjust lays the\n"
      "           Adjust panel on the base first: exposure (stops),\n"
      "           contrast, highlights, shadows, vibrance, saturation,\n"
      "           temperature, tint (-1..1), on a RAW's development;\n"
      "           --repeat makes it n times in this process, the seed\n"
      "           one up each time, each one's phases timed -- the\n"
      "           later ones as the app makes them, kernels tuned)\n"
      "  video <project.valtz> <prompt> [--model id] [--size WxH]\n"
      "        [--frames n | --seconds s] [--fps n] [--steps n]\n"
      "        [--speed|--quality] [--seed n] [--no-turbo] [--repeat n]\n"
      "        [--first <file|asset-id>] [--last <file|asset-id>]\n"
      "        [--tune k=v,...]\n"
      "        [--ref <file|asset-id> [--whole|--latents-only]]...\n"
      "        [--continue <clip>] [--audio-guide <sound>]\n"
      "        [--pin [<picture>]@<frame|1.5s|-1>[:<steps>] ...]\n"
      "        [--chunks N [--chunk-guide F] [--chunk-opening F]]\n"
      "        [--attention <json>] [--pins-follow]\n"
      "        [--control <clip> [--control-strength s]]...  (followed: "
      "H3's ControlNet; several summed)\n"
      "        [--mask <clip|picture|timeline> [--inpaint <clip>]]\n"
      "            (inpainted: the clip made again where the mask is white\n"
      "            -- a drawn mask's clip its own -- kept elsewhere)\n"
      "        [--tail-seconds s] [--latents | --clean] [--through]\n"
      "        [--song-sound]\n"
      "        [--keep-latents] [--regenerate | --no-regenerate]\n"
      "        [--no-preview]\n"
      "        (a clip with its soundtrack, MiniMax H3; the length goes\n"
      "        up to one the model makes -- 17n+5 frames -- and the Turbo\n"
      "        LoRA, when installed, runs 4/6/8 steps; --first is a picture\n"
      "        the clip opens on, cropped to fill the frame, --last one it\n"
      "        ends on (FL2VA: Picture 1 and Picture 2) -- alone, one it\n"
      "        leads up to (L2VA: <Picture 1>). --ref: a\n"
      "        picture, clip or sound to draw on (Ref2VA: a subject, a\n"
      "        motion, a voice, a song; name them <Picture 1>, <Video 1>,\n"
      "        <Audio 1> in the prompt, numbered as the job lists them --\n"
      "        a clip or a sound cut to the clip's length, or --whole;\n"
      "        a RefMod shown to the prompt encoder too, its pictures and\n"
      "        clips decoded, or --latents-only: the video model's alone,\n"
      "        as ComfyUI's Apply H3 RefMod -- no tag, its name in words);\n"
      "        --continue: a clip carried on from its tail (3.75 s, or\n"
      "        --tail-seconds) -- read as a reference, or --latents: from\n"
      "        the latents it kept (Ref2VA carries them; FL2VA, chosen, is\n"
      "        guided through its last 22 frames by them, else by its\n"
      "        tail encoded); --clean: so, its guide CLEANED -- its 22\n"
      "        frames restored by an image edit, their tones kept, their\n"
      "        latents ramped in: a chain's noise fading out over them;\n"
      "        --keep-latents: this clip's kept with it,\n"
      "        for that; --song-sound: the first sound reference is\n"
      "        the clip's soundtrack, as it is -- a music video. Past 768\n"
      "        on its short side a clip from words or pictures is drafted\n"
      "        at 768 and regenerated at the size by Open-H3-Regenerate-\n"
      "        2K where it is installed: --regenerate insists, --no-\n"
      "        regenerate makes it at the size directly; the draft is\n"
      "        decoded for the preview -- \"preview draft\" -- unless\n"
      "        --no-preview, which shows no step either;\n"
      "        VALTZ_DRAFT_OUT=<file> writes its bytes, [F,C,H,W] u8)\n"
      "  audio <project.valtz> <prompt> [--lyrics <file>] [--model id]\n"
      "        [--plan full|melody|off] [--score <file.abc>]\n"
      "        [--max-seconds s] [--steps n] [--speed|--quality]\n"
      "        [--seed n] [--tune k=v,...] [--vae <folder>]\n"
      "        (a song, YuE2: the prompt is its style -- genre, mood,\n"
      "        instruments, voice -- then its lyrics under [Verse] /\n"
      "        [Chorus] headers; none, and the description makes the\n"
      "        music. --lyrics reads them from a file instead. The model\n"
      "        plans a score first (--plan; --score gives one to follow:\n"
      "        a cover) and decides the length, --max-seconds at most;\n"
      "        --vae decodes with another (YuE2-Vae-legacy). A WAV)\n"
      "  audio <project.valtz> <prompt> --model minimax-music3\n"
      "        [--max-seconds s] [--steps n] [--speed|--quality] [--seed n]\n"
      "        (a song, MiniMax-Music3: the prompt is its description --\n"
      "        a line, or its three sections: Global Metadata, Vocal\n"
      "        Details, Arrangement, kept line by line -- then lyrics\n"
      "        under [Verse] / [Chorus] headers, always: music without\n"
      "        words is headers alone, [Instrumental]. No score: no\n"
      "        --plan, no --score. 44.1 kHz, up to 6 min; Fast and Med\n"
      "        hold its flow matching in int8 on an M5. A WAV)\n"
      "  audio <project.valtz> <prompt> --model ace-music-v1-flash\n"
      "        [--plan full|off] [--score <file.abc>] [--max-seconds s]\n"
      "        [--steps n] [--speed|--quality] [--seed n]\n"
      "        [--tune lm_weights=bits4|bits8|bf16,language=zh,...]\n"
      "        (a song by ACE Music -- https://acemusic.ai -- V1 Flash:\n"
      "        the prompt is its description, in sentences -- genre,\n"
      "        mood, tempo, instruments, voice; required -- then lyrics\n"
      "        under [Verse] / [Chorus] headers, a header may carry a\n"
      "        direction, [Verse - soft vocals]; none, an instrumental.\n"
      "        It plans the song and a score (--plan off: none), up to\n"
      "        10 min; 48 kHz. Lyrics not in English: --tune language=,\n"
      "        else Chinese, Japanese, Korean, Russian by their script.\n"
      "        Favor picks the language model: Fast 4-bit, Med Auto, Fine\n"
      "        bf16. ACE Music v1 Flash Community License. A WAV)\n"
      "  audio <project.valtz> <prompt> --model moss-soundeffect-v2\n"
      "        [--max-seconds s] [--speed|--quality] [--seed n]\n"
      "        [--tune cfg_scale=4]\n"
      "        (a SOUND EFFECT, MOSS-SoundEffect v2.0: the whole prompt\n"
      "        is its description -- what makes the sound, where, how\n"
      "        it changes; English or Chinese -- --max-seconds its\n"
      "        length, exactly (10 s unasked, 30 at most). 48 kHz mono;\n"
      "        100 steps, int8 on an M5 at Fast and Med. A WAV)\n"
      "  audio <project.valtz> <prompt> --model moss-tts-v1.5[-w8g64]\n"
      "        [--voice <file|asset>] [--seconds s] [--seed n]\n"
      "        (SPEECH, MOSS-TTS: the prompt is its fields -- lines\n"
      "        \"Instruction: ...\", \"Quality: ...\", \"Sound event: ...\",\n"
      "        \"Ambient sound: ...\", \"Language: ...\" -- then a blank\n"
      "        line and the words, \"[pause 1.5s]\" a pause. --voice: a\n"
      "        sound (or a clip) whose voice it speaks in, cloned from up\n"
      "        to 12 s of it -- with one, Auto picks a speech model.\n"
      "        --seconds: about how long. A 24 kHz mono WAV)\n"
      "  audio <project.valtz> <script> --model drama-3[-int4]\n"
      "        [--voice <file|asset> [--voice-text <words>]]... [--seed n]\n"
      "        (a SCRIPT performed, Fish Audio Drama 3: directions in\n"
      "        brackets where they act -- \"[sighs]\", \"<whisper>\" round\n"
      "        words; a scene a line a turn, \"Name: [direction] line\",\n"
      "        the names its speakers in the order they first speak. Each\n"
      "        --voice is the next speaker's, cloned from its sound and the\n"
      "        words said in it: --voice-text, else its transcript -- Valtz\n"
      "        transcribes it first when it has none. A 44.1 kHz mono WAV)\n"
      "  record --input-volume <mic-id> <0...1>  (a microphone's own input\n"
      "        volume, as System Settings › Sound › Input sets it; then the\n"
      "        sources with theirs)\n"
      "  record --sources | record <project.valtz> [<sound-comp-id>]\n"
      "        [--source id] [--seconds s]  (a microphone -- the default\n"
      "        one without --source -- or the system's audio, \"system\",\n"
      "        recorded into a composition of sound alone: a flat sound,\n"
      "        on its blank layer or a new one; with none, a flat sound\n"
      "        alone; --voice-over <frame> onto any timeline as a new\n"
      "        layer from that frame, --cue-after <s> the picture as if\n"
      "        started s seconds in: the head before it trimmed)\n"
      "  output <project.valtz> [color=rec709|srgb|display-p3|rec2020|\n"
      "        rec2100-pq|rec2100-hlg] [fps=24|30000/1001] [channels=1|2]\n"
      "        [rate=48000]\n"
      "        [intermediate=prores4444xq|prores4444|prores422hq|prores422|\n"
      "        hevc]  (the project's output: what exporting it writes; fps\n"
      "        is its timeline's, set while that is empty; intermediate how\n"
      "        the clips made in it are kept -- ProRes 422 HQ unless set)\n"
      "  camera --sources | camera <project.valtz> [--seconds s]\n"
      "        [--camera id]  (a still -- or, with --seconds, a clip with\n"
      "        the microphone's sound -- taken with a camera: a flat asset)\n"
      "  quantize <model-id>  (a quantized variant made from its source,\n"
      "        as Settings > Capabilities' Quantize: moss-tts-v1.5-w8g64\n"
      "        from moss-tts-v1.5, w8 group-64, into the models folder)\n"
      "  song <project.valtz> <text>  (the prompt as generate_audio reads\n"
      "        it: its style and lyrics)\n"
      "  outline <model> [--row image,video,audio] [--lang zh-Hans]\n"
      "        [--first n|none] [--last n|none] [--seconds s]\n"
      "        (the model's prompt template -- what an empty prompt box\n"
      "        starts from -- written for a reference row holding those\n"
      "        kinds, in order: each named by its tag where it belongs;\n"
      "        a clip's opening and closing pictures by their places in\n"
      "        the row, as the model takes them unless given)\n"
      "  prompts <project.valtz>  (the prompts: each made from, how much)\n"
      "  prompt <project.valtz> add <text> [--name N] | show <id>\n"
      "         | set <id> <text> | new | duplicate <id>\n"
      "         | apply <before> <enhanced> [--from <id>] [--for MODEL]\n"
      "           [--name N]  (a suggestion applied, as the app's Apply:\n"
      "           the words before it kept -- the box's prompt --from --\n"
      "           and the suggestion a prompt made from them, its\n"
      "           upstream; prints both)\n"
      "         (a prompt as an asset: its media named by POSITION in\n"
      "         the reference row -- <valtz_ref_img_0> the first picture,\n"
      "         _vid_ a clip, _aud_ a sound -- and each model told its\n"
      "         own names for them; set is refused once something was\n"
      "         made from it -- duplicate it, and change the copy; new: an\n"
      "         empty one, \"Prompt 1\", to set. @<id> in place of any\n"
      "         prompt uses it;\n"
      "         --prompt-name N on generate, video and audio names the\n"
      "         prompt captured, as --name here: the person's name, kept\n"
      "         as its words change)\n"
      "  classify <file|folder>...  (lora, dit or vae: how a drop is filed)\n"
      "  ASSET OPERATIONS (one protocol: what is done to an asset with\n"
      "  no prompt -- a task, new assets made from it):\n"
      "  ops   (each, what it takes, whether it runs here and on what)\n"
      "  transcribe <project.valtz> <sound|clip-id> [--model ID]\n"
      "         [--language L]  (its speech line by line, the sound\n"
      "         events heard: a text asset made from it, printed)\n"
      "  summarize <project.valtz> <clip-id> [--model ID]\n"
      "         [--every S|<n>/s] [--size standard|high|highest]\n"
      "         (watched by the helper -- a frame every S seconds, at\n"
      "         that size, the settings' by default -- scene by scene,\n"
      "         then whole: a text asset made from it, printed)\n"
      "  separate <project.valtz> <sound-id> [--model ID]  (a song split\n"
      "         into its vocals and its accompaniment: two sounds made\n"
      "         from it, their files printed)\n"
      "  separate-lead <project.valtz> <sound-id> [--model ID]  (a song's\n"
      "         vocals -- best -- or a whole song split into its lead\n"
      "         vocals and its backing vocals, the accompaniment with the\n"
      "         backing: two sounds made from it, their files printed)\n"
      "  depth <project.valtz> <picture|clip-id> [--model ID]\n"
      "         [--option look=gray|color,short_side=768,video_mode=\n"
      "         buffered|unbuffered,window=16]  (a GUIDE: its depth by\n"
      "         Depth Pro 2, grey -- near light, far dark -- as a depth\n"
      "         ControlNet reads it: a picture or clip made from it)\n"
      "  pose <project.valtz> <picture|clip-id> [--model ID]\n"
      "         [--option style=openpose|skeleton,body=,hands=,face=,feet=,\n"
      "         flip_test=,confidence=0.3,keypoint_score=0.3,line_scale=1,\n"
      "         over=black|picture,short_side=768,mirror=,mirror_window=\n"
      "         90]  (a GUIDE: its people's poses -- YOLOX finds them,\n"
      "         Sapiens or RTMW poses them -- drawn as DWPose draws them,\n"
      "         on black; mirror=true: a dancer facing a MIRROR, they and\n"
      "         their reflection read as one -- the figure facing the\n"
      "         camera kept, the other mending it; RTMW or Sapiens 2)\n"
      "  edges <project.valtz> <picture|clip-id> [--option low_threshold=\n"
      "         100,high_threshold=200,...]  (a GUIDE: its edges, Canny)\n"
      "  clay <project.valtz> <picture|clip-id> [--model ID] [--option\n"
      "         subject=people|scene|both,light=left|right|top|front,\n"
      "         depth_model=ID,short_side=768]  (a 2-D CLAY MODEL: grey\n"
      "         clay under one light -- people from Sapiens 2's normals,\n"
      "         where Vision finds them; the scene from a depth model's)\n"
      "  beats <project.valtz> <sound|clip-id>  (its beats found -- vpipe's\n"
      "         beat-track, librosa's tracker, no model -- a text asset\n"
      "         of them, printed, ATTACHED to it: its timelines' layers\n"
      "         have them as events, drags snap to them)\n"
      "  mesh <project.valtz> <picture-id> [--option favor=fast|med|fine,\n"
      "         detail=full|draft,texture=uv|vertex|none,faces=1000000,\n"
      "         texture_size=2048,seed=,clean_up=true,cut_out=auto|keep]\n"
      "         (TO 3D: its object cut out -- Qwen-Image 2.1's own alpha\n"
      "         with clean_up, else Vision's mask -- made a textured mesh\n"
      "         by TRELLIS.2, a .glb asset)\n"
      "  gaussians <project.valtz> <picture-id> [--option favor=,steps=20,\n"
      "         guidance_scale=3,gaussians=262144,seed=,clean_up=true]\n"
      "         (TO 3D: a cloud of 3-D Gaussians by TripoSplat, a .ply)\n"
      "  shots <project.valtz> <clip-id> [--option cut_threshold=0.08,\n"
      "         min_shot_frames=5]  (its SHOTS -- cuts, dissolves, fades --\n"
      "         and the camera in each, by optical flow, no model: a text\n"
      "         asset, attached to it as bookmarks)\n"
      "  plan-from-video <project.valtz> <clip-id> [--name N]\n"
      "         [--segment-seconds 15] [--size WxH] [--language English]\n"
      "         [--plan-language en|zh] [--no-transcribe] [--no-summary]\n"
      "         [--no-tempo] [--no-text]\n"
      "         [--tray]  (a MULTI-SHOT PLAN written from it: its shots\n"
      "         and camera, its people as subjects, what is said and\n"
      "         heard, what each shot shows, its lighting, tempo and\n"
      "         words on screen -- each its own task)\n"
      "  attach-beats <project.valtz> <sound|clip-id> [<beats-id>|none]\n"
      "         (the beats it has, or those attached / taken off)\n"
      "  bookmarks <project.valtz> <sound|clip-id> [<text-id> [on|off]]\n"
      "         (its BOOKMARKS: a transcript's lines and sounds, a video\n"
      "         summary's scenes, attached or taken off -- then each, as\n"
      "         its timelines' layers mark them and drags snap to them)\n"
      "  layers <project.valtz> <picture-id> [add [above] | move <layer> <by>\n"
      "         | show|hide <layer> | lock|unlock <layer>\n"
      "         | separator <layer> on|off  (a track of its own in the\n"
      "         timeline's track view)\n"
      "         | source <layer> <picture-id>\n"
      "         | rename <layer> <name> | remove <layer>\n"
      "         | markup [selected...] | merge <layer> <layer>\n"
      "         | mask <layer> on|off\n"
      "         | stroke <layer> <x,y;x,y;...>\n"
      "                 [r=8,soft=0.5,color=#rrggbbaa,erase]\n"
      "         | shape <layer> line|rect|ellipse <x0,y0,x1,y1>\n"
      "                 [stroke=#..,fill=#..,width=4]\n"
      "         | text <layer> <x,y|x0,y0,x1,y1> <text> [font=Name,size=48,\n"
      "                 bold,italic,underline,color=#..]\n"
      "                 (a box: wrapped in it, the lines that fit whole;\n"
      "                 align=left|center|right|justified, spacing=1.4)\n"
      "         | style <layer> <object-id> <options>  (a text's or\n"
      "                 shape's: color, fill, width, font, size, bold,\n"
      "                 italic, align, spacing, and effects -- shadow[=#..\n"
      "                 |none],shadow_blur=,shadow_x=,shadow_y=, glow[=#..\n"
      "                 |none],glow_radius=; a gradient -- gradient=linear|\n"
      "                 radial|none,stops=#..@0/#..@1,from=u:v,to=u:v;\n"
      "                 a line's or outline's dash=dashed|dotted|solid, a\n"
      "                 line's arrows=start|end|both|none; any one's\n"
      "                 rotate=<degrees> and flip=h|v|hv|none, about its\n"
      "                 middle; text and shape take them too; a shape's\n"
      "                 WORDS text=<words>,text_color=#..,size=,font=,\n"
      "                 align= (centred in it); a line's or path's point\n"
      "                 ANCHORED anchor<point>=<object-id>:<connector-id>\n"
      "                 -- anchor0= a line's start, anchor1= its end --\n"
      "                 or =none: free)\n"
      "         | shape <layer> polygon <x,y;x,y;x,y...> [options]\n"
      "                 (a polygon through its corners; a PATH -- the\n"
      "                 curvature pen's: smooth=all, or smooth=1+3 the\n"
      "                 points from 1 the curve passes through without a\n"
      "                 turn; open, a curve not closed: two points or more)\n"
      "         | arrange <layer> <how> <object-id...>  (the order:\n"
      "                 to-top|to-bottom|up|down; lined up: left|center|\n"
      "                 right|top|middle|bottom -- one object on the\n"
      "                 canvas; spaced: distribute-h|distribute-v)\n"
      "         | connectors <layer> add|remove <object-id...>  (a\n"
      "                 line's, shape's or path's CONNECTORS: the middle\n"
      "                 of each segment, four round an ellipse -- or none:\n"
      "                 what was anchored to them free where it is)\n"
      "         | materialize <layer> [object-id...]\n"
      "         | duplicate <layer> [name]  (a copy right above it: a\n"
      "                 markup's drawing and objects its own)\n"
      "         | drawing <layer>  (the file its painted pixels are in)\n"
      "         | paste-drawing <layer> <png> [dx dy]  (floating, lifted)\n"
      "         | clear-drawing <layer> [x,y] | drawing-at <layer> <x,y>\n"
      "         | lift-drawing <layer> <x,y>  (an object, moved as one)\n"
      "         | place-drawings <layer>  (the lifted ones laid back: one\n"
      "                 touching another, the two are one drawing)\n"
      "         | split <layer> <frame> | slide <layer> <frame>\n"
      "         | stretch <layer> <frames> | move-key <layer> <from> <to>\n"
      "         | group <layer>... [--name N] | ungroup <folder>\n"
      "         | place <layer> <above-layer|bottom> [folder]\n"
      "         | pages <layer> <first> [count]] [--page P]\n"
      "         (a picture's layer stack, top first; \"\" is the bottom one.\n"
      "         markup: the layer the toolbar draws on, made when needed.\n"
      "         On a still with pages: --page P (from 1) puts a new layer\n"
      "         -- add, markup -- on that page alone; pages: the layer on\n"
      "         <count> pages from <first>, no count to the last. On a\n"
      "         timeline: markup --frame F, drawn at frame F (a new layer\n"
      "         from there, a second long, as any still put on one).\n"
      "         split: a raw clip or sound cut at a timeline frame in two\n"
      "         parts, each a composition, on the layer and one above it;\n"
      "         slide: where the layer starts, a timeline's length grown;\n"
      "         stretch: a still's -- picture, markup -- length, frames;\n"
      "         move-key: the layer's key at <from> -- frames from its\n"
      "         start, every track keyed there -- moved to <to>, as the\n"
      "         timeline's key is dragged)\n"
      "  pages <project.valtz> <still-id> [add [--after P] [--count N]\n"
      "         | remove <P>]  (a still's pages, from 1: drawn a page at a\n"
      "         time; a new page continues what runs across it, its keys\n"
      "         -- keys <still> crop 0:... count a layer's pages from its\n"
      "         first, as frames -- where their pages went; export writes\n"
      "         one file a page, name-1.png, name-2.png ...)\n"
      "  flatten <project.valtz> <picture-id> -o <file.png> [--page P]\n"
      "  tuning <model-id> [--speed|--quality] [--edit] [--continues]\n"
      "         [--size WxH: a clip's, past 768P its two passes]\n"
      "         [--tune k=v,...]\n"
      "         [--turbo none|<id>|<file>] [--lora <file>[:scale][@1|@2]]...\n"
      "         [--dit <file|folder>] [--vae <file|folder>]\n"
      "         [--dial <file>[:strength] | --dial <file>@x:s,x:s,...]...\n"
      "         (Favor's options for the model -- their values at the\n"
      "         preference, with --tune's laid on as Custom does, their\n"
      "         ranges and what this Mac can have; --continues: as for a\n"
      "         clip continued, its continuation presets. --tune on\n"
      "         generate and video sets them: steps, hyperflow, vdn,\n"
      "         sol_attn, sol_threshold, sol_tau, sage_attn,\n"
      "         sage_pv8, sage_pv8_all_rows, i8_gemm, i8_gemm_tier,\n"
      "         motion_cache, video_shift, audio_shift, shift --\n"
      "         true/false, a number or a word (i8_gemm_tier=accurate|\n"
      "         fast|token|token_plain, sol_threshold=diag|exact); H3's\n"
      "         sol_tau a value a step too (sol_tau=1.0,1.5,1.75); a\n"
      "         clip past 768P its refine's after regenerate_\n"
      "         (regenerate_sol_tau=1.75); --turbo the catalog's\n"
      "         few-step LoRA off (none) or on, or a file in its place;\n"
      "         --lora adds one -- eight run, the first on -- at its\n"
      "         scale, -2..2 (1 unsaid; negative subtracts the LoRA);\n"
      "         --dial a MiniMax H3 Dial (MATLOWAI/H3-Dials) at a\n"
      "         strength -3..3, or a clip's SCHEDULE of strengths over\n"
      "         its time, x 0..1 its first frame to its end, linear\n"
      "         between, two points at least)\n"
      "  train <model-id> <picture|folder>... --name N [--trigger T]\n"
      "         [--steps N] [--epochs N] [--rank N] [--resolution 512,768]\n"
      "         [--lr X] [--optimizer adamw|prodigy|lion|sgd]\n"
      "         [--schedule constant|linear|cosine|cosine_restarts]\n"
      "         [--repeats N] [--batch N] [--seed N] [--save-every N]\n"
      "         [--preview <prompt>]... [--template T] [--flip] [--i8]\n"
      "         [--save-after s] [--preview-after s] [--stop-after s]\n"
      "         (a LoRA trained on the pictures -- Qwen-Image 2.1 --\n"
      "         into <models>/trained/<name>/: each picture's caption its\n"
      "         .txt beside it; stopped, the same name resumes it)\n"
      "  trained [rm <name> | end <name>]  (the runs kept; end: its\n"
      "         resume state deleted, its latest checkpoint its adapter)\n"
      "  export <project.valtz> <asset-id|file> --format F -o <file>\n"
      "         [--quality 1..100]\n"
      "         [--bitrate 20M] [--max-bitrate 30M] [--video-quality 0..1]\n"
      "         [--keyframes <seconds>] [--b-frames on|off]\n"
      "         [--profile baseline|main|high|main10] [--level 4.1]\n"
      "         [--entropy cabac|cavlc] [--prores 4444xq|422|422lt|...]\n"
      "         [--prompt-and-seed]\n"
      "          (a file is imported first -- a video linked in place;\n"
      "          --quality is a JPEG's, 90 by default; the rest a movie's\n"
      "          encoding: H.264's / HEVC's rate, keyframes, B-frames,\n"
      "          profile, level, entropy; ProRes's flavour;\n"
      "          --prompt-and-seed: the one generation it shows -- its\n"
      "          words in the file's description, its seed in its\n"
      "          comment, as Preview shows them -- none for several)\n"
      "  export --formats\n"
      "  enhance <prompt> [--video|--audio] [--model id] [--mode m]\n"
      "          [--size WxH] [--seconds s] [--frames n] [--partial]\n"
      "          [--no-mtp] [--assistant <id>] [--repeat <n>] [--speed]\n"
      "          [--lang en|zh]  (written in, for a model that reads both)\n"
      "          [--form json|plain]  (Ideogram 4.6's caption, or words)\n"
      "          [--project <project.valtz> [--base <file|asset-id>]\n"
      "           [--ref <file|asset-id>]... [--first <file|asset-id>]\n"
      "           [--last <file|asset-id>] [--continue <clip>]\n"
      "           [--song-sound]]\n"
      "          (--no-mtp: the assistant decodes without its MTP\n"
      "          head, to compare; the same reply, slower. --speed:\n"
      "          what it read and wrote, how fast, its drafter's share.\n"
      "          --assistant: that catalog assistant, not the one\n"
      "          chosen, for this run (valtzctl assistant to choose).\n"
      "          --model: the model the prompt is for -- one whose\n"
      "          makers publish a rewriter (Qwen-Image 2.1) gets theirs,\n"
      "          shown an edit's pictures; name them <image1>.. in the\n"
      "          prompt, the base first. --audio: a song, written by\n"
      "          the song writer of Auto's model (YuE2's; with --model\n"
      "          minimax-music3, its sectioned description; with --model\n"
      "          ace-music-v1-flash, its description in sentences) to\n"
      "          --seconds.\n"
      "          --video: a clip written to MiniMax H3's own guide --\n"
      "          from words, opening on --first (ending on --last:\n"
      "          FL2VA; --last alone: L2VA), or from references (Auto's\n"
      "          Ref2VA) -- --frames\n"
      "          long)\n"
      "  upscale <project> <composition> [--layer L] [--model id]\n"
      "          [--seed n] [--prompt words]   the layer's clip rendered\n"
      "          at its scale (FlashVSR; open-h3-regenerate-2k: refined\n"
      "          against the words -- what made it, else its summary),\n"
      "          the layer then showing it at scale 1\n"
      "  upscaler [<model-id> [k=v,...] [--reset]]   Settings >\n"
      "          Upscaling: each upscaler's int8 GEMM, Sage, Sol (on|off),\n"
      "          kept for every later upscale\n"
      "  upscaler use <model-id> | auto [video|image]   the upscaler\n"
      "          Render Upscaled runs for its kind (auto: the best\n"
      "          installed -- FlashVSR+ Turbo, then Base, then 1.1)\n"
      "  interpolate <project> <composition> --layer L [--fps n]\n"
      "          [--model id]   the layer's clip at the rate its timeline\n"
      "          shows it (the timeline's over its slowest speed, or n):\n"
      "          its frames between its own made by RIFE, its length\n"
      "          and sound kept, the layer then showing it\n"
      "  interpolator [<model-id> [k=v,...] [--reset]]   Settings >\n"
      "          Temporal Resampling: each RIFE's flow_scale (auto |\n"
      "          quarter | half | full | double | quadruple) and\n"
      "          scene_threshold (0-1; 0 never cut)\n"
      "  interpolator use <model-id> | auto   the one Render\n"
      "          Interpolated runs (auto: the best installed, 4.25 first)\n"
      "  intent <text> [--image name]...\n"
      "  serve [--show-token] | serve set <key>=<value>,... | serve token\n"
      "        | serve run [--project <pkg>] [--port N] [--lan]\n"
      "            [--mcp-only | --provider-only]\n"
      "        VALTZ AS A SERVER (Settings > Valtz Server): the MCP server\n"
      "        and the inference provider -- set: mcp, provider, port, lan,\n"
      "        mcp_review, mcp_tools (full|chat), mcp_enhance\n"
      "        (client|helper: who writes enhance_prompt's prompts),\n"
      "        mcp_procedural (client|helper: who writes make_program's\n"
      "        programs),\n"
      "        default_model,\n"
      "        any_model, thinking (off|on), media, results (server|front)\n"
      "        (saved; the app listens as they say at its next launch);\n"
      "        run: listening here until interrupted\n"
      "  mcp [--port N] [--host H]   an MCP client's stdio bridge to the\n"
      "        server Valtz runs (Codex: command = valtzctl, args = [mcp])\n"
      "  fleet [status] [--json] | fleet browse [--seconds N]\n"
      "        | fleet create|join <name> [--discoverable]\n"
      "        | fleet set [name=N] [discoverable=on|off]\n"
      "            [accept=always|ask|never]\n"
      "            [schedule=mon-fri@09:00-18:00|off]\n"
      "            [send_weights=on|off] [lend=auto|off|<GB>]\n"
      "            (lend: this Mac's memory lent to a member's expert\n"
      "            cache over Thunderbolt -- what it can spare when asked)\n"
      "            (send_weights: a job with Custom's own LoRAs, DiT or\n"
      "            VAE goes to a member too, its files copied there\n"
      "            first where it has the disk; off: such jobs run here)\n"
      "        | fleet offload [<task|model> never|local-first|\n"
      "            fleet-first|always|default]\n"
      "        | fleet share [<task|model> on|off]\n"
      "        | fleet leave | fleet connect <host:port>\n"
      "        | fleet serve [--seconds N]\n"
      "        | fleet thunderbolt [--json]\n"
      "        | fleet pair <member>|off [rdma=on|off]\n"
      "            [share=auto|<0..0.95>] [decode=auto|here|there]\n"
      "         (pair: a MiniMax H3 clip that may be split runs half on\n"
      "         the member over the Thunderbolt cables between them --\n"
      "         thunderbolt shows the cables found; VALTZ_SPLIT=0 for\n"
      "         one run whole. decode=auto: both Macs decode it, each\n"
      "         its share, where both can (else, as past 768P, the\n"
      "         faster GPU); here / there: one Mac alone)\n"
      "         (the FLEET: Valtz on the Macs of one network as one --\n"
      "         a fleet's name and secret (asked for unechoed, or\n"
      "         $VALTZ_FLEET_SECRET), discoverable or not, taking jobs\n"
      "         or not; serve: a member at work until stopped. --fleet\n"
      "         on any command: a job this Mac cannot run, or not now,\n"
      "         goes to a member that can -- or as `fleet offload` says,\n"
      "         per task (generate-image, ..., chat) and per model;\n"
      "         `fleet share`: what this Mac offers the others.\n"
      "         $VALTZ_FLEET_CONFIG: another member's configuration --\n"
      "         two on one Mac)\n"
      "  agent <project> <request> [--auto] [--backend helper|cloud]\n"
      "        [--composition <id>] [--ref <file|asset-id>]... [--speed]\n"
      "        [--assistant <id>] [--skills full|chat|procedural|none]\n"
      "        [--size WxH] [--seconds s] [--fps n] [--scene]  (procedural:\n"
      "        what its programs are drawn at unless asked otherwise;\n"
      "        --scene: a 3-D scene, its three.js taken as Valtz's own)\n"
      "        | agent tools | agent settings [backend=helper|cloud]\n"
      "            [helper=<id>|same] [memory=64|128|192|<GB>|none]\n"
      "            [expert_cache=<GB>|auto] [i8_prefill=auto|on|off]\n"
      "            [ngram=on|off] [review=on|off] [lease=<s>]\n"
      "            [provider=anthropic|openai|openai-compatible]\n"
      "            [model=<id>] [base_url=<url>]\n"
      "            [max_tokens=<n>] [context=<tokens>] [compact=on|off]\n"
      "        | agent key <provider> [--remove]\n"
      "         (the AGENT: the request worked on in the project by the\n"
      "         helper -- or a fleet member's, or a cloud model -- calling\n"
      "         the editor's tools; each step asked for at the terminal\n"
      "         unless --auto. settings helper: the model it thinks with\n"
      "         here -- DeepSeek V4.1 Flash, a Qwen -- same: the Agentic\n"
      "         Helper's; memory: the most that model may hold, its expert\n"
      "         cache sized within it; ngram: Flash-Next's n-gram table\n"
      "         held in memory where it fits (38 GB more held, prompts\n"
      "         read faster). key: a cloud provider's API key,\n"
      "         asked for unechoed, kept in the Keychain. --skills:\n"
      "         full the editor's tools, one such agent a project; chat\n"
      "         looks and adds to Assets; none: words alone)\n"
      "  download <model-id> [--hf-token] [--from <source>]\n"
      "          [--pause-after <s> | --cancel-after <s>]\n"
      "        | download <model-id> --cancel\n"
      "        | download <model-id> --plan [--choose <id>,...]\n"
      "            [--with <id>,...]   what it needs to run here, its\n"
      "            choices, extras, alternatives and add-ons (a video\n"
      "            model's 2K pass): nothing downloaded\n"
      "          (--hf-token: asks for a Hugging Face access token, not\n"
      "          echoed, for a GATED model -- used for this download only,\n"
      "          kept nowhere; without it, $HF_TOKEN, or vpipe asks when\n"
      "          Hugging Face refuses. --pause-after: stopped s in, what\n"
      "          came down kept -- `download` again goes on from there;\n"
      "          --cancel-after: stopped and deleted; --cancel alone: what\n"
      "          a paused download left, deleted. --from: where from,\n"
      "          one of `sources` -- the one chosen without it -- or\n"
      "          fleet:<member>: COPIED from that member of the fleet,\n"
      "          over each Thunderbolt cable to it, several streams a\n"
      "          cable (else its network address); fleet:<member>@8bit\n"
      "          (@4bit) its COMPRESSED copy, kept here as one)\n"
      "  sources [<name>]   where downloads come from -- vpipe's sources,\n"
      "          the one chosen (Settings > Capabilities' Download From);\n"
      "          a name chooses it for later downloads, the app's too\n"
      "  versions [<id> [<version>|auto]]   a model's VERSIONS (the Turbo\n"
      "          LoRAs'): the one that runs; one chosen, or auto (the\n"
      "          newest here) -- Settings > Capabilities' version pop-up\n"      "  wired [auto|<GB>]  the WIRED memory local models may hold -- the\n"
      "          helper, the agent, picture, clip and sound models\n"
      "          (Settings > General > Memory): Automatic, the limit in\n"
      "          force, what is wired now; GB sets one (8, 12.5), auto\n"
      "          gives it back to vpipe, the app's too\n"
      "  repro [autotune=on|off] [ane_split=auto|locked]  REPRODUCIBILITY\n"
      "          (Settings > General): picture, clip and sound models'\n"
      "          kernels chosen by timing as they load (on) or the ones\n"
      "          believed fastest here, nothing timed (off); the Neural\n"
      "          Engine's share of a feed-forward balanced by timing (auto)\n"
      "          or locked at this Mac's share -- the app's too\n"
      "  names [type|summary]  NAMES OF GENERATED ASSETS (Settings >\n"
      "          General > Generations): by their kind and a number\n"
      "          (\"Image 3\") or by their prompt summed up and a number\n"
      "          (\"Fox in Snow 2\", the default) -- by the micro agent\n"
      "          where it names, else the Agentic Helper; the app's too\n",
      stderr);
  return 2;
}

int
fail(const Error& e)
{
  std::fprintf(stderr, "valtzctl: %s: %s\n", to_str(e.code),
               e.message.c_str());
  return 1;
}

// --tune's "sol_attn=true,steps=6,sol_tau=1.2": Favor's Custom values. A
// number after a number's own comma continues it, a SCHEDULE -- a value
// a step: "sol_tau=1.0,1.5,1.75" (H3's Sol threshold).
Json
tune_spec(const std::string& spec)
{
  Json out = Json::object();
  std::string last, written;  // the key a number was given last, as typed
  std::size_t at = 0;
  while (at < spec.size()) {
    std::size_t end = spec.find(',', at);
    if (end == std::string::npos) {
      end = spec.size();
    }
    const std::string kv = spec.substr(at, end - at);
    at = end + 1;
    const auto eq = kv.find('=');
    if (eq == std::string::npos) {
      char* rest = nullptr;
      std::strtod(kv.c_str(), &rest);
      if (!last.empty() && !kv.empty() && rest && *rest == '\0') {
        written += "," + kv;
        out[last] = written;
      }
      continue;
    }
    const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
    // A number as one; any other word as it is (i8_gemm_tier=token).
    char* rest = nullptr;
    const double d = std::strtod(v.c_str(), &rest);
    const bool number = !v.empty() && rest && *rest == '\0';
    last = number ? k : std::string();
    written = v;
    if (v == "true" || v == "on" || v == "yes") {
      out[k] = true;
    } else if (v == "false" || v == "off" || v == "no") {
      out[k] = false;
    } else if (!number) {
      out[k] = v;
    } else if (v.find('.') != std::string::npos) {
      out[k] = d;
    } else {
      out[k] = std::atoi(v.c_str());
    }
  }
  return out;
}

// "#rrggbb" or "#rrggbbaa" as [r, g, b, a], 0..1; null when it is not.
Json
rgba_arg(const std::string& v)
{
  if (v.size() != 7 && v.size() != 9) {
    return Json();
  }
  if (v[0] != '#') {
    return Json();
  }
  Json c = Json::array();
  for (std::size_t i = 1; i < v.size(); i += 2) {
    c.push_back(std::strtol(v.substr(i, 2).c_str(), nullptr, 16) / 255.0);
  }
  if (c.size() == 3) {
    c.push_back(1.0);
  }
  return c;
}

// "k=v,flag,..." as an object: flags true, numbers as numbers.
Json
options_arg(const std::string& v)
{
  Json out = Json::object();
  std::size_t start = 0;
  while (start <= v.size()) {
    const auto end = v.find(',', start);
    const std::string part = v.substr(start, end - start);
    if (const auto eq = part.find('='); eq != std::string::npos) {
      const std::string k = part.substr(0, eq), val = part.substr(eq + 1);
      char* rest = nullptr;
      const double d = std::strtod(val.c_str(), &rest);
      out[k] = rest && *rest == 0 && !val.empty() ? Json(d) : Json(val);
    } else if (!part.empty()) {
      out[part] = true;
    }
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
  return out;
}

// A markup object's STYLE from its options (media/markup.h): a text's
// align= and spacing=, color= (a text's, a line's, an outline's), fill=,
// width=, size=, font=, bold, italic; and its EFFECTS -- shadow (or
// shadow=#rrggbbaa; none takes it off) with shadow_blur=, shadow_x=,
// shadow_y= (pixels, y down), and glow (=#rrggbbaa | none) with
// glow_radius= -- the glow kept inside the shadow, as the app keeps them.
void
style_opts(Json& obj, const Json& o)
{
  const auto kind = jget<std::string>(obj, "kind", "");
  const bool text = kind == "text";
  // A shape's WORDS (text=, empty: none) and their colour, set in it.
  const bool shape = kind == "rect" || kind == "ellipse" ||
                     kind == "polygon";
  if (shape && o.contains("text")) {
    const auto words = o["text"].is_string() ? o["text"].get<std::string>()
                                             : std::string();
    if (words.empty()) {
      obj.erase("text");
    } else {
      obj["text"] = words;
    }
  }
  if (Json tc = rgba_arg(jget<std::string>(o, "text_color", ""));
      shape && !tc.is_null()) {
    obj["text_color"] = tc;
  }
  const bool words = text || (shape && obj.contains("text"));
  if (words && o.contains("align")) {
    obj["align"] = jget<std::string>(o, "align", "left");
  }
  if (words && o.contains("spacing")) {
    obj["line_spacing"] = jget(o, "spacing", 1.0);
  }
  // Its points ANCHORED: anchor<point>=<object>:<connector> (none: free).
  if (kind == "line" || kind == "polygon") {
    std::map<int, Json> by_point;
    for (const auto& a : jget(obj, "anchors", Json::array())) {
      by_point[jget(a, "point", 0)] = a;
    }
    for (const auto& [k, v] : o.items()) {
      if (!k.starts_with("anchor") || k.size() == 6) {
        continue;
      }
      const int point = std::atoi(k.c_str() + 6);
      const auto spec = v.is_string() ? v.get<std::string>() : "";
      const auto colon = spec.find(':');
      if (colon == std::string::npos) {
        by_point.erase(point);
      } else {
        by_point[point] = {{"point", point},
                           {"to", spec.substr(0, colon)},
                           {"connector", spec.substr(colon + 1)}};
      }
    }
    Json kept = Json::array();
    for (auto& [k, a] : by_point) {
      kept.push_back(std::move(a));
    }
    if (kept.empty()) {
      obj.erase("anchors");
    } else {
      obj["anchors"] = std::move(kept);
    }
  }
  if (Json col = rgba_arg(jget<std::string>(o, "color", ""));
      !col.is_null()) {
    obj["stroke"] = col;
  }
  if (Json f = rgba_arg(jget<std::string>(o, "fill", "")); !f.is_null()) {
    obj["fill"] = f;
  }
  if (o.contains("width")) {
    obj["width"] = jget(o, "width", 4.0);
  }
  // A line's or outline's dashes (dash=dashed|dotted|solid), a line's
  // arrowheads (arrows=start|end|both|none).
  if (!text && o.contains("dash")) {
    const auto d = jget<std::string>(o, "dash", "solid");
    if (d == "dashed" || d == "dotted") {
      obj["dash"] = d;
    } else {
      obj.erase("dash");
    }
  }
  if (jget<std::string>(obj, "kind", "") == "line" && o.contains("arrows")) {
    const auto a = jget<std::string>(o, "arrows", "none");
    if (a == "start" || a == "end" || a == "both") {
      obj["arrows"] = a;
    } else {
      obj.erase("arrows");
    }
  }
  // Its turn (rotate=<degrees>, + clockwise) and flips (flip=h|v|hv|
  // none), about its middle.
  if (o.contains("rotate")) {
    const double r = jget(o, "rotate", 0.0);
    if (r != 0) {
      obj["rotate"] = r;
    } else {
      obj.erase("rotate");
    }
  }
  if (o.contains("flip")) {
    const auto f = jget<std::string>(o, "flip", "none");
    obj.erase("flip_x");
    obj.erase("flip_y");
    if (f.find('h') != std::string::npos) {
      obj["flip_x"] = true;
    }
    if (f.find('v') != std::string::npos) {
      obj["flip_y"] = true;
    }
  }
  if (words) {
    Json font = jget(obj, "font", Json::object());
    if (o.contains("font")) {
      font["family"] = jget<std::string>(o, "font", "Helvetica Neue");
    }
    if (o.contains("size")) {
      font["size"] = jget(o, "size", 48.0);
    }
    for (const char* k : {"bold", "italic", "underline"}) {
      if (o.contains(k)) {
        font[k] = jget(o, k, false);
      }
    }
    obj["font"] = font;
  }
  // A GRADIENT: gradient=linear|radial|none, its colours
  // stops=#rrggbbaa@0/#rrggbbaa@1 (two at least; none given: the
  // object's colour to white), its ends from=u:v, to=u:v in its box's
  // units.
  if (o.contains("gradient") || o.contains("stops") ||
      o.contains("from") || o.contains("to")) {
    const auto kind = jget<std::string>(
        o, "gradient", jget<std::string>(jget(obj, "gradient", Json()),
                                         "kind", "linear"));
    if (kind == "none") {
      obj.erase("gradient");
    } else if (jget<std::string>(obj, "kind", "") != "line") {
      Json g = jget(obj, "gradient", Json::object());
      g["kind"] = kind == "radial" ? "radial" : "linear";
      if (o.contains("stops")) {
        Json stops = Json::array();
        const auto spec = jget<std::string>(o, "stops", "");
        std::size_t at = 0;
        while (at <= spec.size()) {
          const auto end = spec.find('/', at);
          const auto one = spec.substr(at, end - at);
          if (const auto a = one.find('@'); a != std::string::npos) {
            if (Json c = rgba_arg(one.substr(0, a)); !c.is_null()) {
              stops.push_back({{"at", std::atof(one.c_str() + a + 1)},
                               {"color", c}});
            }
          }
          if (end == std::string::npos) {
            break;
          }
          at = end + 1;
        }
        g["stops"] = std::move(stops);
      }
      if (jget(g, "stops", Json::array()).size() < 2) {
        const Json own = jget<std::string>(obj, "kind", "") == "text"
                             ? jget(obj, "stroke", Json::array({0, 0, 0, 1}))
                             : jget(obj, "fill", Json::array({0, 0, 0, 1}));
        g["stops"] = Json::array({{{"at", 0}, {"color", own}},
                                  {{"at", 1},
                                   {"color", Json::array({1, 1, 1, 1})}}});
      }
      for (const char* k : {"from", "to"}) {
        if (o.contains(k)) {
          const auto v = jget<std::string>(o, k, "");
          const auto c = v.find(':');
          if (c != std::string::npos) {
            g[k] = {std::atof(v.c_str()), std::atof(v.c_str() + c + 1)};
          }
        }
      }
      obj["gradient"] = std::move(g);
    }
  }
  Json fx = jget(obj, "effects", Json::array());
  auto replace = [&](const std::string& kind, Json made) {
    Json out = Json::array();
    for (const auto& e : fx) {
      if (jget<std::string>(e, "kind", "") != kind) {
        out.push_back(e);
      }
    }
    if (!made.is_null()) {
      out.push_back(std::move(made));
    }
    fx = std::move(out);
  };
  for (const std::string kind : {"shadow", "glow"}) {
    if (!o.contains(kind)) {
      continue;
    }
    const Json v = o[kind];
    if (v.is_string() && v.get<std::string>() == "none") {
      replace(kind, Json());
      continue;
    }
    Json col = v.is_string() ? rgba_arg(v.get<std::string>()) : Json();
    if (col.is_null()) {
      col = kind == "glow" ? jget(obj, "stroke", Json::array({1, 1, 1, 1}))
                           : Json::array({0, 0, 0, 0.5});
    }
    replace(kind, kind == "glow"
                      ? Json{{"kind", "glow"}, {"color", col},
                             {"radius", jget(o, "glow_radius", 12.0)}}
                      : Json{{"kind", "shadow"}, {"color", col},
                             {"blur", jget(o, "shadow_blur", 8.0)},
                             {"dx", jget(o, "shadow_x", 4.0)},
                             {"dy", jget(o, "shadow_y", 4.0)}});
  }
  Json ordered = Json::array();
  for (const auto& e : fx) {
    if (jget<std::string>(e, "kind", "") == "glow") {
      ordered.push_back(e);
    }
  }
  for (const auto& e : fx) {
    if (jget<std::string>(e, "kind", "") != "glow") {
      ordered.push_back(e);
    }
  }
  if (ordered.empty()) {
    obj.erase("effects");
  } else {
    obj["effects"] = std::move(ordered);
  }
}

// "a,b;c,d;..." as numbers.
std::vector<double>
numbers_arg(const std::string& v)
{
  std::vector<double> out;
  std::string n;
  for (char ch : v + ";") {
    if (ch == ',' || ch == ';') {
      if (!n.empty()) {
        out.push_back(std::atof(n.c_str()));
      }
      n.clear();
    } else {
      n += ch;
    }
  }
  return out;
}

// --turbo none|<catalog id>|<file> and --lora <file>[:scale]: the LoRA
// list, as Custom's panel sets it. --turbo turns the catalog's Turbo LoRA
// off (none) or on, or puts a file first, on; each --lora is added, on,
// after the Turbo LoRA -- two on at most, the first ones (vpipe's slots).
void
must_exist(const std::string& flag, const std::string& path)
{
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    std::fprintf(stderr, "valtzctl: %s %s: no such file or folder\n",
                 flag.c_str(), path.c_str());
    std::exit(2);
  }
}

bool
lora_arg(Json& tuning, const std::string& flag, const std::string& v)
{
  if (!tuning.is_object()) {
    tuning = Json::object();
  }
  if (flag == "--turbo") {
    tuning["turbo"] = v == "none" ? Json(false) : Json(v);
    return true;
  }
  // --dit / --vae <file|folder>: a community checkpoint, on, in place of
  // the model's own part.
  if (flag == "--dit" || flag == "--vae") {
    const char* list = flag == "--dit" ? "dits" : "vaes";
    if (!tuning.contains(list)) {
      tuning[list] = Json::array();
    }
    must_exist(flag, v);
    tuning[list].push_back({{"path", v}, {"on", true}});
    return true;
  }
  // --dial <file>[:strength] -- a DIAL (MiniMax H3's steering) at a
  // constant strength (-2..2), or <file>@x:s,x:s,... its SCHEDULE over
  // the clip's time (x 0 its first frame .. 1 its end).
  if (flag == "--dial") {
    Json d = {{"on", true}};
    std::string path = v;
    if (const auto at = v.rfind('@'); at != std::string::npos) {
      path = v.substr(0, at);
      Json pts = Json::array();
      std::string rest = v.substr(at + 1);
      for (std::size_t i = 0; i <= rest.size();) {
        const std::size_t j = std::min(rest.find(',', i), rest.size());
        const std::string pt = rest.substr(i, j - i);
        if (const auto c = pt.find(':'); c != std::string::npos) {
          pts.push_back(Json::array({std::atof(pt.substr(0, c).c_str()),
                                     std::atof(pt.substr(c + 1).c_str())}));
        }
        i = j + 1;
      }
      d["points"] = std::move(pts);
    } else if (const auto c = v.rfind(':'); c != std::string::npos) {
      path = v.substr(0, c);
      d["strength"] = std::atof(v.substr(c + 1).c_str());
    }
    must_exist(flag, path);
    d["path"] = path;
    if (!tuning.contains("dials")) {
      tuning["dials"] = Json::array();
    }
    tuning["dials"].push_back(std::move(d));
    return true;
  }
  if (flag != "--lora") {
    return false;
  }
  // path[:scale] -- a path may hold no ':' of its own here. (An older
  // path:kind:scale still reads: the last number is the strength.) Any
  // number: 0 off, negative the adapter subtracted (the core holds it
  // to -2..2); not a number, 1.
  // "@1" / "@2" at its end: the pass of two it runs in (two_pass=true).
  std::string spec = v;
  int pass = 0;
  if (spec.ends_with("@1") || spec.ends_with("@2")) {
    pass = spec.back() - '0';
    spec.resize(spec.size() - 2);
  }
  std::string path = spec;
  double scale = 1.0;
  if (const auto c = spec.find(':'); c != std::string::npos) {
    path = spec.substr(0, c);
    const std::string s = spec.substr(spec.rfind(':') + 1);
    char* end = nullptr;
    const double d = std::strtod(s.c_str(), &end);
    if (!s.empty() && end == s.c_str() + s.size() && std::isfinite(d)) {
      scale = d;
    }
  }
  // A file not there is refused by name: the core would leave it out,
  // the job running without it -- a path split by the shell at a space
  // made a LoRA's comparison come out as the model alone (2026-11-22).
  must_exist(flag, path);
  // A list said replaces the preset's, so the Turbo LoRA comes back in by
  // "turbo" (unless --turbo says otherwise).
  if (!tuning.contains("loras")) {
    tuning["loras"] = Json::array();
  }
  if (!tuning.contains("turbo")) {
    tuning["turbo"] = true;
  }
  // One entry a file: the core keeps the first, so a second -- another
  // strength, the other pass -- would be dropped without a word.
  for (const auto& had : tuning["loras"]) {
    if (jget<std::string>(had, "path", "") == path) {
      std::cerr << "valtzctl: --lora " << path
                << " is given twice: a LoRA has one strength, in both "
                   "passes or one\n";
      std::exit(2);
    }
  }
  Json l = {{"path", path}, {"scale", scale}, {"on", true}};
  if (pass != 0) {
    l["pass"] = pass;
  }
  tuning["loras"].push_back(std::move(l));
  return true;
}

// Drain events until `job` reaches a terminal event. Previews are
// summarized, streamed text is echoed, and progress -- ten counts a
// second -- is a line per phase and per tenth of it.
// A generation refused for memory, as a person reads it: what each
// budget needed and had, what vpipe asked for part by part and phase by
// phase, and what to change.
void
print_out_of_memory(const Json& d)
{
  auto gb = [](std::uint64_t b) {
    return b >= (1ull << 30)
               ? std::format("{:.1f} GB", static_cast<double>(b) / (1 << 30))
               : std::format("{} MB", b >> 20);
  };
  const Json m = jget(d, "memory", Json::object());
  const Json r = jget(m, "refusal", Json::object());
  std::fprintf(stderr, "%s\n",
               jget<std::string>(d, "message", "").c_str());
  std::fprintf(stderr, "  the %s needs ~%s:\n",
               jget<std::string>(r, "step", "generation").c_str(),
               gb(jget<std::uint64_t>(r, "need", 0)).c_str());
  for (const auto& p : jget(r, "parts", Json::array())) {
    std::fprintf(stderr, "    %-18s %9s\n",
                 jget<std::string>(p, "name", "").c_str(),
                 gb(jget<std::uint64_t>(p, "bytes", 0)).c_str());
  }
  for (const auto& g : jget(r, "gates", Json::array())) {
    std::fprintf(stderr, "  %s: ~%s wanted, ~%s available%s\n",
                 jget<std::string>(g, "name", "").c_str(),
                 gb(jget<std::uint64_t>(g, "need", 0)).c_str(),
                 gb(jget<std::uint64_t>(g, "have", 0)).c_str(),
                 jget(g, "ok", true) ? "" : "  <- short");
  }
  if (const Json plan = jget(m, "plan", Json()); plan.is_object()) {
    std::string phases;
    for (const auto& p : jget(plan, "phases", Json::array())) {
      phases += std::format("{}{} {}", phases.empty() ? "" : ", ",
                            jget<std::string>(p, "name", ""),
                            gb(jget<std::uint64_t>(p, "bytes", 0)));
    }
    std::fprintf(stderr, "  the plan: peak ~%s in '%s' (%s) of %s RAM\n",
                 gb(jget<std::uint64_t>(plan, "peak", 0)).c_str(),
                 jget<std::string>(plan, "phase", "").c_str(),
                 phases.c_str(),
                 gb(jget<std::uint64_t>(plan, "ram", 0)).c_str());
  }
  const Json s = jget(d, "suggest", Json::object());
  std::string tries;
  if (const Json l = jget(s, "length", Json()); l.is_object()) {
    tries += std::format("  a shorter clip: --frames under {} ({:.1f} s)\n",
                         jget(l, "frames", 0), jget(l, "seconds", 0.0));
  }
  if (const Json z = jget(s, "resolution", Json()); z.is_object()) {
    tries += std::format("  a smaller size: --size under {}x{}\n",
                         jget(z, "width", 0), jget(z, "height", 0));
  }
  if (const Json f = jget(s, "references", Json()); f.is_object()) {
    tries += std::format("  fewer references: {} now\n",
                         jget(f, "count", 0));
  }
  if (const Json r = jget(s, "read_at", Json()); r.is_object()) {
    tries += std::format(
        "  a quarter of the size read: upscaler {} read_at=quarter\n",
        jget<std::string>(r, "model", ""));
  }
  if (!tries.empty()) {
    std::fprintf(stderr, "try:\n%s", tries.c_str());
  }
}

// A model's files checked (models/model-check.h): what was found, then
// each note -- errors first.
void
print_check(const Json& r)
{
  const auto moved = jget<std::string>(r, "moved", "");
  std::printf("%s: %s%s\n",
              !jget(r, "usable", false)  ? "refused"
              : jget(r, "confirmed", false) ? "confirmed"
                                            : "unconfirmed",
              jget<std::string>(r, "path", "").c_str(),
              moved.empty() ? ""
              : moved == "up" ? " (found around the path given)"
                              : " (found inside the path given)");
  for (const auto& n : jget(r, "notes", Json::array())) {
    std::printf("  [%s] %s\n", jget<std::string>(n, "level", "").c_str(),
                jget<std::string>(n, "message", "").c_str());
  }
}

// `made`, if given: the asset the job finished with.
int
follow(Controller& c, JobId job, std::string* made = nullptr)
{
  int rc = 0;
  std::string phase;
  int tenth = -1;
  // An export's previews come twice a second: one line in five seconds.
  auto previewed = std::chrono::steady_clock::time_point{};
  // VALTZ_STOP_AFTER=<s>: the job stopped that long after it is followed,
  // as the app's Stop -- and how long it then took to end, said.
  double stop_after = -1;
  if (const char* s = std::getenv("VALTZ_STOP_AFTER")) {
    stop_after = std::atof(s);
  }
  const auto began = std::chrono::steady_clock::now();
  auto stopped_at = std::chrono::steady_clock::time_point{};
  for (;;) {
    const auto now_t = std::chrono::steady_clock::now();
    if (stop_after >= 0 && stopped_at == decltype(stopped_at){} &&
        std::chrono::duration<double>(now_t - began).count() >=
            stop_after) {
      stopped_at = now_t;
      std::printf("stopping (VALTZ_STOP_AFTER)\n");
      (void)c.cancel(job, "VALTZ_STOP_AFTER");
    }
    Event ev;
    if (!c.events().wait(ev, 200)) {
      continue;
    }
    if (stopped_at != decltype(stopped_at){} &&
        (ev.kind == "job.finished" || ev.kind == "job.failed" ||
         ev.kind == "job.cancelled") && ev.job == job) {
      std::printf("ended %.1f s after the stop\n",
                  std::chrono::duration<double>(
                      std::chrono::steady_clock::now() - stopped_at)
                      .count());
    }
    if (ev.kind == "log") {
      continue;  // already printed by the log sink
    }
    if (ev.job != job) {
      continue;
    }
    if (ev.kind == "job.text") {
      std::cout << jget<std::string>(ev.data, "text", "") << std::flush;
      continue;
    }
    // A big file being imported: how far, as the app's notice says it.
    if (ev.kind == "job.progress" && ev.data.contains("file")) {
      std::printf("importing %s %d%% (%.1f of %.1f GB)\n",
                  jget<std::string>(ev.data, "file", "").c_str(),
                  static_cast<int>(100 * jget(ev.data, "file_progress", 0.0)),
                  jget<std::uint64_t>(ev.data, "bytes", 0) / 1e9,
                  jget<std::uint64_t>(ev.data, "of", 0) / 1e9);
      continue;
    }
    if (ev.kind == "job.progress" && ev.data.contains("phase")) {
      const auto now = jget<std::string>(ev.data, "phase", "");
      const auto done = jget<std::uint64_t>(ev.data, "done", 0);
      const auto total = jget<std::uint64_t>(ev.data, "total", 0);
      // A tenth of a count; an uncounted phase's own measure -- a song's
      // score in 200 tokens, the song in 15 s -- by its steps.
      const double made = jget(ev.data, "made", -1.0);
      const int t = total > 0 ? static_cast<int>(done * 10 / total)
                    : made >= 0
                        ? static_cast<int>(made / (now == "score" ? 200 : 15))
                        : -1;
      if (now == phase && t == tenth) {
        continue;
      }
      const auto label = jget<std::string>(ev.data, "label", "");
      std::string line = "  " + now + (label.empty() ? "" : " " + label);
      // A compressed copy's passes (a pipeline's parts).
      if (const int passes = jget(ev.data, "passes", 0); passes > 1) {
        line += std::format(" pass {}/{} ({:.0f}% in all)",
                            jget(ev.data, "pass", 0), passes,
                            jget(ev.data, "estimate", 0.0) * 100);
      }
      if (total > 0) {
        line += std::format(" {}% ({}/{})", done * 100 / total, done,
                            total);
      }
      const auto detail = jget<std::string>(ev.data, "detail", "");
      if (!detail.empty()) {
        line += " " + detail;
      }
      if (made >= 0) {
        line += std::format(" ({:.0f} {})", made,
                            now == "score" ? "tokens" : "s");
      }
      // The estimate, once there is one (controller/job-timing.h).
      if (const double left = jget(ev.data, "left", -1.0); left >= 0) {
        line += std::format(" ~{:.0f} s left", left);
      }
      std::fprintf(stderr, "%s\n", line.c_str());
      phase = now;
      tenth = t;
      continue;
    }
    if (ev.kind == "job.preview") {
      if (ev.data.contains("frame")) {
        const auto now = std::chrono::steady_clock::now();
        if (now - previewed < std::chrono::seconds(5)) {
          continue;
        }
        previewed = now;
      }
      std::string shape;
      if (ev.tensor) {
        for (auto d : ev.tensor->shape) {
          shape += (shape.empty() ? "" : "x") + std::to_string(d);
        }
      }
      if (ev.data.contains("frame")) {
        std::fprintf(stderr, "  preview frame %lld (%s)\n",
                     static_cast<long long>(jget<std::int64_t>(
                         ev.data, "frame", 0)),
                     shape.c_str());
        continue;
      }
      if (jget(ev.data, "draft", false)) {
        std::fprintf(stderr, "  preview draft (%s)\n", shape.c_str());
        // Dev aid: VALTZ_DRAFT_OUT=<file> keeps the draft as decoded --
        // its bytes as they come, [F, C, H, W] u8 -- to be set beside
        // the clip its refine made (what the regenerate pass changed).
        const char* out = std::getenv("VALTZ_DRAFT_OUT");
        if (out && *out && ev.tensor && ev.tensor->data) {
          std::size_t n = ev.tensor->element_size();
          for (auto d : ev.tensor->shape) {
            n *= static_cast<std::size_t>(d);
          }
          if (FILE* f = std::fopen(out, "wb")) {
            const bool ok = std::fwrite(ev.tensor->data, 1, n, f) == n;
            std::fclose(f);
            std::fprintf(stderr, "  draft %s %s\n",
                         ok ? "written to" : "NOT written to", out);
          }
        }
        continue;
      }
      std::fprintf(stderr, "  preview step %d/%d (%s)\n",
                   jget(ev.data, "step", 0), jget(ev.data, "steps", 0),
                   shape.c_str());
      // Dev aid: VALTZ_PREVIEW_OUT=<file> keeps the latest step's preview
      // as it came -- [F, 3, H, W] (or [3, H, W]) u8 -- to look at.
      if (const char* out = std::getenv("VALTZ_PREVIEW_OUT");
          out && *out && ev.tensor && ev.tensor->data) {
        std::size_t n = ev.tensor->element_size();
        for (auto d : ev.tensor->shape) {
          n *= static_cast<std::size_t>(d);
        }
        if (FILE* f = std::fopen(out, "wb")) {
          std::fwrite(ev.tensor->data, 1, n, f);
          std::fclose(f);
        }
      }
      continue;
    }
    std::cout << ev.to_json() << "\n";
    if (ev.kind == "job.failed") {
      rc = 1;
      if (ev.data.contains("memory")) {
        print_out_of_memory(ev.data);
      }
    }
    if (ev.kind == "job.finished" && made != nullptr) {
      *made = jget<std::string>(ev.data, "asset", "");
    }
    if (ev.kind == "job.finished" || ev.kind == "job.failed" ||
        ev.kind == "job.cancelled") {
      // An intent job may be answered by the heuristic alone.
      return rc;
    }
  }
}

// A generation followed to its end, then the micro agent's name for its
// prompt waited for (DESIGN §9c) -- asked in the background after it,
// and this process ends with the job.
int
named(Controller& c, int rc)
{
  if (!c.wait_micro(120000)) {
    std::fprintf(stderr, "the micro agent's name did not come\n");
  }
  return rc;
}

// The projects a run opened that were clean then: what it changes in
// them is saved as it ends. One left with unsaved changes (--unsaved
// before) is saved by `save` alone.
std::set<std::string> g_clean_at_open;

Result<ProjectId>
open_or_fail(Controller& c, const fs::path& p)
{
  auto id = c.open_project(p);
  if (id.ok() && !jget(c.project_state(*id), "dirty", true)) {
    g_clean_at_open.insert(id->str());
  }
  return id;
}

// A --ref: an asset id as is, or a file imported (copied) into the
// project first -- the asset that import creates.
Result<AssetId>
reference_asset(Controller& c, ProjectId pid, const std::string& ref,
                project::Placement placement = project::Placement::Copy)
{
  if (auto id = AssetId::parse(ref)) {
    return *id;
  }
  project::ImportOptions opts;
  opts.placement = placement;
  VALTZ_ASSIGN(JobId job, c.import_files(pid, {fs::path(ref)}, opts));
  AssetId asset;
  for (;;) {
    Event ev;
    if (!c.events().wait(ev, 1000) || ev.job != job) {
      continue;
    }
    if (ev.kind == "assets.changed") {
      if (auto id = AssetId::parse(jget<std::string>(ev.data, "asset",
                                                     ""))) {
        asset = *id;
      }
    } else if (ev.kind == "job.finished" || ev.kind == "job.failed") {
      break;
    }
  }
  if (asset.is_nil()) {
    return make_error(Code::Io, std::format("could not import {}", ref));
  }
  return asset;
}

}

namespace {

// A video summary's frame interval as typed: seconds a frame ("2",
// "0.25"), or frames a second ("8/s"); "auto" 0.
double
every_arg(const std::string& arg)
{
  if (arg == "auto") {
    return 0;
  }
  if (arg.ends_with("/s")) {
    const double rate = std::atof(arg.c_str());
    return rate > 0 ? 1.0 / rate : 0.0;
  }
  return std::atof(arg.c_str());
}

// "@<prompt-id>" in place of a prompt: that prompt's words, and the
// prompt reused (the result made from it). Anything else is the words.
Status
prompt_arg(Controller& c, ProjectId pid, const std::string& arg,
           std::string* text, std::optional<AssetId>* asset)
{
  *text = arg;
  if (!arg.starts_with("@")) {
    return ok_status();
  }
  auto id = AssetId::parse(arg.substr(1));
  project::Project* p = c.project(pid);
  if (!id || !p) {
    return make_error(Code::InvalidArgument, "not a prompt id: " + arg);
  }
  VALTZ_ASSIGN(*text, p->read_text(*id));
  *asset = *id;
  return ok_status();
}

// A layer as typed: "0" is layer 0, whose id is "" ("bg" too, as it was
// once called).
std::string
layer_id(const std::string& typed)
{
  return typed == "0" || typed == "bg" ? std::string() : typed;
}

}

// "mon-fri@09:00-18:00", "sat,sun@22:00-07:00", "every@...", "off": a
// fleet schedule (fleet::Schedule).
std::optional<Json>
parse_schedule(const std::string& spec)
{
  if (spec == "off" || spec == "none") {
    return Json{{"on", false}};
  }
  const auto at = spec.find('@');
  if (at == std::string::npos) {
    return std::nullopt;
  }
  static const std::array<std::string_view, 7> names = {
      "mon", "tue", "wed", "thu", "fri", "sat", "sun"};
  auto day = [&](std::string_view d) -> int {
    for (int i = 0; i < 7; ++i) {
      if (names[i] == d) {
        return i;
      }
    }
    return -1;
  };
  int days = 0;
  const std::string ds = spec.substr(0, at);
  if (ds == "every" || ds == "all") {
    days = 0x7f;
  } else {
    std::stringstream in(ds);
    std::string part;
    while (std::getline(in, part, ',')) {
      const auto dash = part.find('-');
      const int a = day(part.substr(0, dash));
      const int b = dash == std::string::npos ? a
                                              : day(part.substr(dash + 1));
      if (a < 0 || b < 0) {
        return std::nullopt;
      }
      for (int k = a;; k = (k + 1) % 7) {
        days |= 1 << k;
        if (k == b) {
          break;
        }
      }
    }
  }
  int h0 = 0, m0 = 0, h1 = 0, m1 = 0;
  if (std::sscanf(spec.c_str() + at + 1, "%d:%d-%d:%d", &h0, &m0, &h1,
                  &m1) != 4) {
    return std::nullopt;
  }
  return Json{{"on", true}, {"days", days}, {"from", h0 * 60 + m0},
              {"to", h1 * 60 + m1}};
}

// THUNDERBOLT between the members (DESIGN §11c): this Mac's ports, the
// cables found to each member, the pair.
void
print_thunderbolt(const Json& s)
{
  const Json tb = jget(s, "thunderbolt", Json::object());
  const Json me = jget(tb, "self", Json::object());
  const Json ports = jget(me, "ports", Json::array());
  if (ports.empty()) {
    std::printf("thunderbolt  none\n");
  } else {
    std::string list;
    for (const auto& p : ports) {
      const int gbps = jget(p, "gbps", 0);
      list += std::format(
          "{}{}{}{}{}", list.empty() ? "" : "  ",
          jget<std::string>(p, "name", ""),
          !jget(p, "active", false) ? ""
          : gbps > 0                ? std::format(" (cable, {} Gb/s)", gbps)
                                    : std::string(" (cable)"),
          jget<std::string>(p, "address", "").empty()
              ? std::string()
              : " " + jget<std::string>(p, "address", ""),
          jget<std::string>(p, "rdma", "").empty()
              ? std::string()
              : " " + jget<std::string>(p, "rdma", ""));
    }
    std::printf("thunderbolt  %s\n", list.c_str());
    if (const auto b = jget<std::string>(me, "bridge", ""); !b.empty()) {
      std::string in;
      for (const auto& x : jget(me, "bridged", Json::array())) {
        in += (in.empty() ? "" : " ") + x.get<std::string>();
      }
      std::printf("  bridge  %s %s (%s)\n", b.c_str(),
                  jget<std::string>(me, "bridge_address", "").c_str(),
                  in.c_str());
    }
    std::printf("  RDMA    %s; a DiT %s split here\n",
                jget(me, "rdma", false) ? "enabled" : "not enabled",
                jget(tb, "splits", false) ? "may be" : "cannot be");
  }
  std::map<std::string, std::string> names;
  for (const auto& m : jget(s, "members", Json::array())) {
    names[jget<std::string>(m, "id", "")] = jget<std::string>(m, "name", "");
  }
  const Json cables = jget(tb, "links", Json::object());
  for (const auto& [id, links] : cables.items()) {
    for (const auto& l : links) {
      const auto lr = jget<std::string>(l, "local_rdma", "");
      const auto rr = jget<std::string>(l, "remote_rdma", "");
      const int gbps = jget(l, "gbps", 0);
      std::printf("  cable to %s: %s %s -> %s %s  (ports %s <-> %s%s)  "
                  "%.2f ms%s\n",
                  names.contains(id) ? names[id].c_str() : id.c_str(),
                  jget<std::string>(l, "local_interface", "").c_str(),
                  jget<std::string>(l, "local_address", "").c_str(),
                  jget<std::string>(l, "remote_interface", "").c_str(),
                  jget<std::string>(l, "remote_address", "").c_str(),
                  jget<std::string>(l, "local_port", "?").c_str(),
                  jget<std::string>(l, "remote_port", "?").c_str(),
                  gbps > 0 ? std::format(", {} Gb/s", gbps).c_str() : "",
                  jget(l, "rtt_ms", 0.0),
                  !lr.empty() && !rr.empty()
                      ? std::format("  RDMA {} <-> {}", lr, rr).c_str()
                      : "");
    }
  }
  const Json pair = jget(s, "pair", Json());
  if (!pair.is_object()) {
    std::printf("pair      none\n");
    return;
  }
  const Json heads = jget(pair, "heads", Json::array());
  std::printf("pair      %s: %s%s\n",
              jget<std::string>(pair, "name", "").c_str(),
              jget(pair, "ready", false)
                  ? std::format("clips split -- {} cable(s), {}",
                                jget(pair, "links", 0),
                                jget(pair, "rdma", false) ? "RDMA" : "TCP")
                        .c_str()
                  : ("not now: " +
                     jget<std::string>(jget(pair, "why", Json::object()),
                                       "message", ""))
                        .c_str(),
              heads.size() == 2
                  ? std::format("; heads {} here, {} there{}; decoded {}",
                                heads[0].get<int>(), heads[1].get<int>(),
                                jget(pair, "auto_share", true)
                                    ? " (by their GPUs)"
                                    : "",
                                jget<std::string>(pair, "decode", "here"))
                        .c_str()
                  : "");
}

// The fleet as a person reads it.
void
print_fleet(const Json& s)
{
  const Json c = jget(s, "config", Json::object());
  const Json sch = jget(c, "schedule", Json::object());
  std::printf("this Mac  %s  (%s)\n",
              jget<std::string>(c, "member_name", "").c_str(),
              jget<std::string>(c, "member_id", "").c_str());
  const auto fleet = jget<std::string>(c, "fleet", "");
  std::printf("fleet     %s%s%s\n", fleet.empty() ? "(none)" : fleet.c_str(),
              jget(c, "discoverable", false) ? "  discoverable" : "",
              jget(c, "send_weights", false) ? "  sends weights" : "");
  std::printf("lends     %s\n",
              jget<std::string>(c, "lend", "auto").c_str());
  std::string when;
  if (jget(sch, "on", false)) {
    const int from = jget(sch, "from", 0), to = jget(sch, "to", 0);
    when = std::format(", days {:#04x} {:02}:{:02}-{:02}:{:02}",
                       jget(sch, "days", 0), from / 60, from % 60, to / 60,
                       to % 60);
  }
  std::printf("jobs      %s%s%s\n",
              jget<std::string>(c, "accept", "").c_str(), when.c_str(),
              jget(c, "accepting", false) ? "  (taking jobs now)"
                                          : "  (not now)");
  if (const int port = jget(s, "port", 0); port > 0) {
    std::printf("listening on port %d\n", port);
  }
  for (const auto& m : jget(s, "members", Json::array())) {
    const Json self = jget(m, "self", Json::object());
    const Json mach = jget(self, "machine", Json::object());
    std::string what;
    for (const auto& f : jget(self, "features", Json::array())) {
      what += (what.empty() ? "" : ",") + f.get<std::string>();
    }
    const std::string state =
        jget(self, "serving", false) ? "serving"
        : jget(self, "busy", false)  ? "busy"
        : jget(self, "accepting", false) ? "idle"
                                         : "not-taking-jobs";
    std::printf("  member  %-24s %-10s %-15s %s %d GB  %zu models  %s\n",
                jget<std::string>(m, "name", "").c_str(),
                jget<std::string>(m, "state", "").c_str(),
                self.empty() ? "" : state.c_str(),
                jget<std::string>(mach, "chip", "").c_str(),
                jget(mach, "ram_gb", 0),
                jget(self, "installed", Json::array()).size(), what.c_str());
  }
  for (const auto& f : jget(s, "fleets", Json::array())) {
    std::printf("  on the network: fleet \"%s\", %d discoverable member(s)\n",
                jget<std::string>(f, "fleet", "").c_str(),
                jget(f, "members", 0));
  }
  if (const Json sv = jget(s, "serving", Json()); sv.is_object()) {
    std::printf("serving   %s for %s\n",
                jget<std::string>(sv, "title", "").c_str(),
                jget<std::string>(sv, "from", "").c_str());
  }
  print_thunderbolt(s);
}

// The offload policies: each task's, then each model set apart.
void
print_offload(const Json& s)
{
  const Json c = jget(s, "config", Json::object());
  const Json off = jget(c, "offload", Json::object());
  const Json tasks = jget(off, "tasks", Json::object());
  std::printf("offload policies (while in a fleet%s)\n",
              jget(c, "joined", false) ? "" : " -- this Mac is in none");
  for (const auto& t : jget(s, "tasks", Json::array())) {
    const auto op = jget<std::string>(t, "op", "");
    std::printf("  %-18s %s\n", op.c_str(),
                jget<std::string>(tasks, op.c_str(), "local-first").c_str());
  }
  const Json models = jget(off, "models", Json::object());
  for (const auto& [id, p] : models.items()) {
    std::printf("  model %-24s %s\n", id.c_str(),
                p.get<std::string>().c_str());
  }
}

// What this Mac offers the fleet: each task, the models withheld.
void
print_share(const Json& s)
{
  const Json held = jget(jget(s, "config", Json::object()), "withheld",
                         Json::object());
  const Json tasks = jget(held, "tasks", Json::array());
  std::printf("shared with the fleet\n");
  for (const auto& t : jget(s, "tasks", Json::array())) {
    const auto op = jget<std::string>(t, "op", "");
    const bool off = std::ranges::find(tasks, Json(op)) != tasks.end();
    std::printf("  %-18s %s%s\n", op.c_str(), off ? "off" : "on",
                jget(t, "runs", false) ? "" : "  (not run here)");
  }
  for (const auto& id : jget(held, "models", Json::array())) {
    std::printf("  model %-24s off\n", id.get<std::string>().c_str());
  }
}

int
fleet_command(Controller& c, std::vector<std::string>& args)
{
  const std::string sub = args.empty() ? "status" : args[0];
  const bool as_json = std::erase(args, std::string("--json")) > 0;
  auto seconds = [&](int fallback) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
      if (args[i] == "--seconds") {
        return std::atoi(args[i + 1].c_str());
      }
    }
    return fallback;
  };
  auto show = [&] {
    const Json s = c.fleet_status();
    if (as_json) {
      std::cout << to_text(s, 2) << "\n";
    } else {
      print_fleet(s);
    }
  };
  auto configure = [&](const Json& j) -> int {
    if (auto st = c.fleet_configure(j); !st.ok()) {
      return fail(st.error());
    }
    // The network made again, members reached.
    std::this_thread::sleep_for(std::chrono::seconds(2));
    show();
    return 0;
  };
  if (sub == "status") {
    std::this_thread::sleep_for(std::chrono::seconds(seconds(3)));
    show();
    return 0;
  }
  if (sub == "browse") {
    c.fleet_browse(true);
    std::this_thread::sleep_for(std::chrono::seconds(seconds(3)));
    show();
    return 0;
  }
  if (sub == "set") {
    // name=, discoverable=on|off, accept=always|ask|never,
    // schedule=mon-fri@09:00-18:00|off
    Json j = Json::object();
    for (std::size_t i = 1; i < args.size(); ++i) {
      const auto eq = args[i].find('=');
      if (eq == std::string::npos) {
        return usage();
      }
      const std::string k = args[i].substr(0, eq);
      const std::string v = args[i].substr(eq + 1);
      if (k == "name") {
        j["member_name"] = v;
      } else if (k == "discoverable") {
        j["discoverable"] = v == "on" || v == "true" || v == "1";
      } else if (k == "send_weights") {
        j["send_weights"] = v == "on" || v == "true" || v == "1";
      } else if (k == "lend") {
        j["lend"] = v;
      } else if (k == "accept") {
        j["accept"] = v;
      } else if (k == "schedule") {
        auto sch = parse_schedule(v);
        if (!sch) {
          return fail(make_error(Code::InvalidArgument,
                                 "schedule: mon-fri@09:00-18:00, or off"));
        }
        j["schedule"] = *sch;
      } else {
        return usage();
      }
    }
    return configure(j);
  }
  if (sub == "offload" || sub == "share") {
    // <task|model> <value>: a task is a fleet task's op, else a model.
    if (args.size() == 3) {
      const Json st = c.fleet_status();
      bool task = false;
      for (const auto& t : jget(st, "tasks", Json::array())) {
        task = task || jget<std::string>(t, "op", "") == args[1];
      }
      Json v;
      if (sub == "offload") {
        v = args[2] == "default" ? std::string() : args[2];
      } else if (args[2] == "on" || args[2] == "off") {
        v = args[2] == "on";
      } else {
        return usage();
      }
      const Json j = {{sub, {{task ? "tasks" : "models", {{args[1], v}}}}}};
      if (auto r = c.fleet_configure(j); !r.ok()) {
        return fail(r.error());
      }
    } else if (args.size() != 1) {
      return usage();
    }
    const Json st = c.fleet_status();
    if (as_json) {
      std::cout << to_text(st, 2) << "\n";
    } else if (sub == "offload") {
      print_offload(st);
    } else {
      print_share(st);
    }
    return 0;
  }
  if (sub == "join" || sub == "create") {
    // The secret asked for at the terminal without echo, or
    // $VALTZ_FLEET_SECRET (scripts): never an argument, which the shell's
    // history would keep.
    if (args.size() < 2) {
      return usage();
    }
    std::string secret;
    if (const char* e = std::getenv("VALTZ_FLEET_SECRET"); e && *e) {
      secret = e;
    } else {
      char buf[256];
      if (!readpassphrase("Fleet secret: ", buf, sizeof buf,
                          RPP_REQUIRE_TTY)) {
        return fail(make_error(Code::InvalidArgument,
                               "no terminal to ask for the secret on"));
      }
      secret = buf;
      std::fill(std::begin(buf), std::end(buf), '\0');
    }
    Json j = {{"fleet", args[1]}, {"secret", secret}};
    std::fill(secret.begin(), secret.end(), '\0');
    if (std::ranges::find(args, "--discoverable") != args.end()) {
      j["discoverable"] = true;
    }
    return configure(j);
  }
  if (sub == "leave") {
    return configure({{"fleet", ""}});
  }
  if (sub == "thunderbolt") {
    // The cables to the members probed (in the background, a moment).
    std::this_thread::sleep_for(std::chrono::seconds(seconds(3)));
    (void)c.fleet_status();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    const Json s = c.fleet_status();
    if (as_json) {
      std::cout << to_text(jget(s, "thunderbolt", Json::object()), 2)
                << "\n";
    } else {
      print_thunderbolt(s);
    }
    return 0;
  }
  if (sub == "pair") {
    // pair <member> | pair off | pair rdma=on|off share=auto|<0..0.95>
    //   decode=auto|here|there
    if (args.size() < 2) {
      return usage();
    }
    // The member found first.
    std::this_thread::sleep_for(std::chrono::seconds(seconds(3)));
    Json j = Json::object();
    for (std::size_t i = 1; i < args.size(); ++i) {
      const std::string& a = args[i];
      if (a == "--seconds") {
        ++i;
      } else if (a == "off" || a == "none") {
        j["pair"] = "";
      } else if (a.starts_with("rdma=")) {
        j["pair_rdma"] = a.substr(5) == "on";
      } else if (a.starts_with("decode=")) {
        j["pair_decode"] = a.substr(7);
      } else if (a.starts_with("share=")) {
        j["pair_share"] =
            a.substr(6) == "auto" ? 0.0 : std::atof(a.c_str() + 6);
      } else {
        j["pair"] = a;
      }
    }
    return configure(j);
  }
  if (sub == "connect") {
    // host:port -- a member reached without Bonjour.
    if (args.size() < 2 || args[1].rfind(':') == std::string::npos) {
      return usage();
    }
    const auto colon = args[1].rfind(':');
    c.fleet_connect(args[1].substr(0, colon),
                    std::atoi(args[1].c_str() + colon + 1));
    std::this_thread::sleep_for(std::chrono::seconds(seconds(3)));
    show();
    return 0;
  }
  if (sub == "serve") {
    // A member at work: its fleet's jobs taken and run, until stopped
    // (or --seconds N); what happens printed.
    const int limit = seconds(0);
    const auto end = std::chrono::steady_clock::now() +
                     std::chrono::seconds(limit > 0 ? limit : 1 << 30);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    show();
    std::string last;
    while (std::chrono::steady_clock::now() < end) {
      Event ev;
      if (!c.events().wait(ev, 500)) {
        continue;
      }
      if (ev.kind == "fleet.serving") {
        std::printf("serving: %s for %s -- %s%s\n",
                    jget<std::string>(ev.data, "title", "").c_str(),
                    jget<std::string>(ev.data, "from", "").c_str(),
                    jget<std::string>(ev.data, "state", "").c_str(),
                    jget<std::string>(ev.data, "message", "").empty()
                        ? ""
                        : (": " + jget<std::string>(ev.data, "message", ""))
                              .c_str());
      } else if (ev.kind == "fleet.progress") {
        const Json ph = jget(ev.data, "phase", Json::object());
        const auto line = std::format(
            "  {} {:.0f}%", jget<std::string>(ph, "phase", ""),
            100.0 * std::max(0.0f, jget(ev.data, "progress", 0.0f)));
        if (line != last) {
          std::puts(line.c_str());
          last = line;
        }
      } else if (ev.kind == "fleet.ask") {
        std::printf("asked: %s from %s (valtzctl answers yes)\n",
                    jget<std::string>(ev.data, "title", "").c_str(),
                    jget<std::string>(ev.data, "from", "").c_str());
        if (auto id = JobId::parse(jget<std::string>(ev.data, "job", ""));
            id && !jget(ev.data, "done", false)) {
          c.fleet_answer(*id, true);
        }
      } else if (ev.kind == "fleet.changed") {
        std::puts("fleet: members changed");
      }
      std::fflush(stdout);
    }
    return 0;
  }
  return usage();
}

// A turn's speed as `agent --speed` (and `enhance --speed`) prints it
// (agent::turn_stats): "prefill 680 tok in 0.21 s = 3238.1 tok/s ·
// decode 71 tok in 1.53 s = 46.5 tok/s · mtp 2.37 a round, 69% kept ·
// 7700 reused (memory) · ctx 8501 · turn 2.10 s".
std::string
turn_speed_line(const Json& s)
{
  std::string out;
  auto add = [&](const std::string& part) {
    out += (out.empty() ? "" : " · ") + part;
  };
  for (const char* side : {"prefill", "decode"}) {
    const std::string tokens = std::format("{}_tokens", side);
    const std::string ms = std::format("{}_ms", side);
    const std::string tps = std::format("{}_tps", side);
    if (s.contains(tokens)) {
      std::string p = std::format(
          "{} {} tok", side, jget<std::int64_t>(s, tokens.c_str(), 0));
      if (s.contains(ms)) {
        p += std::format(" in {:.2f} s", jget(s, ms.c_str(), 0.0) / 1000.0);
      }
      if (s.contains(tps)) {
        p += std::format(" = {:.1f} tok/s", jget(s, tps.c_str(), 0.0));
      }
      add(p);
    } else if (s.contains(ms)) {
      add(std::format("{} {:.2f} s", side,
                      jget(s, ms.c_str(), 0.0) / 1000.0));
    }
  }
  if (s.contains("per_round")) {
    std::string d = std::format("{} {:.2f} a round",
                                jget<std::string>(s, "drafter", "draft"),
                                jget(s, "per_round", 0.0));
    if (s.contains("accepted_pct")) {
      d += std::format(", {}% kept", jget<std::int64_t>(s, "accepted_pct",
                                                         0));
    }
    add(d);
  }
  if (s.contains("cached_tokens")) {
    add(std::format("{} cached", jget<std::int64_t>(s, "cached_tokens", 0)));
  }
  if (s.contains("reused")) {
    add(std::format("{} reused ({})", jget<std::int64_t>(s, "reused", 0),
                    jget<std::string>(s, "restored", "")));
  }
  if (s.contains("ctx_pos")) {
    add(std::format("ctx {}", jget<std::int64_t>(s, "ctx_pos", 0)));
  }
  if (s.contains("first_ms") && !s.contains("prefill_tps")) {
    add(std::format("first words {:.2f} s",
                    jget(s, "first_ms", 0.0) / 1000.0));
  }
  add(std::format("turn {:.2f} s", jget(s, "turn_ms", 0.0) / 1000.0));
  return out;
}

// THE AGENT at the terminal (DESIGN §9b): the request worked on in the
// project, its words printed as they are written, each step that changes
// the document asked for (Y / n / a / e / q) unless --auto; done, more
// can be said at the prompt. --speed: each turn's prefill and decode.
int
agent_command(Controller& c, std::vector<std::string> args)
{
  if (args.empty()) {
    return usage();
  }
  if (args[0] == "tools") {
    std::cout << to_text(c.agent_tools(), 2) << "\n";
    return 0;
  }
  if (args[0] == "settings") {
    Json set = Json::object();
    Json cloud = Json::object();
    for (std::size_t i = 1; i < args.size(); ++i) {
      const auto eq = args[i].find('=');
      if (eq == std::string::npos) {
        return usage();
      }
      const std::string k = args[i].substr(0, eq);
      const std::string v = args[i].substr(eq + 1);
      if (k == "backend") {
        set["backend"] = v;
      } else if (k == "helper") {
        set["model"] = v == "same" ? std::string() : v;
      } else if (k == "memory") {
        if (v != "none" && std::atoi(v.c_str()) <= 0) {
          return usage();
        }
        set["memory_gb"] = v == "none" ? 0 : std::atoi(v.c_str());
      } else if (k == "expert_cache") {
        if (v != "auto" && std::atoi(v.c_str()) <= 0) {
          return usage();
        }
        set["expert_cache_gb"] = v == "auto" ? 0 : std::atoi(v.c_str());
      } else if (k == "i8_prefill") {
        set["i8_prefill"] = v;
      } else if (k == "ngram") {
        if (v != "on" && v != "off") {
          return usage();
        }
        set["ngram_resident"] = v == "on";
      } else if (k == "review") {
        set["review"] = v == "on" || v == "true";
      } else if (k == "compact") {
        set["compact"] = v == "on" || v == "true";
      } else if (k == "lease") {
        set["lease"] = std::atof(v.c_str());
      } else if (k == "provider" || k == "model" || k == "base_url") {
        cloud[k] = v;
      } else if (k == "max_tokens") {
        cloud[k] = std::atoi(v.c_str());
      } else if (k == "context") {
        cloud["context_tokens"] = std::atoll(v.c_str());
      } else {
        return usage();
      }
    }
    if (!cloud.empty()) {
      set["cloud"] = cloud;
    }
    if (!set.empty()) {
      if (auto st = c.set_agent_settings(set); !st.ok()) {
        return fail(st.error());
      }
    }
    std::cout << to_text(c.agent_settings(), 2) << "\n";
    return 0;
  }
  if (args[0] == "key") {
    if (args.size() < 2) {
      return usage();
    }
    if (std::erase(args, std::string("--remove")) > 0) {
      auto st = c.set_agent_key(args[1], "");
      return st.ok() ? 0 : fail(st.error());
    }
    // Asked for unechoed -- never an argument, which the shell's
    // history would keep -- and handed to the Keychain alone.
    char buf[512];
    const std::string q = args[1] + " API key: ";
    if (!readpassphrase(q.c_str(), buf, sizeof buf, RPP_REQUIRE_TTY)) {
      return fail(make_error(Code::InvalidArgument,
                             "no terminal to ask for the key on"));
    }
    std::string key = buf;
    std::fill(std::begin(buf), std::end(buf), '\0');
    auto st = c.set_agent_key(args[1], key);
    std::fill(key.begin(), key.end(), '\0');
    return st.ok() ? 0 : fail(st.error());
  }
  if (args.size() < 2) {
    return usage();
  }
  auto pid = open_or_fail(c, args[0]);
  if (!pid.ok()) {
    return fail(pid.error());
  }
  AgentRequest req;
  req.project = *pid;
  bool autonomous = false;
  bool speed = false;
  std::string prompt;
  // --then <words>: said when the turn before is done, in the same
  // session (repeatable) -- a model's later turns timed warm
  std::deque<std::string> thens;
  int then_turn = 0;   // the turn the last --then followed
  for (std::size_t i = 1; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto next = [&]() -> std::string {
      return i + 1 < args.size() ? args[++i] : std::string();
    };
    if (a == "--auto") {
      autonomous = true;
    } else if (a == "--speed") {
      speed = true;
    } else if (a == "--then") {
      thens.push_back(next());
    } else if (a == "--backend") {
      req.backend = next();
    } else if (a == "--skills") {
      // Its Valtz tools: full (edits), chat (looks and adds), procedural
      // (writes programs and draws them), plan (sets a video prompt up
      // as a multi-shot plan), none.
      req.skills = next();
    } else if (a == "--plan-model") {
      // A planner's: the Video card's model (none: Auto).
      req.render["model"] = next();
    } else if (a == "--skill") {
      // A SKILL loaded with the request (a folder with a SKILL.md, or
      // one; repeatable): its text the model's, its name the transcript's.
      req.skill_files.emplace_back(next());
    } else if (a == "--size") {
      // A procedural session's size, its length: render_program's own --
      // SET, as the app's card is: the model's own taken only where the
      // words name it.
      int w = 0;
      int h = 0;
      std::sscanf(next().c_str(), "%dx%d", &w, &h);
      req.render["width"] = w;
      req.render["height"] = h;
      req.render["card"] = true;
    } else if (a == "--seconds") {
      req.render["seconds"] = std::atof(next().c_str());
      req.render["card"] = true;
    } else if (a == "--fps") {
      req.render["fps"] = std::atof(next().c_str());
      req.render["card"] = true;
    } else if (a == "--scene") {
      // Procedural's card at 3-D Scene: three.js taken as a scene.
      req.render["scene"] = true;
      req.render["card"] = true;
    } else if (a == "--assistant") {
      // Another catalog helper for this run only (its turns and its
      // enhancer): a smaller one beside a picture model on a small Mac.
      c.set_assistant(next());
    } else if (a == "--composition") {
      auto id = AssetId::parse(next());
      if (!id) {
        return fail(make_error(Code::InvalidArgument, "not an asset id"));
      }
      req.composition = *id;
    } else if (a == "--page" || a == "--frame" || a == "--layer") {
      // Where the person is, as the app's stage tells it: "this page".
      const std::string v = next();
      if (a == "--layer") {
        req.stage["layer"] = v == "0" ? std::string() : v;
      } else {
        req.stage[a.substr(2)] = std::atoll(v.c_str());
      }
    } else if (a == "--ref") {
      auto r = reference_asset(c, *pid, next());
      if (!r.ok()) {
        return fail(r.error());
      }
      req.row.push_back(*r);
    } else {
      prompt += (prompt.empty() ? "" : " ") + a;
    }
  }
  if (!req.stage.empty()) {
    const auto on = req.composition ? req.composition
                                    : c.project_composition(*pid);
    if (on) {
      req.stage["composition"] = on->str();
    }
  }
  const bool tty = ::isatty(STDIN_FILENO) != 0;
  if (!autonomous && !tty) {
    return fail(make_error(Code::InvalidArgument,
                           "no terminal to review the steps on: --auto"));
  }
  req.prompt = prompt;
  req.review = !autonomous;
  auto id = c.agent_start(req);
  if (!id.ok()) {
    return fail(id.error());
  }
  std::fprintf(stderr, "agent: %s\n", id->c_str());
  auto line = [](const char* q) {
    std::cout << q << std::flush;
    std::string s;
    if (!std::getline(std::cin, s)) {
      return std::string("\x04");
    }
    return s;
  };
  std::map<int, std::string> printed;   // each step's state, as shown
  int speed_shown = 0;                  // --speed: the turns printed
  int compacted = 0;                    // the compactions said
  bool writing = false;
  const auto t0 = std::chrono::steady_clock::now();
  for (;;) {
    Event ev;
    if (!c.events().wait(ev, 500)) {
      continue;
    }
    if (ev.kind == "agent.text" &&
        jget<std::string>(ev.data, "agent", "") == *id) {
      // This Mac's helper: vpipe's own stream prints it already.
      if (jget<std::string>(jget(c.agent_state(*id), "backend",
                                 Json::object()),
                            "kind", "") == "local") {
        continue;
      }
      if (!writing) {
        std::cout << "\n";
        writing = true;
      }
      std::cout << jget<std::string>(ev.data, "text", "") << std::flush;
      continue;
    }
    if (ev.kind != "agent.changed" ||
        jget<std::string>(ev.data, "agent", "") != *id) {
      continue;
    }
    const Json st = c.agent_state(*id);
    const std::string state = jget<std::string>(st, "state", "");
    if (writing && state != "thinking") {
      std::cout << "\n";
      writing = false;
    }
    if (const int n = jget(st, "compactions", 0); n > compacted) {
      compacted = n;
      std::fprintf(stderr,
                   "  · compacted (%d): the conversation kept within its "
                   "model's %lld tokens\n",
                   n,
                   static_cast<long long>(jget<std::int64_t>(
                       jget(st, "context", Json::object()), "limit", 0)));
    }
    if (speed && jget(st, "turns", 0) > speed_shown) {
      speed_shown = jget(st, "turns", 0);
      std::fprintf(stderr, "  · turn %d: %s\n", speed_shown,
                   turn_speed_line(jget(st, "stats", Json::object()))
                       .c_str());
    }
    for (const auto& step : jget(st, "steps", Json::array())) {
      const int n = jget(step, "n", 0);
      const std::string s = jget<std::string>(step, "state", "");
      if (printed[n] == s || s == "proposed") {
        continue;
      }
      printed[n] = s;
      const std::string title = jget<std::string>(step, "title", "");
      if (s == "running") {
        std::fprintf(stderr, "  [%d] %s %s\n", n, title.c_str(),
                     utf8_truncate(to_text(jget(step, "args", Json())),
                                   200).c_str());
      } else if (s == "done" || s == "waiting") {
        std::fprintf(stderr, "      %s %s\n", s == "done" ? "ok" : "...",
                     utf8_truncate(to_text(jget(step, "result", Json())),
                                   240).c_str());
      } else if (s == "failed") {
        std::fprintf(stderr, "      failed: %s\n",
                     jget<std::string>(step, "error", "").c_str());
      } else if (s == "skipped") {
        std::fprintf(stderr, "  [%d] %s skipped\n", n, title.c_str());
      }
    }
    if (state == "review") {
      for (const auto& step : jget(st, "steps", Json::array())) {
        if (jget<std::string>(step, "state", "") != "proposed") {
          continue;
        }
        const int n = jget(step, "n", 0);
        std::cout << std::format("\n  [{}] {} {}\n", n,
                                 jget<std::string>(step, "title", ""),
                                 to_text(jget(step, "args", Json()), 2));
        const std::string a =
            line("  Run it? [Y]es / [n]o / [a]ll from here / [e]dit / "
                 "[q]uit: ");
        Status r = ok_status();
        if (a == "\x04" || a == "q") {
          r = c.agent_stop(*id);
        } else if (a == "n") {
          r = c.agent_review(*id, n, "skip", Json(),
                             line("  Why (told to it; Enter: none)? "));
        } else if (a == "a") {
          r = c.agent_review(*id, n, "approve_all");
        } else if (a == "e") {
          const Json edited = Json::parse(line("  Its arguments (JSON): "),
                                          nullptr, false);
          r = edited.is_object() ? c.agent_review(*id, n, "approve", edited)
                                 : c.agent_review(*id, n, "approve");
        } else {
          r = c.agent_review(*id, n, "approve");
        }
        if (!r.ok()) {
          std::fprintf(stderr, "valtzctl: %s\n", r.error().message.c_str());
        }
      }
    } else if (state == "asking") {
      const Json steps = jget(st, "steps", Json::array());
      const std::string q = steps.empty()
          ? std::string()
          : jget<std::string>(jget(steps.back(), "args", Json()),
                              "question", "");
      std::cout << "\n  It asks: " << q << "\n";
      const std::string a = tty ? line("  > ") : std::string("\x04");
      (void)(a == "\x04" ? c.agent_stop(*id) : c.agent_say(*id, a));
    } else if (state == "done" || state == "failed") {
      if (state == "failed") {
        std::fprintf(stderr, "agent: %s\n",
                     jget<std::string>(st, "error", "").c_str());
      }
      // Its last reply cut off at its limit: said, so it can be asked
      // for the rest.
      if (const int n = jget(jget(st, "stats", Json::object()), "cut_off",
                             -1);
          n >= 0 && state == "done") {
        std::fprintf(stderr, "agent: its reply was cut off at its limit "
                             "of %d tokens -- ask it to go on\n", n);
      }
      const double secs = std::chrono::duration<double>(
          std::chrono::steady_clock::now() - t0).count();
      std::fprintf(stderr, "agent: %s after %.0f s, %d turns, %zu steps; "
                           "usage %s\n",
                   state.c_str(), secs, jget(st, "turns", 0),
                   jget(st, "steps", Json::array()).size(),
                   to_text(jget(st, "usage", Json())).c_str());
      // the next only once this turn is done -- its "done" is reported
      // again until the words said start the next
      if (state == "done" && !thens.empty() &&
          jget(st, "turns", 0) > then_turn) {
        then_turn = jget(st, "turns", 0);
        const std::string t = thens.front();
        thens.pop_front();
        (void)c.agent_say(*id, t);
        continue;
      }
      if (state == "done" && jget(st, "turns", 0) <= then_turn) {
        continue;
      }
      const std::string more = tty ? line("\n> ") : std::string();
      if (more.empty() || more == "\x04" || more == "q") {
        (void)c.agent_stop(*id);
      } else {
        (void)c.agent_say(*id, more);
      }
    } else if (state == "stopped") {
      // A planner's plan (skills "plan"): the Planner opens it.
      if (const std::string plan = jget<std::string>(st, "plan", "");
          !plan.empty()) {
        std::fprintf(stderr, "agent: its plan is %s (plan show)\n",
                     plan.c_str());
      }
      // Its transcript, in the project's Assets (DESIGN §9b).
      if (auto t = AssetId::parse(jget<std::string>(st, "transcript", ""))) {
        if (auto a = c.project(req.project)->asset(*t); a.ok()) {
          std::fprintf(stderr, "agent: its transcript is \"%s\" (%s)\n",
                       a->name.c_str(), t->str().c_str());
        }
      }
      return jget<std::string>(st, "error", "").empty() ? 0 : 1;
    }
  }
}

int
main(int argc, char** argv)
{
  if (argc < 2) {
    return usage();
  }
  std::string cmd = argv[1];
  std::vector<std::string> args(argv + 2, argv + argc);

  if (cmd == "probe") {
    if (args.empty()) {
      return usage();
    }
    auto r = media::probe_file(args[0]);
    if (!r.ok()) {
      return fail(r.error());
    }
    std::cout << to_text(Json(*r), 2) << "\n";
    return 0;
  }

  // An MCP client's STDIO bridge (DESIGN §9e): the messages it writes,
  // a line each, POSTed to the server Valtz runs -- its answers, and the
  // progress it streams, written back a line each. No controller: the
  // app (or `valtzctl serve run`) holds the project.
  if (cmd == "mcp") {
    const auto paths = AppPaths::standard();
    Json saved = Json::object();
    {
      std::ifstream in(paths.support / "serve.json");
      if (in) {
        saved = Json::parse(in, nullptr, false);
      }
    }
    const auto st = serve::serve_settings_from_json(
        saved.is_object() ? saved : Json::object());
    int port = st.port;
    std::string host = "127.0.0.1";
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
      if (args[i] == "--port") {
        port = std::atoi(args[i + 1].c_str());
      } else if (args[i] == "--host") {
        host = args[i + 1];
      }
    }
    std::mutex out_mu;
    auto put = [&](const Json& j) {
      std::lock_guard lk(out_mu);
      std::cout << to_text(j) << "\n" << std::flush;
    };
    std::mutex sid_mu;
    std::string sid;
    auto forward = [&](const std::string& line) {
      const Json msg = Json::parse(line, nullptr, false);
      if (msg.is_discarded()) {
        put(serve::mcp_error(nullptr, -32700, "parse error"));
        return;
      }
      serve::Headers h = {{"Authorization", "Bearer " + st.token},
                          {"Content-Type", "application/json"},
                          {"Accept", "application/json, text/event-stream"}};
      {
        std::lock_guard lk(sid_mu);
        if (!sid.empty()) {
          h["Mcp-Session-Id"] = sid;
        }
      }
      std::string sse;
      bool streamed = false;
      auto r = serve::http_call(host, port, "POST", "/mcp", h, line,
                                [&](std::string_view piece) {
                                  streamed = true;
                                  sse.append(piece);
                                  // Each event as it completes.
                                  std::size_t e;
                                  while ((e = sse.find("\n\n")) !=
                                         std::string::npos) {
                                    std::string ev = sse.substr(0, e);
                                    sse.erase(0, e + 2);
                                    const auto d = ev.find("data: ");
                                    if (d != std::string::npos) {
                                      const Json j = Json::parse(
                                          ev.substr(d + 6), nullptr, false);
                                      if (!j.is_discarded()) {
                                        put(j);
                                      }
                                    }
                                  }
                                  return true;
                                });
      if (!r.ok() || r->status == 401 || (r->status >= 400 && !streamed &&
                                          sse.find('{') != 0)) {
        if (msg.contains("id")) {
          put(serve::mcp_error(
              msg["id"], -32000,
              !r.ok() ? std::format("Valtz is not listening on {}:{} -- "
                                    "open Valtz and switch on Settings > "
                                    "Valtz Server > MCP Server, or run "
                                    "`valtzctl serve run` ({})",
                                    host, port, r.error().message)
              : r->status == 401
                  ? std::string("Valtz refused the token: the one in its "
                                "settings changed")
                  : std::format("Valtz answered {}: {}", r->status, sse)));
        }
        return;
      }
      if (const auto it = r->headers.find("mcp-session-id");
          it != r->headers.end()) {
        std::lock_guard lk(sid_mu);
        sid = it->second;
      }
      // A JSON answer (not streamed): written whole.
      if (!sse.empty() && sse.find("data: ") == std::string::npos) {
        const Json j = Json::parse(sse, nullptr, false);
        if (j.is_array()) {
          for (const auto& x : j) {
            put(x);
          }
        } else if (!j.is_discarded()) {
          put(j);
        }
      }
    };
    std::vector<std::thread> calls;
    std::string line;
    bool first = true;
    while (std::getline(std::cin, line)) {
      if (one_line(line).empty()) {
        continue;
      }
      // initialize first and alone: the session it makes is the others'.
      if (first) {
        first = false;
        forward(line);
        continue;
      }
      calls.emplace_back([&forward, line] { forward(line); });
    }
    for (auto& t : calls) {
      t.join();
    }
    std::lock_guard lk(sid_mu);
    if (!sid.empty()) {
      (void)serve::http_call(host, port, "DELETE", "/mcp",
                             {{"Authorization", "Bearer " + st.token},
                              {"Mcp-Session-Id", sid}},
                             "", {}, 5000);
    }
    return 0;
  }

  // The prompt as a song's words: no controller needed.
  if (cmd == "song") {
    if (args.empty()) {
      return usage();
    }
    const auto s = assist::split_song(args[0]);
    std::cout << to_text(Json{{"style", s.style}, {"lyrics", s.lyrics},
                              {"sections", s.sections},
                              {"lines", s.lines}}, 2)
              << "\n";
    return 0;
  }

  // A program drawn to a file: no controller needed.
  if (cmd == "program" && !args.empty() &&
      !args[0].ends_with(".valtz")) {
    media::ProgramRender r;
    r.program = args[0];
    double seconds = 0;
    double fps = 24;
    for (std::size_t i = 1; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "-o") {
        r.out = next();
      } else if (a == "--size") {
        std::sscanf(next().c_str(), "%dx%d", &r.width, &r.height);
      } else if (a == "--seconds") {
        seconds = std::atof(next().c_str());
      } else if (a == "--fps") {
        fps = std::atof(next().c_str());
      } else if (a == "--seed") {
        r.seed = std::strtoull(next().c_str(), nullptr, 10);
      } else if (a == "--asset") {
        auto x = media::program_asset_of(next());
        if (!x.ok()) {
          return fail(x.error());
        }
        r.assets.push_back(std::move(*x));
      } else if (a == "--scene") {
        r.scene = true;
      } else {
        return usage();
      }
    }
    if (r.out.empty() || fps <= 0) {
      return usage();
    }
    // Its three.js scene, taken and written as glTF.
    if (r.scene) {
      r.fps = Rational(std::llround(fps * 1000), 1000);
      r.frames = seconds > 0 ? std::max(1, static_cast<int>(
                                               std::lround(seconds * fps)))
                             : 0;
      const fs::path glb = r.out;
      r.out = fs::path(glb.string() + ".capture");
      std::vector<media::ProgramLog> log;
      auto run = media::render_program(r, {}, nullptr, &log);
      for (const auto& l : log) {
        std::printf("%s\n", media::to_text(l).c_str());
      }
      if (!run.ok()) {
        return fail(run.error());
      }
      auto ps = media::read_program_scene(r.out);
      std::error_code ec;
      fs::remove_all(r.out, ec);
      if (!ps.ok()) {
        return fail(ps.error());
      }
      std::map<std::string, media::MeshData> meshes;
      for (const auto& o : ps->scene.objects) {
        if (o.kind == media::SceneObjectKind::Mesh && o.source_node >= 0) {
          meshes.emplace(o.id, ps->nodes[static_cast<std::size_t>(
                                   o.source_node)]);
        }
      }
      auto ex = media::write_scene_glb(ps->scene, meshes, fps, glb);
      if (!ex.ok()) {
        return fail(ex.error());
      }
      std::printf("%s: %zu objects (%zu primitives, %zu meshes, %zu "
                  "triangles), %zu cameras, %zu lights, %zu left out, "
                  "%zu frames sampled\n",
                  glb.string().c_str(), ps->objects, ps->primitives,
                  ps->nodes.size(), ps->triangles, ps->cameras, ps->lights,
                  ps->left_out, ps->frames);
      for (const auto& n : ps->notes) {
        std::printf("  %s\n", n.c_str());
      }
      return 0;
    }
    r.fps = Rational(std::llround(fps * 1000), 1000);
    r.frames = seconds > 0
                   ? std::max(1, static_cast<int>(std::lround(seconds * fps)))
                   : 0;
    if (r.out.extension() == ".mp4") {
      r.codec = "hevc";
    }
    r.epoch_ms = static_cast<double>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    // A clip's soundtrack, when it makes one: joined to the picture.
    const fs::path final_out = r.out;
    if (r.frames > 0) {
      r.sound = fs::path(final_out.string() + ".sound.wav");
      r.out = final_out.parent_path() /
              (final_out.stem().string() + ".picture" +
               final_out.extension().string());
    }
    std::vector<media::ProgramLog> log;
    auto run = media::render_program(
        r,
        [](int done, int of) {
          if (done == of || done % 24 == 0) {
            std::fprintf(stderr, "  drawing %d/%d\n", done, of);
          }
        },
        nullptr, &log);
    for (const auto& l : log) {
      std::printf("%s\n", media::to_text(l).c_str());
    }
    if (!run.ok()) {
      return fail(run.error());
    }
    if (r.frames > 0) {
      std::error_code ec;
      if (!run->sound.empty()) {
        auto st = media::add_soundtrack(
            r.out, run->sound, final_out, 0, 0,
            r.codec == "hevc" ? media::SoundCodec::Aac
                              : media::SoundCodec::Pcm);
        fs::remove(r.out, ec);
        fs::remove(run->sound, ec);
        if (!st.ok()) {
          return fail(st.error());
        }
        std::printf("with its soundtrack\n");
      } else {
        fs::rename(r.out, final_out, ec);
      }
      r.out = final_out;
    }
    std::printf("%s: %d x %d, %s in %.2f s%s%s\n", r.out.c_str(), r.width,
                r.height,
                r.frames > 0 ? std::format("{} frames", r.frames).c_str()
                             : "a still",
                run->seconds,
                run->errors > 0
                    ? std::format(", {} errors", run->errors).c_str()
                    : "",
                run->empty ? " -- NOTHING DRAWN" : "");
    return run->empty ? 1 : 0;
  }

  // Extension packages as files: no controller needed.
  if (cmd == "ext" && !args.empty() &&
      (args[0] == "pack" || args[0] == "show" || args[0] == "check")) {
    if (args.size() < 2 || (args[0] == "pack" && args.size() < 3)) {
      return usage();
    }
    if (args[0] == "pack") {
      std::ifstream in(args[1]);
      const Json doc = Json::parse(in, nullptr, /*allow_exceptions=*/false);
      if (doc.is_discarded() || !doc.is_object()) {
        std::fprintf(stderr, "%s is not a JSON object\n", args[1].c_str());
        return 1;
      }
      if (const auto v = ext::admit(doc, ext::Interface::host()); !v.ok()) {
        std::fprintf(stderr, "warning: this Valtz would not take it: %s "
                     "%s\n", v.why.c_str(), to_text(v.args).c_str());
      }
      std::error_code ec;
      fs::create_directories(args[2], ec);
      const auto bytes = to_cbor(doc);
      const fs::path out = fs::path(args[2]) / ext::kManifestFile;
      std::ofstream o(out, std::ios::binary | std::ios::trunc);
      o.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
      if (!o) {
        std::fprintf(stderr, "cannot write %s\n", out.c_str());
        return 1;
      }
      std::printf("%s (%zu bytes)\n", out.c_str(), bytes.size());
      return 0;
    }
    if (args[0] == "show") {
      fs::path file = args[1];
      if (fs::is_directory(file)) {
        file /= ext::kManifestFile;
      }
      std::ifstream in(file, std::ios::binary);
      const std::vector<std::uint8_t> bytes(
          (std::istreambuf_iterator<char>(in)),
          std::istreambuf_iterator<char>());
      auto doc = ext::decode_manifest(bytes);
      if (!doc.ok()) {
        return fail(doc.error());
      }
      std::cout << to_text(*doc, 2) << "\n";
      return 0;
    }
    const auto e = ext::read_package(args[1]);
    Json j = ext::to_json(e, "en");
    j["manifest"] = e.doc;
    std::cout << to_text(j, 2) << "\n";
    return e.admitted() ? 0 : 1;
  }

  // "--unsaved": what the command changes stays in the working copy
  // (DESIGN §5b) instead of being saved to the package as it ends.
  const bool unsaved = std::erase(args, std::string("--unsaved")) > 0;
  ControllerConfig cfg;
  // Its working copies live on between runs: their history with them.
  cfg.keep_working_copies = true;
  cfg.with_engine = cmd == "generate" || cmd == "video" || cmd == "audio" ||
                    cmd == "quantize" || cmd == "compress" || cmd == "ops" ||
                    cmd == "train" || cmd == "trained" ||
                    cmd == "train-caption" ||
                    find_asset_operation(cmd) != nullptr ||
                    (cmd == "ext" && (args.empty() || args[0] == "list")) ||
                    cmd == "status" || cmd == "families" ||
                    cmd == "enhance" ||
                    cmd == "intent" || cmd == "download" || cmd == "caps" ||
                    cmd == "sources" || cmd == "wired" ||
                    // Read as the engine reads a checkpoint.
                    cmd == "read-speed" || cmd == "tp-bench" ||
                    cmd == "far-bench" ||
                    cmd == "auto" || cmd == "agent" ||
                    (cmd == "serve" && !args.empty() && args[0] == "run") ||
                    (cmd == "micro" && !args.empty() && args[0] == "ask") ||
                    // A plan's takes made, its prompts enhanced -- and
                    // what its Auto would run, read.
                    cmd == "plan" || cmd == "plan-from-video" ||
                    cmd == "plan-writing" ||
                    // A Matroska or an AVI: its streams copied by the
                    // engine's remux before it is read.
                    (cmd == "import" &&
                     std::ranges::any_of(args, [](const std::string& a) {
                       return Controller::needs_remux(a);
                     })) ||
                    // A generate node run.
                    (cmd == "gen" && args.size() > 1 && args[1] == "start") ||
                    // (Favor's options as the app has them: a refiner
                    // runs only with its graph -- the refine's past 768P.)
                    cmd == "tuning" ||
                    (cmd == "export" &&
                     !(args.size() == 1 && args[0] == "--formats"));
  // "--memory": what the engine holds in memory as the command ends --
  // the models kept warm, the checkpoints resident (the status bar's RAM
  // popover, Controller::memory_held).
  const bool show_memory = std::erase(args, std::string("--memory")) > 0;
  // "--memory-at <s>[,<s>...]": what it holds that far INTO the command
  // -- each model once by use, the working memory left (the popover's
  // figures while a job runs).
  std::vector<double> memory_at;
  for (std::size_t i = 0; i + 1 < args.size(); ++i) {
    if (args[i] != "--memory-at") {
      continue;
    }
    std::stringstream ss(args[i + 1]);
    for (std::string t; std::getline(ss, t, ',');) {
      memory_at.push_back(std::atof(t.c_str()));
    }
    args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
               args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
    break;
  }
  std::sort(memory_at.begin(), memory_at.end());
  // "--fleet": a member of its fleet for this run (DESIGN §11) -- what
  // this Mac cannot run, or not now, goes to a member that can.
  // A model COPIED from a member (`download <id> --from fleet:<member>`):
  // in the fleet for it, as --fleet is.
  const bool copying = cmd == "download" && std::ranges::any_of(
      args, [](const std::string& a) { return a.starts_with("fleet:"); });
  // "--run-on here|split|member:<id or name>": where a generation runs,
  // as Start's menu asks (GenerateImageRequest::run_on) -- in the fleet.
  std::string run_on;
  if (auto it = std::ranges::find(args, std::string("--run-on"));
      it != args.end() && it + 1 != args.end()) {
    run_on = *(it + 1);
    args.erase(it, it + 2);
  }
  const bool in_fleet = std::erase(args, std::string("--fleet")) > 0 ||
                        copying || !run_on.empty();
  cfg.fleet = in_fleet || cmd == "fleet";
  if (cmd == "fleet") {
    cfg.with_engine = args.empty() || args[0] == "serve" ||
                      args[0] == "status" || args[0] == "connect" ||
                      args[0] == "thunderbolt" || args[0] == "pair";
  }
  auto cr = Controller::create(cfg);
  if (!cr.ok()) {
    return fail(cr.error());
  }
  Controller& c = **cr;
  // Printed as main returns, whichever command ran -- before the
  // controller goes, with what it holds.
  struct MemoryAtEnd {
    Controller& c;
    bool        on;
    ~MemoryAtEnd()
    {
      if (on) {
        std::cout << to_text(Json{{"memory", c.memory_held()}}, 2) << "\n";
      }
    }
  } memory_at_end{c, show_memory};
  // Read on a thread of its own, joined as main returns -- before the
  // controller goes.
  std::mutex memory_at_mu;
  std::condition_variable_any memory_at_cv;
  std::jthread memory_at_reader;
  if (!memory_at.empty()) {
    memory_at_reader = std::jthread([&](std::stop_token stop) {
      const auto t0 = std::chrono::steady_clock::now();
      for (const double at : memory_at) {
        std::unique_lock lk(memory_at_mu);
        if (memory_at_cv.wait_until(
                lk, stop,
                t0 + std::chrono::milliseconds(
                         static_cast<std::int64_t>(at * 1000)),
                [] { return false; })) {
          return;
        }
        if (stop.stop_requested()) {
          return;
        }
        const Json m = c.memory_held();
        const auto g = jget<std::uint64_t>(m, "gpu_allocated", 0);
        const auto held = jget<std::uint64_t>(m, "attributed_bytes", 0);
        std::cout << to_text(Json{{"memory_at", at},
                                  {"models", jget(m, "models",
                                                  Json::array())},
                                  {"working_bytes",
                                   g > held ? g - held : 0},
                                  {"unowned_bytes",
                                   jget<std::uint64_t>(m, "unowned_bytes",
                                                       0)},
                                  {"gpu_allocated", g}},
                             2)
                  << "\n" << std::flush;
      }
    });
  }
  if (in_fleet) {
    // Its members reached first: a few seconds ($VALTZ_FLEET_WAIT).
    const char* w = std::getenv("VALTZ_FLEET_WAIT");
    const int wait = w ? std::atoi(w) : 5;
    for (int i = 0; i < wait * 10; ++i) {
      bool any = false;
      for (const auto& m : jget(c.fleet_status(), "members", Json())) {
        any = any || (jget<std::string>(m, "state", "") == "connected" &&
                      !jget(m, "self", Json::object()).empty());
      }
      if (any) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }
  // What the command changed, saved as it ends -- unless --unsaved, or
  // the project is untitled.
  struct SaveAtExit {
    Controller& c;
    bool        on;
    ~SaveAtExit()
    {
      if (!on) {
        return;
      }
      for (const auto pid : c.open_projects()) {
        const Json s = c.project_state(pid);
        if (jget(s, "dirty", false) && !jget(s, "untitled", false) &&
            g_clean_at_open.contains(pid.str())) {
          if (auto st = c.save_project(pid); !st.ok()) {
            std::fprintf(stderr, "valtzctl: could not save: %s\n",
                         st.error().message.c_str());
          }
        }
      }
    }
  } save_at_exit{c, !unsaved};

  if (cmd == "serve") {
    const bool show = std::erase(args, std::string("--show-token")) > 0;
    auto masked = [&](Json j) {
      if (!show && j.contains("token")) {
        j["token"] = j["token"].get<std::string>().empty() ? "" : "vz-...";
      }
      return j;
    };
    if (args.empty() || args[0] == "status") {
      const Json s = c.serve_settings();
      std::cout << to_text(masked(s), 2) << "\n";
      // Is something listening there (the app)?
      const int port = jget(s, "port", serve::kDefaultPort);
      auto h = serve::http_call("127.0.0.1", port, "GET", "/health", {}, "",
                                {}, 2000);
      std::cout << (h.ok() && h->status == 200
                        ? std::format("listening at http://127.0.0.1:{}\n",
                                      port)
                        : std::format("nothing listens at 127.0.0.1:{}\n",
                                      port));
      return 0;
    }
    if (args[0] == "token") {
      auto t = c.serve_new_token();
      if (!t.ok()) {
        return fail(t.error());
      }
      std::cout << *t << "\n";
      return 0;
    }
    if (args[0] == "set" && args.size() >= 2) {
      Json j = Json::object();
      std::stringstream ss(args[1]);
      for (std::string kv; std::getline(ss, kv, ',');) {
        const auto eq = kv.find('=');
        if (eq == std::string::npos) {
          return usage();
        }
        const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
        if (v == "on" || v == "true") {
          j[k] = true;
        } else if (v == "off" || v == "false") {
          j[k] = false;
        } else if (!v.empty() &&
                   std::ranges::all_of(v, [](char ch) {
                     return std::isdigit(static_cast<unsigned char>(ch));
                   })) {
          j[k] = std::atoi(v.c_str());
        } else {
          j[k] = v;
        }
      }
      if (auto st = c.set_serve_settings(j); !st.ok()) {
        return fail(st.error());
      }
      std::cout << to_text(masked(c.serve_settings()), 2) << "\n";
      return 0;
    }
    if (args[0] == "run") {
      Json over = {{"mcp", true}, {"provider", true}};
      std::optional<ProjectId> pid;
      for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--port" && i + 1 < args.size()) {
          over["port"] = std::atoi(args[++i].c_str());
        } else if (args[i] == "--lan") {
          over["lan"] = true;
        } else if (args[i] == "--mcp-only") {
          over["provider"] = false;
        } else if (args[i] == "--provider-only") {
          over["mcp"] = false;
        } else if (args[i] == "--project" && i + 1 < args.size()) {
          const fs::path pkg = args[++i];
          auto p = fs::exists(pkg)
                       ? open_or_fail(c, pkg)
                       : c.create_project(pkg, pkg.stem().string());
          if (!p.ok()) {
            return fail(p.error());
          }
          pid = *p;
        }
      }
      if (pid) {
        c.serve_front_project(*pid);
      }
      if (auto st = c.serve_open(over); !st.ok()) {
        return fail(st.error());
      }
      const Json state = c.serve_state();
      std::fprintf(stderr,
                   "Valtz server at %s (MCP %s, provider %s) -- token %s\n"
                   "  MCP: %s/mcp\n  OpenAI: %s/v1   Anthropic: %s\n"
                   "Interrupt to stop.\n",
                   jget<std::string>(state, "url", "").c_str(),
                   jget(state, "mcp", false) ? "on" : "off",
                   jget(state, "provider", false) ? "on" : "off",
                   show ? jget<std::string>(c.serve_settings(), "token", "")
                              .c_str()
                        : "(valtzctl serve --show-token)",
                   jget<std::string>(state, "url", "").c_str(),
                   jget<std::string>(state, "url", "").c_str(),
                   jget<std::string>(state, "url", "").c_str());
      static std::atomic<bool> interrupted{false};
      std::signal(SIGINT, [](int) { interrupted.store(true); });
      std::signal(SIGTERM, [](int) { interrupted.store(true); });
      while (!interrupted.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        Event ev;
        while (c.events().wait(ev, 0)) {
          if (ev.kind == "log") {
            continue;
          }
        }
      }
      c.serve_close();
      return 0;
    }
    return usage();
  }
  if (cmd == "hw") {
    std::cout << to_text(Json(c.hardware()), 2) << "\n";
    const auto* a = c.assistant_model();
    std::cout << "assistant model for this tier: "
              << (a ? a->name : "none") << "\n";
    return 0;
  }
  if (cmd == "families") {
    const Json t = c.capability_tree();
    for (const auto& f : t["families"]) {
      std::string feats;
      for (const auto& ft : f["features"]) {
        feats += std::format(" [{}] {}", ft["available"].get<bool>()
                                             ? "x" : " ",
                             ft["feature"].get<std::string>());
      }
      std::printf("%s%s\n", f["name"].get<std::string>().c_str(),
                  feats.c_str());
      // The attribution its license asks for (ACE Music's).
      if (const Json cr = jget(f, "credit", Json()); cr.is_object()) {
        std::printf("  made with %s -- %s\n",
                    jget<std::string>(cr, "name", "").c_str(),
                    jget<std::string>(cr, "url", "").c_str());
      }
      for (const auto& m : f["members"]) {
        // Its configuration alone (catalog `frame`): runs with a DiT
        // given apart.
        const auto state = jget(m, "frame", false)
                               ? std::string("frame")
                               : m["state"].get<std::string>();
        const auto src = m["source"].get<std::string>();
        // Compressed in its download's place, or what compressing would
        // take (DESIGN §8b).
        std::string small;
        if (const Json cm = jget(m, "compressed", Json()); cm.is_object()) {
          small = !jget(cm, "original_kept", false)
              ? std::format("  {}-bit copy (was {:.1f} GB)",
                            jget(cm, "bits", 0),
                            jget(cm, "original_bytes", 0.0) / 1e9)
              : std::format("  {}-bit copy ({:.1f} GB) beside the "
                            "original, {} in use", jget(cm, "bits", 0),
                            jget(cm, "bytes", 0.0) / 1e9,
                            jget(cm, "in_use", true) ? "the copy"
                                                     : "the original");
        } else if (state == "frame") {
          small = "  (its configuration alone: runs with a DiT given "
                  "apart -- Custom's HyperFlow H3 Flash, pi-H3, --dit)";
        } else if (const Json cp = jget(m, "compress", Json());
                   cp.is_object()) {
          for (const auto& w : jget(cp, "widths", Json::array())) {
            small += std::format("  {}-bit ~{:.1f} GB", jget(w, "bits", 0),
                                 jget(w, "bytes", 0.0) / 1e9);
          }
          if (small.empty()) {
            small = "  (compress: " + jget<std::string>(cp, "why", "") +
                    ")";
          }
        }
        // Where it downloads from, where that differs: a source that
        // does not carry it, a mirror's own name for it.
        if (state != "installed" && m.contains("sources")) {
          const auto hf = jget<std::string>(m, "hf_path", "");
          for (const auto& s : jget(t, "download_sources", Json::array())) {
            const auto name = jget<std::string>(s, "name", "");
            std::string there;
            for (const auto& ms : m["sources"]) {
              if (jget<std::string>(ms, "name", "") == name) {
                there = jget<std::string>(ms, "path", "");
              }
            }
            const auto label = jget<std::string>(s, "label", name);
            if (there.empty()) {
              small += "  (not on " + label + ")";
            } else if (there != hf) {
              small += "  (" + label + ": " + there + ")";
            }
          }
        }
        std::printf("  %-9s %-6s %-40s %s%s\n", state.c_str(),
                    src.empty() ? "-" : src.c_str(),
                    m["label"].get<std::string>().c_str(),
                    m["model"].get<std::string>().c_str(), small.c_str());
      }
    }
    return 0;
  }
  if (cmd == "storage") {
    Json r = c.storage_report();
    auto gb = [](const Json& b) {
      return std::format("{:8.2f} GB", b.get<double>() / 1e9);
    };
    // Each list in the order Settings > Storage offers: by size, by when
    // it was made, by name; descending by default.
    std::string by = "size";
    bool asc = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (args[i] == "--sort" && i + 1 < args.size()) {
        by = args[++i];
        if (by != "size" && by != "created" && by != "name") {
          return usage();
        }
      } else if (args[i] == "--asc") {
        asc = true;
      } else if (args[i] == "--desc") {
        asc = false;
      }
    }
    auto order = [&](Json& items, const char* name_key) {
      std::vector<Json> v(items.begin(), items.end());
      std::ranges::stable_sort(v, [&](const Json& a, const Json& b) {
        int c = 0;
        if (by == "size") {
          c = jget<std::int64_t>(a, "bytes", 0) <
                      jget<std::int64_t>(b, "bytes", 0)
                  ? -1
              : jget<std::int64_t>(a, "bytes", 0) >
                      jget<std::int64_t>(b, "bytes", 0)
                  ? 1 : 0;
        } else if (by == "created") {
          c = jget<std::int64_t>(a, "created", 0) <
                      jget<std::int64_t>(b, "created", 0)
                  ? -1
              : jget<std::int64_t>(a, "created", 0) >
                      jget<std::int64_t>(b, "created", 0)
                  ? 1 : 0;
        } else {
          c = jget<std::string>(a, name_key, "").compare(
              jget<std::string>(b, name_key, ""));
          c = c < 0 ? -1 : c > 0 ? 1 : 0;
        }
        return asc ? c < 0 : c > 0;
      });
      items = Json(v);
    };
    order(r["models"]["items"], "repo");
    order(r["projects"]["items"], "name");
    auto made = [](const Json& j) {
      const std::time_t t = jget<std::int64_t>(j, "created", 0) / 1000;
      if (t <= 0) {
        return std::string("          ");
      }
      std::tm tm{};
      localtime_r(&t, &tm);
      char buf[16];
      std::strftime(buf, sizeof buf, "%Y-%m-%d", &tm);
      return std::string(buf);
    };
    // Each drive Valtz keeps something on, as Settings > Storage draws a
    // bar for each: the internal one, then any external one a folder of
    // Valtz's is on (a network share none).
    for (const auto& v : jget(r, "volumes", Json::array())) {
      const bool in = jget(v, "internal", true);
      std::string what = in ? "internal" : "EXTERNAL";
      if (!in && !jget<std::string>(v, "protocol", "").empty()) {
        what += " (" + jget<std::string>(v, "protocol", "") + ")";
      }
      std::printf("volume   %s of %s free  %s %s: models %s, projects "
                  "%s, cache %s\n",
                  gb(v["free"]).c_str(), gb(v["capacity"]).c_str(),
                  what.c_str(), jget<std::string>(v, "name", "").c_str(),
                  gb(v["models"]).c_str(), gb(v["projects"]).c_str(),
                  gb(v["cache"]).c_str());
    }
    std::printf("models   %s  %s\n", gb(r["models"]["bytes"]).c_str(),
                r["models"]["root"].get<std::string>().c_str());
    for (const auto& m : r["models"]["items"]) {
      std::printf("  %s  %s  %s\n", gb(m["bytes"]).c_str(),
                  made(m).c_str(), m["repo"].get<std::string>().c_str());
    }
    std::printf("projects %s  %s\n", gb(r["projects"]["bytes"]).c_str(),
                r["projects"]["root"].get<std::string>().c_str());
    for (const auto& p : r["projects"]["items"]) {
      std::printf("  %s  %s  %s\n", gb(p["bytes"]).c_str(),
                  made(p).c_str(), p["name"].get<std::string>().c_str());
    }
    std::printf("cache    %s  (budget %s)\n",
                gb(r["cache"]["bytes"]).c_str(),
                gb(r["cache"]["budget"]).c_str());
    return 0;
  }
  if (cmd == "micro" && !args.empty() && args[0] == "ask") {
    // A task's words tried: asked as its tasks are, pictures shown.
    std::string text;
    std::vector<fs::path> images;
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--image" && i + 1 < args.size()) {
        images.push_back(args[++i]);
      } else {
        text += (text.empty() ? "" : " ") + args[i];
      }
    }
    if (text.empty()) {
      return usage();
    }
    auto r = c.ask_micro(text, images);
    if (!r.ok()) {
      return fail(r.error());
    }
    std::printf("%s\n", r->c_str());
    return 0;
  }
  if (cmd == "plan-writing") {
    // Write Plan from Video's parts (DESIGN §4ab), "k=on|off ...".
    Json changes = Json::object();
    for (const auto& a : args) {
      const auto eq = a.find('=');
      if (eq == std::string::npos) {
        return usage();
      }
      const std::string k = a.substr(0, eq), v = a.substr(eq + 1);
      if (k == "every") {
        // auto, seconds a frame, frames a second ("4/s"), or a frame in
        // so many of the clip's own ("2f").
        if (v.size() > 1 && v.back() == 'f') {
          const int n = std::atoi(v.c_str());
          if (n <= 0) {
            return usage();
          }
          changes["every_frames"] = n;
          continue;
        }
        double s = 0;
        if (v != "auto") {
          const auto slash = v.find("/s");
          const double x = std::atof(v.c_str());
          if (x <= 0) {
            return usage();
          }
          s = slash != std::string::npos ? 1.0 / x : x;
        }
        changes["every"] = s;
        continue;
      }
      if (k == "size") {
        changes["size"] = v == "default" ? std::string() : v;
        continue;
      }
      if (k == "language") {
        changes["language"] = v == "zh-cn" || v == "zh-CN" ? "zh" : v;
        continue;
      }
      if (k != "people" && k != "summary" && k != "transcript" &&
          k != "tempo" && k != "subtitles" && k != "text" &&
          k != "separate") {
        return usage();
      }
      changes[k] = v == "on" || v == "true" || v == "1";
    }
    if (!changes.empty()) {
      if (auto st = c.set_plan_writing(changes); !st.ok()) {
        return fail(st.error());
      }
    }
    const Json pw = c.plan_writing();
    const double every = jget(pw, "every", 0.0);
    const auto size = jget<std::string>(pw, "size", "");
    const int every_frames = jget(pw, "every_frames", 0);
    std::printf("language   %s\n",
                jget<std::string>(pw, "language", "en") == "zh"
                    ? "zh (Simplified Chinese)"
                    : "en (English)");
    std::printf("watching   every %s, size %s\n",
                every_frames > 0
                    ? std::format("{} frames", every_frames).c_str()
                : every > 0 ? std::format("{:g} s", every).c_str()
                            : "auto",
                size.empty()
                    ? std::format("default ({})",
                                  jget<std::string>(pw, "video_size", ""))
                          .c_str()
                    : size.c_str());
    for (const auto& f : jget(pw, "features", Json::array())) {
      std::printf("%-10s %-3s %-9s %s\n",
                  jget<std::string>(f, "id", "").c_str(),
                  !jget(f, "switchable", true) ? "-"
                  : jget(f, "on", false)   ? "on"
                                           : "off",
                  jget(f, "ready", false) ? "ready" : "not ready",
                  jget<std::string>(f, "by", "").c_str());
      for (const auto& m : jget(f, "models", Json::array())) {
        std::printf("             %-8s %-28s %s\n",
                    jget<std::string>(m, "need", "").c_str(),
                    jget<std::string>(m, "id", "").c_str(),
                    jget<std::string>(m, "state", "").c_str());
      }
    }
    return 0;
  }
  if (cmd == "micro") {
    // The micro agent (DESIGN §9c): its model and its tasks, "k=v ...".
    Json changes = Json::object();
    for (const auto& a : args) {
      const auto eq = a.find('=');
      if (eq == std::string::npos) {
        return usage();
      }
      const std::string k = a.substr(0, eq), v = a.substr(eq + 1);
      if (k == "model") {
        changes["model"] = v == "auto" ? std::string() : v;
      } else if (k == "names" || k == "refine" || k == "enhance") {
        changes[k] = v == "on" || v == "true" || v == "1";
      } else {
        return usage();
      }
    }
    if (!changes.empty()) {
      if (auto st = c.set_micro(changes); !st.ok()) {
        return fail(st.error());
      }
    }
    const Json m = c.micro_settings();
    const auto on = [&](const char* k) {
      return jget(m, k, false) ? "on" : "off";
    };
    const auto choice = jget<std::string>(m, "model", "");
    std::printf("micro agent: %s (chosen: %s)\n",
                jget<std::string>(m, "using", "").empty()
                    ? "none"
                    : jget<std::string>(m, "using", "").c_str(),
                choice.empty() ? "auto" : choice.c_str());
    std::printf("  names %s, refine %s, enhance %s\n", on("names"),
                on("refine"), on("enhance"));
    for (const auto& e : jget(m, "models", Json::array())) {
      std::printf("  %-14s %-12s %.1f GB  from %d GB  %s\n",
                  jget<std::string>(e, "id", "").c_str(),
                  jget<std::string>(e, "state", "").c_str(),
                  jget(e, "disk_gb", 0.0), jget(e, "min_ram_gb", 0),
                  jget<std::string>(e, "license", "").c_str());
    }
    return 0;
  }
  if (cmd == "assistant") {
    // --drafter's bits, given anywhere on the line.
    int bits = c.assistants().value("drafter_bits", 8);
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
      if (args[i] == "--bits") {
        bits = std::atoi(args[i + 1].c_str());
      }
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
      Status st = ok_status();
      if (args[i] == "--keep" && i + 1 < args.size()) {
        st = c.set_assistant_keep_loaded(std::atof(args[++i].c_str()));
      } else if (args[i] == "--video-every" && i + 1 < args.size()) {
        st = c.set_video_every(every_arg(args[++i]));
      } else if (args[i] == "--video-size" && i + 1 < args.size()) {
        st = c.set_video_size(args[++i]);
      } else if (args[i] == "--bits" && i + 1 < args.size()) {
        ++i;
        st = c.set_assistant_drafter(
            c.assistants().value("drafter", std::string("mtp")), bits);
      } else if (args[i] == "--drafter" && i + 1 < args.size()) {
        st = c.set_assistant_drafter(args[++i], bits);
      } else if (args[i] == "--thinking" && i + 1 < args.size()) {
        // A helper's thinking: the one in use, else --for's.
        std::string model = c.assistants().value("using", std::string());
        for (std::size_t k = 0; k + 1 < args.size(); ++k) {
          if (args[k] == "--for") {
            model = args[k + 1];
          }
        }
        st = c.set_helper_thinking(model, args[++i]);
      } else if (args[i] == "--for" && i + 1 < args.size()) {
        ++i;
      } else if (args[i] == "--context" && i + 1 < args.size()) {
        ++i;
        st = c.set_assistant_context(
            args[i] == "auto" ? 0 : std::atoll(args[i].c_str()));
      } else {
        st = c.choose_assistant(args[i] == "auto" ? "" : args[i]);
      }
      if (!st.ok()) {
        return fail(st.error());
      }
    }
    const Json a = c.assistants();
    const auto choice = a["choice"].get<std::string>();
    if (const auto ctx = jget<std::int64_t>(a, "context", 0); ctx > 0) {
      std::printf("context  at most %lld tokens\n",
                  static_cast<long long>(ctx));
    } else {
      std::printf("context  auto: each helper's own, as memory holds it\n");
    }
    std::printf("chosen   %s\nauto     %s\nusing    %s\nkept     %g s "
                "after a request\ndrafter  %s%s\n",
                choice.empty() ? "auto" : choice.c_str(),
                a["auto"].get<std::string>().c_str(),
                a["using"].get<std::string>().c_str(),
                jget(a, "keep_loaded", 0.0),
                jget<std::string>(a, "drafter", "mtp").c_str(),
                jget<std::string>(a, "drafter", "") == "dflash"
                    ? std::format(" ({}-bit)", jget(a, "drafter_bits", 8))
                          .c_str()
                    : "");
    const double every = jget(a, "video_every", 0.0);
    const std::string video_every =
        every > 0 ? std::format("a frame every {:g} s", every)
        : c.video_every(10) < 0.2
            ? std::string("auto: 8 a second up to 10 s, 4 up to 20, 2 up "
                          "to 40, then one a second")
            : std::string("auto: 8 a second up to 5 s, 4 up to 10, 2 up "
                          "to 20, 1 up to 40, then one every 2 s");
    std::printf("video    %s; frames %s (memory %g GB/s)\n",
                video_every.c_str(),
                jget<std::string>(a, "video_size", "standard").c_str(),
                jget(a, "memory_bandwidth_gbs", 0.0));
    for (const auto& m : a["models"]) {
      std::string drafter;
      if (m.contains("drafter")) {
        drafter = std::format("  drafter {} ({})",
                              m["drafter"]["id"].get<std::string>(),
                              m["drafter"]["state"].get<std::string>());
      }
      if (m.contains("dflash")) {
        drafter += std::format("  dflash {} ({})",
                               m["dflash"]["id"].get<std::string>(),
                               m["dflash"]["state"].get<std::string>());
      }
      if (m.contains("context")) {
        // Given, of the model's own (Auto's; what this Mac's memory
        // holds, the most Settings' Context offers).
        drafter += std::format("  context {} of {} (auto {}, fits {})",
                               jget(m["context"], "here", 0),
                               jget(m["context"], "model", 0),
                               jget(m["context"], "auto", 0),
                               jget(m["context"], "fits", 0));
      }
      // Never Auto's: chosen by name alone (an abliterated helper).
      if (jget(m, "by_name", false)) {
        drafter += "  by name only";
      }
      if (const Json th = jget(m, "thinking", Json()); th.is_object()) {
        std::string levels;
        for (const auto& l : jget(th, "levels", Json::array())) {
          levels += (levels.empty() ? "" : "|") + l.get<std::string>();
        }
        drafter += std::format("  thinking {} of {}{}",
                               jget<std::string>(th, "level", "off"),
                               levels,
                               jget(th, "always", false)
                                   ? " (always reasons)" : "");
      }
      const Json& sm = m["sampling"];
      const std::string sampler =
          sm.empty() ? std::string("greedy")
                     : std::format("t {} p {} k {} presence {}",
                                   jget(sm, "temperature", 1.0),
                                   jget(sm, "top_p", 1.0),
                                   jget(sm, "top_k", 0),
                                   jget(sm, "presence_penalty", 0.0));
      std::printf("  %-18s %-10s %-7s %5.1f GB  >=%2d GB  %s%s%s\n",
                  m["id"].get<std::string>().c_str(),
                  m["state"].get<std::string>().c_str(),
                  m["fits"].get<bool>() ? "fits" : "too big",
                  m["disk_gb"].get<double>(),
                  m["min_ram_gb"].get<int>(), sampler.c_str(),
                  m["mtp"].get<bool>() ? "  mtp" : "", drafter.c_str());
    }
    return 0;
  }
  if (cmd == "unlink") {
    if (args.empty()) {
      return usage();
    }
    const bool parts = args.size() > 1 && args[1] == "--drawthings";
    auto st = c.unlink_model(args[0], parts);
    return st.ok() ? 0 : fail(st.error());
  }
  if (cmd == "link" || cmd == "check") {
    if (args.empty() || (cmd == "link" && args.size() < 2)) {
      return usage();
    }
    auto r = cmd == "link"
        ? c.link_model(args[0], args[1])
        : c.check_model(args[0], args.size() > 1 ? args[1] : "");
    if (!r.ok()) {
      return fail(r.error());
    }
    print_check(*r);
    if (cmd == "link") {
      const bool linked = jget(*r, "linked", false);
      std::printf("%s %s\n", linked ? "linked" : "not linked:",
                  jget<std::string>(*r, "path", "").c_str());
      const Json parts = jget(*r, "parts", Json::object());
      for (auto it = parts.begin(); linked && it != parts.end(); ++it) {
        std::printf("  its %s: %s\n", it.key().c_str(),
                    it->get<std::string>().c_str());
      }
      return linked ? 0 : 1;
    }
    return jget(*r, "usable", false) ? 0 : 1;
  }
  if (cmd == "far-lend") {
    // far-lend [--gb N|auto] [--port P] [--key HEX] [--seconds S]: this
    // Mac's memory lent to another's expert cache (DESIGN §11e), each
    // session sized as it starts, until stopped (Ctrl-C) or S seconds.
    std::string gb = "auto";
    std::string files;
    std::vector<std::uint8_t> key;
    int port = 0;
    double seconds = 0;
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
      if (args[i] == "--gb") {
        gb = args[i + 1];
      } else if (args[i] == "--files") {
        files = args[i + 1];
      } else if (args[i] == "--port") {
        port = std::atoi(args[i + 1].c_str());
      } else if (args[i] == "--key") {
        key = far_wire::from_hex(args[i + 1].data(), args[i + 1].size());
        if (key.empty()) { return usage(); }
      } else if (args[i] == "--seconds") {
        seconds = std::atof(args[i + 1].c_str());
      }
    }
    fleet::FarLender::Options o;
    o.size = [gb] { return fleet::lend_bytes_for(gb); };
    o.key = [key] { return key; };
    o.port = port;
    o.files = files;
    std::printf("lendable now: %llu GB (lends %s)\n",
                (unsigned long long)(fleet::lendable_bytes() >> 30),
                gb.c_str());
    auto l = fleet::FarLender::start(std::move(o));
    if (!l.ok()) { return fail(l.error()); }
    std::printf("lending on port %d%s\n", (*l)->port(),
                key.empty() ? " (no key)" : "");
    std::fflush(stdout);
    static std::atomic<bool> g_far_stop{false};
    std::signal(SIGINT, [](int) { g_far_stop.store(true); });
    std::signal(SIGTERM, [](int) { g_far_stop.store(true); });
    const auto t0 = std::chrono::steady_clock::now();
    fleet::FarLender::Traffic last{};
    while (!g_far_stop.load()) {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      const double el = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - t0).count();
      const auto t = (*l)->traffic();
      const double gd = t.gpu_calls > last.gpu_calls
                            ? (double)(t.gpu_calls - last.gpu_calls)
                            : 0.0;
      if (t.read != last.read || t.written != last.written ||
          t.connections != last.connections || t.lent != last.lent ||
          t.compute_calls != last.compute_calls) {
        std::printf("%6.0f s  lent %llu GB  %d connections  read %.2f GB "
                    "(%.2f GB/s)  written %.2f GB (%.2f GB/s)  run here "
                    "%llu experts in %llu calls (%.0f calls/s, %.0f us "
                    "on the GPU: lag %.0f, run %.0f, notice %.0f)\n",
                    el, (unsigned long long)(t.lent >> 30), t.connections,
                    (double)t.read / 1e9,
                    (double)(t.read - last.read) / 5e9,
                    (double)t.written / 1e9,
                    (double)(t.written - last.written) / 5e9,
                    (unsigned long long)t.computed,
                    (unsigned long long)t.compute_calls,
                    (double)(t.compute_calls - last.compute_calls) / 5.0,
                    t.compute_calls > last.compute_calls
                        ? (double)(t.compute_us - last.compute_us) /
                              (double)(t.compute_calls - last.compute_calls)
                        : 0.0,
                    gd > 0 ? (t.gpu_lag_us - last.gpu_lag_us) / gd : 0.0,
                    gd > 0 ? (t.gpu_run_us - last.gpu_run_us) / gd : 0.0,
                    gd > 0 ? (t.gpu_notice_us - last.gpu_notice_us) / gd
                           : 0.0);
        std::fflush(stdout);
        last = t;
      }
      if (seconds > 0 && el >= seconds) { break; }
    }
    return 0;
  }
  if (cmd == "far-bench") {
    // far-bench '<valtz-far params>' [--mb 4,16,64] [--rounds 20]
    // [--parallel 6]: memory lent, measured (DESIGN §11e).
    if (args.empty()) { return usage(); }
    const Json params = Json::parse(args[0], nullptr, false);
    if (params.is_discarded() || !params.is_object()) { return usage(); }
    std::vector<std::size_t> sizes = {4u << 20, 16u << 20, 64u << 20};
    int rounds = 20, parallel = 6;
    for (std::size_t i = 1; i + 1 < args.size(); ++i) {
      if (args[i] == "--rounds") {
        rounds = std::max(1, std::atoi(args[i + 1].c_str()));
      } else if (args[i] == "--parallel") {
        parallel = std::max(1, std::atoi(args[i + 1].c_str()));
      } else if (args[i] == "--mb") {
        sizes.clear();
        std::stringstream ss(args[i + 1]);
        for (std::string t; std::getline(ss, t, ',');) {
          sizes.push_back(static_cast<std::size_t>(std::atof(t.c_str()) *
                                                   (1 << 20)));
        }
      }
    }
    auto r = c.far_bench(params, sizes, rounds, parallel);
    if (!r.ok()) { return fail(r.error()); }
    std::cout << std::format("{}\nsetup {:.0f} ms\n",
                             jget<std::string>(*r, "describe", ""),
                             jget(*r, "setup_ms", 0.0));
    for (const Json& row : jget(*r, "sizes", Json::array())) {
      std::cout << std::format(
          "{:>10} bytes x {}  write {:>6.2f} GB/s  read {:>6.2f} GB/s "
          "({:.0f} us a round)\n",
          jget<std::uint64_t>(row, "bytes", 0), parallel,
          jget(row, "write_gbs", 0.0), jget(row, "read_gbs", 0.0),
          jget(row, "read_us", 0.0));
    }
    return 0;
  }
  if (cmd == "tp-bench") {
    // tp-bench '<tensor_parallel json>' [--mb 1,16,64] [--rounds 20]:
    // a split's link measured with no model, the other Mac running the
    // other rank (DESIGN §11c).
    if (args.empty()) {
      return usage();
    }
    const Json tp = Json::parse(args[0], nullptr, false);
    if (tp.is_discarded() || !tp.is_object()) {
      return usage();
    }
    std::vector<std::size_t> sizes = {64u << 10, 1u << 20, 4u << 20,
                                      16u << 20, 64u << 20};
    int rounds = 20;
    for (std::size_t i = 1; i + 1 < args.size(); ++i) {
      if (args[i] == "--rounds") {
        rounds = std::max(1, std::atoi(args[i + 1].c_str()));
      } else if (args[i] == "--mb") {
        sizes.clear();
        std::stringstream ss(args[i + 1]);
        for (std::string t; std::getline(ss, t, ',');) {
          sizes.push_back(static_cast<std::size_t>(std::atof(t.c_str()) *
                                                   (1 << 20)));
        }
      }
    }
    auto r = c.tp_bench(tp, sizes, rounds);
    if (!r.ok()) {
      return fail(r.error());
    }
    std::cout << std::format("setup {:.0f} ms\n",
                             jget(*r, "setup_ms", 0.0));
    for (const Json& row : jget(*r, "sizes", Json::array())) {
      std::cout << std::format(
          "{:>10} bytes  {:>9.1f} us  {:>6.2f} GB/s each way\n",
          jget<std::uint64_t>(row, "bytes", 0), jget(row, "us", 0.0),
          jget(row, "gbs", 0.0));
    }
    return 0;
  }
  if (cmd == "read-speed") {
    if (args.empty()) {
      return usage();
    }
    double seconds = 10.0;
    for (std::size_t i = 1; i + 1 < args.size(); ++i) {
      if (args[i] == "--seconds") {
        seconds = std::atof(args[i + 1].c_str());
      }
    }
    auto r = c.measure_read_speed(args[0], seconds);
    if (!r.ok()) {
      return fail(r.error());
    }
    const Json& s = *r;
    auto gb = [](const Json& j, const char* k) {
      return static_cast<double>(jget<std::uint64_t>(j, k, 0)) / 1e9;
    };
    std::printf("%s at %s\n", args[0].c_str(),
                jget<std::string>(s, "path", "").c_str());
    for (const auto& p : jget(s, "places", Json::array())) {
      const Json v = jget(p, "volume", Json::object());
      std::string kind = jget(v, "network", false) ? "network"
                         : jget(v, "internal", true) ? "internal"
                                                     : "EXTERNAL";
      for (const char* k : {"protocol", "device"}) {
        if (auto t = jget<std::string>(v, k, ""); !t.empty()) {
          kind += ", " + t;
        }
      }
      // Through the engine's reader (its tensors), or raw (no file of
      // the drive's is one it reads so).
      const bool engine = jget<std::uint64_t>(p, "engine", 0) > 0;
      std::printf("  %s (%s), %d files: read %.2f GB in %.2f s = %.2f GB/s"
                  " (of %.2f GB; %.2f GB in memory, not read; %s; %s)\n",
                  jget<std::string>(v, "name", "?").c_str(), kind.c_str(),
                  jget(p, "files", 0), gb(p, "read"),
                  jget(p, "seconds", 0.0), jget(p, "gbps", 0.0),
                  gb(p, "total"), gb(p, "cached"),
                  jget(p, "whole", false) ? "whole" : "sampled",
                  engine ? "as the engine reads its tensors" : "read raw");
    }
    std::printf("read speed %.2f GB/s%s\n", jget(s, "gbps", 0.0),
                jget(s, "busy", false)
                    ? " (other work ran beside it: may read low)" : "");
    if (auto e = jget<std::string>(s, "error", ""); !e.empty()) {
      std::printf("error: %s\n", e.c_str());
    }
    return jget<std::uint64_t>(s, "read", 0) > 0 ? 0 : 1;
  }
  if (cmd == "status") {
    // The ANE's reading is a delta: a first call starts it, a second a
    // second later reads it.
    c.machine_status();
    std::this_thread::sleep_for(std::chrono::seconds(1));
    Json j = c.machine_status();
    if (!args.empty() && args[0] == "--thermal") {
      j["thermal"] = c.gpu_thermal(600);
    }
    std::cout << to_text(j, 2) << "\n";
    return 0;
  }
  if (cmd == "caps") {
    Json arr = Json::array();
    for (const auto& s : c.capabilities()) {
      arr.push_back(s);
    }
    std::cout << to_text(arr, 2) << "\n";
    return 0;
  }
  if (cmd == "paths") {
    const AppPaths p = c.paths();
    std::printf("projects  %s\nmodels    %s\ncache     %s (%llu of %llu MB, "
                "%s)\nengine    %s\n",
                p.projects.c_str(), p.models.c_str(), p.cache.c_str(),
                static_cast<unsigned long long>(c.cache().size_bytes() >> 20),
                static_cast<unsigned long long>(
                    c.cache().budget_bytes() >> 20),
                c.cache().on_internal_volume() ? "internal" : "EXTERNAL",
                p.engine.c_str());
    return 0;
  }
  // THE INTRO's SETUP (DESIGN §10e): what the uses chosen would download.
  if (cmd == "onboarding") {
    std::vector<std::string> uses;
    for (int i = 2; i < argc; ++i) {
      if (std::string_view(argv[i]) != "plan") {
        uses.emplace_back(argv[i]);
      }
    }
    const Json plan = c.onboarding_plan(uses);
    for (const auto& u : plan["uses"]) {
      std::printf("%-6s %s%s\n", jget<std::string>(u, "use", "").c_str(),
                  jget<std::string>(u, "name", "(none here)").c_str(),
                  jget(u, "ready", false) ? "  (ready)" : "");
    }
    for (const auto& it : plan["items"]) {
      std::string uses_of;
      for (const auto& x : it["uses"]) {
        uses_of += (uses_of.empty() ? "" : ",") + x.get<std::string>();
      }
      std::printf("  %-12s %-50s %8.2f GB  [%s]%s\n",
                  jget<std::string>(it, "state", "").c_str(),
                  jget<std::string>(it, "name", "").c_str(),
                  jget<double>(it, "needs_bytes", 0) / 1e9, uses_of.c_str(),
                  jget(it, "gated", false) ? "  GATED" : "");
    }
    const Json d = plan["destination"];
    std::printf("download %.2f GB%s (%.2f GB credited) to %s: %.1f GB free, "
                "%.1f GB after%s\n",
                jget<double>(plan, "download_bytes", 0) / 1e9,
                jget(plan, "estimated", false) ? " (about)" : "",
                jget<double>(plan, "credited_bytes", 0) / 1e9,
                jget<std::string>(d, "drive", "?").c_str(),
                jget<double>(d, "free_bytes", 0) / 1e9,
                jget<double>(d, "after_bytes", 0) / 1e9,
                jget(d, "short", false) ? "  -- NOT ENOUGH ROOM" : "");
    return 0;
  }
  if (cmd == "locations") {
    const auto print = [&c] {
      const Json l = c.locations();
      const auto line = [](const char* what, const Json& j) {
        const bool there = jget(j, "there", false);
        std::printf("%-9s %s  (%s%s)\n", what,
                    jget<std::string>(j, "path", "").c_str(),
                    !there ? "NOT THERE"
                    : jget(j, "internal", true) ? "internal"
                                                : "EXTERNAL",
                    jget(j, "is_default", false) ? ", default" : "");
      };
      line("projects", jget(l, "projects", Json::object()));
      line("models", jget(l, "models", Json::object()));
      for (const auto& k : jget(jget(l, "models", Json::object()), "kept",
                                Json::array())) {
        line("  kept", k);
      }
      if (const Json sl = jget(l, "models_slow", Json());
          sl.is_object()) {
        line("slow", sl);
        std::printf("          %llu MB of models\n",
                    static_cast<unsigned long long>(
                        jget<std::uint64_t>(sl, "bytes", 0) >> 20));
      }
      const Json cache = jget(l, "cache", Json::object());
      line("cache", cache);
      std::printf("          %llu MB in use at %s\n",
                  static_cast<unsigned long long>(
                      jget<std::uint64_t>(cache, "bytes", 0) >> 20),
                  jget<std::string>(cache, "in_use", "").c_str());
      if (const Json m = jget(l, "moving", Json()); m.is_object()) {
        std::printf("moving    %s%s to %s\n",
                    jget<std::string>(m, "what", "").c_str(),
                    jget<std::string>(m, "model", "").empty()
                        ? ""
                        : (" " + jget<std::string>(m, "model", "")).c_str(),
                    jget<std::string>(m, "to", "").c_str());
      }
    };
    if (args.empty()) {
      print();
      return 0;
    }
    const std::string what = args[0];
    // The SLOW models folder: `locations slow <dir>`, `--none` to let it
    // go (refused while it holds models).
    if (what == "slow") {
      if (args.size() < 2) {
        std::fprintf(stderr, "usage: valtzctl locations slow <dir>|--none\n");
        return 2;
      }
      Status st = c.set_slow_models(args[1] == "--none" ? fs::path()
                                                        : fs::path(args[1]));
      if (!st.ok()) {
        std::fprintf(stderr, "%s\n", st.error().message.c_str());
        return 1;
      }
      print();
      return 0;
    }
    std::string how = "move";
    fs::path dir;
    bool to_default = false;
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--move" || args[i] == "--keep" ||
          args[i] == "--drop") {
        how = args[i].substr(2);
      } else if (args[i] == "--default") {
        to_default = true;
      } else {
        dir = args[i];
      }
    }
    if (to_default) {
      dir = jget<std::string>(
          jget(c.locations(), what.c_str(), Json::object()), "default", "");
    }
    if (dir.empty()) {
      std::fprintf(stderr, "usage: valtzctl locations projects|models|cache "
                           "<dir>|--default [--move|--keep|--drop]\n");
      return 2;
    }
    auto r = c.set_location(what, dir, how);
    if (!r.ok()) {
      std::fprintf(stderr, "%s\n", r.error().message.c_str());
      return 1;
    }
    int rc = 0;
    if (!r->is_nil()) {
      rc = follow(c, *r);
    }
    print();
    return rc;
  }
  // A model moved between the models folder and the slow one.
  if (cmd == "move-model") {
    if (args.size() < 2 || (args[1] != "fast" && args[1] != "slow")) {
      std::fprintf(stderr, "usage: valtzctl move-model <id> fast|slow\n");
      return 2;
    }
    auto r = c.move_model(args[0], args[1]);
    if (!r.ok()) {
      return fail(r.error());
    }
    const int rc = follow(c, *r);
    if (const auto* e = c.catalog().find(args[0])) {
      const auto i = c.model_store().info(*e);
      std::printf("%s: %s at %s\n", e->id.c_str(), models::to_str(i.state),
                  i.dir.string().c_str());
    }
    return rc;
  }
  if (cmd == "models") {
    const auto& store = c.model_store();
    for (const auto& m : c.catalog().models()) {
      auto i = store.info(m);
      std::printf("%-16s %-10s %6.1f GB%s  >=%2u GB  %-28s %s\n",
                  m.id.c_str(), models::to_str(i.state), m.disk_gb,
                  m.disk_measured ? " " : "~", m.min_ram_gb,
                  m.hf_path.c_str(), i.dir.string().c_str());
    }
    return 0;
  }
  // A project as a document: save (or save as), revert, undo, redo, and
  // its history of changes.
  if (cmd == "save" || cmd == "revert" || cmd == "undo" || cmd == "redo" ||
      cmd == "changes") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    Status st = ok_status();
    if (cmd == "save") {
      const bool as = args.size() > 2 && args[1] == "--as";
      st = as ? c.save_project_as(*pid, args[2]) : c.save_project(*pid);
    } else if (cmd == "revert") {
      st = c.revert_project(*pid);
    } else if (cmd == "undo") {
      st = c.undo(*pid);
    } else if (cmd == "redo") {
      st = c.redo(*pid);
    }
    if (!st.ok()) {
      return fail(st.error());
    }
    Json out = c.project_state(*pid);
    if (cmd == "changes") {
      out["history"] = c.undo_history(*pid);
      out["opened"] = c.open_report(*pid);
    }
    std::cout << to_text(out, 2) << "\n";
    return 0;
  }
  // `file <project.valtz> [info | move <path> | tags <a,b,...> | lock |
  // unlock | autosave off|generation|5m|1m]`: the project's FILE, as its
  // title bar's panel has it -- renamed or moved (nothing unsaved
  // written), its Finder tags, locked, auto-saved.
  if (cmd == "file") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    const std::string op = args.size() > 1 ? args[1] : "info";
    Status st = ok_status();
    if (op == "move" && args.size() > 2) {
      st = c.move_project(*pid, args[2]);
    } else if (op == "tags") {
      std::vector<std::string> tags;
      std::string all = args.size() > 2 ? args[2] : "";
      for (std::size_t at = 0; at <= all.size();) {
        const std::size_t to = std::min(all.find(',', at), all.size());
        if (to > at) {
          tags.push_back(all.substr(at, to - at));
        }
        at = to + 1;
      }
      st = c.set_project_tags(*pid, tags);
    } else if (op == "lock" || op == "unlock") {
      st = c.set_project_locked(*pid, op == "lock");
    } else if (op == "duplicate" && args.size() > 2) {
      st = c.duplicate_project(*pid, args[2]);
    } else if (op == "autosave" && args.size() > 2) {
      st = c.set_project_autosave(*pid, args[2]);
    } else if (op != "info") {
      return usage();
    }
    if (!st.ok()) {
      return fail(st.error());
    }
    std::cout << to_text(c.project_file(*pid), 2) << "\n";
    return 0;
  }
  if (cmd == "new") {
    if (args.empty()) {
      return usage();
    }
    std::string name = args.size() > 1 ? args[1]
                                       : fs::path(args[0]).stem().string();
    auto r = c.create_project(args[0], name);
    if (!r.ok()) {
      return fail(r.error());
    }
    std::cout << "created " << args[0] << " (" << r->str() << ")\n";
    return 0;
  }
  if (cmd == "info") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    auto* p = c.project(*pid);
    auto assets = p->assets();
    if (!assets.ok()) {
      return fail(assets.error());
    }
    std::printf("%s  (%zu assets)\n", p->name().c_str(), assets->size());
    for (const auto& a : *assets) {
      std::string stale;
      if (a.origin == project::Origin::Derived) {
        auto st = p->staleness(a.id);
        stale = st.ok() ? project::to_str(st->reason) : "?";
      }
      std::string detail;
      std::string exif;
      if (auto v = p->version(a.id); v.ok()) {
        const auto& f = v->info.frame;
        detail = std::format("{}x{} {} {}", f.width, f.height,
                             v->info.codec_name,
                             f.color.describe());
        // What the camera recorded, as the inspector reads it.
        if (!v->info.exif.empty()) {
          exif = to_text(v->info.exif);
        }
      }
      // The name column by display width -- printf pads bytes, which
      // splits CJK and pushes the columns out of line -- cut in the
      // middle so a " (2)" or an extension stays in view.
      std::printf("  %s  %-8s %-7s v%-3u %s %s %s\n",
                  a.id.str().c_str(), project::to_str(a.kind),
                  project::to_str(a.origin), a.head,
                  fit_columns(a.name, 32, /*middle=*/true).c_str(),
                  detail.c_str(), stale.c_str());
      // Its file and tags: what a save keeps, where it is.
      if (auto v = p->version(a.id); v.ok() && !v->blob.empty()) {
        std::printf("    blob %s\n", v->blob.hash.hex().c_str());
      }
      if (!a.tags.empty()) {
        std::string t;
        for (const auto& x : a.tags) {
          t += (t.empty() ? "" : ",") + x;
        }
        std::printf("    tags %s\n", t.c_str());
      }
      for (const auto& m : a.modifiers) {
        std::printf("    modifier %s%s %s\n", m.kind.c_str(),
                    m.layer.empty() ? "" : (" @" + m.layer).c_str(),
                    to_text(m.params).c_str());
      }
      if (!exif.empty()) {
        std::printf("    exif %s\n", exif.c_str());
      }
    }
    return 0;
  }
  if (cmd == "import" && args.size() == 2 && args[0] == "--tracks") {
    auto r = c.import_audio_tracks(args[1]);
    if (!r.ok()) {
      return fail(r.error());
    }
    for (const auto& t : (*r)["tracks"]) {
      std::printf("%d  %s  %d ch  %.0f Hz  %.2f s  %s  %s\n",
                  t["index"].get<int>(),
                  t["codec"].get<std::string>().c_str(),
                  t["channels"].get<int>(), t["rate"].get<double>(),
                  t["seconds"].get<double>(),
                  t["language"].get<std::string>().c_str(),
                  t["title"].get<std::string>().c_str());
    }
    return 0;
  }
  if (cmd == "import") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    project::ImportOptions opts;
    std::vector<fs::path> files;
    int track = -1;
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--copy") {
        opts.placement = project::Placement::Copy;
      } else if (args[i] == "--audio-track" && i + 1 < args.size()) {
        track = std::atoi(args[++i].c_str());
      } else if (args[i] == "--link") {
        opts.placement = project::Placement::Link;
      } else {
        files.emplace_back(args[i]);
      }
    }
    std::map<std::string, int> tracks;
    if (track >= 0) {
      for (const auto& f : files) { tracks[f.string()] = track; }
    }
    auto j = c.import_files(*pid, files, opts, std::move(tracks));
    if (!j.ok()) {
      return fail(j.error());
    }
    return follow(c, *j);
  }
  if (cmd == "links") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);  // opening starts the check
    if (!pid.ok()) {
      return fail(pid.error());
    }
    auto* p = c.project(*pid);
    // Bind the Result: a range-for over `*p->assets()` would iterate a
    // destroyed temporary (C++20 does not extend its lifetime).
    auto assets = p->assets();
    if (!assets.ok()) {
      return fail(assets.error());
    }
    for (const auto& a : *assets) {
      if (!a.linked) {
        continue;
      }
      auto chk = p->check_link(a.id);
      std::printf("  %-10s %-32s %s\n",
                  chk.ok() ? project::to_str(chk->state) : "error",
                  a.name.c_str(),
                  chk.ok() ? chk->path.c_str() : chk.error().message.c_str());
    }
    return 0;
  }
  // "exposure=0.4,vibrance=0.3" as {"exposure": 0.4, ...}.
  auto key_values = [](const std::string& spec) {
    Json j = Json::object();
    std::size_t at = 0;
    while (at < spec.size()) {
      std::size_t end = spec.find(',', at);
      if (end == std::string::npos) { end = spec.size(); }
      const std::string kv = spec.substr(at, end - at);
      const std::size_t eq = kv.find('=');
      if (eq != std::string::npos) {
        j[kv.substr(0, eq)] = std::atof(kv.c_str() + eq + 1);
      }
      at = end + 1;
    }
    return j;
  };
  if (cmd == "keys") {
    static const std::set<std::string> kinds = {"adjust", "crop", "rotate",
                                                "clip", "speed", "audio"};
    if (args.size() < 3 || !kinds.contains(args[2])) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    auto a = c.project(*pid)->asset(*aid);
    if (!a.ok()) {
      return fail(a.error());
    }
    // A layer's track ("--layer 1"; layer 0 without); its content is what
    // the layer shows.
    std::string layer;
    for (std::size_t i = 3; i + 1 < args.size(); ++i) {
      if (args[i] == "--layer") {
        layer = layer_id(args[i + 1]);
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
        break;
      }
    }
    // A sound's pitch following its speed ("--follow-speed on|off").
    std::optional<bool> follow;
    for (std::size_t i = 3; i + 1 < args.size(); ++i) {
      if (args[i] == "--follow-speed") {
        if (args[2] != "audio" ||
            (args[i + 1] != "on" && args[i + 1] != "off")) {
          return usage();
        }
        follow = args[i + 1] == "on";
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
        break;
      }
    }
    // A sound's reverb room ("--room pre_delay=0.03,size=0.7"): the
    // layer's, beside its keys.
    std::optional<media::ReverbRoom> room;
    for (std::size_t i = 3; i + 1 < args.size(); ++i) {
      if (args[i] == "--room") {
        if (args[2] != "audio") {
          return usage();
        }
        const Json r = key_values(args[i + 1]);
        room = Controller::reverb_room_of(*a, layer);
        room->pre_delay = jget(r, "pre_delay", room->pre_delay);
        room->size = jget(r, "size", room->size);
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
        break;
      }
    }
    // Its field ("--field bass_mono=120,crossfeed=0.3"): the layer's.
    std::optional<media::SoundField> field;
    for (std::size_t i = 3; i + 1 < args.size(); ++i) {
      if (args[i] == "--field") {
        if (args[2] != "audio") {
          return usage();
        }
        const Json f = key_values(args[i + 1]);
        field = Controller::sound_field_of(*a, layer);
        field->bass_mono = jget(f, "bass_mono", field->bass_mono);
        field->crossfeed = jget(f, "crossfeed", field->crossfeed);
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
        break;
      }
    }
    // Keys count the composition's frames -- a still's pages, one a
    // "second".
    Rational rate{24, 1};
    if (a->cls == project::AssetClass::Still && a->pages > 1) {
      rate = {1, 1};
    } else if (a->cls == project::AssetClass::Composition) {
      if (auto m = c.movie_stack(*pid, *aid); m.ok() && m->rate.num > 0) {
        rate = m->rate;
      }
    }
    media::PixelSize content;
    const auto it = std::ranges::find(a->layers, layer, &project::Layer::id);
    if (it != a->layers.end() && it->source) {
      if (auto sz = c.canvas_size(*pid, *it->source); sz.ok()) {
        content = *sz;
      }
    }
    // No keys given: the track as it is, unchanged (clearing one takes
    // a key at its default).
    bool any_key = false;
    for (std::size_t i = 3; i < args.size(); ++i) {
      any_key = any_key || args[i].find(':') != std::string::npos;
    }
    // The pitch's following, the room or the field alone: the keys as
    // they are.
    if (!any_key && (follow || room || field)) {
      const auto k = Controller::sound_keys_of(*a, layer);
      if (auto st = c.set_sound_keys(*pid, *aid, k, layer, follow, room,
                                     field);
          !st.ok()) {
        return fail(st.error());
      }
      if (auto now = c.project(*pid)->asset(*aid); now.ok()) {
        a = std::move(now);
      }
    }
    if (!any_key) {
      Json now;
      if (args[2] == "adjust") {
        now = media::to_json(Controller::adjustment_keys_of(*a, layer));
      } else if (args[2] == "speed") {
        now = media::to_json(Controller::speed_keys_of(*a, layer));
      } else if (args[2] == "audio") {
        now = media::to_json(Controller::sound_keys_of(*a, layer));
        now["follow_speed"] = Controller::pitch_follows_speed(*a, layer);
        const auto r = Controller::reverb_room_of(*a, layer);
        now["reverb_room"] = {{"pre_delay", r.pre_delay},
                              {"size", r.size}};
        const auto f = Controller::sound_field_of(*a, layer);
        now["field"] = {{"bass_mono", f.bass_mono},
                        {"crossfeed", f.crossfeed}};
      } else {
        now = media::to_json(Controller::crop_keys_of(*a, layer));
      }
      std::printf("%s\n", to_text(now).c_str());
      return 0;
    }
    Json keys = Json::array();
    for (std::size_t i = 3; i < args.size(); ++i) {
      const std::size_t colon = args[i].find(':');
      if (colon == std::string::npos) {
        return usage();
      }
      const std::string spec = args[i].substr(colon + 1);
      Json k = key_values(spec);
      k["frame"] = std::atoll(args[i].substr(0, colon).c_str());
      // "interp=hold|linear|spline": how it goes on to the next key.
      if (const auto at = spec.find("interp="); at != std::string::npos) {
        const auto end = spec.find(',', at);
        k["interp"] = spec.substr(at + 7, end == std::string::npos
                                              ? std::string::npos
                                              : end - at - 7);
      }
      if (args[2] == "crop" || args[2] == "rotate" || args[2] == "clip") {
        k["content_w"] = content.width;
        k["content_h"] = content.height;
      }
      keys.push_back(std::move(k));
    }
    const Json track = {{"keys", keys},
                        {"rate_num", rate.num},
                        {"rate_den", rate.den}};
    Status st = ok_status();
    Json out;
    if (args[2] == "adjust") {
      const auto k = media::keyed_adjustments_from_json(track);
      st = c.set_adjustment_keys(*pid, *aid, k, layer);
      out = media::to_json(k);
    } else if (args[2] == "speed") {
      const auto k = media::keyed_speed_from_json(track);
      st = c.set_speed_keys(*pid, *aid, k, layer);
      out = media::to_json(k);
    } else if (args[2] == "audio") {
      const auto k = media::keyed_sound_from_json(track);
      st = c.set_sound_keys(*pid, *aid, k, layer, follow, room, field);
      out = media::to_json(k);
      if (auto now = c.project(*pid)->asset(*aid); now.ok()) {
        out["follow_speed"] = Controller::pitch_follows_speed(*now, layer);
        const auto r = Controller::reverb_room_of(*now, layer);
        out["reverb_room"] = {{"pre_delay", r.pre_delay},
                              {"size", r.size}};
        const auto f = Controller::sound_field_of(*now, layer);
        out["field"] = {{"bass_mono", f.bass_mono},
                        {"crossfeed", f.crossfeed}};
      }
    } else {
      // One track of the layer's crop; the other stays as it is.
      media::KeyedCrop k = Controller::crop_keys_of(*a, layer);
      if (args[2] == "crop") {
        k.place = media::keyed_crop_from_json(track).place;
        // The background is the layer's, whichever key names it.
        const char* pads[] = {"pad_r", "pad_g", "pad_b", "pad_a"};
        for (const auto& key : keys) {
          for (int i = 0; i < 4; ++i) {
            if (key.contains(pads[i])) {
              k.pad[i] = std::clamp(jget(key, pads[i], 0.0), 0.0, 1.0);
            }
          }
        }
      } else if (args[2] == "clip") {
        Json t = track;
        t["clip_keys"] = keys;
        t["keys"] = Json::array();
        k.edge = media::keyed_crop_from_json(t).edge;
      } else {
        Json t = track;
        t["rotate_keys"] = keys;
        t["keys"] = Json::array();
        k.turn = media::keyed_crop_from_json(t).turn;
      }
      k.rate = rate;
      k.place.rate = k.turn.rate = k.edge.rate = k.rate;
      // A track left empty starts at the first frame.
      if (k.place.empty()) {
        media::Crop c0;
        c0.content = content;
        k.place.keys.push_back({0, c0});
      }
      if (k.turn.empty()) {
        k.turn.keys.push_back({0, {}});
      }
      st = c.set_crop_keys(*pid, *aid, k, layer);
      out = media::to_json(k);
    }
    if (!st.ok()) {
      return fail(st.error());
    }
    std::cout << to_text(out) << "\n";
    return 0;
  }
  if (cmd == "canvas" || cmd == "timeline" || cmd == "rate") {
    if (args.size() < 3) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    Status st = ok_status();
    if (cmd == "rate") {
      // "25", "29.97" or "30000/1001"
      std::int64_t num = 0, den = 1;
      const std::string& v = args[2];
      if (const auto slash = v.find('/'); slash != std::string::npos) {
        num = std::atoll(v.substr(0, slash).c_str());
        den = std::atoll(v.substr(slash + 1).c_str());
      } else if (v.find('.') != std::string::npos) {
        // An NTSC rate (23.976, 29.97, 59.94) is n x 1000/1001; any other
        // decimal is taken in thousandths.
        const double f = std::atof(v.c_str());
        const double ntsc = f * 1001.0 / 1000.0;
        if (std::abs(ntsc - std::round(ntsc)) < 1e-3) {
          num = std::llround(ntsc) * 1000;
          den = 1001;
        } else {
          num = std::llround(f * 1000);
          den = 1000;
        }
      } else {
        num = std::atoll(v.c_str());
      }
      st = c.set_composition_rate(*pid, *aid, Rational(num, den));
    } else if (cmd == "timeline") {
      st = c.set_timeline(*pid, *aid, std::atoll(args[2].c_str()));
    } else if (args[2] == "own") {
      st = c.reset_canvas(*pid, *aid);
    } else {
      int w = 0, h = 0;
      if (std::sscanf(args[2].c_str(), "%dx%d", &w, &h) != 2) {
        return usage();
      }
      std::string anchor = "c";
      for (std::size_t i = 3; i + 1 < args.size(); ++i) {
        if (args[i] == "--anchor") {
          anchor = args[i + 1];
        }
      }
      const double ax = anchor.find('l') != std::string::npos   ? 0
                        : anchor.find('r') != std::string::npos ? 1
                                                                : 0.5;
      const double ay = anchor.starts_with('t')   ? 0
                        : anchor.starts_with('b') ? 1
                                                  : 0.5;
      st = c.set_canvas(*pid, *aid, {w, h}, ax, ay);
    }
    if (!st.ok()) {
      return fail(st.error());
    }
    auto a = c.project(*pid)->asset(*aid);
    if (a.ok()) {
      std::cout << to_text({{"canvas", media::to_json(a->canvas)},
                            {"timeline", a->timeline_frames}})
                << "\n";
    }
    return 0;
  }
  if (cmd == "crop" || cmd == "trim") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    if (cmd == "trim") {
      // trim <proj> <comp> [--layer L] [<in> <out>|none] [--offset F]
      //      [--duration F]
      auto a = c.project(*pid)->asset(*aid);
      if (!a.ok()) {
        return fail(a.error());
      }
      std::string layer;
      std::vector<std::string> marks;
      std::optional<std::int64_t> offset, duration;
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--layer" && i + 1 < args.size()) {
          layer = layer_id(args[++i]);
        } else if (args[i] == "--offset" && i + 1 < args.size()) {
          offset = std::atoll(args[++i].c_str());
        } else if (args[i] == "--duration" && i + 1 < args.size()) {
          duration = std::atoll(args[++i].c_str());
        } else {
          marks.push_back(args[i]);
        }
      }
      const auto it = std::ranges::find(a->layers, layer,
                                        &project::Layer::id);
      if (it == a->layers.end()) {
        return fail(make_error(Code::InvalidArgument, "no such layer"));
      }
      project::LayerTime t = it->time;
      if (marks.size() >= 2) {
        t.in = std::atoll(marks[0].c_str());
        t.out = std::atoll(marks[1].c_str());
        // Its source's own frames -- a sound's milliseconds.
        t.rate = {0, 1};
        if (it->source) {
          auto s = c.project(*pid)->asset(*it->source);
          if (s.ok() && s->kind == project::AssetKind::Audio) {
            t.rate = Rational(1000, 1);
          } else if (s.ok() && s->cls == project::AssetClass::Composition) {
            if (auto m = c.movie_stack(*pid, *it->source); m.ok()) {
              t.rate = m->rate;
            }
          } else if (auto v = c.project(*pid)->version(*it->source);
                     v.ok() && v->info.frame_rate.num > 0) {
            t.rate = v->info.frame_rate;
          }
        }
      } else if (marks.size() == 1 && marks[0] == "none") {
        t.in = t.out = -1;
        t.rate = {0, 1};
      }
      if (offset) {
        t.offset = *offset;
      }
      if (duration) {
        t.duration = *duration;
      }
      if (auto st = c.set_layer_time(*pid, *aid, layer, t); !st.ok()) {
        return fail(st.error());
      }
      std::cout << to_text({{"in", t.in}, {"out", t.out},
                            {"rate_num", t.rate.num},
                            {"rate_den", t.rate.den},
                            {"offset", t.offset},
                            {"duration", t.duration}})
                << "\n";
      return 0;
    }
    // "--layer L": that layer's crop -- its placement on the frame.
    std::string layer;
    std::string kv;
    for (std::size_t i = 2; i < args.size(); ++i) {
      if (args[i] == "--layer" && i + 1 < args.size()) {
        layer = layer_id(args[++i]);
      } else {
        kv = args[i];
      }
    }
    Json j = key_values(kv);
    // On the picture's own canvas, as it displays -- a layer's, on what
    // the layer shows.
    if (!j.empty()) {
      project::Project* p = c.project(*pid);
      AssetId shown = *aid;
      std::uint32_t version = 0;
      bool sized = true;
      if (auto a = p->asset(*aid); a.ok() && !a->layers.empty()) {
        const auto l = std::ranges::find(a->layers, layer,
                                         &project::Layer::id);
        if (l == a->layers.end()) {
          return fail(make_error(Code::InvalidArgument,
                                 "no such layer: " + layer));
        }
        if (l->source) {
          shown = *l->source;
          version = l->source_version;
        } else {
          sized = false;
        }
      }
      // A file as it displays; a composition or a markup at its size.
      Result<media::PixelSize> sz = c.canvas_size(*pid, shown);
      if (auto path = p->media_path(shown, version); path.ok()) {
        sz = media::oriented_size(*path);
      }
      if (!sz.ok()) {
        return fail(sz.error());
      }
      if (sized) {
        j["content_w"] = sz->width;
        j["content_h"] = sz->height;
      }
    }
    const auto crop = media::crop_from_json(j);
    if (auto st = c.set_crop(*pid, *aid, crop, layer); !st.ok()) {
      return fail(st.error());
    }
    std::cout << to_text(media::to_json(crop)) << "\n";
    return 0;
  }
  if (cmd == "adjust") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    const auto adj = media::adjustments_from_json(
        key_values(args.size() > 2 ? args[2] : std::string()));
    if (auto st = c.set_adjustments(*pid, *aid, adj); !st.ok()) {
      return fail(st.error());
    }
    std::cout << to_text(media::to_json(adj)) << "\n";
    return 0;
  }
  if (cmd == "layers" || cmd == "flatten" || cmd == "pages") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    auto aid = AssetId::parse(args[1]);
    if (!aid) {
      return usage();
    }
    if (cmd == "flatten") {
      if (args.size() >= 3 && args[2] == "--asset") {
        auto made = c.flatten_asset(*pid, *aid,
                                    args.size() > 3 ? args[3] : "");
        if (!made.ok()) {
          return fail(made.error());
        }
        std::printf("%s\n", made->str().c_str());
        return 0;
      }
      if (args.size() < 4 || args[2] != "-o") {
        return usage();
      }
      // --page P: a still's page (from 1).
      std::int64_t page = 0;
      for (std::size_t i = 4; i + 1 < args.size(); ++i) {
        if (args[i] == "--page") {
          page = std::atoll(args[i + 1].c_str()) - 1;
        }
      }
      auto st = c.flatten(*pid, *aid, args[3], std::nullopt, std::nullopt,
                          {}, page);
      if (st.ok()) {
        (void)c.stamp_file(args[3]);  // its writer named; never fatal
      }
      return st.ok() ? 0 : fail(st.error());
    }
    // A flag's value among the args (pages count from 1), and the args
    // without the flags.
    auto flag = [&](std::string_view name) -> std::optional<std::int64_t> {
      for (std::size_t i = 2; i + 1 < args.size(); ++i) {
        if (args[i] == name) {
          return std::atoll(args[i + 1].c_str());
        }
      }
      return std::nullopt;
    };
    auto text_flag = [&](std::string_view name)
        -> std::optional<std::string> {
      for (std::size_t i = 2; i + 1 < args.size(); ++i) {
        if (args[i] == name) {
          return args[i + 1];
        }
      }
      return std::nullopt;
    };
    std::vector<std::string> plain;
    for (std::size_t i = 0; i < args.size(); ++i) {
      if (args[i].starts_with("--")) {
        ++i;
        continue;
      }
      plain.push_back(args[i]);
    }
    const auto page_flag = flag("--page");
    const std::optional<std::int64_t> on_page =
        page_flag ? std::optional<std::int64_t>(*page_flag - 1)
                  : std::nullopt;
    if (cmd == "pages") {
      // pages <proj> <comp> [add [--after P] [--count N] | remove <P>]
      const std::string pop = plain.size() > 2 ? plain[2] : "";
      if (pop == "add") {
        const auto after = flag("--after");
        const auto count = flag("--count").value_or(1);
        std::optional<std::int64_t> at =
            after ? std::optional<std::int64_t>(*after - 1) : std::nullopt;
        for (std::int64_t i = 0; i < count; ++i) {
          auto r = c.add_page(*pid, *aid, at);
          if (!r.ok()) {
            return fail(r.error());
          }
          std::printf("added page %lld\n", static_cast<long long>(*r + 1));
          at = *r;
        }
      } else if (pop == "remove" && plain.size() > 3) {
        auto st = c.remove_page(*pid, *aid,
                                std::atoll(plain[3].c_str()) - 1);
        if (!st.ok()) {
          return fail(st.error());
        }
      } else if (!pop.empty()) {
        return usage();
      }
    }
    // layers <proj> <asset> [add [above] | move <layer> <by> | show|hide
    // <layer> | source <layer> <asset> | rename <layer> <name> |
    // remove <layer>]; with no op, the stack.
    Status st = ok_status();
    const std::string op =
        cmd == "pages" ? "" : plain.size() > 2 ? plain[2] : "";
    // "0" names layer 0, whose id is "" ("bg" too, as it once was).
    const std::string layer =
        plain.size() > 3 ? layer_id(plain[3]) : "";
    const std::string arg = plain.size() > 4 ? plain[4] : "";
    if (op == "add") {
      auto r = c.add_layer(*pid, *aid, layer, on_page);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("added layer %s\n", r->c_str());
    } else if (op == "move") {
      st = c.move_layer(*pid, *aid, layer, std::atoi(arg.c_str()));
    } else if (op == "show" || op == "hide") {
      st = c.set_layer_visible(*pid, *aid, layer, op == "show");
    } else if (op == "lock" || op == "unlock") {
      st = c.set_layer_locked(*pid, *aid, layer, op == "lock");
    } else if (op == "separator") {
      // `separator <L> on|off`: a track of its own in the track view.
      st = c.set_layer_separator(*pid, *aid, layer, arg != "off");
    } else if (op == "unadjust") {
      // `unadjust <L> adjust|color|grade|look|place|sound|speed`: that
      // adjustment taken off (look: adjust, color and grade at once)
      // the layer (the Atlas's node for it cut from the layer's chain).
      st = c.remove_adjustment(*pid, *aid, layer, arg);
    } else if (op == "rename") {
      st = c.rename_layer(*pid, *aid, layer, arg);
    } else if (op == "source") {
      auto src = AssetId::parse(arg);
      if (!src) {
        return usage();
      }
      st = c.set_layer_source(*pid, *aid, layer, *src);
    } else if (op == "remove") {
      st = c.remove_layer(*pid, *aid, layer);
    } else if (op == "pages") {
      // The layer on pages <first> [count] (from 1; no count: to the last).
      st = c.set_layer_pages(*pid, *aid, layer,
                             std::atoll(arg.c_str()) - 1,
                             plain.size() > 5
                                 ? std::atoll(plain[5].c_str()) : 0);
    } else if (op == "markup") {
      // A still's page, or a timeline's frame (--frame F).
      const auto at_frame = flag("--frame");
      auto r = c.markup_layer(*pid, *aid, {plain.begin() + 3, plain.end()},
                              at_frame ? at_frame : on_page);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("markup layer %s\n", r->c_str());
    } else if (op == "duplicate") {
      auto r = c.duplicate_layer(*pid, *aid, layer, arg);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("duplicated as layer %s\n", r->c_str());
    } else if (op == "drawing") {
      auto r = c.markup_drawing(*pid, *aid, layer);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("%s\n", r->empty() ? "(nothing painted)"
                                      : r->string().c_str());
    } else if (op == "paste-drawing") {
      // <layer> <png> [dx dy]: a drawing floating on the markup, lifted.
      const double dx = plain.size() > 5 ? std::atof(plain[5].c_str()) : 0;
      const double dy = plain.size() > 6 ? std::atof(plain[6].c_str()) : 0;
      auto r = c.paste_drawing(*pid, *aid, layer, arg, dx, dy);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("floating as object %s\n", r->c_str());
    } else if (op == "clear-drawing" || op == "drawing-at" ||
               op == "lift-drawing") {
      // <layer> [x,y]: the drawing painted there (4 pixels' reach).
      std::optional<std::array<double, 2>> at;
      double x = 0, y = 0;
      if (std::sscanf(arg.c_str(), "%lf,%lf", &x, &y) == 2) {
        at = std::array<double, 2>{x, y};
      }
      if (op == "clear-drawing") {
        st = c.clear_drawing(*pid, *aid, layer, at, 4);
      } else if (!at) {
        return usage();
      } else if (op == "drawing-at") {
        auto r = c.drawing_at(*pid, *aid, layer, x, y, 4);
        if (!r.ok()) {
          return fail(r.error());
        }
        if (r->empty()) {
          std::printf("(no drawing there)\n");
        } else {
          std::printf("drawing at %d,%d %dx%d\n", r->x, r->y, r->w, r->h);
        }
      } else {
        auto r = c.lift_drawing(*pid, *aid, layer, x, y, 4);
        if (!r.ok()) {
          return fail(r.error());
        }
        std::printf("lifted as object %s\n", r->c_str());
      }
    } else if (op == "place-drawings") {
      st = c.place_drawings(*pid, *aid, layer);
    } else if (op == "merge") {
      st = c.merge_layers(*pid, *aid, layer, arg);
    } else if (op == "mask") {
      st = c.set_layer_mask(*pid, *aid, layer, arg != "off");
    } else if (op == "decompose") {
      st = c.decompose(*pid, *aid, layer);
    } else if (op == "split") {
      // The timeline's scissors: <layer> <frame>, two parts.
      auto r = c.split_layer(*pid, *aid, layer, std::atoll(arg.c_str()));
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("parts %s %s, layer %s\n", r->first.str().c_str(),
                  r->second.str().c_str(), r->layer.c_str());
    } else if (op == "slide") {
      // <layer> <offset>: where it starts on the timeline (a page).
      st = c.slide_layer(*pid, *aid, layer, std::atoll(arg.c_str()));
    } else if (op == "stretch") {
      // <layer> <frames>: a still's length on the timeline (its pages).
      st = c.stretch_layer(*pid, *aid, layer, std::atoll(arg.c_str()));
    } else if (op == "edge") {
      // <layer> left|right <frame>: its block's edge dragged there -- the
      // left one its mark-in and start, the right one its mark-out.
      if (plain.size() < 6 || (arg != "left" && arg != "right")) {
        return usage();
      }
      st = c.trim_layer_edge(*pid, *aid, layer, arg == "left",
                             std::atoll(plain[5].c_str()));
    } else if (op == "move-key") {
      // <layer> <from> <to>: its key, every track's, at another frame.
      if (plain.size() < 6) {
        return usage();
      }
      st = c.move_layer_key(*pid, *aid, layer, std::atoll(arg.c_str()),
                            std::atoll(plain[5].c_str()));
    } else if (op == "group") {
      // group <layer>... [--name N]: a folder of them.
      std::vector<std::string> ids;
      for (std::size_t i = 3; i < plain.size(); ++i) {
        ids.push_back(layer_id(plain[i]));
      }
      auto r = c.group_layers(*pid, *aid, ids,
                              text_flag("--name").value_or(""));
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("folder %s\n", r->c_str());
    } else if (op == "ungroup") {
      st = c.ungroup_layers(*pid, *aid, plain.size() > 3 ? plain[3] : "");
    } else if (op == "place") {
      // place <layer> <above-layer|bottom> [folder]: in a folder, or out.
      std::optional<std::string> above;
      if (arg != "bottom") {
        above = layer_id(arg);
      }
      st = c.place_layers(*pid, *aid, {layer}, above,
                          plain.size() > 5 ? plain[5] : "");
    } else if (op == "flatten") {
      // The layer's composition flat, in its place: upscalable.
      auto made = c.flatten_layer(*pid, *aid, layer);
      if (!made.ok()) {
        return fail(made.error());
      }
      std::printf("flat %s\n", made->str().c_str());
    } else if (op == "stroke") {
      const auto xy = numbers_arg(arg);
      const Json o = options_arg(args.size() > 5 ? args[5] : "");
      Json s = {{"points", Json::array()},
                {"radius", jget(o, "r", 8.0)},
                {"softness", jget(o, "soft", 0.0)},
                {"erase", jget(o, "erase", false)}};
      for (std::size_t i = 0; i + 1 < xy.size(); i += 2) {
        s["points"].push_back({xy[i], xy[i + 1]});
      }
      if (Json col = rgba_arg(jget<std::string>(o, "color", ""));
          !col.is_null()) {
        s["color"] = col;
      }
      st = c.paint_stroke(*pid, *aid, layer, media::stroke_from_json(s));
    } else if (op == "shape" || op == "text") {
      auto a = c.project(*pid)->asset(*aid);
      if (!a.ok()) {
        return fail(a.error());
      }
      Json objects = Json::array();
      for (const auto& l : a->layers) {
        if (l.id == layer && l.source) {
          if (auto m = c.project(*pid)->asset(*l.source);
              m.ok() && m->markup) {
            objects = m->markup->objects;
          }
        }
      }
      Json obj;
      if (op == "shape" && arg == "polygon") {
        // A POLYGON through its corners "x,y;x,y;...": its box their
        // bounds, its points in the box's units (media/markup.h).
        const auto xy = numbers_arg(args.size() > 5 ? args[5] : "");
        const Json o = options_arg(args.size() > 6 ? args[6] : "");
        const bool open = jget(o, "open", false);
        if (xy.size() < (open ? 4u : 6u) || xy.size() % 2 != 0) {
          return usage();
        }
        double x0 = xy[0], y0 = xy[1], x1 = xy[0], y1 = xy[1];
        for (std::size_t i = 0; i < xy.size(); i += 2) {
          x0 = std::min(x0, xy[i]);
          x1 = std::max(x1, xy[i]);
          y0 = std::min(y0, xy[i + 1]);
          y1 = std::max(y1, xy[i + 1]);
        }
        Json pts = Json::array();
        for (std::size_t i = 0; i < xy.size(); i += 2) {
          pts.push_back({x1 > x0 ? (xy[i] - x0) / (x1 - x0) : 0.5,
                         y1 > y0 ? (xy[i + 1] - y0) / (y1 - y0) : 0.5});
        }
        obj = {{"kind", "polygon"}, {"x0", x0}, {"y0", y0},
               {"x1", x1}, {"y1", y1}, {"points", std::move(pts)},
               {"width", jget(o, "width", 4.0)}};
        // A PATH: its smooth points -- all, or by their place from 1
        // ("1+3") -- and an open one.
        if (o.contains("smooth")) {
          const auto which = o["smooth"].is_number()
                                 ? std::to_string(jget<int>(o, "smooth", 0))
                                 : jget<std::string>(o, "smooth", "");
          Json flags = Json::array();
          for (std::size_t i = 0; i < xy.size() / 2; ++i) {
            flags.push_back(which == "all");
          }
          for (std::size_t at = 0; which != "all" && at < which.size();) {
            const auto end = which.find('+', at);
            const int n = std::atoi(which.substr(at, end - at).c_str());
            if (n >= 1 && static_cast<std::size_t>(n) <= flags.size()) {
              flags[n - 1] = true;
            }
            if (end == std::string::npos) {
              break;
            }
            at = end + 1;
          }
          obj["smooth"] = std::move(flags);
        }
        if (open) {
          obj["open"] = true;
        }
        if (Json st = rgba_arg(jget<std::string>(o, "stroke", ""));
            !st.is_null()) {
          obj["stroke"] = st;
        }
        style_opts(obj, o);
      } else if (op == "shape") {
        const auto xy = numbers_arg(args.size() > 5 ? args[5] : "");
        const Json o = options_arg(args.size() > 6 ? args[6] : "");
        if (xy.size() != 4) {
          return usage();
        }
        obj = {{"kind", arg}, {"x0", xy[0]}, {"y0", xy[1]},
               {"x1", xy[2]}, {"y1", xy[3]},
               {"width", jget(o, "width", 4.0)}};
        if (Json s = rgba_arg(jget<std::string>(o, "stroke", ""));
            !s.is_null()) {
          obj["stroke"] = s;
        }
        if (Json f = rgba_arg(jget<std::string>(o, "fill", ""));
            !f.is_null()) {
          obj["fill"] = f;
        }
        style_opts(obj, o);  // its effects
      } else {
        const auto xy = numbers_arg(arg);
        const Json o = options_arg(args.size() > 6 ? args[6] : "");
        if (xy.size() != 2 && xy.size() != 4) {
          return usage();
        }
        obj = {{"kind", "text"}, {"x0", xy[0]}, {"y0", xy[1]},
               {"text", args.size() > 5 ? args[5] : ""},
               {"font", {{"family", jget<std::string>(o, "font",
                                                      "Helvetica Neue")},
                         {"size", jget(o, "size", 48.0)},
                         {"bold", jget(o, "bold", false)},
                         {"italic", jget(o, "italic", false)},
                         {"underline", jget(o, "underline", false)}}}};
        if (xy.size() == 4) {
          // A text box (media/markup.h): wrapped, cut at a line.
          obj["x1"] = xy[2];
          obj["y1"] = xy[3];
          obj["box"] = true;
        }
        // Its colour, alignment, spacing, effects.
        style_opts(obj, o);
      }
      objects.push_back(std::move(obj));
      st = c.set_markup_objects(*pid, *aid, layer, objects);
    } else if (op == "style") {
      // An object's style changed: style <layer> <object-id> <options>.
      auto a = c.project(*pid)->asset(*aid);
      if (!a.ok()) {
        return fail(a.error());
      }
      Json objects = Json::array();
      for (const auto& l : a->layers) {
        if (l.id == layer && l.source) {
          if (auto m = c.project(*pid)->asset(*l.source);
              m.ok() && m->markup) {
            objects = m->markup->objects;
          }
        }
      }
      bool found = false;
      for (auto& obj : objects) {
        if (jget<std::string>(obj, "id", "") == arg) {
          style_opts(obj, options_arg(args.size() > 5 ? args[5] : ""));
          found = true;
        }
      }
      if (!found) {
        return fail(make_error(Code::NotFound,
                               std::format("layer {} has no object '{}'",
                                           layer.empty() ? "0" : layer,
                                           arg)));
      }
      st = c.set_markup_objects(*pid, *aid, layer, objects);
    } else if (op == "arrange") {
      // arrange <layer> <how> <object-id>...: up or down the order, lined
      // up, spaced evenly (media::arrange_objects).
      if (plain.size() < 6) {
        return usage();
      }
      st = c.arrange_markup(*pid, *aid, layer,
                            {plain.begin() + 5, plain.end()}, arg);
    } else if (op == "connectors") {
      // connectors <layer> add|remove <object-id>...: their default
      // connectors, or none (media::with_default_connectors).
      if (plain.size() < 6 || (arg != "add" && arg != "remove")) {
        return usage();
      }
      st = c.markup_connectors(*pid, *aid, layer,
                               {plain.begin() + 5, plain.end()},
                               arg == "add");
    } else if (op == "materialize") {
      std::vector<std::string> ids(args.begin() + std::min<std::size_t>(
                                                      4, args.size()),
                                   args.end());
      if (ids.empty()) {
        // All of them.
        auto a = c.project(*pid)->asset(*aid);
        for (const auto& l : a.ok() ? a->layers
                                    : std::vector<project::Layer>{}) {
          if (l.id != layer || !l.source) {
            continue;
          }
          auto m = c.project(*pid)->asset(*l.source);
          if (m.ok() && m->markup) {
            for (const auto& o : m->markup->objects) {
              ids.push_back(jget<std::string>(o, "id", ""));
            }
          }
        }
      }
      st = c.materialize_markup(*pid, *aid, layer, ids);
    } else if (!op.empty()) {
      return usage();
    }
    if (!st.ok()) {
      return fail(st.error());
    }
    auto a = c.project(*pid)->asset(*aid);
    if (!a.ok()) {
      return fail(a.error());
    }
    // The project's canvas: a frame of its own (DESIGN §10a), resized
    // as itself -- or, resized before that, a canvas round it.
    if (a->canvas.framed()) {
      const auto& k = a->canvas;
      const bool as_frame = k.width == k.frame_w &&
                            k.height == k.frame_h && k.x == 0 && k.y == 0;
      std::printf("  canvas %dx%d%s\n", k.frame_w, k.frame_h,
                  !k.set()   ? ""
                  : as_frame ? " (resized)"
                             : std::format(", on a {}x{} canvas (frame at "
                                           "{}, {})",
                                           k.width, k.height, k.x, k.y)
                                   .c_str());
    }
    if (a->timeline_frames > 0) {
      std::printf("  length %lld frames\n",
                  static_cast<long long>(a->timeline_frames));
    }
    const bool paged = a->cls == project::AssetClass::Still && a->pages > 1;
    if (paged) {
      std::printf("  %lld pages\n", static_cast<long long>(a->pages));
    }
    if (a->rate.num > 0) {
      std::printf("  %s at %lld/%lld fps\n", project::to_str(a->cls),
                  static_cast<long long>(a->rate.num),
                  static_cast<long long>(a->rate.den));
    }
    for (auto it = a->layers.rbegin(); it != a->layers.rend(); ++it) {
      std::string what = it->source ? it->source->str() : "(empty)";
      if (it->source) {
        if (auto s = c.project(*pid)->asset(*it->source); s.ok()) {
          what += std::format(" ({} {})", project::to_str(s->cls),
                              project::to_str(s->kind));
          if (s->markup) {
            what += std::format(" -- {}, {} object(s)",
                                s->markup->raster.empty()
                                    ? "nothing painted" : "painted",
                                s->markup->objects.size());
          }
        }
      }
      std::string when;
      if (paged) {
        // Its pages, from 1.
        const auto first = it->time.offset + 1;
        const auto last = it->time.duration > 0
            ? std::min(it->time.offset + it->time.duration, a->pages)
            : a->pages;
        when = first > a->pages ? std::string("  [on no page]")
               : first == last  ? std::format("  [page {}]", first)
                                : std::format("  [pages {}-{}]", first, last);
      } else if (!it->time.identity()) {
        when = std::format("  [in {} out {} from {} for {}]", it->time.in,
                           it->time.out, it->time.offset,
                           it->time.duration);
      }
      // In a folder: its id and name, set in.
      std::string in;
      for (const auto& f : a->layer_folders) {
        if (f.id == it->folder) {
          in = std::format("  {{{} {}}}", f.id, f.name);
        }
      }
      // A track separator: its track of its own in the track view.
      std::printf("  %-3s %s%s %-12s %s%s%s%s%s\n",
                  it->id.empty() ? "0" : it->id.c_str(),
                  it->visible ? "shown " : "hidden",
                  it->locked ? " locked" : "",
                  it->name.empty() ? "-" : it->name.c_str(),
                  what.c_str(), when.c_str(),
                  it->mask ? "  -- masks the layer below" : "", in.c_str(),
                  it->track_separator ? "  -- a track separator" : "");
      // A markup's objects, by id (what `style` and `arrange` name),
      // bottom first: kind, a text's words and alignment, effects, where
      // it lies (its bounds, as the stage outlines it).
      auto src = it->source ? c.project(*pid)->asset(*it->source)
                            : Result<project::Asset>(make_error(
                                  Code::NotFound, "none"));
      if (src.ok() && src->markup) {
        for (const auto& o : src->markup->objects) {
          std::string more;
          if (auto t = jget<std::string>(o, "text", ""); !t.empty()) {
            more += std::format(" \"{}\"", one_line(utf8_truncate(t, 32)));
          }
          if (auto al = jget<std::string>(o, "align", ""); !al.empty()) {
            more += " " + al;
          }
          for (const auto& e : jget(o, "effects", Json::array())) {
            more += " +" + jget<std::string>(e, "kind", "?");
          }
          if (const Json g = jget(o, "gradient", Json()); g.is_object()) {
            more += std::format(" {} gradient ({} stops)",
                                jget<std::string>(g, "kind", "linear"),
                                jget(g, "stops", Json::array()).size());
          }
          if (const Json pts = jget(o, "points", Json()); pts.is_array()) {
            // A path's smooth points by their place from 1 ("~2~4"),
            // and whether it is open.
            std::string smooth;
            const Json f = jget(o, "smooth", Json::array());
            for (std::size_t i = 0; f.is_array() && i < f.size(); ++i) {
              if (f[i].is_boolean() && f[i].get<bool>()) {
                smooth += std::format("~{}", i + 1);
              }
            }
            more += std::format(" {} {}{}{}", pts.size(),
                                smooth.empty() ? "corners" : "points",
                                smooth.empty() ? "" : " smooth" + smooth,
                                jget(o, "open", false) ? " open" : "");
          }
          if (const double t = jget(o, "rotate", 0.0); t != 0) {
            more += std::format(" turned {:.4g}", t);
          }
          if (jget(o, "flip_x", false) || jget(o, "flip_y", false)) {
            more += std::format(" flipped {}{}",
                                jget(o, "flip_x", false) ? "h" : "",
                                jget(o, "flip_y", false) ? "v" : "");
          }
          // Its connectors where they are ("c1@200,100"), its points
          // anchored ("0>r:c2": its point 0 on r's connector c2).
          if (const auto cs = media::connector_points(o); !cs.empty()) {
            more += " connectors";
            for (const auto& cp : cs) {
              more += std::format(" {}@{:.4g},{:.4g}", cp.id, cp.x, cp.y);
            }
          }
          for (const auto& an : jget(o, "anchors", Json::array())) {
            more += std::format(" {}>{}:{}", jget(an, "point", 0),
                                jget<std::string>(an, "to", ""),
                                jget<std::string>(an, "connector", ""));
          }
          const auto r = media::object_bounds(o);
          more += std::format(" at {:.4g},{:.4g} {:.4g}x{:.4g}", r[0], r[1],
                              r[2], r[3]);
          std::printf("        %s %s%s\n",
                      jget<std::string>(o, "id", "").c_str(),
                      jget<std::string>(o, "kind", "").c_str(),
                      more.c_str());
        }
      }
    }
    for (const auto& t : a->transitions) {
      std::printf("  %s %s -> %s\n", t.kind.c_str(),
                  t.from.empty() ? "0" : t.from.c_str(),
                  t.to.empty() ? "0" : t.to.c_str());
    }
    return 0;
  }
  if (cmd == "classify") {
    // What weight files are, as Custom's panel files a drop: an
    // extension's rules first.
    for (const auto& a : args) {
      const Json k = c.classify_weights(a);
      const auto kind = jget<std::string>(k, "kind", "");
      const auto fam = jget<std::string>(k, "family", "");
      std::printf("%-5s %-12s %s\n", kind.empty() ? "?" : kind.c_str(),
                  fam.empty() ? "-" : fam.c_str(), a.c_str());
    }
    return 0;
  }
  if (cmd == "ext") {
    if (!args.empty() && (args[0] == "enable" || args[0] == "disable")) {
      if (args.size() < 2) {
        return usage();
      }
      if (auto st = c.set_extension_enabled(args[1], args[0] == "enable");
          !st.ok()) {
        return fail(st.error());
      }
      std::printf("%s %sd (taken at the next launch)\n", args[1].c_str(),
                  args[0].c_str());
      return 0;
    }
    if (!args.empty() && args[0] != "list") {
      return usage();
    }
    const Json r = c.extensions();
    const Json& host = r["interface"];
    std::printf("extension interface %d (reads %d-%d)\n",
                host["current"].get<int>(), host["oldest"].get<int>(),
                host["current"].get<int>());
    if (r["extensions"].empty()) {
      std::printf("no extension packages\n");
    }
    for (const auto& e : r["extensions"]) {
      std::printf("%-15s %s %s  (%s, interface %d)\n",
                  e["state"].get<std::string>().c_str(),
                  e["id"].get<std::string>().c_str(),
                  e["version"].get<std::string>().c_str(),
                  e["name"].get<std::string>().c_str(),
                  e["interface"].get<int>());
      std::printf("  %s\n", e["dir"].get<std::string>().c_str());
      if (!e["why"].get<std::string>().empty()) {
        std::printf("  why: %s %s\n", e["why"].get<std::string>().c_str(),
                    to_text(e["why_args"]).c_str());
      }
      for (const auto& b : e["backends"]) {
        std::printf("  backend %-10s %s %s\n",
                    b["state"].get<std::string>().c_str(),
                    b["file"].get<std::string>().c_str(),
                    b["why"].get<std::string>().c_str());
      }
      // What it declares is offered only when it was taken.
      const auto st = e["state"].get<std::string>();
      const bool taken = st == "ready" || st == "partial";
      for (const auto& m : e["models"]) {
        std::printf("  model %s%s\n", m.get<std::string>().c_str(),
                    taken ? "" : " (not offered)");
      }
      for (const auto& k : e["skills"]) {
        std::printf("  skill %s\n", k.get<std::string>().c_str());
      }
      if (e["recognize"].get<std::size_t>() > 0) {
        std::printf("  %zu weight rule(s)\n",
                    e["recognize"].get<std::size_t>());
      }
      for (const auto& w : e["withheld"]) {
        std::printf("  withheld %s: %s (%s)\n",
                    w["item"].get<std::string>().c_str(),
                    w["why"].get<std::string>().c_str(),
                    w["detail"].get<std::string>().c_str());
      }
    }
    return 0;
  }
  if (cmd == "upscaler") {
    // Settings > Upscaling: an upscaler's values laid on the kept ones
    // ("k=v,..."), or its defaults again (--reset); or the one a kind
    // runs ("use <id>", "use auto [video|image]"; "use <id> regenerate",
    // "use auto regenerate": the refiner of a clip past 768P); then
    // every one's.
    if (!args.empty() && args[0] == "use") {
      if (args.size() < 2) {
        return usage();
      }
      std::string kind = args.size() > 2 ? args[2] : "";
      if (kind.empty()) {
        const auto* m = c.catalog().find(args[1]);
        kind = m && m->has(models::Capability::UpscaleImage) ? "image"
                                                             : "video";
      }
      if (auto st = c.use_upscaler(kind, args[1]); !st.ok()) {
        return fail(st.error());
      }
    } else if (!args.empty()) {
      bool reset = false;
      Json values = Json::object();
      for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--reset") {
          reset = true;
        } else {
          values.update(tune_spec(args[i]));
        }
      }
      if (auto st = c.set_upscale_tuning(args[0], values, reset);
          !st.ok()) {
        return fail(st.error());
      }
    }
    const Json all = c.upscale_settings();
    for (const auto& k : all["kinds"]) {
      const auto chosen = jget<std::string>(k, "chosen", "");
      const auto runs = jget<std::string>(k, "runs", "");
      std::printf("%s: %s, runs %s\n",
                  k["kind"].get<std::string>().c_str(),
                  chosen.empty() ? "auto" : chosen.c_str(),
                  runs.empty() ? "none (none installed)" : runs.c_str());
    }
    for (const auto& u : all["upscalers"]) {
      // Installed, but not what it needs beside it (a refiner's upscaler
      // and model) or an engine with the latent upscaler.
      const bool lacks = u["state"] == "installed" && !jget(u, "ready", true);
      std::printf("%-20s %-16s %-6s %s%s%s%s\n",
                  u["id"].get<std::string>().c_str(),
                  u["name"].get<std::string>().c_str(),
                  u["kind"].get<std::string>().c_str(),
                  u["state"].get<std::string>().c_str(),
                  lacks ? "  (not ready: what it needs is missing)" : "",
                  jget(u, "runs", false) ? "  (in use)" : "",
                  jget(u, "custom", false) ? "  (changed)" : "");
      // not ready: its checklist -- each part and its state
      if (!jget(u, "ready", true)) {
        for (const auto& c : jget(u, "checklist", Json::array())) {
          const auto st = jget<std::string>(c, "state", "");
          const bool ok = st == "installed" || st == "ok";
          const auto role = jget<std::string>(c, "role", "");
          std::printf("    [%s] %-36s %s%s\n", ok ? "x" : " ",
                      role == "engine" ? "engine support"
                          : jget<std::string>(c, "name", "").c_str(),
                      st.c_str(),
                      jget(c, "optional", false) ? "  (optional)" : "");
        }
      }
      const Json& t = u["tuning"];
      for (const auto& o : t["options"]) {
        const auto key = o["key"].get<std::string>();
        const auto why = jget<std::string>(o, "why", "");
        if (why == "not-for-model") {
          continue;
        }
        const Json v = jget(t["values"], key.c_str(), Json());
        std::string shown = v.is_boolean() ? (v.get<bool>() ? "on" : "off")
                                           : to_text(v);
        std::printf("  %-12s %s%s\n", key.c_str(), shown.c_str(),
                    why.empty() ? "" : std::format("  ({})", why).c_str());
      }
    }
    return 0;
  }
  if (cmd == "interpolator") {
    // Settings > Temporal Resampling: an interpolator's values laid on
    // the kept ones ("k=v,..."), or its defaults again (--reset); or the
    // one Render Interpolated runs ("use <id>", "use auto"); then every
    // one's.
    if (!args.empty() && args[0] == "use") {
      if (args.size() < 2) {
        return usage();
      }
      if (auto st = c.use_interpolator(args[1]); !st.ok()) {
        return fail(st.error());
      }
    } else if (!args.empty()) {
      bool reset = false;
      Json values = Json::object();
      for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--reset") {
          reset = true;
        } else {
          values.update(tune_spec(args[i]));
        }
      }
      if (auto st = c.set_interpolate_tuning(args[0], values, reset);
          !st.ok()) {
        return fail(st.error());
      }
    }
    const Json all = c.interpolate_settings();
    const auto chosen = jget<std::string>(all, "chosen", "");
    const auto runs = jget<std::string>(all, "runs", "");
    std::printf("interpolates with %s, runs %s%s\n",
                chosen.empty() ? "auto" : chosen.c_str(),
                runs.empty() ? "none (none installed)" : runs.c_str(),
                jget(all, "engine", true)
                    ? ""
                    : " (this vpipe has no RIFE: temporal-resample's rife)");
    for (const auto& u : all["interpolators"]) {
      std::printf("%-16s %-16s %s%s%s  from %s\n",
                  u["id"].get<std::string>().c_str(),
                  u["name"].get<std::string>().c_str(),
                  u["state"].get<std::string>().c_str(),
                  jget(u, "runs", false) ? "  (in use)" : "",
                  jget(u, "custom", false) ? "  (changed)" : "",
                  jget<std::string>(u["source"], "host", "").c_str());
      const Json& t = u["tuning"];
      for (const auto& o : t["options"]) {
        const auto key = o["key"].get<std::string>();
        const Json v = jget(t["values"], key.c_str(), Json());
        std::printf("  %-16s %s\n", key.c_str(), to_text(v).c_str());
      }
    }
    return 0;
  }
  if (cmd == "tuning") {
    if (args.empty()) {
      return usage();
    }
    std::string pref = "balanced";
    bool edit = false;
    bool continues = false;
    int w = 0, h = 0;
    Json tune = Json::object();
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--size" && i + 1 < args.size()) {
        if (std::sscanf(args[++i].c_str(), "%dx%d", &w, &h) != 2) {
          return usage();
        }
      } else if (args[i] == "--continues") {
        continues = true;
      } else if (args[i] == "--speed") {
        pref = "speed";
      } else if (args[i] == "--quality") {
        pref = "quality";
      } else if (args[i] == "--edit") {
        edit = true;
      } else if (args[i] == "--tune" && i + 1 < args.size()) {
        tune.update(tune_spec(args[++i]));
      } else if ((args[i] == "--turbo" || args[i] == "--lora" ||
                  args[i] == "--dit" || args[i] == "--vae") &&
                 i + 1 < args.size()) {
        const std::string flag = args[i];
        lora_arg(tune, flag, args[++i]);
      } else {
        return usage();
      }
    }
    auto r = c.tuning(args[0], pref, edit, tune, continues, false, w, h);
    if (!r.ok()) {
      return fail(r.error());
    }
    std::cout << to_text(*r, 2) << "\n";
    return 0;
  }
  if (cmd == "outline") {
    if (args.empty()) {
      return usage();
    }
    std::vector<assist::RefKind> row;
    std::string lang;
    assist::OutlineFrames frames;
    // A keyframe's place in the row; "none": the clip has none.
    const auto place = [](const std::string& v) {
      return v == "none" ? -2 : std::atoi(v.c_str());
    };
    for (std::size_t i = 1; i + 1 < args.size(); i += 2) {
      if (args[i] == "--lang") {
        lang = args[i + 1];
      } else if (args[i] == "--first") {
        frames.first = place(args[i + 1]);
      } else if (args[i] == "--last") {
        frames.last = place(args[i + 1]);
      } else if (args[i] == "--seconds") {
        frames.seconds = std::atof(args[i + 1].c_str());
      } else if (args[i] == "--row") {
        std::stringstream kinds(args[i + 1]);
        for (std::string k; std::getline(kinds, k, ',');) {
          row.push_back(k == "image"   ? assist::RefKind::Image
                        : k == "video" ? assist::RefKind::Video
                        : k == "audio" ? assist::RefKind::Audio
                                       : assist::RefKind::Other);
        }
      }
    }
    auto t = c.prompt_outline(args[0], row, lang, frames);
    if (!t.ok()) {
      return fail(t.error());
    }
    if (t->empty()) {
      std::fprintf(stderr, "%s has no prompt template\n", args[0].c_str());
      return 1;
    }
    std::cout << *t << "\n";
    return 0;
  }
  if (cmd == "auto") {
    // What the model field's Auto picks, per modality and op.
    for (const auto& a : c.auto_models()) {
      std::printf("  %-6s %-9s -> %-16s (", a.modality.c_str(),
                  a.op.c_str(),
                  a.chosen.empty() ? "(none runs)" : a.chosen.c_str());
      for (std::size_t i = 0; i < a.order.size(); ++i) {
        const auto* m = c.catalog().find(a.order[i]);
        std::printf("%s%s%s", i ? ", " : "", a.order[i].c_str(),
                    m && c.runs(*m, a.modality, a.op) ? "" : "*");
      }
      std::printf(")\n");
    }
    std::printf("  (* cannot run here: not installed, too little RAM, or "
                "no engine graph yet)\n");
    return 0;
  }
  if (cmd == "compose" || cmd == "composition" || cmd == "transition") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    if (cmd == "composition") {
      if (args.size() > 1) {
        auto aid = AssetId::parse(args[1]);
        if (!aid) {
          return usage();
        }
        if (auto st = c.set_project_composition(*pid, *aid); !st.ok()) {
          return fail(st.error());
        }
      }
      auto now = c.project_composition(*pid);
      std::printf("%s\n", now ? now->str().c_str() : "(none)");
      return 0;
    }
    if (cmd == "transition") {
      if (args.size() < 5) {
        return usage();
      }
      auto aid = AssetId::parse(args[1]);
      if (!aid) {
        return usage();
      }
      const std::string kind = args.size() > 4 && args[4] != "none"
                                   ? args[4] : "";
      auto st = c.set_transition(*pid, *aid, layer_id(args[2]),
                                 layer_id(args[3]), kind);
      return st.ok() ? 0 : fail(st.error());
    }
    // compose <proj> still|timeline WxH [--rate N[/D]] [--project] [name]
    if (args.size() < 3 || (args[1] != "still" && args[1] != "timeline")) {
      return usage();
    }
    int w = 0, h = 0;
    if (std::sscanf(args[2].c_str(), "%dx%d", &w, &h) != 2) {
      return usage();
    }
    Rational rate{0, 1};
    bool as_project = false;
    std::string name;
    for (std::size_t i = 3; i < args.size(); ++i) {
      if (args[i] == "--rate" && i + 1 < args.size()) {
        long long n = 0, d = 1;
        if (std::sscanf(args[++i].c_str(), "%lld/%lld", &n, &d) < 1) {
          return usage();
        }
        rate = Rational(n, d > 0 ? d : 1);
      } else if (args[i] == "--project") {
        as_project = true;
      } else {
        name = args[i];
      }
    }
    auto made = c.create_composition(
        *pid,
        args[1] == "still" ? project::AssetClass::Still
                           : project::AssetClass::Composition,
        {w, h}, rate, name, as_project);
    if (!made.ok()) {
      return fail(made.error());
    }
    std::printf("%s\n", made->str().c_str());
    return 0;
  }
  if (cmd == "insert-mark") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    std::optional<AssetId> onto;
    std::int64_t offset = 0;
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--offset" && i + 1 < args.size()) {
        offset = std::atoll(args[++i].c_str());
      } else if (auto id = AssetId::parse(args[i])) {
        onto = *id;
      } else {
        return usage();
      }
    }
    auto put = c.insert_valtz_mark(*pid, onto, offset);
    if (!put.ok()) {
      return fail(put.error());
    }
    std::printf("%s layer %s (mark %s)\n", put->composition.str().c_str(),
                put->layer.c_str(), put->mark.str().c_str());
    return 0;
  }
  if (cmd == "folders" || cmd == "folder" || cmd == "mv" || cmd == "rm" ||
      cmd == "rename" || cmd == "modify" || cmd == "capture" ||
      cmd == "instantiate" || cmd == "land" || cmd == "place" ||
      cmd == "guide" || cmd == "grab" || cmd == "latent" ||
      cmd == "attach-beats" || cmd == "bookmarks" ||
      cmd == "inpaint-mask") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    auto print_folders = [&] {
      auto fs = c.folders(*pid);
      if (fs.ok()) {
        for (const auto& f : *fs) {
          std::printf("%s  %s\n", jget<std::string>(f, "id", "").c_str(),
                      jget<std::string>(f, "name", "").c_str());
        }
      }
    };
    if (cmd == "folders") {
      print_folders();
      return 0;
    }
    if (cmd == "folder") {
      const std::string op = args.size() > 1 ? args[1] : "";
      Status st = ok_status();
      if (op == "add" && args.size() > 2) {
        auto f = c.create_folder(*pid, args[2]);
        if (!f.ok()) {
          return fail(f.error());
        }
      } else if (op == "rename" && args.size() > 3) {
        st = c.rename_folder(*pid, args[2], args[3]);
      } else if (op == "rm" && args.size() > 2) {
        st = c.delete_folder(*pid, args[2]);
      } else {
        return usage();
      }
      if (!st.ok()) {
        return fail(st.error());
      }
      print_folders();
      return 0;
    }
    auto aid = args.size() > 1 ? AssetId::parse(args[1]) : std::nullopt;
    if (!aid) {
      return usage();
    }
    if (cmd == "attach-beats") {
      // A sound's or a clip's beats (DESIGN §4v): attached, taken off --
      // then what it has.
      if (args.size() > 2) {
        std::optional<AssetId> beats;
        if (args[2] != "none") {
          beats = AssetId::parse(args[2]);
          if (!beats) {
            return usage();
          }
        }
        const Status st = c.attach_beats(*pid, *aid, beats);
        if (!st.ok()) {
          return fail(st.error());
        }
      }
      auto a = c.project(*pid)->asset(*aid);
      if (!a.ok()) {
        return fail(a.error());
      }
      const auto b = c.attached_beats(*pid, *aid);
      const std::string said =
          !a->beats ? std::string("no beats attached")
          : b ? std::format("{} ({:.1f} bpm, {} beats)", a->beats->str(),
                            b->tempo, b->times.size())
              : std::format("{} (not found yet)", a->beats->str());
      std::printf("%s: %s\n", a->name.c_str(), said.c_str());
      return 0;
    }
    if (cmd == "bookmarks") {
      // A sound's or a clip's bookmarks (DESIGN §4w): a transcript or a
      // summary attached, taken off -- then each it has.
      if (args.size() > 2) {
        const auto text = AssetId::parse(args[2]);
        const std::string how = args.size() > 3 ? args[3] : "on";
        if (!text || (how != "on" && how != "off")) {
          return usage();
        }
        const Status st = c.attach_bookmarks(*pid, *aid, *text, how == "on");
        if (!st.ok()) {
          return fail(st.error());
        }
      }
      project::Project* p = c.project(*pid);
      auto a = p->asset(*aid);
      if (!a.ok()) {
        return fail(a.error());
      }
      if (a->bookmarks.empty()) {
        std::printf("%s: no bookmarks attached\n", a->name.c_str());
        return 0;
      }
      for (const auto& id : a->bookmarks) {
        auto t = p->asset(id);
        std::printf("%s: %s %s\n", a->name.c_str(), id.str().c_str(),
                    t.ok() ? t->name.c_str() : "(gone)");
      }
      const auto marks = c.attached_bookmarks(*pid, *aid);
      for (const auto& m : marks) {
        // On one line each, its words cut short.
        std::string words(utf8_prefix(m.text, 72));
        std::ranges::replace(words, '\n', ' ');
        std::printf("  %8.3f-%8.3f  %-6s %s%s\n", m.start, m.end,
                    std::string(media::kind_name(m.kind)).c_str(),
                    words.c_str(), words.size() < m.text.size() ? "..." : "");
      }
      std::printf("%zu bookmarks\n", marks.size());
      return 0;
    }
    if (cmd == "rename") {
      if (args.size() < 3) {
        return usage();
      }
      const Status st = c.rename_asset(*pid, *aid, args[2]);
      if (!st.ok()) {
        return fail(st.error());
      }
      return 0;
    }
    if (cmd == "mv" || cmd == "rm") {
      const Status st =
          cmd == "rm" ? c.remove_asset(*pid, *aid)
                      : c.move_asset(*pid, *aid,
                                     args.size() > 2 && args[2] != "top"
                                         ? args[2]
                                         : std::string());
      if (!st.ok()) {
        return fail(st.error());
      }
      return 0;
    }
    if (cmd == "place") {
      auto placed = c.place_in_project(
          *pid, *aid, args.size() > 2 ? layer_id(args[2]) : "");
      if (!placed.ok()) {
        return fail(placed.error());
      }
      std::printf("%s\n", *placed ? (*placed)->str().c_str()
                                   : "not placed: another kind than the "
                                     "project's");
      return 0;
    }
    if (cmd == "instantiate" || cmd == "land") {
      std::optional<AssetId> onto;
      std::optional<std::string> at;
      std::int64_t offset = 0;
      bool at_end = false;
      bool new_page = false;
      auto fit = Controller::LandingFit::kCenter;
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--new-page" && cmd == "land") {
          new_page = true;
        } else if (args[i] == "--fit" && cmd == "land" &&
                   i + 1 < args.size()) {
          fit = Controller::landing_fit_of(args[++i]);
        } else if (args[i] == "--at" && i + 1 < args.size()) {
          at = layer_id(args[++i]);
        } else if (args[i] == "--offset" && i + 1 < args.size()) {
          offset = std::atoll(args[++i].c_str());
        } else if (args[i] == "--end" && cmd == "land") {
          at_end = true;
        } else {
          onto = AssetId::parse(args[i]);
          if (!onto) {
            return usage();
          }
        }
      }
      auto put = cmd == "land"
                     ? c.place_result(*pid, *aid, onto, at, offset,
                                      std::nullopt, at_end, new_page, fit)
                     : c.instantiate(*pid, *aid, onto, at, offset);
      if (!put.ok()) {
        return fail(put.error());
      }
      std::printf("%s layer %s\n", put->first.str().c_str(),
                  put->second.empty() ? "0" : put->second.c_str());
      return 0;
    }
    if (cmd == "latent") {
      // A clip's kept latents (DESIGN §4e): what a continuation carries
      // -- and which tails, in frames, they carry whole.
      std::vector<std::int64_t> tails;
      for (std::size_t i = 2; i < args.size(); ++i) {
        tails.push_back(std::atoll(args[i].c_str()));
      }
      auto k = c.kept_latents(*pid, *aid, tails);
      if (!k.ok()) {
        return fail(k.error());
      }
      if (!jget(*k, "kept", false)) {
        std::printf("no latents kept%s\n",
                    jget<std::string>(*k, "clip", "").empty()
                        ? " (not a clip a continuation carries)"
                        : " (made without --keep-latents): a "
                          "continuation reads its picture and sound");
        return 0;
      }
      const auto dims = [](const Json& sh) {
        std::string d;
        for (const auto& v : sh) {
          d += (d.empty() ? "" : "x") + std::to_string(v.get<long long>());
        }
        return d;
      };
      std::printf("clip %s, %lld frames (tail to %lld)\n",
                  jget<std::string>(*k, "clip", "").c_str(),
                  static_cast<long long>(jget<std::int64_t>(*k, "frames", 0)),
                  static_cast<long long>(jget<std::int64_t>(*k, "end", 0)));
      std::printf("video latent %s  %s\n",
                  dims((*k)["video"]["shape"]).c_str(),
                  jget<std::string>((*k)["video"], "file", "").c_str());
      if (k->contains("audio")) {
        std::printf("audio latent %s  %s\n",
                    dims((*k)["audio"]["shape"]).c_str(),
                    jget<std::string>((*k)["audio"], "file", "").c_str());
      }
      for (std::size_t i = 0; i < tails.size(); ++i) {
        std::printf("tail %lld: %s\n", static_cast<long long>(tails[i]),
                    jget(*k, "fits", Json::array())[i].get<bool>()
                        ? "carried"
                        : "not carried (read as a reference)");
      }
      return 0;
    }
    if (cmd == "guide") {
      double seconds = 0;
      std::string model, name;
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--model" && i + 1 < args.size()) {
          model = args[++i];
        } else if (seconds == 0 && std::atof(args[i].c_str()) > 0) {
          seconds = std::atof(args[i].c_str());
        } else {
          name = args[i];
        }
      }
      auto g = c.continuation_guide(*pid, *aid, seconds, model, name);
      if (!g.ok()) {
        return fail(g.error());
      }
      std::printf("%s  %lld frames, %.3f s at %g fps, showing %s\n",
                  jget<std::string>(*g, "asset", "").c_str(),
                  static_cast<long long>(jget<std::int64_t>(*g, "frames", 0)),
                  jget(*g, "seconds", 0.0), jget(*g, "fps", 0.0),
                  jget<std::string>(*g, "shows", "").c_str());
      // A timeline's: where its continuation goes on.
      if (const auto tl = jget<std::string>(*g, "composition", "");
          !tl.empty()) {
        std::printf("continues %s from frame %lld\n", tl.c_str(),
                    static_cast<long long>(jget<std::int64_t>(*g, "end", 0)));
      }
      return 0;
    }
    if (cmd == "inpaint-mask") {
      auto m = c.make_inpaint_mask(*pid, *aid, args.size() > 2 ? args[2]
                                                              : "");
      if (!m.ok()) {
        return fail(m.error());
      }
      std::printf("%s  draw on its layer %s (white where it is made "
                  "again), then video ... --mask %s\n",
                  m->first.str().c_str(), m->second.c_str(),
                  m->first.str().c_str());
      return 0;
    }
    Result<AssetId> made = make_error(Code::InvalidArgument, "");
    if (cmd == "grab") {
      if (args.size() < 3) {
        return usage();
      }
      made = c.grab_frame(*pid, *aid, std::atoll(args[2].c_str()),
                          args.size() > 3 ? args[3] : "");
    } else if (cmd == "modify") {
      made = c.derive_modified(*pid, *aid, args.size() > 2 ? args[2] : "");
    } else if (cmd == "capture") {
      std::vector<std::string> layers;
      std::string name;
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--layers" && i + 1 < args.size()) {
          std::string list = args[++i];
          for (std::size_t at = 0; at <= list.size();) {
            const auto comma = list.find(',', at);
            const auto end = comma == std::string::npos ? list.size() : comma;
            const std::string id = list.substr(at, end - at);
            layers.push_back(layer_id(id));
            at = end + 1;
          }
        } else {
          name = args[i];
        }
      }
      made = c.capture(*pid, *aid, layers, name);
    }
    if (!made.ok()) {
      return fail(made.error());
    }
    std::printf("%s\n", made->str().c_str());
    return 0;
  }
  if (cmd == "plan-from-video") {
    // WRITE PLAN FROM VIDEO (DESIGN §4ab): the clip's shots, what is
    // said and heard, what each shot shows -- each read as its own task
    // -- then a multi-shot plan laid on them; printed as the planner
    // reads it.
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    Json opts = Json::object();
    for (std::size_t i = 2; i < args.size(); ++i) {
      if (args[i] == "--name" && i + 1 < args.size()) {
        opts["name"] = args[++i];
      } else if (args[i] == "--segment-seconds" && i + 1 < args.size()) {
        opts["segment_seconds"] = std::atof(args[++i].c_str());
      } else if (args[i] == "--language" && i + 1 < args.size()) {
        opts["language"] = args[++i];
      } else if (args[i] == "--plan-language" && i + 1 < args.size()) {
        const std::string l = args[++i];
        opts["plan_language"] = l == "zh-cn" || l == "zh-CN" ? "zh" : l;
      } else if (args[i] == "--size" && i + 1 < args.size()) {
        int w = 0, h = 0;
        if (std::sscanf(args[++i].c_str(), "%dx%d", &w, &h) == 2) {
          opts["width"] = w;
          opts["height"] = h;
        }
      } else if (args[i] == "--no-transcribe") {
        opts["transcribe"] = false;
      } else if (args[i] == "--no-summary") {
        opts["summarize"] = false;
      } else if (args[i] == "--no-tempo") {
        opts["tempo"] = false;
      } else if (args[i] == "--no-text") {
        opts["read_text"] = false;
      } else if (args[i] == "--tray") {
        opts["scratch"] = true;
      }
    }
    auto started = c.plan_from_video(*pid, *aid, opts);
    if (!started.ok()) {
      return fail(started.error());
    }
    const auto run = jget<std::string>(*started, "run", "");
    if (const auto d = jget<std::string>(*started, "plan", "");
        !d.empty()) {
      std::fprintf(stderr, "  draft %s (the planner opens on it)\n",
                   d.c_str());
    }
    for (const auto& n : jget(*started, "notes", Json::array())) {
      std::fprintf(stderr, "  note: %s\n", n.get<std::string>().c_str());
    }
    std::string plan;
    std::map<std::string, std::string> phases;  // job -> phase seen
    for (;;) {
      Event ev;
      if (!c.events().wait(ev, 1000)) {
        continue;
      }
      if (ev.kind == "job.progress" && ev.data.contains("phase")) {
        const auto ph = jget<std::string>(ev.data, "phase", "");
        const auto total = jget<std::uint64_t>(ev.data, "total", 0);
        const auto done = jget<std::uint64_t>(ev.data, "done", 0);
        const std::string key = ev.job.str();
        const std::string line = total > 0
            ? std::format("{} {}%", ph, done * 100 / total / 10 * 10)
            : ph;
        if (phases[key] != line) {
          phases[key] = line;
          std::fprintf(stderr, "  %s\n", line.c_str());
        }
        continue;
      }
      if (jget<std::string>(ev.data, "run", "") != run) {
        continue;
      }
      if (ev.kind == "video-plan.failed") {
        std::fprintf(stderr, "%s\n",
                     jget<std::string>(ev.data, "message", "").c_str());
        return 1;
      }
      if (ev.kind == "video-plan.made") {
        plan = jget<std::string>(ev.data, "plan", "");
        for (const auto& n : jget(ev.data, "notes", Json::array())) {
          std::fprintf(stderr, "  note: %s\n",
                       n.get<std::string>().c_str());
        }
        break;
      }
    }
    auto read = c.plan_op(*pid, {{"action", "read"}, {"plan", plan}});
    if (!read.ok()) {
      return fail(read.error());
    }
    const Json& doc = (*read)["doc"];
    const Json fps = jget(doc, "fps", Json::array({24, 1}));
    const double rate = fps.is_array() && fps.size() == 2
        ? fps[0].get<double>() / std::max(1.0, fps[1].get<double>())
        : 24.0;
    const auto at = [&](const Json& b) {
      return std::format("{:6.2f}-{:6.2f}",
                         jget<std::int64_t>(b, "start", 0) / rate,
                         jget<std::int64_t>(b, "end", 0) / rate);
    };
    std::printf("%s plan \"%s\" %lldx%lld, %zu segments\n", plan.c_str(),
                jget<std::string>(*read, "name", "").c_str(),
                static_cast<long long>(jget<std::int64_t>(doc, "width", 0)),
                static_cast<long long>(jget<std::int64_t>(doc, "height", 0)),
                jget(doc, "segments", Json::array()).size());
    for (const auto& t : jget(doc, "subjects", Json::array())) {
      std::printf("subject %s \"%s\":\n", jget<std::string>(t, "id", "").c_str(),
                  jget<std::string>(t, "name", "").c_str());
      for (const auto& b : jget(t, "blocks", Json::array())) {
        const std::string words(
            utf8_prefix(jget<std::string>(b, "text", ""), 160));
        std::printf("  %s  %s\n", at(b).c_str(), words.c_str());
      }
    }
    for (const auto& r : jget(doc, "refs", Json::array())) {
      std::printf("row: %s %s\n", jget<std::string>(r, "kind", "").c_str(),
                  jget<std::string>(r, "asset", "").c_str());
    }
    for (const auto& g : jget(doc, "guides", Json::array())) {
      std::printf("guide %s %s, %lld frames\n",
                  jget<std::string>(g, "kind", "").c_str(),
                  jget<std::string>(g, "asset", "").c_str(),
                  static_cast<long long>(jget<std::int64_t>(g, "length", 0)));
    }
    for (const char* track : {"actions", "camera", "lighting", "dialogue",
                              "foley", "ambience", "music", "subtitles",
                              "segments"}) {
      const Json blocks = jget(doc, track, Json::array());
      if (blocks.empty()) {
        continue;
      }
      std::printf("%s:\n", track);
      for (const auto& b : blocks) {
        const std::string words(
            utf8_prefix(jget<std::string>(b, "text", ""), 160));
        std::printf("  %s  %s\n", at(b).c_str(), words.c_str());
      }
    }
    if (const auto story = jget<std::string>(doc, "story", "");
        !story.empty()) {
      std::printf("story: %s\n", story.c_str());
    }
    return 0;
  }
  if (cmd == "ops") {
    // The ASSET OPERATIONS (DESIGN §4j) as this Mac runs them: each, what
    // it takes, and on what model.
    for (const auto& op : c.asset_operations_json()) {
      std::printf("%-11s %s%s\n", jget<std::string>(op, "name", "").c_str(),
                  jget<std::string>(op, "label", "").c_str(),
                  jget(op, "on_layer", false) ? " (a layer's)" : "");
      for (const auto& t : op["takes"]) {
        const auto model = jget<std::string>(t, "model_name", "");
        std::printf("  %-6s %-14s %s%s\n",
                    jget<std::string>(t, "kind", "").c_str(),
                    jget<std::string>(t, "availability", "").c_str(),
                    model.empty() ? "-" : model.c_str(),
                    jget(t, "ready", false) ? "" : " (not here)");
      }
    }
    return 0;
  }
  if (const AssetOperation* op = find_asset_operation(cmd)) {
    // An ASSET OPERATION (DESIGN §4j): `transcribe`, `summarize`,
    // `separate`, `upscale` (on a composition's --layer) -- one request
    // whatever it is, its task followed, what it made printed: a text's
    // words, a picture's, a clip's or a sound's file.
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    Controller::AssetOpRequest req;
    req.project = *pid;
    req.asset = *aid;
    req.operation = std::string(op->name);
    for (std::size_t i = 2; i + 1 < args.size(); ++i) {
      if (args[i] == "--model") {
        req.model = args[++i];
      } else if (args[i] == "--layer") {
        req.layer = layer_id(args[++i]);
      } else if (args[i] == "--language") {
        req.options["language"] = args[++i];
      } else if (args[i] == "--every") {
        req.options["every"] = every_arg(args[++i]);
      } else if (args[i] == "--size") {
        req.options["size"] = args[++i];
      } else if (args[i] == "--seed") {
        req.options["seed"] = std::atoll(args[++i].c_str());
      } else if (args[i] == "--split") {
        req.options["split"] = args[++i];
      } else if (args[i] == "--prompt") {
        req.options["prompt"] = args[++i];
      } else if (args[i] == "--fps") {
        req.options["fps"] = std::atof(args[++i].c_str());
      } else if (args[i] == "--option") {
        // key=value[,key=value...]: a number, true / false, else words
        // (a guide's look, style, short side ...).
        std::string all = args[++i];
        for (std::size_t at = 0; at <= all.size();) {
          const std::size_t end = std::min(all.find(',', at), all.size());
          const std::string kv = all.substr(at, end - at);
          at = end + 1;
          const auto eq = kv.find('=');
          if (eq == std::string::npos) {
            continue;
          }
          const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
          char* rest = nullptr;
          const double d = std::strtod(v.c_str(), &rest);
          if (v == "true" || v == "false") {
            req.options[k] = v == "true";
          } else if (!v.empty() && rest && *rest == '\0') {
            req.options[k] = v.find('.') == std::string::npos
                                 ? Json(std::atoll(v.c_str()))
                                 : Json(d);
          } else {
            req.options[k] = v;
          }
        }
      }
    }
    auto made = c.run_asset_operation(std::move(req));
    if (!made.ok()) {
      return fail(made.error());
    }
    if (const int rc = follow(c, made->job); rc != 0) {
      return rc;
    }
    project::Project* p = c.project(*pid);
    for (std::size_t i = 0; i < made->made.size(); ++i) {
      const AssetId id = made->made[i];
      const std::string what = i < op->makes.size()
                                   ? std::string(op->makes[i])
                                   : std::string("made");
      auto a = p->asset(id);
      if (a.ok() && a->kind == project::AssetKind::Text) {
        auto text = p->read_text(id);
        if (!text.ok()) {
          return fail(text.error());
        }
        std::printf("%s %s\n%s", id.str().c_str(), what.c_str(),
                    text->c_str());
        continue;
      }
      auto file = p->media_path(id);
      std::printf("%s %s %s\n", id.str().c_str(), what.c_str(),
                  file.ok() ? file->c_str() : "(not made)");
    }
    return 0;
  }
  // The ATLAS (DESIGN §10a Atlas): the graph the app draws, by column.
  if (cmd == "atlas") {
    const bool as_json = std::erase(args, std::string("--json")) > 0;
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    auto graph = c.atlas(*pid);
    if (!graph.ok()) {
      return fail(graph.error());
    }
    if (as_json) {
      std::printf("%s\n", to_text(*graph, 2).c_str());
      return 0;
    }
    project::Project* p = c.project(*pid);
    std::map<std::string, std::string> names;
    if (auto all = p->assets(); all.ok()) {
      for (const auto& a : *all) {
        names[a.id.str()] = a.name;
      }
    }
    auto name = [&](const std::string& id) {
      const auto f = names.find(id);
      return f == names.end() ? id : f->second;
    };
    auto nodes = (*graph)["nodes"];
    std::stable_sort(nodes.begin(), nodes.end(),
                     [](const Json& a, const Json& b) {
                       const int ca = a["column"].get<int>();
                       const int cb = b["column"].get<int>();
                       if (ca != cb) {
                         return ca < cb;
                       }
                       return a["row"].get<double>() < b["row"].get<double>();
                     });
    std::printf("%zu nodes, %zu edges, %d columns, %.2f slots high\n",
                nodes.size(), (*graph)["edges"].size(),
                (*graph)["columns"].get<int>(),
                (*graph)["height"].get<double>());
    for (const auto& n : nodes) {
      const auto type = jget<std::string>(n, "type", "");
      std::string what;
      if (type == "asset") {
        what = std::format("{}", name(jget<std::string>(n, "asset", "")));
        if (const auto d = jget<std::string>(n, "destination", "");
            !d.empty()) {
          what += std::format("  [{}]", d);
        }
        if (jget(n, "project", false)) {
          what += "  [project]";
        }
        if (jget(n, "leaf", false)) {
          what += "  leaf";
        }
        if (jget(n, "loose", false)) {
          what += "  loose";
        }
      } else if (type == "layer") {
        std::string look;
        for (const auto& l : n.value("look", Json::array())) {
          look += (look.empty() ? "" : ",") + l.get<std::string>();
        }
        const auto layer = jget<std::string>(n, "layer", "");
        // (each adjustment of its chain a node: its step)
        what = std::format(
            "layer {} {} -> {}  {}", layer.empty() ? "0" : layer,
            jget<std::string>(n, "step", ""),
            name(jget<std::string>(n, "into", "")),
            look.empty() ? "as it is" : look);
      } else if (type == "generate") {
        // A generate node not run (or its result gone).
        const Json g = jget(n, "generate", Json::object());
        const auto model = jget<std::string>(g, "model", "");
        const auto id = jget<std::string>(g, "id", "");
        what = std::format("generate {} · {}  [{} {}]",
                           jget<std::string>(g, "target", ""),
                           model.empty() ? "auto" : model,
                           g.contains("started") ? "run" : "draft",
                           id.substr(id.size() > 8 ? id.size() - 8 : 0));
      } else {
        const auto model = jget<std::string>(n, "model", "");
        what = std::format("{}{} -> {}", jget<std::string>(n, "op", ""),
                           model.empty() ? "" : " · " + model,
                           name(jget<std::string>(n, "into", "")));
        if (n.contains("generate")) {
          const auto id = jget<std::string>(n["generate"], "id", "");
          what += std::format("  [node {}]",
                              id.substr(id.size() > 8 ? id.size() - 8 : 0));
        }
      }
      std::printf("  c%-2d %6.2f  %-5s %s\n", n["column"].get<int>(),
                  n["row"].get<double>(),
                  type == "asset" ? "asset" : "op", what.c_str());
    }
    return 0;
  }
  if (cmd == "scene") {
    // A 3-D COMPOSITION (DESIGN §6c).
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    const std::string sub = args[1];
    auto show = [&](AssetId sid, bool json) -> int {
      auto a = c.project(*pid)->asset(sid);
      if (!a.ok()) {
        return fail(a.error());
      }
      if (!a->scene) {
        return fail(make_error(Code::InvalidArgument, msg::kNotScene,
                               {{"name", a->name}}));
      }
      if (json) {
        std::printf("%s\n", to_text(media::to_json(*a->scene), 2).c_str());
        return 0;
      }
      const auto& s = *a->scene;
      std::printf("%s  %s  %lld frames @ %lld/%lld%s\n", sid.str().c_str(),
                  a->name.c_str(),
                  static_cast<long long>(std::max<std::int64_t>(
                      a->timeline_frames, s.last_key() + 1)),
                  static_cast<long long>(a->rate.num),
                  static_cast<long long>(a->rate.den),
                  s.animated() ? "  animated" : "");
      std::function<void(const std::string&, int)> tree =
          [&](const std::string& parent, int depth) {
        for (const auto& o : s.objects) {
          if (o.parent != parent) { continue; }
          const auto t = o.at(0);
          std::string what = media::to_str(o.kind);
          if (o.kind == media::SceneObjectKind::Primitive) {
            what = o.primitive.shape;
          } else if (o.kind == media::SceneObjectKind::Light) {
            what = o.light.type + " light";
          }
          std::printf("  %*s%-10s %-14s %-10s at %.3g,%.3g,%.3g rot "
                      "%.3g,%.3g,%.3g scale %.3g,%.3g,%.3g%s%s%s\n",
                      depth * 2, "", o.id.c_str(), o.name.c_str(),
                      what.c_str(), t.t.x, t.t.y, t.t.z, t.r.x, t.r.y,
                      t.r.z, t.s.x, t.s.y, t.s.z,
                      o.keyed ? (" keys " + std::to_string(
                                    o.transform.keys.size())).c_str() : "",
                      s.active_camera == o.id ? "  (view)" : "",
                      o.visible ? "" : "  hidden");
          tree(o.id, depth + 1);
        }
      };
      tree("", 0);
      return 0;
    };
    if (sub == "new") {
      std::string name;
      bool empty = false;
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--empty") { empty = true; }
        else { name = args[i]; }
      }
      auto sid = c.new_scene(*pid, name, empty);
      if (!sid.ok()) {
        return fail(sid.error());
      }
      std::printf("scene %s\n", sid->str().c_str());
      return show(*sid, false);
    }
    if (args.size() < 3) {
      return usage();
    }
    const auto sid = AssetId::parse(args[2]);
    if (!sid) {
      return usage();
    }
    if (sub == "show") {
      return show(*sid, args.size() > 3 && args[3] == "--json");
    }
    if (sub == "plan") {
      auto r = c.scene_plan(*pid, *sid);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("%s\n", to_text(*r, 2).c_str());
      return 0;
    }
    Json op;
    if (sub == "op" && args.size() > 3) {
      op = Json::parse(args[3], nullptr, false);
      if (!op.is_object()) {
        return usage();
      }
    } else if (sub == "add" && args.size() > 3) {
      const std::string what = args[3];
      const auto& shapes = media::primitive_shapes();
      if (std::find(shapes.begin(), shapes.end(), what) != shapes.end()) {
        op = {{"op", "add"}, {"kind", "primitive"}, {"shape", what}};
      } else if (what == "camera" || what == "light" || what == "group") {
        op = {{"op", "add"}, {"kind", what}};
      } else {
        op = {{"op", "add"}, {"kind", "asset"}, {"asset", what}};
      }
      for (std::size_t i = 4; i + 1 < args.size(); i += 2) {
        if (args[i] == "--at") {
          double x = 0, y = 0, z = 0;
          std::sscanf(args[i + 1].c_str(), "%lf,%lf,%lf", &x, &y, &z);
          op["transform"] = {{"t", {x, y, z}}};
        } else if (args[i] == "--parent") {
          op["parent"] = args[i + 1];
        }
      }
    } else {
      return usage();
    }
    auto r = c.scene_op(*pid, *sid, op);
    if (!r.ok()) {
      return fail(r.error());
    }
    if (!r->empty()) {
      std::printf("%s\n", to_text(*r).c_str());
    }
    return show(*sid, false);
  }
  if (cmd == "plan") {
    // THE MULTI-SHOT PLANNER (DESIGN §4aa, Controller::plan_op).
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    const std::string sub = args[1];
    auto call = [&](Json req) -> Result<Json> {
      return c.plan_op(*pid, req);
    };
    // A plan's state, a segment a line.
    auto show = [&](const Json& r) {
      const Json& d = r["doc"];
      const Json fps = d["fps"];
      std::printf("%s  %s  %lldx%lld @ %lld/%lld fps, %lld frames%s\n",
                  jget<std::string>(r, "plan", "").c_str(),
                  jget<std::string>(r, "name", "").c_str(),
                  static_cast<long long>(jget<std::int64_t>(d, "width", 0)),
                  static_cast<long long>(jget<std::int64_t>(d, "height", 0)),
                  static_cast<long long>(fps[0].get<std::int64_t>()),
                  static_cast<long long>(fps[1].get<std::int64_t>()),
                  static_cast<long long>(jget<std::int64_t>(r, "length", 0)),
                  jget(r, "running", false) ? "  (making)" : "");
      for (const auto& t : d["subjects"]) {
        std::printf("  subject %s %s (%s): %zu block(s)\n",
                    jget<std::string>(t, "id", "").c_str(),
                    jget<std::string>(t, "name", "").c_str(),
                    jget<std::string>(t, "kind", "").c_str(),
                    t["blocks"].size());
      }
      for (const char* k : {"actions", "camera"}) {
        for (const auto& b : d[k]) {
          std::printf("  %-7s %s %5lld-%-5lld %s%s\n", k,
                      jget<std::string>(b, "id", "").c_str(),
                      static_cast<long long>(jget<std::int64_t>(b, "start",
                                                                0)),
                      static_cast<long long>(jget<std::int64_t>(b, "end", 0)),
                      jget<std::string>(b, "shot", "") == "append" ? "+ "
                                                                   : "",
                      utf8_truncate(jget<std::string>(b, "text", ""), 60)
                          .c_str());
        }
      }
      for (const auto& g : d["guides"]) {
        std::printf("  guide   %s %s %s at %lld [%lld, %lld)\n",
                    jget<std::string>(g, "id", "").c_str(),
                    jget<std::string>(g, "kind", "").c_str(),
                    jget<std::string>(g, "asset", "").c_str(),
                    static_cast<long long>(jget<std::int64_t>(g, "start", 0)),
                    static_cast<long long>(jget<std::int64_t>(g, "in", 0)),
                    static_cast<long long>(jget<std::int64_t>(g, "out", 0)));
      }
      for (const auto& g : d["segments"]) {
        const std::string id = jget<std::string>(g, "id", "");
        const Json st = jget(r["states"], id.c_str(), Json::object());
        std::printf("  segment %s %5lld-%-5lld %s%s  prompt %s, take %s, "
                    "continuation %s\n",
                    id.c_str(),
                    static_cast<long long>(jget<std::int64_t>(g, "start", 0)),
                    static_cast<long long>(jget<std::int64_t>(g, "end", 0)),
                    jget<std::string>(r["runs_on"], id.c_str(), "").c_str(),
                    jget<std::string>(g["continue"], "method", "").empty()
                        ? ""
                        : (" <- " + jget<std::string>(g["continue"],
                                                      "method", ""))
                              .c_str(),
                    jget<std::string>(st, "prompt", "").c_str(),
                    jget<std::string>(st, "generation", "").c_str(),
                    jget<std::string>(st, "continuation", "").c_str());
      }
    };
    auto asset_arg = [&](const std::string& a) -> Result<std::string> {
      auto id = reference_asset(c, *pid, a);
      if (!id.ok()) {
        return id.error();
      }
      return id->str();
    };
    if (sub == "new") {
      Json req = {{"action", "create"}};
      Json refs = Json::array();
      for (std::size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--fps" && i + 1 < args.size()) {
          const std::string f = args[++i];
          if (const auto slash = f.find('/'); slash != std::string::npos) {
            req["fps"] = {std::stoll(f.substr(0, slash)),
                          std::stoll(f.substr(slash + 1))};
          } else {
            req["fps"] = std::stod(f);
          }
        } else if (args[i] == "--size" && i + 1 < args.size()) {
          int w = 0, h = 0;
          if (std::sscanf(args[++i].c_str(), "%dx%d", &w, &h) == 2) {
            req["width"] = w;
            req["height"] = h;
          }
        } else if (args[i] == "--ref" && i + 1 < args.size()) {
          auto a = asset_arg(args[++i]);
          if (!a.ok()) {
            return fail(a.error());
          }
          refs.push_back(*a);
        } else {
          req["name"] = args[i];
        }
      }
      req["refs"] = refs;
      auto r = call(req);
      if (!r.ok()) {
        return fail(r.error());
      }
      show(*r);
      return 0;
    }
    if (sub == "list") {
      auto r = call({{"action", "list"}});
      if (!r.ok()) {
        return fail(r.error());
      }
      for (const auto& p : (*r)["plans"]) {
        std::printf("%s  %s  %zu segment(s), %lld frames\n",
                    jget<std::string>(p, "asset", "").c_str(),
                    jget<std::string>(p, "name", "").c_str(),
                    jget<std::size_t>(p, "segments", 0),
                    static_cast<long long>(jget<std::int64_t>(p, "length",
                                                              0)));
      }
      return 0;
    }
    if (args.size() < 3) {
      return usage();
    }
    const std::string plan = args[2];
    const std::string seg = args.size() > 3 ? args[3] : "";
    if (sub == "show") {
      auto r = call({{"action", "read"}, {"plan", plan}});
      if (!r.ok()) {
        return fail(r.error());
      }
      if (args.size() > 3 && args[3] == "--json") {
        std::cout << to_text(*r, 2) << "\n";
      } else {
        show(*r);
      }
      return 0;
    }
    if (sub == "edit" && args.size() > 3) {
      Json ops = Json::parse(args[3], nullptr, false);
      if (ops.is_discarded()) {
        std::fprintf(stderr, "not JSON: %s\n", args[3].c_str());
        return 2;
      }
      auto r = call({{"action", "edit"},
                     {"plan", plan},
                     {"ops", ops.is_array() ? ops : Json::array({ops})}});
      if (!r.ok()) {
        return fail(r.error());
      }
      show(*r);
      std::printf("made: %s\n", to_text((*r)["made"]).c_str());
      return 0;
    }
    if (sub == "prompt" && !seg.empty()) {
      auto r = call({{"action", "build_prompt"}, {"plan", plan},
                     {"segment", seg}});
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("%s\n",
                  jget<std::string>((*r)["prompt"], "text", "").c_str());
      return 0;
    }
    if (sub == "enhance" && !seg.empty()) {
      auto r = call({{"action", "enhance_prompt"}, {"plan", plan},
                     {"segment", seg},
                     {"language", args.size() > 5 && args[4] == "--lang"
                                      ? args[5] : ""}});
      if (!r.ok()) {
        return fail(r.error());
      }
      const auto job = JobId::parse(jget<std::string>(*r, "job", ""));
      const int rc = job ? follow(c, *job) : 1;
      auto now = call({{"action", "read"}, {"plan", plan}});
      if (now.ok()) {
        for (const auto& s : (*now)["doc"]["segments"]) {
          if (jget<std::string>(s, "id", "") == seg) {
            std::printf("%s\n",
                        jget<std::string>(s["prompt"], "text", "").c_str());
          }
        }
      }
      return rc;
    }
    if (sub == "make" && !seg.empty()) {
      Json mk = {{"action", "generate"}, {"plan", plan}, {"segment", seg}};
      for (std::size_t i = 3; i + 1 < args.size(); ++i) {
        if (args[i] == "--landing") {
          mk["landing"] = args[++i];
        }
      }
      auto r = call(mk);
      if (!r.ok()) {
        return fail(r.error());
      }
      if (jget(*r, "held", false)) {
        std::printf("held until the take before it is made\n");
        return 0;
      }
      const auto job = JobId::parse(jget<std::string>(*r, "job", ""));
      return job ? follow(c, *job) : 1;
    }
    if (sub == "assemble" || sub == "start") {
      Json req = {{"action", sub}, {"plan", plan}, {"landing", "library"}};
      for (std::size_t i = 3; i + 1 < args.size(); ++i) {
        if (args[i] == "--landing") {
          req["landing"] = args[++i];
        }
      }
      auto r = call(req);
      if (!r.ok()) {
        return fail(r.error());
      }
      if (r->contains("composition")) {
        std::printf("put together: %s\n",
                    jget<std::string>(*r, "composition", "").c_str());
        return 0;
      }
      // Each take as it is made (a held one's job comes later), then
      // the composition put together from them.
      std::set<std::string> followed;
      for (int round = 0; round < 1000; ++round) {
        auto now = call({{"action", "read"}, {"plan", plan}});
        if (!now.ok()) {
          return fail(now.error());
        }
        std::optional<JobId> next;
        for (const auto& [a, t] : (*now)["takes"].items()) {
          const std::string j = jget<std::string>(t, "job", "");
          if (jget<std::string>(t, "state", "") == "making" &&
              !followed.contains(j)) {
            next = JobId::parse(j);
            followed.insert(j);
            break;
          }
        }
        if (next) {
          if (follow(c, *next) != 0) {
            return 1;
          }
          continue;
        }
        if (!jget(*now, "running", false)) {
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
      }
      // Put together as the last one landed.
      for (int i = 0; i < 120; ++i) {
        auto all = c.project(*pid)->assets();
        std::string comp;
        std::int64_t newest = 0;
        for (const auto& a : *all) {
          if (jget<std::string>(a.extra, "plan", "") == plan &&
              a.created_ms > newest) {
            newest = a.created_ms;
            comp = a.id.str();
          }
        }
        if (!comp.empty()) {
          std::printf("put together: %s\n", comp.c_str());
          return 0;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
      }
      std::fprintf(stderr, "not put together\n");
      return 1;
    }
    return usage();
  }
  if (cmd == "tunes") {
    // Favor's Custom values SAVED as tune assets (Controller::tune_op).
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    const std::string sub = args.size() > 1 ? args[1] : "list";
    if (sub == "list") {
      Json req = {{"action", "list"}};
      if (args.size() > 2) {
        req["model"] = args[2];
      }
      auto r = c.tune_op(*pid, req);
      if (!r.ok()) {
        return fail(r.error());
      }
      for (const auto& t : (*r)["tunes"]) {
        std::printf("%s  %s%s  %s\n",
                    jget<std::string>(t, "asset", "").c_str(),
                    jget<std::string>(t, "model", "").c_str(),
                    jget<bool>(t, "matches", true) ? "" : " (other)",
                    jget<std::string>(t, "name", "").c_str());
      }
      return 0;
    }
    if (sub == "show" && args.size() > 2) {
      Json req = {{"action", "read"}, {"asset", args[2]}};
      if (args.size() > 3) {
        req["model"] = args[3];
      }
      auto r = c.tune_op(*pid, req);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::cout << to_text(*r, 2) << "\n";
      return 0;
    }
    if (sub == "save" && args.size() > 2) {
      const std::string model = args[2];
      std::string pref = "balanced";
      std::string name;
      Json tune = Json::object();
      for (std::size_t i = 3; i < args.size(); ++i) {
        if (args[i] == "--speed") {
          pref = "speed";
        } else if (args[i] == "--quality") {
          pref = "quality";
        } else if (args[i] == "--name" && i + 1 < args.size()) {
          name = args[++i];
        } else if (args[i] == "--tune" && i + 1 < args.size()) {
          tune.update(tune_spec(args[++i]));
        } else if ((args[i] == "--turbo" || args[i] == "--lora" ||
                    args[i] == "--dit" || args[i] == "--vae") &&
                   i + 1 < args.size()) {
          const std::string flag = args[i];
          lora_arg(tune, flag, args[++i]);
        } else {
          return usage();
        }
      }
      // Saved as the panel saves it: settled for that model.
      auto settled = c.tuning(model, pref, false, tune, false);
      if (!settled.ok()) {
        return fail(settled.error());
      }
      Json req = {{"action", "save"},
                  {"model", model},
                  {"preference", pref},
                  {"values", settled->value("values", Json::object())},
                  {"name", name}};
      auto r = c.tune_op(*pid, req);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::printf("%s  %s\n", jget<std::string>(*r, "asset", "").c_str(),
                  jget<std::string>(*r, "name", "").c_str());
      return 0;
    }
    return usage();
  }
  if (cmd == "gen") {
    // The Atlas's GENERATE NODES: listed; or one changed -- add <target>
    // <asset...> | link / unlink <node> <asset> | order <node> <asset...>
    // | set <node> k=v,... | start <node> [--no-wait] | duplicate <node>
    // | remove <node> -- a node by its id or the end of it.
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    const bool wait = std::erase(args, std::string("--no-wait")) == 0;
    project::Project* p = c.project(*pid);
    auto name = [&](const std::string& id) {
      const auto a = AssetId::parse(id);
      const auto got = a ? p->asset(*a) : Result<project::Asset>(
                                              make_error(Code::NotFound, ""));
      return got.ok() ? got->name : id;
    };
    auto node_id = [&](const std::string& given) -> Result<std::string> {
      auto all = c.generate_nodes(*pid);
      if (!all.ok()) {
        return all.error();
      }
      std::string found;
      for (const auto& n : *all) {
        const auto id = jget<std::string>(n, "id", "");
        if (id == given || (given.size() >= 4 && id.ends_with(given))) {
          if (!found.empty() && id != given) {
            return make_error(Code::InvalidArgument,
                              std::format("'{}' names more than one node",
                                          given));
          }
          found = id;
        }
      }
      if (found.empty()) {
        return make_error(Code::NotFound,
                          std::format("no generate node '{}'", given));
      }
      return found;
    };
    auto print = [&](const Json& n) {
      const auto id = jget<std::string>(n, "id", "");
      std::string refs;
      for (const auto& r : jget(n, "refs", Json::array())) {
        refs += (refs.empty() ? "" : ", ") + name(r.get<std::string>());
      }
      const auto model = jget<std::string>(n, "model", "");
      const Json st = jget(n, "started", Json::object());
      std::printf("%s  %s  %s  %s%s\n    prompt: %s\n    row: %s\n",
                  id.substr(id.size() > 8 ? id.size() - 8 : 0).c_str(),
                  jget<std::string>(n, "target", "").c_str(),
                  model.empty() ? "auto" : model.c_str(),
                  jget<std::string>(n, "preference", "").c_str(),
                  jget(n, "custom", false) ? " (custom)" : "",
                  n.contains("prompt")
                      ? name(jget<std::string>(n, "prompt", "")).c_str()
                      : "-",
                  refs.empty() ? "-" : refs.c_str());
      if (const Json x = jget(n, "extra", Json::object());
          x.is_object() && !x.empty()) {
        std::string said;
        for (const auto& [k, v] : x.items()) {
          if (k == "row" || k == "voices" || k == "voice_texts") {
            continue;
          }
          said += std::format("{}{}={}", said.empty() ? "" : ", ", k,
                              k == "continue_from" && v.is_string()
                                  ? name(v.get<std::string>())
                                  : to_text(v));
        }
        if (!said.empty()) {
          std::printf("    asked: %s\n", said.c_str());
        }
      }
      if (st.is_object() && !st.empty()) {
        std::printf("    started: seed %lld%s, %s -> %s\n",
                    static_cast<long long>(jget<std::int64_t>(st, "seed", 0)),
                    jget(st, "seed_given", false) ? " (given)" : "",
                    jget<std::string>(st, "model", "").c_str(),
                    name(jget<std::string>(st, "asset", "")).c_str());
      } else {
        const auto seed = jget<std::int64_t>(n, "seed", -1);
        std::printf("    draft: seed %s\n",
                    seed < 0 ? "random" : std::to_string(seed).c_str());
      }
    };
    if (args.size() == 1 || args[1] == "list") {
      auto all = c.generate_nodes(*pid);
      if (!all.ok()) {
        return fail(all.error());
      }
      for (const auto& n : *all) {
        print(n);
      }
      return 0;
    }
    const std::string action = args[1];
    Json req = {{"action", action}};
    if (action == "add") {
      if (args.size() < 3) {
        return usage();
      }
      req["target"] = args[2];
      req["assets"] = Json::array();
      for (std::size_t i = 3; i < args.size(); ++i) {
        req["assets"].push_back(args[i]);
      }
    } else {
      if (args.size() < 3) {
        return usage();
      }
      auto id = node_id(args[2]);
      if (!id.ok()) {
        return fail(id.error());
      }
      req["node"] = *id;
      if (action == "link" || action == "unlink") {
        if (args.size() < 4) {
          return usage();
        }
        req["asset"] = args[3];
      } else if (action == "order") {
        req["refs"] = Json::array();
        for (std::size_t i = 3; i < args.size(); ++i) {
          req["refs"].push_back(args[i]);
        }
      } else if (action == "set" || action == "tune") {
        Json settings = Json::object();
        for (std::size_t i = 3; i < args.size(); ++i) {
          settings.update(tune_spec(args[i]));
        }
        // What its settings do not say ("set <node> keep_latents=true,
        // continue_from=<clip>,continue_latents=true,regenerate=false"):
        // its extra (regenerate=default: as the core decides).
        if (action == "set") {
          Json extra = Json::object();
          for (const char* k : {"keep_latents", "regenerate", "continue_from",
                                "continue_latents", "continue_through",
                                "clean_guide", "tail_seconds"}) {
            if (settings.contains(k)) {
              Json v = settings[k];
              if (v.is_string() && (v == "default" || v == "null")) {
                v = nullptr;
              }
              extra[k] = v;
              settings.erase(k);
            }
          }
          if (!extra.empty()) {
            settings["extra"] = extra;
          }
        }
        // Custom's values ("tune <node> steps=6,sage_attn=true"): its
        // Favor Custom, from the preference it has.
        if (action == "tune") {
          settings = {{"custom", true}, {"tuning", settings}};
          req["action"] = "set";
        }
        req["settings"] = settings;
      }
    }
    auto r = c.generate_node_op(*pid, req);
    if (!r.ok()) {
      return fail(r.error());
    }
    print(jget(*r, "node", Json::object()));
    if (action == "start") {
      const auto job = JobId::parse(jget<std::string>(*r, "job", ""));
      std::printf("job %s, asset %s\n",
                  jget<std::string>(*r, "job", "").c_str(),
                  jget<std::string>(*r, "asset", "").c_str());
      if (wait && job) {
        return follow(c, *job);
      }
    }
    return 0;
  }
  if (cmd == "history") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    auto states = c.history(*pid);
    if (!states.ok()) {
      return fail(states.error());
    }
    for (const auto& s : *states) {
      const auto& e = s.entry;
      const std::time_t t = e.created_ms / 1000;
      char when[32] = "";
      std::strftime(when, sizeof when, "%F %T", std::localtime(&t));
      // A clip: "[clip 39 frames 1.6 s] ".
      const std::string clip =
          e.frames > 0 ? std::format("[clip {} frames {:.1f} s] ", e.frames,
                                     e.seconds)
                       : "";
      std::printf("%s  %-6s %5dx%-5d %s%s%s  %s\n    %s\n", when,
                  e.role.c_str(), e.width, e.height, clip.c_str(),
                  e.rendered ? "[as sent] " : "",
                  std::string(utf8_prefix(e.label, 48)).c_str(),
                  e.generation.str().c_str(), s.file.c_str());
    }
    if (states->empty()) {
      std::printf("(no history yet)\n");
    }
    return 0;
  }
  // Prompts as assets (DESIGN §10c): listed, captured, changed in place
  // while nothing has been made from them.
  if (cmd == "prompts") {
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    project::Project* p = c.project(*pid);
    auto all = p->assets();
    if (!all.ok()) {
      return fail(all.error());
    }
    for (const auto& a : *all) {
      if (!Controller::is_prompt(a)) {
        continue;
      }
      auto deps = p->dependents(a.id, false);
      auto t = p->read_text(a.id);
      // An enhanced one: the prompt it was made from (its upstream).
      std::string from;
      if (auto r = p->recipe(a.recipe); r.ok() && !r->inputs.empty()) {
        from = "  <- " + r->inputs.front().asset.str();
      }
      std::printf("%s  v%u  %zu made%s  %s\n", a.id.str().c_str(), a.head,
                  deps.ok() ? deps->size() : 0, from.c_str(),
                  t.ok() ? one_line(*t).c_str() : "?");
    }
    return 0;
  }
  if (cmd == "prompt") {
    if (args.size() < 2 || (args.size() < 3 && args[1] != "new")) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    if (args[1] == "new" || args[1] == "duplicate") {
      auto from = args.size() > 2 ? AssetId::parse(args[2]) : std::nullopt;
      if (args[1] == "duplicate" && !from) {
        return usage();
      }
      auto a = args[1] == "new" ? c.new_prompt(*pid)
                                : c.duplicate_prompt(*pid, *from);
      if (!a.ok()) {
        return fail(a.error());
      }
      std::cout << a->str() << "\n";
      return 0;
    }
    if (args[1] == "add") {
      std::string name;
      if (args.size() > 4 && args[3] == "--name") {
        name = args[4];
      }
      auto a = c.capture_prompt(*pid, args[2], {}, {}, std::nullopt, name);
      if (!a.ok()) {
        return fail(a.error());
      }
      std::cout << a->str() << "\n";
      return 0;
    }
    if (args[1] == "apply") {
      if (args.size() < 4) {
        return usage();
      }
      Controller::SuggestionApplied req;
      req.project = *pid;
      req.before = args[2];
      req.enhanced = args[3];
      for (std::size_t i = 4; i + 1 < args.size(); i += 2) {
        if (args[i] == "--from") {
          req.from = AssetId::parse(args[i + 1]);
        } else if (args[i] == "--for") {
          req.written_for = args[i + 1];
        } else if (args[i] == "--name") {
          req.name = args[i + 1];
        } else {
          return usage();
        }
      }
      auto r = c.apply_suggestion(req);
      if (!r.ok()) {
        return fail(r.error());
      }
      std::cout << "before " << r->before.str() << "\n"
                << "enhanced " << r->enhanced.str() << "\n";
      return 0;
    }
    auto id = AssetId::parse(args[2]);
    if (!id) {
      return usage();
    }
    if (args[1] == "show") {
      auto t = c.project(*pid)->read_text(*id);
      if (!t.ok()) {
        return fail(t.error());
      }
      std::cout << *t << "\n";
      return 0;
    }
    if (args[1] == "set" && args.size() > 3) {
      if (auto st = c.set_prompt_text(*pid, *id, args[3]); !st.ok()) {
        return fail(st.error());
      }
      return 0;
    }
    return usage();
  }
  if (cmd == "recipe") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    project::Project* p = c.project(*pid);
    auto a = p ? p->asset(*aid) : Result<project::Asset>(make_error(
                                      Code::NotFound, "project not open"));
    if (!a.ok()) {
      return fail(a.error());
    }
    auto r = p->recipe(a->recipe);
    if (!r.ok()) {
      return fail(r.error());
    }
    Json j = *r;
    // How long its current version took to make, phase by phase.
    if (auto v = p->version(*aid); v.ok()) {
      if (!v->timing.empty()) {
        j["timing"] = v->timing;
      }
      // What it made beside its file: a song's score.
      if (!v->outputs.empty()) {
        j["outputs"] = v->outputs;
      }
    }
    std::cout << to_text(j, 2) << "\n";
    return 0;
  }
  if (cmd == "thumb") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    auto aid = AssetId::parse(args[1]);
    if (!pid.ok() || !aid) {
      return usage();
    }
    int px = args.size() > 2 ? std::atoi(args[2].c_str()) : 256;
    auto t = c.thumbnail(*pid, *aid, px);
    if (!t.ok()) {
      return fail(t.error());
    }
    std::cout << t->string() << "\n";
    return 0;
  }
  if (cmd == "generate") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    GenerateImageRequest req;
    req.run_on = run_on;
    req.project = *pid;
    if (auto st = prompt_arg(c, *pid, args[1], &req.prompt,
                             &req.prompt_asset);
        !st.ok()) {
      return fail(st.error());
    }
    int repeat = 1;
    for (std::size_t i = 2; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--model") {
        req.model = next();
      } else if (a == "--repeat") {
        repeat = std::max(1, std::atoi(next().c_str()));
      } else if (a == "--steps") {
        req.steps = std::atoi(next().c_str());
      } else if (a == "--seed") {
        req.seed = std::atoll(next().c_str());
      } else if (a == "--prompt-name") {
        req.prompt_name = next();
      } else if (a == "--size") {
        std::string s = next();
        std::sscanf(s.c_str(), "%dx%d", &req.width, &req.height);
      } else if (a == "--no-preview") {
        req.preview = false;
      } else if (a == "--transparent") {
        // A transparent background (Qwen-Image 2.1's RGBA).
        req.transparent = true;
      } else if (a == "--tp") {
        // One rank of an H3 picture's DiT split with another Mac
        // (DESIGN §11c), as `video --tp` takes it.
        req.tensor_parallel = Json::parse(next(), nullptr, false);
        if (!req.tensor_parallel.is_object()) {
          std::fprintf(stderr, "--tp takes a JSON object\n");
          return usage();
        }
      } else if (a == "--speed") {
        req.preference = "speed";
      } else if (a == "--quality") {
        req.preference = "quality";
      } else if (a == "--tune") {
        req.tuning.update(tune_spec(next()));
      } else if (a == "--turbo" || a == "--lora" || a == "--dit" ||
                 a == "--vae" || a == "--dial") {
        lora_arg(req.tuning, a, next());
      } else if (a == "--mode") {
        req.mode = next();
      } else if (a == "--adjust") {
        // "exposure=0.4,vibrance=0.3"
        Json j = Json::object();
        std::string spec = next();
        std::size_t at = 0;
        while (at < spec.size()) {
          std::size_t end = spec.find(',', at);
          if (end == std::string::npos) { end = spec.size(); }
          const std::string kv = spec.substr(at, end - at);
          const std::size_t eq = kv.find('=');
          if (eq != std::string::npos) {
            j[kv.substr(0, eq)] = std::atof(kv.c_str() + eq + 1);
          }
          at = end + 1;
        }
        req.base_adjust = media::adjustments_from_json(j);
      } else if (a == "--ref" || a == "--base") {
        auto r = reference_asset(c, *pid, next());
        if (!r.ok()) {
          return fail(r.error());
        }
        if (a == "--base") {
          req.base = *r;
        } else {
          req.references.push_back(*r);
        }
      }
    }
    if (repeat == 1) {
      auto j = c.generate_image(req);
      if (!j.ok()) {
        return fail(j.error());
      }
      return named(c, follow(c, *j));
    }
    // Made again in this process, as the app makes a picture after the
    // first: what the session keeps (tuned kernels, models kept, the
    // conditioning) found. Each run's phases from its version's timing.
    for (int run = 1; run <= repeat; ++run) {
      auto j = c.generate_image(req);
      if (!j.ok()) {
        return fail(j.error());
      }
      std::string made;
      if (const int rc = follow(c, *j, &made); rc != 0) {
        return rc;
      }
      std::string line;
      if (const auto aid = AssetId::parse(made)) {
        if (auto v = c.project(*pid)->version(*aid); v.ok()) {
          line = std::format("{:.2f} s", jget(v->timing, "seconds", 0.0));
          for (const auto& ph : jget(v->timing, "sequence",
                                     Json::array())) {
            if (ph.is_array() && ph.size() == 2) {
              line += std::format(" · {} {:.2f}", ph[0].get<std::string>(),
                                  ph[1].get<double>());
            }
          }
        }
      }
      std::fprintf(stderr, "  run %d of %d: %s\n", run, repeat,
                   line.c_str());
      if (req.seed >= 0) {
        ++req.seed;
      }
    }
    return 0;
  }
  if (cmd == "video") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    GenerateVideoRequest req;
    req.run_on = run_on;
    req.project = *pid;
    int repeat = 1;
    if (auto st = prompt_arg(c, *pid, args[1], &req.prompt,
                             &req.prompt_asset);
        !st.ok()) {
      return fail(st.error());
    }
    double seconds = 0;
    int chunks = 0, chunk_guide = 24, chunk_opening = 0;
    bool pins_follow = false;
    for (std::size_t i = 2; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--model") {
        req.model = next();
      } else if (a == "--size") {
        std::string sz = next();
        std::sscanf(sz.c_str(), "%dx%d", &req.width, &req.height);
      } else if (a == "--frames") {
        req.frames = std::atoi(next().c_str());
      } else if (a == "--seconds") {
        seconds = std::atof(next().c_str());
      } else if (a == "--fps") {
        req.fps = std::atof(next().c_str());
      } else if (a == "--steps") {
        req.steps = std::atoi(next().c_str());
      } else if (a == "--repeat") {
        // Made again in this process, as the app makes a clip after the
        // first: the DiT kept warm (a split rank's share too) found.
        repeat = std::max(1, std::atoi(next().c_str()));
      } else if (a == "--speed") {
        req.preference = "speed";
      } else if (a == "--quality") {
        req.preference = "quality";
      } else if (a == "--seed") {
        req.seed = std::atoll(next().c_str());
      } else if (a == "--prompt-name") {
        req.prompt_name = next();
      } else if (a == "--no-turbo") {
        req.turbo = false;
      } else if (a == "--tune") {
        req.tuning.update(tune_spec(next()));
      } else if (a == "--turbo" || a == "--lora" || a == "--dit" ||
                 a == "--vae" || a == "--dial") {
        lora_arg(req.tuning, a, next());
      } else if (a == "--first" || a == "--last" || a == "--ref" ||
                 a == "--continue" || a == "--audio-guide" ||
                 a == "--control" || a == "--mask" || a == "--inpaint") {
        auto r = reference_asset(c, *pid, next());
        if (!r.ok()) {
          return fail(r.error());
        }
        if (a == "--first") {
          req.first = *r;
        } else if (a == "--last") {
          req.last = *r;
        } else if (a == "--ref") {
          req.references.push_back(*r);
        } else if (a == "--audio-guide") {
          // The sound the clip is made to (FL2VA): lips follow a voice.
          req.audio_guide = *r;
        } else if (a == "--control") {
          // The clip it follows (H3's ControlNet): cut to its length.
          // Given again, a further control beside it (a depth and a
          // pose), each its own stream, their contributions summed.
          if (!req.control) {
            req.control = *r;
          } else {
            req.more_controls.push_back(*r);
          }
        } else if (a == "--mask") {
          // Inpainted: white where it is made again (a timeline drawn
          // over a clip: its markup, the clip its own).
          req.inpaint_mask = *r;
        } else if (a == "--inpaint") {
          req.inpaint = *r;
        } else {
          req.continue_from = *r;
        }
      } else if (a == "--pin") {
        // A PICTURE PINNED at a frame: <picture>@<frame | 1.5s>[:<steps>]
        // -- no picture, the --ref before it, read as a reference too.
        // Frame -1 is the last; steps, how many of the denoise's it is
        // held for (none: all).
        std::string spec = next();
        const auto at = spec.rfind('@');
        if (at == std::string::npos || at + 1 >= spec.size()) {
          return usage();
        }
        GenerateVideoRequest::PinnedPicture pin;
        if (at == 0) {
          if (req.references.empty()) {
            return usage();
          }
          pin.picture = req.references.back();
        } else {
          auto r = reference_asset(c, *pid, spec.substr(0, at));
          if (!r.ok()) {
            return fail(r.error());
          }
          pin.picture = *r;
        }
        std::string where = spec.substr(at + 1);
        if (const auto colon = where.find(':'); colon != std::string::npos) {
          pin.steps = std::atoi(where.c_str() + colon + 1);
          where.resize(colon);
        }
        pin.frame = where.ends_with('s')
                        ? static_cast<int>(std::lround(
                              std::atof(where.c_str()) *
                              (req.fps > 0 ? req.fps : 24.0)))
                        : std::atoi(where.c_str());
        req.pins.push_back(pin);
      } else if (a == "--whole") {
        // The --ref before it kept whole: not cut to the clip's length.
        if (req.references.empty()) {
          return usage();
        }
        req.whole.push_back(req.references.back());
      } else if (a == "--latents-only") {
        // The --ref before it, a RefMod, given to the video model alone.
        if (req.references.empty()) {
          return usage();
        }
        req.latents_only.push_back(req.references.back());
      } else if (a == "--control-strength") {
        // The --control before it at this strength (0..2); give one
        // each or none (Custom's then shared between them).
        req.control_strengths.push_back(std::atof(next().c_str()));
      } else if (a == "--tail-seconds") {
        req.tail_seconds = std::atof(next().c_str());
      } else if (a == "--latents") {
        req.continue_latents = true;
      } else if (a == "--through") {
        // Through its end on Ref2VA: its last 22 frames redone, the
        // references read beside them (FL2VA, chosen, always is).
        req.continue_through = true;
      } else if (a == "--clean") {
        // Through its end from its kept latents, the guide cleaned.
        req.continue_latents = true;
        req.clean_guide = true;
      } else if (a == "--keep-latents") {
        req.keep_latents = true;
      } else if (a == "--tp") {
        // One rank of a DiT split with another Mac (DESIGN §11c), as
        // JSON: {"rank", "ranks", "heads", "ffn", "params": {"role",
        // "links", "interfaces", "key", "wait_ms"}}.
        req.tensor_parallel = Json::parse(next(), nullptr, false);
        if (!req.tensor_parallel.is_object()) {
          std::fprintf(stderr, "--tp takes a JSON object\n");
          return usage();
        }
      } else if (a == "--song-sound") {
        req.reference_sound = true;
      } else if (a == "--regenerate") {
        req.regenerate = true;
      } else if (a == "--no-regenerate") {
        req.regenerate = false;
      } else if (a == "--no-preview") {
        req.preview = false;
      } else if (a == "--attention") {
        // An ATTENTION MAP as JSON (assist/attention-map.h): groups of
        // the clip's frames and a map over them.
        req.video_attention = Json::parse(next(), nullptr, false);
        if (!req.video_attention.is_object()) {
          return usage();
        }
      } else if (a == "--chunks") {
        chunks = std::atoi(next().c_str());
      } else if (a == "--chunk-guide") {
        chunk_guide = std::atoi(next().c_str());
      } else if (a == "--chunk-opening") {
        chunk_opening = std::atoi(next().c_str());
      } else if (a == "--pins-follow") {
        pins_follow = true;
      } else {
        return usage();
      }
    }
    if (seconds > 0 && req.frames <= 0) {
      req.frames = static_cast<int>(
          seconds * (req.fps > 0 ? req.fps : 24.0) + 0.5);
    }
    // A PSEUDO MULTI-SEGMENT: the clip in `chunks` near-equal chunks in
    // one pass, each pair sharing `chunk_guide` frames both ways.
    if (chunks >= 2) {
      req.video_attention = assist::attention_preset(
          req.frames > 0 ? req.frames : 124, chunks, chunk_guide,
          chunk_opening);
    }
    if (pins_follow && req.video_attention.is_object()) {
      req.video_attention["pins"] = "chunk";
    }
    if (repeat == 1) {
      auto j = c.generate_video(req);
      if (!j.ok()) {
        return fail(j.error());
      }
      return named(c, follow(c, *j));
    }
    for (int run = 1; run <= repeat; ++run) {
      auto j = c.generate_video(req);
      if (!j.ok()) {
        return fail(j.error());
      }
      std::string made;
      if (const int rc = follow(c, *j, &made); rc != 0) {
        return rc;
      }
      std::string line;
      if (const auto aid = AssetId::parse(made)) {
        if (auto v = c.project(*pid)->version(*aid); v.ok()) {
          line = std::format("{:.2f} s", jget(v->timing, "seconds", 0.0));
          for (const auto& ph : jget(v->timing, "sequence",
                                     Json::array())) {
            if (ph.is_array() && ph.size() == 2) {
              line += std::format(" · {} {:.2f}", ph[0].get<std::string>(),
                                  ph[1].get<double>());
            }
          }
        }
      }
      std::fprintf(stderr, "  run %d of %d: %s\n", run, repeat,
                   line.c_str());
    }
    return 0;
  }
  if (cmd == "audio") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    GenerateAudioRequest req;
    req.run_on = run_on;
    req.project = *pid;
    if (auto st = prompt_arg(c, *pid, args[1], &req.prompt,
                             &req.prompt_asset);
        !st.ok()) {
      return fail(st.error());
    }
    auto read_text = [](const std::string& path) -> Result<std::string> {
      std::ifstream in(path, std::ios::binary);
      if (!in) {
        return make_error(Code::Io, std::format("cannot read {}", path));
      }
      std::ostringstream ss;
      ss << in.rdbuf();
      return ss.str();
    };
    for (std::size_t i = 2; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--model") {
        req.model = next();
      } else if (a == "--lyrics" || a == "--score") {
        auto t = read_text(next());
        if (!t.ok()) {
          return fail(t.error());
        }
        (a == "--lyrics" ? req.lyrics : req.score) = *t;
      } else if (a == "--plan") {
        req.plan = next();
      } else if (a == "--max-seconds") {
        req.max_seconds = std::atof(next().c_str());
      } else if (a == "--steps") {
        req.steps = std::atoi(next().c_str());
      } else if (a == "--speed") {
        req.preference = "speed";
      } else if (a == "--quality") {
        req.preference = "quality";
      } else if (a == "--seed") {
        req.seed = std::atoll(next().c_str());
      } else if (a == "--prompt-name") {
        req.prompt_name = next();
      } else if (a == "--tune") {
        req.tuning.update(tune_spec(next()));
      } else if (a == "--vae") {
        lora_arg(req.tuning, a, next());
      } else if (a == "--voice" || a == "--ref") {
        // A voice to speak in (MOSS-TTS clones it): a sound, or a clip.
        // Drama 3's speakers, each --voice the next.
        auto r = reference_asset(c, *pid, next(), project::Placement::Auto);
        if (!r.ok()) {
          return fail(r.error());
        }
        req.row.push_back(*r);
        if (a == "--voice") {
          if (!req.voice) {
            req.voice = *r;
          }
          req.voices.push_back(*r);
        }
      } else if (a == "--voice-text") {
        // The words the latest --voice says (Drama 3): none, heard.
        if (req.voices.empty()) {
          return usage();
        }
        req.voice_texts.resize(req.voices.size());
        req.voice_texts.back() = next();
      } else if (a == "--seconds") {
        req.seconds = std::atof(next().c_str());
      } else {
        return usage();
      }
    }
    auto j = c.generate_audio(req);
    if (!j.ok()) {
      return fail(j.error());
    }
    return named(c, follow(c, *j));
  }
  if (cmd == "program") {
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    ProceduralRequest req;
    req.project = *pid;
    if (auto id = AssetId::parse(args[1])) {
      req.program = *id;
    } else {
      std::ifstream in(args[1], std::ios::binary);
      if (!in) {
        return fail(make_error(Code::Io,
                               std::format("cannot read {}", args[1])));
      }
      std::ostringstream ss;
      ss << in.rdbuf();
      req.code = ss.str();
      req.name = fs::path(args[1]).stem().string();
    }
    for (std::size_t i = 2; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--size") {
        std::sscanf(next().c_str(), "%dx%d", &req.width, &req.height);
      } else if (a == "--seconds") {
        req.seconds = std::atof(next().c_str());
      } else if (a == "--fps") {
        req.fps = std::atof(next().c_str());
      } else if (a == "--seed") {
        req.seed = std::strtoull(next().c_str(), nullptr, 10);
      } else if (a == "--name") {
        req.name = next();
      } else if (a == "--asset") {
        // What it reads: an asset, or a file imported first.
        auto r = reference_asset(c, *pid, next());
        if (!r.ok()) {
          return fail(r.error());
        }
        req.assets.push_back(*r);
      } else if (a == "--scene") {
        req.scene = true;
      } else {
        return usage();
      }
    }
    auto started = c.render_procedural(req);
    if (!started.ok()) {
      return fail(started.error());
    }
    std::printf("program %s, drawn as %s\n",
                started->program.str().c_str(),
                started->asset.str().c_str());
    for (;;) {
      Event ev;
      if (!c.events().wait(ev, 1000) || ev.job != started->job) {
        continue;
      }
      if (ev.kind == "job.progress") {
        const int done = jget(ev.data, "step", 0);
        const int of = jget(ev.data, "steps", 0);
        if (done == of || done % 24 == 0) {
          std::fprintf(stderr, "  drawing %d/%d\n", done, of);
        }
        continue;
      }
      if (ev.kind != "job.finished" && ev.kind != "job.failed" &&
          ev.kind != "job.cancelled") {
        continue;
      }
      for (const auto& l : jget(ev.data, "log", Json::array())) {
        media::ProgramLog pl;
        pl.level = jget<std::string>(l, "level", "");
        pl.text = jget<std::string>(l, "text", "");
        pl.source = jget<std::string>(l, "source", "");
        pl.line = jget(l, "line", 0);
        pl.column = jget(l, "column", 0);
        std::printf("%s\n", media::to_text(pl).c_str());
      }
      if (ev.kind != "job.finished") {
        std::fprintf(stderr, "not drawn: %s\n",
                     jget<std::string>(ev.data, "message", "").c_str());
        return 1;
      }
      std::printf("drawn: %s (%d errors)\n", started->asset.str().c_str(),
                  jget(ev.data, "errors", 0));
      if (const Json sc = jget(ev.data, "scene", Json()); sc.is_object()) {
        std::printf("a 3-D composition: %s\n", to_text(sc).c_str());
      }
      return 0;
    }
  }
  if (cmd == "export") {
    if (!args.empty() && args[0] == "--formats") {
      for (const auto& f : engine::export_formats()) {
        std::printf("  %-12s .%-4s %-7s %s\n", std::string(f.name).c_str(),
                    std::string(f.extension).c_str(),
                    f.sound ? "sound" : f.video ? "video" : "picture",
                    std::string(f.description).c_str());
      }
      return 0;
    }
    if (args.size() < 2) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return fail(pid.error());
    }
    // 3-D (DESIGN §6c): a scene, a mesh or a cloud as GLB or PLY.
    {
      std::string fmt, outp;
      std::int64_t frame = -1;
      for (std::size_t i = 2; i + 1 < args.size(); ++i) {
        if (args[i] == "--format") { fmt = args[i + 1]; }
        if (args[i] == "-o" || args[i] == "--output") { outp = args[i + 1]; }
        if (args[i] == "--frame") { frame = std::atoll(args[i + 1].c_str()); }
      }
      if ((fmt == "glb" || fmt == "ply") && !outp.empty()) {
        const auto sid = AssetId::parse(args[1]);
        if (!sid) {
          return usage();
        }
        auto r = c.export_scene(*pid, *sid, fs::absolute(outp), fmt, frame);
        if (!r.ok()) {
          return fail(r.error());
        }
        std::printf("saved %s  %s\n", outp.c_str(), to_text(*r).c_str());
        return 0;
      }
    }
    // A RefMod (DESIGN §4s): its .safetensors, as it is.
    if (const auto rid = AssetId::parse(args[1])) {
      for (std::size_t i = 2; i + 1 < args.size(); ++i) {
        if (args[i] == "-o" || args[i] == "--output") {
          if (auto st = c.save_refmod(*pid, *rid, fs::absolute(args[i + 1]));
              st.ok()) {
            std::printf("saved %s\n", args[i + 1].c_str());
            return 0;
          }
        }
      }
    }
    ExportRequest req;
    req.project = *pid;
    for (std::size_t i = 2; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--format") {
        req.format = next();
      } else if (a == "-o" || a == "--output") {
        req.destination = fs::absolute(next());
      } else if (a == "--quality") {
        req.quality = std::atoi(next().c_str());
      } else if (a == "--bitrate" || a == "--max-bitrate") {
        // Bits per second: "20M", "800k", "2500000".
        const std::string v = next();
        double n = std::atof(v.c_str());
        if (!v.empty() && (v.back() == 'M' || v.back() == 'm')) n *= 1e6;
        if (!v.empty() && (v.back() == 'k' || v.back() == 'K')) n *= 1e3;
        (a == "--bitrate" ? req.video.bitrate : req.video.max_bitrate) =
            static_cast<std::int64_t>(std::llround(n));
      } else if (a == "--video-quality") {
        req.video.quality = std::atof(next().c_str());
      } else if (a == "--keyframes") {
        req.video.keyframe_seconds = std::atof(next().c_str());
      } else if (a == "--b-frames") {
        req.video.b_frames = next() == "on" ? 1 : 0;
      } else if (a == "--profile") {
        req.video.profile = next();
      } else if (a == "--level") {
        req.video.level = next();
      } else if (a == "--entropy") {
        req.video.entropy = next();
      } else if (a == "--prores") {
        req.video.prores = next();
      } else if (a == "--prompt-and-seed") {
        req.prompt_and_seed = true;
      }
    }
    if (req.format.empty() || req.destination.empty()) {
      return usage();
    }
    auto asset = reference_asset(c, *pid, args[1], project::Placement::Auto);
    if (!asset.ok()) {
      return fail(asset.error());
    }
    req.asset = *asset;
    if (req.prompt_and_seed) {
      // Said before the export runs: what it writes, or that it is none.
      if (auto m = c.made_from(*pid, req.asset)) {
        std::printf("prompt and seed: %s\n",
                    m->seed ? std::format("seed {}", *m->seed).c_str()
                            : "no seed");
      } else {
        std::printf("prompt and seed: none -- not one generation shown\n");
      }
    }
    auto j = c.export_asset(req);
    if (!j.ok()) {
      return fail(j.error());
    }
    return follow(c, *j);
  }
  if (cmd == "enhance") {
    if (args.empty()) {
      return usage();
    }
    EnhancePromptRequest req;
    req.prompt = args[0];
    // The suggestion each time it grows (assist.partial), as the app
    // shows it while the assistant writes.
    bool partial = false;
    bool speed = false;   // --speed: its prefill and decode
    bool show_images = false;
    int repeat = 1;
    // Pictures need the project they are imported into: find it first.
    for (std::size_t i = 1; i + 1 < args.size(); ++i) {
      if (args[i] == "--project") {
        auto pid = open_or_fail(c, args[i + 1]);
        if (!pid.ok()) {
          return fail(pid.error());
        }
        req.project = *pid;
      }
    }
    for (std::size_t i = 1; i < args.size(); ++i) {
      const std::string& a = args[i];
      auto next = [&]() -> std::string {
        return i + 1 < args.size() ? args[++i] : std::string();
      };
      if (a == "--video") {
        req.target = "video";
      } else if (a == "--audio") {
        req.target = "audio";
      } else if (a == "--model") {
        req.model = next();
      } else if (a == "--mode") {
        req.mode = next();
      } else if (a == "--size") {
        req.size = next();
      } else if (a == "--seconds") {
        req.seconds = std::atof(next().c_str());
      } else if (a == "--frames") {
        req.frames = std::atoi(next().c_str());
      } else if (a == "--song-sound") {
        req.reference_sound = true;
      } else if (a == "--whole") {
        // The --ref before it read whole, as `video --whole` reads it.
        if (!req.references.empty()) {
          req.whole.push_back(req.references.back());
        }
      } else if (a == "--lang") {
        // Written in "en" | "zh", for a model that reads both.
        req.language = next();
      } else if (a == "--form") {
        // Ideogram 4.6: "json" | "plain".
        req.format = next();
      } else if (a == "--images") {
        // The pictures the helper is shown, listed (a clip's frames).
        show_images = true;
      } else if (a == "--partial") {
        partial = true;
      } else if (a == "--speed") {
        speed = true;
      } else if (a == "--no-mtp") {
        // The plain decode, to compare with the MTP head's.
        c.set_assistant_mtp(false);
      } else if (a == "--assistant") {
        // Another catalog assistant than the tier's pick.
        c.set_assistant(next());
      } else if (a == "--repeat") {
        // Asked again in this process: the second time is the helper
        // kept loaded (its keep_loaded), as the app asks it.
        repeat = std::max(1, std::atoi(next().c_str()));
      } else if (a == "--project") {
        next();
      } else if (a == "--ref" || a == "--base" || a == "--first" ||
                 a == "--last" || a == "--continue") {
        if (!req.project) {
          return fail(make_error(Code::InvalidArgument,
                                 a + " needs --project <project.valtz>"));
        }
        auto r = reference_asset(c, *req.project, next());
        if (!r.ok()) {
          return fail(r.error());
        }
        if (a == "--base" || a == "--first") {
          req.base = *r;
        } else if (a == "--last") {
          req.last = *r;
        } else if (a == "--continue") {
          req.continue_from = *r;
          req.references.push_back(*r);
        } else {
          req.references.push_back(*r);
        }
      }
    }
    // A song or a clip is written for the model that makes it: Auto's,
    // unless named -- a clip from references, Auto's Ref2VA.
    if (req.target != "image" && req.model.empty()) {
      req.model = "auto";
    }
    if (show_images) {
      // What the helper would be sent: the task, then each picture.
      auto b = c.enhance_brief(req);
      if (!b.ok()) {
        return fail(b.error());
      }
      std::cout << b->task << "\n\n";
      for (std::size_t i = 0; i < b->pictures.size(); ++i) {
        std::cout << "image " << i + 1 << ": "
                  << b->pictures[i].string() << "\n";
      }
      return 0;
    }
    int rc = 0;
    for (int run = 1; run <= repeat; ++run) {
      const auto t0 = std::chrono::steady_clock::now();
      double first = -1;
      const auto since = [&] {
        return std::chrono::duration<double>(
                   std::chrono::steady_clock::now() - t0)
            .count();
      };
      auto j = c.enhance_prompt(req);
      if (!j.ok()) {
        return fail(j.error());
      }
      for (bool done = false; !done;) {
        Event ev;
        if (!c.events().wait(ev, 1000) || ev.job != *j) {
          continue;
        }
        if (ev.kind == "job.text") {
          if (first < 0) {
            first = since();
          }
          std::cerr << jget<std::string>(ev.data, "text", "");
          continue;
        }
        if (ev.kind == "assist.partial" && !partial) {
          continue;
        }
        std::cout << "\n" << ev.to_json() << "\n";
        if (speed && ev.kind == "assist.enhanced") {
          std::fprintf(stderr, "  · speed: %s\n",
                       turn_speed_line(jget(ev.data, "stats",
                                            Json::object())).c_str());
        }
        if (ev.kind == "job.failed") {
          rc = 1;
        }
        done = ev.kind == "job.finished" || ev.kind == "job.failed" ||
               ev.kind == "job.cancelled";
      }
      if (repeat > 1) {
        std::fprintf(stderr, "\nrun %d: first text after %.1f s, done "
                             "after %.1f s\n", run, first, since());
      }
    }
    return rc;
  }
  if (cmd == "intent") {
    if (args.empty()) {
      return usage();
    }
    std::vector<assist::Attachment> atts;
    for (std::size_t i = 1; i + 1 < args.size(); i += 2) {
      if (args[i] == "--image") {
        atts.push_back({"image", args[i + 1], ""});
      }
    }
    auto j = c.detect_intent(args[0], atts);
    if (!j.ok()) {
      return fail(j.error());
    }
    // The heuristic answer is posted synchronously.
    Event ev;
    while (c.events().wait(ev, 100)) {
      if (ev.job == *j) {
        std::cout << ev.to_json() << "\n";
        break;
      }
    }
    const auto* a = c.assistant_model();
    if (!a) {
      return 0;
    }
    return follow(c, *j);
  }
  if (cmd == "output") {
    // output <proj> [color=rec2020] [fps=30|30000/1001] [channels=1|2]
    // [rate=44100] [intermediate=prores4444]: the project's output
    // (DESIGN §6b), shown -- or set.
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    auto o = c.project_output(*pid);
    if (!o.ok()) {
      return fail(o.error());
    }
    project::OutputSettings want = *o;
    for (std::size_t i = 1; i < args.size(); ++i) {
      const auto eq = args[i].find('=');
      if (eq == std::string::npos) {
        return usage();
      }
      const std::string k = args[i].substr(0, eq);
      const std::string v = args[i].substr(eq + 1);
      if (k == "color") {
        want.color = v;
      } else if (k == "fps") {
        const auto slash = v.find('/');
        want.fps = slash == std::string::npos
                       ? Rational(std::atoll(v.c_str()), 1)
                       : Rational(std::atoll(v.substr(0, slash).c_str()),
                                  std::atoll(v.substr(slash + 1).c_str()));
      } else if (k == "channels") {
        want.channels = std::atoi(v.c_str());
      } else if (k == "rate") {
        want.sample_rate = std::atoi(v.c_str());
      } else if (k == "intermediate") {
        want.intermediate = v;
      } else {
        return usage();
      }
    }
    if (!(want == *o)) {
      if (auto st = c.set_project_output(*pid, want); !st.ok()) {
        return fail(st.error());
      }
    }
    std::printf("%s\n", to_text(Json(want)).c_str());
    return 0;
  }
  if (cmd == "camera") {
    // camera --sources | camera <proj> [--still | --seconds s]
    // [--camera id]: a still (the default) or a clip taken with a camera,
    // a flat asset of the project (DESIGN §7b).
    const Json src = c.camera_sources();
    if (!args.empty() && args[0] == "--sources") {
      for (const auto& s : jget(src, "cameras", Json::array())) {
        std::printf("  %s%s  %s\n", jget<std::string>(s, "name", "").c_str(),
                    jget(s, "preferred", false) ? " (default)" : "",
                    jget<std::string>(s, "id", "").c_str());
      }
      std::printf("  camera permission: %s\n",
                  jget<std::string>(src, "camera", "").c_str());
      return 0;
    }
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    std::string camera;
    double seconds = 0;
    for (std::size_t i = 1; i < args.size(); ++i) {
      if (args[i] == "--camera" && i + 1 < args.size()) {
        camera = args[++i];
      } else if (args[i] == "--seconds" && i + 1 < args.size()) {
        seconds = std::atof(args[++i].c_str());
      }
    }
    if (jget<std::string>(src, "camera", "") == "undetermined") {
      media::request_camera_access();
    }
    if (auto st = c.start_camera(*pid, camera, seconds > 0); !st.ok()) {
      return fail(st.error());
    }
    // Its first frames, and a moment for its exposure to settle.
    for (int i = 0; i < 100 && jget(c.camera_state(), "frames", 0) < 15;
         ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    Result<AssetId> made = make_error(Code::InvalidArgument, "");
    if (seconds > 0) {
      if (auto st = c.camera_record(); !st.ok()) {
        return fail(st.error());
      }
      for (double t = 0; t < seconds; t += 0.25) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        std::fprintf(stderr, "\r  recording %.1f s",
                     jget(c.camera_state(), "seconds", 0.0));
      }
      std::fprintf(stderr, "\n");
      made = c.camera_stop_recording();
    } else {
      made = c.camera_snap();
    }
    (void)c.stop_camera();
    if (!made.ok()) {
      return fail(made.error());
    }
    std::printf("%s %s\n", seconds > 0 ? "recorded" : "took",
                made->str().c_str());
    return 0;
  }
  if (cmd == "record") {
    // record --sources | record <proj> [<sound-comp>] [--source id]
    // [--seconds s]: a microphone or the system's audio, into the
    // composition -- or, with none, the asset list (DESIGN §7b).
    // record --input-volume <source> <0...1>: a microphone's own input
    // volume, as System Settings sets it.
    if (!args.empty() && args[0] == "--input-volume") {
      if (args.size() < 3) {
        return usage();
      }
      const Status st = c.set_input_volume(args[1], std::stod(args[2]));
      if (!st.ok()) {
        return fail(st.error());
      }
      args = {"--sources"};
    }
    const Json src = c.capture_sources();
    if (!args.empty() && args[0] == "--sources") {
      for (const auto& s : jget(src, "sources", Json::array())) {
        const Json v = jget(s, "input_volume", Json());
        std::printf("  %-9s %s%s  %s%s\n",
                    jget<std::string>(s, "kind", "").c_str(),
                    jget<std::string>(s, "name", "").c_str(),
                    jget(s, "preferred", false) ? " (default)" : "",
                    jget<std::string>(s, "id", "").c_str(),
                    v.is_number() ? std::format("  input volume {:.0f}%",
                                                v.get<double>() * 100)
                                        .c_str()
                                  : "");
      }
      std::printf("  microphone permission: %s\n",
                  jget<std::string>(src, "microphone", "").c_str());
      return 0;
    }
    if (args.empty()) {
      return usage();
    }
    auto pid = open_or_fail(c, args[0]);
    if (!pid.ok()) {
      return usage();
    }
    std::optional<AssetId> aid;
    std::size_t first = 1;
    if (args.size() > 1 && args[1].rfind("--", 0) != 0) {
      aid = AssetId::parse(args[1]);
      if (!aid) {
        return usage();
      }
      first = 2;
    }
    std::string source;
    double seconds = 5;
    // A VOICE-OVER onto the composition, from its frame; the picture as
    // if started `cue` seconds in (its head trimmed by as much).
    std::optional<std::int64_t> voice_at;
    std::optional<double> cue_after;
    for (std::size_t i = first; i + 1 < args.size(); ++i) {
      if (args[i] == "--source") {
        source = args[++i];
      } else if (args[i] == "--seconds") {
        seconds = std::atof(args[++i].c_str());
      } else if (args[i] == "--voice-over") {
        voice_at = std::atoll(args[++i].c_str());
      } else if (args[i] == "--cue-after") {
        cue_after = std::atof(args[++i].c_str());
      }
    }
    if (source.empty()) {
      // The default microphone.
      for (const auto& s : jget(src, "sources", Json::array())) {
        if (source.empty() && jget<std::string>(s, "kind", "") ==
                                  "microphone") {
          source = jget<std::string>(s, "id", "");
        }
      }
    }
    if (auto st = c.start_capture(*pid, aid, source, voice_at); !st.ok()) {
      return fail(st.error());
    }
    // The host clock's seconds (mach_absolute_time's, as
    // CACurrentMediaTime counts them).
    const auto host_now = [] {
      return static_cast<double>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW))
             / 1e9;
    };
    bool cued = false;
    for (double t = 0; t < seconds; t += 0.25) {
      if (voice_at && cue_after && !cued && t >= *cue_after) {
        cued = c.cue_capture(host_now()).ok();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      const Json s = c.capture_state();
      std::fprintf(stderr, "\r  recording %.1f s  level %-20s",
                   jget(s, "seconds", 0.0),
                   std::string(static_cast<std::size_t>(
                                   20 * jget(s, "level", 0.0)), '#')
                       .c_str());
    }
    std::fprintf(stderr, "\n");
    auto made = c.stop_capture();
    if (!made.ok()) {
      return fail(made.error());
    }
    std::printf("recorded %s\n", made->str().c_str());
    return 0;
  }
  if (cmd == "quantize") {
    if (args.empty()) {
      return usage();
    }
    auto j = c.quantize_model(args[0]);
    if (!j.ok()) {
      return fail(j.error());
    }
    return follow(c, *j);
  }
  if (cmd == "trained") {
    // The trainer's runs (DESIGN §8c); `trained rm <name>` deletes one.
    if (args.size() == 2 && args[0] == "end") {
      // The trainer's Stop: its resume state deleted, its adapter kept.
      if (Status st = c.finish_trained(args[1]); !st.ok()) {
        return fail(st.error());
      }
      std::printf("%s ended\n", args[1].c_str());
      return 0;
    }
    if (args.size() == 2 && args[0] == "rm") {
      if (Status st = c.remove_trained(args[1]); !st.ok()) {
        return fail(st.error());
      }
      std::printf("%s deleted\n", args[1].c_str());
      return 0;
    }
    for (const auto& r : c.trained_loras()) {
      std::printf("%s  %s  trigger \"%s\"  %zu pictures  %zu checkpoints  "
                  "%zu previews%s%s\n  %s\n",
                  jget<std::string>(r, "name", "").c_str(),
                  jget<std::string>(r, "model", "").c_str(),
                  jget<std::string>(r, "trigger", "").c_str(),
                  jget(r, "items", Json::array()).size(),
                  jget(r, "checkpoints", Json::array()).size(),
                  jget(r, "previews", Json::array()).size(),
                  jget(r, "resumable", false) ? "  resumable" : "",
                  jget<std::string>(r, "job", "").empty() ? ""
                                                          : "  TRAINING",
                  jget<std::string>(r, "adapter", "").empty()
                      ? jget<std::string>(r, "folder", "").c_str()
                      : jget<std::string>(r, "adapter", "").c_str());
    }
    return 0;
  }
  if (cmd == "train-caption") {
    // The trainer's auto captions (DESIGN §8c): train-caption
    // <picture|clip|folder>... --trigger T --meaning "what T is"
    // [--write]: each sample shown to the agent's model (else the micro
    // agent, else the helper where it sees), its caption printed --
    // --write puts it in a .txt beside the sample where it has none.
    std::string trigger = "ohwx", meaning;
    bool write = false;
    std::vector<fs::path> files;
    for (std::size_t i = 0; i < args.size(); ++i) {
      const std::string& a = args[i];
      if (a == "--trigger" && i + 1 < args.size()) {
        trigger = args[++i];
      } else if (a == "--meaning" && i + 1 < args.size()) {
        meaning = args[++i];
      } else if (a == "--write") {
        write = true;
      } else if (fs::is_directory(a)) {
        std::vector<fs::path> in;
        for (const auto& e : fs::recursive_directory_iterator(a)) {
          const auto x = e.path().extension().string();
          if (e.is_regular_file() &&
              std::string_view(".png.jpg.jpeg.webp.bmp.tif.tiff.mp4.mov"
                               ".mkv.webm.avi.m4v")
                      .find(x.empty() ? "?" : x) != std::string_view::npos &&
              e.path().parent_path().filename() != "references") {
            in.push_back(e.path());
          }
        }
        std::ranges::sort(in);
        files.insert(files.end(), in.begin(), in.end());
      } else {
        files.emplace_back(a);
      }
    }
    if (files.empty()) {
      return usage();
    }
    for (const auto& f : files) {
      fs::path side = f;
      side.replace_extension(".txt");
      if (write && fs::exists(side)) {
        std::printf("%s: has a caption\n", f.filename().c_str());
        continue;
      }
      const auto t0 = std::chrono::steady_clock::now();
      auto r = c.caption_training_sample(f, trigger, meaning);
      const double sec = std::chrono::duration<double>(
          std::chrono::steady_clock::now() - t0).count();
      if (!r.ok()) {
        std::printf("%s: %s\n", f.filename().c_str(),
                    r.error().message.c_str());
        continue;
      }
      const std::string cap = jget<std::string>(*r, "caption", "");
      std::printf("%s (%s, %.1f s): %s\n", f.filename().c_str(),
                  jget<std::string>(*r, "model", "").c_str(), sec,
                  cap.c_str());
      if (write) {
        std::ofstream(side, std::ios::binary) << cap << "\n";
      }
    }
    return 0;
  }
  if (cmd == "train") {
    // A LoRA trained (DESIGN §8c): train <model> <picture|folder>...
    // --name N [--trigger T] [--steps N] [--epochs N] [--rank N]
    // [--resolution 512,768] [--lr X] [--optimizer O] [--schedule S]
    // [--repeats N] [--batch N] [--seed N] [--save-every N]
    // [--preview <prompt>]... [--template T] [--flip] [--i8]
    // [--frames 39] [--windows 2] [--no-sound] [--tasks t2va=1,i2va=1]
    // [--loraplus 16] [--audio-weight X]  (MiniMax H3's clips: a sample's
    // references its .refs, a file a line)
    // [--save-after s] [--preview-after s] [--stop-after s]
    // [--parallel auto|data|tensor|none]  (with --fleet and a paired Mac:
    // each Mac its share of every step's samples, or of the DiT)
    if (args.empty()) {
      return usage();
    }
    Json req = {{"model", args[0]}, {"items", Json::array()},
                {"dataset", Json::object()}, {"optimizer", Json::object()},
                {"train", Json::object()}};
    double save_after = -1, preview_after = -1, stop_after = -1;
    Json previews = Json::array();
    for (std::size_t i = 1; i < args.size(); ++i) {
      const std::string& a = args[i];
      const bool v = i + 1 < args.size();
      const auto num = [&] { return std::strtod(args[++i].c_str(), nullptr); };
      if (a == "--name" && v) {
        req["name"] = args[++i];
      } else if (a == "--trigger" && v) {
        req["dataset"]["trigger_word"] = args[++i];
      } else if (a == "--template" && v) {
        req["dataset"]["caption_template"] = args[++i];
      } else if (a == "--resolution" && v) {
        Json r = Json::array();
        for (const auto part : std::views::split(args[++i], ',')) {
          r.push_back(std::atoi(std::string(part.begin(), part.end())
                                    .c_str()));
        }
        req["dataset"]["resolution"] = r;
      } else if (a == "--preview" && v) {
        previews.push_back(args[++i]);
      } else if (a == "--flip") {
        req["dataset"]["flip"] = "random";
      } else if (a == "--frames" && v) {
        req["dataset"]["frames"] = Json::array({static_cast<int>(num())});
      } else if (a == "--windows" && v) {
        req["dataset"]["windows"] = static_cast<int>(num());
      } else if (a == "--no-sound") {
        req["dataset"]["audio"] = "none";
      } else if (a == "--tasks" && v) {
        Json mix = Json::object();
        for (const auto part : std::views::split(args[++i], ',')) {
          const std::string kv(part.begin(), part.end());
          const auto eq = kv.find('=');
          mix[kv.substr(0, eq)] =
              eq == std::string::npos ? 1.0
                                      : std::strtod(kv.c_str() + eq + 1,
                                                    nullptr);
        }
        req["dataset"]["task_mix"] = mix;
      } else if (a == "--loraplus" && v) {
        req["optimizer"]["loraplus_lr_ratio"] = num();
      } else if (a == "--audio-weight" && v) {
        req["train"]["audio_loss_weight"] = num();
      } else if (a == "--steps" && v) {
        req["train"]["steps"] = static_cast<int>(num());
      } else if (a == "--epochs" && v) {
        req["train"]["epochs"] = static_cast<int>(num());
      } else if (a == "--rank" && v) {
        req["train"]["rank"] = static_cast<int>(num());
      } else if (a == "--batch" && v) {
        req["train"]["batch_size"] = static_cast<int>(num());
      } else if (a == "--seed" && v) {
        req["train"]["seed"] = static_cast<int>(num());
      } else if (a == "--save-every" && v) {
        req["train"]["save_every"] = static_cast<int>(num());
        req["train"]["preview_every"] = req["train"]["save_every"];
      } else if (a == "--i8") {
        req["train"]["i8_gemm"] = true;
      } else if (a == "--lr" && v) {
        req["optimizer"]["learning_rate"] = num();
      } else if (a == "--optimizer" && v) {
        req["optimizer"]["optimizer"] = args[++i];
      } else if (a == "--schedule" && v) {
        req["optimizer"]["lr_schedule"] = args[++i];
      } else if (a == "--repeats" && v) {
        req["repeats"] = static_cast<int>(num());
      } else if (a == "--save-after" && v) {
        save_after = num();
      } else if (a == "--preview-after" && v) {
        preview_after = num();
      } else if (a == "--stop-after" && v) {
        stop_after = num();
      } else if (a == "--parallel" && v) {
        req["parallel"] = args[++i];
      } else {
        req["items"].push_back(a);
      }
    }
    if (!previews.empty()) {
      req["dataset"]["preview_prompts"] = previews;
    }
    auto j = c.train_lora(req);
    if (!j.ok()) {
      return fail(j.error());
    }
    const JobId job = *j;
    const auto t0 = std::chrono::steady_clock::now();
    const auto since = [&] {
      return std::chrono::duration<double>(
          std::chrono::steady_clock::now() - t0).count();
    };
    std::string phase;
    for (;;) {
      if (save_after >= 0 && since() >= save_after) {
        save_after = -1;
        auto r = c.train_command(job, "save", Json::object());
        std::fprintf(stderr, "  save now: %s\n",
                     r.ok() ? to_text(*r).c_str()
                            : r.error().message.c_str());
      }
      if (preview_after >= 0 && since() >= preview_after) {
        preview_after = -1;
        auto r = c.train_command(job, "preview", {{"prompt", 0}});
        std::fprintf(stderr, "  preview now: %s\n",
                     r.ok() ? to_text(*r).c_str()
                            : r.error().message.c_str());
      }
      if (stop_after >= 0 && since() >= stop_after) {
        stop_after = -1;
        std::fprintf(stderr, "  stopping\n");
        (void)c.cancel(job);
      }
      Event ev;
      if (!c.events().wait(ev, 500) || ev.job != job) {
        continue;
      }
      if (ev.kind == "job.progress") {
        const auto now = jget<std::string>(ev.data, "phase", "");
        const Json m = jget(ev.data, "metrics", Json());
        const Json cp = jget(ev.data, "checkpoint", Json());
        if (m.is_object()) {
          const int step = jget(m, "step", 0);
          if (step == 1 || step % 10 == 0) {
            // The status bar's meter as it reads now (vpipe's tally).
            const Json st = c.machine_status();
            std::fprintf(stderr, "  step %d/%d loss %.4f lr %.2e %.2f s"
                         " %.1f TFLOP/s\n",
                         step, jget(m, "total", 0), jget(m, "loss", 0.0),
                         jget(m, "lr", 0.0), jget(m, "sec", 0.0),
                         jget(st, "gpu_tflops", 0.0) +
                             jget(st, "ane_tflops", 0.0));
          }
        } else if (cp.is_object()) {
          std::fprintf(stderr, "  checkpoint step %d loss %.4f %s\n",
                       jget(cp, "step", 0), jget(cp, "loss", 0.0),
                       jget<std::string>(cp, "path", "").c_str());
        } else if (now != phase || now == "train-encode") {
          if (now != phase || jget(ev.data, "done", 0) % 8 == 0) {
            std::fprintf(stderr, "  %s %d/%d %s\n", now.c_str(),
                         jget(ev.data, "done", 0), jget(ev.data, "total", 0),
                         jget<std::string>(ev.data, "detail", "").c_str());
          }
        }
        phase = now;
      } else if (ev.kind == "job.finished") {
        std::printf("%s (%.0f s)\n",
                    jget<std::string>(ev.data, "path", "").c_str(), since());
        return 0;
      } else if (ev.kind == "job.failed") {
        std::fprintf(stderr, "failed: %s\n",
                     jget<std::string>(ev.data, "message", "").c_str());
        return 1;
      } else if (ev.kind == "job.cancelled") {
        std::printf("stopped after %.0f s: its state kept, `train` again "
                    "with the same name resumes it\n", since());
        return 0;
      }
    }
  }
  if (cmd == "compress") {
    int bits = 0;
    bool keep_original = false;
    std::string use;
    std::string keep;
    for (std::size_t i = 0; i < args.size();) {
      const bool value = i + 1 < args.size();
      if (args[i] == "--keep-original") {
        keep_original = true;
      } else if (value && (args[i] == "--bits" || args[i] == "--use" ||
                           args[i] == "--keep")) {
        if (args[i] == "--bits") {
          bits = std::atoi(args[i + 1].c_str());
        } else {
          (args[i] == "--use" ? use : keep) = args[i + 1];
        }
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
      } else {
        ++i;
        continue;
      }
      args.erase(args.begin() + static_cast<std::ptrdiff_t>(i));
    }
    const auto which = [](const std::string& w) {
      return w == "compressed" ? 1 : w == "original" ? 0 : -1;
    };
    if (!args.empty() && (!use.empty() || !keep.empty())) {
      const int w = which(use.empty() ? keep : use);
      if (w < 0) {
        return usage();
      }
      if (!use.empty()) {
        if (auto st = c.use_compressed(args[0], w == 1); !st.ok()) {
          return fail(st.error());
        }
        std::printf("%s: its %s in use\n", args[0].c_str(),
                    w == 1 ? "compressed copy" : "original");
        return 0;
      }
      auto freed = c.keep_compressed(args[0], w == 1);
      if (!freed.ok()) {
        return fail(freed.error());
      }
      std::printf("%s: its %s kept, %.2f GB freed\n", args[0].c_str(),
                  w == 1 ? "compressed copy" : "original",
                  static_cast<double>(*freed) / 1e9);
      return 0;
    }
    if (args.empty() || bits == 0) {
      return usage();
    }
    auto j = c.compress_model(args[0], bits, keep_original);
    if (!j.ok()) {
      return fail(j.error());
    }
    return follow(c, *j);
  }
  if (cmd == "fleet") {
    return fleet_command(c, args);
  }
  if (cmd == "agent") {
    return agent_command(c, args);
  }
  if (cmd == "sources") {
    // Settings › Capabilities' Download From: vpipe's sources, the one
    // chosen -- and a name, chosen for every download after.
    if (!args.empty()) {
      if (Status st = c.set_download_source(args[0]); !st.ok()) {
        return fail(st.error());
      }
    }
    const Json d = c.download_sources();
    const auto chosen = jget<std::string>(d, "chosen", "");
    for (const auto& s : jget(d, "sources", Json::array())) {
      const auto name = jget<std::string>(s, "name", "");
      std::printf("%s %-12s %s%s\n", name == chosen ? "*" : " ",
                  name.c_str(), jget<std::string>(s, "label", "").c_str(),
                  jget(s, "default", false) ? "  (vpipe's default)" : "");
    }
    return 0;
  }
  if (cmd == "versions") {
    // Settings › Capabilities' version pop-up: a line's versions (the
    // lightx2v Turbo LoRAs), the one that runs -- and one chosen
    // (`auto`: the newest here).
    if (args.empty()) {
      for (const auto& e : c.catalog().models()) {
        if (!e.versions.empty()) {
          const Json v = c.model_versions(e.id);
          std::printf("%-32s %s%s\n", e.id.c_str(),
                      jget<std::string>(v, "in_use", "").c_str(),
                      jget<std::string>(v, "chosen", "").empty()
                          ? "  (auto)" : "");
        }
      }
      return 0;
    }
    if (args.size() > 1) {
      if (Status st = c.set_model_version(
              args[0], args[1] == "auto" ? std::string() : args[1]);
          !st.ok()) {
        return fail(st.error());
      }
    }
    const Json v = c.model_versions(args[0]);
    if (v.is_null()) {
      std::fprintf(stderr, "%s has no versions\n", args[0].c_str());
      return 1;
    }
    const auto in_use = jget<std::string>(v, "in_use", "");
    const auto chosen = jget<std::string>(v, "chosen", "");
    for (const auto& x : jget(v, "versions", Json::array())) {
      const auto id = jget<std::string>(x, "model", "");
      std::printf("%s %-6s %-40s %s\n", id == in_use ? "*" : " ",
                  jget<std::string>(x, "version", "").c_str(), id.c_str(),
                  jget<std::string>(x, "state", "").c_str());
    }
    std::printf("chosen: %s\n", chosen.empty() ? "auto (the newest here)"
                                               : chosen.c_str());
    return 0;
  }
  if (cmd == "wired") {
    // Settings › General › Memory: the wired limit -- set, or Automatic.
    if (!args.empty()) {
      std::uint64_t bytes = 0;
      if (args[0] != "auto") {
        char* end = nullptr;
        const double gb = std::strtod(args[0].c_str(), &end);
        if (end == args[0].c_str() || *end != '\0' || gb <= 0) {
          return usage();
        }
        bytes = static_cast<std::uint64_t>(gb * (1ull << 30));
      }
      if (Status st = c.set_wired_limit(bytes); !st.ok()) {
        return fail(st.error());
      }
    }
    const Json w = c.wired_limit();
    auto gb = [](const Json& j, const char* k) {
      return static_cast<double>(jget<std::uint64_t>(j, k, 0)) /
             static_cast<double>(1ull << 30);
    };
    if (jget<std::uint64_t>(w, "chosen", 0) == 0) {
      std::printf("limit     Automatic (%.1f GB here)\n",
                  gb(w, "automatic"));
    } else {
      std::printf("limit     %.1f GB (Automatic: %.1f GB)\n",
                  gb(w, "chosen"), gb(w, "automatic"));
    }
    std::printf("in force  %.1f GB%s\n", gb(w, "in_force"),
                jget(w, "pending", false)
                    ? "  (the lower one waits for the work under way)"
                    : "");
    std::printf("wired     %.1f GB now\n", gb(w, "used"));
    std::printf("range     %.1f-%.1f GB (the most the GPU keeps "
                "resident)\n", gb(w, "min"), gb(w, "max"));
    return 0;
  }
  if (cmd == "names") {
    // Settings › General › Generations' names: set, then shown.
    if (!args.empty()) {
      if (args.size() != 1 || (args[0] != "type" && args[0] != "summary")) {
        return usage();
      }
      if (Status st = c.set_asset_naming({{"generated", args[0]}});
          !st.ok()) {
        return fail(st.error());
      }
    }
    const Json n = c.asset_naming();
    const std::string who = jget<std::string>(n, "summarizer", "");
    if (jget<std::string>(n, "generated", "") == "type") {
      std::printf("names  by type and number (\"Image 3\")\n");
    } else {
      const std::string by =
          who.empty() ? std::string("no micro agent or helper here -- "
                                    "the prompt's words")
                      : std::format("summed up by the {} ({})",
                                    who == "micro" ? "micro agent"
                                                   : "Agentic Helper",
                                    jget<std::string>(n, "model", ""));
      std::printf("names  by summary and number (\"Fox in Snow 2\"): %s\n",
                  by.c_str());
    }
    return 0;
  }
  if (cmd == "repro") {
    // Settings › General › Reproducibility: set, then shown.
    if (!args.empty()) {
      Json changes = Json::object();
      for (const std::string& a : args) {
        const auto eq = a.find('=');
        const std::string k = a.substr(0, eq);
        const std::string v = eq == std::string::npos ? "" : a.substr(eq + 1);
        if (k == "autotune" && (v == "on" || v == "off")) {
          changes["skip_autotune"] = v == "off";
        } else if (k == "ane_split" && (v == "auto" || v == "locked")) {
          changes["lock_ane_split"] = v == "locked";
        } else {
          return usage();
        }
      }
      if (Status st = c.set_reproducibility(changes); !st.ok()) {
        return fail(st.error());
      }
    }
    const Json r = c.reproducibility();
    std::printf("autotune   %s\n",
                jget(r, "skip_autotune", false)
                    ? "off: each kernel the one believed fastest here, "
                      "nothing timed"
                    : "on: kernels chosen by timing as a model loads");
    std::printf("ane split  %s %.2f of the rows (%.2f with the int8 "
                "GEMMs)\n",
                jget(r, "lock_ane_split", false)
                    ? "locked at"
                    : "auto, balanced by timing; locked it would be",
                jget(r, "ane_share", 0.0), jget(r, "ane_share_int8", 0.0));
    return 0;
  }
  if (cmd == "download") {
    // A gated model's token, asked for at the terminal without echo --
    // never an argument, which the shell's history would keep.
    std::string token;
    if (std::erase(args, std::string("--hf-token")) > 0) {
      char buf[512];
      if (!readpassphrase("Hugging Face access token: ", buf, sizeof buf,
                          RPP_REQUIRE_TTY)) {
        return fail(make_error(Code::InvalidArgument,
                               "no terminal to ask for the token on"));
      }
      token = buf;
      std::fill(std::begin(buf), std::end(buf), '\0');
    }
    // Settings › Capabilities' Pause and Cancel (stop_download): s into
    // the download -- paused, what came down kept for the next
    // `download` to go on from; cancelled, deleted -- or, --cancel
    // alone, what a paused one left deleted.
    const bool discard = std::erase(args, std::string("--cancel")) > 0;
    // A download PLANNED (download_plan): what it needs to run, its
    // choices, extras and alternatives -- nothing downloaded.
    const bool plan = std::erase(args, std::string("--plan")) > 0;
    Controller::PlanAsk ask;
    double pause_after = -1;
    double cancel_after = -1;
    std::string from;  // a download source, "" the one chosen
    std::string storage;  // "slow": into the slow models folder
    for (std::size_t i = 0; i + 1 < args.size();) {
      if (args[i] == "--to") {
        storage = args[i + 1];
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
      } else if (args[i] == "--from") {
        from = args[i + 1];
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
      } else if (args[i] == "--choose" || args[i] == "--with") {
        auto& into = args[i] == "--choose" ? ask.choose : ask.with;
        std::string_view list = args[i + 1];
        while (!list.empty()) {
          const auto comma = list.find(',');
          into.emplace_back(list.substr(0, comma));
          list = comma == std::string_view::npos ? std::string_view()
                                                 : list.substr(comma + 1);
        }
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
      } else if (args[i] == "--pause-after" || args[i] == "--cancel-after") {
        (args[i] == "--pause-after" ? pause_after : cancel_after) =
            std::atof(args[i + 1].c_str());
        args.erase(args.begin() + static_cast<std::ptrdiff_t>(i),
                   args.begin() + static_cast<std::ptrdiff_t>(i) + 2);
      } else {
        ++i;
      }
    }
    if (args.empty()) {
      return usage();
    }
    // A line of versions (the Turbo LoRAs): the version that runs.
    std::string id = args[0];
    if (const auto* e = c.catalog().find(id); e && !e->versions.empty()) {
      id = c.version_in_use(*e)->id;
    }
    if (plan) {
      ask.source = from;
      ask.storage = storage;
      const Json p = c.download_plan(id, ask);
      std::cout << to_text(p, 2) << "\n";
      return p.contains("error") ? 1 : 0;
    }
    // What is on disk of it now.
    const auto left = [&c, &id] {
      const auto* e = c.catalog().find(id);
      if (!e) {
        return;
      }
      const auto i = c.model_store().info(*e);
      std::printf("%s: %s%s\n", id.c_str(), models::to_str(i.state),
                  i.state == models::InstallState::Missing
                      ? ""
                      : std::format(", {} at {}", models::size_text(i.bytes),
                                    i.dir.string()).c_str());
    };
    if (discard && pause_after < 0 && cancel_after < 0) {
      Status st = c.stop_download(id, true);
      if (!st.ok()) {
        return fail(st.error());
      }
      left();
      return 0;
    }
    auto j = c.download_model(id, token, from, storage);
    std::fill(token.begin(), token.end(), '\0');
    if (!j.ok()) {
      return fail(j.error());
    }
    std::jthread stopper;
    if (pause_after >= 0 || cancel_after >= 0) {
      const bool drop = cancel_after >= 0;
      const auto wait = std::chrono::duration<double>(
          drop ? cancel_after : pause_after);
      stopper = std::jthread([&c, id, drop, wait](std::stop_token stop) {
        const auto until = std::chrono::steady_clock::now() + wait;
        while (!stop.stop_requested() &&
               std::chrono::steady_clock::now() < until) {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        if (stop.stop_requested()) {
          return;
        }
        std::fprintf(stderr, "  %s\n", drop ? "cancelling" : "pausing");
        if (Status st = c.stop_download(id, drop); !st.ok()) {
          std::fprintf(stderr, "  %s\n", st.error().message.c_str());
        }
      });
    }
    int rc = follow(c, *j);
    stopper.request_stop();
    // What came with it (a drafter, catalog `comes_with`) downloads after
    // it: waited for, or the process's end would cancel it.
    if (rc == 0 && pause_after < 0 && cancel_after < 0) {
      if (const auto* e = c.catalog().find(id)) {
        std::vector<std::string> with = e->comes_with;
        with.push_back(jget<std::string>(
            jget(e->engine, "vpipe", Json::object()), "mtp_drafter", ""));
        for (const auto& w : with) {
          if (w.empty() || !c.downloading(w)) { continue; }
          std::fprintf(stderr, "  then %s\n", w.c_str());
          while (c.downloading(w)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
          }
        }
      }
    }
    left();
    return rc;
  }
  return usage();
}
