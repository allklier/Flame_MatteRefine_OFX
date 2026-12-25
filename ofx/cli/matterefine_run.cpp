// matterefine-run: Matte Refine (plugin 1) without a host: reads a matte sequence (and the picture and a
// Limit where needed), runs the plugin's own chain (ops/refine_chain.h) and writes the refined mattes.
// Contract (options, exit codes, stdout, the JSON record) and differences from the node: docs/cli.md.

#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "image_io.h"
#include "json.h"
#include "ops/refine_chain.h"
#include "ops/threads.h"
#include "sequence.h"

using namespace mr;
using namespace mrcli;

namespace {

enum Exit { kDone = 0, kFailed = 1, kUsage = 2, kInput = 3, kExists = 4, kInterrupted = 5 };
const char* const kStatus[] = {"done", "failed", "usage", "input", "exists", "interrupted"};

struct Stop : std::runtime_error {  // ends the run with this exit code
  Exit code;
  Stop(Exit code, const std::string& what) : std::runtime_error(what), code(code) {}
};

volatile sig_atomic_t gSignal = 0;
void onSignal(int s) { gSignal = s; }

void catchSignals() {
  signal(SIGPIPE, SIG_IGN);  // a closed stdout does not stop the job
  for (int s : {SIGTERM, SIGINT, SIGHUP}) {
    struct sigaction old;
    if (sigaction(s, nullptr, &old) == 0 && old.sa_handler == SIG_IGN) continue;  // nohup
    struct sigaction sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sa_handler = onSignal;
    sa.sa_flags = SA_RESTART;  // file reads and writes go on
    sigaction(s, &sa, nullptr);
  }
}

std::string paramName(int i) { return std::string(refineParam(i).op) + "." + refineParam(i).key; }

std::string paramText(int i, double v) {
  return refineParam(i).isBool ? (v != 0.0 ? "true" : "false") : number(v);
}

const char* const kHelp =
    R"(matterefine-run: Matte Refine without Flame, on image sequences.

Usage:
  matterefine-run --matte PATTERN --out PATTERN --first N --last N [options]
  matterefine-run --matte PATTERN --analyze FRAME [options]

PATTERN is a file path with one frame number in the file name, as %04d or ####: /dir/matte.%04d.exr.
Only .exr and .png. Outputs keep the input's frame numbers.

Input:
  --matte PATTERN         the matte to refine (required)
  --matte-channel NAME    the channel that holds it; mean = the mean of R, G and B.
                          Default: A, else Y, else the only channel; anything else is an error
  --plate PATTERN         the picture (R, G, B); needed by snap, unmix and width.matchPicture
  --limit PATTERN         the operations act only inside this mask (its A, else Y, else R)
  --first N --last N      the frame range, both included; a missing file is an error (exit 3)

Output:
  --out PATTERN           the refined matte, one channel (Y): .png = 16 bit, .exr = half float
  --out-rgb PATTERN       the picture with unmixed edges (needs unmix.enable), .exr only
  --out-changes PATTERN   the input matte in grey, raised pixels magenta, lowered green
  --overwrite             replace existing files (default: exit 4 before anything runs)
  --record FILE           also write the last stdout line (the JSON record) to FILE

Settings:
  --set OP.PARAM=VALUE    set a parameter (list below); repeatable, wins over --params
  --params FILE           JSON: {"fill.enable": false, "clean.crush": 4}, or an earlier record
  --analyze FRAME         without --analyze-apply: print the settings Analyze Frame suggests for
                          this frame of the matte (JSON, usable as --params) and exit
  --analyze-apply         run with them; --params and --set win over them
  --picture-colour C      linear or display: what the plate holds. unmix needs linear; nothing is
                          converted
  --scale S               the files are proxies at this scale (0 < S <= 1): px values are multiplied
                          by it (default 1)
  --threads N             default: all processors

