/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "selection_filter_widget.h"
#include "visuals/theme_manager.h"
#include <QLabel>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QPushButton>
#include <QSignalBlocker>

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

    // Header bar with All / None quick toggles
    QWidget* headerBar = new QWidget(this);
    headerBar->setObjectName("SelectionFilterHeader");
    headerBar->setFixedHeight(28);
    QHBoxLayout* hdrLayout = new QHBoxLayout(headerBar);
    hdrLayout->setContentsMargins(12, 0, 8, 0);
    hdrLayout->setSpacing(4);

    QLabel* header = new QLabel("SELECTION FILTER", headerBar);
    header->setObjectName("SelectionFilterTitle");
    hdrLayout->addWidget(header);
    hdrLayout->addStretch();

    QPushButton* allBtn = new QPushButton("All", headerBar);
    allBtn->setObjectName("SelectionFilterQuickBtn");
    allBtn->setCursor(Qt::PointingHandCursor);
    connect(allBtn, &QPushButton::clicked, this, [this]() { setAllVisibleFilters(true); });
    hdrLayout->addWidget(allBtn);

    QPushButton* noneBtn = new QPushButton("None", headerBar);
    noneBtn->setObjectName("SelectionFilterQuickBtn");
    noneBtn->setCursor(Qt::PointingHandCursor);
    connect(noneBtn, &QPushButton::clicked, this, [this]() { setAllVisibleFilters(false); });
    hdrLayout->addWidget(noneBtn);

    layout->addWidget(headerBar);

    QWidget* gridContainer = new QWidget(this);
    gridContainer->setObjectName("SelectionFilterGrid");
    m_grid = new QGridLayout(gridContainer);
    m_grid->setContentsMargins(12, 10, 12, 10);
    m_grid->setHorizontalSpacing(10);
    m_grid->setVerticalSpacing(8);

    auto addFilter = [this](const QString& key, int row, int col, bool checked = true) {
        QCheckBox* check = new QCheckBox(key);
        check->setChecked(checked);
        m_grid->addWidget(check, row, col);
        m_filters[key] = check;
        connect(check, &QCheckBox::toggled, this, &SelectionFilterWidget::filterChanged);
    };

    // Default schematic + PCB layout
    addFilter("Symbols", 0, 0);
    addFilter("Wires", 0, 1);
    addFilter("Bus/Entry", 1, 0);
    addFilter("Labels", 1, 1);
    addFilter("Traces", 2, 0);
    addFilter("Pads/Vias", 2, 1);
    addFilter("Pours", 3, 0);
    addFilter("Ratsnest", 3, 1);
    addFilter("Active Layer", 4, 0, false);

    layout->addWidget(gridContainer);
}

void SelectionFilterWidget::setPCBMode(bool pcbOnly) {
    m_pcbMode = pcbOnly;
    if (!m_grid) return;

    // Remove all checkboxes from the grid before re-packing cleanly
    for (QCheckBox* cb : m_filters) {
        m_grid->removeWidget(cb);
    }

    if (pcbOnly) {
        for (const QString& hiddenKey : {"Wires", "Bus/Entry", "Labels"}) {
            if (m_filters.contains(hiddenKey)) {
                m_filters[hiddenKey]->setVisible(false);
            }
        }
        if (m_filters.contains("Symbols")) {
            m_filters["Symbols"]->setText("Components");
        }
        const QStringList pcbOrder = {"Symbols", "Traces", "Pads/Vias", "Pours", "Ratsnest", "Active Layer"};
        for (int i = 0; i < pcbOrder.size(); ++i) {
            if (QCheckBox* cb = m_filters.value(pcbOrder[i], nullptr)) {
                cb->setVisible(true);
                m_grid->addWidget(cb, i / 2, i % 2);
            }
        }
    } else {
        if (m_filters.contains("Symbols")) {
            m_filters["Symbols"]->setText("Symbols");
        }
        const QStringList fullOrder = {
            "Symbols", "Wires", "Bus/Entry", "Labels",
            "Traces", "Pads/Vias", "Pours", "Ratsnest", "Active Layer"
        };
        for (int i = 0; i < fullOrder.size(); ++i) {
            if (QCheckBox* cb = m_filters.value(fullOrder[i], nullptr)) {
                cb->setVisible(true);
                m_grid->addWidget(cb, i / 2, i % 2);
            }
        }
    }
}

void SelectionFilterWidget::setAllVisibleFilters(bool enabled) {
    for (auto it = m_filters.begin(); it != m_filters.end(); ++it) {
        if (it.key() == "Active Layer") continue;
        if (it.value()->isVisible()) {
            QSignalBlocker b(it.value());
            it.value()->setChecked(enabled);
        }
    }
    emit filterChanged();
}

void SelectionFilterWidget::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#d8d8dc";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString indBg = isLight ? "#ffffff" : winBg;
    const QString indBorder = isLight ? "#94a3b8" : (theme ? theme->panelBorder().lighter(140).name() : "#52525b");

    setStyleSheet(QString(
        "QWidget#SelectionFilterHeader {"
        "   background-color: %1;"
        "   border-bottom: 1px solid %3;"
        "   border-top: 1px solid %3;"
        "}"
        "QLabel#SelectionFilterTitle {"
        "   color: %5;"
        "   font-size: 10px;"
        "   font-weight: 700;"
        "   letter-spacing: 0.8px;"
        "   background: transparent;"
        "}"
        "QPushButton#SelectionFilterQuickBtn {"
        "   background: transparent;"
        "   border: none;"
        "   color: %5;"
        "   font-size: 10px;"
        "   font-weight: 600;"
        "   padding: 2px 5px;"
        "}"
        "QPushButton#SelectionFilterQuickBtn:hover {"
        "   color: %6;"
        "}"
        "QWidget#SelectionFilterGrid {"
        "   background-color: %2;"
        "}"
        "QWidget#SelectionFilterGrid QCheckBox {"
        "   color: %4;"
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
