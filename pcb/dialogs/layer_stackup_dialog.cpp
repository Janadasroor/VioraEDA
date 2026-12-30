/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "layer_stackup_dialog.h"
#include "theme_manager.h"
#include "pcb_dialog_style.h"
#include "../analysis/signal_integrity_engine.h"
#include <QHeaderView>
#include <QFormLayout>
#include <QTabWidget>
#include <QDebug>
#include <cmath>
#include <numeric>

// ============================================================================
// LayerStackupGraphicWidget Implementation
// ============================================================================

LayerStackupGraphicWidget::LayerStackupGraphicWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(240);
    setObjectName("StackupGraphicWidget");
}

void LayerStackupGraphicWidget::setLayers(const QVector<StackupLayer>& layers) {
    m_layers = layers;
    update();
}

void LayerStackupGraphicWidget::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = PcbDialogStyle::isLightTheme(theme);
    const QColor textPrimary = theme ? theme->textColor() : QColor("#e4e4e7");
    const QColor textSec     = theme ? theme->textSecondary() : QColor("#a1a1aa");

    if (m_layers.isEmpty()) {
        p.setPen(textSec);
        p.drawText(rect(), Qt::AlignCenter, "No layers defined");
        return;
    }

    double totalThickness = 0.0;
    for (const auto& l : m_layers) {
        totalThickness += std::max(0.01, l.thicknessMm);
    }

    const int marginX = 20;
    const int marginY = 25;
    const int drawWidth = width() - (2 * marginX) - 160;
    const int drawHeight = height() - (2 * marginY);

    if (drawWidth <= 10 || drawHeight <= 10) return;

    int currentY = marginY;

    for (int i = 0; i < m_layers.size(); ++i) {
        const auto& layer = m_layers[i];
        double fraction = std::max(0.01, layer.thicknessMm) / totalThickness;
        int layerH = std::max(12, static_cast<int>(fraction * drawHeight));

        QRect layerRect(marginX, currentY, drawWidth, layerH);

        // Fill background
        p.setPen(QPen(layer.color.darker(140), 1.0));
        p.setBrush(QBrush(layer.color));
        p.drawRect(layerRect);

        // Pattern overlay for dielectric core
        if (layer.type == "Dielectric") {
            QColor hatchCol = isLight ? QColor(0, 0, 0, 35) : QColor(255, 255, 255, 35);
            p.setPen(QPen(hatchCol, 1.0, Qt::DotLine));
            for (int lx = layerRect.left() + 10; lx < layerRect.right(); lx += 20) {
                p.drawLine(lx, layerRect.top(), lx + 10, layerRect.bottom());
            }
        }

        // Layer Name Label on Graphic (luminance-aware contrast so white silkscreen stays readable)
        p.setPen(QPen(layer.color.lightness() > 140 ? Qt::black : Qt::white));
        QFont font = p.font();
        font.setPointSize(9);
        font.setBold(true);
        p.setFont(font);
        p.drawText(layerRect.adjusted(8, 0, -8, 0), Qt::AlignVCenter | Qt::AlignLeft, layer.name);

        // Thickness & Info Callout on Right Side
        int calloutX = marginX + drawWidth + 15;
        int calloutY = currentY + (layerH / 2);

        p.setPen(QPen(textSec, 1.0, Qt::DashLine));
        p.drawLine(marginX + drawWidth, calloutY, calloutX - 5, calloutY);

        p.setPen(QPen(textPrimary));
        font.setBold(false);
        font.setPointSize(8);
        p.setFont(font);

        QString infoStr = QString("%1 (%2 mm)")
            .arg(layer.type)
            .arg(layer.thicknessMm, 0, 'f', 3);
        if (layer.type == "Dielectric") {
            infoStr += QString(" εr=%1").arg(layer.dielectricEr, 0, 'f', 1);
        } else if (layer.isCopper) {
            infoStr += QString(" [%1]").arg(layer.material);
        }

        p.drawText(calloutX, calloutY - 6, 140, 16, Qt::AlignVCenter | Qt::AlignLeft, infoStr);

        currentY += layerH + 2;
    }
}

// ============================================================================
// LayerStackupDialog Implementation
// ============================================================================

