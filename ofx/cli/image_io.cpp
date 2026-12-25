#include "image_io.h"

#include <OpenImageIO/filesystem.h>
#include <OpenImageIO/imageio.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>

// API used (OpenImageIO 2.5.18, include/OpenImageIO/imageio.h): ImageInput::open(name, config) :875,
// read_image(subimage, miplevel, chbegin, chend, format, data) :1479, ImageOutput::create(format, ioproxy) :1937,
// open(name, spec), write_image(format, data) :2377, attribute(name, int) "threads" / "exr_threads" :2819;
// Filesystem::IOVecOutput (filesystem.h:509).
namespace mrcli {

bool readImage(const std::string& path, const ChannelChooser& choose, ImageInfo* info, std::vector<float>* data,
               std::string* error) {
  OIIO::ImageSpec config;
  config.attribute("oiio:UnassociatedAlpha", 1);  // a PNG's RGB as stored, not multiplied by its alpha
  auto in = OIIO::ImageInput::open(path, &config);
  if (!in) {
    *error = "cannot read " + path + ": " + OIIO::geterror();
    return false;
  }
  const OIIO::ImageSpec& s = in->spec();
  if (s.deep || s.width <= 0 || s.height <= 0 || s.depth > 1) {
    *error = "cannot read " + path + ": not a flat 2D image";
    return false;
  }
  info->w = s.full_width > 0 ? s.full_width : s.width;
  info->h = s.full_height > 0 ? s.full_height : s.height;
  info->channels = s.channelnames;
  info->bits = int(s.format.basesize()) * 8;
  std::vector<int> pick;
  std::string why;
  if (!choose(*info, &pick, &why)) {
    *error = path + ": " + why;
    return false;
  }
  const int c0 = *std::min_element(pick.begin(), pick.end());
  const int n = *std::max_element(pick.begin(), pick.end()) + 1 - c0, k = int(pick.size());
  std::vector<float> raw(size_t(s.width) * s.height * n);
  if (!in->read_image(0, 0, c0, c0 + n, OIIO::TypeFloat, raw.data())) {
    *error = "cannot read " + path + ": " + in->geterror();
    return false;
  }
  data->assign(size_t(info->w) * info->h * k, 0.0f);
  const int ox = s.x - s.full_x, oy = s.y - s.full_y;  // the data window inside the display window
  for (int y = std::max(0, -oy); y < std::min(s.height, info->h - oy); ++y)
    for (int x = std::max(0, -ox); x < std::min(s.width, info->w - ox); ++x) {
      const float* p = &raw[(size_t(y) * s.width + x) * n];
      float* q = &(*data)[(size_t(y + oy) * info->w + x + ox) * k];
      for (int c = 0; c < k; ++c) q[c] = p[pick[c] - c0];
    }
  return true;
}

namespace {

bool saveBytes(const std::string& path, const std::vector<unsigned char>& bytes) {
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
  if (fd < 0) return false;
  size_t done = 0;
  while (done < bytes.size()) {
    const ssize_t n = write(fd, bytes.data() + done, bytes.size() - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      const int e = n < 0 ? errno : ENOSPC;
      close(fd);
      errno = e;
      return false;
    }
    done += size_t(n);
  }
  return close(fd) == 0;  // a network file system can report a full disk here
}

}  // namespace

// Encoded in memory, then written here: with a full disk OpenImageIO 2.5.18's PNG writer reports success
// (and its EXR writer too, when only the end of the file is lost).
bool writeImage(const std::string& path, const std::string& format, int w, int h, int channels,
                const std::vector<float>& data, std::string* error) {
  const bool png = format == "png";
  OIIO::Filesystem::IOVecOutput bytes;
  auto out = OIIO::ImageOutput::create(png ? "png" : "openexr", &bytes);
  if (!out || !out->supports("ioproxy")) {
    *error = "no " + format + " writer: " + OIIO::geterror();
    return false;
  }
  OIIO::ImageSpec spec(w, h, channels, png ? OIIO::TypeUInt16 : OIIO::TypeHalf);
  if (channels == 1) spec.channelnames = {"Y"};
  if (!png) spec.attribute("compression", "zip");
  bool ok = out->open("image." + format, spec);
  if (ok && png) {
    std::vector<uint16_t> v(data.size());
    for (size_t i = 0; i < v.size(); ++i)
      v[i] = uint16_t(std::lround(double(data[i] > 0.0f ? std::min(data[i], 1.0f) : 0.0f) * 65535.0));
    ok = out->write_image(OIIO::TypeUInt16, v.data());
  } else if (ok) {
    std::vector<float> v(data);  // a finite value beyond half's range: its largest, not infinity
    for (float& f : v)
      if (std::isfinite(f)) f = std::min(65504.0f, std::max(-65504.0f, f));
    ok = out->write_image(OIIO::TypeFloat, v.data());
  }
  ok = out->close() && ok;
  if (!ok) {
    *error = "cannot encode " + path + ": " + out->geterror();
  } else if (!saveBytes(path, bytes.buffer())) {
    *error = "cannot write " + path + ": " + std::strerror(errno);
    ok = false;
  }
  return ok;
}

void setIoThreads(int n) {
  OIIO::attribute("threads", n);
  OIIO::attribute("exr_threads", n);
}

std::string ioVersion() {
  const int v = OIIO::openimageio_version();
  return "OpenImageIO " + std::to_string(v / 10000) + "." + std::to_string(v / 100 % 100) + "." +
         std::to_string(v % 100);
}

}  // namespace mrcli
