// De-veil core (deveil.h, docs/deveil.md): known answers on hand-made pixels (the inversion, the clamp policy,
// NaN / inf, the soft region), identity (amount 0, no veil), outside the region bit for bit (hash), the veil
// from a reference mask, then a synthetic scene with ground truth: a textured foliage picture J (deep shadows,
// a highlight above 1) composited with a known veil V at a known amount h inside a soft tree matte, in front
// of a hazy distant background and a veil-coloured sky. Checks: J recovered with the true V and h; the auto
// veil finds V; the auto amount finds h roughly, and stays steady under noise; UHD timing.
// Usage: test_deveil [smoke|scenes]   (no argument: both)
// Mutation checks made when written (2026-12-16), each caught (failures in brackets): no division by (1 - h)
// (19); floor at 0 for every input (2); an upper clamp at 1 (7); region ignored (14); auto amount from the
// maximum ratio instead of the low percentile (10); auto veil from all but the brightest dark channel (11).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "deveil.h"

using namespace mr::plate;

namespace {

int failures = 0;
#define CHECK(cond)                                               \
  do {                                                            \
    if (!(cond)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                 \
    }                                                             \
  } while (0)

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// FNV-1a over the bytes of the RGB pixels where the mask is 0 (or all pixels if mask is nullptr).
uint64_t hashOutside(const std::vector<float>& rgb, const std::vector<float>* mask) {
  uint64_t hsh = 1469598103934665603ull;
  for (size_t i = 0; i < rgb.size() / 3; ++i) {
    if (mask && !((*mask)[i] <= 0.0f || std::isnan((*mask)[i]))) continue;
    const auto* b = reinterpret_cast<const unsigned char*>(&rgb[3 * i]);
    for (size_t k = 0; k < 3 * sizeof(float); ++k) hsh = (hsh ^ b[k]) * 1099511628211ull;
  }
  return hsh;
}

// ---------------------------------------------------------------------------------------------
// Known answers (smoke).

void testInversionAndClamp() {
  const float V[3] = {0.5f, 0.5f, 0.5f};
  // Pixels: ordinary, highlight 6.0, darker than the veil explains, a negative input, NaN, +inf.
  const float in[] = {0.5f, 0.3f, 0.4f,  6.0f, 6.0f, 6.0f,  0.1f, 0.25f, 0.3f,
                      -0.002f, 0.2f, 0.2f,  NAN, 0.3f, 0.3f,  INFINITY, 0.3f, 0.3f};
  const int w = 6, h = 1;
  std::vector<float> out(18), floored(6);
  DeveilViews v;
  v.floored = floored.data();
  DeveilInfo info;
  applyDeveil(in, nullptr, w, h, V, 0.4, out.data(), v, &info);
  const auto J = [&](float f) { return (f - 0.4f * 0.5f) / 0.6f; };
  CHECK(std::fabs(out[0] - J(0.5f)) < 1e-6 && std::fabs(out[1] - J(0.3f)) < 1e-6 && std::fabs(out[2] - J(0.4f)) < 1e-6);
  CHECK(std::fabs(out[3] - 5.8f / 0.6f) < 1e-5);  // highlight: brighter, never clipped
  CHECK(out[3] > 9.6f && floored[1] == 0.0f);
  CHECK(out[6] == 0.0f && std::fabs(out[7] - J(0.25f)) < 1e-6 && floored[2] == 1.0f);  // 0.1 < h V: floored to 0
  CHECK(out[9] == -0.002f && floored[3] == 1.0f);  // negative input: held at itself, not pushed down
  CHECK(std::isnan(out[12]) && std::fabs(out[13] - J(0.3f)) < 1e-6);
  CHECK(std::isinf(out[15]) && out[15] > 0);
  CHECK(info.flooredPixels == 2 && info.regionPixels == 6 && std::fabs(info.amount - 0.4) < 1e-12);

  // Amount above the limit is held at kMaxAmount; negative = 0 (identity).
  applyDeveil(in, nullptr, w, h, V, 5.0, out.data(), DeveilViews(), &info);
  CHECK(info.amount == kMaxAmount);
  applyDeveil(in, nullptr, w, h, V, -1.0, out.data(), DeveilViews(), &info);
  CHECK(info.amount == 0.0);
  for (int i = 0; i < 18; ++i) CHECK(sameBits(out[i], in[i]));

  // Soft region: out = F + m (J - F); m 0 and NaN = F bit for bit; m > 1 counts as 1.
  const float in2[] = {0.5f, 0.3f, 0.4f,  0.5f, 0.3f, 0.4f,  0.5f, 0.3f, 0.4f,  0.5f, 0.3f, 0.4f};
  const float reg[] = {0.0f, 0.25f, NAN, 3.0f};
  std::vector<float> o2(12);
  applyDeveil(in2, reg, 4, 1, V, 0.4, o2.data(), DeveilViews(), &info);
  for (int c = 0; c < 3; ++c) {
    CHECK(sameBits(o2[c], in2[c]) && sameBits(o2[6 + c], in2[6 + c]));
    CHECK(std::fabs(o2[3 + c] - (in2[c] + 0.25f * (J(in2[c]) - in2[c]))) < 1e-6);
    CHECK(std::fabs(o2[9 + c] - J(in2[c])) < 1e-6);
  }
  CHECK(info.regionPixels == 2);
}

// Amount 0, and a missing veil, give the input back bit for bit (also in place).
void testIdentity() {
  const int w = 37, h = 23;
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> u(-0.1f, 3.0f);
  std::vector<float> in(size_t(w) * h * 3), out(in.size()), reg(size_t(w) * h);
  for (auto& x : in) x = u(rng);
  for (auto& x : reg) x = u(rng);
  DeveilParams p;
  p.veilSource = VeilSource::Colour;
  p.amount = 0.0;
  DeveilInfo info;
  deveilFrame(in.data(), reg.data(), nullptr, w, h, p, out.data(), DeveilViews(), &info);
  CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);
  CHECK(info.flooredPixels == 0 && info.regionPixels > 0);
  // Reference mask chosen but not connected: no veil found, input passes through even with an amount.
  p.veilSource = VeilSource::RefMask;
  p.amount = 0.5;
  deveilFrame(in.data(), reg.data(), nullptr, w, h, p, out.data(), DeveilViews(), &info);
  CHECK(!info.veilFound && info.amount == 0.0);
  CHECK(std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);
  // An empty reference mask: same.
  std::vector<float> zero(size_t(w) * h, 0.0f);
  deveilFrame(in.data(), reg.data(), zero.data(), w, h, p, out.data(), DeveilViews(), &info);
  CHECK(!info.veilFound && std::memcmp(in.data(), out.data(), in.size() * sizeof(float)) == 0);
  // In place, amount 0.
  std::vector<float> copy = in;
  p.veilSource = VeilSource::Colour;
  p.amount = 0.0;
  deveilFrame(copy.data(), reg.data(), nullptr, w, h, p, copy.data());
  CHECK(std::memcmp(in.data(), copy.data(), in.size() * sizeof(float)) == 0);
  // Bad arguments throw.
  bool threw = false;
  try {
    deveilFrame(nullptr, nullptr, nullptr, w, h, p, out.data());
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}

// Outside the region the output hashes the same as the input, inside it changes.
void testOutsideBitIdentical() {
  const int w = 64, h = 48;
  std::mt19937 rng(11);
  std::uniform_real_distribution<float> u(0.0f, 2.0f);
  std::vector<float> in(size_t(w) * h * 3), out(in.size()), reg(size_t(w) * h, 0.0f);
  for (auto& x : in) x = u(rng);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const double d = std::hypot(x - 30.0, y - 20.0);
      reg[size_t(y) * w + x] = float(std::min(1.0, std::max(0.0, (12.0 - d) / 4.0)));  // soft disc, 0 outside
    }
  reg[5] = NAN;  // NaN region = outside
  DeveilParams p;
  p.veilSource = VeilSource::Auto;
  p.autoAmount = true;
  DeveilInfo info;
  deveilFrame(in.data(), reg.data(), nullptr, w, h, p, out.data(), DeveilViews(), &info);
  const uint64_t hin = hashOutside(in, &reg), hout = hashOutside(out, &reg);
  std::printf("outside hash in %016llx out %016llx; region %ld px, amount %.3f\n", (unsigned long long)hin,
              (unsigned long long)hout, info.regionPixels, info.amount);
  CHECK(hin == hout);
  CHECK(info.amount > 0.0 && hashOutside(in, nullptr) != hashOutside(out, nullptr));
}

