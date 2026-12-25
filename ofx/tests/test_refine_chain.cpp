// The shared chain (ops/refine_chain.h) and the parameter table (ops/refine_params.h): the plugin's render()
// and the command line both use them.
// - table: rows in enum order, unique ids and op.key names, defaults inside the ranges, the defaults equal the
//   operations' own (where the plugin does not differ on purpose);
// - chain: bit for bit the operations called one by one, written out here as render() had them before the chain
//   was factored out, at render scale 1 and 0.5, with and without a Limit, for random settings.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "ops/clean_background.h"
#include "ops/contour_smooth.h"
#include "ops/edge_width.h"
#include "ops/fill_holes.h"
#include "ops/foreground_colour.h"
#include "ops/picture_softness.h"
#include "ops/refine_chain.h"
#include "ops/region_limit.h"
#include "ops/shrink_grow.h"
#include "ops/snap_to_image.h"
#include "ops/solid_core.h"
#include "ops/threads.h"
#include "synth.h"

using namespace mr;

namespace {
int failures = 0;
#define CHECK(c)                                            \
  do {                                                      \
    if (!(c)) {                                             \
      std::printf("FAIL line %d: %s\n", __LINE__, #c);      \
      ++failures;                                           \
    }                                                       \
  } while (0)

long differ(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.size() != b.size()) return -1;
  long n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += std::memcmp(&a[i], &b[i], 4) != 0;
  return n;
}

// render()'s chain as it was in plugin.cpp (branch f1-f4-region-defocus, 53449e0), param reads as arguments.
void reference(const RefineSettings& s, double scale, const std::vector<float>& matte, const std::vector<float>& rgb,
               const float* region, int w, int h, std::vector<float>* outMatte, std::vector<float>* outFg) {
  std::vector<float> r = matte;
  auto step = [&](std::vector<float> out) {
    if (region) limitToRegion(r.data(), out.data(), region, r.size());
    r = out;
  };
  std::vector<float> out(r.size());
  if (s.v[kCbEnable]) {
    CleanBackgroundParams p;
    p.maxIslandPercent = s.v[kCbMaxIsland];
    p.backgroundBelow = float(s.v[kCbBelow]);
    p.crushPx = s.v[kCbCrush] * scale;
    p.featherPx = s.v[kCbFeather] * scale;
    p.fringePx = 2.0 * scale;
    cleanBackground(r.data(), out.data(), w, h, p);
    step(out);
  }
  if (s.v[kFhEnable]) {
    FillHolesParams p;
    p.threshold = float(s.v[kFhThreshold]);
    p.maxHolePercent = s.v[kFhMaxHole];
    p.bridgePx = s.v[kFhBridge] * scale;
    p.rimPx = s.v[kFhRim] * scale;
    p.closedLeft = s.v[kFhClosedLeft] != 0;
    p.closedRight = s.v[kFhClosedRight] != 0;
    p.closedTop = s.v[kFhClosedTop] != 0;
    p.closedBottom = s.v[kFhClosedBottom] != 0;
    fillHoles(r.data(), out.data(), w, h, p);
    step(out);
  }
  if (s.v[kScEnable]) {
    SolidCoreParams p;
    p.depthPx = s.v[kScDepth] * scale;
    p.edgeAt = float(s.v[kScEdgeAt]);
    p.featherPx = s.v[kScFeather] * scale;
    solidCore(r.data(), out.data(), w, h, p);
    step(out);
  }
  if (s.v[kCsEnable]) {
    ContourSmoothParams p;
    p.smoothPx = s.v[kCsSmooth] * scale;
    p.maxShiftPx = s.v[kCsMaxShift] * scale;
    p.cornerDeg = s.v[kCsCorner];
    p.edgeAt = float(s.v[kCsEdgeAt]);
    contourSmooth(r.data(), out.data(), w, h, p);
    step(out);
  }
  if (s.v[kSgEnable]) {
    ShrinkGrowParams p;
    p.amountPx = s.v[kSgAmount] * scale;
    shrinkGrow(r.data(), out.data(), w, h, p);
    step(out);
  }
  if (s.v[kEwEnable]) {
    EdgeWidthParams p;
    p.widthPx = s.v[kEwWidth] * scale;
    p.amount = s.v[kEwMix];
    std::vector<float> target(r.size());
    if (s.v[kEwMatch]) measurePictureSoftness(r.data(), rgb.data(), w, h, SoftnessParams(), target.data());
    edgeWidth(r.data(), out.data(), w, h, p, nullptr, s.v[kEwMatch] ? target.data() : nullptr);
    step(out);
  }
  if (s.v[kSnEnable]) {
    SnapParams p;
    p.radiusPx = s.v[kSnRadius] * scale;
    p.bandPx = s.v[kSnBand] * scale;
    p.detail = s.v[kSnDetail];
    p.fromPicture = s.v[kSnFromPicture];
    snapToImage(r.data(), rgb.data(), out.data(), w, h, p);
    step(out);
  }
  outFg->clear();
  if (s.v[kFgEnable]) {
    FgParams p;
    p.smoothness = s.v[kFgSmoothness];
    p.extendPx = s.v[kFgExtend] * scale;
    p.ignoreOuterPx = (s.v[kFgIgnore] + (s.v[kSgEnable] ? std::fmax(0.0, s.v[kSgAmount]) : 0.0)) * scale;
    p.mix = float(s.v[kFgMix]);
    outFg->resize(rgb.size());
    foregroundColour(rgb.data(), r.data(), outFg->data(), w, h, p);
    if (region) limitToRegion(rgb.data(), outFg->data(), region, r.size(), 3);
  }
  *outMatte = r;
}

void testTable() {
  std::set<std::string> ids, names, ops;
  for (int i = 0; i < kRefineOpCount; ++i) ops.insert(refineOp(i).op);
  for (int i = 0; i < kRefineParamCount; ++i) {
    const RefineParamInfo& p = refineParam(i);
    CHECK(p.index == i);
    CHECK(ids.insert(p.id).second);
    CHECK(names.insert(std::string(p.op) + "." + p.key).second);
    CHECK(ops.count(p.op) == 1);
    CHECK(p.def >= p.min && p.def <= p.max && p.min < p.max);
    CHECK(!p.isBool || (p.min == 0 && p.max == 1));
    CHECK(*p.hint && *p.label);
  }
  const RefineSettings s;
  CHECK(s.on(kFhEnable));  // the only operation on by default
  for (int i : {kCbEnable, kScEnable, kCsEnable, kSgEnable, kEwEnable, kSnEnable, kFgEnable}) CHECK(s.v[i] == 0);
  const CleanBackgroundParams cb;
  CHECK(s[kCbMaxIsland] == cb.maxIslandPercent && float(s[kCbBelow]) == cb.backgroundBelow &&
        s[kCbCrush] == cb.crushPx && s[kCbFeather] == cb.featherPx);
  const ContourSmoothParams cs;
  CHECK(s[kCsSmooth] == cs.smoothPx && s[kCsMaxShift] == cs.maxShiftPx && s[kCsCorner] == cs.cornerDeg &&
        float(s[kCsEdgeAt]) == cs.edgeAt);
  const SnapParams sn;
  CHECK(s[kSnRadius] == sn.radiusPx && s[kSnBand] == sn.bandPx && s[kSnDetail] == sn.detail &&
        s[kSnFromPicture] == sn.fromPicture);
  std::printf("table: %d params, %zu operations\n", int(kRefineParamCount), ops.size());
}

void testChain() {
  std::mt19937 rng(7);
  const int w = 480, h = 270;
  int cases = 0, changed = 0;
  for (const char* scene : {"all", "defocus"}) {
    const synth::Scene sc = synth::make(scene, w, h);
    std::vector<float> region(sc.matte.size());
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) region[size_t(y) * w + x] = std::fmin(1.0f, std::fmax(0.0f, (x - 150) / 100.0f));
    for (double scale : {1.0, 0.5})
      for (int k = 0; k < 8; ++k) {
        RefineSettings s;
        for (int i = 0; i < kRefineParamCount; ++i) {
          const RefineParamInfo& p = refineParam(i);
          const double u = (rng() % 1001) / 1000.0;
          if (p.isBool)
            s.v[i] = k < 2 ? 1.0 : double(u < 0.6);
          else if (k >= 2)
            s.v[i] = std::fmin(p.max, std::fmax(p.min, p.displayMin + u * (p.displayMax - p.displayMin)));
        }
        const float* reg = k % 2 ? region.data() : nullptr;
        std::vector<float> want, wantFg;
        reference(s, scale, sc.matte, sc.rgb, reg, w, h, &want, &wantFg);
        const RefineOutput got = refineChain(sc.matte, sc.rgb, reg, w, h, s, scale);
        const long dm = differ(got.matte, want), df = differ(got.fg, wantFg);
        if (dm || df) std::printf("scene %s scale %g case %d: matte %ld, fg %ld values differ\n", scene, scale, k, dm, df);
        CHECK(dm == 0 && df == 0);
        changed += differ(want, sc.matte) > 0;
        ++cases;
      }
  }
  CHECK(changed > cases / 2);  // not a test of doing nothing
  std::printf("chain: %d cases equal the operations one by one\n", cases);
}

