# De-veil (Plate Tools bundle) — design, behaviour, tests, limits

Written 2026-12-16. Status: built on a branch (core, plugin, unit tests, host system test); not tried in Flame. Second effect
of the Plate Tools bundle (root decision 43; roadmap item F6 "De-veil" from a production test, 2026-12-16).

## The problem
Foreground objects (trees) keyed in front of a hazy distant exterior carry the old atmospheric veil: their shadows are lifted
towards the haze colour. Once the background is replaced by darker hills, the trees look pale against it, whatever the matte.
The fix is a picture operation, not a matte operation: remove the veil from the foreground inside a user mask.

## Placement
- **Not Matte Refine / ML / Merge:** they refine mattes (decision 17); this changes picture colour.
- **Not an option of Edge Colour Unmix:** that op unmixes an edge band of a matte; the veil sits on the whole object, and
  a separate node keeps plugin 1's chain and its colour rules (decision 24) unchanged.
- **Plate Tools, a second effect:** the bundle is for picture operations on plates (decision 43). Its own factory class
  (`DeveilFactory` in `ofx/plate/src/plugin_plate.cpp`), id `com.janklier.deveil`, label "De-veil", group "Matte Refine",
  version = the bundle's `PT_VERSION`. The bundle now exports two plugins (`OfxGetNumberOfPlugins` = 2; the pattern verified
  in Flame for Edge Recipes, decision 41). Build option: `MR_BUILD_PLATE` (no new option).
- **Scope:** decision 43's exception (Plate Tools composites / changes pictures, no matte is made or changed). Decision 42:
  recurring (background replacements behind keyed foliage, buildings, distant objects) and costly by hand (a hand grade
  per shot that drifts with the key); passes.

## Model and maths (`ofx/plate/src/deveil.{h,cpp}`, pure C++14, no OFX types)
A veiled pixel is `F = (1 - h) J + h V` (J the clear picture, V the veil colour, h the amount). Inverted:
`J = (F - h V) / (1 - h)`. With the soft Region mask `m` (clamped 0-1, NaN = 0):
- `out = F` where `m == 0`, bit for bit (copied, never recomputed); `out = F + m (J - F)` elsewhere.
- `h` is limited to `[0, 0.95]` (`kMaxAmount`; 1 divides by zero). `h = 0` returns the input bit for bit.
- The maths is affine per channel, so it is only right in **linear light** (see Colour).

**Clamp policy (no silent clipping):**
- **No upper clamp.** Highlights and values above 1 get brighter (`(6.0 - 0.2) / 0.6 = 9.67` in the test); that is what the
  model says.
- **Lower limit only:** a channel whose `J` falls below `min(F, 0)` is held there: 0 for a non-negative input, the input
  itself for a negative input (a negative value is never pushed further down). Such a pixel is darker than the veil alone
  can explain, i.e. the Amount is too high for it. These pixels are counted (footer "Floored: N px") and shown by View
  **Floored**. Raise Amount until shadows are deep, back off when Floored shows clusters.
- NaN / inf input values pass through unchanged.

**Veil colour (Veil From):**
- **Auto** (default): He et al.'s dark-channel prior. Dark channel = the minimum of R, G, B, then a minimum over a
  `(2r+1)^2` patch (`r = 7 px` at full resolution, scaled by the render scale, decision 6); V = the mean colour of the
  brightest 0.1 % of the dark channel over the whole frame (the haze or sky). Connect the ORIGINAL plate (with the old hazy
  background still in it), not the comp.
- **Veil Ref**: the mean colour under the Veil Ref mask (weighted by the soft mask); draw it over pure veil (distant haze,
  sky). The robust choice when Auto picks a bright wall or a cloud.
- **Colour**: the Veil Colour control (RGB, linear working space).

**Amount:** the **Amount** slider (default 0 = nothing removed), or the option **Auto Amount**: per frame, the 1st
percentile of `min_c (F_c / V_c)` over the Region's pixels with `m >= 0.5` (whole frame without a Region). For a clear pixel
with a dark channel of 0 that ratio is exactly `h`; the percentile resists noise. It needs some deep shadow (about 1 % of the
region) inside the region; foliage has it, a flat painted wall does not. It is clearly an option (off by default); while it is
on, the Amount slider is ignored and the footer shows the estimate.

## Inputs, outputs
| Clip | Kind | Carries |
|---|---|---|
| Source (front + source alpha) | mandatory, RGBA/RGB | the picture; its alpha passes through to the output alpha |
| `Region` "Region" | optional mask | where to de-veil (soft). Unconnected = the whole frame (footer says so) |
| `VeilRef` "Veil Ref" | optional mask | pixels of pure veil, for Veil From = Veil Ref |
| Output | RGBA | RGB per View; alpha = the source alpha (1 for an RGB source) |

## Controls (one tab, three columns; ids stored in setups, append only)
| Column | Control (id) | Default | Notes |
|---|---|---|---|
| De-veil | View (`view`) | Result | Result, Region, Floored |
| | Picture Colour (`pictureColour`) | Auto (linear) | Auto / Bypass (see Colour) |
| | Version (label) | | |
| Veil | Amount (`amount`) | 0.00 | 0-0.95, 2 digits |
| | Auto Amount (`autoAmount`) | off | option: the estimate replaces Amount |
| | Veil From (`veilFrom`) | Auto | Auto / Veil Ref / Colour |
| | Veil Colour (`veilColour`) | 0.60 0.65 0.72 | RGB, used with Veil From Colour |
| Support | Debug Logging, Collect Logs, hidden node id (`debugLog`, `collectLogs`, `nodeId`) | | as Plate Merge |
Six exposed controls (View, Picture Colour, Amount, Auto Amount, Veil From, Veil Colour). No "Rebalance": de-veiling already
restores contrast (the division by `1 - h`), and keeping the old mean level would undo the darkening the shot needs.

