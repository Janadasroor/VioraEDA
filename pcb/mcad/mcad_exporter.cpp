/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mcad_exporter.h"
#include "../items/pcb_item.h"
#include "../items/component_item.h"
#include "../items/pad_item.h"
#include "../items/via_item.h"
#include "../items/trace_item.h"
#include <QGraphicsScene>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QTextStream>
#include <QDateTime>
#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include "../layers/pcb_layer.h"

namespace {
QString f6(double v) { return QString::number(v, 'f', 6); }

double stackupBoardThicknessMm() {
    const double t = PCBLayerManager::instance().stackup().finishThickness;
    return (t > 0.05) ? t : 1.6;
}

QRectF computeBoardBounds(QGraphicsScene* scene) {
    if (!scene) return QRectF();
    QRectF edgeBounds;
    QRectF compBounds;
    for (QGraphicsItem* g : scene->items()) {
        PCBItem* item = dynamic_cast<PCBItem*>(g);
        if (!item) continue;
        if (item->layer() == PCBLayerManager::EdgeCuts) {
            edgeBounds = edgeBounds.isNull() ? item->sceneBoundingRect()
                                             : edgeBounds.united(item->sceneBoundingRect());
        } else if (dynamic_cast<ComponentItem*>(item)) {
            compBounds = compBounds.isNull() ? item->sceneBoundingRect()
                                             : compBounds.united(item->sceneBoundingRect());
        }
    }
    if (!edgeBounds.isEmpty()) return edgeBounds;
    if (!compBounds.isEmpty()) return compBounds;
    return scene->itemsBoundingRect();
}

QList<PCBItem*> collect3DComponentItems(QGraphicsScene* scene) {
    QList<PCBItem*> comps;
    if (!scene) return comps;
    for (QGraphicsItem* g : scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(g)) {
            if (!comp->parentItem()) comps.append(comp);
        }
    }
    if (!comps.isEmpty()) return comps;
    for (QGraphicsItem* g : scene->items()) {
        auto* item = dynamic_cast<PCBItem*>(g);
        if (!item || item->parentItem()) continue;
        if (item->layer() == PCBLayerManager::EdgeCuts) continue;
        comps.append(item);
    }
    return comps;
}
}

bool MCADExporter::exportSTEPWireframe(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    auto stepEscape = [](QString s) -> QString {
        s.replace('\'', "''");
        return s;
    };

    QTextStream out(&file);
    const QRectF bb = computeBoardBounds(scene);
    const QString ts = QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddThh:mm:ss");

    // Minimal STEP Part 21 wireframe content (polyline geometry), readable by many CAD tools.
    out << "ISO-10303-21;\n";
    out << "HEADER;\n";
    out << "FILE_DESCRIPTION(('Viora EDA STEP wireframe export'),'2;1');\n";
    out << "FILE_NAME('" << stepEscape(QFileInfo(filePath).fileName()) << "','" << ts << "',('Viora EDA'),('Viora EDA'),'Viora EDA','Viora EDA','');\n";
    out << "FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));\n";
    out << "ENDSEC;\n";
    out << "DATA;\n";

    int id = 1;
    out << "#" << id++ << "=CARTESIAN_POINT('BOARD_LL',(" << f6(bb.left()) << "," << f6(-bb.bottom()) << ",0.0));\n";
    out << "#" << id++ << "=CARTESIAN_POINT('BOARD_LR',(" << f6(bb.right()) << "," << f6(-bb.bottom()) << ",0.0));\n";
    out << "#" << id++ << "=CARTESIAN_POINT('BOARD_UR',(" << f6(bb.right()) << "," << f6(-bb.top()) << ",0.0));\n";
    out << "#" << id++ << "=CARTESIAN_POINT('BOARD_UL',(" << f6(bb.left()) << "," << f6(-bb.top()) << ",0.0));\n";
    out << "#" << id++ << "=POLYLINE('BOARD_OUTLINE',(#1,#2,#3,#4,#1));\n";

    int compCount = 0;
    for (QGraphicsItem* g : scene->items()) {
        PCBItem* item = dynamic_cast<PCBItem*>(g);
        if (!item) continue;
        if (item->parentItem()) continue;

        QRectF r = item->sceneBoundingRect();
        const QString base = QString("ITEM_%1").arg(++compCount);
        const int p1 = id++;
        const int p2 = id++;
        const int p3 = id++;
        const int p4 = id++;
        out << "#" << p1 << "=CARTESIAN_POINT('" << base << "_LL',(" << f6(r.left()) << "," << f6(-r.bottom()) << ",0.0));\n";
        out << "#" << p2 << "=CARTESIAN_POINT('" << base << "_LR',(" << f6(r.right()) << "," << f6(-r.bottom()) << ",0.0));\n";
        out << "#" << p3 << "=CARTESIAN_POINT('" << base << "_UR',(" << f6(r.right()) << "," << f6(-r.top()) << ",0.0));\n";
        out << "#" << p4 << "=CARTESIAN_POINT('" << base << "_UL',(" << f6(r.left()) << "," << f6(-r.top()) << ",0.0));\n";
        out << "#" << id++ << "=POLYLINE('" << base << "',(#" << p1 << ",#" << p2 << ",#" << p3 << ",#" << p4 << ",#" << p1 << "));\n";
    }

    out << "ENDSEC;\n";
    out << "END-ISO-10303-21;\n";
    out.flush();
    if (out.status() != QTextStream::Ok || !file.commit()) {
        if (error) *error = "Failed to commit STEP wireframe file";
        return false;
    }
    return true;
}

