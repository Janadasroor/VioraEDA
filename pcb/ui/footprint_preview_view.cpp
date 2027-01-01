/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_preview_view.h"
#include "theme_manager.h"
#include "../../pcb/items/pad_item.h"
#include <QGraphicsLineItem>
#include <QGraphicsRectItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QGraphicsPolygonItem>
#include <QGraphicsSimpleTextItem>
#include <QTimer>
#include <QPainter>
#include <QFont>
#include <algorithm>
#include <cmath>

using namespace Flux::Model;
using Flux::Model::FootprintPrimitive;

namespace {

QColor layerColorFor(FootprintPrimitive::Layer layer, PCBTheme* theme) {
    switch (layer) {
        case FootprintPrimitive::Top_Courtyard:
        case FootprintPrimitive::Bottom_Courtyard:
            return QColor("#ec4899"); // Pink/magenta courtyard
        case FootprintPrimitive::Top_Fabrication:
        case FootprintPrimitive::Bottom_Fabrication:
            return QColor("#94a3b8"); // Muted slate fabrication
        case FootprintPrimitive::Top_SolderMask:
        case FootprintPrimitive::Bottom_SolderMask:
            return QColor(168, 85, 247, 160); // Purple solder mask
        case FootprintPrimitive::Top_SolderPaste:
        case FootprintPrimitive::Bottom_SolderPaste:
            return QColor(100, 116, 139, 170); // Gray paste
        case FootprintPrimitive::Bottom_Copper:
            return theme ? theme->bottomCopper() : QColor("#3b82f6");
        case FootprintPrimitive::Top_Copper:
        case FootprintPrimitive::Inner_Copper_1:
        case FootprintPrimitive::Inner_Copper_2:
        case FootprintPrimitive::Inner_Copper_3:
        case FootprintPrimitive::Inner_Copper_4:
            return theme ? theme->topCopper() : QColor("#ef4444");
        case FootprintPrimitive::Top_Silkscreen:
        case FootprintPrimitive::Bottom_Silkscreen:
        default:
            return theme ? theme->componentOutline() : QColor("#facc15");
    }
}

qreal primitiveLineWidth(const QJsonObject& data, qreal fallback = 0.15) {
    if (data.contains("lineWidth")) {
        const qreal lw = data.value("lineWidth").toDouble();
        if (lw > 0.0) return lw;
    }
    if (data.contains("width")) {
        const qreal w = data.value("width").toDouble();
        if (w > 0.0) return w;
    }
    return fallback;
}

} // namespace

FootprintPreviewView::FootprintPreviewView(QWidget* parent)
    : QGraphicsView(parent) {
    m_scene = new QGraphicsScene(this);
    setScene(m_scene);
    
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::NoDrag);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);
    applyTheme();
}

void FootprintPreviewView::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    setBackgroundBrush(QBrush(theme ? theme->canvasBackground() : QColor(12, 12, 12)));
    if (viewport()) viewport()->update();
}

void FootprintPreviewView::clear() {
    m_scene->clear();
}

void FootprintPreviewView::fitPreview() {
    if (!m_scene) return;
    const QRectF br = m_scene->itemsBoundingRect();
    if (br.isValid() && !br.isEmpty()) {
        const qreal pad = std::max<qreal>(0.5, std::max(br.width(), br.height()) * 0.12);
        fitInView(br.adjusted(-pad, -pad, pad, pad), Qt::KeepAspectRatio);
    }
}

