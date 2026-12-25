#include "sequence.h"

#include <cctype>
#include <vector>

namespace mrcli {

std::string FramePattern::path(int frame) const {
  std::string n = std::to_string(frame);
  if (int(n.size()) < pad) n.insert(0, size_t(pad) - n.size(), '0');
  return head + n + tail;
}

bool parsePattern(const std::string& text, FramePattern* out, std::string* error) {
  struct Token {
    size_t begin, end;
    int pad;
  };
  std::vector<Token> tokens;
  const size_t slash = text.rfind('/');
  for (size_t i = slash == std::string::npos ? 0 : slash + 1; i < text.size();) {
    size_t j = i;
    if (text[i] == '#') {
      while (j < text.size() && text[j] == '#') ++j;
      tokens.push_back({i, j, int(j - i)});
    } else if (text[i] == '%') {  // %d or %0Nd
      ++j;
      int pad = 1;
      if (j + 1 < text.size() && text[j] == '0' && std::isdigit((unsigned char)text[j + 1])) {
        pad = text[j + 1] - '0';
        j += 2;
      }
      if (j < text.size() && text[j] == 'd' && pad > 0) tokens.push_back({i, ++j, pad});
    }
    i = j > i ? j : i + 1;
  }
  if (tokens.size() != 1) {
    *error = "'" + text + "' needs exactly one frame number in the file name, as %04d or ####";
    return false;
  }
  out->text = text;
  out->head = text.substr(0, tokens[0].begin);
  out->tail = text.substr(tokens[0].end);
  out->pad = tokens[0].pad;
  const size_t dot = out->tail.rfind('.');
  out->ext = dot == std::string::npos ? "" : out->tail.substr(dot + 1);
  for (char& c : out->ext) c = char(std::tolower((unsigned char)c));
  if (out->ext != "exr" && out->ext != "png") {
    *error = "'" + text + "': only .exr and .png files are supported";
    return false;
  }
  return true;
}

}  // namespace mrcli
