#include "valtz/models/model-store.h"

#include "valtz/base/json.h"
#include "valtz/base/paths.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <format>
#include <fstream>
#include <set>

namespace valtz::models {

namespace fs = std::filesystem;

const char*
to_str(InstallState s)
{
  switch (s) {
  case InstallState::Missing:   return "missing";
  case InstallState::Partial:   return "partial";
  case InstallState::Installed: return "installed";
  }
  return "?";
}

ModelStore::ModelStore(std::vector<fs::path> roots, fs::path links_file,
                       std::size_t owned)
  : _roots(std::move(roots)),
    _owned(std::clamp<std::size_t>(owned, 1, std::max<std::size_t>(
                                                 _roots.size(), 1))),
    _links_file(std::move(links_file))
{
  if (_links_file.empty()) {
    return;
  }
  std::ifstream in(_links_file);
  const Json j = in ? Json::parse(in, nullptr, false) : Json();
  if (j.is_object()) {
    for (auto it = j.begin(); it != j.end(); ++it) {
      if (it->is_string()) {
        _links[it.key()] = fs::path(it->get<std::string>());
      }
    }
    const Json parts = jget(j, "part_links", Json::object());
    for (auto it = parts.begin(); parts.is_object() && it != parts.end();
         ++it) {
      for (auto p = it->begin(); it->is_object() && p != it->end(); ++p) {
        if (p->is_string()) {
          _part_links[it.key()][p.key()] = fs::path(p->get<std::string>());
        }
      }
    }
  }
}

void
ModelStore::save_links_() const
{
  if (_links_file.empty()) {
    return;
  }
  Json j = Json::object();
  for (const auto& [id, p] : _links) {
    j[id] = p.string();
  }
  // (An object: a reader from before them takes strings alone.)
  if (!_part_links.empty()) {
    Json parts = Json::object();
    for (const auto& [id, ps] : _part_links) {
      for (const auto& [part, p] : ps) {
        parts[id][part] = p.string();
      }
    }
    j["part_links"] = std::move(parts);
  }
  std::error_code ec;
  fs::create_directories(_links_file.parent_path(), ec);
  const fs::path tmp = _links_file.string() + ".tmp";
  {
    std::ofstream out(tmp);
    out << to_text(j, 2) << "\n";
  }
  fs::rename(tmp, _links_file, ec);
}

Status
ModelStore::link(const ModelEntry& e, const fs::path& target)
{
  std::error_code ec;
  if (!fs::exists(target, ec)) {
    return make_error(Code::NotFound,
                      std::format("{} is not there", target.string()));
  }
  if (scan_link_(e, target).state != InstallState::Installed) {
    return make_error(Code::InvalidArgument, std::format(
        "{} holds no weights for {}", target.string(), e.name));
  }
  std::lock_guard lk(_mu);
  _links[e.id] = fs::absolute(target, ec);
  _cache.erase(e.id);
  save_links_();
  return ok_status();
}

void
ModelStore::unlink(const std::string& id)
{
  std::lock_guard lk(_mu);
  _links.erase(id);
  _cache.erase(id);
  save_links_();
}

fs::path
ModelStore::link_of(const std::string& id) const
{
  std::lock_guard lk(_mu);
  const auto it = _links.find(id);
  return it == _links.end() ? fs::path() : it->second;
}

Status
ModelStore::link_part(const ModelEntry& e, const std::string& part,
                      const fs::path& file)
{
  std::error_code ec;
  if (!fs::is_regular_file(file, ec)) {
    return make_error(Code::NotFound,
                      std::format("{} is not there", file.string()));
  }
  std::lock_guard lk(_mu);
  _part_links[e.id][part] = fs::absolute(file, ec);
  _cache.erase(e.id);
  save_links_();
  return ok_status();
}

void
ModelStore::unlink_parts(const std::string& id)
{
  std::lock_guard lk(_mu);
  _part_links.erase(id);
  _cache.erase(id);
  save_links_();
}

std::map<std::string, fs::path>
ModelStore::part_links_of(const std::string& id) const
{
  std::lock_guard lk(_mu);
  const auto it = _part_links.find(id);
  return it == _part_links.end() ? std::map<std::string, fs::path>()
                                 : it->second;
}

fs::path
InstallInfo::part(const std::string& name) const
{
  const auto it = parts.find(name);
  return it != parts.end() && it->second.present ? it->second.file
                                                 : fs::path();
}

namespace {

// Laid out as a repack -- Comfy-Org's, or vpipe's model-quantize of one:
// diffusion_models/, text_encoders/, vae/ -- with the DiT there, and of
// this partition where its config names one (the quantizer writes
// `_minimax_h3_partition`; a repo's subdir is its partition's name).
bool
repack_of(const ModelEntry& e, const fs::path& dir)
{
  std::error_code ec;
  const fs::path dit = dir / "diffusion_models";
  if (!fs::is_directory(dit, ec)) {
    return false;
  }
  std::ifstream in(dit / "config.json");
  const Json cfg = in ? Json::parse(in, nullptr, false) : Json();
  const auto part = jget<std::string>(cfg, "_minimax_h3_partition", "");
  std::string want = e.subdir;
  std::ranges::transform(want, want.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return part.empty() || want.empty() || part == want;
}

}  // namespace

// A folder linked for a folder model: its own paths there (catalog
// `only`), as in a folder of the roots -- a folder linked for a MiniMax
// H3 partition holding only the VAEs is not the partition -- or, a
// repack holding none of them, the folder whole, as the engine reads it
// (a 16 GB Mac's 8-bit FL2VA, vpipe's quantize of Comfy-Org's files).
InstallInfo
ModelStore::scan_linked_dir_(const ModelEntry& e, const fs::path& dir,
                             const InstallInfo& info) const
{
  InstallInfo i = scan_dir_(e, dir, info, /*own=*/true);
  if (i.state != InstallState::Installed && !e.only.empty() &&
      repack_of(e, dir)) {
    i = scan_dir_(e, dir, info, /*own=*/false);
  }
  i.linked = true;
  return i;
}

// A linked file or folder, as the entry takes it.
InstallInfo
ModelStore::scan_link_(const ModelEntry& e, const fs::path& target) const
{
  std::error_code ec;
  InstallInfo info;
  info.linked = true;
  if (fs::is_regular_file(target, ec)) {
    info.dir = target.parent_path();
    // A folder model linked to one of its files: the folder.
    info.file = e.file.empty() ? fs::path() : target.filename();
    if (e.file.empty()) {
      return scan_linked_dir_(e, info.dir, info);
    }
    info.state = InstallState::Installed;
    info.bytes = fs::file_size(target, ec);
    return info;
  }
  if (!fs::is_directory(target, ec)) {
    return info;
  }
  if (e.file.empty()) {
    return scan_linked_dir_(e, target, info);
  }
  // A folder for a one-file model: the file it names, or -- a LoRA's
  // folder -- the largest .safetensors in it.
  fs::path pick = target / e.file;
  if (!fs::is_regular_file(pick, ec)) {
    pick.clear();
    std::uintmax_t most = 0;
    for (const auto& f : fs::directory_iterator(target, ec)) {
      if (f.path().extension() == ".safetensors") {
        const auto n = f.file_size(ec);
        if (!ec && n > most) {
          most = n;
          pick = f.path();
        }
      }
    }
  }
  if (!pick.empty()) {
    info.dir = pick.parent_path();
    info.file = pick.filename();
    info.state = InstallState::Installed;
    info.bytes = fs::file_size(pick, ec);
  }
  return info;
}

std::vector<fs::path>
ModelStore::default_roots(const fs::path& primary,
                          const std::vector<fs::path>& kept,
                          const fs::path& slow, std::size_t* owned)
{
  std::vector<fs::path> out{primary};
  auto listed = [&out](const fs::path& p) {
    return std::ranges::any_of(out, [&p](const fs::path& q) {
      return q.lexically_normal() == p.lexically_normal();
    });
  };
  for (const auto& k : kept) {
    if (!listed(k)) {
      out.push_back(k);
    }
  }
  if (!slow.empty() && !listed(slow)) {
    out.push_back(slow);
  }
  if (owned) {
    *owned = out.size();
  }
  const char* home = std::getenv("HOME");
  fs::path h = home ? fs::path(home) : fs::path("/tmp");
  std::error_code ec;
  for (auto p : {h / "vpipe/models", h / "dump/vpipe-test/models"}) {
    if (fs::is_directory(p, ec) && !listed(p)) {
      out.push_back(p);
    }
  }
  return out;
}

std::vector<fs::path>
ModelStore::roots() const
{
  std::lock_guard lk(_mu);
  return _roots;
}

fs::path
ModelStore::download_root() const
{
  std::lock_guard lk(_mu);
  return _roots.front();
}

std::vector<fs::path>
ModelStore::owned_roots() const
{
  std::lock_guard lk(_mu);
  return {_roots.begin(), _roots.begin() + static_cast<std::ptrdiff_t>(
                                               _owned)};
}

fs::path
ModelStore::own_root_of(const fs::path& p) const
{
  for (const auto& r : owned_roots()) {
    if (path_within(p, r)) {
      return r;
    }
  }
  return {};
}

void
ModelStore::set_roots(std::vector<fs::path> roots, std::size_t owned)
{
  if (roots.empty()) {
    return;
  }
  std::lock_guard lk(_mu);
  _roots = std::move(roots);
  _owned = std::clamp<std::size_t>(owned, 1, _roots.size());
  _cache.clear();
}

void
ModelStore::rebase(const fs::path& from, const fs::path& to)
{
  auto moved = [&](fs::path& p) {
    if (!path_within(p, from)) {
      return false;
    }
    p = to / p.lexically_normal().lexically_relative(
                 from.lexically_normal());
    return true;
  };
  std::lock_guard lk(_mu);
  bool any = false;
  for (auto& [id, p] : _links) {
    any = moved(p) || any;
  }
  for (auto& [id, parts] : _part_links) {
    for (auto& [part, p] : parts) {
      any = moved(p) || any;
    }
  }
  if (any) {
    save_links_();
  }
  _cache.clear();
}

fs::path
InstallInfo::path() const
{
  return file.empty() ? dir : dir / file;
}

fs::path
ModelStore::compressed_dir(const std::string& id, int bits) const
{
  return download_root() / "compressed" / std::format("{}-{}bit", id, bits);
}

namespace {

fs::path
compressed_in(const fs::path& root, const std::string& id, int bits)
{
  return root / "compressed" / std::format("{}-{}bit", id, bits);
}

}

InstallInfo
ModelStore::scan_(const ModelEntry& e) const
{
  // Linked: there, and nowhere else -- or where the model whose files
  // these are is linked.
  if (const fs::path l = link_of(e.files_of.empty() ? e.id : e.files_of);
      !l.empty()) {
    return scan_link_(e, l);
  }
  // Compressed: the copy that replaced its download, whole (marked last,
  // once it passed its check).
  // In any folder of Valtz's own: the models folder, or one kept after
  // it moved.
  std::vector<fs::path> roots;
  std::size_t owned = 1;
  {
    std::lock_guard lk(_mu);
    roots = _roots;
    owned = _owned;
  }
  InstallInfo copy;
  Json mark;
  for (std::size_t r = 0; r < owned && copy.compressed_bits == 0; ++r) {
    for (const int bits : {8, 4}) {
      const fs::path d = compressed_in(roots[r], e.id, bits);
      std::ifstream in(d / kCompressedMarker);
      const Json m = in ? Json::parse(in, nullptr, false) : Json();
      if (!m.is_object() || jget<std::string>(m, "model", "") != e.id) {
        continue;
      }
      InstallInfo info = scan_dir_(e, d, InstallInfo{});
      if (info.state == InstallState::Installed) {
        info.compressed_bits = bits;
        copy = info;
        mark = m;
        break;
      }
    }
  }
  InstallInfo orig = scan_roots_(e, roots);
  if (orig.state != InstallState::Installed && !e.inside.empty()) {
    if (InstallInfo in = scan_inside_(e);
        in.state == InstallState::Installed) {
      orig = in;
    }
  }
  if (copy.compressed_bits == 0) {
    return orig;
  }
  // Its original KEPT beside it -- the download it was made from, still
  // whole where it was (not another copy found in vpipe's folders): the
  // copy in use unless its mark set it aside.
  const fs::path from = jget<std::string>(mark, "from", "");
  const bool kept = orig.state == InstallState::Installed &&
                    !from.empty() &&
                    orig.dir.lexically_normal() == from.lexically_normal();
  if (!kept) {
    return copy;
  }
  if (!jget(mark, "in_use", true)) {
    orig.other_dir = copy.dir;
    orig.other_bits = copy.compressed_bits;
    orig.other_bytes = copy.bytes;
    return orig;
  }
  copy.other_dir = orig.dir;
  copy.other_bytes = orig.bytes;
  return copy;
}

fs::path
ModelStore::download_mark(const fs::path& root, const ModelEntry& e)
{
  return root / e.hf_path / (".valtz-downloading-" + e.id);
}

// The roots in order: the first whole copy, else the first partial one.
InstallInfo
ModelStore::scan_roots_(const ModelEntry& e,
                        const std::vector<fs::path>& roots) const
{
  InstallInfo best;
  for (const auto& root : roots) {
    fs::path dir = root / e.hf_path;
    if (!e.subdir.empty()) {
      dir /= e.subdir;
    }
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
      continue;
    }
    InstallInfo info;
    info.dir = dir;
    if (!e.file.empty()) {
      // One file of a repo that holds several: that file, complete.
      info.file = e.file;
      const fs::path f = dir / e.file;
      fs::path part = f;
      part += ".part";
      // Its file there with what it needs beside it (catalog `beside`):
      // installed; without one of those, a download not finished --
      // resumed, the file kept, the rest fetched.
      const auto parted = [](fs::path p) { return p += ".part"; };
      const bool whole = std::ranges::all_of(e.beside, [&](const auto& b) {
        return fs::is_regular_file(f.parent_path() / b, ec);
      });
      // Its files there (a file is renamed from its `.part` once whole,
      // so one there is whole): installed, whatever download mark is
      // left -- the mark tells a folder paused between its shards, which
      // a model of named files has no need of. A mark left by a download
      // that failed over whole files (2026-12-14, reported: Qwen4's
      // uncensored GGUF Partial for good) said Partial for ever.
      if (fs::is_regular_file(f, ec) && whole) {
        info.state = InstallState::Installed;
        info.bytes = fs::file_size(f, ec);
        return info;
      }
      // A download of it under way here (download_mark): not whole yet.
      const bool marked = !e.hf_path.empty() &&
                          fs::exists(download_mark(root, e), ec);
      // Its earlier layout, whole (catalog `was`): that file, as it was --
      // unless a download of the current one has brought something over
      // it (its files the earlier layout does not share, or their
      // `.part`s). A mark alone -- a download asked for and failed at
      // once, its source without the repo -- is no such thing.
      if (!fs::exists(f, ec) && !fs::exists(part, ec)) {
        for (const auto& w : e.was) {
          const bool started =
              marked && std::ranges::any_of(e.beside, [&](const auto& b) {
                if (b == w.file ||
                    std::ranges::find(w.beside, b) != w.beside.end()) {
                  return false;
                }
                const fs::path bf = f.parent_path() / b;
                return fs::exists(bf, ec) || fs::exists(parted(bf), ec);
              });
          if (started) {
            // Coming down over it: partial, not missing.
            if (best.state == InstallState::Missing) {
              info.state = InstallState::Partial;
              best = info;
            }
            continue;
          }
          const fs::path wf = dir / w.file;
          const bool w_whole =
              std::ranges::all_of(w.beside, [&](const auto& b) {
                return fs::is_regular_file(wf.parent_path() / b, ec);
              });
          if (fs::is_regular_file(wf, ec) && w_whole) {
            info.file = w.file;
            info.state = InstallState::Installed;
            info.bytes = fs::file_size(wf, ec);
            return info;
          }
        }
      }
      if (fs::is_regular_file(f, ec) && best.state == InstallState::Missing) {
        info.state = InstallState::Partial;
        info.bytes = fs::file_size(f, ec);
        best = info;
        continue;
      }
      if (fs::exists(part, ec) && best.state == InstallState::Missing) {
        info.state = InstallState::Partial;
        // What has come down: a paused download's row says how far.
        info.bytes = fs::file_size(part, ec);
        if (ec) {
          info.bytes = 0;
        }
        best = info;
      }
      continue;
    }
    info = scan_dir_(e, dir, info, /*own=*/true);
    if (info.state == InstallState::Installed && !e.hf_path.empty() &&
        fs::exists(download_mark(root, e), ec)) {
      info.state = InstallState::Partial;
    }
    if (info.state == InstallState::Installed) {
      return info;
    }
    if (best.state == InstallState::Missing) {
      best = info;
    }
  }
  return best;
}

// A folder model's folder: installed when it holds weights and no
// partial download.
InstallInfo
ModelStore::scan_dir_(const ModelEntry& e, const fs::path& dir,
                      InstallInfo info, bool own) const
{
  std::error_code ec;
  info.dir = dir;
  // What is walked: the folder, or -- its own folder, shared (catalog
  // `only`) -- the paths in it that are this model, a link among them
  // never (one laid for another model's files: Controller::fit_parts_).
  std::vector<fs::path> walk;
  std::vector<fs::path> files;
  if (!own || e.only.empty()) {
    walk.push_back(dir);
  } else {
    for (const auto& o : e.only) {
      const fs::path p = dir / o;
      // (In a folder linked from elsewhere a link is the person's: read.)
      if (!info.linked && fs::is_symlink(p, ec)) {
        continue;
      }
      if (fs::is_directory(p, ec)) {
        walk.push_back(p);
      } else if (fs::is_regular_file(p, ec)) {
        files.push_back(p);
      } else {
        fs::path part = p;
        part += ".part";
        if (fs::exists(part, ec)) {
          files.push_back(part);
        }
      }
    }
    if (walk.empty() && files.empty()) {
      info.state = InstallState::Missing;
      return info;
    }
  }
    bool weights = false;
    bool partial = false;
    const auto count = [&](const fs::path& p, std::uint64_t bytes) {
      auto ext = p.extension().string();
      if (ext == ".part") {
        partial = true;
      }
      if (ext == ".safetensors" || ext == ".gguf" || ext == ".mlpackage" ||
          ext == ".pth" || ext == ".bin") {
        weights = true;
      }
      info.bytes += bytes;
    };
    for (const auto& f : files) {
      count(f, fs::file_size(f, ec));
    }
    for (const auto& w : walk) {
    for (auto it = fs::recursive_directory_iterator(
             w, fs::directory_options::follow_directory_symlink |
                      fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) {
        break;
      }
      if (!it->is_regular_file(ec)) {
        continue;
      }
      count(it->path(), it->file_size(ec));
    }
    }
    info.state = partial   ? InstallState::Partial
                 : weights ? InstallState::Installed
                           : InstallState::Partial;
    info.configs_only = !weights && !partial;
  // A FRAME Valtz laid (catalog `frame`, Controller::fit_frame_): its
  // configs alone, marked -- whole as what it is, its weights to be
  // given apart. A download over it brings weights (or its `.part`s):
  // that download's state from then on.
  if (!weights && !partial && !e.frame.empty() &&
      fs::exists(dir / kFrameMarker, ec)) {
    info.state = InstallState::Installed;
    info.frame = true;
    info.frame_laid = true;
    return info;
  }
  // Weights and no `.part` is not yet whole: a sharded download paused
  // between shards leaves exactly that. Each shard a safetensors index
  // names there -- else what came down of it, Partial. (A download of
  // Valtz's own is told by its mark, download_mark, before any index has
  // come down.)
  if (info.state == InstallState::Installed &&
      jget(e.check, "scan", false)) {
    // Its catalog's files, where it says they tell a whole download
    // (`check.scan`: MAGI-2-preview's last files -- its indexes, its
    // codecs -- come down after most of its shards).
    for (const auto& f : jget(e.check, "files", Json::array())) {
      if (f.is_string() && !fs::exists(dir / f.get<std::string>(), ec)) {
        info.state = InstallState::Partial;
        return info;
      }
    }
  }
  // ...unless its index names more shards than it is (catalog
  // `check.some_shards`: T5Gemma, its encoder's shards alone fetched --
  // its decoder's never are).
  const bool every_shard = !jget(e.check, "some_shards", false);
  for (const auto& w : walk) {
    if (info.state != InstallState::Installed || !every_shard) {
      break;
    }
    for (auto it = fs::recursive_directory_iterator(
             w, fs::directory_options::follow_directory_symlink |
                      fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) {
        break;
      }
      const std::string name = it->path().filename().string();
      if (!name.ends_with(".safetensors.index.json") ||
          !it->is_regular_file(ec)) {
        continue;
      }
      std::ifstream in(it->path());
      const Json idx = Json::parse(in, nullptr, /*allow_exceptions=*/false);
      const Json map = jget(idx, "weight_map", Json::object());
      std::set<std::string> shards;
      for (auto m = map.begin(); map.is_object() && m != map.end(); ++m) {
        if (m->is_string()) {
          shards.insert(m->get<std::string>());
        }
      }
      for (const auto& sh : shards) {
        if (!fs::exists(it->path().parent_path() / sh, ec)) {
          info.state = InstallState::Partial;
          return info;
        }
      }
    }
  }
  return info;
}

// In another model's folder, as a whole download of it carries this one
// (catalog `inside`): a real folder there -- never a link, which is one
// Valtz laid to this model's own place -- and never a compressed copy's
// (its layout is the quantizer's).
InstallInfo
ModelStore::scan_inside_(const ModelEntry& e) const
{
  InstallInfo best;
  if (_catalog == nullptr) {
    return best;
  }
  for (const auto& in : e.inside) {
    const ModelEntry* host = _catalog->find(in.model);
    if (host == nullptr || host->id == e.id) {
      continue;
    }
    const InstallInfo hi = info(*host);
    if (hi.state != InstallState::Installed || hi.compressed_bits > 0 ||
        hi.dir.empty()) {
      continue;
    }
    const fs::path d = in.at.empty() ? hi.dir : hi.dir / in.at;
    std::error_code ec;
    if (fs::is_symlink(d, ec) || !fs::is_directory(d, ec)) {
      continue;
    }
    InstallInfo i = scan_dir_(e, d, InstallInfo{}, /*own=*/true);
    if (i.state == InstallState::Installed) {
      i.linked = hi.linked;
      return i;
    }
  }
  return best;
}

InstallInfo
ModelStore::info(const ModelEntry& e) const
{
  {
    std::lock_guard lk(_mu);
    if (auto it = _cache.find(e.id); it != _cache.end()) {
      return it->second;
    }
  }
  InstallInfo i = scan_(e);
  for (const auto& [part, file] : part_links_of(e.id)) {
    std::error_code ec;
    i.parts[part] = {file, fs::is_regular_file(file, ec)};
  }
  // A frame whose DiT is linked apart (a ComfyUI or Draw Things file):
  // whole -- what a frame lacks is given.
  if (i.frame && !i.part("dit").empty()) {
    i.frame = false;
  }
  std::lock_guard lk(_mu);
  _cache[e.id] = i;
  return i;
}

void
ModelStore::rescan()
{
  std::lock_guard lk(_mu);
  _cache.clear();
}

}
