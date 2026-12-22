// A dancer and their reflection, one readout kept (mirror-pose.h).

#include "mirror-pose.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace valtz::plugin {

namespace {

// COCO-WholeBody's flip (mmpose's dataset metainfo, as vpipe's skeleton
// table holds it): body 17, feet 6, face 68 (its landmarks mirrored),
// left hand 21, right hand 21. COCO's 17 are its first.
constexpr int kWholeBodyTwins[133] = {
    0, 2, 1, 4, 3, 6, 5, 8, 7, 10, 9, 12, 11, 14,
    13, 16, 15, 20, 21, 22, 17, 18, 19, 39, 38, 37, 36, 35,
    34, 33, 32, 31, 30, 29, 28, 27, 26, 25, 24, 23, 49, 48,
    47, 46, 45, 44, 43, 42, 41, 40, 50, 51, 52, 53, 58, 57,
    56, 55, 54, 68, 67, 66, 65, 70, 69, 62, 61, 60, 59, 64,
    63, 77, 76, 75, 74, 73, 72, 71, 82, 81, 80, 79, 78, 87,
    86, 85, 84, 83, 90, 89, 88, 112, 113, 114, 115, 116, 117, 118,
    119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132,
    91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104,
    105, 106, 107, 108, 109, 110, 111,
};

// Goliath's (Sapiens' 308 keypoints -- Sapiens 2's too): each keypoint's
// flip partner as the Sapiens dataset metainfo gives it (vpipe's
// skeleton table, generated from it: GENERATED from vpipe's
// generative-models/pose/pose-skeletons.inc; do not edit by hand).
constexpr int kGoliathTwins[308] = {
    0, 2, 1, 4, 3, 6, 5, 8, 7, 10, 9, 12, 11, 14,
    13, 18, 19, 20, 15, 16, 17, 42, 43, 44, 45, 46, 47, 48,
    49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62,
    21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
    35, 36, 37, 38, 39, 40, 41, 64, 63, 66, 65, 68, 67, 69,
    70, 71, 72, 73, 74, 75, 76, 77, 87, 88, 89, 90, 91, 93,
    92, 95, 94, 78, 79, 80, 81, 82, 84, 83, 86, 85, 120, 121,
    122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135,
    136, 137, 138, 139, 140, 141, 142, 143, 96, 97, 98, 99, 100, 101,
    102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115,
    116, 117, 118, 119, 161, 162, 163, 164, 165, 166, 167, 168, 169, 170,
    171, 172, 173, 174, 175, 176, 177, 144, 145, 146, 147, 148, 149, 150,
    151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 178, 179, 181, 180,
    185, 186, 187, 182, 183, 184, 189, 188, 190, 191, 193, 192, 195, 194,
    199, 198, 197, 196, 203, 202, 201, 200, 205, 204, 206, 207, 209, 208,
    211, 210, 215, 214, 213, 212, 219, 218, 217, 216, 246, 247, 248, 249,
    250, 251, 252, 253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263,
    264, 265, 266, 267, 268, 269, 270, 271, 220, 221, 222, 223, 224, 225,
    226, 227, 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239,
    240, 241, 242, 243, 244, 245, 281, 286, 285, 284, 283, 282, 289, 288,
    287, 272, 277, 276, 275, 274, 273, 280, 279, 278, 299, 304, 303, 302,
    301, 300, 307, 306, 305, 290, 295, 294, 293, 292, 291, 298, 297, 296,
};

// Its FACE, for which readout faces the camera: the nose, the eyes and
// the face's landmarks (70-307) but the ears' -- a back view shows its
// ears. Its HEAD is 0-4 and 70-307 (mirror-pose.h).
constexpr int kGoliathFace[] = {
    0, 1, 2, 70, 71, 72, 73, 74, 75, 76, 77, 78, 79, 80,
    81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94,
    95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108,
    109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 119, 120, 121, 122,
    123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136,
    137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150,
    151, 152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 162, 163, 164,
    165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175, 176, 177, 178,
    179, 180, 181, 182, 183, 184, 185, 186, 187, 188, 189, 190, 191, 192,
    193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206,
    207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219, 242,
    268, 272, 273, 274, 275, 276, 277, 278, 279, 280, 281, 282, 283, 284,
    285, 286, 287, 288, 289, 290, 291, 292, 293, 294, 295, 296, 297, 298,
    299, 300, 301, 302, 303, 304, 305, 306, 307,
};

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

}  // namespace

