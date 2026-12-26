// De-veil system test: loads PlateTools.ofx in Matte Merge's Flame-like host (ofx/merge/systest/ofx_host.h),
// drives the bundle's second effect (com.janklier.deveil) and renders a synthetic veiled scene through it.
// Checks: describe (clips, masks, grouping, Flame layout: columns of <= 5 rows, labels <= 15 characters, at
// most 6 exposed controls), defaults (Amount 0 = the picture unchanged), the rendered RGB equals deveilFrame()
// called directly (Colour, Auto, Auto Amount, Veil Ref, no Region), outside the Region bit for bit, alpha =
// the source alpha, the views and the output colourspace answers (Auto / Bypass), the pass-through footer
// (Veil Ref chosen, nothing connected), the scene-linear request in clip preferences (log), Collect Logs.
// Usage: deveil_systest <PlateTools.ofx> <scratch HOME folder>
#include <sys/stat.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "deveil.h"
#include "deveil_ui.h"
#include "ofxParam.h"
#include "ofx_host.h"

namespace {
int failures = 0;
#define CHECK(c)                                                \
  do {                                                          \
    if (!(c)) {                                                 \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);  \
      ++failures;                                               \
    }                                                           \
  } while (0)

using namespace systest;
namespace pm = mr::plate;
namespace dv = mr::plate::deveil;

const char* kOcio = R"(ocio_profile_version: 2.4
colorspaces:
  - !<ColorSpace>
    name: ACEScg
    encoding: scene-linear
  - !<ColorSpace>
    name: Matte
    aliases: [adsk:matte_data]
    encoding: data
)";

double clamp01(double v) { return std::min(1.0, std::max(0.0, v)); }

// Foliage (green, deep shadows, a highlight above 1) veiled by V at amount 0.35 inside a soft tree matte, in
// front of a veil-coloured sky and hazy hills; the source alpha is an unrelated soft ramp (must pass through);
// the veil reference is a box in the sky.
struct Scene {
  int w, h;
  std::vector<float> F, alpha, region, ref;
};
const float kV[3] = {0.55f, 0.62f, 0.75f};
Scene makeScene(int w, int h) {
  Scene s{w, h, {}, {}, {}, {}};
  const size_t n = size_t(w) * h;
  s.F.resize(n * 3);
  s.alpha.resize(n);
  s.region.resize(n);
  s.ref.assign(n, 0.0f);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const size_t i = size_t(y) * w + x;
      const double fx = double(x) / w, fy = double(y) / h;
      const double m = clamp01(0.5 - (std::hypot((fx - 0.5) * w, (fy - 0.65) * h) - 0.28 * h) / 2.0);
      s.region[i] = float(m);
      s.alpha[i] = float(fx);
      const double t = 0.5 + 0.5 * std::sin(0.31 * x) * std::cos(0.23 * y);
      double j[3] = {0.03 + 0.06 * t, 0.07 + 0.14 * t, 0.02 + 0.04 * t};
      if (((x * 7 + y * 13) % 12) == 0) j[0] = 0.002, j[1] = 0.004, j[2] = 0.001;
      if (std::hypot(fx - 0.45, fy - 0.6) < 0.01) j[0] = j[1] = j[2] = 3.0;
      for (int c = 0; c < 3; ++c) {
        const double bg = fy < 0.3 ? kV[c] : 0.15 * (0.05 + 0.03 * std::sin(0.05 * x + c)) + 0.85 * kV[c];
        s.F[3 * i + c] = float(m * (0.65 * j[c] + 0.35 * kV[c]) + (1 - m) * bg);
      }
      if (fx > 0.1 && fx < 0.3 && fy > 0.05 && fy < 0.2) s.ref[i] = 1.0f;
    }
  return s;
}