  --version, --help

Stdout: "PROGRESS frame=1001 done=1 total=40" per finished frame, then the JSON record on one line.
Exit codes: 0 done, 1 failed, 2 usage, 3 input problem, 4 an output exists, 5 interrupted.

Parameters (px = full-resolution pixels). The operations run in this order. As in the plugin,
Fill Holes is the only one on by default: --set fill.enable=false turns it off.
)";

void printHelp() {
  std::fputs(kHelp, stdout);
  for (int o = 0; o < kRefineOpCount; ++o) {
    std::printf("\n  %s\n", refineOp(o).label);
    for (int i = 0; i < kRefineParamCount; ++i) {
      const RefineParamInfo& p = refineParam(i);
      if (std::strcmp(p.op, refineOp(o).op) != 0) continue;
      const std::string range = p.isBool ? "true, false"
                                         : number(p.min) + " to " + number(p.max) + (*p.unit ? " " : "") + p.unit;
      std::printf("    %-22s default %-6s (%s)\n        %s\n", paramName(i).c_str(), paramText(i, p.def).c_str(),
                  range.c_str(), p.hint);
    }
  }
}

double parseNumber(const std::string& what, const std::string& text) {
  char* end = nullptr;
  const double v = std::strtod(text.c_str(), &end);
  if (text.empty() || *end || text.find_first_not_of("0123456789+-.eE") != std::string::npos || !std::isfinite(v))
    throw Stop(kUsage, what + ": '" + text + "' is not a number");
  return v;
}

int parseInt(const std::string& what, const std::string& text, int min, int max) {
  const double v = parseNumber(what, text);
  if (v != std::floor(v) || v < min || v > max)
    throw Stop(kUsage, what + ": '" + text + "' is not a whole number from " + std::to_string(min) + " to " +
                           std::to_string(max));
  return int(v);
}

int findParam(const std::string& name) {
  for (int i = 0; i < kRefineParamCount; ++i)
    if (paramName(i) == name) return i;
  throw Stop(kUsage, "unknown parameter '" + name + "' (--help lists them)");
}

double checkRange(int i, double v) {
  const RefineParamInfo& p = refineParam(i);
  if (v < p.min || v > p.max)
    throw Stop(kUsage, paramName(i) + ": " + number(v) + " is outside " + number(p.min) + " to " + number(p.max));
  return v;
}

using Overrides = std::vector<std::pair<int, double>>;  // parameter, value

void readParamsFile(const std::string& path, Overrides* out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw Stop(kUsage, "--params: cannot read " + path);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  Json root;
  std::string error;
  if (!parseJson(text, &root, &error)) throw Stop(kUsage, "--params: " + path + ": " + error);
  const Json* p = root.find("params");  // a record or an --analyze result
  if (!p) p = &root;
  if (p->type != Json::Object) throw Stop(kUsage, "--params: " + path + ": expected {\"op.param\": value, ...}");
  for (const auto& m : p->members) {
    const int i = findParam(m.first);
    if (m.second.type != (refineParam(i).isBool ? Json::Bool : Json::Number))
      throw Stop(kUsage, "--params: " + m.first + " must be " + (refineParam(i).isBool ? "true or false" : "a number"));
    out->emplace_back(i, refineParam(i).isBool ? double(m.second.boolean) : checkRange(i, m.second.number));
  }
}

void parseSet(const std::string& text, Overrides* out) {
  const size_t eq = text.find('=');
  if (eq == std::string::npos) throw Stop(kUsage, "--set " + text + ": expected OP.PARAM=VALUE");
  const int i = findParam(text.substr(0, eq));
  const std::string v = text.substr(eq + 1);
  if (!refineParam(i).isBool) {
    out->emplace_back(i, checkRange(i, parseNumber("--set " + paramName(i), v)));
  } else if (v == "true" || v == "1" || v == "false" || v == "0") {
    out->emplace_back(i, v == "true" || v == "1");
  } else {
    throw Stop(kUsage, "--set " + paramName(i) + ": '" + v + "' is not true or false");
  }
}

// ---- files ----

using FileId = std::pair<dev_t, ino_t>;

