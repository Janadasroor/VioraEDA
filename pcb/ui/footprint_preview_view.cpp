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
#include <QTimer>
#include <QPainter>

using namespace Flux::Model;
using Flux::Model::FootprintPrimitive;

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

void FootprintPreviewView::setFootprint(const FootprintDefinition& def) {
    m_scene->clear();
    if (!def.isValid()) return;

    PCBTheme* theme = ThemeManager::theme();
    applyTheme();
    
    // Consistent with ComponentItem - use safety defaults if theme is missing
    QColor silkColor = theme ? theme->componentOutline() : Qt::yellow;
    
    QPen silkPen(silkColor, 1.0);
    silkPen.setCosmetic(true);
    silkPen.setCapStyle(Qt::RoundCap);
    silkPen.setJoinStyle(Qt::RoundJoin);

    for (const auto& prim : def.primitives()) {
        if (prim.type == FootprintPrimitive::Pad) {
            qreal w = prim.data["width"].toDouble();
            qreal h = prim.data["height"].toDouble();
            qreal x = prim.data["x"].toDouble();
            qreal y = prim.data["y"].toDouble();
            QString shape = prim.data["shape"].toString();
            qreal drill = prim.data["drill_size"].toDouble();
            const bool isThroughHole = (drill > 0.001);
            
            // Safety defaults for zero sizes
            if (w <= 0) w = 1.0;
            if (h <= 0) h = 1.0;
            
            QColor padFillColor = isThroughHole 
                ? (theme ? theme->multiLayer() : QColor(0, 150, 136))
                : (theme ? theme->padFill() : QColor(200, 200, 0));
            QBrush padBrush(padFillColor);
            QPen padPen(padFillColor.darker(150), 1.0);
            padPen.setCosmetic(true);
            

            QGraphicsItem* padItem = nullptr;
            if (shape == "Round" || shape == "Circle") {
                padItem = m_scene->addEllipse(-w/2, -h/2, w, h, padPen, padBrush);
            } else if (shape == "Oblong") {
                QPainterPath path;
                qreal r = std::min(w, h) / 2.0;
                path.addRoundedRect(-w/2, -h/2, w, h, r, r);
                padItem = m_scene->addPath(path, padPen, padBrush);
            } else if (shape.toLower() == "custom" && prim.data.contains("custom_primitives")) {
                QPainterPath path;
                for (const auto& val : prim.data["custom_primitives"].toArray()) {
                    QJsonObject primObj = val.toObject();
                    QString type = primObj.value("type").toString().toLower();
                    QJsonObject data = primObj.value("data").toObject();
                    if (type == "line") {
                        qreal x1 = data.value("x1").toDouble();
                        qreal y1 = data.value("y1").toDouble();
                        qreal x2 = data.value("x2").toDouble();
                        qreal y2 = data.value("y2").toDouble();
                        qreal pw = data.value("width").toDouble(0.15);
                        QPainterPathStroker stroker;
                        stroker.setWidth(pw);
                        stroker.setCapStyle(Qt::RoundCap);
                        stroker.setJoinStyle(Qt::RoundJoin);
                        QPainterPath lp;
                        lp.moveTo(x1, y1);
                        lp.lineTo(x2, y2);
                        path.addPath(stroker.createStroke(lp));
                    } else if (type == "rect") {
                        qreal rx = data.value("x").toDouble();
                        qreal ry = data.value("y").toDouble();
                        qreal rw = data.value("width").toDouble();
                        qreal rh = data.value("height").toDouble();
                        path.addRect(rx, ry, rw, rh);
                    } else if (type == "circle") {
                        qreal cx = data.value("cx").toDouble();
                        qreal cy = data.value("cy").toDouble();
                        qreal r = data.value("radius").toDouble();
                        path.addEllipse(QPointF(cx, cy), r, r);
                    } else if (type == "arc") {
                        qreal cx = data.value("cx").toDouble();
                        qreal cy = data.value("cy").toDouble();
                        qreal r = data.value("radius").toDouble();
                        qreal lw = data.value("lineWidth").toDouble(0.15);
                        QPainterPathStroker stroker;
                        stroker.setWidth(lw);
                        QPainterPath ap;
                        qreal startAngle = data.value("startAngle").toDouble();
                        qreal spanAngle = data.value("spanAngle").toDouble();
                        ap.arcMoveTo(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), startAngle);
                        ap.arcTo(QRectF(cx - r, cy - r, r * 2.0, r * 2.0), startAngle, spanAngle);
                        path.addPath(stroker.createStroke(ap));
                    } else if (type == "polygon") {
                        QPolygonF poly;
                        for (const auto& v : data.value("points").toArray()) {
                            QJsonObject pt = v.toObject();
                            poly << QPointF(pt["x"].toDouble(), pt["y"].toDouble());
                        }
                        path.addPolygon(poly);
                    }
                }
                padItem = m_scene->addPath(path, padPen, padBrush);
            } else {
                padItem = m_scene->addRect(-w/2, -h/2, w, h, padPen, padBrush);
            }
            
            if (padItem) {
                padItem->setPos(x, y);
                padItem->setRotation(prim.data["rotation"].toDouble());
                padItem->setZValue(1.0); // Pads on top
            }
            
            // Draw drill hole for preview if it's a TH pad
            if (prim.data.contains("drill_size")) {
                double drill = prim.data["drill_size"].toDouble();
                if (drill > 0) {
                    auto* hole = m_scene->addEllipse(x - drill/2, y - drill/2, drill, drill, Qt::NoPen, QBrush(theme ? theme->canvasBackground() : QColor(30, 30, 30)));
                    hole->setZValue(1.1);
                }
            }
        } else {
            QGraphicsItem* item = nullptr;
            if (prim.type == FootprintPrimitive::Line) {
                item = m_scene->addLine(prim.data["x1"].toDouble(), prim.data["y1"].toDouble(),
                                       prim.data["x2"].toDouble(), prim.data["y2"].toDouble(), silkPen);
            } else if (prim.type == FootprintPrimitive::Rect) {
                item = m_scene->addRect(prim.data["x"].toDouble(), prim.data["y"].toDouble(),
                                       prim.data["width"].toDouble(), prim.data["height"].toDouble(), silkPen);
            } else if (prim.type == FootprintPrimitive::Circle) {
                qreal r = prim.data["radius"].toDouble();
                item = m_scene->addEllipse(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, silkPen);
            } else if (prim.type == FootprintPrimitive::Arc) {
                double r = prim.data["radius"].toDouble();
                double startAngle = prim.data["startAngle"].toDouble();
                double spanAngle = prim.data["spanAngle"].toDouble();
                QPainterPath path;
                path.arcMoveTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle);
                path.arcTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle, spanAngle);
                item = m_scene->addPath(path, silkPen);
            } else if (prim.type == FootprintPrimitive::Polygon) {
                QJsonArray points = prim.data["points"].toArray();
                if (!points.isEmpty()) {
                    QPolygonF poly;
                    for (const QJsonValue& p : points) {
                        QJsonObject pt = p.toObject();
                        poly << QPointF(pt["x"].toDouble(), pt["y"].toDouble());
                    }
                    item = m_scene->addPolygon(poly, silkPen);
                }
            }
            
            if (item) {
                item->setZValue(0.1);
            }
        }
    }
    
    // Zoom to fit - use safe pointer guard to prevent crash on dialog close
    QTimer::singleShot(20, this, [this]() {
        if (!m_scene) return;
        QRectF br = m_scene->itemsBoundingRect();
        if (!br.isNull() && br.isValid() && br.width() > 0) {
            fitInView(br.adjusted(-1, -1, 1, 1), Qt::KeepAspectRatio);
        }
    });
}

void FootprintPreviewView::resizeEvent(QResizeEvent* event) {
    QGraphicsView::resizeEvent(event);
    QRectF br = m_scene->itemsBoundingRect();
    if (!br.isNull() && br.isValid()) {
        fitInView(br.adjusted(-2, -2, 2, 2), Qt::KeepAspectRatio);
    }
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
