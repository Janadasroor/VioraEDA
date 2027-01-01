/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "kicad_pcb_exporter.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../items/pad_item.h"
#include "../items/component_item.h"
#include "../items/copper_pour_item.h"
#include "../items/shape_item.h"
#include "../layers/pcb_layer.h"

#include <QSaveFile>
#include <QTextStream>
#include <QMap>
#include <QSet>
#include <QtMath>
#include <algorithm>

namespace {

QString formatKiCadLayer(int layerId) {
    if (layerId == PCBLayerManager::TopCopper) return "F.Cu";
    if (layerId == PCBLayerManager::BottomCopper) return "B.Cu";
    if (layerId == PCBLayerManager::TopSilkscreen) return "F.SilkS";
    if (layerId == PCBLayerManager::BottomSilkscreen) return "B.SilkS";
    if (layerId == PCBLayerManager::TopSoldermask) return "F.Mask";
    if (layerId == PCBLayerManager::BottomSoldermask) return "B.Mask";
    if (layerId == PCBLayerManager::TopPaste) return "F.Paste";
    if (layerId == PCBLayerManager::BottomPaste) return "B.Paste";
    if (layerId == PCBLayerManager::TopCourtyard) return "F.CrtYd";
    if (layerId == PCBLayerManager::BottomCourtyard) return "B.CrtYd";
    if (layerId == PCBLayerManager::TopFabrication) return "F.Fab";
    if (layerId == PCBLayerManager::BottomFabrication) return "B.Fab";
    if (layerId == PCBLayerManager::EdgeCuts) return "Edge.Cuts";
    if (layerId == PCBLayerManager::UserDrawings) return "Dwgs.User";
    if (layerId == PCBLayerManager::UserComments) return "Cmts.User";
    if (layerId == PCBLayerManager::UserEco1) return "Eco1.User";
    if (layerId == PCBLayerManager::UserEco2) return "Eco2.User";
    if (layerId == PCBLayerManager::Margin) return "Margin";
    if (layerId == PCBLayerManager::Mechanical1) return "User.1";
    if (layerId == PCBLayerManager::Mechanical2) return "User.2";
    if (layerId == PCBLayerManager::Mechanical3) return "User.3";
    if (layerId == PCBLayerManager::Mechanical4) return "User.4";

    // Inner copper layers (VioraEDA assigns In1.Cu..In30.Cu to 101..130)
    if (layerId >= 101 && layerId <= 130) {
        return QString("In%1.Cu").arg(layerId - 100);
    }

    return "Dwgs.User";
}

bool isCopperLayerId(int layerId) {
    return layerId == PCBLayerManager::TopCopper ||
           layerId == PCBLayerManager::BottomCopper ||
           (layerId >= 101 && layerId <= 130);
}

QString formatKiCadPadShape(const QString& shape) {
    const QString s = shape.trimmed().toLower();
    if (s == "round" || s == "circle") return "circle";
    if (s == "oblong" || s == "oval") return "oval";
    if (s == "roundrect" || s == "roundedrect") return "roundrect";
    return "rect";
}

QString escapeKiCadStr(QString s) {
    s.replace('\\', "\\\\");
    s.replace('"', "\\\"");
    return s;
}

} // namespace