bool fileId(const std::string& path, FileId* id) {
  struct stat st;
  if (stat(path.c_str(), &st) != 0) return false;
  *id = FileId(st.st_dev, st.st_ino);
  return true;
}

bool exists(const std::string& path) {
  struct stat st;
  return lstat(path.c_str(), &st) == 0;
}

std::string folderOf(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? "" : path.substr(0, slash + 1);
}

void makeFolders(const std::string& folder) {
  for (size_t i = 1; i <= folder.size(); ++i)
    if (i == folder.size() || folder[i] == '/') mkdir(folder.substr(0, i).c_str(), 0777);
  struct stat st;
  if (!folder.empty() && (stat(folder.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)))
    throw Stop(kFailed, "cannot create the folder " + folder);
}

// A file written under a temporary name next to its place, then renamed: never seen half written. Not
// published, it is removed.
class TempFile {
 public:
  explicit TempFile(const std::string& path)
      : path_(path), temp_(folderOf(path) + ".matterefine-" + std::to_string(getpid()) + "-" +
                           path.substr(folderOf(path).size())) {}
  TempFile(const TempFile&) = delete;
  TempFile& operator=(const TempFile&) = delete;
  ~TempFile() {
    if (!published_) unlink(temp_.c_str());
  }
  const std::string& temp() const { return temp_; }
  void publish(bool overwrite) {
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (!overwrite) {  // a file that appeared since the check is kept
      if (renameat2(AT_FDCWD, temp_.c_str(), AT_FDCWD, path_.c_str(), RENAME_NOREPLACE) == 0) {
        published_ = true;
        return;
      }
      if (errno == EEXIST) throw Stop(kExists, path_ + " exists");
      // EINVAL: the file system has no such rename; check and rename instead
    }
#endif
    if (!overwrite && exists(path_)) throw Stop(kExists, path_ + " exists");
    if (std::rename(temp_.c_str(), path_.c_str()) != 0)
      throw Stop(kFailed, "cannot write " + path_ + ": " + std::strerror(errno));
    published_ = true;
  }

 private:
  std::string path_, temp_;
  bool published_ = false;
};

// ---- the run ----

double msSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
std::string ms(double v) {
  char b[32];
  std::snprintf(b, sizeof b, "%.1f", v);
  return b;
}

int channelIndex(const ImageInfo& info, const std::string& name) {
  for (size_t i = 0; i < info.channels.size(); ++i)
    if (info.channels[i] == name) return int(i);
  return -1;
}

std::string channelList(const ImageInfo& info) {
  std::string s;
  for (const std::string& c : info.channels) s += (s.empty() ? "" : ", ") + c;
  return s;
}

class Run {
 public:
  void parse(int argc, char** argv);
  void go();
  // The last stdout line (and --record).
  int finish(Exit code, std::string message);

 private:
  struct Input {
    int w = 0, h = 0, bits = 0;
    std::string channel;
    std::vector<float> data;
  };
  Input readMatte(int frame);
  std::vector<float> readPlate(int frame, int w, int h);
  std::vector<float> readLimit(int frame, int w, int h);
  void checkFiles();
  void analyze();
  void refine(int frame);
  void warn(int frame, const std::string& text);
  std::string record(Exit code, const std::string& message) const;
  void sameSize(const std::string& path, const ImageInfo& i, int w, int h) const {
    if (i.w != w || i.h != h)
      throw Stop(kInput, path + ": " + std::to_string(i.w) + "x" + std::to_string(i.h) + ", the matte " +
                             std::to_string(w) + "x" + std::to_string(h));
  }

  const std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
  std::map<std::string, FramePattern> in_, out_;  // by option name without the dashes
  std::string matteChannel_, pictureColour_, recordPath_;
  int first_ = 0, last_ = -1, analyzeFrame_ = -1, threads_ = 0;
  double scale_ = 1.0;
  bool overwrite_ = false, analyzeApply_ = false;
  Overrides overrides_;
  RefineSettings settings_;
  std::set<FileId> inputs_;
  std::string analysis_, frames_, warnings_;  // JSON
  std::set<int> done_;
  std::vector<int> empty_;
  bool mayWriteRecord_ = false;
};