bool MCADExporter::exportIGESWireframe(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    auto formatIgesLine = [](const QString& body, QChar section, int seq) -> QString {
        QString padded = body.left(72);
        while (padded.size() < 72) padded.append(' ');
        return padded + section + QString("%1").arg(seq, 7, 10, QChar(' ')) + "\n";
    };

    auto hollerith = [](const QString& s) -> QString {
        return QString("%1H%2").arg(s.size()).arg(s);
    };

    struct Line3D { double x1, y1, z1, x2, y2, z2; };
    QList<Line3D> lines;
    auto addRect = [&](const QRectF& r, double z) {
        if (r.isEmpty()) return;
        const double yTop = -r.top();
        const double yBot = -r.bottom();
        lines.append({r.left(),  yBot, z, r.right(), yBot, z});
        lines.append({r.right(), yBot, z, r.right(), yTop, z});
        lines.append({r.right(), yTop, z, r.left(),  yTop, z});
        lines.append({r.left(),  yTop, z, r.left(),  yBot, z});
    };

    const QRectF bb = computeBoardBounds(scene);
    addRect(bb, 0.0);
    for (PCBItem* item : collect3DComponentItems(scene)) {
        addRect(item->sceneBoundingRect(), 0.0);
    }

    QTextStream out(&file);
    // Start Section (S)
    int sCount = 0;
    out << formatIgesLine("VioraEDA IGES 5.3 PCB Wireframe Export", 'S', ++sCount);

    // Global Section (G)
    const QString ts = QDateTime::currentDateTimeUtc().toString("yyyyMMdd.hhmmss");
    const QString fname = QFileInfo(filePath).fileName();
    QString globalData = QString("1H,,1H;,%1,%2,%3,%4,32,38,6,308,15,,1.0,2,2HMM,1,0.01,%5,0.0001,1000.0,%6,%7,11,0,%5;")
        .arg(hollerith("VioraEDA_PCB"))
        .arg(hollerith(fname))
        .arg(hollerith("VioraEDA"))
        .arg(hollerith("VioraEDA 1.0"))
        .arg(hollerith(ts))
        .arg(hollerith("VioraEDA"))
        .arg(hollerith("VioraEDA"));

    int gCount = 0;
    for (int pos = 0; pos < globalData.size(); pos += 72) {
        out << formatIgesLine(globalData.mid(pos, 72), 'G', ++gCount);
    }

    // Directory Entry (D) and Parameter Data (P) for Type 110 (Line) entities
    QStringList dLines;
    QStringList pLines;
    int dSeq = 0;
    int pSeq = 0;

    for (const Line3D& ln : lines) {
        const int dePtr = dSeq + 1;
        const int pStart = pSeq + 1;
        const QString paramStr = QString("110,%1,%2,%3,%4,%5,%6;")
            .arg(f6(ln.x1), f6(ln.y1), f6(ln.z1), f6(ln.x2), f6(ln.y2), f6(ln.z2));

        int pLineCount = 0;
        for (int pos = 0; pos < paramStr.size(); pos += 64) {
            QString chunk = paramStr.mid(pos, 64);
            while (chunk.size() < 64) chunk.append(' ');
            chunk += QString("%1").arg(dePtr, 8, 10, QChar(' '));
            pLines.append(formatIgesLine(chunk, 'P', ++pSeq));
            ++pLineCount;
        }

        // Two 80-column Directory Entry records per entity (Type 110 = Line)
        QString d1 = QString("%1%2%3%4%5%6%7%8%9")
            .arg(110, 8)
            .arg(pStart, 8)
            .arg(0, 8).arg(0, 8).arg(0, 8).arg(0, 8).arg(0, 8).arg(0, 8)
            .arg("00000000");
        QString d2 = QString("%1%2%3%4%5%6%7%8%9")
            .arg(110, 8)
            .arg(0, 8).arg(0, 8)
            .arg(pLineCount, 8)
            .arg(0, 8).arg(0, 8).arg(0, 8)
            .arg("    LINE")
            .arg(0, 8);
        dLines.append(formatIgesLine(d1, 'D', ++dSeq));
        dLines.append(formatIgesLine(d2, 'D', ++dSeq));
    }

    for (const QString& dl : dLines) out << dl;
    for (const QString& pl : pLines) out << pl;

    // Terminate Section (T)
    QString tBody = QString("S%1G%2D%3P%4")
        .arg(sCount, 7, 10, QChar('0'))
        .arg(gCount, 7, 10, QChar('0'))
        .arg(dSeq, 7, 10, QChar('0'))
        .arg(pSeq, 7, 10, QChar('0'));
    out << formatIgesLine(tBody, 'T', 1);
    return true;
}

