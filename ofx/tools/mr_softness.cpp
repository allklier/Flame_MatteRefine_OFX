// Match Picture Softness (F4, docs/defocus_match.md), measurement only: for a picture and its matte, prints
// per segment (a square of --segment px on the frame) the picture's edge width measured across the matte's
// 0.5 contour, the confidence, the smoothed target Edge Width would use, and the matte's own width by the
// same estimator, so they can be compared with hand-measured edge profiles. Nothing is changed or written
// except the optional CSV (one row per inside contour pixel).
//
//   mr_softness <picture.npy> <matte.npy | matte.f32> [--size WxH] [--segment px] [--reach px]
//               [--min-contrast c] [--smooth px] [--min-confidence c] [--csv out.csv]
//   mr_softness --synth [WxH]   (the synthetic focus pull, synth "defocus": known sigma, a self-check)
//
// .npy: little-endian float32 or float64, C order, shape (h, w) or (h, w, c) with c = 1, 3 or 4, row 0 =
// the top (as numpy / imageio give an EXR). Picture: c >= 3 its RGB, c = 1 grey. Matte: (h, w), or the
// alpha of c = 4, else channel 0; clamped to 0-1. .f32: raw float32 rows, top first (Save Matte's dump;
// needs --size). The picture is used as given (the plugin does the same, decision 24): export it the way
// Flame hands it to the node. Widths: the full (0-100 %) width of the linear ramp of the same area, px
// (a Gaussian defocus sigma s gives 3.19 s; the 10-90 % width is 0.8 x it).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "ops/picture_softness.h"
#include "synth.h"

