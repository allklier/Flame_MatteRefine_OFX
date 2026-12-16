// Match Picture Softness (F4, ops/picture_softness.h + Edge Width's targetWidth), known answers:
// - the estimator on 1-D profiles: a Gaussian edge of sigma s measures 3.19 s (the linear ramp of the same
//   area; 10-90 % / 0.8), a linear ramp its width, either polarity; low contrast, noise, a second edge
//   and an off-centre edge get no confidence;
// - the synthetic focus pull (synth "defocus", sigma 1 -> 4.5 px): targets recovered along the clean
//   edge, none in the haze and texture zones (the matte keeps its width there, bit for bit), and Edge
//   Width with the targets brings the crisp matte to the defocused truth;
// - targetWidth: all -1 = no change; nullptr = the old Edge Width (covered by test_edge_width).
// Also reports the bias on a display-encoded (gamma 1/2.4) picture (docs/defocus_match.md). Smoke tier;
// "--uhd" also times the measure at UHD.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "ops/edge_width.h"
#include "ops/picture_softness.h"
#include "synth.h"

namespace {
int failures = 0;
#define CHECK(c)                                               \
  do {                                                         \
    if (!(c)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
      ++failures;                                              \
    }                                                          \
  } while (0)

std::vector<double> profile(double reach, double step, double (*f)(double, double), double param, double lo,
                            double hi, double shift = 0.0) {
  std::vector<double> v;
  for (double t = -reach; t <= reach + 1e-9; t += step) v.push_back(lo + (hi - lo) * f(t - shift, param));
  return v;
}
double gaussEdge(double t, double s) { return 0.5 * std::erfc(-t / (s * std::sqrt(2.0))); }
double rampEdge(double t, double wd) { return std::min(1.0, std::max(0.0, 0.5 + t / wd)); }

void testEstimator() {
  double conf, centre, contrast, wd;
  for (double s : {1.0, 2.0, 3.0, 4.0}) {
    wd = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, s, 0.1, 0.8), 0.5, 0.08, &conf, &centre, &contrast);
    const double wdDown = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, s, 0.8, 0.1), 0.5, 0.08, &conf, &centre, &contrast);
    std::printf("gaussian sigma %.1f: width %.3f (3.19 sigma = %.3f), reversed %.3f, confidence %.2f\n", s, wd,
                3.1915 * s, wdDown, conf);
    CHECK(std::fabs(wd - 3.1915 * s) < 0.02 * 3.1915 * s + 0.02 && std::fabs(wdDown - wd) < 1e-9 && conf > 0.99);
  }
  for (double r : {1.0, 4.0, 10.0}) {
    const double wd = mr::edgeSpreadWidth(profile(20, 0.5, rampEdge, r, 0.2, 0.9, 1.2), 0.5, 0.08, &conf, &centre, &contrast);
    std::printf("ramp %.1f: width %.3f centre %.3f confidence %.2f\n", r, wd, centre, conf);
    // Linear interpolation between the 0.5 px samples rounds the ramp's corners: +0.24 px at 1 px, < 0.07 beyond.
    CHECK(std::fabs(wd - r) < (r < 2 ? 0.25 : 0.07) && std::fabs(centre - 1.2) < 0.01 && conf > 0.99);
  }
  // Sub-pixel (sigma 0.5: +0.14 px, the same interpolation) and beyond the window (sigma 5: 16 px, the level
  // windows reach into the tails: confidence falls).
  wd = 0;
  double wd5 = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, 0.5, 0.1, 0.8), 0.5, 0.08, &conf, &centre, &contrast);
  CHECK(std::fabs(wd5 - 1.596) < 0.2 && conf > 0.99);
  wd5 = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, 5.0, 0.1, 0.8), 0.5, 0.08, &conf, &centre, &contrast);
  std::printf("gaussian sigma 0.5 / 5: confidence at 5 = %.2f (width %.2f)\n", conf, wd5);
  CHECK(std::fabs(wd5 - 15.957) < 0.1 && conf < 0.7);
  // Low contrast (0.05 relative): width still measured, no confidence.
  wd = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, 2.0, 0.60, 0.63), 0.5, 0.08, &conf, &centre, &contrast);
  CHECK(wd > 0 && conf == 0.0 && contrast < 0.08);
  // An edge 6 px from the matte's contour: not this edge.
  wd = mr::edgeSpreadWidth(profile(20, 0.5, gaussEdge, 2.0, 0.1, 0.8, 6.0), 0.5, 0.08, &conf, &centre, &contrast);
  CHECK(conf == 0.0 && std::fabs(centre - 6.0) < 0.01);
  // A second edge inside the window (a bar): the profile goes up and down, no confidence.
  std::vector<double> bar = profile(20, 0.5, gaussEdge, 1.5, 0.1, 0.8);
  for (size_t k = 0; k < bar.size(); ++k) bar[k] -= 0.6 * gaussEdge(-20 + 0.5 * k - 9.0, 1.0);
  mr::edgeSpreadWidth(bar, 0.5, 0.08, &conf, &centre, &contrast);
  CHECK(conf < 0.05);
  // Noise of 1/3 the step: no confidence; of 1/100: full.
  std::mt19937 rng(3);
  std::normal_distribution<double> nd(0.0, 1.0);
  for (double sn : {0.7 / 3, 0.7 / 100}) {
    std::vector<double> v = profile(20, 0.5, gaussEdge, 2.0, 0.1, 0.8);
    for (double& x : v) x += sn * nd(rng);
    mr::edgeSpreadWidth(v, 0.5, 0.08, &conf, &centre, &contrast);
    std::printf("noise %.4f: confidence %.2f\n", sn, conf);
    CHECK(sn > 0.1 ? conf < 0.05 : conf > 0.9);
  }
}

