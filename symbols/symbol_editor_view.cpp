/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_editor_view.h"
#include "theme_manager.h"
#include <QScrollBar>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <QKeyEvent>
#include <QGraphicsItem>
#include <QPen>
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

SymbolEditorView::SymbolEditorView(QWidget* parent)
    : QGraphicsView(parent) {
    setRenderHint(QPainter::Antialiasing);
    setDragMode(QGraphicsView::NoDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorUnderMouse);
    setMouseTracking(true);
    setViewportUpdateMode(QGraphicsView::FullViewportUpdate);
    setFocusPolicy(Qt::StrongFocus);
    setInteractive(true);
    
    // Require items to be fully contained in the rubber band to be selected.
    // This allows selecting tiny items inside larger ones.
    setRubberBandSelectionMode(Qt::ContainsItemShape);

    PCBTheme* theme = ThemeManager::theme();
    setBackgroundBrush(QBrush(theme ? theme->canvasBackground() : QColor(30, 30, 30)));
    // Start more zoomed-in for easier initial symbol editing.
    scale(1.5, 1.5);

}

void SymbolEditorView::setCurrentTool(int tool) {
    m_currentTool = tool;
    
    // Tools: Select=0, Line=1, Rect=2, Circle=3, Arc=4, Text=5, Pin=6, Polygon=7, Erase=8, ZoomArea=9, Anchor=10, Bezier=11, Image=12, Pen=13
    if (tool == 6) {
        // Pin tool: specialized crosshair for precision
        setCursor(Qt::CrossCursor);
    } else if ((tool >= 1 && tool <= 5) || tool == 7 || tool == 11 || tool == 12) {
        // General drawing tools: use pencil cursor
        QPixmap pixmap(":/icons/cursor_pencil.svg");
        setCursor(QCursor(pixmap.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation), 0, 23));
    } else if (tool == 8) {
        // Erase tool: use eraser cursor
        QPixmap pixmap(":/icons/cursor_eraser.svg");
        setCursor(QCursor(pixmap.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation), 7, 19));
    } else if (tool == 13) {
        // Pen tool: Figma-style pen cursor
        QPixmap pixmap(":/icons/tool_pen.svg");
        setCursor(QCursor(pixmap.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation), 2, 2));
    } else {
        // Default / Select / Zoom / Anchor
        setCursor(Qt::ArrowCursor);
    }
}