std::span<const int>
mirror_twins(const std::string& skeleton, std::size_t keypoints)
{
  if (skeleton == "coco_wholebody" && keypoints == 133) {
    return {kWholeBodyTwins, 133};
  }
  if (skeleton == "coco" && keypoints == 17) {
    return {kWholeBodyTwins, 17};
  }
  if (skeleton == "goliath" && keypoints == 308) {
    return {kGoliathTwins, 308};
  }
  return {};
}

bool
MirrorPoses::Fit::ok() const
{
  return points > 0 && std::isfinite(residual);
}

MirrorPoses::MirrorPoses(std::span<const int> twins, MirrorOptions o)
  : _twin(twins.begin(), twins.end()), _o(o)
{
  _head.assign(_twin.size(), false);
  if (_twin.size() == 308) {
    // Goliath's: its face's landmarks, its head 0-4 and 70-307 (the
    // ears' points among them).
    _face.assign(std::begin(kGoliathFace), std::end(kGoliathFace));
    for (int k = 0; k < 5; ++k) { _head[k] = true; }
    for (int k = 70; k < 308; ++k) { _head[k] = true; }
    return;
  }
  // A face: the nose and eyes, and COCO-WholeBody's 68 landmarks.
  for (int k : {0, 1, 2}) {
    if (k < static_cast<int>(_twin.size())) { _face.push_back(k); }
  }
  if (_twin.size() >= 91) {
    for (int k = 23; k < 91; ++k) { _face.push_back(k); }
  }
  for (int k : _face) { _head[k] = true; }
  for (int k : {3, 4}) {   // the ears
    if (k < static_cast<int>(_head.size())) { _head[k] = true; }
  }
}

float
MirrorPoses::face_score(const MirrorPerson& p) const
{
  double eyes = 0, land = 0;
  int ne = 0, nl = 0;
  for (int k : _face) {
    if (static_cast<std::size_t>(k) >= p.count()) { continue; }
    const double s = p.keypoints[3 * k + 2];
    if (k < 3) {
      eyes += s;
      ++ne;
    } else {
      land += s;
      ++nl;
    }
  }
  const double a = ne ? eyes / ne : 0, b = nl ? land / nl : a;
  return static_cast<float>((a + b) / 2);
}

MirrorPoses::Fit
MirrorPoses::fit(const MirrorPerson& from, const MirrorPerson& to,
                 bool twin) const
{
  const Readouts one{&from, &to};
  return fit(std::span<const Readouts>(&one, 1), twin);
}

