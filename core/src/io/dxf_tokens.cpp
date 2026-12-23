// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/dxf_tokens.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "error.h"
#include "intern/drw_textcodec.h"  // libdxfrw: code pages to UTF-8

namespace aiocad::io::dxf {

namespace {

[[noreturn]] void bad(const std::string& msg) { throw Error(ErrorKind::Format, "not a readable DXF file: " + msg); }

constexpr std::string_view kBinarySentinel{"AutoCAD Binary DXF\r\n\x1a\0", 22};

// Length of the valid UTF-8 sequence at s[i], 0 if invalid.
size_t utf8Length(std::string_view s, size_t i) {
  const auto c = static_cast<unsigned char>(s[i]);
  size_t n;
  if (c < 0x80) return 1;
  if ((c >> 5) == 6) {
    n = 2;
  } else if ((c >> 4) == 14) {
    n = 3;
  } else if ((c >> 3) == 30) {
    n = 4;
  } else {
    return 0;
  }
  if (i + n > s.size()) return 0;
  for (size_t k = 1; k < n; ++k) {
    if ((static_cast<unsigned char>(s[i + k]) >> 6) != 2) return 0;
  }
  return n;
}

}  // namespace

std::string validUtf8(std::string s) {
  size_t i = 0;
  while (i < s.size()) {
    const size_t n = utf8Length(s, i);
    if (n == 0) {
      s[i] = '?';
      ++i;
    } else {
      i += n;
    }
  }
  return s;
}

std::string trimmed(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
  return std::string(s.substr(a, b - a));
}

namespace {

std::string formatDouble(double d) {
  char buf[40];
  std::snprintf(buf, sizeof buf, "%.17g", d);
  return buf;
}

std::string caretEncode(std::string s) {
  if (s.find_first_of("\r\n") == std::string::npos) return s;
  std::string out;
  for (char c : s) {
    if (c == '\n') {
      out += "^J";
    } else if (c == '\r') {
      out += "^M";
    } else {
      out.push_back(c);
    }
  }
  return out;
}

// Reads (code, raw value) pairs from ASCII or binary DXF.
class Reader {
 public:
  explicit Reader(std::string_view b) : b_(b) {
    if (b_.substr(0, kBinarySentinel.size()) == kBinarySentinel) {
      binary_ = true;
      pos_ = kBinarySentinel.size();
      // R12 binary files use one-byte group codes, later ones two: "0" then "SECTION".
      if (pos_ + 2 < b_.size() && b_[pos_] == 0 && b_[pos_ + 1] == 'S') shortCodes_ = true;
    } else if (b_.size() >= 3 && static_cast<unsigned char>(b_[0]) == 0xEF &&
               static_cast<unsigned char>(b_[1]) == 0xBB && static_cast<unsigned char>(b_[2]) == 0xBF) {
      pos_ = 3;  // UTF-8 byte order mark
    }
  }
  bool binary() const { return binary_; }

  // false at the end of the data
  bool next(Group& g) {
    return binary_ ? nextBinary(g) : nextAscii(g);
  }

 private:
  bool line(std::string_view& out) {
    if (pos_ >= b_.size()) return false;
    size_t e = b_.find('\n', pos_);
    if (e == std::string_view::npos) e = b_.size();
    out = b_.substr(pos_, e - pos_);
    if (!out.empty() && out.back() == '\r') out.remove_suffix(1);
    pos_ = e + 1;
    return true;
  }

  bool nextAscii(Group& g) {
    std::string_view codeLine;
    do {
      if (!line(codeLine)) return false;
    } while (trimmed(codeLine).empty() && pos_ < b_.size());
    const std::string c = trimmed(codeLine);
    if (c.empty()) return false;
    char* end = nullptr;
    const long code = std::strtol(c.c_str(), &end, 10);
    if (*end != 0 || code < 0 || code > 1071) bad("bad group code '" + c.substr(0, 20) + "'");
    std::string_view v;
    if (!line(v)) bad("the file ends inside a group");
    g.code = static_cast<int>(code);
    const ValueType t = valueType(g.code);
    g.value = (t == ValueType::String) ? std::string(v) : trimmed(v);
    return true;
  }

  template <class T>
  T read() {
    if (pos_ + sizeof(T) > b_.size()) bad("the file ends inside a value");
    T v;
    std::memcpy(&v, b_.data() + pos_, sizeof(T));  // little-endian on every target
    pos_ += sizeof(T);
    return v;
  }