Feed rgbaFeed(const std::vector<float>* rgb, const std::vector<float>* alpha) {
  return Feed{[rgb, alpha](int, int w, int h, std::vector<float>& o) {
                for (size_t i = 0; i < size_t(w) * h; ++i) {
                  o[i * 4] = (*rgb)[i * 3];
                  o[i * 4 + 1] = (*rgb)[i * 3 + 1];
                  o[i * 4 + 2] = (*rgb)[i * 3 + 2];
                  o[i * 4 + 3] = alpha ? (*alpha)[i] : 1.0f;
                }
              },
              4};
}
Feed alphaFeed(const std::vector<float>* m) {
  return Feed{[m](int, int, int, std::vector<float>& o) { o = *m; }, 1};
}

struct Direct {
  std::vector<float> rgb, floored;
  pm::DeveilInfo info;
};
Direct direct(const Scene& s, const dv::UiValues& ui, bool region, bool ref) {
  Direct d;
  const size_t n = size_t(s.w) * s.h;
  d.rgb.resize(n * 3);
  d.floored.assign(n, 0.0f);
  pm::DeveilViews v;
  v.floored = d.floored.data();
  pm::deveilFrame(s.F.data(), region ? s.region.data() : nullptr, ref ? s.ref.data() : nullptr, s.w, s.h,
                  dv::toDeveilParams(ui, 1.0), d.rgb.data(), v, &d.info);
  return d;
}

long diff(const Rendered& r, const std::vector<float>& want, int c, int stride = 1, int wc = 0) {
  long n = 0;
  for (int row = 0; row < r.h; ++row)
    for (int x = 0; x < r.w; ++x)
      if (std::memcmp(&r.px(x, row)[c], &want[(size_t(row) * r.w + x) * stride + wc], sizeof(float)) != 0) ++n;
  return n;
}
long diffRgb(const Rendered& r, const std::vector<float>& rgb) {
  return diff(r, rgb, 0, 3, 0) + diff(r, rgb, 1, 3, 1) + diff(r, rgb, 2, 3, 2);
}
// RGB values differing from the input where the region is 0.
long outsideChanged(const Rendered& r, const Scene& s) {
  long n = 0;
  for (int row = 0; row < r.h; ++row)
    for (int x = 0; x < r.w; ++x) {
      const size_t i = size_t(row) * r.w + x;
      if (s.region[i] != 0.0f) continue;
      for (int c = 0; c < 3; ++c) n += std::memcmp(&r.px(x, row)[c], &s.F[3 * i + c], sizeof(float)) != 0;
    }
  return n;
}

