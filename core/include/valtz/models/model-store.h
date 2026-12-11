// Where models are on disk and whether they are complete.
//
// Checkpoints use vpipe's model-fetch layout, <root>/<org>/<repo>,
// mirroring the hub path, so a directory vpipe fetched is one Valtz can
// use and vice versa. Several roots are searched in order; downloads go
// to the first (the app's own, in Application Support).
//
// A model can also be LINKED to a file or folder anywhere -- a ComfyUI
// or Draw Things models folder, a download kept elsewhere -- which is
// then where it is, ahead of the roots (Settings > Capabilities). The
// links are kept in a small JSON file beside the models folder, by
// catalog id.
//
// A download can be replaced by a COMPRESSED copy of itself (DESIGN
// §8b): <download root>/compressed/<id>-<bits>bit, marked by the file
// Valtz writes in it (kCompressedMarker). Where one is, the model is
// there -- after a link, before the roots -- until its download is
// fetched again. A copy made with its original KEPT (to try it first)
// is in use beside it until its mark sets it aside ("in_use": false);
// the original is used then.
//
// A model's PARTS can be linked apart -- its DiT, text encoder, VAE, each
// a Draw Things checkpoint (models/drawthings.h) -- the rest of it (its
// configs, its tokenizer) where the model is: kept in the same file,
// under "part_links".

#ifndef VALTZ_MODELS_MODEL_STORE_H
#define VALTZ_MODELS_MODEL_STORE_H

#include "valtz/base/result.h"
#include "valtz/models/catalog.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace valtz::models {

enum class InstallState : std::uint8_t {
  Missing,
  Partial,    // a download paused or interrupted (*.part files present)
  Installed,
};

const char* to_str(InstallState);

struct InstallInfo {
  InstallState          state = InstallState::Missing;
  std::filesystem::path dir;
  std::filesystem::path file;   // the entry's `file`, in `dir`; or empty
  std::uint64_t         bytes = 0;   // on disk (Partial: so far)
  bool                  linked = false;  // where its link points
  int                   compressed_bits = 0;  // a compressed copy: 8, 4
  // Its FRAME alone (catalog `frame`, Controller::fit_frames_): its
  // configs laid by Valtz, its weights not here -- it runs only with
  // them given apart (a DiT of Custom's).
  bool                  frame = false;
  // ...laid there, whatever is given apart: a frame whose DiT is linked
  // apart (`parts`) is whole -- `frame` false -- and still this folder.
  bool                  frame_laid = false;
  // Its own paths there hold files and no weights, and nothing partly
  // downloaded: a frame may be laid over them (MiniMax H3's tokenizer,
  // downloaded alone, sits in FL2VA's own folder).
  bool                  configs_only = false;
  // Its OTHER weights, kept beside these (a compress that kept the
  // original): while a compressed copy is in use, the original it was
  // made from (`other_bits` 0); while the original is -- the copy set
  // aside -- the copy. `other_dir` empty: none.
  std::filesystem::path other_dir;
  int                   other_bits = 0;
  std::uint64_t         other_bytes = 0;
  // Its parts linked apart (link_part), by part, and whether each file
  // is there.
  struct PartLink {
    std::filesystem::path file;
    bool                  present = false;
  };
  std::map<std::string, PartLink> parts;
  // The part's file when linked and there; empty otherwise.
  std::filesystem::path part(const std::string& name) const;

  // What the engine is given: the entry's file when it names one, else
  // the folder.
  std::filesystem::path path() const;
};

class ModelStore {
public:
  // A frame's mark, in the folder Valtz laid it in.
  static constexpr const char* kFrameMarker = ".valtz-frame";

  // `roots` must not be empty; the first is the download root. The first
  // `owned` are VALTZ'S OWN -- the models folder and those kept after it
  // moved (base/paths.h): what is in them Valtz downloaded, may
  // compress and delete; the others (vpipe's) only read.
  // `links_file`: where links are kept (none: links are not kept).
  explicit ModelStore(std::vector<std::filesystem::path> roots,
                      std::filesystem::path links_file = {},
                      std::size_t owned = 1);