void Run::warn(int frame, const std::string& text) {
  std::fprintf(stderr, "warning: %s%s\n", frame >= 0 ? ("frame " + std::to_string(frame) + ": ").c_str() : "",
               text.c_str());
  warnings_ += (warnings_.empty() ? "" : ", ") + std::string("{\"frame\": ") +
               (frame >= 0 ? std::to_string(frame) : "null") + ", \"text\": " + quoted(text) + "}";
}

void Run::parse(int argc, char** argv) {
  std::map<std::string, std::string> opt;
  std::vector<std::string> sets;
  const std::set<std::string> valued = {"matte",   "matte-channel", "plate",   "limit",          "first", "last",
                                        "out",     "out-rgb",       "out-changes", "record",     "set",   "params",
                                        "analyze", "picture-colour", "scale",  "threads"};
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i], name = a.compare(0, 2, "--") == 0 ? a.substr(2) : "";
    if (name == "overwrite") {
      overwrite_ = true;
    } else if (name == "analyze-apply") {
      analyzeApply_ = true;
    } else if (valued.count(name)) {
      if (++i >= argc) throw Stop(kUsage, a + " needs a value");
      if (name == "set")
        sets.push_back(argv[i]);
      else if (!opt.emplace(name, argv[i]).second)
        throw Stop(kUsage, a + " is given twice");
    } else {
      throw Stop(kUsage, "unknown option '" + a + "' (--help lists them)");
    }
  }
  auto get = [&](const char* n) { return opt.count(n) ? opt[n] : std::string(); };
  recordPath_ = get("record");
  for (const char* n : {"matte", "plate", "limit", "out", "out-rgb", "out-changes"}) {
    if (!opt.count(n)) continue;
    std::string error;
    FramePattern p;
    if (!parsePattern(opt[n], &p, &error)) throw Stop(kUsage, std::string("--") + n + ": " + error);
    (std::strncmp(n, "out", 3) == 0 ? out_ : in_)[n] = p;
  }
  if (!in_.count("matte")) throw Stop(kUsage, "--matte is required (--help)");
  matteChannel_ = get("matte-channel");
  if (opt.count("matte-channel") && matteChannel_.empty()) throw Stop(kUsage, "--matte-channel needs a name");
  if (opt.count("params")) readParamsFile(opt["params"], &overrides_);
  for (const std::string& s : sets) parseSet(s, &overrides_);
  for (const auto& o : overrides_) settings_.v[o.first] = o.second;
  if (opt.count("scale")) {
    scale_ = parseNumber("--scale", opt["scale"]);
    if (!(scale_ > 0.0 && scale_ <= 1.0)) throw Stop(kUsage, "--scale must be above 0, up to 1");
  }
  if (opt.count("threads")) {
    threads_ = parseInt("--threads", opt["threads"], 1, 1024);
    setThreadLimit(threads_);
    setIoThreads(threads_);
  }
  threads_ = hardwareThreads();
  pictureColour_ = get("picture-colour");
  if (opt.count("picture-colour") && pictureColour_ != "linear" && pictureColour_ != "display")
    throw Stop(kUsage, "--picture-colour must be linear or display");
  constexpr int kMaxFrame = 99999999;
  if (opt.count("analyze")) analyzeFrame_ = parseInt("--analyze", opt["analyze"], 0, kMaxFrame);
  if (analyzeApply_ && analyzeFrame_ < 0) throw Stop(kUsage, "--analyze-apply needs --analyze FRAME");
  if (analyzeFrame_ >= 0 && !analyzeApply_) {
    if (!out_.empty()) throw Stop(kUsage, "--analyze only prints its settings; add --analyze-apply to run with them");
    return;
  }

  if (!out_.count("out")) throw Stop(kUsage, "--out is required (--help)");
  if (!opt.count("first") || !opt.count("last")) throw Stop(kUsage, "--first and --last are required (--help)");
  first_ = parseInt("--first", opt["first"], 0, kMaxFrame);
  last_ = parseInt("--last", opt["last"], 0, kMaxFrame);
  if (last_ < first_) {
    last_ = first_ - 1;  // no frames, for the record
    throw Stop(kUsage, "--last is before --first");
  }
  if (last_ - first_ >= 1000000) {
    last_ = first_ - 1;
    throw Stop(kUsage, "more than 1000000 frames");
  }
  if (refineNeedsPicture(settings_) && !in_.count("plate"))
    throw Stop(kUsage, std::string("--plate is needed by ") +
                           (settings_.on(kSnEnable) ? "snap" : settings_.on(kFgEnable) ? "unmix" : "width.matchPicture"));
  // Decision 24: the unmixing holds only in linear light; there is no host to ask what the picture is.
  if (settings_.on(kFgEnable) && pictureColour_ != "linear")
    throw Stop(kUsage, pictureColour_.empty()
                           ? "unmix needs a scene-linear plate: confirm it with --picture-colour linear"
                           : "unmix needs a scene-linear plate, not a display-encoded one: convert it first");
  if (out_.count("out-rgb")) {
    if (!settings_.on(kFgEnable)) throw Stop(kUsage, "--out-rgb needs --set unmix.enable=true");
    if (out_["out-rgb"].ext != "exr") throw Stop(kUsage, "--out-rgb must be .exr (a scene-linear picture)");
  } else if (settings_.on(kFgEnable)) {
    warn(-1, "unmix changes only the picture, and there is no --out-rgb");
  }
  std::set<std::string> paths;
  for (const auto& o : out_)
    if (!paths.insert(o.second.path(first_)).second) throw Stop(kUsage, "two outputs have the same name: " + o.second.text);
  for (const auto& o : out_)
    for (int f = first_; f <= last_; ++f)
      if (o.second.path(f) == recordPath_) throw Stop(kUsage, "--record has the name of an output");
}

