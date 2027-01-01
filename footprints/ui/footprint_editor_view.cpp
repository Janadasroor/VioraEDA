/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_editor_view.h"
#include "../footprint_editor.h"
#include "../items/footprint_primitive_item.h"
#include "theme_manager.h"
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QAbstractGraphicsShapeItem>
#include <QScrollBar>
#include <cmath>

namespace {
QGraphicsItem* findResizeHandleItem(QGraphicsItem* item) {
    while (item) {
        if (item->data(0).toString() == "resize_handle") return item;
        item = item->parentItem();
    }
    return nullptr;
}
}

FootprintEditorView::FootprintEditorView(QWidget* parent)
    : QGraphicsView(parent), m_currentTool(0), m_gridSize(1.27), // 1.27mm (50mil) default
      m_isPanning(false), m_isDrawing(false), m_isMeasuring(false), m_snapToGrid(true)
{
    setRenderHint(QPainter::Antialiasing);
    setRenderHint(QPainter::TextAntialiasing);
    setRenderHint(QPainter::SmoothPixmapTransform);
    setDragMode(QGraphicsView::NoDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setBackgroundBrush(QBrush(ThemeManager::theme() ? ThemeManager::theme()->canvasBackground() : QColor(18, 18, 18)));
    scale(10.0, 10.0); // improved zoom level for mm units
}

void FootprintEditorView::setCurrentTool(int tool) {
    m_currentTool = tool;
    m_isDrawing = false;
    m_isMeasuring = false;
    m_rectResizeActive = false;
    m_originDragActive = false;
    viewport()->update();
}

void FootprintEditorView::setGridSize(qreal size) {
    m_gridSize = size;
    update(); // Redraw
}

QPointF FootprintEditorView::effectiveScenePos(const QPoint& viewPos, Qt::KeyboardModifiers modifiers) const {
    const QPointF rawScenePos = mapToScene(viewPos);
    if (modifiers & Qt::AltModifier) {
        return rawScenePos;
    }
    return snapToGrid(rawScenePos);
}

QPointF FootprintEditorView::snapToGrid(QPointF pos) const {
    if (!scene()) return pos;

    // Priority 1: Snap to existing pad centers (Always enabled for precision)
    const qreal snapRadius = 1.0; // mm
    QList<QGraphicsItem*> items = scene()->items(QRectF(pos.x() - snapRadius, pos.y() - snapRadius,
                                                        snapRadius * 2.0, snapRadius * 2.0));
    for (auto* item : items) {
        if (auto* pad = dynamic_cast<Flux::Item::FootprintPadItem*>(item)) {
            const QPointF center(pad->model().data.value("x").toDouble(),
                                 pad->model().data.value("y").toDouble());
            if (QLineF(pos, center).length() <= snapRadius) {
                return center;
            }
        }
    }

    // Priority 2: Standard Grid Snapping (if enabled)
    if (!m_snapToGrid || m_gridSize <= 0.0) return pos;

    qreal x = std::round(pos.x() / m_gridSize) * m_gridSize;
    qreal y = std::round(pos.y() / m_gridSize) * m_gridSize;
    return QPointF(x, y);
}

void FootprintEditorView::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_isPanning = true;
        m_lastPanPoint = event->pos();
        setCursor(Qt::ClosedHandCursor);
        return;
    }

    if (event->button() == Qt::RightButton) {
        // Cancel current tool
        if (m_currentTool != 0) { // Assuming 0 is Select
             m_isDrawing = false;
             m_isMeasuring = false;
             viewport()->update();
             emit toolCancelled();
             return;
        }
    }

    if (event->button() == Qt::LeftButton) {
        if (m_currentTool == 0) {
            const qreal originDistancePx = QLineF(mapFromScene(QPointF(0, 0)), event->pos()).length();
            QGraphicsItem* underCursor = itemAt(event->pos());
            const bool selectableUnderCursor = underCursor && (underCursor->flags() & QGraphicsItem::ItemIsSelectable);
            if (originDistancePx <= 14.0 && !selectableUnderCursor) {
                m_originDragActive = true;
                m_originDragPos = effectiveScenePos(event->pos(), event->modifiers());
                viewport()->update();
                event->accept();
                return;
            }
        }

        if (m_currentTool == 0) {
            if (QGraphicsItem* handle = findResizeHandleItem(itemAt(event->pos()))) {
                m_rectResizeActive = true;
                emit rectResizeStarted(handle->data(1).toString(), effectiveScenePos(event->pos(), event->modifiers()));
                event->accept();
                return;
            }
        }

        QPointF scenePos = effectiveScenePos(event->pos(), event->modifiers());
        
        if (m_currentTool == 0) { // Select
            QGraphicsView::mousePressEvent(event);
        } else {
            m_isDrawing = true;
            m_drawStart = scenePos;
            if (m_currentTool == FootprintEditor::Measure) {
                m_measureCurrent = scenePos;
            }
            emit pointClicked(scenePos);
        }
    }
}