MirrorPoses::Fit
MirrorPoses::fit(std::span<const Readouts> pairs, bool twin) const
{
  Fit f;
  f.twin = twin;
  f.residual = kNaN;
  struct Pt { double px, py, qx, qy, w; };
  std::vector<Pt> pts;
  for (const auto& [from, to] : pairs) {
    const std::size_t n = std::min({from->count(), to->count(),
                                    _twin.size()});
    for (std::size_t k = 0; k < n; ++k) {
      const std::size_t m = twin ? static_cast<std::size_t>(_twin[k]) : k;
      if (m >= n || _head[k]) { continue; }
      const double sp = from->keypoints[3 * k + 2];
      const double sq = to->keypoints[3 * m + 2];
      if (sp < _o.min_score || sq < _o.min_score) { continue; }
      pts.push_back({from->keypoints[3 * k], from->keypoints[3 * k + 1],
                     to->keypoints[3 * m], to->keypoints[3 * m + 1],
                     std::min(sp, sq)});
    }
  }
  const int all = static_cast<int>(pts.size());
  if (all < _o.min_points) { return f; }
  // Weighted least squares about the weighted centroids: A from the
  // cross moments, t from the centroids.
  auto solve = [&](const std::vector<Pt>& v, std::array<double, 6>& m,
                   double& spread) -> bool {
    double W = 0, cpx = 0, cpy = 0, cqx = 0, cqy = 0;
    for (const auto& p : v) {
      W += p.w;
      cpx += p.w * p.px;
      cpy += p.w * p.py;
      cqx += p.w * p.qx;
      cqy += p.w * p.qy;
    }
    if (W <= 0) { return false; }
    cpx /= W; cpy /= W; cqx /= W; cqy /= W;
    double sxx = 0, sxy = 0, syy = 0, ux = 0, uy = 0, vx = 0, vy = 0,
           q2 = 0;
    for (const auto& p : v) {
      const double x = p.px - cpx, y = p.py - cpy;
      const double X = p.qx - cqx, Y = p.qy - cqy;
      sxx += p.w * x * x;
      sxy += p.w * x * y;
      syy += p.w * y * y;
      ux += p.w * X * x;
      uy += p.w * X * y;
      vx += p.w * Y * x;
      vy += p.w * Y * y;
      q2 += p.w * (X * X + Y * Y);
    }
    const double det = sxx * syy - sxy * sxy;
    if (!(det > 1e-9 * (sxx + syy) * (sxx + syy)) || q2 <= 0) {
      return false;   // its points in a line: no map
    }
    const double a = (ux * syy - uy * sxy) / det;
    const double b = (uy * sxx - ux * sxy) / det;
    const double d = (vx * syy - vy * sxy) / det;
    const double e = (vy * sxx - vx * sxy) / det;
    m = {a, b, cqx - a * cpx - b * cpy, d, e, cqy - d * cpx - e * cpy};
    spread = std::sqrt(q2 / W);
    return true;
  };
  auto residual = [&](const std::vector<Pt>& v,
                      const std::array<double, 6>& m, double spread) {
    double W = 0, r2 = 0;
    for (const auto& p : v) {
      const double x = m[0] * p.px + m[1] * p.py + m[2] - p.qx;
      const double y = m[3] * p.px + m[4] * p.py + m[5] - p.qy;
      W += p.w;
      r2 += p.w * (x * x + y * y);
    }
    return std::sqrt(r2 / W) / spread;
  };
  // The first map from the points near the body in both readouts: one
  // misread far off (a wrist on the other figure) pulls a least-squares
  // map onto itself -- its own residual small, the rest's large -- so a
  // trim after it would not find it.
  std::vector<Pt> core = pts;
  {
    auto median = [](std::vector<double> v) {
      std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
      return v[v.size() / 2];
    };
    std::vector<double> px, py, qx, qy;
    for (const auto& p : pts) {
      px.push_back(p.px); py.push_back(p.py);
      qx.push_back(p.qx); qy.push_back(p.qy);
    }
    const double mpx = median(px), mpy = median(py);
    const double mqx = median(qx), mqy = median(qy);
    std::vector<double> dp, dq;
    for (const auto& p : pts) {
      dp.push_back(std::hypot(p.px - mpx, p.py - mpy));
      dq.push_back(std::hypot(p.qx - mqx, p.qy - mqy));
    }
    const double rp = 3 * median(dp), rq = 3 * median(dq);
    std::vector<Pt> near;
    for (int i = 0; i < all; ++i) {
      if (dp[i] <= rp && dq[i] <= rq) { near.push_back(pts[i]); }
    }
    if (static_cast<int>(near.size()) >= _o.min_points &&
        static_cast<int>(near.size()) * 10 >= all * 7) {
      core = std::move(near);
    }
  }
  double spread = 0;
  if (!solve(core, f.m, spread) && !solve(pts, f.m, spread)) { return f; }
  // Again without the points far off it (a wrist misread), up to three
  // times: a few points far enough off drag the first map so that one
  // trim does not find them.
  std::vector<Pt> kept = pts;
  std::array<double, 6> m = f.m;
  double sp = spread;
  for (int round = 0; round < 3; ++round) {
    std::vector<double> r;
    for (const auto& p : pts) {
      r.push_back(std::hypot(m[0] * p.px + m[1] * p.py + m[2] - p.qx,
                             m[3] * p.px + m[4] * p.py + m[5] - p.qy));
    }
    std::vector<double> sorted = r;
    std::nth_element(sorted.begin(), sorted.begin() + all / 2,
                     sorted.end());
    const double cut = std::max(2.5 * sorted[all / 2], 0.02 * sp);
    std::vector<Pt> next;
    for (int i = 0; i < all; ++i) {
      if (r[i] <= cut) { next.push_back(pts[i]); }
    }
    std::array<double, 6> m2{};
    double sp2 = 0;
    if (static_cast<int>(next.size()) < _o.min_points ||
        static_cast<int>(next.size()) * 10 < all * 7 ||
        !solve(next, m2, sp2)) {
      break;
    }
    const bool same = next.size() == kept.size();
    kept = std::move(next);
    m = m2;
    sp = sp2;
    if (same) { break; }
  }
  f.m = m;
  f.residual = residual(kept, m, sp);
  f.points = static_cast<int>(kept.size());
  // A map shrinking or growing past reason is no reflection.
  const double scale = std::sqrt(std::abs(f.m[0] * f.m[4] -
                                          f.m[1] * f.m[3]));
  if (!(scale > 0.2 && scale < 5)) { f.residual = kNaN; }
  return f;
}