namespace {

struct Image {
  int w = 0, h = 0, c = 0;
  std::vector<float> v;  // h * w * c
};

bool readNpy(const std::string& path, Image* im, std::string* err) {
  std::ifstream in(path, std::ios::binary);
  char magic[8];
  if (!in.read(magic, 8) || std::memcmp(magic, "\x93NUMPY", 6) != 0) {
    *err = "not a .npy file";
    return false;
  }
  unsigned hl = 0;
  unsigned char b[4] = {0, 0, 0, 0};
  in.read(reinterpret_cast<char*>(b), magic[6] == 1 ? 2 : 4);
  hl = b[0] | (b[1] << 8) | (b[2] << 16) | (unsigned(b[3]) << 24);
  std::string hdr(hl, ' ');
  in.read(&hdr[0], hl);
  const bool f4 = hdr.find("'<f4'") != std::string::npos, f8 = hdr.find("'<f8'") != std::string::npos;
  if ((!f4 && !f8) || hdr.find("'fortran_order': False") == std::string::npos) {
    *err = "need little-endian float32 or float64, C order: " + hdr;
    return false;
  }
  const size_t sp = hdr.find("'shape': (");
  int d[3] = {0, 0, 1};
  const int got = sp == std::string::npos ? 0 : std::sscanf(hdr.c_str() + sp + 10, "%d, %d, %d", &d[0], &d[1], &d[2]);
  if (got < 2 || d[0] <= 0 || d[1] <= 0 || (got == 3 && d[2] != 1 && d[2] != 3 && d[2] != 4)) {
    *err = "need shape (h, w) or (h, w, 1|3|4): " + hdr;
    return false;
  }
  im->h = d[0];
  im->w = d[1];
  im->c = got == 3 ? d[2] : 1;
  const size_t n = size_t(im->w) * im->h * im->c;
  im->v.resize(n);
  if (f4) {
    in.read(reinterpret_cast<char*>(im->v.data()), std::streamsize(n * 4));
  } else {
    std::vector<double> t(n);
    in.read(reinterpret_cast<char*>(t.data()), std::streamsize(n * 8));
    for (size_t i = 0; i < n; ++i) im->v[i] = float(t[i]);
  }
  if (!in) {
    *err = "short file";
    return false;
  }
  return true;
}

bool readF32(const std::string& path, int w, int h, Image* im, std::string* err) {
  if (w <= 0 || h <= 0) {
    *err = ".f32 needs --size WxH";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  im->w = w;
  im->h = h;
  im->c = 1;
  im->v.resize(size_t(w) * h);
  if (!in.read(reinterpret_cast<char*>(im->v.data()), std::streamsize(im->v.size() * 4))) {
    *err = "short file";
    return false;
  }
  return true;
}

double median(std::vector<double> v) {
  if (v.empty()) return -1;
  std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
  return v[v.size() / 2];
}

int usage() {
  std::fprintf(stderr,
               "usage: mr_softness <picture.npy> <matte.npy|matte.f32> [--size WxH] [--segment px] [--reach px]\n"
               "                   [--min-contrast c] [--smooth px] [--min-confidence c] [--csv out.csv]\n"
               "       mr_softness --synth [WxH]\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return usage();
  mr::SoftnessParams p;
  int segment = 32, sw = 0, sh = 0;
  std::string csv;
  std::vector<std::string> files;
  bool synthMode = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--synth") synthMode = true;
    else if (a == "--segment") segment = std::max(4, std::atoi(next()));
    else if (a == "--reach") p.reachPx = std::atof(next());
    else if (a == "--min-contrast") p.minContrast = std::atof(next());
    else if (a == "--smooth") p.smoothPx = std::atof(next());
    else if (a == "--min-confidence") p.minConfidence = std::atof(next());
    else if (a == "--csv") csv = next();
    else if (a == "--size") {
      if (std::sscanf(next(), "%dx%d", &sw, &sh) != 2) return usage();
    } else if (!a.empty() && a[0] == '-') return usage();
    else files.push_back(a);
  }
  int w = 0, h = 0;
  std::vector<float> rgb, matte, sigma;
  std::vector<uint8_t> zone;
  if (synthMode) {
    w = 1920;
    h = 1080;
    if (!files.empty() && std::sscanf(files[0].c_str(), "%dx%d", &w, &h) != 2) return usage();
    const synth::Scene s = synth::makeDefocus(w, h, 1.0 * h / 1080, 4.5 * h / 1080, &sigma);
    rgb = s.rgb;
    matte = s.matte;
    zone = s.label;
    std::printf("synthetic focus pull %dx%d: sigma %.2f -> %.2f px left to right (true width 3.19 sigma); zones: "
                "0 clean, 1 haze, 2 texture\n",
                w, h, 1.0 * h / 1080, 4.5 * h / 1080);
  } else {
    if (files.size() != 2) return usage();
    Image pic, mat;
    std::string err;
    if (!readNpy(files[0], &pic, &err)) {
      std::fprintf(stderr, "%s: %s\n", files[0].c_str(), err.c_str());
      return 1;
    }
    const bool f32 = files[1].size() > 4 && files[1].compare(files[1].size() - 4, 4, ".f32") == 0;
    if (!(f32 ? readF32(files[1], sw, sh, &mat, &err) : readNpy(files[1], &mat, &err))) {
      std::fprintf(stderr, "%s: %s\n", files[1].c_str(), err.c_str());
      return 1;
    }
    if (pic.w != mat.w || pic.h != mat.h) {
      std::fprintf(stderr, "picture %dx%d and matte %dx%d differ in size\n", pic.w, pic.h, mat.w, mat.h);
      return 1;
    }
    w = pic.w;
    h = pic.h;
    const size_t n = size_t(w) * h;
    rgb.resize(n * 3);
    matte.resize(n);
    for (size_t i = 0; i < n; ++i) {
      for (int c = 0; c < 3; ++c) rgb[i * 3 + c] = pic.v[i * pic.c + (pic.c >= 3 ? c : 0)];
      const float m = mat.v[i * mat.c + (mat.c == 4 ? 3 : 0)];
      matte[i] = m > 0.0f ? (m < 1.0f ? m : 1.0f) : 0.0f;
    }
    std::printf("%s + %s: %dx%d, picture %d channel(s), used as given\n", files[0].c_str(), files[1].c_str(), w, h,
                pic.c);
  }
  std::vector<mr::SoftnessSample> s;
  mr::SoftnessStats st;
  mr::measurePictureSoftness(matte.data(), rgb.data(), w, h, p, nullptr, &s, &st, true);
  std::printf("params: reach %.1f px, min contrast %.3f, smooth %.1f px, min confidence %.2f; segments of %d px\n",
              p.reachPx, p.minContrast, p.smoothPx, p.minConfidence, segment);
  std::printf("inside contour px %lld, measured %lld, with a target %lld (median target %.2f px)\n\n", st.contour,
              st.measured, st.targets, st.medianTarget);
  std::printf("%6s %6s %5s %5s %7s %6s %7s %7s %7s%s\n", "x0", "y0", "px", "meas", "picW", "conf", "target", "tgt%",
              "matteW", synthMode ? "   trueW zone" : "");
  struct Seg {
    std::vector<double> width, conf, target, matteW, trueW;
    int n = 0, measured = 0, targets = 0;
    std::map<int, int> zones;
  };
  std::map<std::pair<int, int>, Seg> segs;
  for (const auto& a : s) {
    Seg& g = segs[{a.y / segment, a.x / segment}];
    ++g.n;
    if (a.width >= 0) {
      ++g.measured;
      g.width.push_back(a.width);
      g.conf.push_back(a.confidence);
    }
    if (a.target >= 0) {
      ++g.targets;
      g.target.push_back(a.target);
    }
    if (a.matteWidth >= 0) g.matteW.push_back(a.matteWidth);
    if (synthMode) {
      g.trueW.push_back(3.1915 * sigma[size_t(a.y) * w + a.x]);
      ++g.zones[zone[size_t(a.y) * w + a.x]];
    }
  }
  for (const auto& kv : segs) {
    const Seg& g = kv.second;
    std::printf("%6d %6d %5d %5d %7.2f %6.2f %7.2f %6.0f%% %7.2f", kv.first.second * segment, kv.first.first * segment,
                g.n, g.measured, median(g.width), median(g.conf), median(g.target), 100.0 * g.targets / g.n,
                median(g.matteW));
    if (synthMode) {
      int z = 0, best = -1;
      for (const auto& zz : g.zones)
        if (zz.second > best) {
          best = zz.second;
          z = zz.first;
        }
      std::printf(" %7.2f %4d", median(g.trueW), z);
    }
    std::printf("\n");
  }
  std::printf("\npicW = the picture's edge width (median of the measured px), conf = their median confidence, target "
              "= what Edge Width would use (-1: none, the matte keeps its width), tgt%% = share of the segment's px "
              "with a target, matteW = the matte's own width now. -1 = none.\n");
  if (!csv.empty()) {
    std::ofstream out(csv);
    out << "x,y,picture_width,confidence,centre,contrast,target,target_confidence,matte_width\n";
    for (const auto& a : s)
      out << a.x << "," << a.y << "," << a.width << "," << a.confidence << "," << a.centre << "," << a.contrast << ","
          << a.target << "," << a.targetConfidence << "," << a.matteWidth << "\n";
    std::printf("per contour pixel: %s (%zu rows)\n", csv.c_str(), s.size());
    if (!out) return 1;
  }
  return 0;
}
