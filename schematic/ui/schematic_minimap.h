/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SCHEMATIC_MINIMAP_H
#define SCHEMATIC_MINIMAP_H

#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsRectItem>
#include <QPointer>

class SchematicView;

class SchematicMiniMap : public QGraphicsView {
    Q_OBJECT
public:
    explicit SchematicMiniMap(SchematicView* parentView, QWidget* parent = nullptr);
    ~SchematicMiniMap() override;

    void updateViewportRect();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void syncToMainView(const QPoint& pos);

    QPointer<SchematicView> m_mainView;
    QGraphicsRectItem* m_viewportRectItem = nullptr;
    bool m_isDragging;
};

#endif // SCHEMATIC_MINIMAP_H