void SymbolEditorView::drawBackground(QPainter* painter, const QRectF& rect) {
    PCBTheme* theme = ThemeManager::theme();
    QColor bgColor = theme ? theme->canvasBackground() : QColor(30, 30, 30);
    painter->fillRect(rect, bgColor);
    
    // Safety check: if grid is too small or viewport is too large, skip fine grid
    qreal fineGrid = m_gridSize;
    if (fineGrid < 0.5) fineGrid = 10.0; // Default fallback if corrupted
    
    // Determine how many lines would be drawn
    qreal horizontalLines = rect.height() / fineGrid;
    qreal verticalLines = rect.width() / fineGrid;
    
    // If we'd draw more than 500 lines, only draw major grid to prevent hang
    bool drawFine = (horizontalLines < 500 && verticalLines < 500);
    // Use denser major blocks so symbol proportions are easier to judge while drawing.
    qreal majorGrid = fineGrid * 5;
    
    qreal startX = std::floor(rect.left() / (drawFine ? fineGrid : majorGrid)) * (drawFine ? fineGrid : majorGrid);
    qreal startY = std::floor(rect.top() / (drawFine ? fineGrid : majorGrid)) * (drawFine ? fineGrid : majorGrid);
    
    // Detect dark vs light theme by canvas luminance
    bool isDark = bgColor.lightnessF() < 0.5;

    QColor subColor = isDark ? QColor(115, 126, 146) : QColor(148, 163, 184);
    QColor mainColor = isDark ? QColor(156, 168, 190) : QColor(100, 116, 139);

    const qreal majorStartX = std::floor(rect.left() / majorGrid) * majorGrid;
    const qreal majorStartY = std::floor(rect.top()  / majorGrid) * majorGrid;

    // ---- Minor & major grid lines (only when GridStyle::Lines) ----
    if (m_gridStyle == GridStyle::Lines) {
        QColor lineSub = subColor;
        lineSub.setAlpha(isDark ? 34 : 52);
        QColor lineMain = mainColor;
        lineMain.setAlpha(isDark ? 68 : 92);

        QPen minorPen(lineSub, 0.0);
        minorPen.setCosmetic(true);
        QPen majorPen(lineMain, 0.0);
        majorPen.setCosmetic(true);

        if (drawFine) {
            painter->setPen(minorPen);
            for (qreal y = startY; y < rect.bottom(); y += fineGrid) {
                if (!qFuzzyIsNull(std::fmod(std::abs(y), majorGrid)))
                    painter->drawLine(QLineF(rect.left(), y, rect.right(), y));
            }
            for (qreal x = startX; x < rect.right(); x += fineGrid) {
                if (!qFuzzyIsNull(std::fmod(std::abs(x), majorGrid)))
                    painter->drawLine(QLineF(x, rect.top(), x, rect.bottom()));
            }
        }

        painter->setPen(majorPen);
        for (qreal y = majorStartY; y < rect.bottom(); y += majorGrid)
            painter->drawLine(QLineF(rect.left(), y, rect.right(), y));
        for (qreal x = majorStartX; x < rect.right(); x += majorGrid)
            painter->drawLine(QLineF(x, rect.top(), x, rect.bottom()));
    }

    // ---- Precision micro-dots at grid intersections (cosmetic pixel sizes) ----
    if (m_gridStyle == GridStyle::Dots) {
        painter->setBrush(Qt::NoBrush);
        const qreal viewScale = std::abs(transform().m11());
        const qreal gridPixelSpacing = fineGrid * viewScale;

        if (gridPixelSpacing >= 10.0) {
            QColor dotSub = subColor;
            dotSub.setAlpha(isDark ? 66 : 96);
            QPen minorDotPen(dotSub, 1.25, Qt::SolidLine, Qt::RoundCap);
            minorDotPen.setCosmetic(true);
            painter->setPen(minorDotPen);
            for (qreal x = startX; x < rect.right(); x += fineGrid) {
                if (qFuzzyIsNull(std::fmod(std::abs(x), majorGrid))) continue;
                for (qreal y = startY; y < rect.bottom(); y += fineGrid) {
                    if (qFuzzyIsNull(std::fmod(std::abs(y), majorGrid))) continue;
                    painter->drawPoint(QPointF(x, y));
                }
            }

            QColor dotMain = mainColor;
            dotMain.setAlpha(isDark ? 128 : 168);
            QPen majorDotPen(dotMain, 2.0, Qt::SolidLine, Qt::RoundCap);
            majorDotPen.setCosmetic(true);
            painter->setPen(majorDotPen);
            for (qreal x = majorStartX; x < rect.right(); x += majorGrid) {
                for (qreal y = majorStartY; y < rect.bottom(); y += majorGrid) {
                    painter->drawPoint(QPointF(x, y));
                }
            }
        }
    }

    // ---- Restrained precision CAD origin reticle ----
    QColor originColor = theme ? theme->accentColor() : QColor(59, 130, 246);
    originColor.setAlpha(isDark ? 120 : 135);
    QPen originPen(originColor, 1.0);
    originPen.setCosmetic(true);
    painter->setPen(originPen);
    painter->setBrush(Qt::NoBrush);

    const double pxScale = std::abs(transform().m11());
    const qreal armLen = (pxScale > 1e-4) ? (18.0 / pxScale) : 14.0;
    const qreal ringR  = (pxScale > 1e-4) ? (3.5 / pxScale) : 3.0;
    painter->drawLine(QLineF(-armLen, 0, armLen, 0));
    painter->drawLine(QLineF(0, -armLen, 0, armLen));
    painter->drawEllipse(QPointF(0, 0), ringR, ringR);

    if (pxScale > 1e-4) {
        QColor axisColor = originColor;
        axisColor.setAlpha(isDark ? 145 : 160);
        QFont axisFont("Inter", 7, QFont::DemiBold);
        const qreal inv = 1.0 / pxScale;
        painter->save();
        painter->setPen(axisColor);
        painter->setFont(axisFont);
        painter->translate(armLen, 0);
        painter->scale(inv, inv);
        painter->drawText(QPointF(3, 3), QStringLiteral("X"));
        painter->restore();

        painter->save();
        painter->setPen(axisColor);
        painter->setFont(axisFont);
        painter->translate(0, -armLen);
        painter->scale(inv, inv);
        painter->drawText(QPointF(3, -3), QStringLiteral("Y"));
        painter->restore();
    }
}