bool MCADExporter::exportVRMLAssembly(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    QTextStream out(&file);
    const QRectF bb = computeBoardBounds(scene);
    if (bb.isEmpty()) {
        if (error) *error = "Scene has no geometry";
        return false;
    }

    const double boardThickness = stackupBoardThicknessMm();
    const double boardW = bb.width();
    const double boardH = bb.height();
    const double boardCx = (bb.left() + bb.right()) * 0.5;
    const double boardCy = (bb.top() + bb.bottom()) * 0.5;

    out << "#VRML V2.0 utf8\n";
    out << "WorldInfo { title \"Viora EDA Board Assembly\" }\n";
    out << "Background { skyColor [ 0.07 0.09 0.12 ] }\n";
    out << "NavigationInfo { type [\"EXAMINE\", \"ANY\"] }\n";
    out << "Transform {\n";
    out << "  translation " << f6(boardCx) << " " << f6(-boardCy) << " 0\n";
    out << "  children [\n";
    out << "    Shape {\n";
    out << "      appearance Appearance { material Material { diffuseColor 0.06 0.26 0.11 specularColor 0.1 0.1 0.1 shininess 0.2 } }\n";
    out << "      geometry Box { size " << f6(boardW) << " " << f6(boardH) << " " << f6(boardThickness) << " }\n";
    out << "    }\n";
    out << "  ]\n";
    out << "}\n";

    int compIndex = 0;
    for (PCBItem* item : collect3DComponentItems(scene)) {

        QRectF r = item->sceneBoundingRect();
        if (r.isEmpty()) continue;

        const double h = (item->height() > 0.0) ? item->height() : 2.0;
        const double w = qMax(0.1, r.width());
        const double d = qMax(0.1, r.height());
        const double cx = (r.left() + r.right()) * 0.5;
        const double cy = (r.top() + r.bottom()) * 0.5;
        const bool bottom = (item->layer() == PCBLayerManager::BottomCopper);
        const double cz = bottom ? (-boardThickness * 0.5 - h * 0.5) : (boardThickness * 0.5 + h * 0.5);
        const double rotRad = -item->rotation() * M_PI / 180.0;

        // Simple assembly solids for MCAD envelope usage.
        out << "Transform {\n";
        out << "  translation " << f6(cx) << " " << f6(-cy) << " " << f6(cz) << "\n";
        if (std::abs(item->rotation()) > 1e-6) {
            out << "  rotation 0 0 1 " << f6(rotRad) << "\n";
        }
        out << "  children [\n";
        out << "    Shape {\n";
        out << "      appearance Appearance { material Material { diffuseColor 0.22 0.22 0.25 transparency 0.0 } }\n";
        out << "      geometry Box { size " << f6(w) << " " << f6(d) << " " << f6(h) << " }\n";
        out << "    }\n";
        out << "  ]\n";
        out << "}\n";
        ++compIndex;
    }

    if (compIndex == 0) {
        out << "# No top-level components found; only board body exported.\n";
    }
    return true;
}

