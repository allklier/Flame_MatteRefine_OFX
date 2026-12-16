# Limit (F1): an optional region mask on Matte Refine and Matte Refine ML

Written 2026-12-16 by agent f1_region (branch f1-f4-region-defocus). Status: BUILT and unit / system tested
on Linux with the Flame-like host; NOT tried in Flame. Decisions below are PROPOSED until recorded in
CLAUDE.md. Motivation: a production test (exterior key behind a glass facade) found that every op acts on
the whole frame: Snap / Temporal / Edge Refine moved good straight edges 0.3-5.5 px and erased thin
hold-outs, so the user had to wrap the node in a garbage-roto comp by hand (proposal F1).

## Behaviour
- Clip `Limit` (label "Limit"), optional, `setIsMask(true)`, components Alpha / RGBA / RGB (as Matte
  Merge's `FocusRegion`, `ofx/merge/src/plugin_merge.cpp:634-641`). Alpha-only: the value; RGBA: the alpha;
  RGB: the red. Clamped to 0-1, NaN 0. Only frame t is read (the ML neighbours are not limited per frame).
- **Per operation**: `out = in + w (op(in) - in)`, `in` = that op's input (the previous op's limited
  output). w = 0: `in` bit for bit; w = 1: `op(in)` bit for bit (`ops/region_limit.*`, `limitToRegion`).
- **Unconnected**: the code paths of before (ops in place, no weight). A/B against main 4749655 (all eight
  ops on, synth scenes all / coarse / fgcolor, Views Picture / Show Changes / Matte; ML Jump Repair +
  Temporal, Views Matte / Jumps, three frames): output hashes identical.
- **Connected but unusable** (other bounds than the picture, not float, fetch fails): weight 0 everywhere,
  i.e. the node passes the matte (and picture) through, with a footer. Empty Limit: footer, no change.
  Why not ignore it: someone who connected a Limit relies on the outside staying untouched.
- No new params, no new View: Show Changes (plugin 1) / Changes (plugin 2) already show where it acted;
  the DEBUG (plugin 1) / INFO (plugin 2) render line logs the Limit's channels and coverage.

### Why per operation, not once at the end
Once at the end (`out = in + w (chain(in) - in)`) would give the same outside the region, but the ops
would see changes made outside it by earlier ops (e.g. Clean & Crush removing an island beyond the
Limit changes what Fill Holes treats as outside), so the result inside would depend on what happens
outside. Per op, every op sees exactly the matte the user will get, the ML steps can skip work outside
(Edge Refine tiles, Temporal flow), and the rule is the one Snap to Image and Temporal already had.

### Per operation
| Plugin | Op | How the Limit applies |
|---|---|---|
| 1 | Clean & Crush, Fill Holes, Solid Core, Contour Smooth, Shrink / Grow, Edge Width | the op writes out of place, `limitToRegion` blends, buffers swap (one pass, no copy) |
| 1 | Snap to Image | its existing `weight` argument (`snap_to_image.h`), = `limitToRegion` after it bit for bit (tested) |
| 1 | Edge Colour Unmix | `limitToRegion` on the 3-channel result: the picture outside the Limit |
| 2 | Jump Repair | `limitToRegion` after `repairJumps` (its View "Jumps" marks are not limited) |
| 2 | Temporal | `stabilise(..., weight)` (`temporal.h:100-107`): w 0 reads no neighbour; an all-zero weight skips the flow |
| 2 | Smart Fill | `limitToRegion` after `smartFill` (the segmentation still runs on the whole frame) |
| 2 | Edge Refine | `RefineParams::weight`: blend weight x w in `blendBack`; tiles whose unknown pixels all have w 0 are not selected (the model input keeps the true trimap, so every tile that touches a weighted unknown pixel is identical to the unlimited run, hence w 1 = unlimited bit for bit) |

## Cost
`limitToRegion` threaded (`mr::parallelFor`): UHD 2.2 ms per op on 16 threads (dev box); about 18 ms with
all eight ops of plugin 1 on, only when a Limit is connected. Edge Refine gets cheaper with a small Limit
(synthetic: tiles 22 -> 15, 12 -> 9).

## Tests (Linux dev build)
- `region_limit` (smoke, `ofx/tests/test_region_limit.cpp`): every plugin-1 op on synth "all" with a soft
  region: outside bit for bit the input, inside the op's result, the ramp a partial step on the same side;
  Snap's own weight = the helper; weight edge cases (NaN, < 0, > 1).
- `ml_edge_refine` (`testLimit`): tiles drop and model calls = selected tiles, outside / inside bit-exact,
  all-zero and NaN weight = no tile, all-one = no weight.
- `ml_render_chain` (`testLimitChain`): all four steps, each by hand with the region; outside bit-exact, a
  one-frame jump blob outside the region stays, tiles drop, all-one = no region.
- `refine_systest` (8): the clip is an optional mask; all ops on: alpha and RGB hashes outside the region
  equal the input's; all-one Limit = no Limit (all four channels); empty Limit = input + footer;
  disconnecting again = no Limit.
- `ml_systest`: clip described; Jump Repair with half a jump inside the Limit: outside the input, inside the
  core; all-one and disconnected = the core.

## UNVERIFIED in Flame (test sheet items for the maintainer)
1. Socket: with one mask clip in the filter context Flame should show one red + two blue sockets, the
   first blue = the source alpha, the second = Limit (Matte Merge probe, mask variant, 2026-10-24; Edge
   Recipes probe 2026-11-12: masks arrive Alpha-only, full bounds). Not checked for these two nodes.
2. **Colour side effect (likely):** the Matte Merge probe saw that once a second clip is CONNECTED, Flame
   delivers the picture converted and tags Source "Matte" (`ofx/merge/CLAUDE.md`, probe result (2)).
   If that holds here: plugin 1's Edge Colour Unmix will show its "needs a scene-linear picture" error
   while a Limit is connected, and Snap to Image sees other picture values; plugin 2's Picture Colour
   Bypass would no longer be raw. Check the log's colour lines with the Limit connected and disconnected.
   No fix built (decision 34's preferred-colourspace route is the option, untested with a second clip).
3. Saved setups from before load with the Limit unconnected (a new optional clip; expected harmless).
4. Proxy render: the Limit arrives at the picture's proxy size (else the "cannot be used" footer).
5. Speed in Flame with a Limit connected at UHD.

## Interim summary (written before F4 started)
F1 done: code, tests (targeted: 7/7 of the touched suites, then the whole build's ctest 27 passed, 4
skipped model tests), user guide text (section 1, inputs of both nodes). Commits on branch
f1-f4-region-defocus. Phase 2 (F4, Match Picture Softness): `docs/defocus_match.md`.
