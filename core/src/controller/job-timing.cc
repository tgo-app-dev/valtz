#include "valtz/controller/job-timing.h"

#include <algorithm>
#include <array>
#include <string_view>

namespace valtz {

namespace {

// The order a generation's phases come in (engine.h, kPhase*).
constexpr std::array<std::string_view, 10> kOrder = {
  "prepare", "references", "score", "song", "denoise", "refine", "decode",
  "sound", "restore", "finish"};

int
order_of(std::string_view p)
{
  const auto it = std::find(kOrder.begin(), kOrder.end(), p);
  return it == kOrder.end() ? -1 : static_cast<int>(it - kOrder.begin());
}

// A count this far along says when its phase ends.
constexpr double kPaced = 0.05;

}

JobTiming::JobTiming(double start, Json prior, double volume, double frames)
    : _prior(std::move(prior)), _volume(volume), _frames(frames),
      _start(start), _since(start)
{
  if (_prior.is_object()) {
    const double v = jget(_prior, "volume", 0.0);
    const double f = jget(_prior, "frames", 0.0);
    _volume_ratio = v > 0 && volume > 0 ? volume / v : 1;
    _frames_ratio = f > 0 && frames > 0 ? frames / f : 1;
  }
}

void
JobTiming::start(double now)
{
  _start = _since = now;
  _phases = Json::object();
  _sequence = Json::array();
}

void
JobTiming::note(const Json& progress, double now)
{
  const auto phase = jget<std::string>(progress, "phase", "");
  if (phase.empty()) {
    return;
  }
  if (phase != _phase) {
    _phases[_phase] = jget(_phases, _phase.c_str(), 0.0) + (now - _since);
    _sequence.push_back(Json::array({_phase, now - _since}));
    _phase = phase;
    _since = now;
    _fraction = -1;
    _rate = 0;
    _counted_at = -1;
  }
  double f = jget(progress, "estimate", -1.0);
  const auto total = jget<std::uint64_t>(progress, "total", 0);
  if (f < 0 && total > 0) {
    f = static_cast<double>(jget<std::uint64_t>(progress, "done", 0)) /
        static_cast<double>(total);
  }
  if (f >= 0 && _counted_at < 0) {
    _counted_at = now;
    _counted_from = f;
  }
  _fraction = std::min(1.0, f);
  _rate = jget(progress, "rate", 0.0);
  if (_fraction > kPaced) {
    _paced = true;
  }
  // A refined clip: its parts' steps, and the preview's pace a step --
  // its average since its count began (its loading left out).
  if (const int r = jget(progress, "refine_steps", 0); r > 0) {
    _refine_steps = r;
  }
  if (phase == "denoise") {
    if (const int n = jget(progress, "steps", 0); n > 0) {
      _preview_steps = n;
    }
    if (_preview_steps > 0 && _fraction > kPaced && _counted_at >= 0 &&
        now > _counted_at && _fraction > _counted_from) {
      _preview_step_s = (now - _counted_at) /
                        (_fraction - _counted_from) / _preview_steps;
    }
  }
}

void
JobTiming::set_refine_cost(double cost, double area)
{
  _refine_cost = cost;
  _refine_area = area;
}

std::optional<double>
JobTiming::refine_expected_() const
{
  if (_refine_steps <= 0 || _preview_step_s <= 0 || _frames <= 0) {
    return std::nullopt;
  }
  const double area = _volume / _frames;
  // What a refine step cost the prior, in its preview's steps, at its
  // area a frame -- else the catalog's.
  double cost = 0;
  const Json phases = jget(_prior, "phases", Json::object());
  const double pr = jget(phases, "refine", 0.0);
  const double pd = jget(phases, "denoise", 0.0);
  const int ps = jget(_prior, "steps", 0);
  const int rs = jget(_prior, "refine_steps", 0);
  const double pv = jget(_prior, "volume", 0.0);
  const double pf = jget(_prior, "frames", 0.0);
  if (pr > 0 && pd > 0 && ps > 0 && rs > 0 && pv > 0 && pf > 0) {
    cost = (pr / rs) / (pd / ps) * area / (pv / pf);
  } else if (_refine_cost > 0 && _refine_area > 0) {
    cost = _refine_cost * area / _refine_area;
  } else {
    return std::nullopt;
  }
  return _preview_step_s * cost * _refine_steps;
}

double
JobTiming::scaled_(const std::string& p, double seconds) const
{
  // A refine priced by this job's own preview, where it can be.
  if (p == "refine") {
    if (const auto e = refine_expected_()) { return *e; }
  }
  if (p == "decode" || p == "references" || p == "restore") {
    return seconds * _volume_ratio;
  }
  if (p == "sound") {
    return seconds * _frames_ratio;
  }
  return seconds;
}

std::optional<double>
JobTiming::expected_(const std::string& p) const
{
  const Json phases = jget(_prior, "phases", Json::object());
  if (!phases.contains(p) || !phases[p].is_number()) {
    // A refine the prior did not have (a clip made at the preview's
    // size): priced by this job's preview all the same.
    if (p == "refine") { return refine_expected_(); }
    return std::nullopt;
  }
  return scaled_(p, phases[p].get<double>());
}

std::optional<std::pair<double, double>>
JobTiming::along_() const
{
  const Json seq = jget(_prior, "sequence", Json::array());
  const std::size_t at = _sequence.size();
  auto phase_of = [](const Json& e) {
    return e.is_array() && e.size() == 2 && e[0].is_string() &&
                   e[1].is_number()
               ? e[0].get<std::string>()
               : std::string();
  };
  if (!seq.is_array() || seq.size() <= at || phase_of(seq[at]) != _phase) {
    return std::nullopt;
  }
  for (std::size_t i = 0; i < at; ++i) {
    if (phase_of(seq[i]) != _sequence[i][0].get<std::string>()) {
      return std::nullopt;
    }
  }
  const double here = scaled_(_phase, seq[at][1].get<double>());
  double rest = 0;
  bool refined = false;
  for (std::size_t i = at + 1; i < seq.size(); ++i) {
    refined = refined || phase_of(seq[i]) == "refine";
    rest += scaled_(phase_of(seq[i]), seq[i][1].get<double>());
  }
  // This job is refined and the prior was not: its refine still to come.
  if (!refined && _phase == "denoise") {
    rest += refine_expected_().value_or(0);
  }
  return std::pair{here, rest};
}

std::optional<double>
JobTiming::left(double now) const
{
  const auto along = along_();
  double here = 0;
  if (_fraction > kPaced) {
    // The phase at its pace: the recent one, else its own average since
    // its count began (its loading left out).
    double rate = _rate;
    if (rate <= 0 && _counted_at >= 0 && now > _counted_at) {
      rate = (_fraction - _counted_from) / (now - _counted_at);
    }
    if (rate <= 0) {
      return std::nullopt;
    }
    here = (1 - _fraction) / rate;
  } else if (_paced) {
    // Not counted, or not far yet: as long as it took last time.
    const auto e = along ? std::optional<double>(along->first)
                         : expected_(_phase);
    if (!e) {
      return std::nullopt;
    }
    here = std::max(0.0, *e - (now - _since));
  } else {
    return std::nullopt;
  }
  // The phases still to come, as they went last time: the rest of its
  // sequence, else those later in the usual order.
  if (along) {
    return here + along->second;
  }
  const int at = order_of(_phase);
  double after = 0;
  if (at >= 0) {
    for (int i = at + 1; i < static_cast<int>(kOrder.size()); ++i) {
      after += expected_(std::string(kOrder[i])).value_or(0);
    }
  }
  return here + after;
}

Json
JobTiming::record(double now) const
{
  Json phases = _phases;
  phases[_phase] = jget(phases, _phase.c_str(), 0.0) + (now - _since);
  Json sequence = _sequence;
  sequence.push_back(Json::array({_phase, now - _since}));
  Json j = {{"seconds", now - _start}, {"phases", std::move(phases)},
            {"sequence", std::move(sequence)}};
  // A refined clip's parts' steps: what a later one prices its refine by.
  if (_refine_steps > 0) {
    j["steps"] = _preview_steps;
    j["refine_steps"] = _refine_steps;
  }
  return j;
}

Json
JobTiming::prior(double now) const
{
  Json j = record(now);
  j["volume"] = _volume;
  j["frames"] = _frames;
  return j;
}

}
