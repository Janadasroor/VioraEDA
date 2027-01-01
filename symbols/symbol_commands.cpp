/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_commands.h"
#include "symbol_editor.h"
#include "editor/symbol_canvas.h"
#include "editor/symbol_pin_table_panel.h"
#include "ui/symbol_preview_widget.h"
#include <QGraphicsScene>
#include <QLabel>

using Flux::Model::SymbolDefinition;
using Flux::Model::SymbolPrimitive;

// ─────────────────────────────────────────────────────────────────────────────
//  AddPrimitiveCommand
// ─────────────────────────────────────────────────────────────────────────────

AddPrimitiveCommand::AddPrimitiveCommand(QPointer<SymbolEditor> editor,
                                        const SymbolPrimitive& prim,
                                        QGraphicsItem* visual)
    : m_editor(editor), m_prim(prim), m_visual(visual) {
    setText("Add Primitive");
}

AddPrimitiveCommand::~AddPrimitiveCommand() {
    if (m_visual && !m_visual->scene()) {
        delete m_visual;
        m_visual = nullptr;
    }
}

void AddPrimitiveCommand::redo() {
    if (!m_editor || !m_visual || !m_editor->m_canvas || !m_editor->m_canvas->scene()) return;
    const int inheritedCount = qMax(0, m_editor->m_symbol.effectivePrimitives().size() - m_editor->m_symbol.primitives().size());
    m_insertedIndex = m_editor->m_symbol.primitives().size();

    m_editor->m_symbol.addPrimitive(m_prim);
    m_visual->setData(1, inheritedCount + m_insertedIndex);
    m_editor->m_canvas->scene()->addItem(m_visual);
    if (!m_editor->m_canvas->m_drawnItems.contains(m_visual)) {
        m_editor->m_canvas->m_drawnItems.append(m_visual);
    }
    m_editor->m_canvas->updateOverlayLabels();
    m_editor->m_canvas->updateGuideAnchors();
    m_editor->m_canvas->updateResizeHandles();
    m_editor->updateCodePreview();
    if (m_editor->m_statsLabel) {
        m_editor->m_statsLabel->setText(
            QString("Primitives: %1").arg(m_editor->m_symbol.primitives().size()));
    }
    m_editor->updateCanvasHudInfo();
    if (m_editor->m_livePreview) m_editor->m_livePreview->setSymbol(m_editor->m_symbol);
    if (m_editor->m_pinTablePanel) m_editor->m_pinTablePanel->updatePinTable();
}

void AddPrimitiveCommand::undo() {
    if (!m_editor || !m_visual || !m_editor->m_canvas || !m_editor->m_canvas->scene()) return;
    const int inheritedCount = qMax(0, m_editor->m_symbol.effectivePrimitives().size() - m_editor->m_symbol.primitives().size());
    bool ok = false;
    const int effIdx = m_visual->data(1).toInt(&ok);
    const int localIdx = ok ? (effIdx - inheritedCount) : m_insertedIndex;

    m_editor->m_canvas->scene()->removeItem(m_visual);
    m_editor->m_canvas->m_drawnItems.removeOne(m_visual);
    if (localIdx >= 0 && localIdx < m_editor->m_symbol.primitives().size()) {
        m_editor->m_symbol.removePrimitive(localIdx);
        const int fromEff = inheritedCount + localIdx + 1;
        for (QGraphicsItem* it : m_editor->m_canvas->m_drawnItems) {
            if (!it || it->data(10).toString() == "inherited") continue;
            bool idxOk = false;
            const int cur = it->data(1).toInt(&idxOk);
            if (idxOk && cur >= fromEff) it->setData(1, cur - 1);
        }
    }
    m_editor->m_canvas->updateOverlayLabels();
    m_editor->m_canvas->updateGuideAnchors();
    m_editor->m_canvas->updateResizeHandles();
    m_editor->updateCodePreview();
    if (m_editor->m_statsLabel) {
        m_editor->m_statsLabel->setText(
            QString("Primitives: %1").arg(m_editor->m_symbol.primitives().size()));
    }
    m_editor->updateCanvasHudInfo();
    if (m_editor->m_livePreview) m_editor->m_livePreview->setSymbol(m_editor->m_symbol);
    if (m_editor->m_pinTablePanel) m_editor->m_pinTablePanel->updatePinTable();
}

// ─────────────────────────────────────────────────────────────────────────────
//  RemovePrimitiveCommand
// ─────────────────────────────────────────────────────────────────────────────

