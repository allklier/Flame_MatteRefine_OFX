// De-veil (docs/deveil.md; Plate Tools bundle, root decision 43): removes a uniform atmospheric veil (haze)
// from the picture inside a soft region. Pure C++14 on dense float buffers, row 0 = top, no OFX types
// (decision 3). Pictures are w*h*3 RGB, scene-linear (the plugin asks for it; the maths is only right in
// linear light), masks w*h (clamped to 0-1, NaN = 0).
//
// Model: a hazy pixel F = (1 - h) J + h V, with J the clear picture, V the veil colour and h the amount
// (0 = no veil). Inverted: J = (F - h V) / (1 - h). Per pixel, with m = the region mask:
//   out = F                         where m == 0 (bit for bit)
//   out = F + m (J - F)             elsewhere (J where m == 1)
// Clamp policy (no silent clipping of highlights): there is NO upper clamp; values above 1 (and anything
// brighter than the veil) get brighter, as the maths says. Only the lower side is limited: a channel whose
// J falls below min(F, 0) (darker than the veil alone can explain: the amount is too high for that pixel)
// is set to min(F, 0), i.e. to 0 for a non-negative input and to the input itself for a negative one (a
// negative input is never pushed further down). Such pixels are counted (DeveilInfo::flooredPixels) and
// shown by the Floored view. NaN / inf inputs pass through unchanged.
// h is limited to [0, kMaxAmount] (h = 1 divides by zero).
#pragma once

namespace mr {
namespace plate {

enum class VeilSource { Auto = 0, RefMask = 1, Colour = 2 };

constexpr double kMaxAmount = 0.95;
// Auto veil colour: the mean picture colour of the brightest share of the dark channel (He et al.'s
// dark channel prior: haze-free pixels have a dark channel near 0, the veil is where it is brightest).
constexpr double kAutoVeilTopShare = 0.001;
// Auto amount: the low percentile of min_c(F_c / V_c) over the region (for a haze-free pixel with a dark
// channel of 0 that ratio is exactly h; a percentile rather than the minimum resists noise).
constexpr double kAutoAmountPercentile = 0.01;
// A veil channel below this cannot divide (the auto amount ignores it).
constexpr float kMinVeil = 1e-4f;

struct DeveilParams {
  double amount = 0.0;    // h, used when autoAmount is off
  bool autoAmount = false;
  VeilSource veilSource = VeilSource::Auto;
  float veil[3] = {0.6f, 0.65f, 0.72f};  // used with VeilSource::Colour
  double patchPx = 7.0;   // dark-channel patch radius (render-scaled); Auto veil only
};

struct DeveilInfo {
  float veil[3] = {0, 0, 0};  // the veil colour used
  bool veilFound = false;     // false: no usable veil (empty reference, no finite pixel): out = F
  double amount = 0.0;        // the h used
  double autoAmount = -1.0;   // the estimate (when autoAmount is on and it could be made), else -1
  long regionPixels = 0;      // m > 0
  long flooredPixels = 0;     // pixels with at least one channel held at the lower limit (m > 0)
};

struct DeveilViews {
  float* floored = nullptr;  // w*h: 1 where a channel was floored (and m > 0), else 0
};

// The veil colour from the dark channel of the whole frame (patch = a (2r+1)^2 square). False if no finite
// pixel.
bool autoVeil(const float* rgb, int w, int h, double patchPx, float out[3]);
// The veil colour as the mask-weighted mean of the picture. False if the mask is empty (sum of weights 0).
bool veilFromMask(const float* rgb, const float* mask, int w, int h, float out[3]);
// The amount estimate over the region (pixels with m >= 0.5; the whole frame if region is nullptr),
// clamped to [0, kMaxAmount]; -1 if no usable pixel.
double estimateAmount(const float* rgb, const float* region, int w, int h, const float veil[3]);

// Applies the model with a known veil and amount (the per-pixel step above). region may be nullptr (whole
// frame). rgbOut (w*h*3) may alias rgb.
void applyDeveil(const float* rgb, const float* region, int w, int h, const float veil[3], double amount,
                 float* rgbOut, const DeveilViews& views = DeveilViews(), DeveilInfo* info = nullptr);

// The whole effect: veil colour by source, amount (slider or estimate), then applyDeveil. region and
// veilRef may be nullptr (veilRef is needed for VeilSource::RefMask; without it no veil is found and the
// output equals the input). Throws std::invalid_argument on a bad size or a null picture / output.
void deveilFrame(const float* rgb, const float* region, const float* veilRef, int w, int h, const DeveilParams& p,
                 float* rgbOut, const DeveilViews& views = DeveilViews(), DeveilInfo* info = nullptr);

}  // namespace plate
}  // namespace mr
