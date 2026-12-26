// deveil.h
#include "deveil.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <limits>
#include <stdexcept>
#include <vector>

#include "ops/morphology.h"  // parallelFor

namespace mr {
namespace plate {

namespace {

float maskAt(const float* m, size_t i) {
  if (!m) return 1.0f;
  const float v = m[i];
  return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f;  // NaN -> 0
}

// Sliding minimum over [i - r, i + r] (clipped to the line) of n values at stride s.
void minLine(const float* in, float* out, int n, size_t s, int r, std::vector<int>& dq) {
  dq.assign(size_t(n), 0);
  int head = 0, tail = 0;  // dq[head..tail) holds indexes with increasing values
  for (int i = 0, next = 0; i < n; ++i) {
    const int hi = std::min(n - 1, i + r);
    for (; next <= hi; ++next) {
      const float v = in[size_t(next) * s];
      while (tail > head && in[size_t(dq[tail - 1]) * s] >= v) --tail;
      dq[tail++] = next;
    }
    while (dq[head] < i - r) ++head;
    out[size_t(i) * s] = in[size_t(dq[head]) * s];
  }
}

}  // namespace

bool autoVeil(const float* rgb, int w, int h, double patchPx, float out[3]) {
  const size_t n = size_t(w) * h;
  const float lowest = -std::numeric_limits<float>::infinity();
  std::vector<float> dc(n), tmp(n);
  for (size_t i = 0; i < n; ++i) {
    const float* p = rgb + 3 * i;
    const bool ok = std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
    dc[i] = ok ? std::min(p[0], std::min(p[1], p[2])) : lowest;  // a bad pixel is never a candidate
  }
  const int r = std::max(0, int(std::lround(patchPx)));
  if (r > 0) {
    parallelFor(h, 16, [&](int y0, int y1) {
      std::vector<int> dq;
      for (int y = y0; y < y1; ++y) minLine(&dc[size_t(y) * w], &tmp[size_t(y) * w], w, 1, r, dq);
    });
    parallelFor(w, 16, [&](int x0, int x1) {
      std::vector<int> dq;
      for (int x = x0; x < x1; ++x) minLine(&tmp[x], &dc[x], h, size_t(w), r, dq);
    });
  }
  std::vector<float> valid;
  valid.reserve(n);
  for (size_t i = 0; i < n; ++i)
    if (dc[i] > lowest) valid.push_back(dc[i]);
  if (valid.empty()) return false;
  const size_t k = std::max<size_t>(1, size_t(double(valid.size()) * kAutoVeilTopShare));
  std::nth_element(valid.begin(), valid.begin() + (valid.size() - k), valid.end());
  const float thr = valid[valid.size() - k];
  double sum[3] = {0, 0, 0};
  long cnt = 0;
  for (size_t i = 0; i < n; ++i) {
    if (!(dc[i] >= thr)) continue;
    const float* p = rgb + 3 * i;
    if (!(std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]))) continue;
    for (int c = 0; c < 3; ++c) sum[c] += p[c];
    ++cnt;
  }
  if (cnt == 0) return false;
  for (int c = 0; c < 3; ++c) out[c] = float(sum[c] / double(cnt));
  return true;
}

bool veilFromMask(const float* rgb, const float* mask, int w, int h, float out[3]) {
  if (!mask) return false;
  const size_t n = size_t(w) * h;
  double sum[3] = {0, 0, 0}, wsum = 0;
  for (size_t i = 0; i < n; ++i) {
    const float m = maskAt(mask, i);
    const float* p = rgb + 3 * i;
    if (m <= 0.0f || !(std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]))) continue;
    for (int c = 0; c < 3; ++c) sum[c] += double(m) * p[c];
    wsum += m;
  }
  if (wsum <= 0) return false;
  for (int c = 0; c < 3; ++c) out[c] = float(sum[c] / wsum);
  return true;
}

