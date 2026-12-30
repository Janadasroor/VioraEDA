/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef FOOTPRINT_EDITOR_VIEW_H
#define FOOTPRINT_EDITOR_VIEW_H

#include <QGraphicsView>
#include <QMouseEvent>
#include <QWheelEvent>

class FootprintEditorView : public QGraphicsView {
    Q_OBJECT
    
public:
    explicit FootprintEditorView(QWidget* parent = nullptr);
    
    void setCurrentTool(int tool) { m_currentTool = tool; }
    int currentTool() const { return m_currentTool; }
    
    QPointF snapToGrid(QPointF pos) const;
    qreal gridSize() const { return m_gridSize; }
    void setGridSize(qreal size);
    
    void setSnapToGrid(bool enabled) { m_snapToGrid = enabled; update(); }
    bool snapToGridEnabled() const { return m_snapToGrid; }
    void setCrosshairEnabled(bool enabled) { m_crosshairEnabled = enabled; viewport()->update(); }
    bool isCrosshairEnabled() const { return m_crosshairEnabled; }
    double zoomPercent() const { return transform().m11() * 10.0; }
    void notifyZoomChanged() { emit zoomChanged(zoomPercent()); viewport()->update(); }
    
signals:
    void toolCancelled();
    void pointClicked(QPointF scenePos);
    void mouseMoved(QPointF scenePos);
    void lineDragged(QPointF start, QPointF end);
    void drawingFinished(QPointF start, QPointF end);
    void rectResizeStarted(const QString& corner, QPointF scenePos);
    void rectResizeUpdated(QPointF scenePos);
    void rectResizeFinished(QPointF scenePos);
    void contextMenuRequested(QPoint pos);
    void originDragFinished(QPointF scenePos);
    void zoomChanged(double percent);
    
protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void drawForeground(QPainter* painter, const QRectF& rect) override;

private:
    QPointF effectiveScenePos(const QPoint& viewPos, Qt::KeyboardModifiers modifiers) const;
    int m_currentTool;
    qreal m_gridSize;
    bool m_isPanning;
    bool m_isDrawing;
    bool m_isMeasuring;
    bool m_rectResizeActive = false;
    bool m_originDragActive = false;
    QPoint m_lastPanPoint;
    QPointF m_drawStart;
    QPointF m_measureCurrent;
    QPointF m_originDragPos;
    QPointF m_cursorScenePos;
    bool m_snapToGrid;
    bool m_crosshairEnabled = false;
};

#endif // FOOTPRINT_EDITOR_VIEW_H
