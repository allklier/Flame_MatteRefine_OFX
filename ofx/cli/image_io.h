// Image files for the command line (docs/cli.md): EXR and PNG through OpenImageIO. The only part of
// ofx/cli that knows OpenImageIO; everything else works on float buffers, row 0 = top.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace mrcli {

struct ImageInfo {
  int w = 0, h = 0;                   // the display window
  std::vector<std::string> channels;  // as OpenImageIO names them: "A", "Y", "R", ... (a grey PNG: "Y")
  int bits = 0;                       // per value: 8, 16, 32
};

// Chooses the channels to read (indexes into info.channels); false = refuse the file, with *error.
using ChannelChooser = std::function<bool(const ImageInfo& info, std::vector<int>* pick, std::string* error)>;

// Reads the chosen channels, interleaved, as stored (no colour or alpha maths; integers / their maximum).
// An EXR data window is placed in the display window: 0 outside it, overscan cut off.
bool readImage(const std::string& path, const ChannelChooser& choose, ImageInfo* info, std::vector<float>* data,
               std::string* error);

// data: w*h*channels, channels 1 ("Y") or 3 ("R", "G", "B"). format "exr": half float, ZIP; "png": 16 bit,
// values clamped to 0-1 and rounded to the nearest of 65535 steps. The file's name does not matter.
bool writeImage(const std::string& path, const std::string& format, int w, int h, int channels,
                const std::vector<float>& data, std::string* error);

void setIoThreads(int n);
std::string ioVersion();  // "OpenImageIO 2.5.18" (the library found at run time)

}  // namespace mrcli