RemovePrimitiveCommand::RemovePrimitiveCommand(QPointer<SymbolEditor> editor, int index)
    : m_editor(editor), m_index(index) {
    setText("Delete Item");
    if (editor && editor->m_canvas && index >= 0 &&
        index < editor->m_symbol.primitives().size()) {
        m_prim = editor->m_symbol.primitives().at(index);
        for (QGraphicsItem* it : editor->m_canvas->m_drawnItems) {
            if (it && editor->m_canvas->primitiveIndex(it) == index) {
                m_visual = it;
                break;
            }
        }
    }
}

RemovePrimitiveCommand::~RemovePrimitiveCommand() {
    if (m_visual && !m_visual->scene()) {
        delete m_visual;
        m_visual = nullptr;
    }
}

void RemovePrimitiveCommand::redo() {
    if (!m_editor || !m_editor->m_canvas || !m_editor->m_canvas->scene()) return;
    const int inheritedCount = qMax(0, m_editor->m_symbol.effectivePrimitives().size() - m_editor->m_symbol.primitives().size());
    if (m_index < 0 || m_index >= m_editor->m_symbol.primitives().size()) return;

    if (m_visual) {
        m_editor->m_canvas->scene()->removeItem(m_visual);
        m_editor->m_canvas->m_drawnItems.removeOne(m_visual);
    }
    m_editor->m_symbol.removePrimitive(m_index);
    const int fromEff = inheritedCount + m_index + 1;
    for (QGraphicsItem* it : m_editor->m_canvas->m_drawnItems) {
        if (!it || it->data(10).toString() == "inherited") continue;
        bool idxOk = false;
        const int cur = it->data(1).toInt(&idxOk);
        if (idxOk && cur >= fromEff) it->setData(1, cur - 1);
    }
    m_editor->m_canvas->updateOverlayLabels();
    m_editor->m_canvas->updateGuideAnchors();
    m_editor->m_canvas->updateResizeHandles();
    m_editor->updateCodePreview();
    if (m_editor->m_statsLabel) {
        m_editor->m_statsLabel->setText(
            QString("Primitives: %1").arg(m_editor->m_symbol.primitives().size()));
    }
    m_editor->updateCanvasHudInfo();
    if (m_editor->m_livePreview) m_editor->m_livePreview->setSymbol(m_editor->m_symbol);
    if (m_editor->m_pinTablePanel) m_editor->m_pinTablePanel->updatePinTable();
}

void RemovePrimitiveCommand::undo() {
    if (!m_editor || !m_editor->m_canvas || !m_editor->m_canvas->scene()) return;
    const int inheritedCount = qMax(0, m_editor->m_symbol.effectivePrimitives().size() - m_editor->m_symbol.primitives().size());
    const int safeIdx = qBound(0, m_index, m_editor->m_symbol.primitives().size());
    const int fromEff = inheritedCount + safeIdx;
    for (QGraphicsItem* it : m_editor->m_canvas->m_drawnItems) {
        if (!it || it->data(10).toString() == "inherited") continue;
        bool idxOk = false;
        const int cur = it->data(1).toInt(&idxOk);
        if (idxOk && cur >= fromEff) it->setData(1, cur + 1);
    }
    m_editor->m_symbol.insertPrimitive(safeIdx, m_prim);
    if (m_visual) {
        m_visual->setData(1, inheritedCount + safeIdx);
        m_editor->m_canvas->m_drawnItems.append(m_visual);
        m_editor->m_canvas->scene()->addItem(m_visual);
    }
    m_editor->m_canvas->updateOverlayLabels();
    m_editor->m_canvas->updateGuideAnchors();
    m_editor->m_canvas->updateResizeHandles();
    m_editor->updateCodePreview();
    if (m_editor->m_statsLabel) {
        m_editor->m_statsLabel->setText(
            QString("Primitives: %1").arg(m_editor->m_symbol.primitives().size()));
    }
    m_editor->updateCanvasHudInfo();
    if (m_editor->m_livePreview) m_editor->m_livePreview->setSymbol(m_editor->m_symbol);
    if (m_editor->m_pinTablePanel) m_editor->m_pinTablePanel->updatePinTable();
}

// ─────────────────────────────────────────────────────────────────────────────
//  UpdateSymbolCommand
// ─────────────────────────────────────────────────────────────────────────────

UpdateSymbolCommand::UpdateSymbolCommand(QPointer<SymbolEditor> editor,
                                        const SymbolDefinition& oldDef,
                                        const SymbolDefinition& newDef,
                                        const QString& label)
    : m_editor(editor), m_oldDef(oldDef), m_newDef(newDef) {
    setText(label);
}

void UpdateSymbolCommand::undo() { if (m_editor) m_editor->applySymbolDefinition(m_oldDef); }
void UpdateSymbolCommand::redo() { if (m_editor) m_editor->applySymbolDefinition(m_newDef); }