void FootprintEditorView::mouseMoveEvent(QMouseEvent* event) {
    m_cursorScenePos = mapToScene(event->pos());
    viewport()->update();

    if (m_isPanning) {
        QPoint delta = event->pos() - m_lastPanPoint;
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        m_lastPanPoint = event->pos();
        return;
    }

    QPointF scenePos = effectiveScenePos(event->pos(), event->modifiers());
    emit mouseMoved(scenePos);

    if (m_isDrawing) {
         if (m_currentTool == FootprintEditor::Measure) {
             m_measureCurrent = scenePos;
             viewport()->update(); // Trigger redraw
         }
         emit lineDragged(m_drawStart, scenePos);
    }
    if (m_originDragActive) {
        m_originDragPos = scenePos;
        viewport()->update();
        event->accept();
        return;
    }
    if (m_rectResizeActive) {
        emit rectResizeUpdated(scenePos);
        event->accept();
        return;
    }
    
    QGraphicsView::mouseMoveEvent(event);
}

void FootprintEditorView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_isPanning = false;
        setCursor(Qt::ArrowCursor);
        return;
    }

    if (event->button() == Qt::LeftButton && m_isDrawing) {
        m_isDrawing = false;
        QPointF scenePos = effectiveScenePos(event->pos(), event->modifiers());
        emit drawingFinished(m_drawStart, scenePos);
        viewport()->update();
    }
    if (event->button() == Qt::LeftButton && m_originDragActive) {
        m_originDragActive = false;
        m_originDragPos = effectiveScenePos(event->pos(), event->modifiers());
        emit originDragFinished(m_originDragPos);
        viewport()->update();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_rectResizeActive) {
        m_rectResizeActive = false;
        emit rectResizeFinished(effectiveScenePos(event->pos(), event->modifiers()));
        event->accept();
        return;
    }
    
    QGraphicsView::mouseReleaseEvent(event);
}

void FootprintEditorView::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        // Zoom clamped between 0.5 and 500.0
        double scaleFactor = 1.15;
        if (event->angleDelta().y() < 0) scaleFactor = 1.0 / scaleFactor;
        const double currentScale = std::abs(transform().m11());
        const double nextScale = currentScale * scaleFactor;
        constexpr double kMinScale = 0.5;
        constexpr double kMaxScale = 500.0;
        if (nextScale < kMinScale) {
            if (currentScale > 1e-9) scaleFactor = kMinScale / currentScale;
            else return;
        } else if (nextScale > kMaxScale) {
            if (currentScale > 1e-9) scaleFactor = kMaxScale / currentScale;
            else return;
        }
        scale(scaleFactor, scaleFactor);
        notifyZoomChanged();
    } else {
        QGraphicsView::wheelEvent(event);
    }
}