// Everything that can be wrong with the files and is cheap to see, before the first frame.
void Run::checkFiles() {
  auto listing = [](const std::vector<std::string>& v) {
    return v[0] + (v.size() > 1 ? " and " + std::to_string(v.size() - 1) + " more" : "");
  };
  std::vector<std::string> missing, existing;
  const bool plate = refineNeedsPicture(settings_);
  auto input = [&](const std::string& path) {
    FileId id;
    if (fileId(path, &id) && access(path.c_str(), R_OK) == 0)
      inputs_.insert(id);
    else
      missing.push_back(path);
  };
  if (analyzeFrame_ >= 0) input(in_["matte"].path(analyzeFrame_));
  for (const auto& p : in_)
    if (p.first != "plate" || plate)
      for (int f = first_; f <= last_; ++f) input(p.second.path(f));
  FileId id;
  if (!recordPath_.empty() && fileId(recordPath_, &id) && inputs_.count(id))
    throw Stop(kUsage, "--record " + recordPath_ + " is an input file");
  mayWriteRecord_ = true;  // from here on (never over an existing file without --overwrite)
  if (!missing.empty()) throw Stop(kInput, "missing or unreadable: " + listing(missing));
  auto output = [&](const std::string& path) {
    FileId id;
    if (fileId(path, &id) && inputs_.count(id)) throw Stop(kUsage, "the output " + path + " is an input file");
    if (exists(path)) existing.push_back(path);
  };
  for (const auto& p : out_)
    for (int f = first_; f <= last_; ++f) output(p.second.path(f));
  if (!recordPath_.empty() && exists(recordPath_)) existing.push_back(recordPath_);
  if (!existing.empty() && !overwrite_) throw Stop(kExists, "exists (use --overwrite): " + listing(existing));
}

