// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/exchange.h"

#include <atomic>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <ShapeFix_Shape.hxx>
#include <Standard_Failure.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

#include "error.h"
#include "geom/exchange_check.h"
#include "geom/occt_progress.h"

namespace aiocad::geom {

namespace {

constexpr size_t kMaxSolids = 5000;
constexpr double kMaxReach = 1e7;  // mm from the origin: 10 km

[[noreturn]] void bad(const char* m) { throw Error(ErrorKind::Format, m); }

std::mutex scratchMutex;
std::string scratch;

// A file that is gone again.
class TemporaryFile {
 public:
  TemporaryFile(const std::string& bytes, const char* ending) {
    static std::atomic<unsigned> count{0};
    std::filesystem::path folder;
    {
      std::lock_guard lock(scratchMutex);
      folder = std::filesystem::path(std::u8string(scratch.begin(), scratch.end()));
    }
    if (folder.empty()) folder = std::filesystem::temp_directory_path();
    const auto tag = reinterpret_cast<uintptr_t>(this) ^ uintptr_t(std::hash<std::string>{}(bytes));
    path_ = folder / ("aiocad-" + std::to_string(tag) + "-" + std::to_string(++count) + ending);
    std::ofstream out(path_, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), std::streamsize(bytes.size()));
    out.close();
    if (!out) {
      remove();
      throw Error(ErrorKind::Io, "there is no room for a temporary file");
    }
  }
  ~TemporaryFile() { remove(); }
  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;
  std::string path() const {  // OCCT takes UTF-8 everywhere
    const std::u8string p = path_.u8string();
    return {p.begin(), p.end()};
  }

 private:
  void remove() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  std::filesystem::path path_;
};

double volumeOf(const TopoDS_Shape& s) {
  GProp_GProps p;
  BRepGProp::VolumeProperties(s, p);
  return p.Mass();
}

bool within(const TopoDS_Shape& s) {
  Bnd_Box box;
  BRepBndLib::Add(s, box, Standard_False);
  if (box.IsVoid() || box.IsOpen()) return false;
  double x[6];
  box.Get(x[0], x[1], x[2], x[3], x[4], x[5]);
  return std::all_of(x, x + 6, [](double v) { return std::abs(v) <= kMaxReach; });
}

bool sound(const TopoDS_Shape& s) {
  if (s.IsNull() || !BRepCheck_Analyzer(s).IsValid()) return false;
  for (TopExp_Explorer ex(s, TopAbs_SHELL); ex.More(); ex.Next()) {
    if (!BRep_Tool::IsClosed(ex.Current())) return false;
  }
  return true;
}

// One solid as the part engine can work with it, repaired where that is needed; else null.
TopoDS_Shape usable(TopoDS_Shape s, Progress* progress) {
  try {
    if (!within(s)) return {};
    if (!sound(s)) {
      ShapeFix_Shape fix(s);
      const Handle(OcctProgress) p = new OcctProgress(progress, 0, 0);
      fix.Perform(p->Start());
      checkCancel(progress);
      TopExp_Explorer ex(fix.Shape(), TopAbs_SOLID);
      if (!ex.More()) return {};
      s = ex.Current();
      ex.Next();
      if (ex.More() || !within(s) || !sound(s)) return {};
    }
    double v = volumeOf(s);
    if (v < 0) {  // inside out
      TopoDS_Solid turned = TopoDS::Solid(s);
      if (!BRepLib::OrientClosedSolid(turned)) return {};
      s = turned;
      v = volumeOf(s);
    }
    return v > 1e-9 ? s : TopoDS_Shape{};
  } catch (const Standard_Failure&) {
    return {};
  }
}

// Solids from surfaces that are only drawn next to each other, as IGES has them.
std::vector<TopoDS_Shape> sewn(const std::vector<TopoDS_Shape>& faces, size_t& loose, Progress* progress) {
  std::vector<TopoDS_Shape> out;
  loose += faces.size();
  if (faces.size() > 20000) return out;
  try {
    BRepBuilderAPI_Sewing sew(0.01);
    for (const auto& f : faces) sew.Add(f);
    const Handle(OcctProgress) p = new OcctProgress(progress, 0, 0);
    sew.Perform(p->Start());
    checkCancel(progress);
    for (TopExp_Explorer ex(sew.SewedShape(), TopAbs_SHELL); ex.More(); ex.Next()) {
      if (!BRep_Tool::IsClosed(ex.Current())) continue;
      size_t n = 0;
      for (TopExp_Explorer f(ex.Current(), TopAbs_FACE); f.More(); f.Next()) ++n;
      BRepBuilderAPI_MakeSolid make(TopoDS::Shell(ex.Current()));
      if (!make.IsDone()) continue;
      out.push_back(make.Solid());
      loose -= std::min(loose, n);
    }
  } catch (const Standard_Failure&) {
  }
  return out;
}

std::string nameOf(const TDF_Label& l) {
  Handle(TDataStd_Name) name;
  if (l.IsNull() || !l.FindAttribute(TDataStd_Name::GetID(), name)) return {};
  const TCollection_ExtendedString& s = name->Get();
  std::string out(size_t(s.LengthOfCString()) + 1, '\0');
  Standard_PCharacter to = out.data();
  out.resize(size_t(std::max(0, s.ToUTF8CString(to))));
  std::string clean;
  for (const char c : out) {
    if (static_cast<unsigned char>(c) >= 0x20 && c != 0x7F) clean += c;
  }
  while (!clean.empty() && clean.back() == ' ') clean.pop_back();
  while (!clean.empty() && clean.front() == ' ') clean.erase(0, 1);
  // What OCCT calls things without a name.
  if (clean.starts_with("=>[") || clean.starts_with("Open CASCADE STEP translator") || clean == "SOLID" || clean == "COMPOUND" || clean == "SHELL" || clean == "FACE") clean.clear();
  if (clean.size() > 200) {
    clean.resize(200);
    while (!clean.empty() && (static_cast<unsigned char>(clean.back()) & 0xC0) == 0x80) clean.pop_back();
    if (!clean.empty() && static_cast<unsigned char>(clean.back()) >= 0xC0) clean.pop_back();
  }
  return clean;
}

class Collector {
 public:
  Collector(const Handle(TDocStd_Document) & d, Exchange& to, Progress* progress)
      : shapes_(XCAFDoc_DocumentTool::ShapeTool(d->Main())), colours_(XCAFDoc_DocumentTool::ColorTool(d->Main())), to_(to), progress_(progress) {}