double estimateAmount(const float* rgb, const float* region, int w, int h, const float veil[3]) {
  bool use[3];
  bool any = false;
  for (int c = 0; c < 3; ++c) any |= (use[c] = std::isfinite(veil[c]) && veil[c] > kMinVeil);
  if (!any) return -1.0;
  const size_t n = size_t(w) * h;
  std::vector<float> ratio;
  ratio.reserve(n / 4);
  for (size_t i = 0; i < n; ++i) {
    if (maskAt(region, i) < 0.5f) continue;
    const float* p = rgb + 3 * i;
    float r = std::numeric_limits<float>::infinity();
    for (int c = 0; c < 3; ++c)
      if (use[c]) r = std::min(r, p[c] / veil[c]);
    if (std::isfinite(r)) ratio.push_back(r);
  }
  if (ratio.empty()) return -1.0;
  const size_t k = size_t(kAutoAmountPercentile * double(ratio.size() - 1));
  std::nth_element(ratio.begin(), ratio.begin() + k, ratio.end());
  return std::min(kMaxAmount, std::max(0.0, double(ratio[k])));
}

void applyDeveil(const float* rgb, const float* region, int w, int h, const float veil[3], double amount,
                 float* rgbOut, const DeveilViews& views, DeveilInfo* info) {
  const size_t n = size_t(w) * h;
  const double a = std::min(kMaxAmount, std::max(0.0, std::isfinite(amount) ? amount : 0.0));
  const float hv[3] = {float(a * veil[0]), float(a * veil[1]), float(a * veil[2])};
  const float inv = float(1.0 / (1.0 - a));
  std::atomic<long> regionPx(0), flooredPx(0);
  parallelFor(int(std::min<size_t>(n, size_t(std::numeric_limits<int>::max()))), 1 << 16, [&](int i0, int i1) {
    long reg = 0, flo = 0;
    for (int ii = i0; ii < i1; ++ii) {
      const size_t i = size_t(ii);
      const float m = maskAt(region, i);
      const float* f = rgb + 3 * i;
      float* o = rgbOut + 3 * i;
      bool floored = false;
      if (m <= 0.0f || a == 0.0) {
        if (o != f) std::copy(f, f + 3, o);  // bit for bit
      } else {
        ++reg;
        for (int c = 0; c < 3; ++c) {
          const float fc = f[c];
          if (!std::isfinite(fc)) {
            o[c] = fc;
            continue;
          }
          float j = (fc - hv[c]) * inv;
          const float lo = std::min(fc, 0.0f);
          if (j < lo) {  // darker than the veil explains: held at min(F, 0); never an upper clamp
            j = lo;
            floored = true;
          }
          o[c] = m >= 1.0f ? j : fc + m * (j - fc);
        }
        flo += floored;
      }
      if (views.floored) views.floored[i] = floored ? 1.0f : 0.0f;
    }
    regionPx += reg;
    flooredPx += flo;
  });
  if (info) {
    info->amount = a;
    info->regionPixels = a == 0.0 ? 0 : regionPx.load();
    info->flooredPixels = flooredPx.load();
  }
  if (info && a == 0.0) {  // region size still reported with nothing removed
    long reg = 0;
    for (size_t i = 0; i < n; ++i) reg += maskAt(region, i) > 0.0f;
    info->regionPixels = reg;
  }
}

void deveilFrame(const float* rgb, const float* region, const float* veilRef, int w, int h, const DeveilParams& p,
                 float* rgbOut, const DeveilViews& views, DeveilInfo* info) {
  if (w <= 0 || h <= 0 || !rgb || !rgbOut) throw std::invalid_argument("bad picture size or buffer");
  DeveilInfo local;
  DeveilInfo& inf = info ? *info : local;
  inf = DeveilInfo();
  float v[3] = {0, 0, 0};
  bool found = false;
  switch (p.veilSource) {
    case VeilSource::Auto:
      found = autoVeil(rgb, w, h, p.patchPx, v);
      break;
    case VeilSource::RefMask:
      found = veilFromMask(rgb, veilRef, w, h, v);
      break;
    case VeilSource::Colour:
      for (int c = 0; c < 3; ++c) v[c] = p.veil[c];
      found = std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
      break;
  }
  for (int c = 0; c < 3; ++c) inf.veil[c] = v[c];
  inf.veilFound = found;
  double amount = p.amount;
  if (p.autoAmount) {
    inf.autoAmount = found ? estimateAmount(rgb, region, w, h, v) : -1.0;
    amount = inf.autoAmount >= 0 ? inf.autoAmount : 0.0;
  }
  if (!found) amount = 0.0;  // nothing to remove: the input passes through
  applyDeveil(rgb, region, w, h, v, amount, rgbOut, views, &inf);
}

}  // namespace plate
}  // namespace mr
