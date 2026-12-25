#include "ops/refine_chain.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "ops/clean_background.h"
#include "ops/contour_smooth.h"
#include "ops/edge_width.h"
#include "ops/fill_holes.h"
#include "ops/foreground_colour.h"
#include "ops/picture_softness.h"
#include "ops/region_limit.h"
#include "ops/shrink_grow.h"
#include "ops/snap_to_image.h"
#include "ops/solid_core.h"

namespace mr {

bool refineNeedsPicture(const RefineSettings& s) {
  return s.on(kSnEnable) || s.on(kFgEnable) || (s.on(kEwEnable) && s.on(kEwMatch));
}

RefineOutput refineChain(const std::vector<float>& matte, const std::vector<float>& rgb, const float* region,
                         int w, int h, const RefineSettings& s, double scale) {
  // With a Limit each op writes to opOut (its input stays in result), the blend goes into opOut, then
  // the two swap: one pass per op, no copy.
  std::vector<float> opOut(region ? matte.size() : 0);
  auto opEnd = [&](std::vector<float>& v) {
    if (!region) return;
    limitToRegion(v.data(), opOut.data(), region, v.size());
    v.swap(opOut);
  };
  // The operations, in their fixed order (decision 3).
  RefineOutput o;
  o.matte = matte;
  std::vector<float>& result = o.matte;
  std::string& opLog = o.log;
  auto since = [](std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  };
  if (s.on(kCbEnable)) {
    CleanBackgroundParams p;
    p.maxIslandPercent = s[kCbMaxIsland];
    p.backgroundBelow = float(s[kCbBelow]);
    p.crushPx = s[kCbCrush] * scale;
    p.featherPx = s[kCbFeather] * scale;
    p.fringePx *= scale;
    CleanBackgroundStats st;
    const auto c0 = std::chrono::steady_clock::now();
    cleanBackground(result.data(), region ? opOut.data() : result.data(), w, h, p, &st);
    opEnd(result);
    char b[200];
    std::snprintf(b, sizeof b, " clean [island=%.3g%% below=%.3g crush=%.3g/%.3g] %.1f ms (%d islands, %lld px removed, %lld crushed)",
                  p.maxIslandPercent, p.backgroundBelow, p.crushPx, p.featherPx, since(c0),
                  st.islandsRemoved, st.pixelsRemoved, st.pixelsCrushed);
    opLog += b;
  }
  if (s.on(kFhEnable)) {
    FillHolesParams p;
    p.threshold = float(s[kFhThreshold]);
    p.maxHolePercent = s[kFhMaxHole];
    p.bridgePx = s[kFhBridge] * scale;  // decision 6
    p.rimPx = s[kFhRim] * scale;
    p.closedLeft = s.on(kFhClosedLeft);
    p.closedRight = s.on(kFhClosedRight);
    p.closedTop = s.on(kFhClosedTop);
    p.closedBottom = s.on(kFhClosedBottom);
    FillHolesStats st;
    const auto f0 = std::chrono::steady_clock::now();
    fillHoles(result.data(), region ? opOut.data() : result.data(), w, h, p, &st);
    opEnd(result);
    char b[400];
    std::snprintf(b, sizeof b,
                  " fillHoles [thr=%.3g max=%.3g%% bridge=%.3g rim=%.3g closed=%s%s%s%s] %.1f ms "
                  "(%d filled, %d too large, %d notches kept, %lld px changed; %.2f%% below "
                  "thr, %.2f%% outside)",
                  p.threshold, p.maxHolePercent, p.bridgePx, p.rimPx, p.closedLeft ? "L" : "",
                  p.closedRight ? "R" : "", p.closedTop ? "T" : "", p.closedBottom ? "B" : "",
                  since(f0),
                  st.holesFilled, st.holesTooLarge, st.notchesKept, st.pixelsChanged,
                  100.0 * st.belowThreshold / std::max<size_t>(matte.size(), 1),
                  100.0 * st.outsidePixels / std::max<size_t>(matte.size(), 1));
    opLog += b;
  }
  if (s.on(kScEnable)) {
    SolidCoreParams p;
    p.depthPx = s[kScDepth] * scale;  // decision 6
    p.edgeAt = float(s[kScEdgeAt]);
    p.featherPx = s[kScFeather] * scale;
    SolidCoreStats st;
    const auto c0 = std::chrono::steady_clock::now();
    solidCore(result.data(), region ? opOut.data() : result.data(), w, h, p, &st);
    opEnd(result);
    char b[160];
    std::snprintf(b, sizeof b,
                  " solidCore [depth=%.3g feather=%.3g edge=%.3g] %.1f ms (%lld px changed)",
                  p.depthPx, p.featherPx, p.edgeAt,
                  since(c0),
                  st.pixelsChanged);
    opLog += b;
  }
  if (s.on(kCsEnable)) {
    ContourSmoothParams p;
    p.smoothPx = s[kCsSmooth] * scale;
    p.maxShiftPx = s[kCsMaxShift] * scale;
    p.cornerDeg = s[kCsCorner];
    p.edgeAt = float(s[kCsEdgeAt]);
    ContourSmoothStats st;
    const auto c0 = std::chrono::steady_clock::now();
    contourSmooth(result.data(), region ? opOut.data() : result.data(), w, h, p, &st);
    opEnd(result);
    char b[200];
    std::snprintf(b, sizeof b, " smooth [%.3g px, max %.3g, corner %.3g, edge %.3g] %.1f ms (%lld px changed%s)",
                  p.smoothPx, p.maxShiftPx, p.cornerDeg, p.edgeAt, since(c0), st.pixelsChanged,
                  st.skipped ? ", SKIPPED: noisy matte" : "");
    opLog += b;
  }
  double growPx = 0.0;  // the matte was grown this much (user units): Edge Colour Unmix ignores it
  if (s.on(kSgEnable)) {
    ShrinkGrowParams p;
    p.amountPx = s[kSgAmount] * scale;
    growPx = std::max(0.0, s[kSgAmount]);
    ShrinkGrowStats st;
    const auto c0 = std::chrono::steady_clock::now();
    shrinkGrow(result.data(), region ? opOut.data() : result.data(), w, h, p, &st);
    opEnd(result);
    char b[160];
    std::snprintf(b, sizeof b, " shrinkGrow [%.3g px] %.1f ms (%d passes, %lld px changed)",
                  p.amountPx, since(c0), st.passes, st.pixelsChanged);
    opLog += b;
  }
  const bool ewOn = s.on(kEwEnable), ewMatch = ewOn && s.on(kEwMatch);
  const bool snOn = s.on(kSnEnable), fgOn = s.on(kFgEnable);
  if (ewOn) {
    EdgeWidthParams p;
    p.widthPx = s[kEwWidth] * scale;
    p.amount = s[kEwMix];
    EdgeWidthStats st;
    const auto c0 = std::chrono::steady_clock::now();
    // Match Picture (F4, docs/defocus_match.md): the target width per edge from the picture's own edge
    // softness, in pixels of this render (so proxies match, decision 6); where the picture cannot be
    // measured the matte keeps its width. Analysis only: the picture as it arrives (decision 24).
    std::vector<float> target;
    SoftnessStats ss;
    if (ewMatch) {
      target.resize(result.size());
      measurePictureSoftness(result.data(), rgb.data(), w, h, SoftnessParams(), target.data(), nullptr, &ss);
    }
    edgeWidth(result.data(), region ? opOut.data() : result.data(), w, h, p, &st,
              ewMatch ? target.data() : nullptr);
    opEnd(result);
    char b[240];
    if (ewMatch)
      std::snprintf(b, sizeof b,
                    " edgeWidth [match picture: %lld/%lld edge px with a target, median %.3g px; mix %.3g] %.1f ms "
                    "(%lld px changed)",
                    ss.targets, ss.contour, ss.medianTarget, p.amount, since(c0), st.pixelsChanged);
    else
      std::snprintf(b, sizeof b, " edgeWidth [%.3g px, mix %.3g] %.1f ms (%lld px changed)", p.widthPx, p.amount,
                    since(c0), st.pixelsChanged);
    opLog += b;
  }
  if (snOn) {
    SnapParams p;
    p.radiusPx = s[kSnRadius] * scale;
    p.bandPx = s[kSnBand] * scale;
    p.detail = s[kSnDetail];
    p.fromPicture = s[kSnFromPicture];
    SnapStats st;
    const auto c0 = std::chrono::steady_clock::now();
    snapToImage(result.data(), rgb.data(), result.data(), w, h, p, &st, region);  // its own weight
    char b[200];
    std::snprintf(b, sizeof b, " snap [r %.3g, band %.3g, detail %.3g, picture %.3g] %.1f ms (%lld px changed, max %.3f)",
                  p.radiusPx, p.bandPx, p.detail, p.fromPicture, since(c0), st.pixelsChanged, st.maxChange);
    opLog += b;
  }
  // Edge Colour Unmix (foreground_colour) changes the picture, not the matte: View Picture.
  std::vector<float>& fg = o.fg;
  if (fgOn) {
    FgParams p;
    p.smoothness = s[kFgSmoothness];
    p.extendPx = s[kFgExtend] * scale;
    // Decision 26: a grown matte holds old-background pixels as "solid": ignore that much more.
    p.ignoreOuterPx = (s[kFgIgnore] + growPx) * scale;
    p.mix = float(s[kFgMix]);
    FgStats st;
    fg.resize(rgb.size());
    const auto c0 = std::chrono::steady_clock::now();
    foregroundColour(rgb.data(), result.data(), fg.data(), w, h, p, &st);
    if (region) limitToRegion(rgb.data(), fg.data(), region, size_t(w) * h, 3);  // the picture outside
    char b[160];
    std::snprintf(b, sizeof b,
                  " fgColour [smooth %.3g, extend %.3g, ignore %.3g, mix %.3g] %.1f ms (%lld edge px, %lld ignored)",
                  p.smoothness, p.extendPx, p.ignoreOuterPx, p.mix, since(c0), st.edgePixels,
                  st.ignoredPixels);
    opLog += b;
  }
  return o;
}

void showChangesPixel(float m, float a, float* rgb) {
  const float d = a - m;
  if (d >= 0.0f) {
    rgb[0] = rgb[2] = m * (1.0f - d) + d;
    rgb[1] = m * (1.0f - d);
  } else {
    rgb[0] = rgb[2] = a;
    rgb[1] = std::min(1.0f, a - d);
  }
}

}  // namespace mr
