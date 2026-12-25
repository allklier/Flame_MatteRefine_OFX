// The little JSON the command line needs: a reader for --params files, helpers for the record.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mrcli {

struct Json {
  enum Type { Null, Bool, Number, String, Array, Object } type = Null;
  bool boolean = false;
  double number = 0.0;
  std::string string;
  std::vector<Json> items;                             // Array
  std::vector<std::pair<std::string, Json>> members;   // Object, in file order
  const Json* find(const std::string& key) const;
};

bool parseJson(const std::string& text, Json* out, std::string* error);

std::string quoted(const std::string& s);  // a JSON string; bytes >= 0x80 pass through (UTF-8)
std::string number(double v);              // the shortest text that reads back as v

}  // namespace mrcli