double
MirrorPoses::residual_of(const Fit& f, const MirrorPerson& from,
                         const MirrorPerson& to) const
{
  const std::size_t n = std::min({from.count(), to.count(), _twin.size()});
  std::vector<double> r;
  double cx = 0, cy = 0;
  std::vector<std::pair<double, double>> qs;
  for (std::size_t k = 0; k < n; ++k) {
    const std::size_t m = f.twin ? static_cast<std::size_t>(_twin[k]) : k;
    if (m >= n || _head[k] || from.keypoints[3 * k + 2] < _o.min_score ||
        to.keypoints[3 * m + 2] < _o.min_score) {
      continue;
    }
    const double x = from.keypoints[3 * k], y = from.keypoints[3 * k + 1];
    const double X = to.keypoints[3 * m], Y = to.keypoints[3 * m + 1];
    r.push_back(std::hypot(f.m[0] * x + f.m[1] * y + f.m[2] - X,
                           f.m[3] * x + f.m[4] * y + f.m[5] - Y));
    qs.push_back({X, Y});
    cx += X;
    cy += Y;
  }
  if (static_cast<int>(r.size()) < _o.min_points) { return kNaN; }
  cx /= static_cast<double>(qs.size());
  cy /= static_cast<double>(qs.size());
  double spread = 0;
  for (const auto& [X, Y] : qs) {
    spread += (X - cx) * (X - cx) + (Y - cy) * (Y - cy);
  }
  spread = std::sqrt(spread / static_cast<double>(qs.size()));
  std::sort(r.begin(), r.end());
  r.resize(std::max<std::size_t>(1, r.size() * 4 / 5));
  double s2 = 0;
  for (double x : r) { s2 += x * x; }
  return spread > 0 ? std::sqrt(s2 / static_cast<double>(r.size())) / spread
                    : kNaN;
}

std::optional<std::pair<std::int64_t, std::int64_t>>
MirrorPoses::key_of(const MirrorPerson& a, const MirrorPerson& b) const
{
  if (a.track < 0 || b.track < 0 || a.track == b.track) {
    return std::nullopt;
  }
  return std::pair{std::min(a.track, b.track), std::max(a.track, b.track)};
}