  bool nextBinary(Group& g) {
    if (pos_ >= b_.size()) return false;
    int code;
    if (shortCodes_) {
      code = static_cast<unsigned char>(read<uint8_t>());
      if (code == 255) code = read<int16_t>();
    } else {
      code = static_cast<uint16_t>(read<int16_t>());
    }
    if (code < 0 || code > 1071) bad("bad group code " + std::to_string(code));
    g.code = code;
    switch (valueType(code)) {
      case ValueType::String:
      case ValueType::Handle: {
        const size_t e = b_.find('\0', pos_);
        if (e == std::string_view::npos) bad("the file ends inside a string");
        g.value = caretEncode(std::string(b_.substr(pos_, e - pos_)));
        pos_ = e + 1;
        break;
      }
      case ValueType::Binary: {
        const size_t n = read<uint8_t>();
        if (pos_ + n > b_.size()) bad("the file ends inside binary data");
        static constexpr char kHex[] = "0123456789ABCDEF";
        g.value.clear();
        for (size_t i = 0; i < n; ++i) {
          const auto c = static_cast<unsigned char>(b_[pos_ + i]);
          g.value.push_back(kHex[c >> 4]);
          g.value.push_back(kHex[c & 15]);
        }
        pos_ += n;
        break;
      }
      case ValueType::Double: g.value = formatDouble(read<double>()); break;
      case ValueType::Int16: g.value = std::to_string(read<int16_t>()); break;
      case ValueType::Int32: g.value = std::to_string(read<int32_t>()); break;
      case ValueType::Int64: g.value = std::to_string(read<int64_t>()); break;
      case ValueType::Bool: g.value = std::to_string(static_cast<unsigned>(read<uint8_t>())); break;
    }
    return true;
  }