QPointF SymbolEditorView::snapToGrid(QPointF pos) const {
    if (!m_snapToGrid || m_gridSize <= 0.0) return pos;
    return QPointF(std::round(pos.x() / m_gridSize) * m_gridSize,
                   std::round(pos.y() / m_gridSize) * m_gridSize);
}

void SymbolEditorView::mousePressEvent(QMouseEvent* event) {
     if (event->button() == Qt::MiddleButton) {
         m_isPanning    = true;
         m_lastPanPoint = event->pos();
         setCursor(Qt::ClosedHandCursor);
         event->accept();
         return;
     }

     if (event->button() == Qt::RightButton) {
         Q_EMIT rightClicked();
         event->accept();
         return;
     }

      if (event->button() == Qt::LeftButton) {
          if (m_currentTool == 0) {
              QGraphicsItem* hit = itemAt(event->pos());
              if (QGraphicsItem* handle = findResizeHandleItem(hit)) {
                  m_rectResizeActive = true;
                  Q_EMIT rectResizeStarted(handle->data(1).toString(), snapToGrid(mapToScene(event->pos())));
                  event->accept();
                  return;
              }
          }

          if (m_currentTool > 0) {
              if (m_currentTool == 8) { // Erase tool
                  QGraphicsItem* hit = itemAt(event->pos());
                  if (hit) {
                      Q_EMIT itemErased(hit);
                  }
                  event->accept();
                  return;
              }
              if (m_currentTool == 13) { // Pen tool - allow point/handle selection & manipulation
                  m_penIsDragging = false;
                  m_penPressPos = snapToGrid(mapToScene(event->pos()));
                  m_isDrawing = true;
                  
                  // Check for Alt key to toggle smooth/corner mode
                  bool isAltPressed = (event->modifiers() & Qt::AltModifier);
                  
                  // Emit signal with position and metadata for editor to handle point selection
                  Q_EMIT penClicked(m_penPressPos, -1, isAltPressed ? 1 : 0);
                  
                  event->accept();
                  return;
              }
              m_isDrawing = true;
              m_drawStart = snapToGrid(mapToScene(event->pos()));
              Q_EMIT pointClicked(m_drawStart);
              event->accept();
              return;
          } else {
              // Select tool - check for bezier edit point clicks
              m_bezierEditPressPos = snapToGrid(mapToScene(event->pos()));
              m_bezierHandlePressed = isBezierHandleAt(m_bezierEditPressPos);
              Q_EMIT bezierEditPointClicked(m_bezierEditPressPos);
              m_bezierEditIsDragging = false;
              if (m_bezierHandlePressed) {
                  setDragMode(QGraphicsView::NoDrag);
                  event->accept();
                  return;
              }
              
              m_snapPressPos  = snapToGrid(mapToScene(event->pos()));
              QGraphicsItem* hit = itemAt(event->pos());
              bool isReal = false;
              QGraphicsItem* p = hit;
              while (p) {
                  if (p->data(1).isValid()) { isReal = true; break; }
                  p = p->parentItem();
              }
              setDragMode(isReal ? QGraphicsView::NoDrag
                                 : QGraphicsView::RubberBandDrag);
          }
      }

      QGraphicsView::mousePressEvent(event);
}

