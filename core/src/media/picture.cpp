// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/picture.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

#include "error.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 65500
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#pragma warning(disable : 4505)
#endif
#include <stb_image.h>
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace aiocad::media {
namespace {

[[noreturn]] void bad(const std::string& why) { throw Error(ErrorKind::Format, why); }

// What a JPEG's markers say that the decoder doesn't: how it is turned, and its components.
struct JpegFacts {
  int turn = 1;
  int components = 0;
};

int exifTurn(const uint8_t* d, size_t n) {  // from the byte-order mark on
  if (n < 8) return 1;
  const bool little = d[0] == 'I' && d[1] == 'I';
  if (!little && !(d[0] == 'M' && d[1] == 'M')) return 1;
  const auto u16 = [&](size_t at) { return uint32_t(little ? d[at] | d[at + 1] << 8 : d[at] << 8 | d[at + 1]); };
  const auto u32 = [&](size_t at) { return little ? u16(at) | u16(at + 2) << 16 : u16(at) << 16 | u16(at + 2); };
  const size_t dir = u32(4);
  if (dir > n || n - dir < 2) return 1;
  const size_t count = u16(dir);
  for (size_t i = 0; i < count; ++i) {
    const size_t at = dir + 2 + 12 * i;
    if (at + 12 > n) return 1;
    if (u16(at) != 0x0112) continue;
    const uint32_t v = u16(at + 8);
    return v >= 1 && v <= 8 ? int(v) : 1;
  }
  return 1;
}

JpegFacts factsOf(const std::vector<uint8_t>& b) {
  JpegFacts f;
  size_t at = 2;
  while (at + 4 <= b.size() && b[at] == 0xFF) {
    const uint8_t marker = b[at + 1];
    if (marker == 0xFF) {
      ++at;
      continue;
    }
    if (marker == 0xDA || marker == 0xD9) break;  // the picture itself
    const size_t len = size_t(b[at + 2]) << 8 | b[at + 3];
    if (len < 2 || at + 2 + len > b.size()) break;
    const uint8_t* body = b.data() + at + 4;
    const size_t n = len - 2;
    if (marker == 0xE1 && n > 6 && std::memcmp(body, "Exif\0\0", 6) == 0 && f.turn == 1) f.turn = exifTurn(body + 6, n - 6);
    if (marker >= 0xC0 && marker <= 0xC2 && n >= 6) f.components = body[5];
    at += 2 + len;
  }
  return f;
}

// The picture turned as its EXIF orientation says it is to be seen.
void upright(Pixels& p, int turn) {
  if (turn <= 1) return;
  Pixels out;
  const bool swaps = turn >= 5;
  out.width = swaps ? p.height : p.width;
  out.height = swaps ? p.width : p.height;
  out.rgba.resize(p.rgba.size());
  const int w = p.width, h = p.height;
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      int sx = x, sy = y;
      switch (turn) {
        case 2: sx = w - 1 - x; break;
        case 3: sx = w - 1 - x, sy = h - 1 - y; break;
        case 4: sy = h - 1 - y; break;
        case 5: sx = y, sy = x; break;
        case 6: sx = y, sy = h - 1 - x; break;
        case 7: sx = w - 1 - y, sy = h - 1 - x; break;
        case 8: sx = w - 1 - y, sy = x; break;
        default: break;
      }
      std::memcpy(&out.rgba[(size_t(y) * size_t(out.width) + size_t(x)) * 4], &p.rgba[(size_t(sy) * size_t(w) + size_t(sx)) * 4], 4);
    }
  }
  p = std::move(out);
}

