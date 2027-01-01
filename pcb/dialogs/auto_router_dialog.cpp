/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "auto_router_dialog.h"
#include "../layers/pcb_layer.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../items/pcb_item.h"
#include "../editor/pcb_commands.h"
#include "../drc/pcb_drc.h"
#include "../../core/visuals/theme_manager.h"
#include "pcb_dialog_style.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QTabWidget>
#include <QGroupBox>
#include <QFormLayout>
#include <QMessageBox>
#include <QGraphicsScene>
#include <QSet>
#include <QDateTime>
#include <QScrollArea>
#include <QGuiApplication>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QScreen>
#include <QUndoStack>

AutoRouterDialog::AutoRouterDialog(QGraphicsScene* scene, QWidget* parent, QUndoStack* undoStack)
    : QDialog(parent), m_scene(scene), m_undoStack(undoStack)
{
    setWindowTitle("Multi-Layer PCB Auto-Router");

    // Constrain max size to screen boundaries so dialog never overflows screen width
    if (QScreen* screen = QGuiApplication::primaryScreen()) {
        QRect avail = screen->availableGeometry();
        int maxW = qMin(620, avail.width() - 40);
        int maxH = qMin(540, avail.height() - 40);
        resize(maxW, maxH);
        setMaximumSize(avail.size());
    } else {
        resize(580, 500);
    }

    // Inherit active VioSpice application theme stylesheet
    if (PCBTheme* theme = ThemeManager::theme()) {
        setStyleSheet(theme->widgetStylesheet());
    }

    setupUI();
}

AutoRouterDialog::~AutoRouterDialog() = default;

void AutoRouterDialog::closeEvent(QCloseEvent* event) {
    if (m_router && m_router->isRunning()) {
        m_wasCancelled = true;
        m_router->requestStop();
    }
    QDialog::closeEvent(event);
}

void AutoRouterDialog::setupUI() {
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(10, 10, 10, 10);

    m_tabs = new QTabWidget();
    setupOptionsTab();
    setupProgressTab();
    setupResultsTab();
    mainLayout->addWidget(m_tabs);
}

