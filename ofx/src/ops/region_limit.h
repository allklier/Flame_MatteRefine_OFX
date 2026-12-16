// Limit (F1, docs/region_limit.md): an operation acts only inside a user-drawn region. The plugins
// run an operation as usual, then blend its result back with the region weight:
//   out = before + w (out - before), w = the region clamped to 0-1 (NaN = 0),
// per value; where w = 0 the result is `before` bit for bit, where w = 1 the operation's own result
// bit for bit. Used by Matte Refine (every op) and Matte Refine ML (Jump Repair, Smart Fill; Temporal
// and Edge Refine take the weight themselves).
#pragma once

#include <cstddef>

namespace mr {

// before: n * channels values (the operation's input), out: the same (its output, blended in place; a
// separate buffer); weight: n values, one per pixel (all channels of a pixel share it). Threaded. Returns
// the number of values that differ from before afterwards.
long long limitToRegion(const float* before, float* out, const float* weight, size_t n, int channels = 1);

}  // namespace mr
