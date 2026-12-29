/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "selection_filter_widget.h"
#include "visuals/theme_manager.h"
#include <QLabel>
#include <QHBoxLayout>
#include <QGridLayout>

SelectionFilterWidget::SelectionFilterWidget(QWidget *parent)
    : QWidget(parent) {
    setupUi();
    applyTheme();
}

void SelectionFilterWidget::setupUi() {
    setObjectName("SelectionFilterWidget");
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Header label
    QLabel* header = new QLabel("   SELECTION FILTER", this);
    header->setObjectName("SelectionFilterHeader");
    header->setFixedHeight(28);
    layout->addWidget(header);

    QWidget* gridContainer = new QWidget(this);
    gridContainer->setObjectName("SelectionFilterGrid");
    QGridLayout* grid = new QGridLayout(gridContainer);
    grid->setContentsMargins(15, 12, 15, 12);
    grid->setSpacing(10);

    auto addFilter = [this, grid](const QString& label, int row, int col, bool checked = true) {
        QCheckBox* check = new QCheckBox(label);
        check->setChecked(checked);
        grid->addWidget(check, row, col);
        m_filters[label] = check;
        connect(check, &QCheckBox::toggled, this, &SelectionFilterWidget::filterChanged);
    };

    // Row 1
    addFilter("Symbols", 0, 0);
    addFilter("Wires", 0, 1);

    // Row 2
    addFilter("Bus/Entry", 1, 0);
    addFilter("Labels", 1, 1);

    // Row 3 (for PCB also)
    addFilter("Traces", 2, 0);
    addFilter("Pads/Vias", 2, 1);

    // Row 4 (PCB-specific filters)
    addFilter("Pours", 3, 0);
    addFilter("Ratsnest", 3, 1);

    // Row 5 (PCB layer selection filter)
    addFilter("Active Layer", 4, 0, false);

    layout->addWidget(gridContainer);
}

void SelectionFilterWidget::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString indBg = isLight ? "#ffffff" : winBg;
    const QString indBorder = isLight ? "#94a3b8" : border;

    setStyleSheet(QString(
        "QLabel#SelectionFilterHeader {"
        "   background-color: %1;"
        "   color: %5;"
        "   font-size: 10px;"
        "   font-weight: 700;"
        "   letter-spacing: 0.8px;"
        "   border-bottom: 1px solid %3;"
        "   border-top: 1px solid %3;"
        "}"
        "QWidget#SelectionFilterGrid {"
        "   background-color: %2;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox {"
        "   color: %5;"
        "   font-size: 11px;"
        "   spacing: 8px;"
        "   background: transparent;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox::indicator {"
        "   width: 14px;"
        "   height: 14px;"
        "   border: 1px solid %8;"
        "   border-radius: 3px;"
        "   background: %7;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox::indicator:hover {"
        "   border-color: %6;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox::indicator:checked {"
        "   background: %6;"
        "   border-color: %6;"
        "   image: url(:/icons/check.svg);"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox::indicator:indeterminate {"
        "   background: %6;"
        "   border-color: %6;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox::indicator:disabled {"
        "   border-color: %3;"
        "   background: %1;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox:hover {"
        "   color: %4;"
        "}"
    ).arg(panelBg, winBg, border, text, textSec, accent, indBg, indBorder));
}

bool SelectionFilterWidget::isFilterEnabled(const QString& type) const {
    if (m_filters.contains(type)) {
        return m_filters[type]->isChecked();
    }
    return true;
}

void SelectionFilterWidget::setFilterEnabled(const QString& type, bool enabled) {
    if (m_filters.contains(type)) {
        m_filters[type]->setChecked(enabled);
    }
}