void SymbolEditorView::mouseMoveEvent(QMouseEvent* event) {
    QPointF scenePos = mapToScene(event->pos());
    QPointF snapped = snapToGrid(scenePos);
    m_hasMousePos = true;
    m_lastSnappedMousePos = snapped;
    if (m_snapCursorCrosshair) viewport()->update();
    Q_EMIT coordinatesChanged(scenePos);
    Q_EMIT mouseMoved(snapped);

    if (m_rectResizeActive) {
        Q_EMIT rectResizeUpdated(snapToGrid(scenePos));
        event->accept();
        return;
    }

    if (m_isPanning) {
        QPoint delta = event->pos() - m_lastPanPoint;
        m_lastPanPoint = event->pos();
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
        verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
        event->accept();
        return;
    }

    if (m_isDrawing) {
        if (m_currentTool == 13 && m_penIsDragging) { // Pen tool dragging
            Q_EMIT penHandleDragged(snapToGrid(mapToScene(event->pos())));
        } else if (m_currentTool != 13) {
            QPointF rawPos = mapToScene(event->pos());
            QPointF snapped = snapToGrid(rawPos);
            updateDrawGuides(rawPos);
            Q_EMIT lineDragged(m_drawStart, snapped);
        }
        event->accept();
        return;
    }
    
    // Check if we should start pen dragging
    if (m_currentTool == 13 && (event->buttons() & Qt::LeftButton)) {
        QPointF currentPos = mapToScene(event->pos());
        if (QLineF(m_penPressPos, snapToGrid(currentPos)).length() > PEN_DRAG_THRESHOLD) {
            m_penIsDragging = true;
            Q_EMIT penHandleDragged(snapToGrid(currentPos));
        }
    }
    
    // Only drag Bezier edit points when an actual handle was pressed
    if (m_currentTool == 0 && m_bezierHandlePressed && (event->buttons() & Qt::LeftButton)) {
        QPointF currentPos = snapToGrid(mapToScene(event->pos()));
        if (m_bezierEditIsDragging || QLineF(m_bezierEditPressPos, currentPos).length() > PEN_DRAG_THRESHOLD) {
            m_bezierEditIsDragging = true;
            Q_EMIT bezierEditPointDragged(currentPos);
            event->accept();
            return;
        }
    }

    if (m_currentTool == 0 && (event->buttons() & Qt::LeftButton)) {
        updatePinAlignmentGuides();
    } else if (m_showVGuide || m_showHGuide) {
        clearPinAlignmentGuides();
    }

    QGraphicsView::mouseMoveEvent(event);
}

 void SymbolEditorView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_isPanning = false;
        SymbolEditorView::setCurrentTool(m_currentTool);
        event->accept();
        return;
    }

    if (event->button() == Qt::LeftButton) {
        if (m_rectResizeActive) {
            m_rectResizeActive = false;
            Q_EMIT rectResizeFinished(snapToGrid(mapToScene(event->pos())));
            event->accept();
            return;
        }

        if (m_isDrawing) {
            if (m_currentTool == 13) { // Pen tool
                Q_EMIT penPointFinished();
                m_penIsDragging = false;
            } else {
                clearPinAlignmentGuides();
                Q_EMIT drawingFinished(m_drawStart, snapToGrid(mapToScene(event->pos())));
            }
            m_isDrawing = false;
            event->accept();
            return;
        }

        // Finish bezier edit dragging session
        if (m_bezierEditIsDragging) {
            Q_EMIT bezierEditPointFinished();
        }
        const bool wasBezierHandle = m_bezierHandlePressed;
        m_bezierHandlePressed = false;
        m_bezierEditIsDragging = false;
        if (wasBezierHandle) {
            event->accept();
            return;
        }

        if (m_currentTool == 0 && dragMode() != QGraphicsView::RubberBandDrag) {
            QPointF snapEnd = snapToGrid(mapToScene(event->pos()));
            QPointF delta   = snapEnd - m_snapPressPos;
            // Require at least half-grid movement to avoid jitter on simple clicks
            if (qAbs(delta.x()) + qAbs(delta.y()) >= m_gridSize * 0.5
                && scene() && !scene()->selectedItems().isEmpty())
                Q_EMIT itemsMoved(delta);
        }
        setDragMode(QGraphicsView::NoDrag);
        clearPinAlignmentGuides();
    }

    QGraphicsView::mouseReleaseEvent(event);
}