void AutoRouterDialog::setupOptionsTab() {
    QWidget* page = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->setSpacing(10);
    layout->setContentsMargins(8, 8, 8, 8);

    // 1. Execution & Rip-Up Card
    QGroupBox* execGroup = new QGroupBox("Execution & Net Scope");
    QFormLayout* execLayout = new QFormLayout(execGroup);

    m_ripUpCheck = new QCheckBox("Rip up all existing traces and vias before routing (--ripup)");
    m_ripUpCheck->setChecked(false);
    m_ripUpCheck->setToolTip("Deletes existing copper trace segments and vias (preserving Edge.Cuts) to re-route cleanly.");
    execLayout->addRow(m_ripUpCheck);

    m_netFilterCombo = new QComboBox();
    m_netFilterCombo->addItems({"All Unrouted Nets", "Signal Nets Only", "Power & Ground Nets Only"});
    execLayout->addRow("Net Target Scope:", m_netFilterCombo);

    m_routingPresetCombo = new QComboBox();
    m_routingPresetCombo->addItems({
        "Fast (Quick Draft)",
        "Balanced (Recommended)",
        "Thorough (High Completion)",
        "Custom"
    });
    m_routingPresetCombo->setToolTip("Tunes weighted A*, iteration budget, and rip-up passes for speed vs. completion rate.");
    connect(m_routingPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &AutoRouterDialog::applyRoutingPreset);
    execLayout->addRow("Routing Preset:", m_routingPresetCombo);

    layout->addWidget(execGroup);

    // 2. Grid & Clearance Geometry Card
    QGroupBox* gridGroup = new QGroupBox("Grid Resolution & Clearance");
    QFormLayout* gridLayout = new QFormLayout(gridGroup);

    QHBoxLayout* gridSpacingLayout = new QHBoxLayout();
    m_gridSpacingSpin = new QDoubleSpinBox();
    m_gridSpacingSpin->setRange(0.05, 5.0);
    m_gridSpacingSpin->setSingleStep(0.1);
    m_gridSpacingSpin->setValue(0.5);
    m_gridSpacingSpin->setSuffix(" mm");
    gridSpacingLayout->addWidget(m_gridSpacingSpin);

    // Preset buttons
    auto addPreset = [&](const QString& label, double val) {
        QPushButton* btn = new QPushButton(label, this);
        btn->setStyleSheet("padding: 2px 6px; font-size: 11px;");
        connect(btn, &QPushButton::clicked, this, [this, val]() {
            m_gridSpacingSpin->setValue(val);
        });
        gridSpacingLayout->addWidget(btn);
    };
    addPreset("1.0mm", 1.0);
    addPreset("0.5mm", 0.5);
    addPreset("0.25mm", 0.25);
    addPreset("0.1mm", 0.1);

    gridLayout->addRow("Grid Resolution:", gridSpacingLayout);

    m_clearanceSpin = new QDoubleSpinBox();
    m_clearanceSpin->setRange(0.05, 2.0);
    m_clearanceSpin->setSingleStep(0.05);
    m_clearanceSpin->setValue(0.2);
    m_clearanceSpin->setSuffix(" mm");
    gridLayout->addRow("Clearance Spacing:", m_clearanceSpin);

    m_heuristicWeightSpin = new QDoubleSpinBox();
    m_heuristicWeightSpin->setRange(1.0, 2.5);
    m_heuristicWeightSpin->setDecimals(2);
    m_heuristicWeightSpin->setSingleStep(0.05);
    m_heuristicWeightSpin->setValue(1.25);
    m_heuristicWeightSpin->setToolTip("Weighted A* heuristic multiplier (1.00 = exact shortest path; 1.25–1.60 = faster convergence on large dense boards).");
    gridLayout->addRow("Weighted A* Factor:", m_heuristicWeightSpin);

    m_maxIterSpin = new QSpinBox();
    m_maxIterSpin->setRange(1000, 1000000);
    m_maxIterSpin->setSingleStep(10000);
    m_maxIterSpin->setValue(30000);
    gridLayout->addRow("Max A* Iterations:", m_maxIterSpin);

    m_maxRipUpRoundsSpin = new QSpinBox();
    m_maxRipUpRoundsSpin->setRange(0, 20);
    m_maxRipUpRoundsSpin->setValue(2);
    gridLayout->addRow("Max Rip-Up Retries:", m_maxRipUpRoundsSpin);

    m_maxRipUpCountSpin = new QSpinBox();
    m_maxRipUpCountSpin->setRange(10, 2000);
    m_maxRipUpCountSpin->setSingleStep(50);
    m_maxRipUpCountSpin->setValue(250);
    gridLayout->addRow("Max Rip-Up Traces/Round:", m_maxRipUpCountSpin);

    auto markCustomPreset = [this]() {
        if (!m_applyingPreset && m_routingPresetCombo && m_routingPresetCombo->currentIndex() != 3) {
            m_applyingPreset = true;
            m_routingPresetCombo->setCurrentIndex(3);
            m_applyingPreset = false;
        }
    };
    connect(m_heuristicWeightSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, markCustomPreset);
    connect(m_maxIterSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, markCustomPreset);
    connect(m_maxRipUpRoundsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, markCustomPreset);
    connect(m_maxRipUpCountSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, markCustomPreset);

    m_routingPresetCombo->setCurrentIndex(1); // Balanced (Recommended)

    layout->addWidget(gridGroup);

    // 3. Stackup Copper Layers Card (2 / 4 / 6 / 8 Layers)
    QGroupBox* layerGroup = new QGroupBox("Stackup Routing Layers");
    QVBoxLayout* layerMainLayout = new QVBoxLayout(layerGroup);

    QHBoxLayout* stackPresetLayout = new QHBoxLayout();
    stackPresetLayout->addWidget(new QLabel("Copper Stackup:", this));
    m_layerCountCombo = new QComboBox(this);
    m_layerCountCombo->addItem("2 Layers (F.Cu, B.Cu)", 2);
    m_layerCountCombo->addItem("4 Layers (F.Cu, In1..In2, B.Cu)", 4);
    m_layerCountCombo->addItem("6 Layers (F.Cu, In1..In4, B.Cu)", 6);
    m_layerCountCombo->addItem("8 Layers (F.Cu, In1..In6, B.Cu)", 8);
    const int curCount = PCBLayerManager::instance().copperLayerCount();
    int presetIdx = m_layerCountCombo->findData(curCount);
    if (presetIdx < 0) presetIdx = 0;
    m_layerCountCombo->setCurrentIndex(presetIdx);
    connect(m_layerCountCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        const int count = m_layerCountCombo->itemData(idx).toInt();
        if (count >= 2) {
            PCBLayerManager::instance().setCopperLayerCount(count);
            rebuildLayerCheckboxes();
        }
    });
    stackPresetLayout->addWidget(m_layerCountCombo);
    stackPresetLayout->addStretch();
    layerMainLayout->addLayout(stackPresetLayout);

    m_layerChecksGrid = new QGridLayout();
    m_layerChecksGrid->setHorizontalSpacing(12);
    m_layerChecksGrid->setVerticalSpacing(4);
    layerMainLayout->addLayout(m_layerChecksGrid);
    rebuildLayerCheckboxes();

    QHBoxLayout* layerBtnLayout = new QHBoxLayout();
    m_selectAllLayersBtn = new QPushButton("Select All Layers", this);
    m_selectAllLayersBtn->setStyleSheet("padding: 2px 6px; font-size: 11px;");
    connect(m_selectAllLayersBtn, &QPushButton::clicked, this, [this]() {
        for (auto* chk : m_layerChecks.values()) chk->setChecked(true);
    });
    layerBtnLayout->addWidget(m_selectAllLayersBtn);

    m_topBottomOnlyBtn = new QPushButton("Top & Bottom Only", this);
    m_topBottomOnlyBtn->setStyleSheet("padding: 2px 6px; font-size: 11px;");
    connect(m_topBottomOnlyBtn, &QPushButton::clicked, this, [this]() {
        for (auto it = m_layerChecks.begin(); it != m_layerChecks.end(); ++it) {
            bool isTopOrBottom = (it.key() == PCBLayerManager::TopCopper || it.key() == PCBLayerManager::BottomCopper);
            it.value()->setChecked(isTopOrBottom);
        }
    });
    layerBtnLayout->addWidget(m_topBottomOnlyBtn);

    m_blindBuriedViasCheck = new QCheckBox("Blind/Buried Vias (HDI)", this);
    m_blindBuriedViasCheck->setChecked(false);
    layerBtnLayout->addWidget(m_blindBuriedViasCheck);

    m_viaInPadCheck = new QCheckBox("Via-in-Pad (HDI VIPPO)", this);
    m_viaInPadCheck->setChecked(false);
    m_viaInPadCheck->setToolTip("Allow blind laser microvias directly inside fine-pitch SMD pads (automatically enables HDI vias).");
    connect(m_viaInPadCheck, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked && m_blindBuriedViasCheck) m_blindBuriedViasCheck->setChecked(true);
    });
    layerBtnLayout->addWidget(m_viaInPadCheck);
    layerBtnLayout->addStretch();
    layerMainLayout->addLayout(layerBtnLayout);

    layout->addWidget(layerGroup);

    // 4. Advanced Topology Options
    QGroupBox* advGroup = new QGroupBox("Multi-Layer Topology & Directional Bias");
    QVBoxLayout* advLayout = new QVBoxLayout(advGroup);

    QHBoxLayout* biasLayout = new QHBoxLayout();
    m_directionalBiasCheck = new QCheckBox("Orthogonal Manhattan layer direction bias (H/V alternating)", this);
    m_directionalBiasCheck->setChecked(true);
    biasLayout->addWidget(m_directionalBiasCheck);

    m_biasPenaltySpin = new QDoubleSpinBox();
    m_biasPenaltySpin->setRange(1.0, 10.0);
    m_biasPenaltySpin->setSingleStep(0.2);
    m_biasPenaltySpin->setValue(1.6);
    m_biasPenaltySpin->setPrefix("Penalty: ");
    biasLayout->addWidget(m_biasPenaltySpin);
    advLayout->addLayout(biasLayout);

    m_diagonalCheck = new QCheckBox("Allow 45° diagonal moves (faster but less clean)");
    advLayout->addWidget(m_diagonalCheck);

    m_optimizeLengthCheck = new QCheckBox("Optimize for shortest trace length (Euclidean heuristic)");
    m_optimizeLengthCheck->setChecked(true);
    advLayout->addWidget(m_optimizeLengthCheck);

    m_negotiatedCongestionCheck = new QCheckBox("PathFinder negotiated congestion routing (iterative history-based rip-up)", this);
    m_negotiatedCongestionCheck->setChecked(false);
    m_negotiatedCongestionCheck->setToolTip("Negotiates congested corridors across rounds using persistent history costs, followed by a strict DRC-clean legalization pass.");
    advLayout->addWidget(m_negotiatedCongestionCheck);

    layout->addWidget(advGroup);

    // Start Routing Button
    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch();
    m_startBtn = new QPushButton("Start Auto-Routing");
    m_startBtn->setMinimumWidth(180);
    m_startBtn->setFixedHeight(34);
    connect(m_startBtn, &QPushButton::clicked, this, &AutoRouterDialog::onStartRouting);
    btnLayout->addWidget(m_startBtn);
    layout->addLayout(btnLayout);

    QScrollArea* scrollArea = new QScrollArea(this);
    scrollArea->setWidget(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    m_tabs->addTab(scrollArea, "Routing Options");
}