void FootprintPreviewView::setFootprint(const FootprintDefinition& def) {
    m_scene->clear();
    if (!def.isValid()) return;

    PCBTheme* theme = ThemeManager::theme();
    applyTheme();

    for (const auto& prim : def.primitives()) {
        if (prim.type == FootprintPrimitive::Pad) {
            qreal w = prim.data["width"].toDouble();
            qreal h = prim.data["height"].toDouble();
            qreal x = prim.data["x"].toDouble();
            qreal y = prim.data["y"].toDouble();
            const qreal rotation = prim.data["rotation"].toDouble();
            const QString shape = prim.data["shape"].toString();
            const QString shapeLower = shape.trimmed().toLower();
            const qreal drill = prim.data["drill_size"].toDouble();
            const qreal drillY = prim.data["drill_size_y"].toDouble();
            const QString padType = prim.data["pad_type"].toString().trimmed().toLower();
            const bool isThroughHole = (drill > 0.001) || padType == "through-hole" || padType == "tht" || padType == "npth";
            
            // Safety defaults for zero sizes
            if (w <= 0) w = 1.0;
            if (h <= 0) h = 1.0;
            
            QColor padFillColor = isThroughHole 
                ? (theme ? theme->multiLayer() : QColor(0, 150, 136))
                : (theme ? theme->padFill() : QColor(200, 200, 0));
            if (!isThroughHole && prim.layer == FootprintPrimitive::Bottom_Copper) {
                padFillColor = theme ? theme->bottomCopper() : QColor("#3b82f6");
            }
            QBrush padBrush(padFillColor);
            QPen padPen(padFillColor.darker(150), 1.0);
            padPen.setCosmetic(true);

            QGraphicsItem* padItem = nullptr;
            if (shapeLower == "round" || shapeLower == "circle") {
                padItem = m_scene->addEllipse(-w/2, -h/2, w, h, padPen, padBrush);
            } else if (shapeLower == "oblong" || shapeLower == "oval") {
                QPainterPath path;
                const qreal r = std::min(w, h) / 2.0;
                path.addRoundedRect(-w/2, -h/2, w, h, r, r);
                padItem = m_scene->addPath(path, padPen, padBrush);
            } else if (shapeLower == "roundedrect" || shapeLower == "rounded rect" || shapeLower == "roundrect") {
                QPainterPath path;
                qreal r = prim.data.value("corner_radius").toDouble(-1.0);
                if (r < 0.0) r = std::min(w, h) * 0.2;
                r = std::clamp(r, 0.0, std::min(w, h) * 0.5);
                path.addRoundedRect(-w/2, -h/2, w, h, r, r);
                padItem = m_scene->addPath(path, padPen, padBrush);
            } else if (shapeLower == "trapezoid") {
                const qreal dx = prim.data.value("rect_delta_x").toDouble(0.0);
                const qreal dy = prim.data.value("rect_delta_y").toDouble(0.0);
                QPolygonF poly;
                poly << QPointF(-w/2 - dy/2, -h/2 - dx/2)
                     << QPointF( w/2 + dy/2, -h/2 + dx/2)
                     << QPointF( w/2 - dy/2,  h/2 - dx/2)
                     << QPointF(-w/2 + dy/2,  h/2 + dx/2);
                padItem = m_scene->addPolygon(poly, padPen, padBrush);
            } else if (shapeLower == "custom" && prim.data.contains("custom_primitives")) {
                QPainterPath fillPath;
                QPainterPath strokePath;
                for (const auto& val : prim.data["custom_primitives"].toArray()) {
                    QJsonObject primObj = val.toObject();
                    QString type = primObj.value("type").toString().toLower();
                    QJsonObject data = primObj.value("data").toObject();
                    const bool filled = data.value("filled").toBool(type != "line" && type != "arc");

                    if (type == "line") {
                        qreal x1 = data.value("x1").toDouble();
                        qreal y1 = data.value("y1").toDouble();
                        qreal x2 = data.value("x2").toDouble();
                        qreal y2 = data.value("y2").toDouble();
                        qreal pw = primitiveLineWidth(data, 0.15);
                        QPainterPathStroker stroker;
                        stroker.setWidth(pw);
                        stroker.setCapStyle(Qt::RoundCap);
                        stroker.setJoinStyle(Qt::RoundJoin);
                        QPainterPath lp;
                        lp.moveTo(x1, y1);
                        lp.lineTo(x2, y2);
                        strokePath.addPath(stroker.createStroke(lp));
                    } else if (type == "rect") {
                        qreal rx = data.value("x").toDouble();
                        qreal ry = data.value("y").toDouble();
                        qreal rw = data.value("width").toDouble();
                        qreal rh = data.value("height").toDouble();
                        if (filled) {
                            fillPath.addRect(rx, ry, rw, rh);
                        } else {
                            QPainterPath rp;
                            rp.addRect(rx, ry, rw, rh);
                            QPainterPathStroker stroker;
                            stroker.setWidth(primitiveLineWidth(data, 0.15));
                            strokePath.addPath(stroker.createStroke(rp));
                        }
                    } else if (type == "circle") {
                        qreal cx = data.value("cx").toDouble();
                        qreal cy = data.value("cy").toDouble();
                        qreal r = data.value("radius").toDouble();
                        if (filled) {
                            fillPath.addEllipse(QPointF(cx, cy), r, r);
                        } else {
                            QPainterPath cp;
                            cp.addEllipse(QPointF(cx, cy), r, r);
                            QPainterPathStroker stroker;
                            stroker.setWidth(primitiveLineWidth(data, 0.15));
                            strokePath.addPath(stroker.createStroke(cp));
                        }
                    } else if (type == "arc") {
                        qreal cx = data.value("cx").toDouble();
                        qreal cy = data.value("cy").toDouble();
                        qreal r = data.value("radius").toDouble();
                        qreal lw = primitiveLineWidth(data, 0.15);
                        QPainterPathStroker stroker;
                        stroker.setWidth(lw);
                        stroker.setCapStyle(Qt::RoundCap);
                        QPainterPath ap;
                        qreal startAngle = data.value("startAngle").toDouble();
                        qreal spanAngle = data.value("spanAngle").toDouble();
                        ap.arcMoveTo(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), startAngle);
                        ap.arcTo(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), startAngle, spanAngle);
                        strokePath.addPath(stroker.createStroke(ap));
                    } else if (type == "polygon") {
                        QPolygonF poly;
                        for (const auto& v : data.value("points").toArray()) {
                            QJsonObject pt = v.toObject();
                            poly << QPointF(pt["x"].toDouble(), pt["y"].toDouble());
                        }
                        if (!poly.isEmpty()) {
                            if (filled) {
                                fillPath.addPolygon(poly);
                            } else {
                                QPainterPath pp;
                                pp.addPolygon(poly);
                                pp.closeSubpath();
                                QPainterPathStroker stroker;
                                stroker.setWidth(primitiveLineWidth(data, 0.15));
                                strokePath.addPath(stroker.createStroke(pp));
                            }
                        }
                    }
                }
                QPainterPath combined = fillPath;
                combined.addPath(strokePath);
                // Avoid double-stroking lines/arcs already expanded via QPainterPathStroker
                padItem = m_scene->addPath(combined, Qt::NoPen, padBrush);
            } else {
                padItem = m_scene->addRect(-w/2, -h/2, w, h, padPen, padBrush);
            }
            
            if (padItem) {
                padItem->setPos(x, y);
                padItem->setRotation(rotation);
                padItem->setZValue(1.0); // Pads on top
            }
            
            // Draw circular or oval/slotted drill hole for preview if it's a TH pad
            if (drill > 0.0) {
                const QBrush holeBrush(theme ? theme->canvasBackground() : QColor(30, 30, 30));
                if (drillY > 0.0 && std::abs(drillY - drill) > 1e-4) {
                    QPainterPath holePath;
                    const qreal hr = std::min(drill, drillY) * 0.5;
                    holePath.addRoundedRect(-drill * 0.5, -drillY * 0.5, drill, drillY, hr, hr);
                    auto* hole = m_scene->addPath(holePath, Qt::NoPen, holeBrush);
                    hole->setPos(x, y);
                    hole->setRotation(rotation);
                    hole->setZValue(1.1);
                } else {
                    auto* hole = m_scene->addEllipse(x - drill/2, y - drill/2, drill, drill, Qt::NoPen, holeBrush);
                    hole->setZValue(1.1);
                }
            }
        } else {
            const QColor layerCol = layerColorFor(prim.layer, theme);
            const qreal lw = primitiveLineWidth(prim.data, 0.12);
            QPen pen(layerCol, lw);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            const bool filled = prim.data.value("filled").toBool(false);
            const QBrush brush = filled ? QBrush(layerCol) : QBrush(Qt::NoBrush);

            QGraphicsItem* item = nullptr;
            if (prim.type == FootprintPrimitive::Line) {
                item = m_scene->addLine(prim.data["x1"].toDouble(), prim.data["y1"].toDouble(),
                                        prim.data["x2"].toDouble(), prim.data["y2"].toDouble(), pen);
            } else if (prim.type == FootprintPrimitive::Rect) {
                item = m_scene->addRect(prim.data["x"].toDouble(), prim.data["y"].toDouble(),
                                        prim.data["width"].toDouble(), prim.data["height"].toDouble(), pen, brush);
            } else if (prim.type == FootprintPrimitive::Circle) {
                const qreal r = prim.data["radius"].toDouble();
                item = m_scene->addEllipse(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, pen, brush);
            } else if (prim.type == FootprintPrimitive::Arc) {
                const qreal r = prim.data["radius"].toDouble();
                const qreal startAngle = prim.data["startAngle"].toDouble();
                const qreal spanAngle = prim.data["spanAngle"].toDouble();
                QPainterPath path;
                path.arcMoveTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle);
                path.arcTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle, spanAngle);
                item = m_scene->addPath(path, pen);
            } else if (prim.type == FootprintPrimitive::Polygon) {
                QJsonArray points = prim.data["points"].toArray();
                if (!points.isEmpty()) {
                    QPolygonF poly;
                    for (const QJsonValue& p : points) {
                        QJsonObject pt = p.toObject();
                        poly << QPointF(pt["x"].toDouble(), pt["y"].toDouble());
                    }
                    item = m_scene->addPolygon(poly, pen, brush);
                }
            } else if (prim.type == FootprintPrimitive::Text) {
                const QString text = prim.data.value("text").toString();
                if (!text.isEmpty()) {
                    auto* textItem = m_scene->addSimpleText(text);
                    QFont font = textItem->font();
                    const qreal fontSize = prim.data.value("fontSize").toDouble(prim.data.value("size").toDouble(1.0));
                    font.setPointSizeF(std::max<qreal>(0.4, fontSize * 0.75));
                    textItem->setFont(font);
                    textItem->setBrush(QBrush(layerCol));
                    const QRectF tb = textItem->boundingRect();
                    textItem->setTransformOriginPoint(tb.center());
                    textItem->setPos(prim.data.value("x").toDouble() - tb.center().x(),
                                     prim.data.value("y").toDouble() - tb.center().y());
                    textItem->setRotation(prim.data.value("rotation").toDouble());
                    item = textItem;
                }
            }
            
            if (item) {
                const bool isCourtyard = (prim.layer == FootprintPrimitive::Top_Courtyard ||
                                          prim.layer == FootprintPrimitive::Bottom_Courtyard);
                item->setZValue(isCourtyard ? 0.05 : 0.2);
            }
        }
    }
    
    // Zoom to fit - use safe pointer guard to prevent crash on dialog close
    QTimer::singleShot(20, this, [this]() {
        fitPreview();
    });
}

void FootprintPreviewView::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    fitPreview();
}

void FootprintPreviewView::paintEvent(QPaintEvent* event) {
    QGraphicsView::paintEvent(event);
    if (!m_scene || !m_scene->items().isEmpty()) return;

    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    PCBTheme* theme = ThemeManager::theme();
    QFont f = painter.font();
    f.setPixelSize(11);
    painter.setFont(f);
    painter.setPen(theme ? theme->textSecondary() : QColor(148, 163, 184));
    painter.drawText(viewport()->rect(), Qt::AlignCenter, "Select a footprint to preview");
}
