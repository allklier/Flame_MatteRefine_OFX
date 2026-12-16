// De-veil plugin logic without OFX (deveil_ui.h): the dark-channel patch scales with the render scale
// (decision 6), the amount is limited, names fit Flame's labels, footers, the colourspace answers
// (decisions 23, 34).
#include <cstdio>
#include <cstring>
#include <string>

#include "deveil_ui.h"
#include "ofxColour.h"

using namespace mr::plate;
using namespace mr::plate::deveil;

namespace {
int failures = 0;
#define CHECK(c)                                                \
  do {                                                          \
    if (!(c)) {                                                 \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);  \
      ++failures;                                               \
    }                                                           \
  } while (0)
}  // namespace

int main() {
  UiValues ui;
  DeveilParams p = toDeveilParams(ui, 1.0);
  CHECK(p.amount == 0.0 && !p.autoAmount && p.veilSource == VeilSource::Auto && p.patchPx == kPatchPx);
  ui.amount = 2.0;
  ui.veilFrom = 2;
  ui.veil[0] = 0.1;
  p = toDeveilParams(ui, 0.5);
  CHECK(p.amount == kMaxAmount && p.veilSource == VeilSource::Colour && p.veil[0] == 0.1f && p.patchPx == 3.5);
  CHECK(toDeveilParams(ui, 0.0).patchPx == kPatchPx);  // a missing scale counts as 1
  ui.amount = -1;
  ui.veilFrom = 1;
  p = toDeveilParams(ui, 1.0);
  CHECK(p.amount == 0.0 && p.veilSource == VeilSource::RefMask);
  CHECK(clampView(-1) == kViewResult && clampView(kViewCount) == kViewResult && clampView(kViewFloored) == kViewFloored);
  CHECK(viewIsPicture(kViewResult) && !viewIsPicture(kViewRegion) && !viewIsPicture(kViewFloored));
  for (int i = 0; i < kViewCount; ++i) CHECK(std::strlen(kViewNames[i]) <= 16);

  DeveilInfo info;
  info.veil[0] = 0.5f;
  info.amount = 0.31;
  info.flooredPixels = 7;
  info.regionPixels = 1234;
  UiValues u;
  u.autoAmount = true;
  info.autoAmount = 0.31;
  std::string f = infoFooter(info, u, true);
  CHECK(f.find("Auto Amount 0.31") != std::string::npos && f.find("1234 px") != std::string::npos &&
        f.find("Floored: 7 px") != std::string::npos && f.find("(Auto)") != std::string::npos);
  u.autoAmount = false;
  u.pictureColour = kColourBypass;
  f = infoFooter(info, u, false);
  CHECK(f.find("Amount 0.31") != std::string::npos && f.find("whole frame") != std::string::npos &&
        f.find("scene-linear") != std::string::npos);
  CHECK(noVeilFooter(VeilSource::RefMask).find("empty") != std::string::npos);

  const std::string ocio = kOfxImageEffectColourManagementOCIO;
  CHECK(outputColourspaceAnswer(true, true, false, ocio, true) == "scene_linear");
  CHECK(outputColourspaceAnswer(true, true, true, ocio, true) == "OfxColourspace_Source");
  CHECK(outputColourspaceAnswer(false, true, false, ocio, true) == "Matte");
  CHECK(outputColourspaceAnswer(false, true, true, ocio, false) == kOfxColourspaceRaw);
  CHECK(outputColourspaceAnswer(false, true, false, "", false).empty());
  std::printf("test_deveil_ui: %s (%d failures)\n", failures ? "FAILED" : "OK", failures);
  return failures ? 1 : 0;
}
