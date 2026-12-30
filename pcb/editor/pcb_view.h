/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCBVIEW_H
#define PCBVIEW_H

#include <QGraphicsView>
#include <QMouseEvent>
#include <QContextMenuEvent>
#include <QScrollBar>
#include <cmath>
#include "pcb_tool.h"

#include <QUndoStack>

class PCBView : public QGraphicsView {
    Q_OBJECT

public:
    PCBView(QWidget *parent = nullptr);
    ~PCBView();

    // Tool management
    void setCurrentTool(const QString& toolName);
    void setCurrentTool(PCBTool* tool);
    PCBTool* currentTool() const { return m_currentTool.data(); }
    QStringList availableTools() const;

    // Undo/Redo
    void setUndoStack(QUndoStack* stack) { m_undoStack = stack; }
    QUndoStack* undoStack() const { return m_undoStack; }

    QPointF snapToGrid(QPointF pos);
    bool isSnappedToPad(QPointF scenePos);
    void setSnapToGrid(bool enabled) { m_snapToGrid = enabled; update(); }
    bool snapToGridEnabled() const { return m_snapToGrid; }

    void setGridSize(double size) { m_gridSize = size; update(); }
    double gridSize() const { return m_gridSize; }

    void setShowRulers(bool enabled) { m_showRulers = enabled; viewport()->update(); }
    bool showRulers() const { return m_showRulers; }
    void setShowMinimap(bool enabled) { m_showMinimap = enabled; viewport()->update(); }
    bool showMinimap() const { return m_showMinimap; }
    void setShowCrosshair(bool enabled) { m_showCrosshair = enabled; viewport()->update(); }
    bool showCrosshair() const { return m_showCrosshair; }
    void setDisplayMil(bool mil) { m_displayMil = mil; viewport()->update(); }
    bool displayMil() const { return m_displayMil; }
    void invalidateMinimap() { m_minimapDirty = true; viewport()->update(); }

signals:
    void coordinatesChanged(QPointF pos);
    void toolChanged(const QString& toolName);
    void selectionChanged();
    void statusMessage(const QString& msg);

protected:
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void drawBackground(QPainter *painter, const QRectF &rect) override;
    void drawForeground(QPainter *painter, const QRectF &rect) override;

private slots:
    void handleAutoScroll();

private:
    bool m_isPanning;
    QPoint m_lastPanPoint;
    double m_zoomFactor;
    double m_gridSize;

    QPointer<PCBTool> m_currentTool;
    QUndoStack* m_undoStack;
    bool m_snapToGrid;

    QTimer* m_autoScrollTimer;
    QPoint m_autoScrollDelta;

    void updateAutoScroll(const QPoint& pos);
    void stopAutoScroll();
    QRectF minimapRect() const;
    bool panToMinimapPos(const QPoint& vpPos);
    void ensureMinimapCache();

    bool m_showRulers = true;
    bool m_showMinimap = true;
    bool m_showCrosshair = false;
    bool m_displayMil = false;
    bool m_hasCursorPos = false;
    QPoint m_cursorViewportPos;
    bool m_isMinimapDragging = false;
    bool m_minimapDirty = true;
    int m_minimapItemCount = -1;
    QRectF m_minimapSceneBounds;
    QPixmap m_minimapCache;
};

#endif // PCBVIEW_H
