// deveil_ui.h
#include "deveil_ui.h"

#include <algorithm>
#include <cstdio>

#include "plate_ui.h"  // Plate Merge's colourspace answer for the matte views

namespace mr {
namespace plate {
namespace deveil {

const char* const kViewNames[kViewCount] = {"Result", "Region", "Floored"};
const char* const kColourNames[2] = {"Auto (linear)", "Bypass"};
const char* const kVeilFromNames[3] = {"Auto", "Veil Ref", "Colour"};
const char* const kLinearPref[2] = {"scene_linear", "ofx_scene_linear"};

DeveilParams toDeveilParams(const UiValues& ui, double renderScale) {
  const double s = renderScale > 0 ? renderScale : 1.0;
  DeveilParams p;
  p.amount = std::min(kMaxAmount, std::max(0.0, ui.amount));
  p.autoAmount = ui.autoAmount;
  p.veilSource = ui.veilFrom == 1 ? VeilSource::RefMask : ui.veilFrom == 2 ? VeilSource::Colour : VeilSource::Auto;
  for (int c = 0; c < 3; ++c) p.veil[c] = float(ui.veil[c]);
  p.patchPx = kPatchPx * s;
  return p;
}

const char* const kNoVeilRefFooter =
    "Veil From is Veil Ref: connect a mask over pure veil (distant haze, sky) to the Veil Ref input. The picture "
    "passes through.";

std::string noVeilFooter(VeilSource s) {
  return s == VeilSource::RefMask ? "The Veil Ref mask is empty: no veil colour. The picture passes through."
                                  : "No veil colour could be found. The picture passes through.";
}

std::string failedFooter(const std::string& why) { return "De-veil failed: " + why + ". The picture passes through."; }

std::string infoFooter(const DeveilInfo& info, const UiValues& ui, bool regionConnected) {
  char b[320];
  const char* src = kVeilFromNames[std::min(2, std::max(0, ui.veilFrom))];
  char amount[64];
  if (ui.autoAmount)
    std::snprintf(amount, sizeof amount, "Auto Amount %.2f%s", info.amount, info.autoAmount < 0 ? " (no estimate)" : "");
  else
    std::snprintf(amount, sizeof amount, "Amount %.2f", info.amount);
  char region[64];
  if (regionConnected)
    std::snprintf(region, sizeof region, "region %ld px", info.regionPixels);
  else
    std::snprintf(region, sizeof region, "no Region: whole frame");
  std::snprintf(b, sizeof b, "Veil %.3f %.3f %.3f (%s), %s, %s. Floored: %ld px.%s", info.veil[0], info.veil[1],
                info.veil[2], src, amount, region, info.flooredPixels,
                ui.pictureColour == kColourBypass ? " Bypass: the picture must be scene-linear." : "");
  return b;
}

std::string outputColourspaceAnswer(bool viewPicture, bool sourceConnected, bool bypass, const std::string& style,
                                    bool configHasMatte) {
  if (viewPicture && sourceConnected) return bypass ? "OfxColourspace_Source" : kLinearPref[0];
  return plate::outputColourspaceAnswer(false, sourceConnected, style, configHasMatte);
}

}  // namespace deveil
}  // namespace plate
}  // namespace mr