void SymbolEditorView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_currentTool == 13) {
        Q_EMIT penDoubleClicked(snapToGrid(mapToScene(event->pos())));
        event->accept();
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void SymbolEditorView::wheelEvent(QWheelEvent* event) {
    const double factor = (event->angleDelta().y() > 0) ? 1.15 : (1.0 / 1.15);
    applyZoomFactor(factor);
    event->accept();
}

bool SymbolEditorView::applyZoomFactor(qreal factor) {
    if (factor <= 0.0) return false;
    const qreal current = std::abs(transform().m11());
    if (current <= 0.0) return false;
    const qreal target = current * factor;
    if (target < m_minZoom || target > m_maxZoom) return false;
    scale(factor, factor);
    notifyZoomChanged();
    return true;
}

void SymbolEditorView::zoomByFactor(qreal factor) {
    applyZoomFactor(factor);
}

void SymbolEditorView::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        if (m_isDrawing || m_rectResizeActive) {
            Q_EMIT rightClicked();
            event->accept();
            return;
        }
        Q_EMIT rightClicked();
        event->ignore();
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

void SymbolEditorView::contextMenuEvent(QContextMenuEvent* event) {
    Q_EMIT contextMenuRequested(event->pos());
}

void SymbolEditorView::drawForeground(QPainter* painter, const QRectF& rect) {
    QGraphicsView::drawForeground(painter, rect);
    const bool drawCrosshair = m_snapCursorCrosshair && m_hasMousePos;
    if (m_showVGuide || m_showHGuide || drawCrosshair) {
    QColor guideColor = QColor(239, 68, 68); // Red for high visibility
    guideColor.setAlpha(220);

    QPen guidePen(guideColor, 0.0, Qt::SolidLine);
    guidePen.setCosmetic(true);

    const qreal markerR = 3.5;
    const QPointF cursor = m_guideCursorPos;

    if (m_showVGuide) {
        painter->setPen(guidePen);
        painter->drawLine(QLineF(m_vGuideX, rect.top(), m_vGuideX, rect.bottom()));

        // Mark anchor points on this vertical guide
        painter->setBrush(guideColor);
        for (const QPointF& anchor : m_guideAnchors) {
            if (qAbs(anchor.x() - m_vGuideX) < 0.01)
                painter->drawEllipse(anchor, markerR, markerR);
        }

        // Draw cursor cross-mark on guide
        if (!cursor.isNull()) {
            painter->setPen(QPen(guideColor, 0));
            painter->drawEllipse(QPointF(m_vGuideX, cursor.y()), markerR * 1.2, markerR * 1.2);
        }
    }
    if (m_showHGuide) {
        painter->setPen(guidePen);
        painter->drawLine(QLineF(rect.left(), m_hGuideY, rect.right(), m_hGuideY));

        painter->setBrush(guideColor);
        for (const QPointF& anchor : m_guideAnchors) {
            if (qAbs(anchor.y() - m_hGuideY) < 0.01)
                painter->drawEllipse(anchor, markerR, markerR);
        }

        if (!cursor.isNull()) {
            painter->setPen(QPen(guideColor, 0));
            painter->drawEllipse(QPointF(cursor.x(), m_hGuideY), markerR * 1.2, markerR * 1.2);
        }
    }

    if (m_snapCursorCrosshair && m_hasMousePos) {
        QColor c(34, 197, 94);
        c.setAlpha(220);
        QPen p(c, 0.0, Qt::DashLine);
        p.setCosmetic(true);
        painter->setPen(p);
        const qreal x = m_lastSnappedMousePos.x();
        const qreal y = m_lastSnappedMousePos.y();
        painter->drawLine(QLineF(x, rect.top(), x, rect.bottom()));
        painter->drawLine(QLineF(rect.left(), y, rect.right(), y));
        painter->setPen(QPen(c, 0.0));
        painter->setBrush(QColor(c.red(), c.green(), c.blue(), 90));
        const qreal r = qMax<qreal>(2.5, m_gridSize * 0.12);
        painter->drawEllipse(QPointF(x, y), r, r);
    }
    } // end guides/crosshair

    // CAD Edge Rulers (20px top X ruler + 28px left Y ruler)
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
        const double pxPerUnit = std::abs(transform().m11());
        const QPointF cursorVp = mapFromScene(m_lastSnappedMousePos);

        static constexpr double kSteps[] = {5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0};
        double majorStep = 1000.0;
        for (double s : kSteps) {
            if (s * pxPerUnit >= 48.0) { majorStep = s; break; }
        }
        double minorStep = majorStep / 5.0;
        if (minorStep * pxPerUnit < 6.0) minorStep = majorStep / 2.0;

        painter->save();
        painter->resetTransform();
        painter->setRenderHint(QPainter::Antialiasing, false);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        QFont rulerFont("Monospace", 7);
        rulerFont.setStyleHint(QFont::TypeWriter);
        painter->setFont(rulerFont);

        painter->fillRect(QRect(kRulerLeft, 0, vw - kRulerLeft, kRulerTop), rulerBg);
        painter->fillRect(QRect(0, kRulerTop, kRulerLeft, vh - kRulerTop), rulerBg);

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
                painter->drawText(ix + 3, 11, QString::number(qRound(cleanX)));
            }
        }
        if (m_hasMousePos && cursorVp.x() >= kRulerLeft && cursorVp.x() <= vw) {
            const int cx = qRound(cursorVp.x());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(cx, 0, cx, kRulerTop - 1);
        }
        painter->restore();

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
                painter->drawText(0, 0, QString::number(qRound(cleanY)));
                painter->restore();
            }
        }
        if (m_hasMousePos && cursorVp.y() >= kRulerTop && cursorVp.y() <= vh) {
            const int cy = qRound(cursorVp.y());
            painter->setPen(QPen(accentColor, 2));
            painter->drawLine(0, cy, kRulerLeft - 1, cy);
        }
        painter->restore();

        painter->fillRect(QRect(0, 0, kRulerLeft, kRulerTop), cornerBg);
        painter->setPen(labelColor);
        painter->drawText(QRect(0, 0, kRulerLeft, kRulerTop), Qt::AlignCenter, QStringLiteral("mil"));
        painter->setPen(rulerBorder);
        painter->drawLine(0, kRulerTop - 1, vw, kRulerTop - 1);
        painter->drawLine(kRulerLeft - 1, 0, kRulerLeft - 1, vh);
        painter->restore();
    }
}

