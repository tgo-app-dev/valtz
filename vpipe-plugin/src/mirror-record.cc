// A pose record as mirror-pose.h's frames, and back (mirror-record.h).

#include "mirror-record.h"

#include <utility>
#include <vector>

namespace valtz::plugin {

namespace {

using vpipe::FlexData;

float
real_of(const FlexData& o, const char* k, float def)
{
  auto v = o.as_object();
  auto it = v.find(k);
  return it == v.end() ? def : static_cast<float>((*it).second.as_real(def));
}

std::vector<float>
keypoints_of(const FlexData& kp)
{
  std::vector<float> out;
  if (!kp.is_array()) { return out; }
  if (auto s = kp.as_real_span(); !s.empty()) {
    out.assign(s.begin(), s.end());
    return out;
  }
  for (const FlexData& x : kp.as_array()) {
    out.push_back(static_cast<float>(x.as_real()));
  }
  return out;
}

}  // namespace

MirrorFrame
mirror_frame_of(const FlexData& record, std::string* skeleton,
                std::size_t* keypoints)
{
  MirrorFrame f;
  if (!record.is_object()) { return f; }
  auto o = record.as_object();
  if (skeleton) {
    *skeleton = o.contains("skeleton")
        ? std::string(o.at("skeleton").as_string()) : std::string();
  }
  if (keypoints) {
    *keypoints = o.contains("keypoint_count")
        ? static_cast<std::size_t>(o.at("keypoint_count").as_int()) : 0;
  }
  // A local: a view of `at`'s copy would outlive it.
  const FlexData persons = o.contains("persons") ? o.at("persons")
                                                 : FlexData();
  if (!persons.is_array()) { return f; }
  int i = 0;
  for (const FlexData& p : persons.as_array()) {
    MirrorPerson m;
    m.index = i++;
    if (!p.is_object()) { continue; }
    m.box = {real_of(p, "x1", 0), real_of(p, "y1", 0), real_of(p, "x2", 0),
             real_of(p, "y2", 0)};
    m.box_score = real_of(p, "box_score", 1);
    auto po = p.as_object();
    m.track = po.contains("track_id") ? po.at("track_id").as_int(-1) : -1;
    if (po.contains("keypoints")) {
      m.keypoints = keypoints_of(po.at("keypoints"));
    }
    f.persons.push_back(std::move(m));
  }
  return f;
}

void
mirror_rewrite(FlexData& record, const MirrorFrame& f)
{
  if (!record.is_object()) { return; }
  auto o = record.as_object();
  if (!o.contains("persons") || !o.at("persons").is_array()) { return; }
  const FlexData was = o.at("persons");
  auto all = was.as_array();
  FlexData persons = FlexData::make_array();
  auto out = persons.as_array();
  for (const MirrorPerson& m : f.persons) {
    if (m.index < 0 || static_cast<std::size_t>(m.index) >= all.size()) {
      continue;
    }
    FlexData p = all.at(static_cast<std::size_t>(m.index));
    if (m.changed && p.is_object()) {
      auto po = p.as_object();
      FlexData kp = FlexData::make_array();
      auto kv = kp.as_array();
      double sum = 0;
      for (std::size_t k = 0; k < m.keypoints.size(); ++k) {
        kv.push_back(static_cast<double>(m.keypoints[k]));
        if (k % 3 == 2) { sum += m.keypoints[k]; }
      }
      po.insert_or_assign("keypoints", std::move(kp));
      po.insert_or_assign("score", FlexData::make_real(
          m.count() ? sum / static_cast<double>(m.count()) : 0));
      po.insert_or_assign("x1", FlexData::make_real(m.box[0]));
      po.insert_or_assign("y1", FlexData::make_real(m.box[1]));
      po.insert_or_assign("x2", FlexData::make_real(m.box[2]));
      po.insert_or_assign("y2", FlexData::make_real(m.box[3]));
      if (m.track >= 0) {
        po.insert_or_assign("track_id", FlexData::make_int(m.track));
      }
    }
    out.push_back(std::move(p));
  }
  o.insert_or_assign("persons", std::move(persons));
}

}  // namespace valtz::plugin