void AutoRouterDialog::setupProgressTab() {
    QWidget* page = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);

    m_statusLabel = new QLabel("Ready to start auto-routing.");
    m_statusLabel->setStyleSheet(QString("font-weight: bold; font-size: 13px; color: %1;").arg(PcbDialogStyle::statusInfoColor()));
    layout->addWidget(m_statusLabel);

    m_currentNetLabel = new QLabel("Current net: -");
    layout->addWidget(m_currentNetLabel);

    m_progressBar = new QProgressBar();
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setFixedHeight(22);
    layout->addWidget(m_progressBar);

    m_logEdit = new QTextEdit();
    m_logEdit->setReadOnly(true);
    m_logEdit->setStyleSheet("font-family: monospace;");
    layout->addWidget(m_logEdit);

    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch();
    m_stopBtn = new QPushButton("Stop Routing");
    m_stopBtn->setStyleSheet(PcbDialogStyle::dangerButtonStyle());
    m_stopBtn->setEnabled(false);
    connect(m_stopBtn, &QPushButton::clicked, this, &AutoRouterDialog::onStopRouting);
    btnLayout->addWidget(m_stopBtn);
    layout->addLayout(btnLayout);

    QScrollArea* scrollArea = new QScrollArea(this);
    scrollArea->setWidget(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    m_tabs->addTab(scrollArea, "Progress & Logs");
}