LayerStackupDialog::LayerStackupDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowTitle("PCB Board Layer Stackup & High-Speed Impedance Calculator");
    resize(960, 680);
    setObjectName("LayerStackupDialog");
    setupUI();
    applyTheme();
    loadDefaultStackup(4);
}

void LayerStackupDialog::setupUI() {
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(16, 16, 16, 16);
    mainLayout->setSpacing(12);

    // ── Header Preset Bar ──────────────────────────────────────────────────
    QHBoxLayout* presetLayout = new QHBoxLayout();
    presetLayout->addWidget(new QLabel("Board Preset:"));

    m_presetCombo = new QComboBox(this);
    m_presetCombo->addItems({
        "Standard 4-Layer FR-4 (1.6mm JLC/PCBWay)",
        "Standard 2-Layer FR-4 (1.6mm)",
        "High-Speed 6-Layer Stackup (1.6mm)",
        "High-Speed 8-Layer Stackup (1.6mm)",
        "Flexible 2-Layer Polyimide (0.2mm)"
    });
    connect(m_presetCombo, &QComboBox::currentTextChanged, this, &LayerStackupDialog::onPresetSelected);
    presetLayout->addWidget(m_presetCombo, 1);

    presetLayout->addWidget(new QLabel("Copper Layers:"));
    m_layerCountCombo = new QComboBox(this);
    m_layerCountCombo->addItems({"2 Layers", "4 Layers", "6 Layers", "8 Layers", "10 Layers", "16 Layers", "32 Layers"});
    m_layerCountCombo->setCurrentIndex(1); // 4 layers
    connect(m_layerCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        static constexpr int counts[] = {2, 4, 6, 8, 10, 16, 32};
        if (idx < 0 || idx >= static_cast<int>(sizeof(counts) / sizeof(counts[0]))) return;
        onLayerCountChanged(counts[idx]);
    });
    presetLayout->addWidget(m_layerCountCombo);

    mainLayout->addLayout(presetLayout);

    // ── Main Content Split (Tabs: Table & Graphic & Calculator) ────────────
    QTabWidget* tabs = new QTabWidget(this);

    // Tab 1: Layer Table & Graphic Diagram
    QWidget* tab1 = new QWidget(tabs);
    QHBoxLayout* tab1Layout = new QHBoxLayout(tab1);
    tab1Layout->setContentsMargins(8, 8, 8, 8);
    tab1Layout->setSpacing(12);

    m_table = new QTableWidget(this);
    m_table->setColumnCount(7);
    m_table->setHorizontalHeaderLabels({"Layer Name", "Type", "Material", "Thickness (mm)", "Copper Wt", "εr (Er)", "Loss Tan"});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->setVisible(false);
    connect(m_table, &QTableWidget::itemChanged, this, &LayerStackupDialog::onTableDataChanged);

    tab1Layout->addWidget(m_table, 3);

    m_graphicWidget = new LayerStackupGraphicWidget(this);
    tab1Layout->addWidget(m_graphicWidget, 2);

    tabs->addTab(tab1, "Stackup Layers & Geometry");

    // Tab 2: High-Speed Controlled Impedance Calculator
    QWidget* tab2 = new QWidget(tabs);
    QVBoxLayout* tab2Layout = new QVBoxLayout(tab2);
    tab2Layout->setContentsMargins(16, 16, 16, 16);

    QGroupBox* impBox = new QGroupBox("High-Speed Microstrip & Differential Pair Impedance Solver", tab2);

    QFormLayout* form = new QFormLayout(impBox);
    form->setSpacing(12);

    m_targetImpedanceSpin = new QDoubleSpinBox(this);
    m_targetImpedanceSpin->setRange(20.0, 200.0);
    m_targetImpedanceSpin->setValue(50.0);
    m_targetImpedanceSpin->setSuffix(" Ω");
    connect(m_targetImpedanceSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &LayerStackupDialog::calculateImpedance);

    m_traceWidthSpin = new QDoubleSpinBox(this);
    m_traceWidthSpin->setRange(0.05, 5.0);
    m_traceWidthSpin->setSingleStep(0.05);
    m_traceWidthSpin->setValue(0.25);
    m_traceWidthSpin->setSuffix(" mm");
    connect(m_traceWidthSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &LayerStackupDialog::calculateImpedance);

    m_diffGapSpin = new QDoubleSpinBox(this);
    m_diffGapSpin->setRange(0.05, 5.0);
    m_diffGapSpin->setSingleStep(0.05);
    m_diffGapSpin->setValue(0.18);
    m_diffGapSpin->setSuffix(" mm");
    connect(m_diffGapSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &LayerStackupDialog::calculateImpedance);

    m_calcResultLabel = new QLabel("Single-Ended Impedance (Z₀): 50.2 Ω", this);
    m_calcResultLabel->setObjectName("StackupResultSuccess");

    m_calcDiffResultLabel = new QLabel("Differential Pair Impedance (Zdiff): 98.6 Ω", this);
    m_calcDiffResultLabel->setObjectName("StackupResultAccent");

    form->addRow("Target Impedance:", m_targetImpedanceSpin);
    form->addRow("Trace Width (w):", m_traceWidthSpin);
    form->addRow("Diff Pair Gap (s):", m_diffGapSpin);
    form->addRow("Single-Ended Result:", m_calcResultLabel);
    form->addRow("Differential Result:", m_calcDiffResultLabel);

    tab2Layout->addWidget(impBox);
    tab2Layout->addStretch();

    tabs->addTab(tab2, "High-Speed Impedance Solver");

    mainLayout->addWidget(tabs);

    // ── Bottom Summary & Buttons ───────────────────────────────────────────
    QHBoxLayout* bottomLayout = new QHBoxLayout();
    m_totalThicknessLabel = new QLabel("Total Board Thickness: 1.60 mm", this);
    m_totalThicknessLabel->setObjectName("StackupTotalLabel");
    bottomLayout->addWidget(m_totalThicknessLabel);
    bottomLayout->addStretch();

    QPushButton* cancelBtn = new QPushButton("Cancel", this);
    cancelBtn->setObjectName("StackupCancelBtn");
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    QPushButton* okBtn = new QPushButton("Apply Stackup", this);
    okBtn->setObjectName("StackupOkBtn");
    connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);

    bottomLayout->addWidget(cancelBtn);
    bottomLayout->addWidget(okBtn);

    mainLayout->addLayout(bottomLayout);
}

