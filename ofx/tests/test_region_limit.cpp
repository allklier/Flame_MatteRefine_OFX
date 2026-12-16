// Limit (F1, docs/region_limit.md): limitToRegion() after every Matte Refine operation, on the synthetic
// "all" scene with a soft region: where the weight is 0 the op's input bit for bit ("untouched
// elsewhere"), where it is 1 the op's own result bit for bit, between a partial step on the same side;
// Snap to Image's own weight gives the same as limitToRegion() after it; NaN and out-of-range weights.
// Smoke tier.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "ops/clean_background.h"
#include "ops/contour_smooth.h"
#include "ops/edge_width.h"
#include "ops/fill_holes.h"
#include "ops/foreground_colour.h"
#include "ops/region_limit.h"
#include "ops/shrink_grow.h"
#include "ops/snap_to_image.h"
#include "ops/solid_core.h"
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

const int W = 480, H = 270;

// 0 left of x = 200, a 60 px ramp, 1 from x = 260 (the subject crosses it).
std::vector<float> softRegion() {
  std::vector<float> r(size_t(W) * H);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) r[size_t(y) * W + x] = std::min(1.0f, std::max(0.0f, (x - 200) / 60.0f));
  return r;
}

// in, the op's result (full) and limitToRegion(in, full) checked value by value; ch values per pixel.
void check(const char* name, const std::vector<float>& in, const std::vector<float>& full, const std::vector<float>& reg,
           int ch) {
  std::vector<float> lim(full);
  const long long changed = mr::limitToRegion(in.data(), lim.data(), reg.data(), reg.size(), ch);
  long outside = 0, inside = 0, ramp = 0, nOut = 0, nIn = 0, opChanged = 0, opOutside = 0, recount = 0;
  for (size_t i = 0; i < reg.size(); ++i)
    for (int c = 0; c < ch; ++c) {
      const size_t k = i * ch + c;
      opChanged += full[k] != in[k];
      recount += lim[k] != in[k];
      if (reg[i] == 0.0f) {
        ++nOut;
        opOutside += full[k] != in[k];
        outside += std::memcmp(&lim[k], &in[k], 4) != 0;
      } else if (reg[i] == 1.0f) {
        ++nIn;
        inside += std::memcmp(&lim[k], &full[k], 4) != 0;
      } else {
        const float d = lim[k] - in[k], f = full[k] - in[k];
        ramp += std::fabs(d) > std::fabs(f) + 1e-6f || d * f < 0;
      }
    }
  std::printf("%-18s op changed %7ld values (%6ld outside the region); limited: outside %ld/%ld differ from the input, inside %ld/%ld from the "
              "op, ramp violations %ld\n",
              name, opChanged, opOutside, outside, nOut, inside, nIn, ramp);
  CHECK(opChanged > 0);  // the op does something on both sides of the region
  CHECK(outside == 0 && inside == 0 && ramp == 0);
  CHECK(changed == recount && changed <= opChanged);
}

void testOps() {
  const synth::Scene s = synth::make("all", W, H);
  const std::vector<float> reg = softRegion();
  const std::vector<float>& m = s.matte;
  std::vector<float> out(m.size());
  auto run = [&](const char* name, const std::function<void(float*)>& op) {
    op(out.data());
    check(name, m, out, reg, 1);
  };
  mr::CleanBackgroundParams cb;
  run("clean & crush", [&](float* o) { mr::cleanBackground(m.data(), o, W, H, cb); });
  mr::FillHolesParams fh;
  run("fill holes", [&](float* o) { mr::fillHoles(m.data(), o, W, H, fh); });
  mr::SolidCoreParams sc;
  run("solid core", [&](float* o) { mr::solidCore(m.data(), o, W, H, sc); });
  mr::ContourSmoothParams cs;
  run("contour smooth", [&](float* o) { mr::contourSmooth(m.data(), o, W, H, cs); });
  mr::ShrinkGrowParams sg;
  sg.amountPx = 2.0;
  run("shrink / grow", [&](float* o) { mr::shrinkGrow(m.data(), o, W, H, sg); });
  mr::EdgeWidthParams ew;
  ew.widthPx = 4.0;
  run("edge width", [&](float* o) { mr::edgeWidth(m.data(), o, W, H, ew); });
  mr::SnapParams sn;
  run("snap to image", [&](float* o) { mr::snapToImage(m.data(), s.rgb.data(), o, W, H, sn); });
  // Snap's own weight (the plugin passes the Limit there) = limitToRegion() after it, bit for bit.
  std::vector<float> own(m.size()), after(m.size());
  mr::snapToImage(m.data(), s.rgb.data(), own.data(), W, H, sn, nullptr, reg.data());
  mr::snapToImage(m.data(), s.rgb.data(), after.data(), W, H, sn);
  mr::limitToRegion(m.data(), after.data(), reg.data(), reg.size());
  CHECK(std::memcmp(own.data(), after.data(), own.size() * 4) == 0);
  // Edge Colour Unmix: the picture (3 channels) outside the region.
  mr::FgParams fp;
  std::vector<float> fg(s.rgb.size());
  mr::foregroundColour(s.rgb.data(), m.data(), fg.data(), W, H, fp);
  check("edge colour unmix", s.rgb, fg, reg, 3);
}

void testWeights() {
  const std::vector<float> before = {0.2f, 0.2f, 0.2f, 0.2f, 0.2f, 0.2f};
  const std::vector<float> weight = {0.0f, 1.0f, 0.5f, std::nanf(""), -3.0f, 7.0f};
  std::vector<float> out(6, 0.8f);
  mr::limitToRegion(before.data(), out.data(), weight.data(), 6);
  CHECK(out[0] == 0.2f && out[1] == 0.8f && std::fabs(out[2] - 0.5f) < 1e-6f && out[3] == 0.2f && out[4] == 0.2f &&
        out[5] == 0.8f);
}
}  // namespace

int main() {
  testWeights();
  testOps();
  std::printf(failures ? "test_region_limit: %d FAILED\n" : "test_region_limit: all passed\n", failures);
  return failures ? 1 : 0;
}