void AutoRouterDialog::setupResultsTab() {
    QWidget* page = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);

    m_resultsEdit = new QTextEdit();
    m_resultsEdit->setReadOnly(true);
    m_resultsEdit->setStyleSheet("font-family: monospace;");
    layout->addWidget(m_resultsEdit);

    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch();
    m_closeBtn = new QPushButton("Close");
    connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::accept);
    btnLayout->addWidget(m_closeBtn);
    layout->addLayout(btnLayout);

    QScrollArea* scrollArea = new QScrollArea(this);
    scrollArea->setWidget(page);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    m_tabs->addTab(scrollArea, "Results");
}

void AutoRouterDialog::rebuildLayerCheckboxes() {
    if (!m_layerChecksGrid) return;
    while (QLayoutItem* item = m_layerChecksGrid->takeAt(0)) {
        if (QWidget* w = item->widget()) {
            w->deleteLater();
        }
        delete item;
    }
    m_layerChecks.clear();
    const auto copperLayers = PCBLayerManager::instance().copperLayers();
    const int cols = 4;
    for (int i = 0; i < copperLayers.size(); ++i) {
        const PCBLayer* layer = copperLayers[i];
        if (!layer) continue;
        QCheckBox* chk = new QCheckBox(layer->name(), this);
        chk->setChecked(true);
        m_layerChecks[layer->id()] = chk;
        m_layerChecksGrid->addWidget(chk, i / cols, i % cols);
    }
}

void AutoRouterDialog::applyRoutingPreset(int presetIndex) {
    if (m_applyingPreset || !m_heuristicWeightSpin || !m_maxIterSpin ||
        !m_maxRipUpRoundsSpin || !m_maxRipUpCountSpin) {
        return;
    }
    if (presetIndex < 0 || presetIndex > 2) return; // Custom

    m_applyingPreset = true;
    switch (presetIndex) {
        case 0: // Fast (Quick Draft)
            m_heuristicWeightSpin->setValue(1.60);
            m_maxIterSpin->setValue(15000);
            m_maxRipUpRoundsSpin->setValue(1);
            m_maxRipUpCountSpin->setValue(150);
            break;
        case 1: // Balanced (Recommended)
            m_heuristicWeightSpin->setValue(1.25);
            m_maxIterSpin->setValue(30000);
            m_maxRipUpRoundsSpin->setValue(2);
            m_maxRipUpCountSpin->setValue(250);
            break;
        case 2: // Thorough (High Completion)
            m_heuristicWeightSpin->setValue(1.60);
            m_maxIterSpin->setValue(50000);
            m_maxRipUpRoundsSpin->setValue(3);
            m_maxRipUpCountSpin->setValue(400);
            break;
        default:
            break;
    }
    m_applyingPreset = false;
}