  // `primary` (the app's models dir, where downloads go), the folders
  // `kept` after it moved, the `slow` models folder (base/paths.h) when
  // one is set, then ~/vpipe/models and ~/dump/vpipe-test/models when
  // present -- a developer box that already holds vpipe's checkpoints.
  // `owned`, when given, is told how many of them are Valtz's own.
  static std::vector<std::filesystem::path>
  default_roots(const std::filesystem::path& primary,
                const std::vector<std::filesystem::path>& kept = {},
                const std::filesystem::path& slow = {},
                std::size_t* owned = nullptr);

  std::vector<std::filesystem::path> roots() const;
  std::filesystem::path download_root() const;
  std::vector<std::filesystem::path> owned_roots() const;
  // The root of Valtz's own that holds `p`; empty: none does.
  std::filesystem::path own_root_of(const std::filesystem::path& p) const;
  // The models folder moved, or another kept (Settings › General ›
  // Storage): looked in from now on.
  void set_roots(std::vector<std::filesystem::path> roots,
                 std::size_t owned);
  // Links into `from` -- files moved to `to` -- pointed there.
  void rebase(const std::filesystem::path& from,
              const std::filesystem::path& to);

  // The catalog, where a model may be found inside another's folder
  // (catalog `inside`: MiniMax H3's text encoder and VAEs in a partition
  // downloaded whole). Not set: only its own places.
  void set_catalog(const Catalog* cat) { _catalog = cat; }

  // Scans lazily and caches; rescan() after a download or delete.
  InstallInfo info(const ModelEntry&) const;
  void rescan();

  // `e` linked to `target`, a file or folder that exists: for a model
  // that names a `file`, that file -- or a folder holding it (or, for a
  // LoRA, its largest .safetensors); for a folder model, its folder.
  Status link(const ModelEntry& e, const std::filesystem::path& target);
  void unlink(const std::string& id);
  // Where `id` is linked to; empty when it is not.
  std::filesystem::path link_of(const std::string& id) const;

  // `e`'s `part` ("dit", "encoder", "vae") taken from `file` (checked
  // first: models/model-check.h), in place of the one where the model
  // is; unlink_parts gives every one back.
  Status link_part(const ModelEntry& e, const std::string& part,
                   const std::filesystem::path& file);
  void unlink_parts(const std::string& id);
  std::map<std::string, std::filesystem::path>
  part_links_of(const std::string& id) const;

  // Where `id`'s copy compressed to `bits` is made: in the download
  // root (one made before the models folder moved may be in a kept one).
  std::filesystem::path compressed_dir(const std::string& id,
                                       int bits) const;
  static constexpr const char* kCompressedMarker = "valtz-compressed.json";
  // A download of `e` UNDER WAY in `root` -- begun, not finished (paused,
  // stopped, cut short by a quit or a crash): a mark Valtz leaves in its
  // repo's folder from the download's start to its end. While it is
  // there the model is Partial, its row's Resume offered, whatever files
  // came down -- a sharded model paused between two shards leaves no
  // `.part` to tell it by.
  static std::filesystem::path download_mark(const std::filesystem::path&
                                                 root,
                                             const ModelEntry& e);

private:
  InstallInfo scan_(const ModelEntry&) const;
  InstallInfo scan_roots_(const ModelEntry&,
                          const std::vector<std::filesystem::path>&) const;
  // `own`: the model's own folder -- or a link's -- where its catalog
  // `only` says which paths in it are this model; a copy's folder is it
  // whole, a linked repack too (scan_linked_dir_).
  InstallInfo scan_dir_(const ModelEntry&, const std::filesystem::path&,
                        InstallInfo best, bool own = false) const;
  InstallInfo scan_inside_(const ModelEntry&) const;
  InstallInfo scan_linked_dir_(const ModelEntry&,
                               const std::filesystem::path&,
                               const InstallInfo&) const;
  InstallInfo scan_link_(const ModelEntry&,
                         const std::filesystem::path&) const;
  void save_links_() const;

  std::vector<std::filesystem::path>                   _roots;
  std::size_t                                          _owned = 1;
  std::filesystem::path                                _links_file;
  std::unordered_map<std::string, std::filesystem::path> _links;
  std::unordered_map<std::string,
                     std::map<std::string, std::filesystem::path>>
                                                       _part_links;
  const Catalog*                                       _catalog = nullptr;
  mutable std::mutex                                   _mu;
  mutable std::unordered_map<std::string, InstallInfo> _cache;
};

}

#endif
