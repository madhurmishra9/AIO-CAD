// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/step_io.h"

#include <IFSelect_ReturnStatus.hxx>
#include <Interface_Static.hxx>
#include <STEPControl_Reader.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_Failure.hxx>

#include "error.h"

namespace aiocad::geom {

void writeStep(const TopoDS_Shape& shape, const std::string& path) {
  try {
    STEPControl_Writer writer;
    Interface_Static::SetCVal("write.step.unit", "MM");
    if (writer.Transfer(shape, STEPControl_AsIs) != IFSelect_RetDone) {
      throw Error(ErrorKind::Io, "STEP transfer failed");
    }
    if (writer.Write(path.c_str()) != IFSelect_RetDone) throw Error(ErrorKind::Io, "cannot write " + path);
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Io, std::string("OCCT STEP write: ") + e.GetMessageString());
  }
}

TopoDS_Shape readStep(const std::string& path) {
  try {
    STEPControl_Reader reader;
    if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) throw Error(ErrorKind::Io, "cannot read " + path);
    if (reader.TransferRoots() <= 0) throw Error(ErrorKind::Io, "no shapes in " + path);
    return reader.OneShape();
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Io, std::string("OCCT STEP read: ") + e.GetMessageString());
  }
}

}  // namespace aiocad::geom