void
MirrorPoses::push(MirrorFrame f)
{
  Pending p;
  p.frame = std::move(f);
  const auto& ps = p.frame.persons;
  const int n = static_cast<int>(ps.size());
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < n; ++j) {
      if (i == j) { continue; }
      const Fit t = fit(ps[i], ps[j], true);
      const Fit u = fit(ps[i], ps[j], false);
      // The better map is kept; the other, where it is clearly worse,
      // votes for this one.
      Fit best = t;
      if (!t.ok() || (u.ok() && u.residual < t.residual)) { best = u; }
      if (best.ok()) { p.fits[{i, j}] = best; }
      if (i > j) { continue; }
      auto key = key_of(ps[i], ps[j]);
      if (!key) { continue; }
      PairEvidence& ev = _pairs[*key];
      ++ev.shared;
      const Fit back = fit(ps[j], ps[i], true);
      const double r = std::min({t.ok() ? t.residual : 1e9,
                                 u.ok() ? u.residual : 1e9,
                                 back.ok() ? back.residual : 1e9});
      if (r < _o.good_fit) {
        ++ev.good;
        if (t.ok() && (!u.ok() || t.residual < 0.8 * u.residual)) {
          ++ev.twin_votes;
        } else if (u.ok() && (!t.ok() || u.residual < 0.8 * t.residual)) {
          ++ev.plain_votes;
        }
      }
      const float fi = face_score(ps[i]), fj = face_score(ps[j]);
      const bool i_first = ps[i].track == key->first;
      if (fi > fj * _o.face_ratio && fi >= _o.min_score) {
        ++(i_first ? ev.front_a : ev.front_b);
      } else if (fj > fi * _o.face_ratio && fj >= _o.min_score) {
        ++(i_first ? ev.front_b : ev.front_a);
      }
    }
  }
  _frames.push_back(std::move(p));
}

MirrorPerson
MirrorPoses::mapped(const MirrorPerson& back, const Fit& f, bool head) const
{
  MirrorPerson out = back;
  const std::size_t n = std::min(back.count(), _twin.size());
  std::fill(out.keypoints.begin(), out.keypoints.end(), 0.0F);
  float x1 = 1e30F, y1 = 1e30F, x2 = -1e30F, y2 = -1e30F;
  for (std::size_t k = 0; k < n; ++k) {
    const std::size_t m = f.twin ? static_cast<std::size_t>(_twin[k]) : k;
    const double x = back.keypoints[3 * k], y = back.keypoints[3 * k + 1];
    const float s = back.keypoints[3 * k + 2];
    const auto X = static_cast<float>(f.m[0] * x + f.m[1] * y + f.m[2]);
    const auto Y = static_cast<float>(f.m[3] * x + f.m[4] * y + f.m[5]);
    out.keypoints[3 * m] = X;
    out.keypoints[3 * m + 1] = Y;
    // A back view's head is a guess: not drawn.
    out.keypoints[3 * m + 2] = _head[m] && !head ? 0.0F : s;
    if (s >= _o.min_score && (head || !_head[m])) {
      x1 = std::min(x1, X);
      y1 = std::min(y1, Y);
      x2 = std::max(x2, X);
      y2 = std::max(y2, Y);
    }
  }
  if (x2 > x1 && y2 > y1) { out.box = {x1, y1, x2, y2}; }
  return out;
}

