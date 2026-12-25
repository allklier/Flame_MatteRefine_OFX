// matterefine-run (docs/cli.md) against the plugin, and the file layer:
//   test_cli <work folder> [<MatteRefine.ofx> <matterefine-run>]     without the two: files and text only
// - PNG: all 65536 values round trip; EXR: half precision, a value beyond half's range stays finite;
// - patterns, JSON numbers and strings;
// - the same synthetic frames through the plugin in the Flame-like host and through the tool: the plugin's
//   float output, written by the same writer, equals the tool's files value for value (matte, unmixed RGB,
//   Show Changes), all operations on, with and without a Limit, and after Analyze.
#include <OpenImageIO/imageio.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "image_io.h"
#include "json.h"
#include "ofxColour.h"
#include "ofx_host.h"
#include "ops/refine_params.h"
#include "sequence.h"
#include "synth.h"

using namespace mrcli;
using namespace systest;

namespace {
int failures = 0;
#define CHECK(c)                                       \
  do {                                                 \
    if (!(c)) {                                        \
      std::printf("FAIL line %d: %s\n", __LINE__, #c); \
      ++failures;                                      \
    }                                                  \
  } while (0)

std::vector<float> readAll(const std::string& path, ImageInfo* info = nullptr) {
  ImageInfo i;
  std::vector<float> d;
  std::string e;
  const bool ok = readImage(path,
                            [](const ImageInfo& s, std::vector<int>* pick, std::string*) {
                              for (size_t c = 0; c < s.channels.size(); ++c) pick->push_back(int(c));
                              return true;
                            },
                            &i, &d, &e);
  if (!ok) std::printf("read: %s\n", e.c_str());
  CHECK(ok);
  if (info) *info = i;
  return d;
}

long differ(const std::vector<float>& a, const std::vector<float>& b) {
  if (a.empty() || a.size() != b.size()) return -1;
  long n = 0;
  for (size_t i = 0; i < a.size(); ++i) n += std::memcmp(&a[i], &b[i], 4) != 0;
  return n;
}

void testFiles(const std::string& dir) {
  std::string e;
  std::vector<float> v(65536), back;
  for (int i = 0; i < 65536; ++i) v[size_t(i)] = float(i / 65535.0);
  const std::string png = dir + "/all.png", png2 = dir + "/all2.png", exr = dir + "/all.exr";
  ImageInfo info;
  CHECK(writeImage(png, "png", 256, 256, 1, v, &e));
  back = readAll(png, &info);
  long bad = 0;
  for (int i = 0; i < 65536; ++i) bad += std::lround(double(back[size_t(i)]) * 65535.0) != i;
  CHECK(bad == 0 && info.bits == 16 && info.channels == std::vector<std::string>{"Y"} && info.w == 256);
  CHECK(writeImage(png2, "png", 256, 256, 1, back, &e) && differ(readAll(png2), back) == 0);
  CHECK(writeImage(exr, "exr", 256, 256, 1, v, &e));
  back = readAll(exr, &info);
  CHECK(info.bits == 16 && info.channels == std::vector<std::string>{"Y"});
  double worst = 0;  // half: 11 significant bits, half a step = 2^-12 of the value (below 2^-14: 2^-25)
  for (size_t i = 0; i < v.size(); ++i)
    worst = std::max(worst, std::fabs(double(back[i]) - v[i]) / std::max(double(v[i]), std::ldexp(1.0, -13)));
  std::printf("png: 65536 values, %ld wrong; exr: largest relative error %.3g (2^-11 = %.3g)\n", bad, worst,
              std::ldexp(1.0, -11));
  CHECK(worst <= std::ldexp(1.0, -11));
  const std::vector<float> odd = {70000.0f, -1e9f, 2.5f};
  CHECK(writeImage(exr, "exr", 1, 1, 3, odd, &e));
  CHECK((readAll(exr) == std::vector<float>{65504.0f, -65504.0f, 2.5f}));
  CHECK(writeImage(png, "png", 3, 1, 1, {-1.0f, 2.0f, std::nanf("")}, &e));
  CHECK((readAll(png) == std::vector<float>{0.0f, 1.0f, 0.0f}));
  // A data window smaller than and reaching out of the display window (6x4): placed, 0 outside, cut off.
  OIIO::ImageSpec spec(5, 2, 1, OIIO::TypeFloat);
  spec.x = 2, spec.y = 1, spec.full_x = 0, spec.full_y = 0, spec.full_width = 6, spec.full_height = 4;
  auto out = OIIO::ImageOutput::create("openexr");
  const float dw[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  CHECK(out && out->open(exr, spec) && out->write_image(OIIO::TypeFloat, dw) && out->close());
  CHECK((readAll(exr, &info) == std::vector<float>{0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4,  //
                                                  0, 0, 6, 7, 8, 9, 0, 0, 0, 0, 0, 0}));
  CHECK(info.w == 6 && info.h == 4);
  CHECK(!writeImage(dir + "/none/x.exr", "exr", 1, 1, 1, {0.0f}, &e) && !e.empty());
}

void testText() {
  FramePattern p;
  std::string e;
  CHECK(parsePattern("/a#1/m.%04d.exr", &p, &e) && p.path(7) == "/a#1/m.0007.exr" && p.path(12345) == "/a#1/m.12345.exr");
  CHECK(parsePattern("m.####.PNG", &p, &e) && p.path(1001) == "m.1001.PNG" && p.ext == "png");
  CHECK(parsePattern("m_v2.%d.exr", &p, &e) && p.path(7) == "m_v2.7.exr");
  CHECK(parsePattern("100%_m.%06d.exr", &p, &e) && p.path(7) == "100%_m.000007.exr");
  for (const char* bad : {"m.exr", "m.1001.exr", "m.%04d.%04d.exr", "m.##.%d.exr", "/a.%04d/m.exr", "m.%04d.tif",
                          "m.%4d.exr", "m.%s.exr", "m.%04d", ""})
    CHECK(!parsePattern(bad, &p, &e) && !e.empty());
  for (double v : {0.0, 10.0, 100.0, 0.05, 0.0001, -20.0, 1.0 / 3, double(0.95f), 1e-9, 1e300}) {
    Json j;
    CHECK(parseJson(number(v), &j, &e) && j.number == v);
  }
  CHECK(number(10) == "10" && number(0.05) == "0.05" && number(1e-9) == "1e-09");
  const std::string s = "a \"b\" \\ \n \x01 \xc3\xa9";
  Json j;
  CHECK(parseJson(quoted(s), &j, &e) && j.string == s);
  CHECK(parseJson(" {\"a\": [1, true, null, {}], \"b\": \"\\u00e9\\n\"} ", &j, &e) && j.find("a")->items.size() == 4 &&
        j.find("b")->string == "\xc3\xa9\n");
  for (const char* bad : {"", "{", "{\"a\":}", "[1,]", "{\"a\" 1}", "1 2", "nul", "\"x", "{'a':1}", "1e999", "tru"})
    CHECK(!parseJson(bad, &j, &e) && !e.empty());
}

int run(const std::string& cmd, std::string* out) {
  out->clear();
  FILE* f = popen(cmd.c_str(), "r");
  if (!f) return -1;
  char b[4096];
  for (size_t n; (n = fread(b, 1, sizeof b, f)) > 0;) out->append(b, n);
  const int st = pclose(f);
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

void testAgainstPlugin(const std::string& ofx, const std::string& tool, const std::string& dir) {
  const std::string home = dir + "/home", ocio = home + "/c.ocio";
  mkdir(home.c_str(), 0755);
  setenv("HOME", home.c_str(), 1);
  std::ofstream(ocio) << "colorspaces:\n  - !<ColorSpace>\n    name: ACEScg\n    encoding: scene-linear\n";
  Host host(ofx);
  CHECK(host.loaded() && host.describe() == kOfxStatOK);
  if (!host.loaded()) return;

  const int W = 960, H = 540;
  std::vector<float> region(size_t(W) * H);
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) region[size_t(y) * W + x] = std::min(1.0f, std::max(0.0f, (x - 300) / 100.0f));
  const std::vector<std::string> scenes = {"all", "coarse"};
  std::vector<synth::Scene> frames;
  for (size_t f = 0; f < scenes.size(); ++f) {
    frames.push_back(synth::make(scenes[f], W, H));
    const std::string n = "." + std::to_string(1001 + f) + ".exr";
    CHECK(synth::writeExr(dir + "/matte" + n, W, H, 1, frames[f].matte));
    CHECK(synth::writeExr(dir + "/plate" + n, W, H, 3, frames[f].rgb));
    CHECK(synth::writeExr(dir + "/limit" + n, W, H, 1, region));
  }
  // Every operation on, every other number moved off its default.
  mr::RefineSettings all;
  for (int i = 0; i < mr::kRefineParamCount; ++i) {
    const mr::RefineParamInfo& p = mr::refineParam(i);
    if (p.isBool)
      all.v[i] = std::strcmp(p.key, "enable") == 0;
    else if (i % 2)
      all.v[i] = p.def + 0.25 * (p.displayMax - p.def);
  }
  mr::RefineSettings match = all;
  match.v[mr::kEwMatch] = 1;
  struct Case {
    const char* name;
    const mr::RefineSettings* s;
    bool limit, analyze;
  };
  const Case cases[] = {{"all", &all, false, false},
                        {"all_limit", &all, true, false},
                        {"match", &match, false, false},
                        {"analyze", nullptr, false, true}};
  for (const Case& c : cases) {
    const std::string base = dir + "/" + c.name;
    std::string cmd = "'" + tool + "' --overwrite --first 1001 --last 1002 --matte '" + dir + "/matte.%04d.exr' --plate '" +
                      dir + "/plate.####.exr' --out '" + base + ".%04d.exr' --out-changes '" + base + "_ch.%04d.exr'";
    if (c.limit) cmd += " --limit '" + dir + "/limit.%04d.exr'";
    if (c.analyze) cmd += " --analyze 1001 --analyze-apply";
    if (c.s) {
      cmd += " --picture-colour linear --out-rgb '" + base + "_rgb.%04d.exr'";
      for (int i = 0; i < mr::kRefineParamCount; ++i) {
        const mr::RefineParamInfo& p = mr::refineParam(i);
        cmd += std::string(" --set ") + p.op + "." + p.key + "=" + number(c.s->v[i]);
      }
    }
    std::string out;
    const int code = run(cmd, &out);
    CHECK(code == 0);
    if (code) std::printf("%s\n%s\n", cmd.c_str(), out.c_str());
    CHECK(run(cmd + " --out '" + base + ".%04d.png'", &out) == 2);  // an option twice
    std::string png = cmd;
    png.replace(png.find(base + ".%04d.exr"), (base + ".%04d.exr").size(), base + ".%04d.png");
    CHECK(run(png, &out) == 0);

    Feeds feeds;
    feeds[kOfxImageEffectSimpleSourceClipName] =
        Feed{[&](int f, int, int, std::vector<float>& o) {
               const synth::Scene& s = frames[size_t(f)];
               for (size_t i = 0; i < s.matte.size(); ++i) {
                 for (int k = 0; k < 3; ++k) o[i * 4 + k] = s.rgb[i * 3 + k];
                 o[i * 4 + 3] = s.matte[i];
               }
             },
             4};
    if (c.limit) feeds["Limit"] = Feed{[&](int, int, int, std::vector<float>& o) { o = region; }, 1};
    auto inst = host.createInstance(W, H, 2, feeds, ocio);
    inst->effect().clips[kOfxImageEffectSimpleSourceClipName]->props.setStr(kOfxImageClipPropColourspace, "ACEScg");
    if (c.analyze) inst->press("analyzeFrame");  // at time 0 = frame 1001
    if (c.s)
      for (int i = 0; i < mr::kRefineParamCount; ++i) {
        const mr::RefineParamInfo& p = mr::refineParam(i);
        if (p.isBool)
          inst->setBool(p.id, c.s->v[i] != 0);
        else
          inst->setDouble(p.id, c.s->v[i]);
      }
    for (int f = 0; f < 2; ++f) {
      const std::string n = "." + std::to_string(1001 + f);
      std::string e;
      auto viaWriter = [&](const Rendered& r, int from, int count, const char* format) {
        std::vector<float> v;
        for (size_t i = 0; i < size_t(W) * H; ++i)
          for (int k = 0; k < count; ++k) v.push_back(r.rgba[i * 4 + size_t(from + k)]);
        const std::string p = dir + "/ref." + format;
        CHECK(writeImage(p, format, W, H, count, v, &e));
        return readAll(p);
      };
      inst->setInt("view", 0);
      const Rendered r = inst->render(f);
      CHECK(r.status == kOfxStatOK && inst->persistent.empty());
      const long dExr = differ(readAll(base + n + ".exr"), viaWriter(r, 3, 1, "exr"));
      const long dPng = differ(readAll(base + n + ".png"), viaWriter(r, 3, 1, "png"));
      const long dRgb = c.s ? differ(readAll(base + "_rgb" + n + ".exr"), viaWriter(r, 0, 3, "exr")) : 0;
      inst->setInt("view", 1);
      const long dCh = differ(readAll(base + "_ch" + n + ".exr"), viaWriter(inst->render(f), 0, 3, "exr"));
      long changed = 0;
      for (size_t i = 0; i < frames[size_t(f)].matte.size(); ++i) changed += r.rgba[i * 4 + 3] != frames[size_t(f)].matte[i];
      std::printf("%-10s frame %d: tool vs plugin: exr %ld, png %ld, rgb %ld, changes %ld values differ (%ld px refined)\n",
                  c.name, 1001 + f, dExr, dPng, dRgb, dCh, changed);
      CHECK(dExr == 0 && dPng == 0 && dRgb == 0 && dCh == 0 && changed > 0);
    }
  }
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 && argc != 4) return 2;
  const std::string dir = argv[1];
  mkdir(dir.c_str(), 0755);
  testFiles(dir);
  testText();
  if (argc == 4) testAgainstPlugin(argv[2], argv[3], dir);
  if (failures) {
    std::printf("test_cli: %d FAILED\n", failures);
    return 1;
  }
  std::printf("test_cli: all passed\n");
  return 0;
}
