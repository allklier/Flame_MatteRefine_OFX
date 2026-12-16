#include "ops/region_limit.h"

#include <atomic>

#include "ops/morphology.h"

namespace mr {

long long limitToRegion(const float* before, float* out, const float* weight, size_t n, int channels) {
  std::atomic<long long> changed(0);
  const size_t chunk = 1 << 14;  // pixels per item; threads as Fill Holes' loops (morphology.h)
  parallelFor(int((n + chunk - 1) / chunk), 4, [&](int c0, int c1) {
    long long local = 0;
    for (size_t i = size_t(c0) * chunk; i < n && i < size_t(c1) * chunk; ++i) {
      const float w = weight[i] > 0.0f ? (weight[i] < 1.0f ? weight[i] : 1.0f) : 0.0f;  // NaN -> 0
      for (int c = 0; c < channels; ++c) {
        const size_t k = i * size_t(channels) + size_t(c);
        if (w <= 0.0f)
          out[k] = before[k];
        else if (w < 1.0f)
          out[k] = before[k] + w * (out[k] - before[k]);
        local += out[k] != before[k];
      }
    }
    changed += local;
  });
  return changed;
}

}  // namespace mr