// Mean |a - truth| over pixels of a zone within 8 px of the truth's 0.5 line (|d| from the matte).
double zoneError(const synth::Scene& s, const std::vector<float>& a, int zone) {
  double sum = 0;
  long n = 0;
  for (size_t i = 0; i < a.size(); ++i)
    if (s.label[i] == zone && s.truth[i] > 0.002f && s.truth[i] < 0.998f) {
      sum += std::fabs(a[i] - s.truth[i]);
      ++n;
    }
  return n ? sum / n : 0;
}

void testFocusPull(bool display) {
  const int w = 960, h = 540;
  std::vector<float> sigma;
  synth::Scene s = synth::makeDefocus(w, h, 0.8, 4.0, &sigma);
  if (display)  // a display-encoded picture (gamma 1 / 2.4): the measure's bias, for the doc
    for (float& v : s.rgb) v = std::pow(std::max(v, 0.0f), 1.0f / 2.4f);
  std::vector<float> target(s.matte.size());
  std::vector<mr::SoftnessSample> smp;
  mr::SoftnessStats st;
  const auto t0 = std::chrono::steady_clock::now();
  mr::measurePictureSoftness(s.matte.data(), s.rgb.data(), w, h, mr::SoftnessParams(), target.data(), &smp, &st, true);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  long clean = 0, cleanT = 0, other = 0, otherT = 0;
  std::vector<double> relErr;
  double matteW = 0;
  for (const auto& a : smp) {
    const size_t i = size_t(a.y) * w + a.x;
    if (s.label[i] == synth::kZoneClean) {
      ++clean;
      if (a.target >= 0) {
        ++cleanT;
        relErr.push_back(std::fabs(a.target / (3.1915 * sigma[i]) - 1.0));
      }
      matteW += a.matteWidth;
    } else {
      ++other;
      otherT += a.target >= 0;
    }
  }
  std::sort(relErr.begin(), relErr.end());
  const double med = relErr.empty() ? 1 : relErr[relErr.size() / 2], p90 = relErr.empty() ? 1 : relErr[relErr.size() * 9 / 10];
  std::printf("%s focus pull %dx%d: %.1f ms, %lld contour px; clean zone %ld/%ld with a target, |target / 3.19 sigma - 1| "
              "median %.3f p90 %.3f; haze + texture %ld/%ld with a target; crisp matte's own width %.2f px\n",
              display ? "display-encoded" : "linear", w, h, ms, st.contour, cleanT, clean, med, p90, otherT, other,
              matteW / std::max(clean, 1L));
  if (display) {
    CHECK(med < 0.25);  // biased but usable: the number goes into the doc
    return;
  }
  CHECK(cleanT > clean * 9 / 10 && med < 0.05 && p90 < 0.10);
  CHECK(otherT < other / 20);  // the confidence fallback: (almost) no target in haze and texture
  // Edge Width with the targets: the crisp matte becomes the defocused truth on the clean edge; haze and
  // texture keep the matte; all -1 targets change nothing.
  std::vector<float> out(s.matte.size()), none(s.matte.size(), -1.0f), same(s.matte.size());
  mr::EdgeWidthParams p;
  mr::edgeWidth(s.matte.data(), out.data(), w, h, p, nullptr, target.data());
  mr::edgeWidth(s.matte.data(), same.data(), w, h, p, nullptr, none.data());
  CHECK(same == s.matte);
  const double before = zoneError(s, s.matte, synth::kZoneClean), after = zoneError(s, out, synth::kZoneClean);
  long untouched = 0, far = 0;
  for (size_t i = 0; i < out.size(); ++i) {
    if (s.label[i] == synth::kZoneClean) continue;
    // Away from the zone borders (the tent along the contour reaches 1.5 px, the targets smoothPx).
    const int x = int(i % w), y = int(i / w);
    const double ang = std::atan2(y - (h - 1) / 2.0, x - (w - 1) / 2.0) * 180.0 / std::acos(-1.0);
    if (std::min(std::fabs(ang - 90.0), std::fabs(ang + 90.0)) > 25.0) continue;
    ++far;
    untouched += out[i] == s.matte[i];
  }
  // The matte's width after, by the same estimator: it should follow the picture's.
  std::vector<mr::SoftnessSample> after2;
  mr::measurePictureSoftness(out.data(), s.rgb.data(), w, h, mr::SoftnessParams(), nullptr, &after2, nullptr, true);
  std::vector<double> ratio;
  for (const auto& a : after2) {
    const size_t i = size_t(a.y) * w + a.x;
    if (s.label[i] == synth::kZoneClean && a.matteWidth > 0 && sigma[i] * 3.1915 < 15.0)
      ratio.push_back(a.matteWidth / (3.1915 * sigma[i]));
  }
  std::sort(ratio.begin(), ratio.end());
  const double rmed = ratio.empty() ? 0 : ratio[ratio.size() / 2];
  std::printf("edge width with the targets: |matte - truth| on the clean edge %.4f -> %.4f; haze/texture away from "
              "the zone borders untouched %ld/%ld; matte width / 3.19 sigma after: median %.3f\n",
              before, after, untouched, far, rmed);
  CHECK(after < 0.3 * before && untouched == far && std::fabs(rmed - 1.0) < 0.1);
}
// UHD cost (printed only: timing checks flake under load), on the focus pull and on the busy "all" figure.
void timeUhd() {
  const int w = 3840, h = 2160;
  for (const char* name : {"defocus", "all"}) {
    const synth::Scene s = synth::make(name, w, h);
    std::vector<float> target(s.matte.size());
    mr::SoftnessStats st;
    double best = 1e9;
    for (int k = 0; k < 3; ++k) {
      const auto t0 = std::chrono::steady_clock::now();
      mr::measurePictureSoftness(s.matte.data(), s.rgb.data(), w, h, mr::SoftnessParams(), target.data(), nullptr, &st);
      best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    std::printf("UHD measure (%s): %.1f ms (best of 3), %lld contour px, %lld targets\n", name, best, st.contour,
                st.targets);
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::string(argv[1]) == "--uhd") timeUhd();  // not in ctest: ~5 s of scene building
  testEstimator();
  testFocusPull(false);
  testFocusPull(true);
  std::printf(failures ? "test_picture_softness: %d FAILED\n" : "test_picture_softness: all passed\n", failures);
  return failures ? 1 : 0;
}
