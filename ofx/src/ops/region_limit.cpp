#include "ops/region_limit.h"

namespace mr {

long long limitToRegion(const float* before, float* out, const float* weight, size_t n, int channels) {
  long long changed = 0;
  for (size_t i = 0; i < n; ++i) {
    const float w = weight[i] > 0.0f ? (weight[i] < 1.0f ? weight[i] : 1.0f) : 0.0f;  // NaN -> 0
    for (int c = 0; c < channels; ++c) {
      const size_t k = i * size_t(channels) + size_t(c);
      if (w <= 0.0f)
        out[k] = before[k];
      else if (w < 1.0f)
        out[k] = before[k] + w * (out[k] - before[k]);
      changed += out[k] != before[k];
    }
  }
  return changed;
}

}  // namespace mr