void testRefMask() {
  const int w = 4, h = 1;
  const float in[] = {0.2f, 0.4f, 0.6f,  0.6f, 0.8f, 1.0f,  9.0f, 9.0f, 9.0f,  0.1f, 0.1f, 0.1f};
  const float ref[] = {1.0f, 1.0f, 0.0f, NAN};
  float v[3];
  CHECK(veilFromMask(in, ref, w, h, v));
  CHECK(std::fabs(v[0] - 0.4f) < 1e-6 && std::fabs(v[1] - 0.6f) < 1e-6 && std::fabs(v[2] - 0.8f) < 1e-6);
  const float soft[] = {0.25f, 0.75f, 0.0f, 0.0f};
  CHECK(veilFromMask(in, soft, w, h, v));
  CHECK(std::fabs(v[0] - (0.25f * 0.2f + 0.75f * 0.6f)) < 1e-6);
}

// ---------------------------------------------------------------------------------------------
// Synthetic scene.

struct Scene {
  int w, h;
  std::vector<float> J, F, matte;  // clear foliage, the hazy picture, the tree matte (= region)
  float V[3];
  double amount;
};

Scene makeScene(int w, int h, double amount, unsigned seed, double noise) {
  Scene s{w, h, {}, {}, {}, {0.55f, 0.62f, 0.75f}, amount};
  const size_t n = size_t(w) * h;
  s.J.resize(n * 3);
  s.F.resize(n * 3);
  s.matte.resize(n);
  std::mt19937 rng(seed);
  std::normal_distribution<float> g(0.0f, float(noise));
  const double hazeBg = 0.85;  // the distant hills: nearly all veil
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const size_t i = size_t(y) * w + x;
      const double fx = double(x) / w, fy = double(y) / h;
      // Tree: a soft blob in the lower middle, 2 px soft edge.
      const double d = std::hypot((fx - 0.5) * w, (fy - 0.65) * h * 1.2) - 0.28 * h;
      const double m = std::min(1.0, std::max(0.0, 0.5 - d / 2.0));
      s.matte[i] = float(m);
      // Foliage: green dominant, a smooth texture, deep shadows in a hash pattern (~8 %), a highlight > 1.
      const double t = 0.5 + 0.5 * std::sin(0.31 * x) * std::cos(0.23 * y);
      double j[3] = {0.03 + 0.06 * t, 0.07 + 0.14 * t, 0.02 + 0.04 * t};
      if (((x * 7 + y * 13) % 12) == 0) j[0] = 0.002, j[1] = 0.004, j[2] = 0.001;
      if (std::hypot(fx - 0.45, fy - 0.6) < 0.01) j[0] = j[1] = j[2] = 3.0;
      // Background: sky (pure veil) above 30 %, hazy hills below.
      double bg[3];
      for (int c = 0; c < 3; ++c) {
        const double hills = 0.05 + 0.03 * std::sin(0.05 * x + c);
        bg[c] = fy < 0.3 ? s.V[c] : (1 - hazeBg) * hills + hazeBg * s.V[c];
      }
      for (int c = 0; c < 3; ++c) {
        s.J[3 * i + c] = float(j[c]);
        const double tree = (1 - amount) * j[c] + amount * s.V[c];
        s.F[3 * i + c] = float(m * tree + (1 - m) * bg[c] + (noise > 0 ? g(rng) : 0.0f));
      }
    }
  return s;
}

