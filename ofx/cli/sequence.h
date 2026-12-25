// Frame patterns for the command line: /dir/name.%04d.exr, name.%d.exr or name.####.exr (docs/cli.md).
#pragma once

#include <string>

namespace mrcli {

struct FramePattern {
  std::string text;          // as given
  std::string head, tail;    // around the frame number
  int pad = 1;               // smallest number of digits
  std::string ext;           // lower case, without the dot
  std::string path(int frame) const;
};

// Exactly one frame token, in the file name; .exr or .png. False with *error otherwise.
bool parsePattern(const std::string& text, FramePattern* out, std::string* error);

}  // namespace mrcli