void LayerStackupDialog::loadDefaultStackup(int layerCount) {
    m_layers.clear();

    // Top Silkscreen & Mask
    m_layers.append({"Top Silkscreen", "Silkscreen", "White Ink", 0.010, 3.3, 0.02, QColor("#f4f4f5"), false});
    m_layers.append({"Top Solder Mask", "SolderMask", "Taiyo PSR-4000", 0.015, 3.8, 0.02, QColor("#15803d"), false});

    // Top Copper
    m_layers.append({"F.Cu (Top)", "Copper", "1 oz Cu", 0.035, 1.0, 0.0, QColor("#ef4444"), true});

    if (layerCount == 2) {
        m_layers.append({"Dielectric Core", "Dielectric", "FR-4 Standard", 1.500, 4.5, 0.02, QColor("#854d0e"), false});
    } else if (layerCount == 4) {
        m_layers.append({"Prepreg (1080)", "Dielectric", "FR-4 Prepreg", 0.200, 4.3, 0.02, QColor("#a16207"), false});
        m_layers.append({"In1.Cu (GND)", "Copper", "1 oz Cu", 0.035, 1.0, 0.0, QColor("#3b82f6"), true});
        m_layers.append({"Dielectric Core", "Dielectric", "FR-4 Core", 1.000, 4.5, 0.02, QColor("#854d0e"), false});
        m_layers.append({"In2.Cu (PWR)", "Copper", "1 oz Cu", 0.035, 1.0, 0.0, QColor("#eab308"), true});
        m_layers.append({"Prepreg (1080)", "Dielectric", "FR-4 Prepreg", 0.200, 4.3, 0.02, QColor("#a16207"), false});
    } else {
        // 6+ Layers auto-generate
        double innerCoreThickness = 1.2 / std::max(1, layerCount - 1);
        for (int i = 1; i < layerCount - 1; ++i) {
            m_layers.append({QString("Prepreg %1").arg(i), "Dielectric", "FR-4 Prepreg", innerCoreThickness, 4.3, 0.02, QColor("#a16207"), false});
            m_layers.append({QString("In%1.Cu").arg(i), "Copper", "1 oz Cu", 0.035, 1.0, 0.0, QColor("#a855f7"), true});
        }
        m_layers.append({"Prepreg Final", "Dielectric", "FR-4 Prepreg", 0.150, 4.3, 0.02, QColor("#a16207"), false});
    }

    // Bottom Copper, Mask & Silkscreen
    m_layers.append({"B.Cu (Bottom)", "Copper", "1 oz Cu", 0.035, 1.0, 0.0, QColor("#3b82f6"), true});
    m_layers.append({"Bottom Solder Mask", "SolderMask", "Taiyo PSR-4000", 0.015, 3.8, 0.02, QColor("#15803d"), false});
    m_layers.append({"Bottom Silkscreen", "Silkscreen", "White Ink", 0.010, 3.3, 0.02, QColor("#f4f4f5"), false});

    // Populate table
    m_table->blockSignals(true);
    m_table->setRowCount(m_layers.size());
    for (int r = 0; r < m_layers.size(); ++r) {
        const auto& layer = m_layers[r];
        m_table->setItem(r, 0, new QTableWidgetItem(layer.name));
        m_table->setItem(r, 1, new QTableWidgetItem(layer.type));
        m_table->setItem(r, 2, new QTableWidgetItem(layer.material));
        m_table->setItem(r, 3, new QTableWidgetItem(QString::number(layer.thicknessMm, 'f', 3)));
        m_table->setItem(r, 4, new QTableWidgetItem(layer.isCopper ? "1 oz" : "N/A"));
        m_table->setItem(r, 5, new QTableWidgetItem(QString::number(layer.dielectricEr, 'f', 1)));
        m_table->setItem(r, 6, new QTableWidgetItem(QString::number(layer.lossTangent, 'f', 3)));
    }
    m_table->blockSignals(false);

    updateGraphicPreview();
    calculateImpedance();
}