void SymbolEditorView::updatePinAlignmentGuides() {
    if (!scene()) return;

    QList<QGraphicsItem*> selected = scene()->selectedItems();
    QList<QPointF> selectedPins;
    QList<QPointF> otherPins;

    auto pinPoint = [](QGraphicsItem* item) -> QPointF {
        const qreal px = item->data(3).toDouble();
        const qreal py = item->data(4).toDouble();
        return item->mapToScene(QPointF(px, py));
    };

    for (QGraphicsItem* it : scene()->items()) {
        if (!it) continue;
        if (it->data(2).toString() != "pin") continue;
        if (it->isSelected()) selectedPins.append(pinPoint(it));
        else otherPins.append(pinPoint(it));
    }

    if (selectedPins.isEmpty() || otherPins.isEmpty()) {
        clearPinAlignmentGuides();
        return;
    }

    const qreal threshold = qMax<qreal>(2.0, m_gridSize * 0.4);
    qreal bestDx = threshold + 1.0;
    qreal bestDy = threshold + 1.0;
    bool foundX = false;
    bool foundY = false;
    qreal targetX = 0.0;
    qreal targetY = 0.0;

    for (const QPointF& sp : selectedPins) {
        for (const QPointF& op : otherPins) {
            const qreal dx = qAbs(sp.x() - op.x());
            if (dx < bestDx && dx <= threshold) {
                bestDx = dx;
                targetX = op.x();
                foundX = true;
            }
            const qreal dy = qAbs(sp.y() - op.y());
            if (dy < bestDy && dy <= threshold) {
                bestDy = dy;
                targetY = op.y();
                foundY = true;
            }
        }
    }

    m_showVGuide = foundX;
    m_showHGuide = foundY;
    m_vGuideX = targetX;
    m_hGuideY = targetY;
    viewport()->update();
}

void SymbolEditorView::clearPinAlignmentGuides() {
    if (!m_showVGuide && !m_showHGuide) return;
    m_showVGuide = false;
    m_showHGuide = false;
    m_guideCursorPos = QPointF();
    viewport()->update();
}

void SymbolEditorView::setGuideAnchorPoints(const QList<QPointF>& points) {
    m_guideAnchors = points;
}

void SymbolEditorView::updateDrawGuides(const QPointF& rawCursor) {
    m_showVGuide = false;
    m_showHGuide = false;
    m_guideCursorPos = rawCursor;

    if (m_guideAnchors.isEmpty()) {
        viewport()->update();
        return;
    }

    // Use a generous threshold in scene units — equivalent to ~6px on screen
    const qreal viewScale = std::abs(transform().m11());
    const qreal threshold = (viewScale > 0.01) ? (6.0 / viewScale) : m_gridSize;

    // Best match for vertical / horizontal alignment
    qreal bestDistX = threshold;
    qreal bestDistY = threshold;
    bool foundX = false;
    bool foundY = false;
    qreal guideX = 0.0;
    qreal guideY = 0.0;

    for (const QPointF& anchor : m_guideAnchors) {
        // Skip anchors that are the draw start point (avoid self-alignment)
        if (m_isDrawing && QLineF(rawCursor, anchor).length() < m_gridSize * 0.3)
            continue;

        const qreal distX = qAbs(rawCursor.x() - anchor.x());
        if (distX < bestDistX) {
            bestDistX = distX;
            guideX = anchor.x();
            foundX = true;
        }
        const qreal distY = qAbs(rawCursor.y() - anchor.y());
        if (distY < bestDistY) {
            bestDistY = distY;
            guideY = anchor.y();
            foundY = true;
        }
    }

    m_showVGuide = foundX;
    m_showHGuide = foundY;
    if (foundX) m_vGuideX = guideX;
    if (foundY) m_hGuideY = guideY;
    viewport()->update();
}
