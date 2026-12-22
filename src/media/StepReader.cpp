// SPDX-License-Identifier: GPL-3.0-or-later
// STEP, IGES and BREP files, read by OpenCASCADE with their colours and parts.
#include "Mesh.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <mutex>

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IGESCAFControl_Reader.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <Standard_Failure.hxx>
#include <NCollection_Sequence.hxx>
#include <TDF_Label.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>

namespace omc {
namespace {

struct Reader {
    RawMesh &out;
    Handle(XCAFDoc_ShapeTool) shapes;
    Handle(XCAFDoc_ColorTool) colours;
    int part = 0;

    static QColor convert(const Quantity_Color &c)
    {
        double r, g, b;
        c.Values(r, g, b, Quantity_TOC_sRGB);
        return QColor::fromRgbF(float(r), float(g), float(b));
    }
    QColor of(const TDF_Label &l) const
    {
        Quantity_Color c;
        for (auto t : {XCAFDoc_ColorSurf, XCAFDoc_ColorGen, XCAFDoc_ColorCurv}) if (!l.IsNull() && colours->GetColor(l, t, c)) return convert(c);
        return {};
    }
    QColor of(const TopoDS_Shape &s) const
    {
        Quantity_Color c;
        for (auto t : {XCAFDoc_ColorSurf, XCAFDoc_ColorGen}) if (colours->GetColor(s, t, c)) return convert(c);
        return {};
    }

    // One solid (or loose shell) with its faces.
    void body(const TopoDS_Shape &s, const TopLoc_Location &where, QColor inherited)
    {
        if (const QColor c = colours.IsNull() ? QColor() : of(s); c.isValid()) inherited = c;
        bool any = false;
        for (TopExp_Explorer e(s, TopAbs_FACE); e.More(); e.Next()) {
            const TopoDS_Face f = TopoDS::Face(e.Current());
            TopLoc_Location l;
            const Handle(Poly_Triangulation) t = BRep_Tool::Triangulation(f, l);
            if (t.IsNull()) continue;
            const gp_Trsf m = (where * l).Transformation();
            const bool flip = (f.Orientation() == TopAbs_REVERSED) != m.IsNegative();
            const uint32_t base = uint32_t(out.v.size());
            for (int i = 1; i <= t->NbNodes(); ++i) { const gp_Pnt p = t->Node(i).Transformed(m); out.v.push_back({float(p.X()), float(p.Y()), float(p.Z())}); }
            QColor c = colours.IsNull() ? QColor() : of(TopoDS_Shape(f));
            if (!c.isValid()) c = inherited;
            const int id = int(out.faces.size());
            out.faces.push_back({part, c, {}});
            for (int i = 1; i <= t->NbTriangles(); ++i) {
                int a, b, d; t->Triangle(i).Get(a, b, d);
                if (flip) std::swap(b, d);
                out.index.insert(out.index.end(), {base + uint32_t(a - 1), base + uint32_t(b - 1), base + uint32_t(d - 1)});
                out.face.push_back(id);
            }
            any = true;
        }
        if (any) ++part;
    }

    void shape(const TopoDS_Shape &s, const TopLoc_Location &where, const QColor &c)
    {
        bool solids = false;
        for (TopExp_Explorer e(s, TopAbs_SOLID); e.More(); e.Next()) { body(e.Current(), where, c); solids = true; }
        for (TopExp_Explorer e(s, TopAbs_SHELL, TopAbs_SOLID); e.More(); e.Next()) { body(e.Current(), where, c); solids = true; }
        if (!solids) body(s, where, c);
    }

    void label(const TDF_Label &l, const TopLoc_Location &where, QColor c, int depth = 0)
    {
        if (depth > 64) return;
        if (const QColor own = of(l); own.isValid()) c = own;
        TDF_Label target = l;
        TopLoc_Location here = where;
        if (XCAFDoc_ShapeTool::IsReference(l)) {
            here = where * XCAFDoc_ShapeTool::GetLocation(l);
            XCAFDoc_ShapeTool::GetReferredShape(l, target);
            if (const QColor own = of(target); own.isValid() && !of(l).isValid()) c = own;
        }
        if (XCAFDoc_ShapeTool::IsAssembly(target)) {
            NCollection_Sequence<TDF_Label> kids;
            XCAFDoc_ShapeTool::GetComponents(target, kids);
            for (int i = 1; i <= kids.Length(); ++i) label(kids.Value(i), here, c, depth + 1);
            return;
        }
        shape(XCAFDoc_ShapeTool::GetShape(target), here, c);
    }
};

void tessellate(const TopoDS_Shape &s)
{
    Bnd_Box b;
    BRepBndLib::Add(s, b);
    if (b.IsVoid()) return;
    double x0, y0, z0, x1, y1, z1;
    b.Get(x0, y0, z0, x1, y1, z1);
    const double side = std::max({x1 - x0, y1 - y0, z1 - z0});
    BRepMesh_IncrementalMesh(s, std::max(side * 0.0006, 1e-6), false, 0.18, true); // fine enough for a 4K close-up, on every core
}

} // namespace

bool readStep(const QString &path, RawMesh &out, QString *error)
{
    static std::mutex one; // the translator keeps global settings
    std::lock_guard lock(one);
    auto fail = [&](const char *m) { if (error) *error = QCoreApplication::translate("Mesh", m); return false; };
    const QString ext = QFileInfo(path).suffix().toLower();
    const QByteArray name = QFileInfo(path).absoluteFilePath().toUtf8(); // OpenCASCADE takes UTF-8 everywhere
    try {
        if (ext == "brep") {
            TopoDS_Shape s;
            BRep_Builder b;
            if (!BRepTools::Read(s, name.constData(), b) || s.IsNull()) return fail(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged."));
            tessellate(s);
            Reader{out, {}, {}}.shape(s, {}, {});
        } else {
            Handle(TDocStd_Document) doc = new TDocStd_Document("BinXCAF");
            const TDF_Label root = doc->Main();
            Reader r{out, XCAFDoc_DocumentTool::ShapeTool(root), XCAFDoc_DocumentTool::ColorTool(root)};
            bool ok;
            if (ext.startsWith("ig")) {
                IGESCAFControl_Reader f; f.SetColorMode(true);
                ok = f.ReadFile(name.constData()) == IFSelect_RetDone && f.Transfer(doc);
            } else {
                STEPCAFControl_Reader f; f.SetColorMode(true);
                ok = f.ReadFile(name.constData()) == IFSelect_RetDone && f.Transfer(doc);
            }
            if (!ok) return fail(QT_TRANSLATE_NOOP("Mesh", "This 3D file is empty or damaged."));
            NCollection_Sequence<TDF_Label> free;
            r.shapes->GetFreeShapes(free);
            for (int i = 1; i <= free.Length(); ++i) tessellate(XCAFDoc_ShapeTool::GetShape(free.Value(i)));
            for (int i = 1; i <= free.Length(); ++i) r.label(free.Value(i), {}, {});
        }
    } catch (const Standard_Failure &) { return fail(QT_TRANSLATE_NOOP("Mesh", "This 3D file could not be converted.")); }
    return !out.index.empty() || fail(QT_TRANSLATE_NOOP("Mesh", "This 3D file holds no surface."));
}

} // namespace omc
