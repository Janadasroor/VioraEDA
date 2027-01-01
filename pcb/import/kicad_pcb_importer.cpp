/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "kicad_pcb_importer.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../items/pad_item.h"
#include "../items/component_item.h"
#include "../items/copper_pour_item.h"
#include "../layers/pcb_layer.h"
#include "../../footprints/models/footprint_definition.h"
#include "../../footprints/footprint_library.h"

#include <QFile>
#include <QTextStream>
#include <QGraphicsTextItem>
#include <QRegularExpression>
#include <QDebug>
#include <QtMath>
#include <cmath>

namespace {

struct SExp {
    QString name;
    QString value;
    QStringList values;
    QList<SExp> children;

    const SExp* child(const QString& tag) const {
        for (const auto& c : children) {
            if (c.name.compare(tag, Qt::CaseInsensitive) == 0) return &c;
        }
        return nullptr;
    }

    SExp* child(const QString& tag) {
        for (auto& c : children) {
            if (c.name.compare(tag, Qt::CaseInsensitive) == 0) return &c;
        }
        return nullptr;
    }

    QString childValue(const QString& tag) const {
        for (const auto& c : children) {
            if (c.name.compare(tag, Qt::CaseInsensitive) == 0) return c.value;
        }
        return QString();
    }
};

constexpr int kMaxSExpDepth = 128;

SExp parseSExpTokens(const QStringList& tokens, int& idx, int depth = 0) {
    SExp node;
    if (idx >= tokens.size() || depth > kMaxSExpDepth) return node;

    if (tokens[idx] == "(") {
        idx++; // skip '('
        if (idx < tokens.size() && tokens[idx] != ")") {
            node.name = tokens[idx++];
        }
        while (idx < tokens.size() && tokens[idx] != ")") {
            if (tokens[idx] == "(") {
                node.children.append(parseSExpTokens(tokens, idx, depth + 1));
            } else {
                QString tok = tokens[idx++];
                if (tok.size() >= 2 && tok.startsWith('"') && tok.endsWith('"')) {
                    tok = tok.mid(1, tok.size() - 2);
                    tok.replace("\\\"", "\"");
                    tok.replace("\\\\", "\\");
                } else {
                    tok.remove('"');
                }
                node.values.append(tok);
                if (node.value.isEmpty()) node.value = tok;
                else node.value += " " + tok;
            }
        }
        if (idx < tokens.size() && tokens[idx] == ")") idx++;
    }
    return node;
}

SExp parseSExpression(const QString& content) {
    QStringList tokens;
    QString curToken;
    bool inQuotes = false;

    for (int i = 0; i < content.length(); ++i) {
        QChar ch = content[i];
        if (inQuotes && ch == '\\' && i + 1 < content.length()) {
            curToken += ch;
            curToken += content[++i];
        } else if (ch == '"') {
            inQuotes = !inQuotes;
            curToken += ch;
        } else if (inQuotes) {
            curToken += ch;
        } else if (ch == '(' || ch == ')') {
            if (!curToken.trimmed().isEmpty()) {
                tokens.append(curToken.trimmed());
                curToken.clear();
            }
            tokens.append(QString(ch));
        } else if (ch.isSpace()) {
            if (!curToken.trimmed().isEmpty()) {
                tokens.append(curToken.trimmed());
                curToken.clear();
            }
        } else {
            curToken += ch;
        }
    }
    if (!curToken.trimmed().isEmpty()) {
        tokens.append(curToken.trimmed());
    }

    int idx = 0;
    return parseSExpTokens(tokens, idx);
}

int mapKiCadLayer(const QString& layerName) {
    QString l = layerName.trimmed().remove('"');
    if (l == "F.Cu" || l == "0") return PCBLayerManager::TopCopper;
    if (l == "B.Cu" || l == "31" || l == "2") return PCBLayerManager::BottomCopper;
    if (l == "Edge.Cuts" || l == "44" || l == "25") return PCBLayerManager::EdgeCuts;
    if (l == "F.SilkS" || l == "F.Silkscreen" || l == "37" || l == "5") return PCBLayerManager::TopSilkscreen;
    if (l == "B.SilkS" || l == "B.Silkscreen" || l == "36" || l == "7") return PCBLayerManager::BottomSilkscreen;
    if (l == "F.Mask" || l == "39" || l == "1") return PCBLayerManager::TopSoldermask;
    if (l == "B.Mask" || l == "38" || l == "3") return PCBLayerManager::BottomSoldermask;
    if (l == "F.Paste" || l == "35") return PCBLayerManager::TopPaste;
    if (l == "B.Paste" || l == "34") return PCBLayerManager::BottomPaste;
    if (l == "F.Adhes" || l == "F.Adhesive") return PCBLayerManager::TopAdhesive;
    if (l == "B.Adhes" || l == "B.Adhesive") return PCBLayerManager::BottomAdhesive;
    if (l == "F.CrtYd" || l == "F.Courtyard") return PCBLayerManager::TopCourtyard;
    if (l == "B.CrtYd" || l == "B.Courtyard") return PCBLayerManager::BottomCourtyard;
    if (l == "F.Fab") return PCBLayerManager::TopFabrication;
    if (l == "B.Fab") return PCBLayerManager::BottomFabrication;
    if (l == "Dwgs.User" || l == "User.Drawings") return PCBLayerManager::UserDrawings;
    if (l == "Cmts.User" || l == "User.Comments") return PCBLayerManager::UserComments;
    if (l == "Eco1.User" || l == "User.Eco1") return PCBLayerManager::UserEco1;
    if (l == "Eco2.User" || l == "User.Eco2") return PCBLayerManager::UserEco2;
    if (l == "User.1" || l == "Mech.1" || l == "Mechanical1" || l == "Mechanical 1" || l == "50") return PCBLayerManager::Mechanical1;
    if (l == "User.2" || l == "Mech.2" || l == "Mechanical2" || l == "Mechanical 2" || l == "51") return PCBLayerManager::Mechanical2;
    if (l == "User.3" || l == "Mech.3" || l == "Mechanical3" || l == "Mechanical 3" || l == "52") return PCBLayerManager::Mechanical3;
    if (l == "User.4" || l == "Mech.4" || l == "Mechanical4" || l == "Mechanical 4" || l == "53") return PCBLayerManager::Mechanical4;
    if (l == "Margin") return PCBLayerManager::Margin;
    if (l.startsWith("User.", Qt::CaseInsensitive)) {
        bool ok = false;
        int u = l.mid(5).toInt(&ok);
        if (ok && u >= 1 && u <= 9) return PCBLayerManager::User1 + (u - 1);
        return PCBLayerManager::UserDrawings;
    }

    // Inner copper layers e.g. "In1.Cu" -> 101, "In2.Cu" -> 102, ..., "In30.Cu" -> 130
    if (l.startsWith("In", Qt::CaseInsensitive)) {
        int idxDot = l.indexOf('.');
        QString numStr = (idxDot != -1) ? l.mid(2, idxDot - 2) : l.mid(2);
        bool ok;
        int n = numStr.toInt(&ok);
        if (ok && n >= 1 && n <= 30) {
            const int neededCopper = n + 2;
            if (PCBLayerManager::instance().copperLayerCount() < neededCopper) {
                PCBLayerManager::instance().setCopperLayerCount(neededCopper);
            }
            return 100 + n;
        }
    }

    // KiCad numeric inner copper IDs 1..30 -> 101..130
    bool isInt;
    int layerInt = l.toInt(&isInt);
    if (isInt) {
        if (layerInt >= 1 && layerInt <= 30) {
            const int neededCopper = layerInt + 2;
            if (PCBLayerManager::instance().copperLayerCount() < neededCopper) {
                PCBLayerManager::instance().setCopperLayerCount(neededCopper);
            }
            return 100 + layerInt;
        }
    }

    // Never leak unknown/mechanical layers onto TopCopper
    return PCBLayerManager::UserDrawings;
}

QString resolveKiCadNet(const SExp* netNode, const QMap<int, QString>& netMap) {
    if (!netNode) return QString();
    if (!netNode->values.isEmpty()) {
        bool ok = false;
        int netId = netNode->values[0].toInt(&ok);
        if (ok) {
            QString mapped = netMap.value(netId, QString());
            if (!mapped.isEmpty()) return mapped;
        }
        if (netNode->values.size() >= 2) {
            return netNode->values[1];
        }
    }
    return QString();
}

void scaleBoardTextItem(QGraphicsTextItem* textItem, const SExp* textNode, double defaultHeightMm = 1.2) {
    if (!textItem) return;
    double targetH = defaultHeightMm;
    if (textNode) {
        if (const SExp* effects = textNode->child("effects")) {
            if (const SExp* font = effects->child("font")) {
                if (const SExp* sz = font->child("size")) {
                    if (sz->values.size() >= 2) {
                        double h = sz->values[1].toDouble();
                        if (h > 0.1 && h < 20.0) targetH = h;
                    } else if (sz->values.size() == 1) {
                        double h = sz->values[0].toDouble();
                        if (h > 0.1 && h < 20.0) targetH = h;
                    }
                }
            }
        }
    }
    const QRectF br = textItem->boundingRect();
    if (br.height() > 0.0) {
        textItem->setScale(targetH / br.height());
    }
}

QList<QPointF> discretize3PointArc(QPointF start, QPointF mid, QPointF end, int numSegments = 12) {
    QList<QPointF> pts;
    double ax = start.x(), ay = start.y();
    double bx = mid.x(),   by = mid.y();
    double cx = end.x(),   cy = end.y();

    double d = 2 * (ax * (by - cy) + bx * (cy - ay) + cx * (ay - by));
    if (std::abs(d) < 1e-9) {
        pts.append(start);
        pts.append(end);
        return pts;
    }

    double ux = ((ax*ax + ay*ay)*(by - cy) + (bx*bx + by*by)*(cy - ay) + (cx*cx + cy*cy)*(ay - by)) / d;
    double uy = ((ax*ax + ay*ay)*(cx - bx) + (bx*bx + by*by)*(ax - cx) + (cx*cx + cy*cy)*(bx - ax)) / d;

    double aStart = std::atan2(start.y() - uy, start.x() - ux);
    double aMid   = std::atan2(mid.y() - uy,   mid.x() - ux);
    double aEnd   = std::atan2(end.y() - uy,   end.x() - ux);

    double dMid = std::remainder(aMid - aStart, 2 * M_PI);
    double dEnd = std::remainder(aEnd - aStart, 2 * M_PI);

    if ((dMid > 0 && dEnd < 0) || (dMid > 0 && dEnd > 0 && dMid > dEnd)) {
        if (dEnd < 0) dEnd += 2 * M_PI;
        else dEnd -= 2 * M_PI;
    } else if ((dMid < 0 && dEnd > 0) || (dMid < 0 && dEnd < 0 && dMid < dEnd)) {
        if (dEnd > 0) dEnd -= 2 * M_PI;
        else dEnd += 2 * M_PI;
    }

    double radius = std::hypot(start.x() - ux, start.y() - uy);

    for (int i = 0; i <= numSegments; ++i) {
        double t = static_cast<double>(i) / numSegments;
        double ang = aStart + t * dEnd;
        pts.append(QPointF(ux + radius * std::cos(ang), uy + radius * std::sin(ang)));
    }
    return pts;
}

} // namespace