PCBAutoRouter::RouterConfig AutoRouterDialog::collectConfig() {
    PCBAutoRouter::RouterConfig config;
    config.gridSpacing = m_gridSpacingSpin->value();
    config.clearance = m_clearanceSpin->value();
    if (m_heuristicWeightSpin) {
        config.heuristicWeight = m_heuristicWeightSpin->value();
    }
    config.maxIterations = m_maxIterSpin->value();
    config.maxRipUpRounds = m_maxRipUpRoundsSpin->value();
    if (m_maxRipUpCountSpin) {
        config.maxRipUpCount = m_maxRipUpCountSpin->value();
    }
    config.allowDiagonals = m_diagonalCheck->isChecked();
    config.optimizeTraceLength = m_optimizeLengthCheck->isChecked();
    config.enableDirectionalBias = m_directionalBiasCheck->isChecked();
    config.directionalBiasPenalty = m_biasPenaltySpin->value();

    if (m_layerCountCombo) {
        config.targetLayerCount = m_layerCountCombo->currentData().toInt();
    }
    if (m_blindBuriedViasCheck) {
        config.allowBlindBuriedVias = m_blindBuriedViasCheck->isChecked();
    }
    if (m_viaInPadCheck) {
        config.allowViaInPad = m_viaInPadCheck->isChecked();
        if (config.allowViaInPad) {
            config.allowBlindBuriedVias = true;
            config.viaRadius = 0.13;
            config.viaToViaSpacing = 0.35;
        }
    }
    if (m_negotiatedCongestionCheck) {
        config.enableNegotiatedCongestion = m_negotiatedCongestionCheck->isChecked();
    }

    config.enabledLayerIds.clear();
    for (auto it = m_layerChecks.cbegin(); it != m_layerChecks.cend(); ++it) {
        if (it.value()->isChecked()) {
            config.enabledLayerIds.insert(it.key());
        }
    }

    if (m_netFilterCombo) {
        switch (m_netFilterCombo->currentIndex()) {
            case 1: config.netScope = PCBAutoRouter::RouterConfig::NetScope::SignalOnly; break;
            case 2: config.netScope = PCBAutoRouter::RouterConfig::NetScope::PowerGroundOnly; break;
            default: config.netScope = PCBAutoRouter::RouterConfig::NetScope::AllNets; break;
        }
    }

    return config;
}