namespace {
void writeBoxSTL(QTextStream& out, const QPointF& minPt, const QPointF& maxPt, double zMin, double zMax) {
    double x1 = minPt.x(), y1 = minPt.y();
    double x2 = maxPt.x(), y2 = maxPt.y();
    double z1 = zMin, z2 = zMax;

    auto facet = [&](double nx, double ny, double nz, double ax, double ay, double az, double bx, double by, double bz, double cx, double cy, double cz) {
        out << "facet normal " << f6(nx) << " " << f6(ny) << " " << f6(nz) << "\n";
        out << "  outer loop\n";
        out << "    vertex " << f6(ax) << " " << f6(ay) << " " << f6(az) << "\n";
        out << "    vertex " << f6(bx) << " " << f6(by) << " " << f6(bz) << "\n";
        out << "    vertex " << f6(cx) << " " << f6(cy) << " " << f6(cz) << "\n";
        out << "  endloop\n";
        out << "endfacet\n";
    };

    // Top (+Z)
    facet(0, 0, 1, x1, y1, z2, x2, y1, z2, x2, y2, z2);
    facet(0, 0, 1, x1, y1, z2, x2, y2, z2, x1, y2, z2);
    // Bottom (-Z)
    facet(0, 0, -1, x1, y1, z1, x2, y2, z1, x2, y1, z1);
    facet(0, 0, -1, x1, y1, z1, x1, y2, z1, x2, y2, z1);
    // Front (+Y) - right-handed outward CCW winding
    facet(0, 1, 0, x1, y2, z1, x2, y2, z2, x2, y2, z1);
    facet(0, 1, 0, x1, y2, z1, x1, y2, z2, x2, y2, z2);
    // Back (-Y) - right-handed outward CCW winding
    facet(0, -1, 0, x1, y1, z1, x2, y1, z2, x1, y1, z2);
    facet(0, -1, 0, x1, y1, z1, x2, y1, z1, x2, y1, z2);
    // Right (+X) - right-handed outward CCW winding
    facet(1, 0, 0, x2, y1, z1, x2, y2, z2, x2, y1, z2);
    facet(1, 0, 0, x2, y1, z1, x2, y2, z1, x2, y2, z2);
    // Left (-X) - right-handed outward CCW winding
    facet(-1, 0, 0, x1, y1, z1, x1, y2, z2, x1, y2, z1);
    facet(-1, 0, 0, x1, y1, z1, x1, y1, z2, x1, y2, z2);
}
} // namespace

bool MCADExporter::exportSTL3D(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    QTextStream out(&file);
    const QRectF bb = computeBoardBounds(scene);
    const double boardThick = stackupBoardThicknessMm();

    out << "solid VioraEDA_3D_Board\n";
    // Substrate
    writeBoxSTL(out, bb.topLeft(), bb.bottomRight(), -boardThick * 0.5, boardThick * 0.5);

    // Components
    for (PCBItem* item : collect3DComponentItems(scene)) {
        QRectF r = item->sceneBoundingRect();
        double h = (item->height() > 0.0) ? item->height() : 2.0;
        const bool bottom = (item->layer() == PCBLayerManager::BottomCopper);
        const double z0 = bottom ? (-boardThick * 0.5 - h) : (boardThick * 0.5);
        const double z1 = bottom ? (-boardThick * 0.5) : (boardThick * 0.5 + h);
        writeBoxSTL(out, r.topLeft(), r.bottomRight(), z0, z1);
    }

    out << "endsolid VioraEDA_3D_Board\n";
    return true;
}