void LayerStackupDialog::onLayerCountChanged(int count) {
    loadDefaultStackup(count);
}

void LayerStackupDialog::onPresetSelected(const QString& presetName) {
    if (presetName.contains("Polyimide")) {
        m_layerCountCombo->blockSignals(true);
        m_layerCountCombo->setCurrentIndex(0);
        m_layerCountCombo->blockSignals(false);
        loadDefaultStackup(2);
        for (int r = 0; r < m_layers.size(); ++r) {
            if (m_layers[r].type == "Dielectric") {
                m_layers[r].material = "Polyimide (Kapton)";
                m_layers[r].thicknessMm = 0.100;
                m_layers[r].dielectricEr = 3.4;
                m_layers[r].lossTangent = 0.002;
                m_table->blockSignals(true);
                if (m_table->item(r, 2)) m_table->item(r, 2)->setText(m_layers[r].material);
                if (m_table->item(r, 3)) m_table->item(r, 3)->setText(QString::number(m_layers[r].thicknessMm, 'f', 3));
                if (m_table->item(r, 5)) m_table->item(r, 5)->setText(QString::number(m_layers[r].dielectricEr, 'f', 1));
                if (m_table->item(r, 6)) m_table->item(r, 6)->setText(QString::number(m_layers[r].lossTangent, 'f', 3));
                m_table->blockSignals(false);
            }
        }
        updateGraphicPreview();
        calculateImpedance();
    } else if (presetName.contains("2-Layer")) {
        m_layerCountCombo->setCurrentIndex(0);
    } else if (presetName.contains("4-Layer")) {
        m_layerCountCombo->setCurrentIndex(1);
    } else if (presetName.contains("6-Layer")) {
        m_layerCountCombo->setCurrentIndex(2);
    } else if (presetName.contains("8-Layer")) {
        m_layerCountCombo->setCurrentIndex(3);
    }
}