void testScene() {
  const int w = 320, h = 200;
  for (double hTrue : {0.1, 0.25, 0.4, 0.6}) {
    const Scene s = makeScene(w, h, hTrue, 1, 0.0);
    const size_t n = size_t(w) * h;
    std::vector<float> out(n * 3), floored(n);
    // (a) Known V and h: J recovered where the matte is 1.
    DeveilParams p;
    p.veilSource = VeilSource::Colour;
    std::copy(s.V, s.V + 3, p.veil);
    p.amount = hTrue;
    DeveilViews v;
    v.floored = floored.data();
    DeveilInfo info;
    deveilFrame(s.F.data(), s.matte.data(), nullptr, w, h, p, out.data(), v, &info);
    double maxRel = 0;
    long inside = 0;
    for (size_t i = 0; i < n; ++i) {
      if (s.matte[i] < 1.0f) continue;
      ++inside;
      for (int c = 0; c < 3; ++c)
        maxRel = std::max(maxRel, std::fabs(out[3 * i + c] - s.J[3 * i + c]) / std::max(0.01, double(s.J[3 * i + c])));
    }
    CHECK(maxRel < 1e-3 && inside > 5000);
    CHECK(hashOutside(s.F, &s.matte) == hashOutside(out, &s.matte));
    CHECK(info.flooredPixels == 0);
    // (b) Auto veil: the sky.
    float av[3];
    CHECK(autoVeil(s.F.data(), w, h, 7.0, av));
    double vErr = 0;
    for (int c = 0; c < 3; ++c) vErr = std::max(vErr, std::fabs(double(av[c]) - s.V[c]));
    CHECK(vErr < 0.01);
    // (c) Auto amount with the true V and with the auto V.
    const double est = estimateAmount(s.F.data(), s.matte.data(), w, h, s.V);
    const double est2 = estimateAmount(s.F.data(), s.matte.data(), w, h, av);
    // (d) The whole auto path: recovered J where the matte is 1.
    DeveilParams pa;
    pa.autoAmount = true;
    deveilFrame(s.F.data(), s.matte.data(), nullptr, w, h, pa, out.data(), DeveilViews(), &info);
    double meanRel = 0;
    for (size_t i = 0; i < n; ++i)
      if (s.matte[i] >= 1.0f)
        for (int c = 0; c < 3; ++c)
          meanRel += std::fabs(out[3 * i + c] - s.J[3 * i + c]) / std::max(0.01, double(s.J[3 * i + c]));
    meanRel /= 3.0 * inside;
    std::printf("scene h=%.2f: known V,h max rel err %.2g; auto V err %.4f; auto h %.3f (true V) %.3f (auto V); "
                "full auto mean rel err %.3f, floored %ld px\n",
                hTrue, maxRel, vErr, est, est2, meanRel, info.flooredPixels);
    CHECK(std::fabs(est - hTrue) < 0.02 && std::fabs(est2 - hTrue) < 0.03);
    CHECK(meanRel < 0.15);
    CHECK(std::fabs(info.amount - est2) < 1e-9 && std::fabs(info.autoAmount - est2) < 1e-9);
  }
  // Steadiness: the auto amount over 5 noisy frames (sigma 0.003).
  double lo = 1, hi = 0;
  for (unsigned seed = 1; seed <= 5; ++seed) {
    const Scene s = makeScene(w, h, 0.4, seed, 0.003);
    float av[3];
    autoVeil(s.F.data(), w, h, 7.0, av);
    const double e = estimateAmount(s.F.data(), s.matte.data(), w, h, av);
    lo = std::min(lo, e);
    hi = std::max(hi, e);
  }
  std::printf("noisy frames: auto amount %.3f-%.3f (range %.4f)\n", lo, hi, hi - lo);
  CHECK(hi - lo < 0.01 && std::fabs(0.5 * (lo + hi) - 0.4) < 0.05);
  // Fault injection: a wrong amount (0.2 too high) floors shadows and darkens; the error is visible.
  const Scene s = makeScene(w, h, 0.4, 1, 0.0);
  std::vector<float> out(size_t(w) * h * 3);
  DeveilInfo info;
  applyDeveil(s.F.data(), s.matte.data(), w, h, s.V, 0.6, out.data(), DeveilViews(), &info);
  CHECK(info.flooredPixels > 100);
}