bool MCADExporter::exportOBJ3D(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    QTextStream out(&file);
    const QRectF bb = computeBoardBounds(scene);
    const double boardThick = stackupBoardThicknessMm();

    out << "# Viora EDA Wavefront OBJ 3D Exporter\n";
    out << "o Board_Substrate\n";

    // Board vertices
    out << "v " << f6(bb.left()) << " " << f6(bb.top()) << " " << f6(-boardThick * 0.5) << "\n";
    out << "v " << f6(bb.right()) << " " << f6(bb.top()) << " " << f6(-boardThick * 0.5) << "\n";
    out << "v " << f6(bb.right()) << " " << f6(bb.bottom()) << " " << f6(-boardThick * 0.5) << "\n";
    out << "v " << f6(bb.left()) << " " << f6(bb.bottom()) << " " << f6(-boardThick * 0.5) << "\n";

    out << "v " << f6(bb.left()) << " " << f6(bb.top()) << " " << f6(boardThick * 0.5) << "\n";
    out << "v " << f6(bb.right()) << " " << f6(bb.top()) << " " << f6(boardThick * 0.5) << "\n";
    out << "v " << f6(bb.right()) << " " << f6(bb.bottom()) << " " << f6(boardThick * 0.5) << "\n";
    out << "v " << f6(bb.left()) << " " << f6(bb.bottom()) << " " << f6(boardThick * 0.5) << "\n";

    out << "f 1 2 3 4\n";
    out << "f 5 6 7 8\n";
    out << "f 1 2 6 5\n";
    out << "f 2 3 7 6\n";
    out << "f 3 4 8 7\n";
    out << "f 4 1 5 8\n";

    int vIdx = 9;
    int cIdx = 0;
    for (PCBItem* item : collect3DComponentItems(scene)) {
        QRectF r = item->sceneBoundingRect();
        double h = (item->height() > 0.0) ? item->height() : 2.0;

        const bool bottom = (item->layer() == PCBLayerManager::BottomCopper);
        const double z0 = bottom ? (-boardThick * 0.5 - h) : (boardThick * 0.5);
        const double z1 = bottom ? (-boardThick * 0.5) : (boardThick * 0.5 + h);
        out << "o Comp_" << ++cIdx << "\n";
        out << "v " << f6(r.left()) << " " << f6(r.top()) << " " << f6(z0) << "\n";
        out << "v " << f6(r.right()) << " " << f6(r.top()) << " " << f6(z0) << "\n";
        out << "v " << f6(r.right()) << " " << f6(r.bottom()) << " " << f6(z0) << "\n";
        out << "v " << f6(r.left()) << " " << f6(r.bottom()) << " " << f6(z0) << "\n";

        out << "v " << f6(r.left()) << " " << f6(r.top()) << " " << f6(z1) << "\n";
        out << "v " << f6(r.right()) << " " << f6(r.top()) << " " << f6(z1) << "\n";
        out << "v " << f6(r.right()) << " " << f6(r.bottom()) << " " << f6(z1) << "\n";
        out << "v " << f6(r.left()) << " " << f6(r.bottom()) << " " << f6(z1) << "\n";

        out << "f " << vIdx << " " << (vIdx+1) << " " << (vIdx+2) << " " << (vIdx+3) << "\n";
        out << "f " << (vIdx+4) << " " << (vIdx+5) << " " << (vIdx+6) << " " << (vIdx+7) << "\n";
        out << "f " << vIdx << " " << (vIdx+1) << " " << (vIdx+5) << " " << (vIdx+4) << "\n";
        out << "f " << (vIdx+1) << " " << (vIdx+2) << " " << (vIdx+6) << " " << (vIdx+5) << "\n";
        out << "f " << (vIdx+2) << " " << (vIdx+3) << " " << (vIdx+7) << " " << (vIdx+6) << "\n";
        out << "f " << (vIdx+3) << " " << vIdx << " " << (vIdx+4) << " " << (vIdx+7) << "\n";
        vIdx += 8;
    }

    return true;
}