void LayerStackupDialog::onTableDataChanged() {
    m_table->blockSignals(true);
    for (int r = 0; r < m_table->rowCount() && r < m_layers.size(); ++r) {
        if (auto* item = m_table->item(r, 0)) {
            const QString n = item->text().trimmed();
            if (!n.isEmpty()) m_layers[r].name = n;
        }
        if (auto* item = m_table->item(r, 1)) {
            const QString ty = item->text().trimmed();
            if (!ty.isEmpty()) {
                m_layers[r].type = ty;
                m_layers[r].isCopper = (ty.compare("Copper", Qt::CaseInsensitive) == 0);
            }
        }
        if (auto* item = m_table->item(r, 2)) {
            m_layers[r].material = item->text().trimmed();
        }
        if (auto* item = m_table->item(r, 3)) {
            bool ok = false;
            double v = item->text().toDouble(&ok);
            if (ok && v > 0.0) {
                m_layers[r].thicknessMm = v;
            } else {
                item->setText(QString::number(m_layers[r].thicknessMm, 'f', 3));
            }
        }
        if (auto* item = m_table->item(r, 5)) {
            bool ok = false;
            double v = item->text().toDouble(&ok);
            if (ok && v >= 1.0) {
                m_layers[r].dielectricEr = v;
            } else {
                item->setText(QString::number(m_layers[r].dielectricEr, 'f', 1));
            }
        }
        if (auto* item = m_table->item(r, 6)) {
            bool ok = false;
            double v = item->text().toDouble(&ok);
            if (ok && v >= 0.0) {
                m_layers[r].lossTangent = v;
            } else {
                item->setText(QString::number(m_layers[r].lossTangent, 'f', 3));
            }
        }
    }
    m_table->blockSignals(false);
    updateGraphicPreview();
    calculateImpedance();
}

int LayerStackupDialog::copperLayerCount() const {
    int count = 0;
    for (const auto& l : m_layers) {
        if (l.isCopper) ++count;
    }
    return std::max(2, count);
}

PCBLayerManager::BoardStackup LayerStackupDialog::toBoardStackup() const {
    PCBLayerManager::BoardStackup bs = PCBLayerManager::instance().stackup();
    bs.stack.clear();
    bs.finishThickness = totalBoardThicknessMm();

    const int totalCu = copperLayerCount();
    int cuSeen = 0;
    for (const auto& l : m_layers) {
        PCBLayerManager::StackupLayer sl;
        sl.name = l.name;
        sl.type = l.type;
        sl.thickness = std::max(0.001, l.thicknessMm);
        sl.dielectricConstant = l.dielectricEr;
        sl.material = l.material;
        sl.copperWeightOz = l.isCopper ? (l.thicknessMm / 0.035) : 0.0;
        if (l.isCopper) {
            if (cuSeen == 0) {
                sl.layerId = PCBLayerManager::TopCopper;
            } else if (cuSeen == totalCu - 1) {
                sl.layerId = PCBLayerManager::BottomCopper;
            } else {
                sl.layerId = 100 + cuSeen; // Canonical In1.Cu..In30.Cu (101..130)
            }
            ++cuSeen;
        } else {
            sl.layerId = -1;
        }
        bs.stack.append(sl);
    }
    return bs;
}

double LayerStackupDialog::totalBoardThicknessMm() const {
    double total = 0.0;
    for (const auto& l : m_layers) {
        total += l.thicknessMm;
    }
    return total;
}

void LayerStackupDialog::updateGraphicPreview() {
    if (m_graphicWidget) {
        m_graphicWidget->setLayers(m_layers);
    }
    if (m_totalThicknessLabel) {
        m_totalThicknessLabel->setText(QString("Total Board Thickness: %1 mm")
            .arg(totalBoardThicknessMm(), 0, 'f', 2));
    }
}

