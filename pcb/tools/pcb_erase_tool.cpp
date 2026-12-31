/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_erase_tool.h"
#include "pcb_view.h"
#include "../items/pcb_item.h"
#include "pcb_commands.h"
#include <QGraphicsScene>
#include <QUndoStack>
#include <QPainter>
#include <QSvgRenderer>

PCBEraseTool::PCBEraseTool(QObject* parent)
    : PCBTool("Erase", parent) {
}

QCursor PCBEraseTool::cursor() const {
    constexpr int kLogicalSize = 32;
    constexpr int kDpr = 2;
    QSvgRenderer renderer(QStringLiteral(":/icons/tool_erase.svg"));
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
        return QCursor(combined, 1, 30);
    }
    return QCursor(Qt::CrossCursor);
}

void PCBEraseTool::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        event->ignore(); // Let PCBView return to Select tool
        return;
    }
    PCBTool::keyPressEvent(event);
}

void PCBEraseTool::mousePressEvent(QMouseEvent* event) {
    if (!view() || !view()->scene()) return;

    if (event->button() == Qt::RightButton) {
        event->ignore(); // Let PCBView return to Select tool
        return;
    }

    if (event->button() == Qt::LeftButton) {
        QGraphicsItem* hit = view()->itemAt(event->pos());
        if (hit) {
            // Find the top-most selectable PCBItem
            PCBItem* pcbItem = nullptr;
            QGraphicsItem* current = hit;
            while (current) {
                if (PCBItem* candidate = dynamic_cast<PCBItem*>(current)) {
                    if (candidate->flags() & QGraphicsItem::ItemIsSelectable) {
                        pcbItem = candidate;
                    }
                }
                current = current->parentItem();
            }

            if (pcbItem && !pcbItem->isLocked()) {
                if (view()->undoStack()) {
                    view()->undoStack()->push(new PCBRemoveItemCommand(view()->scene(), {pcbItem}));
                } else {
                    view()->scene()->removeItem(pcbItem);
                    delete pcbItem;
                }
            }
        }
        event->accept();
    }
}