bool MCADExporter::exportGLTF3D(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene";
        return false;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Unable to open file for writing";
        return false;
    }

    struct MeshData {
        QString name;
        int materialIndex;
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<uint32_t> indices;
    };

    auto appendBox = [](MeshData& m, float x0, float y0, float z0, float x1, float y1, float z1) {
        auto addFace = [&](float nx, float ny, float nz,
                           float ax, float ay, float az,
                           float bx, float by, float bz,
                           float cx, float cy, float cz,
                           float dx, float dy, float dz) {
            uint32_t base = static_cast<uint32_t>(m.positions.size() / 3);
            const float pts[12] = {ax, ay, az, bx, by, bz, cx, cy, cz, dx, dy, dz};
            for (int i = 0; i < 4; ++i) {
                m.positions.push_back(pts[i * 3]);
                m.positions.push_back(pts[i * 3 + 1]);
                m.positions.push_back(pts[i * 3 + 2]);
                m.normals.push_back(nx);
                m.normals.push_back(ny);
                m.normals.push_back(nz);
            }
            m.indices.push_back(base);
            m.indices.push_back(base + 1);
            m.indices.push_back(base + 2);
            m.indices.push_back(base);
            m.indices.push_back(base + 2);
            m.indices.push_back(base + 3);
        };
        addFace( 0,  0,  1, x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1); // +Z
        addFace( 0,  0, -1, x1, y0, z0, x0, y0, z0, x0, y1, z0, x1, y1, z0); // -Z
        addFace( 0,  1,  0, x0, y1, z1, x1, y1, z1, x1, y1, z0, x0, y1, z0); // +Y
        addFace( 0, -1,  0, x0, y0, z0, x1, y0, z0, x1, y0, z1, x0, y0, z1); // -Y
        addFace( 1,  0,  0, x1, y0, z1, x1, y0, z0, x1, y1, z0, x1, y1, z1); // +X
        addFace(-1,  0,  0, x0, y0, z0, x0, y0, z1, x0, y1, z1, x0, y1, z0); // -X
    };

    const QRectF bb = computeBoardBounds(scene);
    const float boardThick = static_cast<float>(stackupBoardThicknessMm());

    std::vector<MeshData> meshes;
    MeshData boardMesh{"Board_Substrate", 0, {}, {}, {}};
    if (!bb.isEmpty()) {
        appendBox(boardMesh,
                  static_cast<float>(bb.left()), static_cast<float>(-bb.bottom()), -boardThick * 0.5f,
                  static_cast<float>(bb.right()), static_cast<float>(-bb.top()), boardThick * 0.5f);
    } else {
        appendBox(boardMesh, -10.0f, -10.0f, -boardThick * 0.5f, 10.0f, 10.0f, boardThick * 0.5f);
    }
    meshes.push_back(std::move(boardMesh));

    MeshData compsMesh{"Components", 1, {}, {}, {}};
    for (PCBItem* item : collect3DComponentItems(scene)) {
        QRectF r = item->sceneBoundingRect();
        if (r.isEmpty()) continue;
        float h = (item->height() > 0.0) ? static_cast<float>(item->height()) : 2.0f;
        const bool bottom = (item->layer() == PCBLayerManager::BottomCopper);
        const float z0 = bottom ? (-boardThick * 0.5f - h) : (boardThick * 0.5f);
        const float z1 = bottom ? (-boardThick * 0.5f) : (boardThick * 0.5f + h);
        appendBox(compsMesh,
                  static_cast<float>(r.left()), static_cast<float>(-r.bottom()), z0,
                  static_cast<float>(r.right()), static_cast<float>(-r.top()), z1);
    }
    if (!compsMesh.positions.empty()) {
        meshes.push_back(std::move(compsMesh));
    }

    QByteArray bin;
    QJsonArray bufferViews;
    QJsonArray accessors;
    QJsonArray gltfMeshes;
    QJsonArray nodes;
    QJsonArray rootChildren;

    auto appendBytes = [&](const void* data, int byteLen, int target) -> int {
        while (bin.size() % 4 != 0) bin.append('\0');
        int offset = bin.size();
        bin.append(reinterpret_cast<const char*>(data), byteLen);
        QJsonObject bv;
        bv["buffer"] = 0;
        bv["byteOffset"] = offset;
        bv["byteLength"] = byteLen;
        bv["target"] = target;
        int idx = bufferViews.size();
        bufferViews.append(bv);
        return idx;
    };

    for (size_t mi = 0; mi < meshes.size(); ++mi) {
        const MeshData& m = meshes[mi];
        int posBv = appendBytes(m.positions.data(), static_cast<int>(m.positions.size() * sizeof(float)), 34962);
        int nrmBv = appendBytes(m.normals.data(), static_cast<int>(m.normals.size() * sizeof(float)), 34962);
        int idxBv = appendBytes(m.indices.data(), static_cast<int>(m.indices.size() * sizeof(uint32_t)), 34963);

        float minP[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        float maxP[3] = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
        for (size_t i = 0; i < m.positions.size(); i += 3) {
            for (int k = 0; k < 3; ++k) {
                minP[k] = std::min(minP[k], m.positions[i + k]);
                maxP[k] = std::max(maxP[k], m.positions[i + k]);
            }
        }

        int posAcc = accessors.size();
        accessors.append(QJsonObject{
            {"bufferView", posBv}, {"componentType", 5126},
            {"count", static_cast<int>(m.positions.size() / 3)}, {"type", "VEC3"},
            {"min", QJsonArray{minP[0], minP[1], minP[2]}},
            {"max", QJsonArray{maxP[0], maxP[1], maxP[2]}}
        });
        int nrmAcc = accessors.size();
        accessors.append(QJsonObject{
            {"bufferView", nrmBv}, {"componentType", 5126},
            {"count", static_cast<int>(m.normals.size() / 3)}, {"type", "VEC3"}
        });
        int idxAcc = accessors.size();
        accessors.append(QJsonObject{
            {"bufferView", idxBv}, {"componentType", 5125},
            {"count", static_cast<int>(m.indices.size())}, {"type", "SCALAR"}
        });

        QJsonObject prim;
        prim["attributes"] = QJsonObject{{"POSITION", posAcc}, {"NORMAL", nrmAcc}};
        prim["indices"] = idxAcc;
        prim["material"] = m.materialIndex;

        int meshIdx = gltfMeshes.size();
        gltfMeshes.append(QJsonObject{{"name", m.name}, {"primitives", QJsonArray{prim}}});

        int nodeIdx = nodes.size() + 1; // node 0 is PCB_Assembly root
        rootChildren.append(nodeIdx);
        nodes.append(QJsonObject{{"name", m.name}, {"mesh", meshIdx}});
    }

    QJsonArray allNodes;
    allNodes.append(QJsonObject{{"name", "PCB_Assembly"}, {"children", rootChildren}});
    for (const QJsonValue& n : nodes) allNodes.append(n);

    QJsonArray materials;
    materials.append(QJsonObject{
        {"name", "FR4_Green"},
        {"pbrMetallicRoughness", QJsonObject{
            {"baseColorFactor", QJsonArray{0.06, 0.28, 0.12, 1.0}},
            {"metallicFactor", 0.05}, {"roughnessFactor", 0.6}
        }}
    });
    materials.append(QJsonObject{
        {"name", "Component_Body"},
        {"pbrMetallicRoughness", QJsonObject{
            {"baseColorFactor", QJsonArray{0.18, 0.18, 0.22, 1.0}},
            {"metallicFactor", 0.1}, {"roughnessFactor", 0.5}
        }}
    });

    QJsonObject bufferObj;
    bufferObj["byteLength"] = bin.size();
    bufferObj["uri"] = QString("data:application/octet-stream;base64,") + QString::fromLatin1(bin.toBase64());

    QJsonObject root;
    root["asset"] = QJsonObject{{"version", "2.0"}, {"generator", "Viora EDA 3D GLTF Exporter"}};
    root["scene"] = 0;
    root["scenes"] = QJsonArray{QJsonObject{{"nodes", QJsonArray{0}}}};
    root["nodes"] = allNodes;
    root["meshes"] = gltfMeshes;
    root["materials"] = materials;
    root["buffers"] = QJsonArray{bufferObj};
    root["bufferViews"] = bufferViews;
    root["accessors"] = accessors;

    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}