void checkLayout(Host& host) {
  std::vector<std::pair<std::string, int>> cols;
  int exposed = 0;
  for (const auto& p : host.descriptor().params.list) {
    if (p->type == kOfxParamTypeGroup) {
      cols.push_back({p->props.getStr(kOfxPropLabel), 0});
      continue;
    }
    if (p->type == kOfxParamTypePage) continue;
    CHECK(!p->props.getStr(kOfxParamPropParent).empty());
    if (cols.empty()) cols.push_back({"(none)", 0});
    cols.back().second += p->type == kOfxParamTypeChoice ? 2 : 1;
    if (p->type == kOfxParamTypeDouble) {
      CHECK(p->props.getInt(kOfxParamPropDigits) >= 1);
      CHECK(p->props.getDbl(kOfxParamPropIncrement) > 0);
    }
    CHECK(p->props.getStr(kOfxPropLabel).size() <= 15);
    if (cols.back().first != "Support" && p->name != "version") ++exposed;
  }
  std::printf("layout:");
  for (const auto& c : cols) {
    std::printf(" %s (%d rows)", c.first.c_str(), c.second);
    CHECK(c.second <= 5);
  }
  std::printf(" = %zu columns, %d exposed controls\n", cols.size(), exposed);
  CHECK(cols.size() == 3 && exposed <= 6);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: deveil_systest <PlateTools.ofx> <scratch home>\n");
    return 2;
  }
  const std::string home = argv[2];
  mkdir(home.c_str(), 0755);
  setenv("HOME", home.c_str(), 1);
  unsetenv("MR_LOG_LEVEL");
  std::remove((home + "/.config/matte-refine/config.conf").c_str());
  const std::string ocioPath = home + "/test_config.ocio";
  std::ofstream(ocioPath) << kOcio;

  Host host(argv[1], 1);
  if (!host.loaded()) {
    std::printf("FAIL load: %s\n", host.loadError().c_str());
    return 1;
  }
  CHECK(host.pluginCount() == 2);
  CHECK(std::strcmp(host.plugin()->pluginIdentifier, "com.janklier.deveil") == 0);
  CHECK(host.describe() == kOfxStatOK);
  Effect& d = host.descriptor();
  CHECK(d.props.getStr(kOfxPropLabel) == "De-veil");
  CHECK(d.props.getStr(kOfxImageEffectPluginPropGrouping) == "Matte Refine");
  CHECK(d.props.getStr(kOfxImageEffectPropSupportedContexts, 0) == kOfxImageEffectContextFilter);
  CHECK(d.clips.count(kOfxImageEffectSimpleSourceClipName) && d.clips.count("Region") && d.clips.count("VeilRef") &&
        d.clips.count(kOfxImageEffectOutputClipName) && d.clips.size() == 4);
  for (const char* m : {"Region", "VeilRef"})
    if (d.clips.count(m)) {
      const PropSet& p = d.clips[m]->props;
      CHECK(p.getInt(kOfxImageClipPropIsMask) == 1 && p.getInt(kOfxImageClipPropOptional) == 1);
      CHECK(p.getStr(kOfxImageEffectPropSupportedComponents, 0) == kOfxImageComponentAlpha);
    }
  checkLayout(host);

  const int W = 400, H = 240;
  const Scene sc = makeScene(W, H);
  Feeds feeds;
  feeds[kOfxImageEffectSimpleSourceClipName] = rgbaFeed(&sc.F, &sc.alpha);
  feeds["Region"] = alphaFeed(&sc.region);
  auto inst = host.createInstance(W, H, 3, feeds, ocioPath);

  // Defaults.
  CHECK(inst->getInt("view") == dv::kViewResult && inst->getInt("pictureColour") == dv::kColourAuto &&
        inst->getInt("autoAmount") == 0 && inst->getInt("veilFrom") == 0 && inst->getDouble("amount") == 0.0);
  double vc[3];
  inst->getRGB("veilColour", vc);
  CHECK(std::fabs(vc[0] - 0.6) < 1e-9 && std::fabs(vc[2] - 0.72) < 1e-9);
  CHECK(inst->getString("version").find("0.2.0") == 0 && inst->getString("nodeId").size() == 8);

  // 1. Default (Amount 0): the picture bit for bit, alpha = source alpha.
  Rendered r = inst->render(0);
  CHECK(r.status == kOfxStatOK);
  CHECK(diffRgb(r, sc.F) == 0 && diff(r, sc.alpha, 3) == 0);
  std::printf("default: footer '%s'\n", inst->persistent.c_str());
  CHECK(inst->persistent.find("Amount 0.00") != std::string::npos);
  CHECK(inst->outputColourspace() == "scene_linear");

  // 2. Colour + Amount: equals deveilFrame() bit for bit; outside the region unchanged; alpha passed through.
  dv::UiValues u;
  u.veilFrom = 2;
  u.amount = 0.35;
  for (int c = 0; c < 3; ++c) u.veil[c] = kV[c];
  inst->setInt("veilFrom", 2);
  inst->setDouble("amount", 0.35);
  inst->setRGB("veilColour", kV[0], kV[1], kV[2]);
  Direct ref = direct(sc, u, true, false);
  r = inst->render(0);
  const long dCol = diffRgb(r, ref.rgb), outCol = outsideChanged(r, sc);
  std::printf("colour + amount: RGB differs from the core at %ld values, outside the region changed %ld; footer '%s'\n",
              dCol, outCol, inst->persistent.c_str());
  CHECK(dCol == 0 && outCol == 0 && diff(r, sc.alpha, 3) == 0 && diffRgb(r, sc.F) > 0);
  CHECK(inst->persistent == dv::infoFooter(ref.info, u, true));

  // 3. Auto veil + Auto Amount.
  u.veilFrom = 0;
  u.autoAmount = true;
  inst->setInt("veilFrom", 0);
  inst->setBool("autoAmount", true);
  ref = direct(sc, u, true, false);
  r = inst->render(0);
  std::printf("auto: veil %.3f %.3f %.3f amount %.3f (true 0.35)\n", ref.info.veil[0], ref.info.veil[1],
              ref.info.veil[2], ref.info.amount);
  CHECK(diffRgb(r, ref.rgb) == 0 && outsideChanged(r, sc) == 0 && std::fabs(ref.info.amount - 0.35) < 0.02);

  // 4. Views and colourspace answers.
  inst->setInt("view", dv::kViewRegion);
  r = inst->render(0);
  CHECK(diff(r, sc.region, 0) == 0 && diff(r, sc.region, 2) == 0 && diff(r, sc.alpha, 3) == 0);
  CHECK(inst->outputColourspace() == "Matte");
  inst->setBool("autoAmount", false);
  inst->setDouble("amount", 0.7);  // too high: shadows floored
  u.autoAmount = false;
  u.amount = 0.7;
  ref = direct(sc, u, true, false);
  inst->setInt("view", dv::kViewFloored);
  r = inst->render(0);
  CHECK(ref.info.flooredPixels > 100 && diff(r, ref.floored, 0) == 0);
  inst->setInt("view", dv::kViewResult);
  r = inst->render(0);
  CHECK(diffRgb(r, ref.rgb) == 0);
  inst->setInt("pictureColour", dv::kColourBypass);
  CHECK(inst->outputColourspace() == "OfxColourspace_Source");
  r = inst->render(0);
  CHECK(inst->persistent.find("must be scene-linear") != std::string::npos);
  inst->setInt("pictureColour", dv::kColourAuto);
  inst->setDouble("amount", 0.35);
  u.amount = 0.35;

  // 5. Veil Ref: nothing connected -> footer, the picture passes through; connected -> the core.
  inst->setInt("veilFrom", 1);
  u.veilFrom = 1;
  r = inst->render(0);
  CHECK(inst->persistent == dv::kNoVeilRefFooter && diffRgb(r, sc.F) == 0 && diff(r, sc.alpha, 3) == 0);
  inst->setFeed("VeilRef", alphaFeed(&sc.ref));
  ref = direct(sc, u, true, true);
  r = inst->render(0);
  CHECK(diffRgb(r, ref.rgb) == 0 && std::fabs(ref.info.veil[1] - kV[1]) < 1e-4);

  // 6. No Region: the whole frame.
  inst->setFeed("Region", Feed{});
  ref = direct(sc, u, false, true);
  r = inst->render(0);
  CHECK(diffRgb(r, ref.rgb) == 0 && outsideChanged(r, sc) > 0 && inst->persistent.find("whole frame") != std::string::npos);

  // 7. Picture Colour Auto asked for a scene-linear picture in clip preferences (this host ignores the answer;
  // the request is checked through the log, Flame's reaction is a Flame-test item).
  {
    std::ifstream lf(home + "/.cache/matte-refine/logs/matte-refine.log");
    const std::string log((std::istreambuf_iterator<char>(lf)), std::istreambuf_iterator<char>());
    CHECK(log.find("requested scene_linear, ofx_scene_linear: set OfxImageClipPropPreferredColourspaces_Source: "
                   "kOfxStatOK") != std::string::npos);
  }

  // 8. Collect Logs; no host violations.
  inst->press("collectLogs");
  CHECK(!inst->messages.empty() && inst->messages.back().text.find("Support bundle written") == 0);
  for (const auto& e : host.errors) std::printf("host error: %s\n", e.c_str());
  CHECK(host.errors.empty());

  std::printf("deveil_systest: %s (%d failures)\n", failures ? "FAILED" : "OK", failures);
  return failures ? 1 : 0;
}