void LayerStackupDialog::calculateImpedance() {
    const double targetZ0 = m_targetImpedanceSpin ? m_targetImpedanceSpin->value() : 50.0;
    const double w = m_traceWidthSpin ? m_traceWidthSpin->value() : 0.25;
    const double s = m_diffGapSpin ? m_diffGapSpin->value() : 0.18;

    // Find first dielectric layer thickness (h), Er, and top copper thickness (t)
    double h = 0.200;
    double er = 4.3;
    double t = 0.035;

    int topCuIdx = -1;
    for (int i = 0; i < m_layers.size(); ++i) {
        if (m_layers[i].isCopper && m_layers[i].thicknessMm > 0.0) {
            t = m_layers[i].thicknessMm;
            topCuIdx = i;
            break;
        }
    }
    for (int i = topCuIdx + 1; i < m_layers.size(); ++i) {
        const auto& l = m_layers[i];
        const bool isDielectric = (l.type == "Dielectric" || l.type == "Core" || l.type == "Prepreg");
        if (isDielectric && l.thicknessMm > 0.0) {
            h = l.thicknessMm;
            er = std::max(1.0, l.dielectricEr);
            break;
        }
    }

    double z0 = Flux::Analysis::SignalIntegrityEngine::calculateCharacteristicImpedance(w, h, er, t);
    z0 = std::clamp(z0, 5.0, 300.0);

    // Solve recommended trace width for targetZ0 via monotone binary search (Z0 decreases with width)
    double lo = 0.02, hi = 10.0;
    for (int iter = 0; iter < 32; ++iter) {
        const double mid = 0.5 * (lo + hi);
        const double zMid = Flux::Analysis::SignalIntegrityEngine::calculateCharacteristicImpedance(mid, h, er, t);
        if (zMid > targetZ0) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    const double recW = 0.5 * (lo + hi);

    // Differential Pair Impedance Formula: Zdiff = 2 * Z0 * (1 - 0.48 * exp(-0.96 * s / h))
    double zdiff = 2.0 * z0 * (1.0 - 0.48 * std::exp(-0.96 * (s / h)));

    if (m_calcResultLabel) {
        m_calcResultLabel->setText(QString("Single-Ended Impedance (Z₀): %1 Ω (h=%2mm, w=%3mm | %4Ω target → w≈%5mm)")
            .arg(z0, 0, 'f', 1)
            .arg(h, 0, 'f', 2)
            .arg(w, 0, 'f', 2)
            .arg(targetZ0, 0, 'f', 0)
            .arg(recW, 0, 'f', 2));
    }

    if (m_calcDiffResultLabel) {
        m_calcDiffResultLabel->setText(QString("Differential Pair Impedance (Zdiff): %1 Ω (s=%2mm)")
            .arg(zdiff, 0, 'f', 1)
            .arg(s, 0, 'f', 2));
    }
}

void LayerStackupDialog::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (theme) theme->applyToWidget(this);
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString accentHover = theme ? theme->accentHover().name() : "#3b82f6";
    const QString success = theme ? theme->successColor().name() : "#10b981";
    const QString inputBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(120).name() : "#27272a");
    const QString hoverBg = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(120).name() : "#3f3f46");

    setStyleSheet((theme ? theme->widgetStylesheet() : QString()) + QString(
        "QDialog#LayerStackupDialog { background-color: %1; color: %4; }"
        "QWidget#StackupGraphicWidget { background-color: %2; border: 1px solid %3; border-radius: 6px; }"
        "QLabel#StackupResultSuccess { font-size: 14px; font-weight: bold; color: %8; padding: 6px; background: transparent; }"
        "QLabel#StackupResultAccent { font-size: 14px; font-weight: bold; color: %6; padding: 6px; background: transparent; }"
        "QLabel#StackupTotalLabel { font-size: 13px; font-weight: bold; color: %6; background: transparent; }"
        "QPushButton#StackupCancelBtn { background: %9; color: %4; border: 1px solid %3; padding: 6px 16px; border-radius: 4px; }"
        "QPushButton#StackupCancelBtn:hover { background: %10; }"
        "QPushButton#StackupOkBtn { background: %6; color: white; font-weight: bold; padding: 6px 20px; border-radius: 4px; border: none; }"
        "QPushButton#StackupOkBtn:hover { background: %7; }"
        "QTableWidget { background: %2; color: %4; gridline-color: %3; border: 1px solid %3; }"
        "QHeaderView::section { background: %9; color: %5; padding: 5px; border: 1px solid %3; }"
    ).arg(winBg, panelBg, border, text, textSec, accent, accentHover, success, inputBg, hoverBg));
}
