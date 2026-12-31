/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_design_rules_editor.h"
#include "theme_manager.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QGroupBox>
#include <QScrollArea>
#include <QFrame>

namespace Flux {

PCBDesignRulesEditor::PCBDesignRulesEditor(DRCRules& rules, QWidget* parent)
    : QWidget(parent), m_rules(rules) {
    setupUi();
    applyTheme();
}

void PCBDesignRulesEditor::setupUi() {
    setObjectName("PCBDesignRulesEditor");
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // Header
    QWidget* header = new QWidget();
    header->setObjectName("RulesHeader");
    header->setFixedHeight(40);
    QHBoxLayout* headerLayout = new QHBoxLayout(header);

    QLabel* title = new QLabel("DESIGN RULES");
    title->setObjectName("RulesTitle");
    headerLayout->addWidget(title);
    headerLayout->addStretch();

    mainLayout->addWidget(header);

    // Scroll Area
    QScrollArea* scroll = new QScrollArea();
    scroll->setObjectName("RulesScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);

    QWidget* content = new QWidget();
    content->setObjectName("RulesContent");
    QVBoxLayout* layout = new QVBoxLayout(content);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(20);

    // Category: Clearances
    QGroupBox* clearanceGroup = new QGroupBox("Clearances & Distances");
    clearanceGroup->setObjectName("RulesClearanceGroup");
    QVBoxLayout* cLayout = new QVBoxLayout(clearanceGroup);
    addRuleRow(cLayout, "Minimum Clearance", "Minimum distance between different copper nets.", m_rules.minClearance(), [this](double v) { m_rules.setMinClearance(v); });
    addRuleRow(cLayout, "Copper to Edge", "Minimum distance from copper to the board edge.", m_rules.copperToEdge(), [this](double v) { m_rules.setCopperToEdge(v); });
    layout->addWidget(clearanceGroup);

    // Category: Traces
    QGroupBox* traceGroup = new QGroupBox("Trace Constraints");
    traceGroup->setObjectName("RulesTraceGroup");
    QVBoxLayout* tLayout = new QVBoxLayout(traceGroup);
    addRuleRow(tLayout, "Min Trace Width", "Minimum width for any copper trace.", m_rules.minTraceWidth(), [this](double v) { m_rules.setMinTraceWidth(v); });
    addRuleRow(tLayout, "Max Trace Width", "Maximum allowed width for signal traces.", m_rules.maxTraceWidth(), [this](double v) { m_rules.setMaxTraceWidth(v); });
    layout->addWidget(traceGroup);

    // Category: Vias & Drills
    QGroupBox* viaGroup = new QGroupBox("Via & Drill Constraints");
    viaGroup->setObjectName("RulesViaGroup");
    QVBoxLayout* vLayout = new QVBoxLayout(viaGroup);
    addRuleRow(vLayout, "Min Via Diameter", "Minimum outer diameter for vias.", m_rules.minViaDiameter(), [this](double v) { m_rules.setMinViaDiameter(v); });
    addRuleRow(vLayout, "Min Via Drill", "Minimum drill hole size for vias.", m_rules.minViaDrill(), [this](double v) { m_rules.setMinViaDrill(v); });
    addRuleRow(vLayout, "Min Hole Size", "Minimum hole size for any pad or via.", m_rules.minDrillSize(), [this](double v) { m_rules.setMinDrillSize(v); });
    layout->addWidget(viaGroup);

    // Category: Manufacturing
    QGroupBox* mfgGroup = new QGroupBox("Manufacturing Rules");
    mfgGroup->setObjectName("RulesMfgGroup");
    QVBoxLayout* mLayout = new QVBoxLayout(mfgGroup);
    addRuleRow(mLayout, "Silk to Pad", "Minimum clearance between silkscreen and pads.", m_rules.silkToPad(), [this](double v) { m_rules.setSilkToPad(v); });
    layout->addWidget(mfgGroup);

    layout->addStretch();
    scroll->setWidget(content);
    mainLayout->addWidget(scroll);
}

void PCBDesignRulesEditor::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString inputBg = isLight ? "#ffffff" : panelBg;
    const QString cClear = isLight ? "#2563eb" : "#3b82f6";
    const QString cTrace = isLight ? "#059669" : "#10b981";
    const QString cVia   = isLight ? "#b45309" : "#f59e0b";
    const QString cMfg   = isLight ? "#7e22ce" : "#c084fc";

    setStyleSheet(QString(
        "QWidget#PCBDesignRulesEditor, QWidget#RulesContent { background: %1; }"
        "QScrollArea#RulesScroll { background: transparent; }"
        "QWidget#RulesHeader { background: %2; border-bottom: 1px solid %3; }"
        "QLabel#RulesTitle { color: %4; font-weight: 700; font-size: 12px; letter-spacing: 1px; background: transparent; }"
        "QGroupBox#RulesClearanceGroup { color: %7; font-weight: bold; border: 1px solid %3; border-radius: 6px; margin-top: 15px; padding-top: 15px; }"
        "QGroupBox#RulesTraceGroup { color: %8; font-weight: bold; border: 1px solid %3; border-radius: 6px; margin-top: 15px; padding-top: 15px; }"
        "QGroupBox#RulesViaGroup { color: %9; font-weight: bold; border: 1px solid %3; border-radius: 6px; margin-top: 15px; padding-top: 15px; }"
        "QGroupBox#RulesMfgGroup { color: %10; font-weight: bold; border: 1px solid %3; border-radius: 6px; margin-top: 15px; padding-top: 15px; }"
        "QLabel#RuleRowLabel { color: %5; font-size: 12px; background: transparent; }"
        "QDoubleSpinBox#RuleSpinBox { background: %6; color: %4; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; font-size: 12px; }"
    ).arg(winBg, panelBg, border, text, textSec, inputBg, cClear, cTrace, cVia, cMfg));
}

void PCBDesignRulesEditor::addRuleRow(QVBoxLayout* layout, const QString& label, const QString& tooltip, double value, std::function<void(double)> setter) {
    QWidget* row = new QWidget();
    QHBoxLayout* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 4, 0, 4);

    QLabel* lbl = new QLabel(label);
    lbl->setObjectName("RuleRowLabel");
    lbl->setToolTip(tooltip);

    QDoubleSpinBox* spin = new QDoubleSpinBox();
    spin->setObjectName("RuleSpinBox");
    spin->setRange(0.0, 100.0);
    spin->setDecimals(3);
    spin->setSingleStep(0.05);
    spin->setSuffix(" mm");
    spin->setValue(value);

    connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, setter = std::move(setter)](double val) mutable {
        if (m_blockSignals) return;
        setter(val);
        emit rulesChanged();
    });

    rowLayout->addWidget(lbl, 1);
    rowLayout->addWidget(spin, 0);
    layout->addWidget(row);
}

void PCBDesignRulesEditor::onRuleChanged() {
}

} // namespace Flux