## Colour (decisions 23, 24, 34)
Plate Merge requests no conversion and documents a scene-linear assumption. De-veil does its maths in linear light, so it
follows decision 34's verified mechanism with a linear target instead of a display one:
- **Auto (linear)**: in GetClipPreferences the factory, after the Support library, sets
  `OfxImageClipPropPreferredColourspaces_Source` on the out args to `["scene_linear", "ofx_scene_linear"]` (the OCIO role
  and the native scene-linear space: `ofx-native-v1.5_aces-v1.3_ocio-v2.3.h:58,821`; `ofxColour.h:184` recommends
  `kOfxColourspaceOfxSceneLinear` for a plug-in that works in scene linear, `ofxColour.h:127` permits a config's roles).
  The Result view's output colourspace answer is then `scene_linear`.
- **Bypass**: no request; the picture is taken as it arrives; the Result view is tagged `OfxColourspace_Source`; the footer
  says the picture must be scene-linear.
- Region and Floored views are mattes: "Matte" (or Raw / ofx_raw by style), as Plate Merge (decision 23).
- The Source's reported colourspace is LOGGED only, never used to decide: Flame reports "Matte" once a mask clip is
  connected (decision 34, `ofx/ml/CLAUDE.md`), and a Region mask is the normal case here.
- Why not decision 24's error footer: it decides from the reported tag, which the mask connection makes unreliable.

## Measured (synthetic, `ofx/plate/tests/test_deveil.cpp`, 2026-12-16)
Scene 320x200: green foliage texture (8 % deep shadows, a highlight at 3.0) veiled with V = (0.55, 0.62, 0.75) at h, inside
a soft tree matte (2 px edge), in front of a veil-coloured sky and hills at 85 % veil.
| Check | h = 0.10 | 0.25 | 0.40 | 0.60 |
|---|---|---|---|---|
| J recovered, true V and h, max rel. error (matte = 1) | 3.6e-7 | 7.9e-7 | 3.3e-6 | 4.1e-6 |
| Auto veil error (max per channel) | < 1e-4 | < 1e-4 | < 1e-4 | < 1e-4 |
| Auto amount (true V / auto V) | .101 / .101 | .251 / .251 | .401 / .401 | .601 / .601 |
| Full auto, mean rel. error of J | .020 | .020 | .020 | .020 |
Noise sigma 0.003 over 5 frames: auto amount .394-.395 (range .0011; a slight low bias from the noise in the percentile).
Outside the region: FNV hash of input = output. Amount too high (0.6 for a true 0.4): > 100 px floored (caught).
Timing at UHD (12 threads, best of 3): everything auto 72 ms, Colour + Amount 6 ms (plus the plugin's copies).
Mutation checks (each caught): no division by `1 - h`; floor at 0 for negative inputs; an upper clamp at 1; region ignored;
auto amount from the maximum ratio; auto veil from all but the brightest dark channel. System test (`deveil_systest`): the
render equals `deveilFrame()` bit for bit for Colour, Auto + Auto Amount, Veil Ref, no Region; alpha = source alpha; caught
mutations: alpha not passed through, Region ignored, the scene-linear request removed (via the log).

## Limits
- One veil and one amount per frame for the whole region. Depth-varying haze (near and far trees in one region) needs two
  nodes with two Region masks. A per-pixel transmission map (full dark-channel dehaze) is not built.
- Auto veil fails when something brighter than the haze has a bright dark channel (white wall, clouds, specular sky): use
  Veil Ref. Auto Amount fails without deep shadows in the region (flat surfaces): use the slider.
- Auto Amount is per frame: steady on synthetic noise (range .001), but a region whose content changes a lot (a camera move
  into the trees) can change the estimate; use the slider and animate if needed.
- The veil is assumed additive and uniform (atmospheric scattering). Glare, lens flare or a defocus halo is not a veil.
- Picture Colour Auto depends on Flame honouring the scene-linear request (UNVERIFIED below).

## UNVERIFIED in Flame (test sheet `ofx/plate/package/DEVEIL_TEST.txt`)
1. The bundle lists two effects ("Plate Merge" and "De-veil") under group "Matte Refine" (the multi-effect pattern is
   verified for Edge Recipes; not yet for this bundle).
2. Sockets: front + source alpha + two blue mask sockets (Region, Veil Ref) in that order, masks arriving Alpha-only (as Matte
   Merge's Detail mask).
3. Picture Colour Auto: whether Flame honours `scene_linear` / `ofx_scene_linear` as a preferred colourspace (decision 34
   verified a display-space name only) and converts the picture to linear; whether the Result goes back to the plate's space
   in the comp (output tagged `scene_linear`). Bypass: whether the picture arrives unconverted once Region is connected
   (Matte Merge's probe saw a conversion with a mask connected).
4. The RGB colour param (Veil Colour): never used in these plugins before; its widget, row count in the column, and the
   space Flame's colour picker works in.
5. Layout (3 columns, labels within 15 characters), footer persistence, proxy, UHD speed in Flame, Batch Render.
6. Mac build (not attempted).
