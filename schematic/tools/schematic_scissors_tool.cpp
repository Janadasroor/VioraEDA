#include <QPainter>
#include <QSvgRenderer>
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_scissors_tool.h"
#include "schematic_view.h"
#include "schematic_item.h"
#include "schematic_commands.h"
#include "wire_item.h"
#include <QGraphicsScene>
#include <QUndoStack>
#include <QMouseEvent>
#include <QGraphicsRectItem>
#include "theme_manager.h"

namespace {
SchematicItem* owningSchematicItem(QGraphicsItem* item) {
    QGraphicsItem* current = item;
    SchematicItem* lastSchematic = nullptr;
    while (current) {
        if (auto* schematic = dynamic_cast<SchematicItem*>(current)) {
            lastSchematic = schematic;
            if (!schematic->isSubItem()) {
                return schematic;
            }
        }
        current = current->parentItem();
    }
    return lastSchematic;
}
}

SchematicScissorsTool::SchematicScissorsTool(QObject* parent)
    : SchematicTool("Scissors", parent), m_rubberBandActive(false), m_rubberBandItem(nullptr) {
}

SchematicScissorsTool::~SchematicScissorsTool() {
    if (m_rubberBandItem) {
        if (m_rubberBandItem->scene())
            m_rubberBandItem->scene()->removeItem(m_rubberBandItem);
        delete m_rubberBandItem;
    }
}

QCursor SchematicScissorsTool::cursor() const {
    constexpr int kLogicalSize = 36;
    constexpr int kDpr = 2;
    QSvgRenderer renderer(QStringLiteral(":/icons/tool_scissors.svg"));
    if (renderer.isValid()) {
        QPixmap base(kLogicalSize * kDpr, kLogicalSize * kDpr);
        base.fill(Qt::transparent);
        base.setDevicePixelRatio(static_cast<qreal>(kDpr));
        {
            QPainter painter(&base);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            renderer.render(&painter, QRectF(2, 2, kLogicalSize - 4, kLogicalSize - 4));
        }

        // Subtle light outer halo so dark-stroke SVGs stay legible on Dark canvas
        QImage haloImg = base.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < haloImg.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(haloImg.scanLine(y));
            for (int x = 0; x < haloImg.width(); ++x) {
                const int a = (qAlpha(line[x]) * 200) / 255;
                line[x] = a ? qRgba((248 * a) / 255, (250 * a) / 255, (252 * a) / 255, a) : 0;
            }
        }
        QPixmap halo = QPixmap::fromImage(haloImg);
        halo.setDevicePixelRatio(static_cast<qreal>(kDpr));

        QPixmap combined(kLogicalSize * kDpr, kLogicalSize * kDpr);
        combined.fill(Qt::transparent);
        combined.setDevicePixelRatio(static_cast<qreal>(kDpr));
        {
            QPainter painter(&combined);
            painter.setRenderHint(QPainter::Antialiasing, true);
            static const QPointF offsets[] = {
                {-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-0.75, -0.75}, {0.75, -0.75}, {-0.75, 0.75}, {0.75, 0.75}
            };
            for (const QPointF& off : offsets) painter.drawPixmap(off, halo);
            painter.drawPixmap(QPointF(0, 0), base);
        }
        return QCursor(combined, 28, 10);
    }
    return QCursor(Qt::CrossCursor);
}

void SchematicScissorsTool::mousePressEvent(QMouseEvent* event) {
    if (!view() || !view()->scene()) return;

    if (event->button() == Qt::LeftButton) {
        QPointF scenePos = view()->mapToScene(event->pos());
        QGraphicsItem* hit = view()->itemAt(event->pos());
        
        if (!hit) {
            // Start rubber band selection
            m_rubberBandActive = true;
            m_rubberBandOrigin = scenePos;
            
            if (m_rubberBandItem) {
                view()->scene()->removeItem(m_rubberBandItem);
                delete m_rubberBandItem;
            }
            
            m_rubberBandItem = new QGraphicsRectItem();
            QColor selColor = Qt::red;
            if (ThemeManager::theme()) selColor = ThemeManager::theme()->selectionBox();
            
            QColor fillColor = selColor;
            fillColor.setAlpha(40);
            
            m_rubberBandItem->setPen(QPen(selColor, 1, Qt::DashLine));
            m_rubberBandItem->setBrush(QBrush(fillColor));
            m_rubberBandItem->setZValue(1000);
            view()->scene()->addItem(m_rubberBandItem);
            m_rubberBandItem->setRect(QRectF(m_rubberBandOrigin, QSize(0, 0)));
            event->accept();
            return;
        }

        // Single click cut
        SchematicItem* item = owningSchematicItem(hit);

        if (item) {
            if (view()->undoStack()) {
                view()->undoStack()->push(new RemoveItemCommand(view()->scene(), {item}));
            } else {
                view()->scene()->removeItem(item);
                delete item;
            }
        }
    }
}

void SchematicScissorsTool::mouseMoveEvent(QMouseEvent* event) {
    if (m_rubberBandActive && m_rubberBandItem && view()) {
        QPointF currentPos = view()->mapToScene(event->pos());
        QRectF rect = QRectF(m_rubberBandOrigin, currentPos).normalized();
        m_rubberBandItem->setRect(rect);
        event->accept();
        return;
    }
    SchematicTool::mouseMoveEvent(event);
}

void SchematicScissorsTool::mouseReleaseEvent(QMouseEvent* event) {
    if (m_rubberBandActive && m_rubberBandItem && view()) {
        QRectF rect = m_rubberBandItem->rect();
        
        QList<QGraphicsItem*> itemsInRect = view()->scene()->items(rect, Qt::IntersectsItemShape);
        QList<SchematicItem*> toRemove;
        for (QGraphicsItem* item : itemsInRect) {
            if (SchematicItem* sItem = owningSchematicItem(item)) {
                toRemove.append(sItem);
            }
        }
        
        if (!toRemove.isEmpty()) {
            if (view()->undoStack()) {
                view()->undoStack()->push(new RemoveItemCommand(view()->scene(), toRemove));
            } else {
                for (SchematicItem* item : toRemove) {
                    view()->scene()->removeItem(item);
                    delete item;
                }
            }
        }
        
        view()->scene()->removeItem(m_rubberBandItem);
        delete m_rubberBandItem;
        m_rubberBandItem = nullptr;
        m_rubberBandActive = false;
        event->accept();
    }
    SchematicTool::mouseReleaseEvent(event);
}
