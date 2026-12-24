// SPDX-License-Identifier: GPL-3.0-or-later
#include "geom/mesh.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_TangentialDeflection.hxx>
#include <GProp_GProps.hxx>
#include <IMeshTools_Parameters.hxx>
#include <Message_ProgressRange.hxx>
#include <Poly_Triangulation.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include "error.h"
#include "geom/occt_progress.h"

namespace aiocad::geom {

namespace {

void growBounds(Mesh& m, double x, double y, double z) {
  const double p[3] = {x, y, z};
  for (int i = 0; i < 3; ++i) {
    m.boundsMin[i] = std::min(m.boundsMin[i], static_cast<float>(p[i]));
    m.boundsMax[i] = std::max(m.boundsMax[i], static_cast<float>(p[i]));
  }
}

void checkFinite(double v, const char* what) {
  if (!std::isfinite(v)) throw Error(ErrorKind::InvalidArgument, std::string(what) + " must be finite");
}

}  // namespace

TopoDS_Shape makeBoxAt(double x, double y, double z, double width, double depth, double height) {
  checkFinite(x, "x");
  checkFinite(y, "y");
  checkFinite(z, "z");
  if (!(width > 0 && depth > 0 && height > 0) || !std::isfinite(width) || !std::isfinite(depth) ||
      !std::isfinite(height)) {
    throw Error(ErrorKind::InvalidArgument, "box dimensions must be positive and finite");
  }
  try {
    BRepPrimAPI_MakeBox maker(gp_Pnt(x, y, z), width, depth, height);
    maker.Build();
    if (!maker.IsDone()) throw Error(ErrorKind::Geometry, "BRepPrimAPI_MakeBox failed");
    return maker.Shape();
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }
}

TopoDS_Shape makeBox(double w, double h, double d) {
  if (!(w > 0 && h > 0 && d > 0) || !std::isfinite(w) || !std::isfinite(h) || !std::isfinite(d)) {
    throw Error(ErrorKind::InvalidArgument, "box dimensions must be positive and finite");
  }
  try {
    BRepPrimAPI_MakeBox maker(gp_Pnt(-w / 2, -h / 2, -d / 2), w, h, d);
    maker.Build();
    if (!maker.IsDone()) throw Error(ErrorKind::Geometry, "BRepPrimAPI_MakeBox failed");
    return maker.Shape();
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }
}

double volume(const TopoDS_Shape& shape) {
  GProp_GProps props;
  BRepGProp::VolumeProperties(shape, props);
  return props.Mass();
}

MeshParams toLookAt(const TopoDS_Shape& shape) {
  MeshParams p;
  Bnd_Box box;
  BRepBndLib::Add(shape, box, Standard_False);
  if (!box.IsVoid() && !box.IsOpen()) p.linearDeflection = std::max(p.linearDeflection, 1e-4 * std::sqrt(box.SquareExtent()));
  return p;
}

Mesh meshShape(const TopoDS_Shape& shape, const MeshParams& params, Progress* progress) {
  if (shape.IsNull()) throw Error(ErrorKind::InvalidArgument, "null shape");
  Mesh m;
  constexpr float inf = std::numeric_limits<float>::infinity();
  for (int i = 0; i < 3; ++i) {
    m.boundsMin[i] = inf;
    m.boundsMax[i] = -inf;
  }

  try {
    IMeshTools_Parameters mp;
    mp.Deflection = params.linearDeflection;
    mp.Angle = params.angularDeflection;
    mp.Relative = Standard_False;
    mp.InParallel = Standard_True;
    Handle(OcctProgress) indicator = new OcctProgress(progress, 0.0, 0.85);  // meshing is most of the work
    BRepMesh_IncrementalMesh mesher(shape, mp, indicator->Start());
    checkCancel(progress);
    if (!mesher.IsDone()) throw Error(ErrorKind::Geometry, "meshing failed");

    // Faces -> triangles. Vertices are per face so normals stay sharp at face borders.
    int faceCount = 0;
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(shape, TopAbs_FACE, faces);
    for (int f = 1; f <= faces.Extent(); ++f) {
      if ((++faceCount & 63) == 0) checkCancel(progress);
      const TopoDS_Face& face = TopoDS::Face(faces(f));
      TopLoc_Location loc;
      Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
      if (tri.IsNull()) {
        m.faceEnds.push_back(uint32_t(m.triangleCount()));
        continue;
      }
      const gp_Trsf trsf = loc.Transformation();
      const bool reversed = face.Orientation() == TopAbs_REVERSED;
      const uint32_t base = static_cast<uint32_t>(m.positions.size() / 3);
      const int nNodes = tri->NbNodes();

      std::vector<gp_Pnt> nodes(nNodes);
      for (int i = 1; i <= nNodes; ++i) {
        gp_Pnt p = tri->Node(i).Transformed(trsf);
        nodes[i - 1] = p;
        m.positions.insert(m.positions.end(), {static_cast<float>(p.X()), static_cast<float>(p.Y()),
                                               static_cast<float>(p.Z())});
        growBounds(m, p.X(), p.Y(), p.Z());
      }

      // Area-weighted vertex normals from oriented triangles.
      std::vector<gp_Vec> acc(nNodes, gp_Vec(0, 0, 0));
      for (int t = 1; t <= tri->NbTriangles(); ++t) {
        int a, b, c;
        tri->Triangle(t).Get(a, b, c);
        if (reversed) std::swap(b, c);
        const gp_Vec n = gp_Vec(nodes[a - 1], nodes[b - 1]).Crossed(gp_Vec(nodes[a - 1], nodes[c - 1]));
        acc[a - 1] += n;
        acc[b - 1] += n;
        acc[c - 1] += n;
        m.indices.insert(m.indices.end(), {base + a - 1, base + b - 1, base + c - 1});
      }
      for (const gp_Vec& v : acc) {
        const double len = v.Magnitude();
        const gp_Vec n = len > 1e-12 ? v / len : gp_Vec(0, 0, 1);
        m.normals.insert(m.normals.end(),
                         {static_cast<float>(n.X()), static_cast<float>(n.Y()), static_cast<float>(n.Z())});
      }
      m.faceEnds.push_back(uint32_t(m.triangleCount()));
    }

    // Edges -> line segments (each topological edge once).
    TopTools_IndexedMapOfShape edges;
    TopExp::MapShapes(shape, TopAbs_EDGE, edges);
    report(progress, 0.92);
    for (int i = 1; i <= edges.Extent(); ++i) {
      if ((i & 255) == 0) checkCancel(progress);
      const TopoDS_Edge& edge = TopoDS::Edge(edges(i));
      if (BRep_Tool::Degenerated(edge)) continue;
      BRepAdaptor_Curve curve(edge);
      GCPnts_TangentialDeflection pts(curve, params.angularDeflection, params.linearDeflection);
      for (int k = 1; k < pts.NbPoints(); ++k) {
        const gp_Pnt p0 = pts.Value(k), p1 = pts.Value(k + 1);
        m.edgePositions.insert(m.edgePositions.end(),
                               {static_cast<float>(p0.X()), static_cast<float>(p0.Y()), static_cast<float>(p0.Z()),
                                static_cast<float>(p1.X()), static_cast<float>(p1.Y()), static_cast<float>(p1.Z())});
      }
      m.edgeEnds.push_back(uint32_t(m.edgeSegmentCount()));
    }
  } catch (const Standard_Failure& e) {
    throw Error(ErrorKind::Geometry, std::string("OCCT: ") + e.GetMessageString());
  }

  if (m.positions.empty()) {
    for (int i = 0; i < 3; ++i) m.boundsMin[i] = m.boundsMax[i] = 0;
  }
  report(progress, 1.0);
  return m;
}

}  // namespace aiocad::geom
