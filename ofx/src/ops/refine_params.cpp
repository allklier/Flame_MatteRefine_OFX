#include "ops/refine_params.h"

namespace mr {
namespace {

// index, OFX id, op, key, label, unit, bool, default, min, max, slider min, max, digits, increment, hint
const RefineParamInfo kParams[] = {
    {kCbEnable, "cbEnable", "clean", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Remove small islands outside the subject and crush background haze beyond the edge."},
    {kCbMaxIsland, "cbMaxIsland", "clean", "maxIsland", "Max Island %", "%", false, 0.05, 0.0, 10.0, 0.0, 1.0, 3, 0.01,
     "Islands up to this % of the frame area are removed with their fringe. 0 = keep all."},
    {kCbBelow, "cbBackgroundBelow", "clean", "backgroundBelow", "Background Below", "", false, 0.15, 0.01, 0.5, 0.0, 0.5, 3, 0.01,
     "Matte below this is background or haze; islands and the crush edge are measured at it."},
    {kCbCrush, "cbCrush", "clean", "crush", "Crush Beyond px", "px", false, 4.0, 0.0, 100.0, 0.0, 30.0, 1, 0.5,
     "Everything farther than this outside the edge becomes 0. 0 = no crush."},
    {kCbFeather, "cbCrushFeather", "clean", "crushFeather", "Crush Feather px", "px", false, 2.0, 0.0, 20.0, 0.0, 10.0, 1, 0.5,
     "The crush fades in over this many pixels."},
    {kFhEnable, "fhEnable", "fill", "enable", "Enable", "", true, 1, 0, 1, 0, 1, 0, 1,
     "Fill holes enclosed by solid matte with white."},
    {kFhThreshold, "fhThreshold", "fill", "solidAbove", "Solid Above", "", false, 0.95, 0.0, 1.0, 0.0, 1.0, 3, 0.01,
     "Matte at or above this value counts as solid."},
    {kFhMaxHole, "fhMaxHole", "fill", "maxHole", "Max Hole %", "%", false, 1.0, 0.0, 100.0, 0.0, 10.0, 2, 0.1,
     "Holes larger than this percentage of the frame stay open (real gaps, e.g. an arm on a hip). 0 = "
     "fill every enclosed hole."},
    {kFhBridge, "fhBridge", "fill", "bridgeGaps", "Bridge Gaps px", "px", false, 0.0, 0.0, 200.0, 0.0, 20.0, 1, 0.5,
     "Also fill holes whose solid edge has a gap up to this many pixels wide. 0 = only fully enclosed "
     "holes."},
    {kFhRim, "fhRim", "fill", "rim", "Rim px", "px", false, 1.0, 0.0, 50.0, 0.0, 5.0, 1, 0.5,
     "Also lift the soft rim around a filled hole to white, up to this many pixels into the solid matte."},
    {kFhClosedLeft, "fhClosedLeft", "fill", "closedLeft", "Left Closed", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Treat this frame edge as solid, e.g. a subject cut by the frame: holes reaching it are filled."},
    {kFhClosedRight, "fhClosedRight", "fill", "closedRight", "Right Closed", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Treat this frame edge as solid, e.g. a subject cut by the frame: holes reaching it are filled."},
    {kFhClosedTop, "fhClosedTop", "fill", "closedTop", "Top Closed", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Treat this frame edge as solid, e.g. a subject cut by the frame: holes reaching it are filled."},
    {kFhClosedBottom, "fhClosedBottom", "fill", "closedBottom", "Bottom Closed", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Treat this frame edge as solid, e.g. a subject cut by the frame: holes reaching it are filled."},
    {kScEnable, "scEnable", "core", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Make everything deeper than Depth inside the matte solid white; the outer Depth pixels of edge are"
     " not touched."},
    {kScDepth, "scDepth", "core", "depth", "Depth px", "px", false, 6.0, 0.0, 200.0, 0.0, 50.0, 1, 0.5,
     "The core starts this many pixels inside the edge. Smaller = more of the soft edge becomes solid."},
    {kScFeather, "scFeather", "core", "feather", "Feather px", "px", false, 2.0, 0.0, 50.0, 0.0, 10.0, 1, 0.5,
     "The core fades in over this many pixels after Depth, so its edge is smooth. 0 = a hard core."},
    // Min not 0: nothing is below 0, so the whole frame would be core and turn white (Flame test 3).
    {kScEdgeAt, "scEdgeAt", "core", "edgeAt", "Edge At", "", false, 0.5, 0.01, 1.0, 0.0, 1.0, 3, 0.01,
     "The matte value where the edge is measured from."},
    {kCsEnable, "csEnable", "smooth", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Take wiggle and chatter off the edge line; the edge's softness and corners are kept."},
    {kCsSmooth, "csSmooth", "smooth", "smooth", "Smooth px", "px", false, 30.0, 5.0, 100.0, 0.0, 100.0, 1, 1.0,
     "Wiggles up to this wavelength are removed."},
    {kCsMaxShift, "csMaxShift", "smooth", "maxShift", "Max Shift px", "px", false, 1.5, 0.25, 3.0, 0.0, 3.0, 2, 0.25,
     "The edge never moves farther than this."},
    {kCsCorner, "csCorner", "smooth", "corner", "Corner deg", "deg", false, 20.0, 10.0, 90.0, 0.0, 90.0, 0, 1.0,
     "Turns sharper than this are corners and kept."},
    {kCsEdgeAt, "csEdgeAt", "smooth", "edgeAt", "Edge At", "", false, 0.5, 0.05, 0.95, 0.0, 0.95, 3, 0.01,
     "The matte value of the edge line that is smoothed."},
    {kSgEnable, "sgEnable", "grow", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Move the edge out (grow) or in (shrink); each part of the edge keeps its softness."},
    {kSgAmount, "sgAmount", "grow", "amount", "Grow (-Shrink) px", "px", false, 1.0, -20.0, 20.0, -10.0, 10.0, 2, 0.25,
     "Pixels to move the edge outward; negative moves it inward."},
    {kEwEnable, "ewEnable", "width", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Give the whole edge one consistent softness."},
    {kEwWidth, "ewWidth", "width", "width", "Edge Width px", "px", false, 2.0, 0.5, 16.0, 0.0, 16.0, 2, 0.25,
     "The edge's target width, from clear to solid."},
    {kEwMix, "ewMix", "width", "mix", "Width Mix", "", false, 1.0, 0.0, 1.0, 0.0, 1.0, 2, 0.05,
     "0 = the input edge, 1 = the target width."},
    {kEwMatch, "ewMatchPicture", "width", "matchPicture", "Match Picture", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Take each edge's width from the picture's own edge softness (a focus pull: the matte as soft as "
     "the defocused picture) instead of Edge Width px. Where the picture's edge is too faint, textured "
     "or not at the matte's edge, the matte keeps its own width."},
    {kSnEnable, "snEnable", "snap", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Pull the edge onto the picture's edges (front input); only near the edge."},
    {kSnRadius, "snRadius", "snap", "radius", "Radius px", "px", false, 8.0, 1.0, 32.0, 0.0, 32.0, 1, 0.5,
     "The window the picture is compared in."},
    {kSnBand, "snBand", "snap", "band", "Band px", "px", false, 12.0, 0.0, 64.0, 0.0, 64.0, 1, 0.5,
     "Changes reach this far from the edge or a soft matte area."},
    {kSnDetail, "snDetail", "snap", "detail", "Detail", "", false, 0.5, 0.0, 1.0, 0.0, 1.0, 2, 0.05,
     "Higher follows weaker picture edges."},
    {kSnFromPicture, "snFromPicture", "snap", "fromPicture", "Edge From Picture", "", false, 0.35, 0.0, 1.0, 0.0, 1.0, 2, 0.05,
     "0 = keep the matte's own softness, 1 = take the softness from the picture."},
    {kFgEnable, "fgEnable", "unmix", "enable", "Enable", "", true, 0, 0, 1, 0, 1, 0, 1,
     "Removes the old background's colour from soft edges (RGB only, the matte is unchanged); View "
     "Picture shows it."},
    {kFgSmoothness, "fgSmoothness", "unmix", "smoothness", "Edge Smoothness", "", false, 0.005, 0.0001, 0.5, 0.0, 0.2, 4, 0.001,
     "Higher = flatter foreground colour in the edge."},
    {kFgExtend, "fgExtend", "unmix", "extend", "Extend px", "px", false, 3.0, 0.0, 20.0, 0.0, 20.0, 1, 0.5,
     "Also solve this far beyond the soft edge."},
    {kFgIgnore, "fgIgnore", "unmix", "ignoreOuter", "Ignore Outer px", "px", false, 3.0, 0.0, 20.0, 0.0, 10.0, 1, 0.5,
     "Estimate the colour only from pixels this deep inside the edge, so a matte that is too big (green "
     "edge) still unmixes. Shrink / Grow's amount is added when it is on."},
    {kFgMix, "fgMix", "unmix", "mix", "Mix", "", false, 1.0, 0.0, 1.0, 0.0, 1.0, 2, 0.05,
     "0 = the picture, 1 = the clean foreground colour."},
};
static_assert(sizeof kParams / sizeof kParams[0] == kRefineParamCount, "one row per RefineParam");

const RefineOpInfo kOps[] = {
    {"clean", "Clean & Crush"},   {"fill", "Fill Holes"},          {"core", "Solid Core"},
    {"smooth", "Contour Smooth"}, {"grow", "Shrink / Grow"},       {"width", "Edge Width"},
    {"snap", "Snap to Image"},    {"unmix", "Edge Colour Unmix"},
};
static_assert(sizeof kOps / sizeof kOps[0] == kRefineOpCount, "one row per operation");

}  // namespace

const RefineParamInfo& refineParam(int index) { return kParams[index]; }
const RefineOpInfo& refineOp(int index) { return kOps[index]; }

RefineSettings::RefineSettings() {
  for (int i = 0; i < kRefineParamCount; ++i) v[i] = kParams[i].def;
}

}  // namespace mr
