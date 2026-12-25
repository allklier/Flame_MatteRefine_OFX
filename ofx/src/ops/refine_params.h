// Matte Refine's operation parameters: ONE table for the plugin (plugin.cpp describes and reads its
// params from it), the command line (ofx/cli, docs/cli.md) and the chain (refine_chain.h).
#pragma once

#include "ops/analyze_frame.h"

namespace mr {

// In chain order (Edge At and friends in the node's row order). The index into RefineSettings::v and the
// table; not stored anywhere.
enum RefineParam {
  kCbEnable, kCbMaxIsland, kCbBelow, kCbCrush, kCbFeather,
  kFhEnable, kFhThreshold, kFhMaxHole, kFhBridge, kFhRim,
  kFhClosedLeft, kFhClosedRight, kFhClosedTop, kFhClosedBottom,
  kScEnable, kScDepth, kScFeather, kScEdgeAt,
  kCsEnable, kCsSmooth, kCsMaxShift, kCsCorner, kCsEdgeAt,
  kSgEnable, kSgAmount,
  kEwEnable, kEwWidth, kEwMix, kEwMatch,
  kSnEnable, kSnRadius, kSnBand, kSnDetail, kSnFromPicture,
  kFgEnable, kFgSmoothness, kFgExtend, kFgIgnore, kFgMix,
  kRefineParamCount
};

struct RefineParamInfo {
  RefineParam index;
  const char* id;     // the OFX param name; stored in setups: never rename
  const char* op;     // the command line's name is op.key ("clean.maxIsland"); a contract with callers
  const char* key;
  const char* label;  // on the node
  const char* unit;   // "px" (full-resolution pixels, scaled with the render scale, decision 6), "%", "deg", ""
  bool isBool;
  double def, min, max;         // a bool: 0 / 1
  double displayMin, displayMax;  // the slider
  int digits;
  double increment;
  const char* hint;
};

const RefineParamInfo& refineParam(int index);

// Operation names in chain order, for the command line's help: op ("clean") and the node's group label.
struct RefineOpInfo {
  const char* op;
  const char* label;
};
constexpr int kRefineOpCount = 8;
const RefineOpInfo& refineOp(int index);

// One value per parameter (a bool: 0 or 1), pixel sizes in full-resolution pixels. Starts at the defaults.
struct RefineSettings {
  double v[kRefineParamCount];
  RefineSettings();
  double operator[](RefineParam p) const { return v[p]; }
  bool on(RefineParam p) const { return v[p] != 0.0; }
};

// Analyze Frame's suggestion as settings: false (nothing changed) when the analysis has no confidence
// (constant, no subject, noisy, too small). scale: the analysed frame's render scale (decision 6).
// set(p, value) is called for every control Analyze sets, in the node's order.
template <class F>
bool forEachAnalyzed(const AnalysisResult& r, double scale, F set) {
  if (r.constantMatte || r.noSubject || r.noisy || r.tooSmall) return false;
  const double sc = scale > 0.0 ? scale : 1.0;
  set(kCbEnable, double(r.cleanEnable));
  set(kCbMaxIsland, r.clean.maxIslandPercent);
  set(kCbBelow, double(r.clean.backgroundBelow));
  set(kCbCrush, r.clean.crushPx / sc);
  set(kFhEnable, double(r.fillEnable));
  set(kFhThreshold, double(r.fill.threshold));
  set(kFhMaxHole, r.fill.maxHolePercent);
  set(kFhBridge, r.fill.bridgePx / sc);
  set(kFhRim, r.fill.rimPx / sc);
  set(kFhClosedLeft, double(r.fill.closedLeft));
  set(kFhClosedRight, double(r.fill.closedRight));
  set(kFhClosedTop, double(r.fill.closedTop));
  set(kFhClosedBottom, double(r.fill.closedBottom));
  set(kScEnable, double(r.coreEnable));
  set(kScDepth, r.core.depthPx / sc);
  set(kScEdgeAt, double(r.core.edgeAt));
  set(kScFeather, r.core.featherPx / sc);
  return true;
}

}  // namespace mr