void AutoRouterDialog::onStartRouting() {
    if (!m_scene) {
        QMessageBox::warning(this, "Error", "No PCB scene available.");
        return;
    }

    m_wasCancelled = false;
    m_routingComplete = false;
    m_tabs->setCurrentIndex(1); // Switch to progress tab
    m_startBtn->setEnabled(false);
    m_stopBtn->setEnabled(true);
    m_progressBar->setValue(0);
    m_logEdit->clear();
    m_statusLabel->setText("Routing in progress...");

    // Snapshot pre-existing copper traces & vias so we can wrap changes in a single QUndoCommand macro
    QSet<QGraphicsItem*> preExistingItems;
    QList<PCBItem*> rippedItems;
    for (auto* item : m_scene->items()) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            if (trace->layer() == PCBLayerManager::EdgeCuts) continue; // Never rip board outline
            preExistingItems.insert(trace);
            if (m_ripUpCheck->isChecked()) rippedItems.append(trace);
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            preExistingItems.insert(via);
            if (m_ripUpCheck->isChecked()) rippedItems.append(via);
        }
    }

    bool macroOpen = false;
    if (m_ripUpCheck->isChecked() && !rippedItems.isEmpty()) {
        if (m_undoStack) {
            m_undoStack->beginMacro("Auto-Route PCB");
            macroOpen = true;
            m_undoStack->push(new PCBRemoveItemCommand(m_scene, rippedItems));
        } else {
            for (PCBItem* item : rippedItems) {
                m_scene->removeItem(item);
                delete item;
            }
        }
        m_logEdit->append("[" + QDateTime::currentDateTime().toString("hh:mm:ss") +
                          QString("] Ripped up %1 existing copper trace(s)/via(s).").arg(rippedItems.size()));
    }

    if (m_router) {
        m_router->disconnect(this);
        m_router->deleteLater();
        m_router = nullptr;
    }
    m_router = new PCBAutoRouter(m_scene, this);

    connect(m_router, &PCBAutoRouter::connectionRouted, this, &AutoRouterDialog::onConnectionRouted);
    connect(m_router, &PCBAutoRouter::connectionFailed, this, &AutoRouterDialog::onConnectionFailed);
    connect(m_router, &PCBAutoRouter::progressChanged, this, &AutoRouterDialog::onProgressChanged);
    connect(m_router, &PCBAutoRouter::routingFinished, this, &AutoRouterDialog::onRoutingFinished);

    m_lastConfig = collectConfig();
    m_logEdit->append("[" + QDateTime::currentDateTime().toString("hh:mm:ss") + "] Starting multi-layer auto-router...");
    m_logEdit->append(QString("Grid: %1 mm, Clearance: %2 mm, Max Iterations: %3, Max Rip-Up Rounds: %4")
                      .arg(m_lastConfig.gridSpacing).arg(m_lastConfig.clearance)
                      .arg(m_lastConfig.maxIterations).arg(m_lastConfig.maxRipUpRounds));

    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 20);
    m_router->routeAll(m_lastConfig);

    if (!m_scene) {
        if (macroOpen && m_undoStack) {
            m_undoStack->endMacro();
        }
        return;
    }

    // Record all newly created traces and vias into the undo macro
    if (m_undoStack) {
        QList<PCBItem*> addedItems;
        for (auto* item : m_scene->items()) {
            if (preExistingItems.contains(item)) continue;
            if (auto* trace = dynamic_cast<TraceItem*>(item)) {
                if (trace->layer() != PCBLayerManager::EdgeCuts) addedItems.append(trace);
            } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
                addedItems.append(via);
            }
        }
        if (!addedItems.isEmpty()) {
            if (!macroOpen) {
                m_undoStack->beginMacro("Auto-Route PCB");
                macroOpen = true;
            }
            m_undoStack->push(new PCBAddItemsCommand(m_scene, addedItems));
        }
        if (macroOpen) {
            m_undoStack->endMacro();
        }
    }
}

void AutoRouterDialog::onStopRouting() {
    m_wasCancelled = true;
    if (m_router) {
        m_router->requestStop();
    }
    m_logEdit->append("[" + QDateTime::currentDateTime().toString("hh:mm:ss") + "] Auto-routing cancelled by user.");
    m_statusLabel->setText("Cancelling routing...");
    m_stopBtn->setEnabled(false);
}

void AutoRouterDialog::onConnectionRouted(const QString& netName, int current, int total) {
    m_currentNetLabel->setText(QString("Routing net: %1 (%2/%3)").arg(netName).arg(current).arg(total));
    m_logEdit->append(QString("[%1] Routed net: %2 (%3/%4)")
                      .arg(QDateTime::currentDateTime().toString("hh:mm:ss"))
                      .arg(netName).arg(current).arg(total));
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 15);
}

void AutoRouterDialog::onConnectionFailed(const QString& netName, int current, int total) {
    m_logEdit->append(QString("[%1] Failed to route net: %2 (%3/%4)")
                      .arg(QDateTime::currentDateTime().toString("hh:mm:ss"))
                      .arg(netName).arg(current).arg(total));
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 15);
}

void AutoRouterDialog::onProgressChanged(double progress, const QString& status) {
    m_progressBar->setValue(qRound(qBound(0.0, progress, 1.0) * 100.0));
    m_statusLabel->setText(status);
    QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents, 15);
}

void AutoRouterDialog::onRoutingFinished(const PCBAutoRouter::RouteStats& stats) {
    m_routingComplete = true;
    m_startBtn->setEnabled(true);
    m_stopBtn->setEnabled(false);
    m_progressBar->setValue(m_wasCancelled ? m_progressBar->value() : 100);
    m_statusLabel->setText(m_wasCancelled ? "Auto-routing cancelled." : "Auto-routing complete!");

    m_logEdit->append(QString("[%1] Auto-routing %2. %3/%4 connections routed.")
                      .arg(QDateTime::currentDateTime().toString("hh:mm:ss"))
                      .arg(m_wasCancelled ? "cancelled" : "completed")
                      .arg(stats.routedConnections).arg(stats.totalConnections));

    displayResults(stats);
    m_tabs->setCurrentIndex(2); // Switch to results tab
}