  void all() {
    TDF_LabelSequence roots;
    shapes_->GetFreeShapes(roots);
    for (int i = 1; i <= roots.Length(); ++i) take(roots.Value(i), {}, {}, 0, 0);
    // Surfaces belong together whatever they were grouped by.
    for (const TopoDS_Shape& s : sewn(faces_, to_.loose, progress_)) add(s, {}, 0);
  }

 private:
  void take(const TDF_Label& label, const TopLoc_Location& at, const std::string& name, uint32_t rgba, int depth) {
    checkCancel(progress_);
    if (depth > 50) bad("the file's assemblies are in each other too deep");
    TDF_Label what = label;
    if (XCAFDoc_ShapeTool::IsReference(label)) XCAFDoc_ShapeTool::GetReferredShape(label, what);
    if (const uint32_t c = colourOf(label)) rgba = c;
    if (const uint32_t c = rgba ? 0 : colourOf(what)) rgba = c;
    std::string own = nameOf(what);
    if (own.empty()) own = nameOf(label);
    if (own.empty()) own = name;
    if (XCAFDoc_ShapeTool::IsAssembly(what)) {
      TDF_LabelSequence parts;
      XCAFDoc_ShapeTool::GetComponents(what, parts);
      for (int i = 1; i <= parts.Length(); ++i) {
        const TDF_Label part = parts.Value(i);
        take(part, at * XCAFDoc_ShapeTool::GetLocation(part), own, rgba, depth + 1);
      }
      return;
    }
    TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape(what);
    if (shape.IsNull()) return;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) {
      const uint32_t c = rgba ? rgba : colourOf(ex.Current());
      add(ex.Current().Moved(at), own, c);
    }
    // Surfaces that are one thing, and enclose something: a solid with its name and colour, as programs
    // write solids to IGES. Others may only do so together.
    std::vector<TopoDS_Shape> faces;
    uint32_t all = 0;
    bool one = true;  // colour
    for (TopExp_Explorer ex(shape, TopAbs_FACE, TopAbs_SOLID); ex.More(); ex.Next()) {
      const uint32_t c = rgba ? rgba : colourOf<TopoDS_Shape>(ex.Current());
      if (!faces.empty()) one = one && c == all;
      all = c;
      faces.push_back(ex.Current().Moved(at));
    }
    if (faces.size() > 1 || (faces.size() == 1 && !own.empty())) {
      size_t loose = 0;
      const auto solids = sewn(faces, loose, progress_);
      if (!solids.empty() && loose == 0) {
        for (const TopoDS_Shape& s : solids) add(s, own, one ? all : 0);
        return;
      }
    }
    faces_.insert(faces_.end(), faces.begin(), faces.end());
  }

