# Match Picture Softness (F4): the matte edge as soft as the picture's

Written 2026-12-16 by agent f1_region (branch f1-f4-region-defocus). Status: BUILT, tested on synthetic
data only; real-footage validation UNVERIFIED; not tried in Flame. Decisions PROPOSED until recorded in
CLAUDE.md. Motivation: in a focus pull, Edge Refine and Snap gave a crown edge crisper than the defocused
picture; a crisp alpha over a soft picture leaves a ring once the background is replaced (proposal F4).

## Where it lives and why
An option of **Edge Width** ("Match Picture", `ewMatchPicture`, off by default, 4th row of the Edge Width
column), not a new op: Edge Width already retimes an edge into a linear ramp of a given width keeping the
0.5 line, the levels and thin parts; F4 only changes where the width comes from. The measurement is its
own pure function (`ofx/src/ops/picture_softness.{h,cpp}`, decision 3), Edge Width got an optional
per-contour-pixel target map (`edgeWidth(..., targetWidth)`; nullptr = bit for bit as before: the 65-case
equivalence test against the pre-speed code still passes, and plugin A/B hashes with every op on equal
main's). When Match Picture is on, Edge Width px is unused.

## Measurement (`measurePictureSoftness`)
1. The matte's inside contour pixels (as Edge Width: `contourPixels` of matte < 0.5, the pixels >= 0.5),
   sd to the 0.5 contour, the normal from sd (`edgeNormal`).
2. Picture luma (Rec.709 weights, the picture **as it arrives**: analysis only, decision 24) sampled
   bilinearly along the normal through the pixel's foot on the contour, t = -20 .. +20 px, 0.5 px steps.
3. Estimator (`edgeSpreadWidth`): levels = means of the outer max(2, reach/5) px at each end; q = the
   profile normalised so either polarity rises 0 -> 1; t0 = q's 0.5 crossing nearest the contour;
   **width = 4 x the area between q and a unit step at t0** = the full width of the linear ramp with the
   same area (Edge Width's unit). For a Gaussian defocus sigma: 3.19 sigma, equal to its 10-90 % width /
   0.8, so "same area" and "same 10-90 %" agree. Area, not a slope or a second moment: first order in the
   tails, so it tolerates noise.
4. Confidence = product of five ramps: relative contrast |in - out| / mean(|in|, |out|) from 0.08 (full at
   0.16); signal / noise of the level windows from 4 (full at 8); monotonic (q never falls more than 0.2
   below what it reached; 0 at 0.35: texture or a second edge); the picture's edge within 3 px of the
   matte's (0 at 4 px); the width fits the window ((reach - L) / 0.94 - W >= 2 px).
5. **Smoothness prior along the contour:** each contour pixel's target = the confidence x tent(12 px)
   weighted **median** of the widths within 12 px; its confidence = the tent-weighted mean confidence
   there (unmeasured pixels count as 0). **Below 0.5: no target** -> Edge Width leaves that part of the
   edge as it is (its foot average carries a "has target" share, and the change fades with it).
Pixel sizes are those of the render (proxies scale with the picture; decision 6 holds without a param).

## Results (synthetic, `ofx/tests/test_picture_softness.cpp`, smoke tier, 0.08 s)
| Check | Result |
|---|---|
| 1-D Gaussian edges sigma 1-4 | width within 1 % of 3.19 sigma (e.g. 2.0 -> 6.416 vs 6.383), either polarity, confidence 1 |
| linear ramps 1 / 4 / 10 px | 1.24 / 4.06 / 10.02 (linear interpolation between 0.5 px samples rounds corners) |
| sigma 0.5 / 5 | 1.73 vs 1.60 / confidence 0.54 at 5 (window limit) |
| low contrast (0.05), edge 6 px off, a second edge, noise 1/3 of the step | confidence 0 / 0 / < 0.05 / 0 |
| focus pull 960x540, sigma 0.8 -> 4.0 (synth `defocus`), clean zone | 1196 / 1224 contour px with a target, \|target / 3.19 sigma - 1\| median 0.022, p90 0.064 |
| haze (contrast 0.05) and texture zones | 0 / 428 targets: the matte keeps its width (bit for bit away from the zone borders: 67984 / 67984 px) |
| Edge Width with the targets vs the defocused truth alpha | mean \|matte - truth\| on the clean edge 0.120 -> 0.027; the matte's width after / 3.19 sigma: median 1.06 |
| the same picture display-encoded (gamma 1/2.4) | median error 0.044, p90 0.085 (vs 0.022 / 0.064 linear) |
| UHD cost (`test_picture_softness --uhd`, 16 threads) | 8.9 ms (focus pull, 6612 contour px), 11.5 ms (busy "all" figure) |
Plugin through the Flame-like host (`refine_systest` 9): Match Picture off = Edge Width px; on = the two
cores run directly on Source, 0 px differ.

## Known limits
- **Width range:** measurable up to ~17 px (the 20 px window); Edge Width caps targets at 16 px. At UHD a
  strong defocus (sigma > ~5 px) gets no target (the synthetic UHD focus pull: 2430 of 6612 px).
- **Small widths read high** by ~0.1-0.4 px (bilinear sampling along slanted normals ~ a 1 px triangle
  filter); the matte's own width is measured the same way, so comparisons in the tool are consistent.
- **Non-linear pictures:** a log or video encoding skews the profile; measured bias small on the synthetic
  test (above), larger for high-contrast edges. No conversion is done (decision 24; ML decision 34 would be
  the route if needed).
- **Motion blur** along the normal reads as softness; along the edge it is invisible to the measure.
- **Temporal steadiness: out of scope.** The measure is per frame (decision 14: no cache). Expected risk: on a
  focus pull with noise or texture, the target can flicker by the measure's noise (p90 6 % here) and
  confidence can cross 0.5 between frames (an edge part switching between matched and its own width).
  Mitigations not built: a hysteresis on the confidence, or Temporal (plugin 2) after the node.
- **The maintainer's caution holds:** hazy, low-contrast edges are where local defocus measures disagree;
  this build refuses them (confidence) rather than guessing. Whether the thresholds (contrast 0.08, the
  0.2 drop, 3 px offset, 12 px median, 0.5 confidence) are right on real footage is UNVERIFIED.

## The measurement tool (`mr_softness`, built by default)
`mr_softness <picture.npy> <matte.npy | matte.f32> [--size WxH] [--segment 32] [--reach 20] [--min-contrast
0.08] [--smooth 12] [--min-confidence 0.5] [--csv out.csv]` prints, per segment (a 32 px square of the
frame): contour px, measured px, the picture's width (median), confidence (median), the target Edge Width
would use (-1: none), the share with a target, and the matte's own width by the same estimator. `--csv`:
one row per inside contour pixel (x, y, picture_width, confidence, centre, contrast, target,
target_confidence, matte_width) to look up the points where edge profiles were measured by hand.
`--synth [WxH]` runs the synthetic focus pull with the true widths and zones as a self-check. Input: .npy
float32 / float64, shape (h, w) or (h, w, 1|3|4), row 0 = top (e.g. `np.save` of an EXR read with
OpenEXR / imageio); the matte's alpha if 4 channels; or Save Matte's raw .f32 with --size. Compressed EXR
is not read (no EXR library in the repo): convert to .npy. Export the picture as Flame hands it to the
node (the plugin measures that).

**Validation on real data (for the maintainer, UNVERIFIED):** pick 5-10 edge points on a focus-pull frame,
measure the picture's 10-90 % rise across the edge by hand (W = rise / 0.8), compare with the CSV's
picture_width at those points, and check that confidence is low where the measures disagree.
