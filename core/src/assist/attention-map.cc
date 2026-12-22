#include "valtz/assist/attention-map.h"

#include "valtz/base/message.h"

#include <algorithm>
#include <format>
#include <numeric>
#include <set>

namespace valtz::assist {

namespace {

using I64 = std::int64_t;

int
geti(const Json& j, const char* k, int dflt = 0)
{
  return j.is_object() && j.contains(k) && j[k].is_number()
             ? static_cast<int>(j[k].get<double>())
             : dflt;
}

}  // namespace

int
h3_latent_frames(int frames)
{
  if (frames <= 0) {
    return 0;
  }
  if (frames == 1) {
    return 1;
  }
  return std::max(0, 5 * ((frames + 16) / 17) - 3);
}

int
h3_latent_of(int pixel)
{
  if (pixel <= 0) {
    return 0;
  }
  // 1 + 4 + 4 + 4 + 4 a chunk of five.
  const int chunk = pixel / 17;
  const int in = pixel % 17;
  return chunk * 5 + (in == 0 ? 0 : 1 + (in - 1) / 4);
}

Json
attention_preset(int frames, int chunks, int guide, int opening,
                 const std::vector<int>& cuts)
{
  frames = std::max(1, frames);
  // The chunks' starts: the cuts given, else near-equal.
  std::vector<int> starts = {0};
  if (!cuts.empty()) {
    std::set<int> s;
    for (int c : cuts) {
      if (c > 0 && c < frames) {
        s.insert(c);
      }
    }
    starts.insert(starts.end(), s.begin(), s.end());
  } else {
    chunks = std::max(1, chunks);
    for (int k = 1; k < chunks; ++k) {
      const int at = static_cast<int>(static_cast<I64>(frames) * k / chunks);
      if (at > starts.back()) {
        starts.push_back(at);
      }
    }
  }
  const int n = static_cast<int>(starts.size());
  struct G {
    int start;
    std::string kind;
    int chunk;  // 1-based; a guide also its next chunk's
  };
  std::vector<G> gs;
  for (int k = 0; k < n; ++k) {
    const int s = starts[k];
    const int e = k + 1 < n ? starts[k + 1] : frames;
    const int g = k + 1 < n ? std::clamp(guide, 0, (e - s) / 2) : 0;
    const int o = k == 0 ? std::clamp(opening, 0, (e - s - g) / 2) : 0;
    if (o > 0) {
      gs.push_back({s, "reference", k + 1});
    }
    gs.push_back({s + o, "chunk", k + 1});
    if (g > 0) {
      gs.push_back({e - g, "guide", k + 1});
    }
  }
  auto in = [](const G& a, int chunk) {
    return a.chunk == chunk || (a.kind == "guide" && a.chunk + 1 == chunk);
  };
  Json groups = Json::array(), map = Json::array();
  for (const G& a : gs) {
    groups.push_back(
        {{"start", a.start}, {"kind", a.kind}, {"chunk", a.chunk}});
    Json row = Json::array();
    for (const G& b : gs) {
      bool shared = b.kind == "reference";
      for (int c = 1; c <= n && !shared; ++c) {
        shared = in(a, c) && in(b, c);
      }
      row.push_back(shared ? 1 : 0);
    }
    map.push_back(std::move(row));
  }
  Json out = {{"groups", groups},
              {"map", map},
              {"pins", "all"},
              {"preset",
               {{"chunks", n},
                {"by", cuts.empty() ? "equal" : "shots"},
                {"guide", guide},
                {"opening", opening}}}};
  return out;
}

Json
normalize_attention(Json a, int frames)
{
  if (!a.is_object()) {
    return nullptr;
  }
  const Json groups = a.contains("groups") && a["groups"].is_array()
                          ? a["groups"]
                          : Json::array();
  const Json map = a.contains("map") && a["map"].is_array() ? a["map"]
                                                            : Json::array();
  // Kept: those inside the clip, by start, the first a start apart.
  std::vector<std::size_t> order(groups.size());
  std::iota(order.begin(), order.end(), std::size_t{0});
  std::ranges::stable_sort(order, [&](std::size_t x, std::size_t y) {
    return geti(groups[x], "start") < geti(groups[y], "start");
  });
  std::vector<std::size_t> kept;
  int last = -1;
  for (std::size_t i : order) {
    const int s = kept.empty() ? 0 : geti(groups[i], "start");
    if (s >= frames || s <= last) {
      continue;
    }
    kept.push_back(i);
    last = s;
  }
  if (kept.size() < 2) {
    return nullptr;
  }
  Json g = Json::array(), m = Json::array();
  for (std::size_t r = 0; r < kept.size(); ++r) {
    Json one = groups[kept[r]];
    if (!one.is_object()) {
      one = Json::object();
    }
    one["start"] = r == 0 ? 0 : geti(groups[kept[r]], "start");
    if (!one.contains("kind") || !one["kind"].is_string()) {
      one["kind"] = "chunk";
    }
    g.push_back(std::move(one));
    Json row = Json::array();
    const Json src = kept[r] < map.size() ? map[kept[r]] : Json::array();
    for (std::size_t c = 0; c < kept.size(); ++c) {
      const Json v = src.is_array() && kept[c] < src.size() ? src[kept[c]]
                                                            : Json(0);
      const bool on = r == c ||
                      (v.is_number() && v.get<double>() != 0) ||
                      (v.is_boolean() && v.get<bool>());
      row.push_back(on ? 1 : 0);
    }
    m.push_back(std::move(row));
  }
  a["groups"] = std::move(g);
  a["map"] = std::move(m);
  const std::string pins =
      a.contains("pins") && a["pins"].is_string() ? a["pins"].get<std::string>()
                                                  : "all";
  a["pins"] = pins == "chunk" ? "chunk" : "all";
  return a;
}

Result<AttentionKeys>
attention_keys(const Json& attention, int head, int made)
{
  const Json a = normalize_attention(attention, std::max(1, made - head));
  if (a.is_null()) {
    return make_error(Code::InvalidArgument, msg::kAttentionMapEmpty);
  }
  const int total = h3_latent_frames(made);
  const Json& groups = a["groups"];
  std::vector<int> at;
  for (std::size_t i = 0; i < groups.size(); ++i) {
    at.push_back(i == 0 ? 0 : h3_latent_of(head + geti(groups[i], "start")));
  }
  at.push_back(total);
  AttentionKeys out;
  for (std::size_t i = 0; i + 1 < at.size(); ++i) {
    const int len = at[i + 1] - at[i];
    if (len <= 0) {
      return make_error(Code::InvalidArgument, msg::kAttentionGroupShort,
                        {{"n", std::to_string(i + 1)},
                         {"frame", std::to_string(geti(groups[i], "start"))}});
    }
    out.chunk_frames += std::format("{}{}", i ? "," : "", len);
  }
  out.map = "[";
  const Json& m = a["map"];
  for (std::size_t r = 0; r < m.size(); ++r) {
    out.map += r ? ",[" : "[";
    for (std::size_t c = 0; c < m[r].size(); ++c) {
      out.map += std::format("{}{}", c ? "," : "",
                             m[r][c].get<double>() != 0 ? 1 : 0);
    }
    out.map += "]";
  }
  out.map += "]";
  out.pins_follow = a["pins"] == "chunk";
  return out;
}

}  // namespace valtz::assist