Run::Input Run::readMatte(int frame) {
  Input r;
  bool mean = false;
  auto choose = [&](const ImageInfo& i, std::vector<int>* pick, std::string* error) {
    if (matteChannel_ == "mean") {
      *pick = {channelIndex(i, "R"), channelIndex(i, "G"), channelIndex(i, "B")};
      mean = true;
      r.channel = "mean";
      if (*std::min_element(pick->begin(), pick->end()) >= 0) return true;
      *error = "no R, G and B for --matte-channel mean (channels: " + channelList(i) + ")";
      return false;
    }
    int c = matteChannel_.empty() ? channelIndex(i, "A") : channelIndex(i, matteChannel_);
    if (matteChannel_.empty() && c < 0) c = channelIndex(i, "Y");
    if (matteChannel_.empty() && c < 0 && i.channels.size() == 1) c = 0;
    if (c < 0) {
      *error = matteChannel_.empty()
                   ? "no alpha: say which channel is the matte with --matte-channel (channels: " + channelList(i) + ")"
                   : "no channel " + matteChannel_ + " (channels: " + channelList(i) + ")";
      return false;
    }
    r.channel = i.channels[size_t(c)];
    *pick = {c};
    return true;
  };
  ImageInfo info;
  std::string error;
  if (!readImage(in_["matte"].path(frame), choose, &info, &r.data, &error)) throw Stop(kInput, error);
  if (mean) {
    std::vector<float> m(r.data.size() / 3);
    for (size_t i = 0; i < m.size(); ++i) m[i] = (r.data[i * 3] + r.data[i * 3 + 1] + r.data[i * 3 + 2]) / 3.0f;
    r.data.swap(m);
  }
  for (float& v : r.data) v = clampMatte(v);
  r.w = info.w;
  r.h = info.h;
  r.bits = info.bits;
  return r;
}

std::vector<float> Run::readPlate(int frame, int w, int h) {
  const std::string path = in_["plate"].path(frame);
  auto choose = [](const ImageInfo& i, std::vector<int>* pick, std::string* error) {
    *pick = {channelIndex(i, "R"), channelIndex(i, "G"), channelIndex(i, "B")};
    if (*std::min_element(pick->begin(), pick->end()) >= 0) return true;
    *error = "no R, G and B (channels: " + channelList(i) + ")";
    return false;
  };
  ImageInfo info;
  std::string error;
  std::vector<float> rgb;
  if (!readImage(path, choose, &info, &rgb, &error)) throw Stop(kInput, error);
  sameSize(path, info, w, h);
  return rgb;
}

std::vector<float> Run::readLimit(int frame, int w, int h) {
  const std::string path = in_["limit"].path(frame);
  auto choose = [](const ImageInfo& i, std::vector<int>* pick, std::string* error) {  // as the plugin: alpha, else red
    for (const char* n : {"A", "Y", "R"})
      if (channelIndex(i, n) >= 0) {
        *pick = {channelIndex(i, n)};
        return true;
      }
    *pick = {0};
    *error = "no A, Y or R (channels: " + channelList(i) + ")";
    return i.channels.size() == 1;
  };
  ImageInfo info;
  std::string error;
  std::vector<float> m;
  if (!readImage(path, choose, &info, &m, &error)) throw Stop(kInput, error);
  sameSize(path, info, w, h);
  for (float& v : m) v = clampMatte(v);
  return m;
}

// The plugin's Analyze Frame; the suggestion goes under --params and --set.
void Run::analyze() {
  const Input m = readMatte(analyzeFrame_);
  AnalysisResult r;
  analyzeFrame(m.data.data(), m.w, m.h, &r);
  RefineSettings s;
  std::string params, notes;
  const bool ok = forEachAnalyzed(r, scale_, [&](RefineParam p, double v) {
    s.v[p] = v;
    params += (params.empty() ? "" : ", ") + quoted(paramName(p)) + ": " + paramText(p, v);
  });
  for (const std::string& n : r.notes) notes += (notes.empty() ? "" : ", ") + quoted(n);
  analysis_ = "{\"frame\": " + std::to_string(analyzeFrame_) + ", \"confident\": " + (ok ? "true" : "false") +
              ", \"params\": {" + params + "}, \"notes\": [" + notes + "]}";
  if (!analyzeApply_) return;
  if (!ok) warn(analyzeFrame_, "Analyze Frame has no suggestion for this matte: its settings are not used");
  settings_ = s;
  for (const auto& o : overrides_) settings_.v[o.first] = o.second;
}

