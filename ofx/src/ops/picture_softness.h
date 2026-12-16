// Match Picture Softness (F4, docs/defocus_match.md): measures how soft the PICTURE's edge is across the
// matte's 0.5 contour, per contour pixel, so Edge Width can give the matte the same softness (a focus
// pull: a crisp matte over a defocused picture leaves a ring once the background is replaced). The
// picture is only analysed, never changed; it is used as it arrives (decision 24: no conversion).
//
// Per inside contour pixel (as Edge Width: contourPixels() of matte < 0.5, the pixels at >= 0.5): the
// picture's luma (0.2126 R + 0.7152 G + 0.0722 B) sampled along the matte's normal through its foot on
// the contour, t = -reach .. +reach in 0.5 px steps (> 0 inside). Levels: the means of the outer
// reach / 5 (>= 2 px) at either end; q = (luma - outside) / (inside - outside), so either polarity
// rises 0 -> 1. Width: 4 x the area between q and a step at q's 0.5 crossing nearest the contour: the
// full (0-100 %) width of the linear ramp with the same area, i.e. Edge Width's own unit (a linear
// ramp of width W has area W / 4; a Gaussian blur sigma gives 3.19 sigma, the same as its 10-90 %
// width / 0.8). Confidence (0-1, the product of four ramps): contrast (|inside - outside| relative to
// their mean brightness, >= minContrast), signal to noise (the level windows' spread), a monotonic
// profile (q never falls more than 0.2 below what it reached: texture or a second edge do; 0 at 0.35) and the
// picture's edge lying near the matte's (|crossing| <= 3 px), and the width fitting the window.
// Smoothness along the contour: the target of a contour pixel is the confidence x tent weighted
// median of the widths within smoothPx; its confidence the mean confidence there. Below
// minConfidence: no target (Edge Width keeps the matte's own width there).
// Not handled: temporal steadiness (a per-frame measure; out of scope, docs/defocus_match.md),
// widths beyond Edge Width's 16 px (clamped there), motion blur (measured as softness along the
// normal only), non-linear pictures (a log or video picture skews the profile: biased, see the doc).
#pragma once

#include <vector>

namespace mr {

struct SoftnessParams {
  double reachPx = 20.0;        // profile half-length: picture edges up to ~0.75 x this wide are measured
  double minContrast = 0.08;    // |in - out| / mean(|in|, |out|) below this: no confidence
  double smoothPx = 12.0;       // radius of the weighted median along the contour
  double minConfidence = 0.5;   // smoothed confidence below this: no target
};

// One inside contour pixel.
struct SoftnessSample {
  int x = 0, y = 0;
  float width = -1.0f;       // the picture's edge width here (px, 0-100 % ramp); < 0: not measured
  float confidence = 0.0f;   // 0-1
  float centre = 0.0f;       // where the picture's edge crosses 0.5, px along the normal from the contour
  float contrast = 0.0f;     // relative contrast
  float target = -1.0f;      // smoothed width; < 0: no target (low confidence)
  float targetConfidence = 0.0f;
  float matteWidth = -1.0f;  // the matte's own width by the same estimator (only when asked for)
};

struct SoftnessStats {
  long long contour = 0;   // inside contour pixels
  long long measured = 0;  // with a width
  long long targets = 0;   // with a target
  double medianTarget = 0.0;
};

// matte w*h (0-1), rgb w*h*3 (row 0 = top). target (optional, w*h): the target width at each inside
// contour pixel that has one, -1 everywhere else (Edge Width's targetWidth). samples (optional): every
// inside contour pixel; with matteWidth also the matte's own width per sample.
void measurePictureSoftness(const float* matte, const float* rgb, int w, int h, const SoftnessParams& p,
                            float* target, std::vector<SoftnessSample>* samples = nullptr,
                            SoftnessStats* stats = nullptr, bool matteWidth = false);

// The estimator on one profile (exposed for the tests): v[k] at t = -reach + k * step. Returns the
// width (< 0: no level difference), fills confidence, centre and contrast.
double edgeSpreadWidth(const std::vector<double>& v, double step, double minContrast, double* confidence,
                       double* centre, double* contrast);

}  // namespace mr