  void add(const TopoDS_Shape& solid, const std::string& name, uint32_t rgba) {
    if (to_.solids.size() >= kMaxSolids) bad("the file has more than 5,000 solids");
    to_.solids.push_back({usable(solid, progress_), name, rgba});
    report(progress_, 0.6 + 0.4 * (1 - 1 / (1 + 0.05 * double(to_.solids.size()))));
  }

  static uint32_t packed(const Quantity_Color& c) {
    double r = 0, g = 0, b = 0;
    c.Values(r, g, b, Quantity_TOC_sRGB);
    const auto part = [](double v) { return uint32_t(std::lround(std::clamp(v, 0.0, 1.0) * 255)); };
    return part(r) << 24 | part(g) << 16 | part(b) << 8 | 0xFF;
  }
  template <class T>
  uint32_t colourOf(const T& what) const {
    Quantity_Color c;
    for (const auto kind : {XCAFDoc_ColorSurf, XCAFDoc_ColorGen}) {
      if (colours_->GetColor(what, kind, c)) return packed(c);
    }
    return 0;
  }
  // A solid's own, or the one all its faces have.
  uint32_t colourOf(const TopoDS_Shape& solid) const {
    if (const uint32_t c = colourOf<TopoDS_Shape>(solid)) return c;
    uint32_t all = 0;
    for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
      const uint32_t c = colourOf<TopoDS_Shape>(ex.Current());
      if (c == 0 || (all != 0 && c != all)) return 0;
      all = c;
    }
    return all;
  }

  Handle(XCAFDoc_ShapeTool) shapes_;
  Handle(XCAFDoc_ColorTool) colours_;
  Exchange& to_;
  Progress* progress_;
  std::vector<TopoDS_Shape> faces_;
};

template <class Reader>
void transfer(Reader& reader, const Handle(TDocStd_Document) & d, Progress* progress) {
  checkCancel(progress);
  report(progress, 0.3);
  reader.SetColorMode(Standard_True);
  reader.SetNameMode(Standard_True);
  const Handle(OcctProgress) p = new OcctProgress(progress, 0.3, 0.6);
  const bool done = reader.Transfer(d, p->Start());
  checkCancel(progress);
  if (!done) bad("there is no shape in the file that can be read");
}

ExchangePtr read(const media::File& file, bool iges, Progress* progress) {
  auto out = std::make_shared<Exchange>();
  Message::DefaultMessenger()->ChangePrinters().Clear();  // it prints statistics
  try {
    Handle(TDocStd_Document) d = new TDocStd_Document("BinXCAF");
    XCAFDoc_DocumentTool::SetLengthUnit(d, 0.001);  // mm
    if (iges) {
      const TemporaryFile copy(checkedIges(file.bytes, progress), ".igs");
      IGESCAFControl_Reader reader;
      if (reader.ReadFile(copy.path().c_str()) != IFSelect_RetDone) bad("the IGES file can't be read");
      transfer(reader, d, progress);
    } else {
      checkStep(file.bytes, progress);
      std::istringstream in(file.bytes);
      STEPCAFControl_Reader reader;
      reader.SetGDTMode(Standard_False);
      reader.SetLayerMode(Standard_False);
      reader.SetPropsMode(Standard_False);
      if (reader.ReadStream("import", in) != IFSelect_RetDone) bad("the STEP file can't be read");
      transfer(reader, d, progress);
    }
    Collector(d, *out, progress).all();
  } catch (const Standard_Failure&) {
    bad("the file is damaged: its shapes can't be worked out");
  } catch (const std::bad_alloc&) {
    bad("the file is too large for this device");
  }
  if (std::none_of(out->solids.begin(), out->solids.end(), [](const SolidIn& s) { return !s.solid.IsNull(); })) {
    if (!out->solids.empty()) bad("the solids in the file are damaged and can't be repaired");
    bad(out->loose ? "there is no solid in the file, only surfaces that enclose nothing" : "there is no solid in the file");
  }
  report(progress, 1);
  return out;
}

}  // namespace

std::mutex& exchangeMutex() {
  static std::mutex one;
  return one;
}

void setScratchFolder(std::string path) {
  std::lock_guard lock(scratchMutex);
  scratch = std::move(path);
}

ExchangePtr readExchange(const media::File& file, bool iges, Progress* progress) {
  // The same file is read when it is looked at and again when it is built in.
  // Never destroyed: OCCT may be gone by then.
  static auto& lastId = *new std::string;
  static bool lastIges = false;
  static auto& last = *new ExchangePtr;
  while (!exchangeMutex().try_lock()) {
    checkCancel(progress);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  std::lock_guard lock(exchangeMutex(), std::adopt_lock);
  if (last && lastId == file.id && lastIges == iges) return last;
  ExchangePtr now = read(file, iges, progress);
  last = now, lastId = file.id, lastIges = iges;
  return now;
}

}  // namespace aiocad::geom