void testNeedsPictureAndThreads() {
  RefineSettings s;
  CHECK(!refineNeedsPicture(s));
  s.v[kEwMatch] = 1;
  CHECK(!refineNeedsPicture(s));  // Match Picture without Edge Width reads nothing
  s.v[kEwEnable] = 1;
  CHECK(refineNeedsPicture(s));
  for (int i : {kSnEnable, kFgEnable}) {
    RefineSettings t;
    t.v[i] = 1;
    CHECK(refineNeedsPicture(t));
  }
  // The thread limit changes the thread count, never the result.
  for (int i : {kCbEnable, kFhEnable, kScEnable, kCsEnable, kSgEnable, kEwEnable, kSnEnable, kFgEnable}) s.v[i] = 1;
  const synth::Scene sc = synth::make("all", 480, 270);
  const RefineOutput a = refineChain(sc.matte, sc.rgb, nullptr, sc.w, sc.h, s, 1.0);
  for (int n : {1, 3}) {
    setThreadLimit(n);
    CHECK(hardwareThreads() == n);
    const RefineOutput b = refineChain(sc.matte, sc.rgb, nullptr, sc.w, sc.h, s, 1.0);
    CHECK(differ(a.matte, b.matte) == 0 && differ(a.fg, b.fg) == 0);
  }
  setThreadLimit(0);
}