KiCadPCBExporter::ExportStats KiCadPCBExporter::exportKiCadPCB(const QString& filePath, QGraphicsScene* scene) {
    ExportStats stats;
    if (!scene) {
        stats.error = "Invalid empty QGraphicsScene pointer";
        return stats;
    }

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        stats.error = "Could not open output file for writing: " + filePath;
        return stats;
    }

    QTextStream out(&file);

    // 1. Build Net Map
    QMap<QString, int> netMap;
    netMap[""] = 0; // Unconnected net ID = 0
    int nextNetId = 1;

    for (QGraphicsItem* item : scene->items()) {
        QString netName;
        if (auto* pi = dynamic_cast<PCBItem*>(item)) {
            netName = pi->netName().trimmed();
        }
        if (!netName.isEmpty() && !netMap.contains(netName)) {
            netMap[netName] = nextNetId++;
        }
    }
    stats.netsCount = netMap.size();

    // 2. KiCad 8 File Header
    out << "(kicad_pcb (version 20240108) (generator \"VioSpice EDA Exporter\")\n";

    // General & Setup
    const auto boardStackup = PCBLayerManager::instance().stackup();
    const double boardThickness = (boardStackup.finishThickness > 0.1) ? boardStackup.finishThickness : 1.6;
    out << "  (general\n";
    out << QString("    (thickness %1)\n").arg(boardThickness, 0, 'f', 3);
    out << "  )\n";

    out << "  (paper \"A4\")\n";

    // Collect active inner copper layer indices (1..30) from stackup and scene items
    QSet<int> innerCopperIndices;
    const int stackCopper = PCBLayerManager::instance().copperLayerCount();
    for (int idx = 1; idx <= stackCopper - 2 && idx <= 30; ++idx) {
        innerCopperIndices.insert(idx);
    }
    for (QGraphicsItem* item : scene->items()) {
        if (auto* pi = dynamic_cast<PCBItem*>(item)) {
            if (pi->layer() >= 101 && pi->layer() <= 130) {
                innerCopperIndices.insert(pi->layer() - 100);
            }
        }
        if (auto* via = dynamic_cast<ViaItem*>(item)) {
            if (via->startLayer() >= 101 && via->startLayer() <= 130) {
                innerCopperIndices.insert(via->startLayer() - 100);
            }
            if (via->endLayer() >= 101 && via->endLayer() <= 130) {
                innerCopperIndices.insert(via->endLayer() - 100);
            }
        }
    }
    QList<int> sortedInner = innerCopperIndices.values();
    std::sort(sortedInner.begin(), sortedInner.end());

    // Layers definition
    out << "  (layers\n";
    out << "    (0 \"F.Cu\" signal)\n";
    for (int idx : sortedInner) {
        out << QString("    (%1 \"In%1.Cu\" signal)\n").arg(idx);
    }
    out << "    (31 \"B.Cu\" signal)\n";
    out << "    (34 \"B.Paste\" user)\n";
    out << "    (35 \"F.Paste\" user)\n";
    out << "    (36 \"B.SilkS\" user \"B.Silkscreen\")\n";
    out << "    (37 \"F.SilkS\" user \"F.Silkscreen\")\n";
    out << "    (38 \"B.Mask\" user \"B.Mask\")\n";
    out << "    (39 \"F.Mask\" user \"F.Mask\")\n";
    out << "    (40 \"Dwgs.User\" user \"User.Drawings\")\n";
    out << "    (41 \"Cmts.User\" user \"User.Comments\")\n";
    out << "    (44 \"Edge.Cuts\" user)\n";
    out << "    (46 \"B.CrtYd\" user \"B.Courtyard\")\n";
    out << "    (47 \"F.CrtYd\" user \"F.Courtyard\")\n";
    out << "    (42 \"Eco1.User\" user \"User.Eco1\")\n";
    out << "    (43 \"Eco2.User\" user \"User.Eco2\")\n";
    out << "    (45 \"Margin\" user)\n";
    out << "    (48 \"B.Fab\" user)\n";
    out << "    (49 \"F.Fab\" user)\n";
    out << "    (50 \"User.1\" user \"Mech.1\")\n";
    out << "    (51 \"User.2\" user \"Mech.2\")\n";
    out << "    (52 \"User.3\" user \"Mech.3\")\n";
    out << "    (53 \"User.4\" user \"Mech.4\")\n";
    out << "  )\n\n";

    // Setup defaults
    out << "  (setup\n";
    out << "    (pad_to_mask_clearance 0.05)\n";
    out << "    (solder_mask_min_width 0.1)\n";
    out << "  )\n\n";

    // 3. Write Nets
    for (auto it = netMap.begin(); it != netMap.end(); ++it) {
        out << QString("  (net %1 \"%2\")\n").arg(it.value()).arg(escapeKiCadStr(it.key()));
    }
    out << "\n";

    // Collect all pads owned by component footprints to prevent treating them as standalone pads
    QSet<PadItem*> componentPads;
    for (QGraphicsItem* item : scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            for (QGraphicsItem* child : comp->childItems()) {
                if (auto* pad = dynamic_cast<PadItem*>(child)) {
                    componentPads.insert(pad);
                }
            }
        }
    }

    // 4. Export Footprints & Components
    for (QGraphicsItem* item : scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            stats.footprintsCount++;
            QPointF pos = comp->scenePos();
            // Qt QGraphicsItem::rotation() is CW; KiCad .kicad_pcb rotation is CCW
            double kiCadCompRot = -comp->rotation();
            QString layerStr = formatKiCadLayer(comp->layer());
            QString refDes = comp->name().isEmpty() ? "U?" : comp->name();
            QString fpName = comp->componentType().isEmpty() ? "Component" : comp->componentType();

            out << QString("  (footprint \"VioSpice:%1\" (layer \"%2\") (at %3 %4 %5)\n")
                       .arg(escapeKiCadStr(fpName))
                       .arg(layerStr)
                       .arg(pos.x(), 0, 'f', 4)
                       .arg(pos.y(), 0, 'f', 4)
                       .arg(kiCadCompRot, 0, 'f', 1);

            const QString sidePrefix = (layerStr == "B.Cu") ? QStringLiteral("B") : QStringLiteral("F");
            out << QString("    (property \"Reference\" \"%1\" (at 0 -2.5 0) (layer \"%2.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n")
                       .arg(escapeKiCadStr(refDes))
                       .arg(sidePrefix);
            out << QString("    (property \"Value\" \"%1\" (at 0 2.5 0) (layer \"%2.Fab\") (effects (font (size 1 1) (thickness 0.15))))\n")
                       .arg(escapeKiCadStr(comp->value()))
                       .arg(sidePrefix);

            // Export Pads inside component
            for (QGraphicsItem* child : comp->childItems()) {
                if (auto* pad = dynamic_cast<PadItem*>(child)) {
                    QPointF padPos = pad->pos();
                    QSizeF padSize = pad->size();
                    int netId = netMap.value(pad->netName().trimmed(), 0);
                    QString padNetName = pad->netName().trimmed();

                    QString padNum = (pad->model() && !pad->model()->number().isEmpty()) ? pad->model()->number() : "1";
                    QString padTypeStr = (pad->drillSize() > 0.001) ? "thru_hole" : "smd";
                    QString padShapeStr = formatKiCadPadShape(pad->padShape());
                    const double kiCadPadAbsRot = -(comp->rotation() + pad->rotation());

                    out << QString("    (pad \"%1\" %2 %3 (at %4 %5 %6) (size %7 %8)\n")
                               .arg(escapeKiCadStr(padNum))
                               .arg(padTypeStr)
                               .arg(padShapeStr)
                               .arg(padPos.x(), 0, 'f', 4)
                               .arg(padPos.y(), 0, 'f', 4)
                               .arg(kiCadPadAbsRot, 0, 'f', 1)
                               .arg(padSize.width(), 0, 'f', 4)
                               .arg(padSize.height(), 0, 'f', 4);

                    if (padShapeStr == "roundrect") {
                        out << "      (roundrect_rratio 0.25)\n";
                    }

                    if (padTypeStr == "thru_hole") {
                        out << QString("      (drill %1)\n").arg(pad->drillSize(), 0, 'f', 4);
                        out << "      (layers \"*.Cu\" \"*.Mask\")\n";
                    } else {
                        out << QString("      (layers \"%1\" \"%2.Mask\")\n")
                                   .arg(layerStr)
                                   .arg(sidePrefix);
                    }

                    if (netId > 0) {
                        out << QString("      (net %1 \"%2\")\n").arg(netId).arg(escapeKiCadStr(padNetName));
                    }
                    out << "    )\n";
                }
            }
            out << "  )\n\n";
        }
    }

    // 5. Export Standalone Pads (if any)
    for (QGraphicsItem* item : scene->items()) {
        if (auto* pad = dynamic_cast<PadItem*>(item)) {
            if (pad->parentItem() == nullptr && !componentPads.contains(pad)) {
                stats.footprintsCount++;
                QPointF pos = pad->scenePos();
                QSizeF padSize = pad->size();
                int netId = netMap.value(pad->netName().trimmed(), 0);
                QString padNum = (pad->model() && !pad->model()->number().isEmpty()) ? pad->model()->number() : "1";

                const QString padLayerStr = formatKiCadLayer(pad->layer());
                const QString padShapeStr = formatKiCadPadShape(pad->padShape());
                const double kiCadPadRot = -pad->rotation();

                out << QString("  (footprint \"VioSpice:Pad\" (layer \"%1\") (at %2 %3)\n")
                           .arg(padLayerStr)
                           .arg(pos.x(), 0, 'f', 4)
                           .arg(pos.y(), 0, 'f', 4);

                out << QString("    (pad \"%1\" %2 %3 (at 0 0 %4) (size %5 %6)\n")
                           .arg(escapeKiCadStr(padNum))
                           .arg(pad->drillSize() > 0.001 ? "thru_hole" : "smd")
                           .arg(padShapeStr)
                           .arg(kiCadPadRot, 0, 'f', 1)
                           .arg(padSize.width(), 0, 'f', 4)
                           .arg(padSize.height(), 0, 'f', 4);

                if (padShapeStr == "roundrect") {
                    out << "      (roundrect_rratio 0.25)\n";
                }

                if (pad->drillSize() > 0.001) {
                    out << QString("      (drill %1)\n").arg(pad->drillSize(), 0, 'f', 4);
                    out << "      (layers \"*.Cu\" \"*.Mask\")\n";
                } else {
                    const QString padSidePrefix = (padLayerStr == "B.Cu") ? QStringLiteral("B") : QStringLiteral("F");
                    out << QString("      (layers \"%1\" \"%2.Mask\")\n")
                               .arg(padLayerStr)
                               .arg(padSidePrefix);
                }

                if (netId > 0) {
                    out << QString("      (net %1 \"%2\")\n").arg(netId).arg(escapeKiCadStr(pad->netName().trimmed()));
                }
                out << "    )\n  )\n\n";
            }
        }
    }

    // 6. Export Traces (copper -> segment blocks; non-copper Edge.Cuts/silk -> gr_line blocks)
    for (QGraphicsItem* item : scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            QPointF p1 = trace->mapToScene(trace->startPoint());
            QPointF p2 = trace->mapToScene(trace->endPoint());
            const QString layerStr = formatKiCadLayer(trace->layer());

            if (isCopperLayerId(trace->layer())) {
                stats.tracesCount++;
                int netId = netMap.value(trace->netName().trimmed(), 0);
                out << QString("  (segment (start %1 %2) (end %3 %4) (width %5) (layer \"%6\") (net %7))\n")
                           .arg(p1.x(), 0, 'f', 4)
                           .arg(p1.y(), 0, 'f', 4)
                           .arg(p2.x(), 0, 'f', 4)
                           .arg(p2.y(), 0, 'f', 4)
                           .arg(trace->width(), 0, 'f', 4)
                           .arg(layerStr)
                           .arg(netId);
            } else {
                out << QString("  (gr_line (start %1 %2) (end %3 %4) (stroke (width %5) (type solid)) (layer \"%6\"))\n")
                           .arg(p1.x(), 0, 'f', 4)
                           .arg(p1.y(), 0, 'f', 4)
                           .arg(p2.x(), 0, 'f', 4)
                           .arg(p2.y(), 0, 'f', 4)
                           .arg(trace->width(), 0, 'f', 4)
                           .arg(layerStr);
            }
        }
    }
    out << "\n";

    // 7. Export Vias (via blocks)
    for (QGraphicsItem* item : scene->items()) {
        if (auto* via = dynamic_cast<ViaItem*>(item)) {
            stats.viasCount++;
            QPointF pos = via->scenePos();
            int netId = netMap.value(via->netName().trimmed(), 0);
            QString startL = formatKiCadLayer(via->startLayer());
            QString endL = formatKiCadLayer(via->endLayer());

            out << QString("  (via (at %1 %2) (size %3) (drill %4) (layers \"%5\" \"%6\") (net %7))\n")
                       .arg(pos.x(), 0, 'f', 4)
                       .arg(pos.y(), 0, 'f', 4)
                       .arg(via->diameter(), 0, 'f', 4)
                       .arg(via->drillSize(), 0, 'f', 4)
                       .arg(startL)
                       .arg(endL)
                       .arg(netId);
        }
    }
    out << "\n";

    // 8. Export Copper Pours (zone blocks)
    for (QGraphicsItem* item : scene->items()) {
        if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            stats.zonesCount++;
            int netId = netMap.value(pour->netName().trimmed(), 0);

            const QString zoneLayer = formatKiCadLayer(pour->layer());
            out << QString("  (zone (net %1) (net_name \"%2\") (layer \"%3\") (hatch edge 0.5)\n")
                       .arg(netId)
                       .arg(escapeKiCadStr(pour->netName().trimmed()))
                       .arg(zoneLayer);

            const double pourClr = pour->clearance() > 0.01 ? pour->clearance() : 0.3;
            const double pourMinW = pour->minWidth() > 0.01 ? pour->minWidth() : 0.25;
            out << QString("    (connect_pads (clearance %1))\n").arg(pourClr, 0, 'f', 4);
            out << QString("    (min_thickness %1)\n").arg(pourMinW, 0, 'f', 4);

            QPolygonF poly = pour->polygon();
            QString ptsBlock;
            QTextStream ptsOut(&ptsBlock);
            for (int i = 0; i < poly.size(); ++i) {
                QPointF pt = pour->mapToScene(poly[i]);
                ptsOut << QString("        (xy %1 %2)\n")
                           .arg(pt.x(), 0, 'f', 4)
                           .arg(pt.y(), 0, 'f', 4);
            }

            out << "    (polygon\n      (pts\n" << ptsBlock << "      )\n    )\n";
            if (pour->filled()) {
                out << QString("    (filled_polygon\n      (layer \"%1\")\n      (pts\n").arg(zoneLayer)
                    << ptsBlock << "      )\n    )\n";
            }
            out << "  )\n\n";
        }
    }

    // 9. Export Graphic Shapes (Edge.Cuts, Mechanical1..4, Silkscreen, User layers)
    for (QGraphicsItem* item : scene->items()) {
        if (auto* shape = dynamic_cast<PCBShapeItem*>(item)) {
            const QString layerStr = formatKiCadLayer(shape->layer());
            const double sw = std::max(0.05, shape->strokeWidth());
            const QPainterPath mapped = shape->sceneTransform().map(shape->shape());
            const QList<QPolygonF> polys = mapped.toSubpathPolygons();
            for (const QPolygonF& poly : polys) {
                if (poly.size() < 2) continue;
                out << "  (gr_poly (pts";
                for (const QPointF& pt : poly) {
                    out << QString(" (xy %1 %2)").arg(pt.x(), 0, 'f', 4).arg(pt.y(), 0, 'f', 4);
                }
                out << QString(") (stroke (width %1) (type solid)) (fill none) (layer \"%2\"))\n")
                           .arg(sw, 0, 'f', 4)
                           .arg(layerStr);
            }
        }
    }

    // Close Root (kicad_pcb)
    out << ")\n";

    out.flush();
    if (!file.commit()) {
        stats.error = "Failed to commit KiCad PCB file: " + file.errorString();
        return stats;
    }
    stats.success = true;
    return stats;
}