void testTiming() {
  const int w = 3840, h = 2160;
  const Scene s = makeScene(w, h, 0.4, 3, 0.0);
  std::vector<float> out(size_t(w) * h * 3);
  DeveilParams p;
  p.autoAmount = true;
  double best = 1e9;
  for (int k = 0; k < 3; ++k) {
    const auto t0 = std::chrono::steady_clock::now();
    deveilFrame(s.F.data(), s.matte.data(), nullptr, w, h, p, out.data());
    best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  p.veilSource = VeilSource::Colour;
  p.autoAmount = false;
  p.amount = 0.4;
  double bestFixed = 1e9;
  for (int k = 0; k < 3; ++k) {
    const auto t0 = std::chrono::steady_clock::now();
    deveilFrame(s.F.data(), s.matte.data(), nullptr, w, h, p, out.data());
    bestFixed = std::min(bestFixed,
                         std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  std::printf("UHD: all auto %.1f ms, colour + amount %.1f ms (best of 3)\n", best, bestFixed);
  CHECK(best < 3000 && bestFixed < 1000);  // loose: a shared machine
}

}  // namespace

int main(int argc, char** argv) {
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode.empty() || mode == "smoke") {
    testInversionAndClamp();
    testIdentity();
    testOutsideBitIdentical();
    testRefMask();
  }
  if (mode.empty() || mode == "scenes") {
    testScene();
    testTiming();
  }
  std::printf("test_deveil %s: %s (%d failures)\n", mode.c_str(), failures ? "FAILED" : "OK", failures);
  return failures ? 1 : 0;
}