// Each block of k × k pixels becomes one, its colour weighted by how opaque they are.
Pixels shrunk(const uint8_t* rgba, int w, int h, int k) {
  Pixels out;
  out.width = (w + k - 1) / k;
  out.height = (h + k - 1) / k;
  out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);
  for (int y = 0; y < out.height; ++y) {
    for (int x = 0; x < out.width; ++x) {
      uint64_t sum[4] = {}, plain[3] = {};
      uint64_t n = 0;
      for (int j = y * k; j < std::min(h, (y + 1) * k); ++j) {
        for (int i = x * k; i < std::min(w, (x + 1) * k); ++i, ++n) {
          const uint8_t* s = rgba + (size_t(j) * size_t(w) + size_t(i)) * 4;
          for (int c = 0; c < 3; ++c) sum[c] += uint64_t(s[c]) * s[3], plain[c] += s[c];
          sum[3] += s[3];
        }
      }
      uint8_t* d = &out.rgba[(size_t(y) * size_t(out.width) + size_t(x)) * 4];
      for (int c = 0; c < 3; ++c) d[c] = uint8_t(sum[3] ? (sum[c] + sum[3] / 2) / sum[3] : plain[c] / n);
      d[3] = uint8_t((sum[3] + n / 2) / n);
    }
  }
  return out;
}

}  // namespace

Spot seenAt(int turn, Spot s) {
  switch (turn) {
    case 2: return {1 - s.x, s.y};
    case 3: return {1 - s.x, 1 - s.y};
    case 4: return {s.x, 1 - s.y};
    case 5: return {s.y, s.x};
    case 6: return {1 - s.y, s.x};
    case 7: return {1 - s.y, 1 - s.x};
    case 8: return {s.y, 1 - s.x};
    default: return s;
  }
}

Spot storedAt(int turn, Spot s) { return seenAt(turn == 6 ? 8 : turn == 8 ? 6 : turn, s); }

namespace {
struct Kept {
  std::mutex mutex;
  std::map<std::string, std::weak_ptr<const File>> files;
};
Kept& kept() {
  static Kept k;
  return k;
}
}  // namespace

FilePtr keepFile(std::string bytes) {
  if (bytes.empty()) bad("the file is empty");
  if (bytes.size() > kMaxFileBytes) {
    bad("the file is too large: " + std::to_string(bytes.size() >> 20) + " MB, at most " + std::to_string(kMaxFileBytes >> 20) + " MB");
  }
  std::string id = sha256(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
  auto file = std::make_shared<const File>(File{std::move(id), std::move(bytes)});
  const std::lock_guard lock(kept().mutex);
  auto& files = kept().files;
  if (files.size() >= 256) std::erase_if(files, [](const auto& f) { return f.second.expired(); });
  // The first one stays the one that is found, as long as anyone has it.
  if (auto& found = files[file->id]; found.expired()) found = file;
  return file;
}

FilePtr findFile(const std::string& id) {
  const std::lock_guard lock(kept().mutex);
  const auto it = kept().files.find(id);
  return it == kept().files.end() ? nullptr : it->second.lock();
}

PicturePtr readPicture(std::vector<uint8_t> bytes) {
  if (bytes.size() > kMaxPictureBytes) {
    bad("the picture is too large: " + std::to_string(bytes.size() >> 20) + " MB, at most " + std::to_string(kMaxPictureBytes >> 20) + " MB");
  }
  const bool jpeg = bytes.size() > 3 && bytes[0] == 0xFF && bytes[1] == 0xD8 && bytes[2] == 0xFF;
  static constexpr uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
  const bool png = bytes.size() > 8 && std::memcmp(bytes.data(), kPng, 8) == 0;
  if (!jpeg && !png) bad("not a PNG or JPEG picture");
  int w = 0, h = 0, n = 0;
  if (!stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &n) || w <= 0 || h <= 0) bad("the picture is damaged or of a kind that can't be read");
  if (int64_t(w) * h > kMaxPicturePixels) {
    bad("the picture is too large: " + std::to_string(w) + " × " + std::to_string(h) + " pixels, at most " +
        std::to_string(kMaxPicturePixels / 1'000'000) + " million");
  }
  auto p = std::make_shared<Picture>();
  p->jpeg = jpeg;
  if (jpeg) {
    const JpegFacts f = factsOf(bytes);
    p->turn = f.turn;
    p->components = f.components;
  }
  p->width = p->turn >= 5 ? h : w;
  p->height = p->turn >= 5 ? w : h;
  p->id = sha256(bytes.data(), bytes.size());
  p->bytes = std::move(bytes);
  return p;
}

