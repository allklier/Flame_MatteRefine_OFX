#include "render_chain.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <stdexcept>
#include <utility>

#include "ops/region_limit.h"
#include "runner_client.h"

namespace mr {
namespace ml {

namespace {
double msSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
}  // namespace

const char* segmentationModel(int segmentation) {
  return segmentation == kSegFull ? "birefnet" : "birefnet-lite";
}

SmartFillParams smartFillParams(const SmartFillUi& ui, double renderScale) {
  SmartFillParams p;
  p.subjectThreshold = ui.subjectThreshold;
  p.maxHoleFraction = std::max(ui.maxHolePercent, 0.0) / 100.0;
  p.rimPx *= renderScale;  // decision 6, as plugin 1's Fill Holes Rim px
  p.ringPx *= renderScale;
  p.bgReachPx *= renderScale;
  return p;
}

int temporalK(int framesIndex) { return framesIndex == kTemporal2 ? 2 : 1; }

int jumpSpan(int spanIndex) { return spanIndex == kJumpSpan2 ? 2 : spanIndex == kJumpSpan3 ? 3 : 1; }

JumpParams jumpParams(const JumpUi& ui) {
  JumpParams p;
  p.threshold = std::min(std::max(ui.threshold, 0.0), 1.0);
  p.minSizePercent = std::max(ui.minSizePercent, 0.0);
  p.maxSpan = jumpSpan(ui.span);
  p.motionGuard = ui.guards;
  return p;
}

int jumpSpanIndex(double frames) {
  const long f = std::lround(frames);  // NaN or out of range: clamped
  return f >= 3 ? kJumpSpan3 : f == 2 ? kJumpSpan2 : kJumpSpan1;
}

int neighbourReach(bool temporal, int temporalFrames, bool jumpRepair, int jumpSpanIndex) {
  return std::max(temporal ? temporalK(temporalFrames) : 0, jumpRepair ? jumpReach(jumpSpan(jumpSpanIndex)) : 0);
}

StabiliseParams temporalParams(const TemporalUi& ui, double renderScale) {
  StabiliseParams p;
  p.frames = temporalK(ui.frames);
  p.strength = std::min(std::max(ui.strength, 0.0), 1.0);
  p.bandPx = std::max(ui.bandPx, 0.0) * renderScale;  // decision 6
  return p;
}

namespace {
bool inRange(double time, const FrameRange& r) {
  return !r.valid || (time >= r.first - 1e-6 && time <= r.last + 1e-6);
}
}  // namespace

std::vector<int> neighbourOffsets(double t, int K, const FrameRange& r) {
  std::vector<int> o;
  for (int k = 1; k <= K; ++k)
    for (int s : {-k, k})
      if (inRange(t + s, r)) o.push_back(s);
  return o;
}

void framesNeededRange(double t, int K, const FrameRange& r, double* lo, double* hi) {
  *lo = t - std::max(K, 0);
  *hi = t + std::max(K, 0);
  if (r.valid) {
    *lo = std::max(*lo, r.first);
    *hi = std::min(*hi, r.last);
  }
  *lo = std::min(*lo, t);
  *hi = std::max(*hi, t);
}

void collectNeighbours(double t, int K, const FrameRange& r, int w, int h, const FrameFetcher& fetch, Neighbours* nb,
                       const std::function<bool()>& abort) {
  *nb = Neighbours();
  const size_t n = size_t(std::max(w, 0)) * size_t(std::max(h, 0));
  const std::vector<int> offsets = neighbourOffsets(t, K, r);
  nb->requested = int(offsets.size());
  std::vector<std::pair<int, FetchedFrame>> used;
  for (int k : offsets) {
    if (abort && abort()) {
      nb->aborted = true;
      break;
    }
    FetchedFrame f;
    const auto t0 = std::chrono::steady_clock::now();
    fetch(t + k, &f);
    nb->fetchMs += msSince(t0);
    NeighbourReport rep;
    rep.offset = k;
    rep.time = t + k;
    rep.w = f.w;
    rep.h = f.h;
    rep.components = f.components;
    rep.ms = f.ms;
    rep.note = f.note;
    char b[96];
    if (!f.image) {
      rep.status = f.error.empty() ? "no image" : "threw: " + f.error;
    } else if (!f.isFloat) {
      rep.status = "not float";
    } else if (f.components != 4) {
      std::snprintf(b, sizeof b, "%d channels (no matte)", f.components);
      rep.status = b;
    } else if (f.w != w || f.h != h) {
      std::snprintf(b, sizeof b, "size %dx%d, centre %dx%d", f.w, f.h, w, h);
      rep.status = b;
    } else if (f.matte.size() != n || (!f.matteOnly && f.rgb.size() != 3 * n)) {
      rep.status = "no pixels";
    } else {
      rep.status = "used";
      rep.used = true;
      used.emplace_back(k, std::move(f));
    }
    nb->report.push_back(rep);
  }
  std::sort(used.begin(), used.end(),
            [](const std::pair<int, FetchedFrame>& a, const std::pair<int, FetchedFrame>& b) { return a.first < b.first; });
  for (auto& u : used) {
    nb->offsets.push_back(u.first);
    nb->frames.push_back(std::move(u.second));
  }
}

void runTemporal(const float* matte, const float* rgb, int w, int h, const StabiliseParams& p, const Neighbours& nb,
                 float* out, StabiliseStats* stats, bool* aborted, const std::function<bool()>& abort,
                 const float* weight) {
  const size_t n = size_t(std::max(w, 0)) * size_t(std::max(h, 0));
  *aborted = false;
  if (stats) *stats = StabiliseStats();
  if (nb.offsets.size() != nb.frames.size()) throw std::invalid_argument("Temporal: neighbour list mismatch");
  auto used = [&](size_t i) { return std::abs(nb.offsets[i]) <= p.frames; };  // farther ones: Jump Repair's
  for (size_t i = 0; i < nb.frames.size(); ++i) {
    const FetchedFrame& f = nb.frames[i];
    if (!used(i)) continue;
    if (nb.offsets[i] == 0 || f.matte.size() != n || f.rgb.size() != 3 * n) {
      char b[128];
      std::snprintf(b, sizeof b, "Temporal: neighbour %+d has no %dx%d matte and picture", nb.offsets[i], w, h);
      throw std::invalid_argument(b);
    }
  }
  if (out != matte && n) std::copy(matte, matte + n, out);
  if (abort && abort()) {
    *aborted = true;
    return;
  }
  std::vector<TemporalFrame> frames;
  for (size_t i = 0; i < nb.frames.size(); ++i)
    if (used(i) && nb.offsets[i] < 0) frames.push_back({nb.frames[i].rgb.data(), nb.frames[i].matte.data()});
  const int centre = int(frames.size());
  frames.push_back({rgb, matte});
  for (size_t i = 0; i < nb.frames.size(); ++i)
    if (used(i) && nb.offsets[i] > 0) frames.push_back({nb.frames[i].rgb.data(), nb.frames[i].matte.data()});
  stabilise(frames.data(), int(frames.size()), centre, w, h, p, out, stats, weight);
  if (abort && abort()) {
    *aborted = true;
    if (out != matte && n) std::copy(matte, matte + n, out);
  }
}

void runJumpRepair(const float* matte, int w, int h, const JumpParams& p, const Neighbours& nb, float* out,
                   JumpStats* stats, std::vector<uint8_t>* marks) {
  const size_t n = size_t(std::max(w, 0)) * size_t(std::max(h, 0));
  if (nb.offsets.size() != nb.frames.size()) throw std::invalid_argument("Jump Repair: neighbour list mismatch");
  const float* frames[2 * kJumpReach + 1] = {nullptr};
  frames[kJumpReach] = matte;
  for (size_t i = 0; i < nb.frames.size(); ++i) {
    const int k = nb.offsets[i];
    if (k == 0 || std::abs(k) > kJumpReach) continue;
    if (nb.frames[i].matte.size() != n) {
      char b[128];
      std::snprintf(b, sizeof b, "Jump Repair: neighbour %+d has no %dx%d matte", k, w, h);
      throw std::invalid_argument(b);
    }
    frames[k + kJumpReach] = nb.frames[i].matte.data();
  }
  repairJumps(frames, w, h, p, out, stats, marks);
}

void RunnerSeg::segment(const float* rgb, int w, int h, float* mask) {
  const int S = kBiRefNetSize;
  ++calls;
  in_.resize(size_t(3) * S * S);
  out_.resize(size_t(S) * S);
  auto t = std::chrono::steady_clock::now();
  birefnetPrepare(rgb, w, h, in_.data());
  prepMs = msSince(t);
  t = std::chrono::steady_clock::now();
  client_.runFrame(model_, in_.data(), 3, S, S, out_.data(), 1);
  runMs = msSince(t);
  t = std::chrono::steady_clock::now();
  birefnetPostprocess(out_.data(), w, h, mask);
  postMs = msSince(t);
}

void runChain(const float* matte, const float* rgb, int w, int h, const ChainParams& p, SegRunner& seg,
              TileRunner& tiles, std::vector<float>* mid, std::vector<float>* out, ChainResult* r,
              const std::function<bool()>& abort, std::vector<float>* trimapOut, const std::function<void()>& between,
              std::vector<float>* temporalOut, std::vector<float>* jumpOut, std::vector<uint8_t>* jumpMarks) {
  const size_t n = size_t(std::max(w, 0)) * size_t(std::max(h, 0));
  *r = ChainResult();
  const Neighbours none;
  const float* centre = matte;  // Temporal's input: Jump Repair's output when it ran
  std::vector<float> jr;
  if (jumpMarks) jumpMarks->assign(n, kJumpNone);
  if (p.jumpRepair) {
    r->jRan = true;
    if (abort && abort()) {
      r->jAborted = true;  // passes the matte through
    } else {
      jr.resize(n);
      try {
        runJumpRepair(matte, w, h, jumpParams(p.jr), p.neighbours ? *p.neighbours : none, jr.data(), &r->jr,
                      jumpMarks);
        if (p.region) limitToRegion(matte, jr.data(), p.region, n);
        centre = jr.data();
      } catch (const std::exception& e) {
        r->jFailed = true;  // the step passes the matte through
        r->jError = e.what();
        if (jumpMarks) jumpMarks->assign(n, kJumpNone);
      }
    }
  }
  if (jumpOut) jumpOut->assign(centre, centre + n);
  const float* in = centre;  // Smart Fill's input: Temporal's output when it ran
  std::vector<float> tm;
  if (p.temporal) {
    r->tRan = true;
    tm.resize(n);
    try {
      runTemporal(centre, rgb, w, h, temporalParams(p.tm, p.renderScale), p.neighbours ? *p.neighbours : none,
                  tm.data(), &r->tm, &r->tAborted, abort, p.region);
      in = tm.data();
    } catch (const std::exception& e) {
      r->tFailed = true;  // the step passes the matte through
      r->tError = e.what();
    }
  }
  if (temporalOut) temporalOut->assign(in, in + n);
  mid->assign(in, in + n);
  if (p.smartFill) {
    r->sfRan = true;
    try {
      smartFill(in, rgb, w, h, smartFillParams(p.sf, p.renderScale), seg, mid->data(), &r->sf, abort);
      if (p.region) limitToRegion(in, mid->data(), p.region, n);
    } catch (const std::exception& e) {
      mid->assign(in, in + n);  // the core leaves out undefined after a throw
      r->sfFailed = true;
      r->sfError = e.what();
    }
  }
  if (between) between();
  out->assign(mid->begin(), mid->end());
  if (p.edgeRefine) {
    r->erRan = true;
    try {
      RefineParams er = p.er;
      er.weight = p.region;
      refineEdge(mid->data(), rgb, out->data(), w, h, er, tiles, &r->er, abort, trimapOut);
    } catch (const std::exception& e) {
      out->assign(mid->begin(), mid->end());
      r->erFailed = true;
      r->erError = e.what();
    }
  }
}

void markHoles(const float* matte, int w, int h, float solidAbove, const SmartFillStats& st,
               std::vector<uint8_t>* marks) {
  marks->assign(size_t(std::max(w, 0)) * size_t(std::max(h, 0)), kMarkNone);
  std::vector<size_t> stack;
  for (const HoleInfo& hi : st.holes) {
    const uint8_t m = hi.decision == HoleDecision::Filled        ? kMarkFilled
                      : hi.decision == HoleDecision::KeptRealGap ? kMarkKept
                                                                 : kMarkNone;
    if (m == kMarkNone || hi.sx < 0 || hi.sy < 0 || hi.sx >= w || hi.sy >= h) continue;
    const size_t s = size_t(hi.sy) * w + hi.sx;
    if ((*marks)[s] != kMarkNone || matte[s] >= solidAbove) continue;
    (*marks)[s] = m;
    stack.assign(1, s);
    while (!stack.empty()) {
      const size_t i = stack.back();
      stack.pop_back();
      const int x = int(i % size_t(w)), y = int(i / size_t(w));
      auto visit = [&](size_t j) {
        if ((*marks)[j] == kMarkNone && !(matte[j] >= solidAbove)) {  // NaN is not solid (as the core)
          (*marks)[j] = m;
          stack.push_back(j);
        }
      };
      if (x > 0) visit(i - 1);
      if (x + 1 < w) visit(i + 1);
      if (y > 0) visit(i - size_t(w));
      if (y + 1 < h) visit(i + size_t(w));
    }
  }
}

}  // namespace ml
}  // namespace mr
