/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_tool.h"
#include "schematic_view.h"

SchematicTool::SchematicTool(const QString& name, QObject* parent)
    : QObject(parent), m_name(name), m_view(nullptr) {
}

SchematicTool::~SchematicTool() = default;

void SchematicTool::ensureView(SchematicView* view) {
    if (m_view.data() != view) m_view = view;
}

SchematicView* SchematicTool::view() const {
    return m_view.data();
}

void SchematicTool::setView(SchematicView* view) {
    m_view = view;
}

void SchematicTool::activate(SchematicView* view) {
    m_view = view;
}

void SchematicTool::deactivate() {
    m_view = nullptr;
}

QPointF SchematicTool::snapPoint(QPointF scenePos) {
    if (m_view) {
        return m_view->snapToGrid(scenePos);
    }
    return scenePos;
}
