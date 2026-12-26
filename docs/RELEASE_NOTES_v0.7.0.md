# Matte Refine 0.5.0, Matte Refine ML 0.3.0, Plate Tools 0.2.0, tag v0.7.0

| Plugin | Version | Packages |
|---|---|---|
| **Matte Refine** | 0.5.0 | Rocky Linux 9, macOS 15+ (Apple Silicon). The Linux package also holds the command line `matterefine-run`. |
| **Matte Refine ML** | 0.3.0 | Rocky Linux 9 (NVIDIA GPU). |
| **Plate Tools** | 0.2.0 | Rocky Linux 9, macOS 15+ (Apple Silicon). |

Matte Merge (0.1.0, its Mac package is not rebuilt for this release) and Edge Recipes (0.1.0, experimental, source only) are unchanged and not re-released; the earlier Matte Merge package stays
current.

## What is new
- **Limit input** (Matte Refine and Matte Refine ML): an optional mask clip. Every operation acts only inside it; outside it the matte is
  bit-identical, and with nothing connected the result is the same as before. Edge Refine skips the tiles outside the Limit, so it is also faster.
- **Match Picture** (Matte Refine, Edge Width): for focus pulls. It measures how soft the picture's edge is along the matte contour and gives the
  matte edge the same width. Where the picture gives no reliable measure (haze, texture, low contrast) the matte keeps its own width. Off by
  default. Checked on synthetic defocus only.
- **De-veil** (Plate Tools, second effect): removes a uniform haze from a foreground inside a mask, F' = (F - h V)/(1 - h), in scene-linear light;
  veil colour from the picture (dark channel), a reference mask or a colour; Amount can be automatic. Amount defaults to 0.
- **Plate Merge**: an **Exclusive** matte (exactly one of the two persons), as a View and as a Matte Out option.
- **matterefine-run** (Linux package of Matte Refine): all Matte Refine operations on image sequences (EXR, 16-bit PNG) without Flame, with the same
  code as the node; progress lines, a JSON record, exit codes, stops cleanly on a signal. It needs OpenImageIO 2.5 from a conda environment:
  `docs/cli.md`.
- Matte Refine now reads and applies its parameters through one shared table and chain (the node and the command line use the same code).

## Tested
Unit and host system tests (69 of 69 pass in the full suite; four tests that need the ML models are skipped there), synthetic scenes, and the
command line on a 100-frame UHD run. **Not yet tried in Flame:** the Limit input (socket position, and whether Flame converts the picture when a
second clip is connected), Match Picture on real footage, De-veil, and Matte Refine after the shared-chain change. **Not yet tried on macOS.**
Mac packages are not signed or notarised; the installer removes the quarantine flag.

## Packages
`MatteRefine-0.5.0-linux-x86_64.tar.gz`, `MatteRefineML-0.3.0-linux-x86_64.tar.gz`, `PlateTools-0.2.0-linux-x86_64.tar.gz`,
`MatteRefine-0.5.0-macos-arm64.tar.gz`, `PlateTools-0.2.0-macos-arm64.tar.gz`, `SHA256SUMS`. Install as before (README, "Install"): quit Flame,
unpack, `sudo ./install.sh`, restart Flame.