bool
MirrorPoses::fuse(MirrorPerson& front, const MirrorPerson& back,
                  const Fit& map, const Around& near)
{
  const std::size_t n = std::min({front.count(), back.count(),
                                  _twin.size()});
  // TURNED: the other faces the camera here (the dancer turned round),
  // the kept one shows its back. Its own body stands (read from the other
  // through a map, it was drawn off the body: the dancer moves, and no
  // one map holds across a turn); its FACE goes -- turned away it shows
  // none, and a face drawn would tell a pose's ControlNet it faced the
  // camera. Mended as any frame after.
  const float ff = face_score(front), fb = face_score(back);
  const bool turned = fb > ff * _o.face_ratio && fb >= _o.min_score;
  if (turned) {
    for (int k : _face) {
      if (static_cast<std::size_t>(k) < front.count()) {
        front.keypoints[3 * k + 2] = 0;
      }
    }
    front.changed = true;
    ++_stats.frames_turned;
  }
  // FACING: its own reading stands but where it missed a keypoint, or
  // SPIKED -- jumped away from the frames either side while the other's
  // twin, mapped, stayed with them (a hand read on the other figure's).
  const MirrorPerson p = mapped(back, map, false);
  const MirrorPerson* fa = near.front_before;
  const MirrorPerson* fz = near.front_after;
  const std::optional<MirrorPerson> pa =
      near.back_before ? std::optional(mapped(*near.back_before, map, false))
                       : std::nullopt;
  const std::optional<MirrorPerson> pz =
      near.back_after ? std::optional(mapped(*near.back_after, map, false))
                      : std::nullopt;
  const float diag = std::hypot(front.box[2] - front.box[0],
                                front.box[3] - front.box[1]);
  // Its own scale: a keypoint far less sure than its others is missed.
  std::vector<float> scores;
  for (std::size_t k = 0; k < n; ++k) {
    if (!_head[k]) { scores.push_back(front.keypoints[3 * k + 2]); }
  }
  float typical = 0;
  if (!scores.empty()) {
    std::nth_element(scores.begin(), scores.begin() + scores.size() / 2,
                     scores.end());
    typical = scores[scores.size() / 2];
  }
  const auto at = [](const MirrorPerson* m, std::size_t k, int c) {
    return m->keypoints[3 * k + c];
  };
  // A HAND NOT READ WHOLE -- more than five of its 21 points missed;
  // every one at 0 is the tidy stage's mark of a sprawled one
  // (pose-tidy.h) -- stays as read: a hidden hand, filled from the other,
  // floated off its wrist (la.MP4's frame 401: RTMW's hand taken out;
  // Sapiens 2's read by two points of 21, 19 filled -- on her back, up
  // her forearm), and one half filled mixed two readings (frame 184:
  // nine points down her leg). A fingertip or a few missed are filled.
  std::vector<bool> out(n, false);
  if (n == 133 || n == 308) {
    const std::size_t lh = n == 133 ? 91 : 21, rh = n == 133 ? 112 : 42;
    for (const std::size_t h : {lh, rh}) {
      int read = 0;
      for (std::size_t k = h; k < h + 21; ++k) {
        read += front.keypoints[3 * k + 2] >= _o.min_score ? 1 : 0;
      }
      for (std::size_t k = h; k < h + 21; ++k) { out[k] = read < 16; }
    }
  }
  for (std::size_t k = 0; k < n; ++k) {
    float* f = &front.keypoints[3 * k];
    const float* q = &p.keypoints[3 * k];
    if (_head[k] || out[k] || q[2] < _o.min_score) { continue; }
    if (f[2] < _o.min_score || f[2] < _o.missed_share * typical) {
      f[0] = q[0];
      f[1] = q[1];
      f[2] = std::max(f[2], _o.min_score);
      ++_stats.keypoints_filled;
      front.changed = true;
      continue;
    }
    if (!fa || !fz || !pa || !pz || fa->count() <= k || fz->count() <= k ||
        at(fa, k, 2) < _o.min_score || at(fz, k, 2) < _o.min_score ||
        pa->keypoints[3 * k + 2] < _o.min_score ||
        pz->keypoints[3 * k + 2] < _o.min_score) {
      continue;
    }
    const float mx = (at(fa, k, 0) + at(fz, k, 0)) / 2;
    const float my = (at(fa, k, 1) + at(fz, k, 1)) / 2;
    const float jump = std::hypot(f[0] - mx, f[1] - my);
    const float px = (pa->keypoints[3 * k] + pz->keypoints[3 * k]) / 2;
    const float py = (pa->keypoints[3 * k + 1] +
                      pz->keypoints[3 * k + 1]) / 2;
    const float twin_jump = std::hypot(q[0] - px, q[1] - py);
    if (jump > _o.spike_share * diag && twin_jump < jump / 3 &&
        std::hypot(q[0] - mx, q[1] - my) < jump / 2) {
      f[0] = q[0];
      f[1] = q[1];
      ++_stats.keypoints_corrected;
      front.changed = true;
    }
  }
  return turned;
}