  std::string_view b_;
  size_t pos_ = 0;
  bool binary_ = false;
  bool shortCodes_ = false;
};

}  // namespace

ValueType valueType(int code) {
  if (code == 105 || (code >= 320 && code <= 369) || (code >= 390 && code <= 399) || code == 480 || code == 481 ||
      code == 1005) {
    return ValueType::Handle;
  }
  if ((code >= 310 && code <= 319) || code == 1004) return ValueType::Binary;
  if ((code >= 10 && code <= 59) || (code >= 110 && code <= 149) || (code >= 210 && code <= 239) ||
      (code >= 460 && code <= 469) || (code >= 1010 && code <= 1059)) {
    return ValueType::Double;
  }
  if ((code >= 60 && code <= 79) || (code >= 170 && code <= 179) || (code >= 270 && code <= 289) ||
      (code >= 370 && code <= 389) || (code >= 400 && code <= 409) || (code >= 1060 && code <= 1070)) {
    return ValueType::Int16;
  }
  if ((code >= 90 && code <= 99) || (code >= 420 && code <= 429) || (code >= 440 && code <= 459) || code == 1071) {
    return ValueType::Int32;
  }
  if (code >= 160 && code <= 169) return ValueType::Int64;
  if (code >= 290 && code <= 299) return ValueType::Bool;
  return ValueType::String;
}

uint32_t parseHandle(std::string_view hex) {
  if (hex.empty() || hex.size() > 8) return 0;
  uint32_t h = 0;
  for (char c : hex) {
    int d;
    if (c >= '0' && c <= '9') {
      d = c - '0';
    } else if (c >= 'a' && c <= 'f') {
      d = c - 'a' + 10;
    } else if (c >= 'A' && c <= 'F') {
      d = c - 'A' + 10;
    } else {
      return 0;
    }
    h = h * 16 + static_cast<uint32_t>(d);
  }
  return h;
}

Tokens tokenize(std::string_view bytes, const Limits& limits) {
  Reader r(bytes);
  Tokens t;
  t.binary = r.binary();
  DRW_TextCodec codec;
  bool codecReady = false;
  auto toUtf8 = [&](std::string s) {
    // R2007 and later store UTF-8; earlier versions use the code page, with \U+XXXX escapes.
    const bool legacy = !t.version.empty() && t.version < "AC1021";
    if (legacy) {
      if (!codecReady) {
        codec.setVersion(t.version, true);
        codec.setCodePage(t.codepage.empty() ? "ANSI_1252" : t.codepage, true);
        codecReady = true;
      }
      s = codec.toUtf8(s);
    }
    return validUtf8(std::move(s));
  };

  Group g;
  size_t groups = 0;
  bool any = false;
  std::string section;
  std::string block;
  std::string headerVar;
  // Index of the record the current subrecords (VERTEX, ATTRIB, SEQEND) attach to.
  size_t parent = SIZE_MAX;
  Record* cur = nullptr;
  bool ownGroups = false;  // the groups go to cur's own record, not one of its subrecords

  auto finish = [&]() { cur = nullptr; };
  while (r.next(g)) {
    if (++groups > limits.maxGroups) bad("too many groups");
    any = true;
    if (valueType(g.code) == ValueType::String && g.code != 0) g.value = toUtf8(std::move(g.value));
    if (g.code == 0) {
      finish();
      const std::string& v = g.value;
      if (v == "SECTION") {
        section.clear();
        continue;
      }
      if (v == "ENDSEC") {
        section = "#";
        parent = SIZE_MAX;
        continue;
      }
      if (v == "EOF") break;
      if (section != "BLOCKS" && section != "ENTITIES" && section != "TABLES" && section != "CLASSES" &&
          section != "OBJECTS") {
        continue;
      }
      if (v == "ENDTAB") continue;
      const bool sub = parent != SIZE_MAX && (v == "VERTEX" || v == "ATTRIB" || v == "SEQEND");
      if (sub) {
        Record& p = t.records[parent];
        p.groups.push_back(g);
        if (v == "SEQEND") parent = SIZE_MAX;
        cur = &p;
        ownGroups = false;
        continue;
      }
      parent = SIZE_MAX;
      if (t.records.size() >= limits.maxRecords) bad("too many records");
      Record rec;
      rec.type = v;
      rec.section = section;
      if (section == "BLOCKS") {
        if (v == "BLOCK") block.clear();  // named by its code 2
        rec.block = block;
      }
      t.records.push_back(std::move(rec));
      cur = &t.records.back();
      ownGroups = true;
      if (v == "POLYLINE") parent = t.records.size() - 1;
      continue;
    }
    if (section.empty()) {
      if (g.code == 2) section = g.value;
      continue;
    }
    if (section == "HEADER") {
      if (g.code == 9) {
        headerVar = g.value;
      } else if (headerVar == "$ACADVER" && g.code == 1) {
        t.version = trimmed(g.value);
      } else if (headerVar == "$DWGCODEPAGE" && g.code == 3) {
        t.codepage = trimmed(g.value);
      }
      continue;
    }
    if (!cur) continue;
    Record& rec = *cur;
    if (ownGroups) {
      if ((g.code == 5 || (g.code == 105 && rec.type == "DIMSTYLE")) && rec.handle == 0) {
        rec.handle = parseHandle(trimmed(g.value));
      }
      if (rec.name.empty() && ((rec.section == "TABLES" && g.code == 2) || (rec.section == "CLASSES" && g.code == 1))) {
        rec.name = trimmed(g.value);
      }
      if (rec.type == "BLOCK" && g.code == 2 && rec.block.empty()) {
        block = g.value;
        rec.block = block;
      }
      if (rec.type == "INSERT" && g.code == 66 && trimmed(g.value) == "1") parent = static_cast<size_t>(cur - t.records.data());
    }
    rec.groups.push_back(g);
  }
  if (!any) bad("it is empty");
  if (section.empty() && t.records.empty() && t.version.empty()) bad("no DXF sections");
  return t;
}

std::string serialize(const std::vector<Group>& groups) {
  std::string out;
  for (const auto& g : groups) {
    out += std::to_string(g.code);
    out += '\n';
    out += caretEncode(g.value);
    out += '\n';
  }
  return out;
}

std::vector<Group> parse(std::string_view data) {
  std::vector<Group> out;
  size_t pos = 0;
  while (pos < data.size()) {
    size_t e = data.find('\n', pos);
    if (e == std::string_view::npos) throw Error(ErrorKind::Format, "DXF data: a group code without a value");
    const std::string c(data.substr(pos, e - pos));
    char* end = nullptr;
    const long code = std::strtol(c.c_str(), &end, 10);
    if (c.empty() || *end != 0 || code < 0 || code > 1071) throw Error(ErrorKind::Format, "DXF data: bad group code");
    pos = e + 1;
    e = data.find('\n', pos);
    if (e == std::string_view::npos) throw Error(ErrorKind::Format, "DXF data: a group code without a value");
    out.push_back({static_cast<int>(code), std::string(data.substr(pos, e - pos))});
    pos = e + 1;
  }
  return out;
}

}  // namespace aiocad::io::dxf