void Run::refine(int frame) {
  const auto t0 = std::chrono::steady_clock::now();
  const Input matte = readMatte(frame);
  const int w = matte.w, h = matte.h;
  if (matte.bits == 8) warn(frame, "the matte has only 8 bits");
  const std::vector<float> rgb = refineNeedsPicture(settings_) ? readPlate(frame, w, h) : std::vector<float>();
  const std::vector<float> limit = in_.count("limit") ? readLimit(frame, w, h) : std::vector<float>();
  const auto mm = std::minmax_element(matte.data.begin(), matte.data.end());
  if (*mm.first == *mm.second) warn(frame, "the input matte is constant " + number(*mm.first));
  if (!limit.empty() && *std::max_element(limit.begin(), limit.end()) == 0.0f)
    warn(frame, "the Limit is empty: nothing is changed");
  const double readMs = msSince(t0);
  if (gSignal) return;

  const auto t1 = std::chrono::steady_clock::now();
  const RefineOutput r = refineChain(matte.data, rgb, limit.empty() ? nullptr : limit.data(), w, h, settings_, scale_);
  const double refineMs = msSince(t1);
  if (gSignal) return;

  const auto t2 = std::chrono::steady_clock::now();
  std::vector<std::unique_ptr<TempFile>> files;
  auto write = [&](const char* name, int channels, const std::vector<float>& data) {
    const FramePattern& p = out_[name];
    files.emplace_back(new TempFile(p.path(frame)));
    std::string error;
    if (!writeImage(files.back()->temp(), p.ext, w, h, channels, data, &error)) throw Stop(kFailed, error);
  };
  write("out", 1, r.matte);
  if (out_.count("out-rgb")) write("out-rgb", 3, r.fg);
  if (out_.count("out-changes")) {
    std::vector<float> c(matte.data.size() * 3);
    for (size_t i = 0; i < matte.data.size(); ++i) showChangesPixel(matte.data[i], r.matte[i], &c[i * 3]);
    write("out-changes", 3, c);
  }
  if (gSignal) return;  // the temporary files go
  for (auto& f : files) f->publish(overwrite_);

  long long changed = 0;
  for (size_t i = 0; i < r.matte.size(); ++i) changed += r.matte[i] != matte.data[i];
  if (*std::max_element(r.matte.begin(), r.matte.end()) < 0.05f) empty_.push_back(frame);
  done_.insert(frame);
  frames_ += (frames_.empty() ? "" : ", ") + std::string("{\"frame\": ") + std::to_string(frame) +
             ", \"width\": " + std::to_string(w) + ", \"height\": " + std::to_string(h) +
             ", \"matte_channel\": " + quoted(matte.channel) + ", \"pixels_changed\": " + std::to_string(changed) +
             ", \"read_ms\": " + ms(readMs) + ", \"refine_ms\": " + ms(refineMs) +
             ", \"write_ms\": " + ms(msSince(t2)) + "}";
}

void Run::go() {
  checkFiles();
  if (analyzeFrame_ >= 0) analyze();
  if (analyzeFrame_ < 0 || analyzeApply_) {
    bool any = false;
    for (int i = 0; i < kRefineParamCount; ++i)
      any |= settings_.on(RefineParam(i)) && std::strcmp(refineParam(i).key, "enable") == 0;
    if (!any) warn(-1, "no operation is on: the matte is only copied");
    for (const auto& o : out_) makeFolders(folderOf(o.second.text));
  }
  const int total = last_ - first_ + 1;
  for (int f = first_; f <= last_ && !gSignal; ++f) {
    refine(f);
    if (!done_.count(f)) break;
    std::printf("PROGRESS frame=%d done=%d total=%d\n", f, int(done_.size()), total);
    std::fflush(stdout);
  }
  if (gSignal && int(done_.size()) < std::max(total, 1))
    throw Stop(kInterrupted, "stopped by signal " + std::to_string(int(gSignal)));
}