MirrorFrame
MirrorPoses::pop()
{
  Pending p = std::move(_frames.front());
  _frames.pop_front();
  const int at = _popped++;
  // As read, for the frames after it (fused below).
  MirrorFrame read = p.frame;
  ++_stats.frames;
  auto& ps = p.frame.persons;
  const int n = static_cast<int>(ps.size());
  // A tracked pair's standing: paired, and which track is the front.
  auto standing = [&](const std::pair<std::int64_t, std::int64_t>& key)
      -> std::optional<std::int64_t> {
    auto it = _pairs.find(key);
    if (it == _pairs.end()) { return std::nullopt; }
    const PairEvidence& ev = it->second;
    const int votes = ev.front_a + ev.front_b;
    if (ev.shared < _o.min_pair_frames ||
        ev.good < _o.pair_share * ev.shared ||
        ev.good < _o.min_pair_frames || votes < _o.min_pair_frames ||
        std::max(ev.front_a, ev.front_b) < _o.front_share * votes) {
      return std::nullopt;
    }
    return ev.front_a >= ev.front_b ? key.first : key.second;
  };
  struct Cand { int front, back, strength; };
  std::vector<Cand> cands;
  for (int i = 0; i < n; ++i) {
    for (int j = i + 1; j < n; ++j) {
      if (auto key = key_of(ps[i], ps[j])) {
        auto f = standing(*key);
        if (!f) { continue; }
        const bool i_front = ps[i].track == *f;
        cands.push_back({i_front ? i : j, i_front ? j : i,
                         _pairs[*key].good});
        continue;
      }
      // Untracked: this frame alone -- a good map and a face clearly
      // more seen.
      auto a = p.fits.find({i, j}), b = p.fits.find({j, i});
      const double r = std::min(
          a != p.fits.end() ? a->second.residual : 1e9,
          b != p.fits.end() ? b->second.residual : 1e9);
      const float fi = face_score(ps[i]), fj = face_score(ps[j]);
      if (r < _o.good_fit &&
          std::max(fi, fj) > std::min(fi, fj) * _o.face_ratio &&
          std::max(fi, fj) >= _o.min_score) {
        cands.push_back({fi > fj ? i : j, fi > fj ? j : i, 0});
      }
    }
  }
  std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
    return a.strength > b.strength;
  });
  std::vector<bool> used(n, false), dropped(n, false);
  bool paired = false;
  for (const Cand& c : cands) {
    if (used[c.front] || used[c.back]) { continue; }
    used[c.front] = used[c.back] = true;
    dropped[c.back] = true;
    paired = true;
    auto key = key_of(ps[c.front], ps[c.back]);
    // The map back -> front: the pair's mostly fitting kind, unless this
    // frame's other kind fits far better.
    // Its readouts a few frames either side (the same two tracks), as
    // read: one map over them.
    std::vector<Readouts> around{{&ps[c.back], &ps[c.front]}};
    if (key) {
      const std::int64_t tb = ps[c.back].track, tf = ps[c.front].track;
      auto add = [&](const MirrorFrame& fr) {
        const MirrorPerson *b = nullptr, *f = nullptr;
        for (const auto& q : fr.persons) {
          if (q.track == tb) { b = &q; }
          if (q.track == tf) { f = &q; }
        }
        if (b && f) { around.push_back({b, f}); }
      };
      for (const auto& fr : _behind) { add(fr); }
      for (std::size_t a = 0; a < _frames.size() &&
                              a < static_cast<std::size_t>(_o.span); ++a) {
        add(_frames[a].frame);
      }
    }
    // The map that best takes THIS frame's readouts: over the window or
    // the frame alone, twins swapped or not -- across a turn a model
    // labels a back view now mirrored, now not.
    Fit use;
    use.residual = kNaN;
    double best = 1e9;
    for (const Fit& cand :
         {fit(around, true), fit(around, false),
          fit(ps[c.back], ps[c.front], true),
          fit(ps[c.back], ps[c.front], false)}) {
      if (!cand.ok()) { continue; }
      const double r = residual_of(cand, ps[c.back], ps[c.front]);
      if (std::isfinite(r) && r < best) {
        best = r;
        use = cand;
        use.residual = r;
      }
    }
    const int filled = _stats.keypoints_filled,
              turned0 = _stats.frames_turned,
              fixed = _stats.keypoints_corrected;
    if (use.ok() && use.residual < _o.good_fit) {
      // The two as read a frame either side (a spike is against them).
      Around near;
      if (key) {
        const std::int64_t tb = ps[c.back].track, tf = ps[c.front].track;
        auto find = [](const MirrorFrame& fr, std::int64_t t)
            -> const MirrorPerson* {
          for (const auto& q : fr.persons) {
            if (q.track == t) { return &q; }
          }
          return nullptr;
        };
        if (!_behind.empty()) {
          near.front_before = find(_behind.back(), tf);
          near.back_before = find(_behind.back(), tb);
        }
        if (!_frames.empty()) {
          near.front_after = find(_frames.front().frame, tf);
          near.back_after = find(_frames.front().frame, tb);
        }
      }
      const bool turned = fuse(ps[c.front], ps[c.back], use, near);
      if (key && !turned) { _last[*key] = {use, at}; }
    }
    p.note += std::format(
        "{}t{}<t{} {} {:.3f} face {:.2f}/{:.2f} f{} t{} c{}",
        p.note.empty() ? "" : "; ", ps[c.front].track, ps[c.back].track,
        use.twin ? "twin" : "plain", use.ok() ? use.residual : -1.0,
        face_score(ps[c.front]), face_score(ps[c.back]),
        _stats.keypoints_filled - filled, _stats.frames_turned - turned0,
        _stats.keypoints_corrected - fixed);
    if (key) {
      const int frames = ++_seen[*key];
      int best = 0;
      for (const auto& [k, v] : _seen) { best = std::max(best, v); }
      if (frames >= best) {
        _stats.front_track = ps[c.front].track;
        _stats.back_track = ps[c.back].track;
      }
    }
  }
  // A back readout whose front is not seen here: the front made from it
  // through the pair's last map, a few frames old at most.
  for (int i = 0; i < n; ++i) {
    if (used[i] || ps[i].track < 0) { continue; }
    for (const auto& [key, ev] : _pairs) {
      if (key.first != ps[i].track && key.second != ps[i].track) {
        continue;
      }
      auto f = standing(key);
      if (!f || *f == ps[i].track) { continue; }
      bool front_here = false;
      for (int j = 0; j < n; ++j) {
        front_here = front_here || ps[j].track == *f;
      }
      auto last = _last.find(key);
      if (front_here || last == _last.end() ||
          at - last->second.frame > _o.hold_frames) {
        continue;
      }
      ps[i] = mapped(ps[i], last->second.fit, false);
      ps[i].track = *f;
      ps[i].changed = true;
      used[i] = true;
      paired = true;
      ++_stats.made_frames;
      break;
    }
  }
  if (paired) { ++_stats.paired_frames; }
  _behind.push_back(std::move(read));
  if (_behind.size() > static_cast<std::size_t>(_o.span)) {
    _behind.pop_front();
  }
  MirrorFrame out;
  out.note = std::move(p.note);
  for (int i = 0; i < n; ++i) {
    if (!dropped[i]) { out.persons.push_back(std::move(ps[i])); }
  }
  return out;
}

}  // namespace valtz::plugin