void FootprintEditorView::drawBackground(QPainter* painter, const QRectF& rect) {
    PCBTheme* theme = ThemeManager::theme();
    const QColor canvasColor = theme ? theme->canvasBackground() : QColor(14, 15, 17);
    const QColor minorGridColor = theme ? theme->gridSecondary() : QColor(40, 42, 48);
    const QColor majorGridColor = theme ? theme->gridPrimary() : QColor(60, 64, 72);
    const QColor originColor = theme ? theme->accentColor() : QColor(0, 200, 255, 160);

    painter->fillRect(rect, canvasColor);

    if (m_gridSize <= 1e-6) return;
    
    // Draw major and minor grid lines
    const qreal fineGrid = m_gridSize;
    const qreal majorGrid = m_gridSize * 10.0;
    const qreal m11 = std::abs(transform().m11());
    const bool drawMinor = (fineGrid * m11 >= 4.0);
    const bool drawMajor = (majorGrid * m11 >= 4.0);
    const qreal step = drawMinor ? fineGrid : majorGrid;

    if (drawMajor) {
        const qreal startX = std::floor(rect.left() / step) * step;
        const qreal startY = std::floor(rect.top() / step) * step;
        
        QPen minorPen(minorGridColor, 0.0);
        QPen majorPen(majorGridColor, 0.0);
        minorPen.setCosmetic(true);
        majorPen.setCosmetic(true);

        const qreal tol = fineGrid * 0.25;
        // Draw horizontal grid lines
        for (qreal y = startY; y < rect.bottom(); y += step) {
            const qreal rem = std::fmod(std::abs(y), majorGrid);
            if (!drawMinor || rem < tol || std::abs(rem - majorGrid) < tol) {
                painter->setPen(majorPen);
            } else {
                painter->setPen(minorPen);
            }
            painter->drawLine(QLineF(rect.left(), y, rect.right(), y));
        }
        
        // Draw vertical grid lines
        for (qreal x = startX; x < rect.right(); x += step) {
            const qreal rem = std::fmod(std::abs(x), majorGrid);
            if (!drawMinor || rem < tol || std::abs(rem - majorGrid) < tol) {
                painter->setPen(majorPen);
            } else {
                painter->setPen(minorPen);
            }
            painter->drawLine(QLineF(x, rect.top(), x, rect.bottom()));
        }
    }

    // Draw Origin Crosshair
    QPen originPen(originColor);
    originPen.setWidth(0);
    originPen.setCosmetic(true);
    painter->setPen(originPen);
    
    qreal crossSize = majorGrid / 2.0;
    painter->drawLine(QLineF(-crossSize, 0, crossSize, 0));
    painter->drawLine(QLineF(0, -crossSize, 0, crossSize));
    
    // Draw a small circle at origin
    QColor originFill = originColor;
    originFill.setAlpha(80);
    painter->setBrush(originFill);
    painter->drawEllipse(QPointF(0, 0), fineGrid/2.0, fineGrid/2.0);

    // Draw subtle screen-invariant X / Y axis labels near origin
    const double pxScale = transform().m11();
    if (pxScale > 1e-4) {
        painter->save();
        QColor axisLabelColor = originColor;
        axisLabelColor.setAlpha(185);
        painter->setPen(axisLabelColor);
        QFont axisFont("Inter", 8, QFont::DemiBold);
        painter->setFont(axisFont);
        const qreal inv = 1.0 / pxScale;
        painter->translate(crossSize, 0);
        painter->scale(inv, inv);
        painter->drawText(QPointF(4, 3), QStringLiteral("X"));
        painter->restore();

        painter->save();
        painter->setPen(axisLabelColor);
        painter->setFont(axisFont);
        painter->translate(0, -crossSize);
        painter->scale(inv, inv);
        painter->drawText(QPointF(4, -3), QStringLiteral("Y"));
        painter->restore();
    }
}