std::string Run::record(Exit code, const std::string& message) const {
  std::string s = "{\"tool\": \"matterefine-run\", \"version\": " + quoted(MR_VERSION) + ", \"git\": " + quoted(MR_GIT) +
                  ", \"io\": " + quoted(ioVersion()) + ", \"status\": " + quoted(kStatus[code]) +
                  ", \"exit_code\": " + std::to_string(int(code)) + ", \"message\": " + quoted(message);
  auto files = [&](const char* name, const std::map<std::string, FramePattern>& m) {
    s += ", " + quoted(name) + ": {";
    const char* sep = "";
    for (const auto& p : m) {
      s += sep + quoted(p.first) + ": " + quoted(p.second.text);
      sep = ", ";
    }
    s += "}";
  };
  files("inputs", in_);
  files("outputs", out_);
  auto list = [&](const char* name, const std::vector<int>& v) {
    s += ", " + quoted(name) + ": [";
    for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + std::to_string(v[i]);
    s += "]";
  };
  const bool range = last_ >= first_;
  s += ", \"first\": " + (range ? std::to_string(first_) : "null") +
       ", \"last\": " + (range ? std::to_string(last_) : "null");
  s += ", \"scale\": " + number(scale_) + ", \"threads\": " + std::to_string(threads_) +
       ", \"picture_colour\": " + (pictureColour_.empty() ? "null" : quoted(pictureColour_)) + ", \"params\": {";
  for (int i = 0; i < kRefineParamCount; ++i)
    s += (i ? ", " : "") + quoted(paramName(i)) + ": " + paramText(i, settings_.v[i]);
  s += "}, \"analyze\": " + (analysis_.empty() ? "null" : analysis_) + ", \"frames\": [" + frames_ + "]";
  std::vector<int> skipped;
  for (int f = first_; f <= last_; ++f)
    if (!done_.count(f)) skipped.push_back(f);
  list("skipped_frames", skipped);
  list("empty_frames", empty_);
  return s + ", \"warnings\": [" + warnings_ + "], \"total_ms\": " + ms(msSince(start_)) + "}";
}

int Run::finish(Exit code, std::string message) {
  std::string line;
  for (int attempt = 0; attempt < 2; ++attempt) {
    line = code == kDone && analyzeFrame_ >= 0 && !analyzeApply_ ? analysis_ : record(code, message);
    if (recordPath_.empty() || !mayWriteRecord_) break;
    try {
      makeFolders(folderOf(recordPath_));
      TempFile file(recordPath_);
      std::ofstream out(file.temp(), std::ios::binary);
      out << line << "\n";
      out.close();
      if (!out) throw Stop(kFailed, "cannot write " + recordPath_);
      file.publish(overwrite_);
      break;
    } catch (const Stop& e) {  // the run may be done, but its caller waits for this file
      message += (message.empty() ? "--record: " : "; --record: ") + std::string(e.what());
      if (code == kDone) code = e.code;
      mayWriteRecord_ = false;
    }
  }
  if (!message.empty()) std::fprintf(stderr, "error: %s\n", message.c_str());
  std::printf("%s\n", line.c_str());
  std::fflush(stdout);
  return code;
}

}  // namespace

int main(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--help") == 0) return printHelp(), 0;
    if (std::strcmp(argv[i], "--version") == 0)
      return std::printf("matterefine-run %s (%s), %s\n", MR_VERSION, MR_GIT, ioVersion().c_str()), 0;
  }
  catchSignals();
  Run run;
  try {
    run.parse(argc, argv);
    run.go();
  } catch (const Stop& e) {
    return run.finish(e.code, e.what());
  } catch (const std::exception& e) {
    return run.finish(kFailed, e.what());
  }
  return run.finish(kDone, "");
}