KiCadPCBImporter::ImportStats KiCadPCBImporter::importKiCadPCB(const QString& filePath, QGraphicsScene* scene) {
    ImportStats stats;
    if (!scene) {
        stats.error = "Invalid QGraphicsScene";
        return stats;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        stats.error = "Could not open file: " + filePath;
        return stats;
    }

    QString content = QString::fromUtf8(file.readAll());
    file.close();

    SExp root = parseSExpression(content);
    if (root.name.compare("kicad_pcb", Qt::CaseInsensitive) != 0) {
        stats.error = "Invalid KiCad PCB file format (missing kicad_pcb header)";
        return stats;
    }

    QMap<int, QString> netMap;
    netMap[0] = "";

    // Parse Nets
    for (const auto& child : root.children) {
        if (child.name.compare("net", Qt::CaseInsensitive) == 0) {
            if (!child.values.isEmpty()) {
                int netId = child.values[0].toInt();
                QString netName = (child.values.size() >= 2) ? child.values[1] : QString();
                netMap[netId] = netName;
                stats.netsCount++;
            }
        }
    }

    // Parse Elements
    for (const auto& child : root.children) {
        // Traces (segment)
        if (child.name.compare("segment", Qt::CaseInsensitive) == 0) {
            const SExp* startNode = child.child("start");
            const SExp* endNode = child.child("end");
            const SExp* widthNode = child.child("width");
            const SExp* layerNode = child.child("layer");
            const SExp* netNode = child.child("net");

            if (startNode && endNode) {
                QStringList sPts = startNode->value.split(' ', Qt::SkipEmptyParts);
                QStringList ePts = endNode->value.split(' ', Qt::SkipEmptyParts);
                if (sPts.size() >= 2 && ePts.size() >= 2) {
                    QPointF start(sPts[0].toDouble(), sPts[1].toDouble());
                    QPointF end(ePts[0].toDouble(), ePts[1].toDouble());

                    TraceItem* trace = new TraceItem(start, end);
                    if (widthNode) trace->setWidth(widthNode->value.toDouble());
                    if (layerNode) trace->setLayer(mapKiCadLayer(layerNode->value));
                    if (netNode) trace->setNetName(resolveKiCadNet(netNode, netMap));

                    scene->addItem(trace);
                    stats.tracesCount++;
                }
            }
        }
        // Vias (via)
        else if (child.name.compare("via", Qt::CaseInsensitive) == 0) {
            const SExp* atNode = child.child("at");
            const SExp* sizeNode = child.child("size");
            const SExp* drillNode = child.child("drill");
            const SExp* netNode = child.child("net");
            const SExp* layersNode = child.child("layers");
            const SExp* typeNode = child.child("type");

            if (atNode) {
                QStringList atPts = atNode->value.split(' ', Qt::SkipEmptyParts);
                if (atPts.size() >= 2) {
                    QPointF pos(atPts[0].toDouble(), atPts[1].toDouble());
                    double dia = sizeNode ? sizeNode->value.toDouble() : 0.6;

                    ViaItem* via = new ViaItem(pos, dia);
                    if (drillNode) via->setDrillSize(drillNode->value.toDouble());
                    if (netNode) via->setNetName(resolveKiCadNet(netNode, netMap));

                    if (layersNode) {
                        QStringList lList = layersNode->value.split(' ', Qt::SkipEmptyParts);
                        if (lList.size() >= 2) {
                            via->setStartLayer(mapKiCadLayer(lList[0]));
                            via->setEndLayer(mapKiCadLayer(lList[1]));
                        } else if (lList.size() == 1) {
                            via->setStartLayer(mapKiCadLayer(lList[0]));
                        }
                    }

                    if (typeNode) {
                        QString tVal = typeNode->value.trimmed().toLower();
                        if (tVal.contains("micro")) via->setMicrovia(true);
                    }

                    scene->addItem(via);
                    stats.viasCount++;
                }
            }
        }
        // Arcs (arc)
        else if (child.name.compare("arc", Qt::CaseInsensitive) == 0 ||
                 child.name.compare("gr_arc", Qt::CaseInsensitive) == 0) {
            const SExp* startNode = child.child("start");
            const SExp* midNode = child.child("mid");
            const SExp* endNode = child.child("end");
            const SExp* widthNode = child.child("width");
            const SExp* layerNode = child.child("layer");
            const SExp* netNode = child.child("net");

            if (startNode && midNode && endNode) {
                QStringList sPts = startNode->value.split(' ', Qt::SkipEmptyParts);
                QStringList mPts = midNode->value.split(' ', Qt::SkipEmptyParts);
                QStringList ePts = endNode->value.split(' ', Qt::SkipEmptyParts);
                if (sPts.size() >= 2 && mPts.size() >= 2 && ePts.size() >= 2) {
                    QPointF pStart(sPts[0].toDouble(), sPts[1].toDouble());
                    QPointF pMid(mPts[0].toDouble(), mPts[1].toDouble());
                    QPointF pEnd(ePts[0].toDouble(), ePts[1].toDouble());

                    QList<QPointF> arcPts = discretize3PointArc(pStart, pMid, pEnd, 12);
                    double w = widthNode ? widthNode->value.toDouble() : 0.25;
                    int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::TopCopper;
                    QString net = resolveKiCadNet(netNode, netMap);

                    for (int i = 0; i < arcPts.size() - 1; ++i) {
                        TraceItem* t = new TraceItem(arcPts[i], arcPts[i + 1]);
                        t->setWidth(w);
                        t->setLayer(lay);
                        t->setNetName(net);
                        scene->addItem(t);
                        stats.tracesCount++;
                    }
                }
            }
        }
        // Board Outline / Graphics Lines (gr_line)
        else if (child.name.compare("gr_line", Qt::CaseInsensitive) == 0) {
            const SExp* startNode = child.child("start");
            const SExp* endNode = child.child("end");
            const SExp* layerNode = child.child("layer");

            if (startNode && endNode) {
                QStringList sPts = startNode->value.split(' ', Qt::SkipEmptyParts);
                QStringList ePts = endNode->value.split(' ', Qt::SkipEmptyParts);
                if (sPts.size() >= 2 && ePts.size() >= 2) {
                    QPointF start(sPts[0].toDouble(), sPts[1].toDouble());
                    QPointF end(ePts[0].toDouble(), ePts[1].toDouble());

                    double w = 0.2;
                    const SExp* widthNode = child.child("width");
                    if (widthNode) w = widthNode->value.toDouble();
                    else {
                        const SExp* strokeNode = child.child("stroke");
                        if (strokeNode) {
                            const SExp* sw = strokeNode->child("width");
                            if (sw) w = sw->value.toDouble();
                        }
                    }

                    TraceItem* edge = new TraceItem(start, end);
                    edge->setWidth(w);
                    edge->setLayer(layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::EdgeCuts);

                    scene->addItem(edge);
                    if (edge->layer() == PCBLayerManager::EdgeCuts) stats.edgeCutsCount++;
                }
            }
        }
        // Board Outline Rect (gr_rect)
        else if (child.name.compare("gr_rect", Qt::CaseInsensitive) == 0) {
            const SExp* startNode = child.child("start");
            const SExp* endNode = child.child("end");
            const SExp* layerNode = child.child("layer");

            if (startNode && endNode) {
                QStringList sPts = startNode->value.split(' ', Qt::SkipEmptyParts);
                QStringList ePts = endNode->value.split(' ', Qt::SkipEmptyParts);
                if (sPts.size() >= 2 && ePts.size() >= 2) {
                    double x1 = sPts[0].toDouble(), y1 = sPts[1].toDouble();
                    double x2 = ePts[0].toDouble(), y2 = ePts[1].toDouble();

                    double w = 0.2;
                    const SExp* widthNode = child.child("width");
                    if (widthNode) w = widthNode->value.toDouble();
                    else {
                        const SExp* strokeNode = child.child("stroke");
                        if (strokeNode) {
                            const SExp* sw = strokeNode->child("width");
                            if (sw) w = sw->value.toDouble();
                        }
                    }

                    int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::EdgeCuts;

                    QPointF p1(x1, y1), p2(x2, y1), p3(x2, y2), p4(x1, y2);
                    QList<QPair<QPointF, QPointF>> edges = {{p1, p2}, {p2, p3}, {p3, p4}, {p4, p1}};

                    for (const auto& edge : edges) {
                        TraceItem* t = new TraceItem(edge.first, edge.second);
                        t->setWidth(w);
                        t->setLayer(lay);
                        scene->addItem(t);
                        if (lay == PCBLayerManager::EdgeCuts) stats.edgeCutsCount++;
                    }
                }
            }
        }
        // Copper Zones / Pours (zone)
        else if (child.name.compare("zone", Qt::CaseInsensitive) == 0) {
            const SExp* layerNode = child.child("layer");
            const SExp* netNameNode = child.child("net_name");
            const SExp* netNode = child.child("net");

            QString zoneNet;
            if (netNameNode && !netNameNode->values.isEmpty() && !netNameNode->values[0].isEmpty()) {
                zoneNet = netNameNode->values[0];
            } else {
                zoneNet = resolveKiCadNet(netNode, netMap);
            }

            QList<const SExp*> polyNodes;
            for (const auto& sub : child.children) {
                if (sub.name.compare("filled_polygon", Qt::CaseInsensitive) == 0) {
                    polyNodes.append(&sub);
                }
            }
            if (polyNodes.isEmpty()) {
                if (const SExp* p = child.child("polygon")) polyNodes.append(p);
            }

            for (const SExp* polyNode : polyNodes) {
                const SExp* ptsNode = polyNode->child("pts");
                if (!ptsNode) continue;
                QPolygonF poly;
                for (const auto& xyChild : ptsNode->children) {
                    if (xyChild.name.compare("xy", Qt::CaseInsensitive) == 0 && xyChild.values.size() >= 2) {
                        poly.append(QPointF(xyChild.values[0].toDouble(), xyChild.values[1].toDouble()));
                    }
                }
                if (poly.size() >= 3) {
                    const SExp* polyLayer = polyNode->child("layer");
                    int lay = polyLayer ? mapKiCadLayer(polyLayer->value)
                                        : (layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::TopCopper);
                    CopperPourItem* pour = new CopperPourItem();
                    pour->setLayer(lay);
                    pour->setNetName(zoneNet);
                    pour->setPolygon(poly);
                    scene->addItem(pour);
                    stats.zonesCount++;
                }
            }
        }
        // Graphic Text (gr_text)
        else if (child.name.compare("gr_text", Qt::CaseInsensitive) == 0) {
            QString txtVal = !child.values.isEmpty() ? child.values[0] : child.value;

            const SExp* atNode = child.child("at");
            const SExp* layerNode = child.child("layer");

            if (atNode && !txtVal.isEmpty()) {
                QStringList atPts = atNode->value.split(' ', Qt::SkipEmptyParts);
                if (atPts.size() >= 2) {
                    QPointF pos(atPts[0].toDouble(), atPts[1].toDouble());
                    double rot = (atPts.size() >= 3) ? atPts[2].toDouble() : 0.0;
                    int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::TopSilkscreen;

                    double textH = 1.2;
                    int justify = 0; // -1 = left, 0 = center, +1 = right
                    if (const SExp* eff = child.child("effects")) {
                        if (const SExp* fnt = eff->child("font")) {
                            if (const SExp* sz = fnt->child("size")) {
                                const QStringList sp = sz->value.split(' ', Qt::SkipEmptyParts);
                                if (!sp.isEmpty() && sp[0].toDouble() > 0.1) textH = sp[0].toDouble();
                            }
                        }
                        if (const SExp* jn = eff->child("justify")) {
                            const QString jv = jn->value.toLower();
                            if (jv.contains("left")) justify = -1;
                            else if (jv.contains("right")) justify = 1;
                        }
                    }
                    QGraphicsTextItem* textItem = scene->addText(txtVal);
                    scaleBoardTextItem(textItem, &child, 1.2);
                    textItem->setPos(pos);
                    if (std::abs(rot) > 1e-3) textItem->setRotation(-rot);
                    textItem->setData(0x534C4B4C, lay);
                    textItem->setData(0x534C4B48, textH);
                    textItem->setData(0x534C4B4A, justify);
                    PCBLayer* pLayer = PCBLayerManager::instance().layer(lay);
                    if (pLayer) textItem->setDefaultTextColor(pLayer->color());
                    else textItem->setDefaultTextColor(Qt::white);
                }
            }
        }
        // Mechanical Dimensions (dimension)
        else if (child.name.compare("dimension", Qt::CaseInsensitive) == 0) {
            const SExp* layerNode = child.child("layer");
            const SExp* ptsNode = child.child("pts");
            const SExp* textNode = child.child("gr_text");

            if (ptsNode) {
                QPolygonF poly;
                for (const auto& xyChild : ptsNode->children) {
                    if (xyChild.name.compare("xy", Qt::CaseInsensitive) == 0) {
                        QStringList pts = xyChild.value.split(' ', Qt::SkipEmptyParts);
                        if (pts.size() >= 2) {
                            poly.append(QPointF(pts[0].toDouble(), pts[1].toDouble()));
                        }
                    }
                }
                int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::UserDrawings;
                for (int i = 0; i < poly.size() - 1; ++i) {
                    TraceItem* t = new TraceItem(poly[i], poly[i + 1]);
                    t->setWidth(0.12);
                    t->setLayer(lay);
                    scene->addItem(t);
                }
            }

            if (textNode) {
                QString txtVal = !textNode->values.isEmpty() ? textNode->values[0] : textNode->value;
                const SExp* atNode = textNode->child("at");
                if (atNode && !txtVal.isEmpty()) {
                    QStringList atPts = atNode->value.split(' ', Qt::SkipEmptyParts);
                    if (atPts.size() >= 2) {
                        QPointF pos(atPts[0].toDouble(), atPts[1].toDouble());
                        double rot = (atPts.size() >= 3) ? atPts[2].toDouble() : 0.0;
                        QGraphicsTextItem* textItem = scene->addText(txtVal);
                        scaleBoardTextItem(textItem, textNode, 1.2);
                        textItem->setPos(pos);
                        if (std::abs(rot) > 1e-3) textItem->setRotation(-rot);
                        textItem->setDefaultTextColor(QColor(100, 200, 255));
                    }
                }
            }
        }
        // Graphic Polygons (gr_poly)
        else if (child.name.compare("gr_poly", Qt::CaseInsensitive) == 0) {
            const SExp* layerNode = child.child("layer");
            const SExp* ptsNode = child.child("pts");

            if (ptsNode) {
                QPolygonF poly;
                for (const auto& xyChild : ptsNode->children) {
                    if (xyChild.name.compare("xy", Qt::CaseInsensitive) == 0) {
                        QStringList pts = xyChild.value.split(' ', Qt::SkipEmptyParts);
                        if (pts.size() >= 2) {
                            poly.append(QPointF(pts[0].toDouble(), pts[1].toDouble()));
                        }
                    }
                }
                if (poly.size() >= 2) {
                    int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::EdgeCuts;
                    const int segCount = (poly.size() >= 3) ? poly.size() : (poly.size() - 1);
                    for (int i = 0; i < segCount; ++i) {
                        const QPointF& a = poly[i];
                        const QPointF& b = poly[(i + 1) % poly.size()];
                        if ((a - b).manhattanLength() < 1e-6) continue;
                        TraceItem* t = new TraceItem(a, b);
                        t->setWidth(0.15);
                        t->setLayer(lay);
                        scene->addItem(t);
                        if (lay == PCBLayerManager::EdgeCuts) stats.edgeCutsCount++;
                    }
                }
            }
        }
        // Graphic Circles (gr_circle)
        else if (child.name.compare("gr_circle", Qt::CaseInsensitive) == 0) {
            const SExp* centerNode = child.child("center");
            const SExp* endNode = child.child("end");
            const SExp* layerNode = child.child("layer");
            if (centerNode && endNode) {
                const QStringList cp = centerNode->value.split(' ', Qt::SkipEmptyParts);
                const QStringList ep = endNode->value.split(' ', Qt::SkipEmptyParts);
                if (cp.size() >= 2 && ep.size() >= 2) {
                    const double cx = cp[0].toDouble(), cy = cp[1].toDouble();
                    const double rad = std::hypot(ep[0].toDouble() - cx, ep[1].toDouble() - cy);
                    if (rad > 1e-4) {
                        double w = 0.15;
                        if (const SExp* wn = child.child("width")) w = wn->value.toDouble();
                        else if (const SExp* st = child.child("stroke")) {
                            if (const SExp* sw = st->child("width")) w = sw->value.toDouble();
                        }
                        const int lay = layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::EdgeCuts;
                        constexpr int kCircleSegs = 32;
                        for (int i = 0; i < kCircleSegs; ++i) {
                            const double a0 = (2.0 * M_PI * i) / kCircleSegs;
                            const double a1 = (2.0 * M_PI * (i + 1)) / kCircleSegs;
                            TraceItem* t = new TraceItem(
                                QPointF(cx + rad * std::cos(a0), cy + rad * std::sin(a0)),
                                QPointF(cx + rad * std::cos(a1), cy + rad * std::sin(a1)));
                            t->setWidth(w);
                            t->setLayer(lay);
                            scene->addItem(t);
                            if (lay == PCBLayerManager::EdgeCuts) stats.edgeCutsCount++;
                        }
                    }
                }
            }
        }
        // Footprints (footprint / module)
        else if (child.name.compare("footprint", Qt::CaseInsensitive) == 0 ||
                 child.name.compare("module", Qt::CaseInsensitive) == 0) {
            const SExp* atNode = child.child("at");
            const SExp* layerNode = child.child("layer");

            QPointF compPos;
            double compRot = 0.0;
            if (atNode) {
                QStringList atPts = atNode->value.split(' ', Qt::SkipEmptyParts);
                if (atPts.size() >= 2) compPos = QPointF(atPts[0].toDouble(), atPts[1].toDouble());
                if (atPts.size() >= 3) compRot = atPts[2].toDouble();
            }

            QString ref = "REF";
            QString val;
            for (const auto& sub : child.children) {
                if (sub.name.compare("fp_text", Qt::CaseInsensitive) == 0 && sub.values.size() >= 2) {
                    if (sub.values[0].compare("reference", Qt::CaseInsensitive) == 0 && !sub.values[1].isEmpty()) {
                        ref = sub.values[1];
                    } else if (sub.values[0].compare("value", Qt::CaseInsensitive) == 0 && !sub.values[1].isEmpty()) {
                        val = sub.values[1];
                    }
                } else if (sub.name.compare("property", Qt::CaseInsensitive) == 0 && sub.values.size() >= 2) {
                    if (sub.values[0].compare("Reference", Qt::CaseInsensitive) == 0 && !sub.values[1].isEmpty()) {
                        ref = sub.values[1];
                    } else if (sub.values[0].compare("Value", Qt::CaseInsensitive) == 0 && !sub.values[1].isEmpty()) {
                        val = sub.values[1];
                    }
                }
            }

            ComponentItem* comp = new ComponentItem();
            comp->setName(ref);
            if (!val.isEmpty()) comp->setValue(val);
            if (!child.values.isEmpty() && !child.values[0].isEmpty() && comp->model()) {
                comp->model()->setComponentType(child.values[0]);
            }
            // KiCad footprint rotation is CCW in +X right / +Y down; Qt QGraphicsItem::setRotation is CW.
            const double qtCompRot = -compRot;
            comp->setPos(compPos);
            comp->setRotation(qtCompRot);
            comp->setLayer(layerNode ? mapKiCadLayer(layerNode->value) : PCBLayerManager::TopCopper);

            double localMinX = 1e9, localMaxX = -1e9, localMinY = 1e9, localMaxY = -1e9;
            bool hasPads = false;
            QList<PadItem*> importedPads;

            // Parse Pads inside footprint in local (unrotated) footprint coordinates
            for (const auto& sub : child.children) {
                if (sub.name.compare("pad", Qt::CaseInsensitive) == 0) {
                    const QString padType = (sub.values.size() >= 2) ? sub.values[1].toLower() : QString();
                    const SExp* padLayers = sub.child("layers");
                    const SExp* padAt = sub.child("at");
                    const SExp* padSize = sub.child("size");
                    const SExp* padDrill = sub.child("drill");
                    const SExp* padNet = sub.child("net");

                    // Filter non-copper pads (paste/mask/silkscreen apertures) and non-plated mechanical holes
                    bool hasCopperLayer = true;
                    int explicitCopperLayer = -1;
                    if (padLayers) {
                        QStringList lTokens = padLayers->values;
                        if (lTokens.isEmpty() && !padLayers->value.isEmpty()) {
                            lTokens = padLayers->value.split(' ', Qt::SkipEmptyParts);
                        }
                        if (!lTokens.isEmpty()) {
                            hasCopperLayer = false;
                            bool hasTopCu = false, hasBotCu = false, hasWildcardCu = false;
                            for (QString tok : lTokens) {
                                tok.remove('"');
                                if (tok.endsWith(".Cu", Qt::CaseInsensitive)) {
                                    hasCopperLayer = true;
                                    if (tok.compare("*.Cu", Qt::CaseInsensitive) == 0) hasWildcardCu = true;
                                    else if (tok.compare("F.Cu", Qt::CaseInsensitive) == 0) hasTopCu = true;
                                    else if (tok.compare("B.Cu", Qt::CaseInsensitive) == 0) hasBotCu = true;
                                }
                            }
                            if (!hasWildcardCu) {
                                if (hasTopCu && !hasBotCu) explicitCopperLayer = PCBLayerManager::TopCopper;
                                else if (hasBotCu && !hasTopCu) explicitCopperLayer = PCBLayerManager::BottomCopper;
                            }
                        }
                    }
                    if (!hasCopperLayer || padType == "np_thru_hole") {
                        continue;
                    }

                    double padW = 1.0, padH = 1.0;
                    if (padSize) {
                        QStringList s = padSize->value.split(' ', Qt::SkipEmptyParts);
                        if (s.size() >= 2) { padW = s[0].toDouble(); padH = s[1].toDouble(); }
                    }

                    double rx = 0.0, ry = 0.0;
                    double padLocalRotQt = 0.0;
                    if (padAt) {
                        QStringList atPts = padAt->value.split(' ', Qt::SkipEmptyParts);
                        if (atPts.size() >= 2) {
                            rx = atPts[0].toDouble();
                            ry = atPts[1].toDouble();
                        }
                        // In KiCad .kicad_pcb, pad rotation is absolute board CCW and defaults to 0° when omitted!
                        const double padAbsRot = (atPts.size() >= 3) ? atPts[2].toDouble() : 0.0;
                        double delta = std::fmod(padAbsRot - compRot, 360.0);
                        if (delta > 180.0) delta -= 360.0;
                        if (delta <= -180.0) delta += 360.0;
                        if (std::abs(delta) > 1e-3) padLocalRotQt = -delta;
                    }

                    const double pr = padLocalRotQt * M_PI / 180.0;
                    const double effW = std::abs(padW * std::cos(pr)) + std::abs(padH * std::sin(pr));
                    const double effH = std::abs(padW * std::sin(pr)) + std::abs(padH * std::cos(pr));
                    localMinX = std::min(localMinX, rx - effW * 0.5);
                    localMaxX = std::max(localMaxX, rx + effW * 0.5);
                    localMinY = std::min(localMinY, ry - effH * 0.5);
                    localMaxY = std::max(localMaxY, ry + effH * 0.5);
                    hasPads = true;

                    Flux::Model::PadModel* padModel = new Flux::Model::PadModel();
                    padModel->setPos(QPointF(rx, ry));
                    padModel->setSize(QSizeF(padW, padH));
                    if (std::abs(padLocalRotQt) > 1e-3) {
                        padModel->setRotation(padLocalRotQt);
                    }
                    if (!sub.values.isEmpty()) {
                        padModel->setNumber(sub.values[0]);
                    }
                    if (sub.values.size() >= 3) {
                        const QString kShape = sub.values[2].toLower();
                        if (kShape == "rect") padModel->setShape("Rect");
                        else if (kShape == "roundrect") padModel->setShape("RoundRect");
                        else if (kShape == "oval") padModel->setShape("Oval");
                        else padModel->setShape("Round");
                    }
                    PadItem* pad = new PadItem(padModel);
                    pad->setOwned(true);
                    pad->setLayer(explicitCopperLayer >= 0 ? explicitCopperLayer : comp->layer());
                    pad->setParentItem(comp);
                    if (padDrill && !padDrill->values.isEmpty()) {
                        // Handle (drill 0.8) and (drill oval 0.8 1.2)
                        double d = 0.0;
                        for (const QString& dv : padDrill->values) {
                            bool ok = false;
                            double v = dv.toDouble(&ok);
                            if (ok && v > 0.0) { d = v; break; }
                        }
                        if (d > 0.0) pad->setDrillSize(d);
                    }
                    if (padNet) {
                        pad->setNetName(resolveKiCadNet(padNet, netMap));
                    }
                    importedPads.append(pad);
                }
            }

            // Parse footprint silkscreen graphics (fp_line, fp_rect on F.SilkS / B.SilkS)
            {
                const double qtRad = qtCompRot * M_PI / 180.0;
                const double cs = std::cos(qtRad);
                const double sn = std::sin(qtRad);
                auto fpToWorld = [&](double lx, double ly) -> QPointF {
                    return QPointF(compPos.x() + lx * cs - ly * sn,
                                   compPos.y() + lx * sn + ly * cs);
                };
                auto readStrokeWidth = [](const SExp& node) -> double {
                    if (const SExp* st = node.child("stroke")) {
                        if (const SExp* w = st->child("width")) {
                            double v = w->value.toDouble();
                            if (v > 0.0) return v;
                        }
                    }
                    if (const SExp* w = node.child("width")) {
                        double v = w->value.toDouble();
                        if (v > 0.0) return v;
                    }
                    return 0.12;
                };
                auto addSilkSeg = [&](QPointF a, QPointF b, int lay, double w) {
                    if ((a - b).manhattanLength() < 1e-4) return;
                    TraceItem* seg = new TraceItem(a, b);
                    seg->setWidth(w);
                    seg->setLayer(lay);
                    scene->addItem(seg);
                };
                for (const auto& sub : child.children) {
                    const QString snLower = sub.name.toLower();
                    // Visible footprint Reference silkscreen text
                    if ((snLower == "property" || snLower == "fp_text") && sub.values.size() >= 2 &&
                        sub.values[0].compare("reference", Qt::CaseInsensitive) == 0 && !sub.values[1].isEmpty()) {
                        bool isHidden = sub.values.contains("hide", Qt::CaseInsensitive);
                        if (const SExp* hNode = sub.child("hide")) {
                            if (hNode->value.compare("no", Qt::CaseInsensitive) != 0) isHidden = true;
                        }
                        if (const SExp* eff = sub.child("effects")) {
                            if (const SExp* hNode = eff->child("hide")) {
                                if (hNode->value.compare("no", Qt::CaseInsensitive) != 0) isHidden = true;
                            }
                            if (eff->values.contains("hide", Qt::CaseInsensitive)) isHidden = true;
                        }
                        const SExp* lNode = sub.child("layer");
                        const SExp* tAt = sub.child("at");
                        if (!isHidden && lNode && tAt) {
                            const int lay = mapKiCadLayer(lNode->value);
                            if (lay == PCBLayerManager::TopSilkscreen || lay == PCBLayerManager::BottomSilkscreen) {
                                const QStringList ap = tAt->value.split(' ', Qt::SkipEmptyParts);
                                if (ap.size() >= 2) {
                                    const QPointF wPos = fpToWorld(ap[0].toDouble(), ap[1].toDouble());
                                    const double tRot = (ap.size() >= 3) ? ap[2].toDouble() : compRot;
                                    double textH = 0.9;
                                    if (const SExp* eff = sub.child("effects")) {
                                        if (const SExp* fnt = eff->child("font")) {
                                            if (const SExp* sz = fnt->child("size")) {
                                                const QStringList sp = sz->value.split(' ', Qt::SkipEmptyParts);
                                                if (!sp.isEmpty() && sp[0].toDouble() > 0.1) textH = sp[0].toDouble();
                                            }
                                        }
                                    }
                                    QGraphicsTextItem* refTxt = scene->addText(sub.values[1]);
                                    scaleBoardTextItem(refTxt, &sub, textH);
                                    refTxt->setPos(wPos);
                                    if (std::abs(tRot) > 1e-3) refTxt->setRotation(-tRot);
                                    refTxt->setData(0x534C4B4C, lay);
                                    refTxt->setData(0x534C4B48, textH);
                                    refTxt->setData(0x534C4B46, true); // mark as footprint silkscreen refdes
                                    PCBLayer* pLayer = PCBLayerManager::instance().layer(lay);
                                    refTxt->setDefaultTextColor(pLayer ? pLayer->color() : Qt::white);
                                }
                            }
                        }
                        continue;
                    }

                    const bool isLine = (snLower == "fp_line");
                    const bool isRect = (snLower == "fp_rect");
                    const bool isCircle = (snLower == "fp_circle");
                    const bool isArc = (snLower == "fp_arc");
                    const bool isPoly = (snLower == "fp_poly");
                    if (!isLine && !isRect && !isCircle && !isArc && !isPoly) continue;
                    const SExp* lNode = sub.child("layer");
                    if (!lNode) continue;
                    const int lay = mapKiCadLayer(lNode->value);
                    if (lay != PCBLayerManager::TopSilkscreen && lay != PCBLayerManager::BottomSilkscreen) continue;
                    const double w = readStrokeWidth(sub);

                    if (isLine || isRect) {
                        const SExp* stNode = sub.child("start");
                        const SExp* enNode = sub.child("end");
                        if (!stNode || !enNode) continue;
                        const QStringList sp = stNode->value.split(' ', Qt::SkipEmptyParts);
                        const QStringList ep = enNode->value.split(' ', Qt::SkipEmptyParts);
                        if (sp.size() < 2 || ep.size() < 2) continue;
                        const double x1 = sp[0].toDouble(), y1 = sp[1].toDouble();
                        const double x2 = ep[0].toDouble(), y2 = ep[1].toDouble();
                        if (isLine) {
                            addSilkSeg(fpToWorld(x1, y1), fpToWorld(x2, y2), lay, w);
                        } else {
                            const QPointF p0 = fpToWorld(x1, y1);
                            const QPointF p1 = fpToWorld(x2, y1);
                            const QPointF p2 = fpToWorld(x2, y2);
                            const QPointF p3 = fpToWorld(x1, y2);
                            addSilkSeg(p0, p1, lay, w);
                            addSilkSeg(p1, p2, lay, w);
                            addSilkSeg(p2, p3, lay, w);
                            addSilkSeg(p3, p0, lay, w);
                        }
                    } else if (isCircle) {
                        const SExp* cNode = sub.child("center");
                        const SExp* eNode = sub.child("end");
                        if (!cNode || !eNode) continue;
                        const QStringList cp = cNode->value.split(' ', Qt::SkipEmptyParts);
                        const QStringList ep = eNode->value.split(' ', Qt::SkipEmptyParts);
                        if (cp.size() < 2 || ep.size() < 2) continue;
                        const double cx0 = cp[0].toDouble(), cy0 = cp[1].toDouble();
                        const double rad = std::hypot(ep[0].toDouble() - cx0, ep[1].toDouble() - cy0);
                        if (rad > 1e-3) {
                            constexpr int kSegs = 16;
                            for (int i = 0; i < kSegs; ++i) {
                                const double a0 = (2.0 * M_PI * i) / kSegs;
                                const double a1 = (2.0 * M_PI * (i + 1)) / kSegs;
                                addSilkSeg(fpToWorld(cx0 + rad * std::cos(a0), cy0 + rad * std::sin(a0)),
                                           fpToWorld(cx0 + rad * std::cos(a1), cy0 + rad * std::sin(a1)), lay, w);
                            }
                        }
                    } else if (isArc) {
                        const SExp* stNode = sub.child("start");
                        const SExp* mdNode = sub.child("mid");
                        const SExp* enNode = sub.child("end");
                        if (!stNode || !mdNode || !enNode) continue;
                        const QStringList sp = stNode->value.split(' ', Qt::SkipEmptyParts);
                        const QStringList mp = mdNode->value.split(' ', Qt::SkipEmptyParts);
                        const QStringList ep = enNode->value.split(' ', Qt::SkipEmptyParts);
                        if (sp.size() < 2 || mp.size() < 2 || ep.size() < 2) continue;
                        const double x1 = sp[0].toDouble(), y1 = sp[1].toDouble();
                        const double x2 = mp[0].toDouble(), y2 = mp[1].toDouble();
                        const double x3 = ep[0].toDouble(), y3 = ep[1].toDouble();
                        const double d = 2.0 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2));
                        if (std::abs(d) > 1e-6) {
                            const double ux = ((x1*x1 + y1*y1)*(y2 - y3) + (x2*x2 + y2*y2)*(y3 - y1) + (x3*x3 + y3*y3)*(y1 - y2)) / d;
                            const double uy = ((x1*x1 + y1*y1)*(x3 - x2) + (x2*x2 + y2*y2)*(x1 - x3) + (x3*x3 + y3*y3)*(x2 - x1)) / d;
                            const double rad = std::hypot(x1 - ux, y1 - uy);
                            double a1 = std::atan2(y1 - uy, x1 - ux);
                            double a2 = std::atan2(y2 - uy, x2 - ux);
                            double a3 = std::atan2(y3 - uy, x3 - ux);
                            auto normDiff = [](double a, double b) {
                                double diff = std::fmod(b - a, 2.0 * M_PI);
                                if (diff < 0) diff += 2.0 * M_PI;
                                return diff;
                            };
                            double sweep = normDiff(a1, a3);
                            if (normDiff(a1, a2) > sweep) sweep -= 2.0 * M_PI;
                            constexpr int kArcSegs = 10;
                            for (int i = 0; i < kArcSegs; ++i) {
                                const double t0 = a1 + sweep * (double(i) / kArcSegs);
                                const double t1 = a1 + sweep * (double(i + 1) / kArcSegs);
                                addSilkSeg(fpToWorld(ux + rad * std::cos(t0), uy + rad * std::sin(t0)),
                                           fpToWorld(ux + rad * std::cos(t1), uy + rad * std::sin(t1)), lay, w);
                            }
                        } else {
                            addSilkSeg(fpToWorld(x1, y1), fpToWorld(x3, y3), lay, w);
                        }
                    } else if (isPoly) {
                        const SExp* ptsNode = sub.child("pts");
                        if (!ptsNode) continue;
                        QVector<QPointF> polyPts;
                        for (const auto& pt : ptsNode->children) {
                            if (pt.name.compare("xy", Qt::CaseInsensitive) == 0) {
                                const QStringList xy = pt.value.split(' ', Qt::SkipEmptyParts);
                                if (xy.size() >= 2) polyPts.push_back(fpToWorld(xy[0].toDouble(), xy[1].toDouble()));
                            }
                        }
                        if (polyPts.size() >= 2) {
                            for (int i = 0; i < polyPts.size(); ++i) {
                                addSilkSeg(polyPts[i], polyPts[(i + 1) % polyPts.size()], lay, w);
                            }
                        }
                    }
                }
            }

            // Parse optional KiCad 3D (model "<path>" (offset (xyz ...)) (scale (xyz ...)) (rotate (xyz ...)))
            if (const SExp* mNode = child.child("model")) {
                QString mPath = !mNode->values.isEmpty() ? mNode->values[0] : mNode->value;
                mPath.remove('"');
                if (!mPath.trimmed().isEmpty()) {
                    comp->setModelPath(mPath.trimmed());
                    auto parseXyz = [](const SExp* parent, const char* key, const QVector3D& def) -> QVector3D {
                        if (!parent) return def;
                        const SExp* sub = parent->child(key);
                        if (!sub) return def;
                        const SExp* xyz = sub->child("xyz");
                        if (!xyz) return def;
                        if (xyz->values.size() >= 3) {
                            return QVector3D(xyz->values[0].toFloat(), xyz->values[1].toFloat(), xyz->values[2].toFloat());
                        }
                        const QStringList p = xyz->value.split(' ', Qt::SkipEmptyParts);
                        if (p.size() >= 3) return QVector3D(p[0].toFloat(), p[1].toFloat(), p[2].toFloat());
                        return def;
                    };
                    comp->setModelOffset(parseXyz(mNode, "offset", QVector3D(0, 0, 0)));
                    comp->setModelScale3D(parseXyz(mNode, "scale", QVector3D(1, 1, 1)));
                    comp->setModelRotation(parseXyz(mNode, "rotate", QVector3D(0, 0, 0)));
                }
            }

            if (hasPads && localMaxX > localMinX && localMaxY > localMinY) {
                // Re-center asymmetric footprints (e.g. pin headers with Pin 1 at local 0,0) so
                // ComponentItem's centered body aligns with its pads while keeping exact world pad positions.
                const double cx = (localMinX + localMaxX) * 0.5;
                const double cy = (localMinY + localMaxY) * 0.5;
                if (std::abs(cx) > 1e-6 || std::abs(cy) > 1e-6) {
                    const double qtRad = qtCompRot * M_PI / 180.0;
                    const double wx = compPos.x() + cx * std::cos(qtRad) - cy * std::sin(qtRad);
                    const double wy = compPos.y() + cx * std::sin(qtRad) + cy * std::cos(qtRad);
                    comp->setPos(QPointF(wx, wy));
                    if (!comp->modelPath().isEmpty()) {
                        comp->setModelOffset(comp->modelOffset() - QVector3D(float(cx), float(cy), 0.0f));
                    }
                    for (PadItem* pad : importedPads) {
                        const QPointF shifted = pad->pos() - QPointF(cx, cy);
                        pad->setPos(shifted);
                        if (pad->model()) pad->model()->setPos(shifted);
                    }
                }
                comp->setSize(QSizeF((localMaxX - localMinX) + 0.2, (localMaxY - localMinY) + 0.2));
            } else {
                comp->setSize(QSizeF(0.1, 0.1)); // Hide huge default fallback body
            }

            scene->addItem(comp);
            stats.footprintsCount++;
        }
    }

    stats.success = true;
    return stats;
}