void testAnalysis() {
  const synth::Scene sc = synth::make("all", 960, 540);
  AnalysisResult r;
  analyzeFrame(sc.matte.data(), sc.w, sc.h, &r);
  RefineSettings s;
  CHECK(forEachAnalyzed(r, 0.5, [&](RefineParam p, double v) { s.v[p] = v; }));
  CHECK(s.on(kCbEnable) == r.cleanEnable && s.on(kFhEnable) == r.fillEnable && s.on(kScEnable) == r.coreEnable);
  CHECK(float(s[kFhThreshold]) == r.fill.threshold && s[kFhMaxHole] == r.fill.maxHolePercent);
  CHECK(s[kCbCrush] == r.clean.crushPx / 0.5 && s[kScDepth] == r.core.depthPx / 0.5);  // decision 6
  const std::vector<float> flat(sc.matte.size(), 1.0f);
  AnalysisResult c;
  analyzeFrame(flat.data(), sc.w, sc.h, &c);
  int calls = 0;
  CHECK(!forEachAnalyzed(c, 1.0, [&](RefineParam, double) { ++calls; }));
  CHECK(calls == 0);
}
}  // namespace

int main() {
  testTable();
  testChain();
  testNeedsPictureAndThreads();
  testAnalysis();
  if (failures) {
    std::printf("%d FAILED\n", failures);
    return 1;
  }
  std::printf("refine_chain: all passed\n");
  return 0;
}