void AutoRouterDialog::displayResults(const PCBAutoRouter::RouteStats& stats) {
    // Run real PCBDRC verification instead of assuming 0 conflicts
    int drcErrors = 0;
    int drcWarnings = 0;
    if (m_scene) {
        PCBDRC drc;
        drc.rules().setMinClearance(m_lastConfig.clearance);
        drc.runQuickCheck(m_scene);
        for (const auto& v : drc.violations()) {
            if (v.severity() == DRCViolation::Error) {
                drcErrors++;
            } else {
                drcWarnings++;
            }
        }
    }

    const QString cBorder = PcbDialogStyle::borderColor();
    const QString cInfo   = PcbDialogStyle::statusInfoColor();
    const QString cOk     = PcbDialogStyle::statusSuccessColor();
    const QString cWarn   = PcbDialogStyle::statusWarningColor();
    const QString cErr    = PcbDialogStyle::statusErrorColor();

    QString html = "<h2>Auto-Router Results</h2>";
    html += QString("<table border='1' cellspacing='0' cellpadding='6' style='border-color: %1;'>").arg(cBorder);
    html += QString("<tr><td><b>Total Connections</b></td><td>%1</td></tr>").arg(stats.totalConnections);
    html += QString("<tr><td><b>Successfully Routed</b></td><td style='color: %1;'><b>%2</b></td></tr>").arg(cInfo).arg(stats.routedConnections);
    html += QString("<tr><td><b>Failed Connections</b></td><td style='color: %1;'><b>%2</b></td></tr>")
            .arg(stats.failedConnections > 0 ? cErr : cOk)
            .arg(stats.failedConnections);
    html += QString("<tr><td><b>Vias Placed</b></td><td>%1</td></tr>").arg(stats.viaCount);
    html += QString("<tr><td><b>Rip-Ups Performed</b></td><td>%1</td></tr>").arg(stats.ripUpCount);
    html += QString("<tr><td><b>Total Trace Length</b></td><td>%1 mm</td></tr>").arg(stats.totalTraceLength, 0, 'f', 2);
    html += QString("<tr><td><b>A* Iterations</b></td><td>%1</td></tr>").arg(stats.iterations);
    if (!stats.tracesPerLayer.isEmpty()) {
        QStringList layerParts;
        for (const PCBLayer* l : PCBLayerManager::instance().copperLayers()) {
            if (!l) continue;
            const int cnt = stats.tracesPerLayer.value(l->id(), 0);
            if (cnt > 0) layerParts << QString("%1: %2").arg(l->name()).arg(cnt);
        }
        if (!layerParts.isEmpty()) {
            html += QString("<tr><td><b>Active Layers (%1)</b></td><td>%2</td></tr>")
                    .arg(stats.activeLayerCount)
                    .arg(layerParts.join(", "));
        }
    }
    html += QString("<tr><td><b>DRC Check</b></td><td style='color: %1;'><b>%2 errors, %3 warnings</b></td></tr>")
            .arg(drcErrors > 0 ? cErr : (drcWarnings > 0 ? cWarn : cOk))
            .arg(drcErrors)
            .arg(drcWarnings);
    html += "</table>";

    if (m_wasCancelled) {
        html += QString("<p style='color: %1;'><b>Routing was cancelled before completion. Use Ctrl+Z to undo partial routes.</b></p>").arg(cWarn);
    } else if (stats.failedConnections == 0 && drcErrors == 0) {
        html += QString("<p style='color: %1;'><b>All net connections were routed successfully with 0 DRC errors!</b></p>").arg(cOk);
    } else if (stats.failedConnections == 0) {
        html += QString("<p style='color: %1;'><b>All connections routed, but DRC reported %2 error(s). Run DRC Panel to inspect.</b></p>").arg(cWarn).arg(drcErrors);
    } else {
        html += QString("<p style='color: %1;'><b>Some dense connections could not be routed. Try reducing grid resolution or increasing rip-up rounds.</b></p>").arg(cWarn);
    }

    m_resultsEdit->setHtml(html);
}