void FootprintEditorView::drawForeground(QPainter* painter, const QRectF& rect) {
    if (m_crosshairEnabled) {
        painter->save();
        PCBTheme* theme = ThemeManager::theme();
        QColor crossColor = theme ? theme->accentColor() : QColor(99, 102, 241);
        crossColor.setAlpha(110);
        QPen pen(crossColor, 0);
        pen.setCosmetic(true);
        painter->setPen(pen);
        painter->drawLine(QPointF(rect.left(), m_cursorScenePos.y()), QPointF(rect.right(), m_cursorScenePos.y()));
        painter->drawLine(QPointF(m_cursorScenePos.x(), rect.top()), QPointF(m_cursorScenePos.x(), rect.bottom()));
        painter->restore();
    }

    if (m_originDragActive) {
        painter->save();
        QPen dragPen(QColor(16, 185, 129, 220));
        dragPen.setWidth(0);
        dragPen.setCosmetic(true);
        dragPen.setStyle(Qt::DashLine);
        painter->setPen(dragPen);
        painter->setBrush(QColor(16, 185, 129, 70));
        const qreal s = std::max(0.8, m_gridSize * 0.7);
        painter->drawEllipse(m_originDragPos, s, s);
        painter->drawLine(QLineF(QPointF(0, 0), m_originDragPos));
        painter->restore();
    }

    if (m_isDrawing && m_currentTool == FootprintEditor::Measure) {
        painter->save();
        QPointF start = m_drawStart;
        QPointF end = m_measureCurrent;
        
        QPen measurePen(QColor(0, 255, 255, 200)); 
        measurePen.setWidth(0); 
        measurePen.setStyle(Qt::DashLine);
        painter->setPen(measurePen);
        painter->drawLine(start, end);
        
        qreal dist = QLineF(start, end).length();
        qreal dx = end.x() - start.x();
        qreal dy = end.y() - start.y();
        
        QString text = QString("L: %1mm | ΔX: %2 | ΔY: %3")
                       .arg(dist, 0, 'f', 2).arg(dx, 0, 'f', 2).arg(dy, 0, 'f', 2);
        
        double s = transform().m11();
        painter->translate(end + QPointF(5/s, 5/s));
        painter->scale(1.0/s, 1.0/s);
        
        QFont font("Inter", 10, QFont::Bold);
        QFontMetrics fm(font);
        QRect textRect = fm.boundingRect(text).adjusted(-8, -4, 8, 4);
        
        painter->setBrush(QColor(0, 0, 0, 220));
        painter->setPen(QPen(QColor(0, 255, 255, 100), 1));
        painter->drawRoundedRect(textRect, 4, 4);
        
        painter->setPen(Qt::white);
        painter->setFont(font);
        painter->drawText(textRect, Qt::AlignCenter, text);
        painter->restore();
    }

    // CAD Edge Rulers (20px top X ruler + 28px left Y ruler in mm)
    const int vw = viewport()->width();
    const int vh = viewport()->height();
    constexpr int kRulerTop = 20;
    constexpr int kRulerLeft = 28;
    if (vw > kRulerLeft + 40 && vh > kRulerTop + 40) {
        PCBTheme* theme = ThemeManager::theme();
        const bool isLight = theme && theme->type() == PCBTheme::Light;
        const bool isEng = theme && theme->type() == PCBTheme::Engineering;
        const QColor rulerBg     = isLight ? QColor("#f1f5f9") : (isEng ? QColor("#0b1220") : QColor("#16181d"));
        const QColor cornerBg    = isLight ? QColor("#e2e8f0") : (isEng ? QColor("#0f1a2e") : QColor("#1c1f26"));
        const QColor rulerBorder = isLight ? QColor("#cbd5e1") : (isEng ? QColor("#1e3a5f") : QColor("#2e3340"));
        const QColor tickColor   = isLight ? QColor("#94a3b8") : (isEng ? QColor("#334155") : QColor("#4b5563"));
        const QColor majorTick   = isLight ? QColor("#475569") : QColor("#94a3b8");
        const QColor labelColor  = isLight ? QColor("#475569") : QColor("#94a3b8");
        const QColor accentColor = isEng ? QColor("#06b6d4") : (isLight ? QColor("#2563eb") : QColor("#3b82f6"));

        const QPointF topLeftScene = mapToScene(QPoint(kRulerLeft, kRulerTop));
        const QPointF botRightScene = mapToScene(QPoint(vw, vh));
        const double pxPerMm = std::abs(transform().m11());
        const QPointF cursorVp = mapFromScene(m_cursorScenePos);

        static constexpr double kSteps[] = {0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0};
        double majorStep = 100.0;
        for (double s : kSteps) {
            if (s * pxPerMm >= 48.0) { majorStep = s; break; }
        }
        double minorStep = majorStep / 5.0;
        if (minorStep * pxPerMm < 6.0) minorStep = majorStep / 2.0;
        const int decimals = (majorStep < 1.0) ? 1 : 0;

        painter->save();
        painter->resetTransform();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        QFont rulerFont("Monospace", 7);
        rulerFont.setStyleHint(QFont::TypeWriter);
        painter->setFont(rulerFont);

        // Fill ruler strips
        painter->fillRect(QRect(kRulerLeft, 0, vw - kRulerLeft, kRulerTop), rulerBg);
        painter->fillRect(QRect(0, kRulerTop, kRulerLeft, vh - kRulerTop), rulerBg);

        // Top X ruler ticks & labels
        const double xStart = std::floor(topLeftScene.x() / minorStep) * minorStep;
        const double xEnd = botRightScene.x() + minorStep;
        painter->save();
        painter->setClipRect(QRect(kRulerLeft, 0, vw - kRulerLeft, kRulerTop));
        for (double x = xStart; x <= xEnd; x += minorStep) {
            const double vx = mapFromScene(QPointF(x, 0.0)).x();
            if (vx < kRulerLeft - 2 || vx > vw + 2) continue;
            const double rem = std::abs(std::fmod(x, majorStep));
            const bool isMajor = (rem < minorStep * 0.25) || (std::abs(rem - majorStep) < minorStep * 0.25);
            const int ix = qRound(vx);
            painter->setPen(isMajor ? majorTick : tickColor);
            painter->drawLine(ix, isMajor ? 10 : 14, ix, kRulerTop - 1);
            if (isMajor) {
                const double cleanX = (std::abs(x) < 1e-6) ? 0.0 : x;
                painter->setPen(labelColor);
                painter->drawText(ix + 3, 11, QString::number(cleanX, 'f', decimals));
            }
        }
        if (cursorVp.x() >= kRulerLeft && cursorVp.x() <= vw) {
            const int cx = qRound(cursorVp.x());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(cx, 0, cx, kRulerTop - 1);
        }
        painter->restore();

        // Left Y ruler ticks & labels
        const double yStart = std::floor(topLeftScene.y() / minorStep) * minorStep;
        const double yEnd = botRightScene.y() + minorStep;
        painter->save();
        painter->setClipRect(QRect(0, kRulerTop, kRulerLeft, vh - kRulerTop));
        for (double y = yStart; y <= yEnd; y += minorStep) {
            const double vy = mapFromScene(QPointF(0.0, y)).y();
            if (vy < kRulerTop - 2 || vy > vh + 2) continue;
            const double rem = std::abs(std::fmod(y, majorStep));
            const bool isMajor = (rem < minorStep * 0.25) || (std::abs(rem - majorStep) < minorStep * 0.25);
            const int iy = qRound(vy);
            painter->setPen(isMajor ? majorTick : tickColor);
            painter->drawLine(isMajor ? 18 : 22, iy, kRulerLeft - 1, iy);
            if (isMajor) {
                const double cleanY = (std::abs(y) < 1e-6) ? 0.0 : y;
                painter->save();
                painter->translate(12, iy - 3);
                painter->rotate(-90);
                painter->setPen(labelColor);
                painter->drawText(0, 0, QString::number(cleanY, 'f', decimals));
                painter->restore();
            }
        }
        if (cursorVp.y() >= kRulerTop && cursorVp.y() <= vh) {
            const int cy = qRound(cursorVp.y());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(0, cy, kRulerLeft - 1, cy);
        }
        painter->restore();

        // Corner mm badge & crisp 1px borders
        painter->fillRect(QRect(0, 0, kRulerLeft, kRulerTop), cornerBg);
        painter->setPen(labelColor);
        painter->drawText(QRect(0, 0, kRulerLeft, kRulerTop), Qt::AlignCenter, QStringLiteral("mm"));
        painter->setPen(rulerBorder);
        painter->drawLine(0, kRulerTop - 1, vw, kRulerTop - 1);
        painter->drawLine(kRulerLeft - 1, 0, kRulerLeft - 1, vh);
        painter->restore();
    }
}

void FootprintEditorView::contextMenuEvent(QContextMenuEvent* event) {
    emit contextMenuRequested(event->pos());
}