Pixels decode(const Picture& p, int most) {
  int w = 0, h = 0, n = 0;
  const std::unique_ptr<stbi_uc, void (*)(void*)> raw(stbi_load_from_memory(p.bytes.data(), int(p.bytes.size()), &w, &h, &n, 4),
                                                      stbi_image_free);
  if (!raw || w <= 0 || h <= 0 || int64_t(w) * h > kMaxPicturePixels) bad("the picture is damaged");
  const int longest = std::max(w, h);
  const int k = most > 0 && longest > most ? (longest + most - 1) / most : 1;
  Pixels out;
  if (k > 1) {
    out = shrunk(raw.get(), w, h, k);
  } else {
    out.width = w;
    out.height = h;
    out.rgba.assign(raw.get(), raw.get() + size_t(w) * size_t(h) * 4);
  }
  upright(out, p.turn);
  return out;
}

void multiplyAlpha(Pixels& p) {
  static const std::array<float, 256> linear = [] {
    std::array<float, 256> t{};
    for (size_t i = 0; i < 256; ++i) {
      const float c = float(i) / 255;
      t[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
    }
    return t;
  }();
  for (size_t i = 0; i + 3 < p.rgba.size(); i += 4) {
    const uint8_t a = p.rgba[i + 3];
    if (a == 255) continue;
    for (size_t c = 0; c < 3; ++c) {
      const float l = linear[p.rgba[i + c]] * float(a) / 255;
      p.rgba[i + c] = uint8_t(std::lround(255 * (l <= 0.0031308f ? l * 12.92f : 1.055f * std::pow(l, 1 / 2.4f) - 0.055f)));
    }
  }
}

// FIPS 180-4.
std::string sha256(const uint8_t* data, size_t size) {
  static constexpr std::array<uint32_t, 64> K = {
      0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
      0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
      0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
      0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
      0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
      0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
  std::array<uint32_t, 8> H = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  const auto rot = [](uint32_t x, int n) { return x >> n | x << (32 - n); };
  const auto block = [&](const uint8_t* p) {
    std::array<uint32_t, 64> w;
    for (size_t i = 0; i < 16; ++i) w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
    for (size_t i = 16; i < 64; ++i) {
      const uint32_t a = w[i - 15], b = w[i - 2];
      w[i] = w[i - 16] + (rot(a, 7) ^ rot(a, 18) ^ a >> 3) + w[i - 7] + (rot(b, 17) ^ rot(b, 19) ^ b >> 10);
    }
    std::array<uint32_t, 8> v = H;
    for (size_t i = 0; i < 64; ++i) {
      const uint32_t t1 = v[7] + (rot(v[4], 6) ^ rot(v[4], 11) ^ rot(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
      const uint32_t t2 = (rot(v[0], 2) ^ rot(v[0], 13) ^ rot(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
      v = {t1 + t2, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6]};
    }
    for (size_t i = 0; i < 8; ++i) H[i] += v[i];
  };
  size_t at = 0;
  for (; size - at >= 64; at += 64) block(data + at);
  std::array<uint8_t, 128> tail{};
  const size_t left = size - at;
  if (left) std::memcpy(tail.data(), data + at, left);
  tail[left] = 0x80;
  const size_t end = left < 56 ? 64 : 128;
  const uint64_t bits = uint64_t(size) * 8;
  for (size_t i = 0; i < 8; ++i) tail[end - 1 - i] = uint8_t(bits >> (8 * i));
  block(tail.data());
  if (end == 128) block(tail.data() + 64);
  std::string out;
  for (uint32_t h : H) {
    for (int s = 28; s >= 0; s -= 4) out += "0123456789abcdef"[h >> s & 15];
  }
  return out;
}

}  // namespace aiocad::media
