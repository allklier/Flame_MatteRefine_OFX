#include "ops/picture_softness.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "ops/edge_field.h"
#include "ops/morphology.h"

namespace mr {

namespace {
constexpr double kStep = 0.5;  // profile sample spacing, px

double ramp01(double v) { return v > 0.0 ? (v < 1.0 ? v : 1.0) : 0.0; }  // NaN -> 0
}  // namespace

double edgeSpreadWidth(const std::vector<double>& v, double step, double minContrast, double* confidence,
                       double* centre, double* contrast) {
  *confidence = 0.0;
  *centre = 0.0;
  *contrast = 0.0;
  const int n = int(v.size());
  if (n < 9) return -1.0;
  const double reach = (n - 1) * step / 2, L = std::max(2.0, reach / 5);
  const int m = std::min(n / 3, int(L / step) + 1);  // samples in each level window
  double lo = 0, hi = 0;
  for (int k = 0; k < m; ++k) {
    lo += v[size_t(k)];
    hi += v[size_t(n - 1 - k)];
  }
  lo /= m;
  hi /= m;
  double vlo = 0, vhi = 0;
  for (int k = 0; k < m; ++k) {
    vlo += (v[size_t(k)] - lo) * (v[size_t(k)] - lo);
    vhi += (v[size_t(n - 1 - k)] - hi) * (v[size_t(n - 1 - k)] - hi);
  }
  const double noise = std::sqrt(std::max(vlo, vhi) / m), span = hi - lo;
  if (!(std::fabs(span) > 1e-9)) return -1.0;
  const double scale = (std::fabs(hi) + std::fabs(lo)) / 2;
  *contrast = scale > 0 ? std::fabs(span) / scale : 1e9;
  std::vector<double> q(v.size());
  for (int k = 0; k < n; ++k) q[size_t(k)] = (v[size_t(k)] - lo) / span;
  // The 0.5 crossing nearest the contour (t = 0 at the middle sample).
  const int c = (n - 1) / 2;
  int kx = -1;
  for (int d = 0; d < n && kx < 0; ++d)
    for (int k : {c + d, c - d - 1})
      if (kx < 0 && k >= 0 && k + 1 < n && (q[size_t(k)] - 0.5) * (q[size_t(k + 1)] - 0.5) <= 0.0 &&
          q[size_t(k)] != q[size_t(k + 1)])
        kx = k;
  if (kx < 0) return -1.0;
  const double tk = -reach + kx * step;
  const double t0 = tk + step * (0.5 - q[size_t(kx)]) / (q[size_t(kx + 1)] - q[size_t(kx)]);
  *centre = t0;
  // Area between q (linear between samples) and the step at t0: trapezoids on 8 sub-steps.
  double area = 0.0, drop = 0.0, top = q[0];
  const int sub = 8;
  for (int k = 0; k + 1 < n; ++k) {
    const double a = q[size_t(k)], b = q[size_t(k + 1)], t = -reach + k * step;
    top = std::max(top, b);
    drop = std::max(drop, top - b);  // how far q falls back below what it reached: texture, a second edge
    for (int s = 0; s < sub; ++s) {
      const double u = (s + 0.5) / sub, tt = t + u * step, qq = a + u * (b - a);
      area += std::fabs(qq - (tt >= t0 ? 1.0 : 0.0)) * step / sub;
    }
  }
  const double width = 4.0 * area;
  // Confidence: contrast, signal to noise, a monotonic profile, the picture's edge near the matte's,
  // the width inside the window (the level windows must lie beyond the tails: ~0.94 W from the centre
  // for a Gaussian).
  const double cContrast = ramp01((*contrast - minContrast) / minContrast);
  const double cNoise = noise > 0 ? ramp01((std::fabs(span) / noise - 4.0) / 4.0) : 1.0;
  const double cMono = ramp01((0.35 - drop) / 0.15);
  const double cCentre = ramp01(4.0 - std::fabs(t0));
  const double cReach = ramp01(((reach - L) / 0.94 - width) / 2.0);
  *confidence = cContrast * cNoise * cMono * cCentre * cReach;
  return width;
}

void measurePictureSoftness(const float* matte, const float* rgb, int w, int h, const SoftnessParams& p,
                            float* target, std::vector<SoftnessSample>* samplesOut, SoftnessStats* stats,
                            bool matteWidth) {
  SoftnessStats st;
  const size_t n = size_t(std::max(w, 0)) * std::max(h, 0);
  if (target) std::fill(target, target + n, -1.0f);
  if (samplesOut) samplesOut->clear();
  if (n == 0) {
    if (stats) *stats = st;
    return;
  }
  Workers wk;
  std::unique_ptr<float[]> luma(new float[n]);
  std::unique_ptr<uint8_t[]> below(new uint8_t[n]);
  parallelFor(&wk, h, 16, [&](int y0, int y1) {
    for (size_t i = size_t(y0) * w; i < size_t(y1) * w; ++i) {
      luma[i] = 0.2126f * rgb[i * 3] + 0.7152f * rgb[i * 3 + 1] + 0.0722f * rgb[i * 3 + 2];
      below[i] = matte[i] < 0.5f;
    }
  });
  const std::vector<int> contour = contourPixels(below.get(), w, h, &wk);
  std::unique_ptr<float[]> sd(new float[n]);
  signedEdgeDistanceExact(matte, below.get(), contour, w, h, 0.5f, 3.0, sd.get(), &wk);
  std::vector<SoftnessSample> s;
  for (int c : contour)
    if (!below[size_t(c)]) {
      SoftnessSample a;
      a.x = c % w;
      a.y = c / w;
      s.push_back(a);
    }
  st.contour = (long long)s.size();
  const double reach = std::max(p.reachPx, 4.0);
  const int ns = 2 * int(std::lround(reach / kStep)) + 1;
  const double r = (ns - 1) / 2 * kStep;
  constexpr int kChunk = 64;
  dynamicFor<std::vector<double>>(&wk, int((s.size() + kChunk - 1) / kChunk), [&](int chunk, std::vector<double>& v) {
    v.resize(size_t(ns));
    for (size_t j = size_t(chunk) * kChunk; j < std::min(s.size(), size_t(chunk + 1) * kChunk); ++j) {
      SoftnessSample& a = s[j];
      double nx, ny;
      if (!edgeNormal(sd.get(), w, h, a.x, a.y, nx, ny)) continue;
      const double d = sd[size_t(a.y) * w + a.x], fx = a.x - d * nx, fy = a.y - d * ny;
      double conf, centre, contrast;
      for (int k = 0; k < ns; ++k) v[size_t(k)] = sampleBilinear(luma.get(), w, h, fx + (-r + k * kStep) * nx, fy + (-r + k * kStep) * ny);
      const double wd = edgeSpreadWidth(v, kStep, p.minContrast, &conf, &centre, &contrast);
      if (wd >= 0) {
        a.width = float(wd);
        a.confidence = float(conf);
        a.centre = float(centre);
        a.contrast = float(contrast);
      }
      if (matteWidth) {
        for (int k = 0; k < ns; ++k) v[size_t(k)] = sampleBilinear(matte, w, h, fx + (-r + k * kStep) * nx, fy + (-r + k * kStep) * ny);
        const double mw = edgeSpreadWidth(v, kStep, 0.0, &conf, &centre, &contrast);
        a.matteWidth = float(mw);
      }
    }
  });
  // Smoothness along the contour: a confidence x tent weighted median over smoothPx (grid buckets).
  const double R = std::max(p.smoothPx, 1.0);
  const int cell = std::max(1, int(std::ceil(R))), gw = (w + cell - 1) / cell, gh = (h + cell - 1) / cell;
  std::vector<std::vector<int>> grid(size_t(gw) * gh);
  for (size_t j = 0; j < s.size(); ++j) grid[size_t(s[j].y / cell) * gw + s[j].x / cell].push_back(int(j));
  dynamicFor<std::vector<std::pair<float, double>>>(
      &wk, int((s.size() + kChunk - 1) / kChunk), [&](int chunk, std::vector<std::pair<float, double>>& vals) {
        for (size_t j = size_t(chunk) * kChunk; j < std::min(s.size(), size_t(chunk + 1) * kChunk); ++j) {
          SoftnessSample& a = s[j];
          vals.clear();
          double tents = 0, confSum = 0, wsum = 0;
          const int gx = a.x / cell, gy = a.y / cell;
          for (int yy = std::max(0, gy - 1); yy <= std::min(gh - 1, gy + 1); ++yy)
            for (int xx = std::max(0, gx - 1); xx <= std::min(gw - 1, gx + 1); ++xx)
              for (int k : grid[size_t(yy) * gw + xx]) {
                const SoftnessSample& b = s[size_t(k)];
                const double dist = std::hypot(double(b.x - a.x), double(b.y - a.y));
                if (dist >= R) continue;
                const double tent = 1.0 - dist / R;
                tents += tent;
                if (b.width < 0) continue;
                confSum += tent * b.confidence;
                const double wt = tent * b.confidence;
                if (wt > 0) {
                  vals.emplace_back(b.width, wt);
                  wsum += wt;
                }
              }
          a.targetConfidence = tents > 0 ? float(confSum / tents) : 0.0f;
          if (vals.empty() || a.targetConfidence < p.minConfidence) continue;
          std::sort(vals.begin(), vals.end());
          double acc = 0;
          for (const auto& vw : vals) {
            acc += vw.second;
            if (acc >= wsum / 2) {
              a.target = vw.first;
              break;
            }
          }
        }
      });
  std::vector<float> targets;
  for (const SoftnessSample& a : s) {
    st.measured += a.width >= 0;
    if (a.target >= 0) {
      ++st.targets;
      targets.push_back(a.target);
      if (target) target[size_t(a.y) * w + a.x] = a.target;
    }
  }
  if (!targets.empty()) {
    std::nth_element(targets.begin(), targets.begin() + targets.size() / 2, targets.end());
    st.medianTarget = targets[targets.size() / 2];
  }
  if (samplesOut) samplesOut->swap(s);
  if (stats) *stats = st;
}

}  // namespace mr
