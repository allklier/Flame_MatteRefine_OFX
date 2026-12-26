// De-veil's plugin logic without OFX types (unit-tested in tests/test_deveil_ui.cpp): the controls mapped to
// DeveilParams (the dark-channel patch scales with the render scale, decision 6), names, footer texts, the
// colourspaces requested for the picture (Picture Colour Auto) and the output colourspace answer (decisions
// 23, 34; docs/deveil.md "Colour").
#pragma once

#include <string>

#include "deveil.h"

namespace mr {
namespace plate {
namespace deveil {

// Choice indexes are stored in setups: append only.
enum View { kViewResult = 0, kViewRegion = 1, kViewFloored = 2 };
constexpr int kViewCount = 3;
extern const char* const kViewNames[kViewCount];
enum PictureColour { kColourAuto = 0, kColourBypass = 1 };
extern const char* const kColourNames[2];
extern const char* const kVeilFromNames[3];  // VeilSource order: Auto, Veil Ref, Colour

// Picture Colour Auto asks Flame for these, in order (OpenFX 1.5 OfxImageClipPropPreferredColourspaces on the
// Source; ofxColour.h recommends kOfxColourspaceOfxSceneLinear for a plug-in that works in scene linear, and
// permits a config's roles). The first is also the output tag of the picture views in Auto.
extern const char* const kLinearPref[2];

// Full-resolution dark-channel patch radius (px).
constexpr double kPatchPx = 7.0;

inline int clampView(int v) { return v < 0 || v >= kViewCount ? kViewResult : v; }
inline bool viewIsPicture(int v) { return v == kViewResult; }

struct UiValues {
  int view = kViewResult;
  int pictureColour = kColourAuto;
  double amount = 0.0;
  bool autoAmount = false;
  int veilFrom = 0;  // VeilSource
  double veil[3] = {0.6, 0.65, 0.72};
};

DeveilParams toDeveilParams(const UiValues& ui, double renderScale);

// Footers. A warning means the picture passed through.
extern const char* const kNoVeilRefFooter;
std::string noVeilFooter(VeilSource s);
std::string failedFooter(const std::string& why);
std::string infoFooter(const DeveilInfo& info, const UiValues& ui, bool regionConnected);

// GetOutputColourspace: the Result view -> the requested linear space (Auto) or the source's (Bypass); the
// matte views (Region, Floored) -> "Matte" / Raw as Plate Merge.
std::string outputColourspaceAnswer(bool viewPicture, bool sourceConnected, bool bypass, const std::string& style,
                                    bool configHasMatte);

}  // namespace deveil
}  // namespace plate
}  // namespace mr
