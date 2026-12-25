// Matte Refine's operation chain: the parameter mapping, the fixed order (decision 3), the render-scale
// handling (decision 6) and the Limit blend (F1, docs/region_limit.md), as ONE function for the plugin's
// render() and the command line (ofx/cli, docs/cli.md). No OFX types.
#pragma once

#include <string>
#include <vector>

#include "ops/refine_params.h"

namespace mr {

// The enabled operations read the picture (Snap to Image, Edge Colour Unmix, Edge Width's Match Picture).
bool refineNeedsPicture(const RefineSettings& s);

struct RefineOutput {
  std::vector<float> matte;  // w*h, the refined matte
  std::vector<float> fg;     // w*h*3, the unmixed picture; empty with Edge Colour Unmix off
  std::string log;           // per enabled operation: settings, time, counts (the plugin's DEBUG line)
};

// matte: w*h, 0-1 (clamped by the caller, decision 5), row 0 = top; rgb: w*h*3, empty unless
// refineNeedsPicture(); region: the Limit's weight (w*h, 0-1) or nullptr = no Limit; scale: the render
// scale, pixel sizes are multiplied by it. The caller checks the picture is scene-linear (decision 24).
RefineOutput refineChain(const std::vector<float>& matte, const std::vector<float>& rgb, const float* region,
                         int w, int h, const RefineSettings& s, double scale);

// Show Changes, one pixel: the input matte m in grey, raised pixels (result a > m) magenta, lowered green.
void showChangesPixel(float m, float a, float* rgb);

}  // namespace mr
