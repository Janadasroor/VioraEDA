/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCB_COMPONENT_TOOL_H
#define PCB_COMPONENT_TOOL_H

#include "pcb_tool.h"
#include <QCursor>
#include <QString>

class PCBComponentTool : public PCBTool {
    Q_OBJECT

public:
    explicit PCBComponentTool(QObject* parent = nullptr);
    ~PCBComponentTool() override;

    QCursor cursor() const override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void activate(class PCBView* view) override;
    void deactivate() override;

    void setComponentType(const QString& type);
    QString componentType() const { return m_componentType; }

private:
    void updatePreview();
    void clearPreview();

    QString m_componentType;
    class PCBItem* m_previewItem;
    class QGraphicsScene* m_previewScene = nullptr;
};

#endif // PCB_COMPONENT_TOOL_H
