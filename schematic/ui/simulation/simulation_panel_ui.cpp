/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "simulation_panel.h"
#include "simulation_generator_panel.h"
#include "simulation_design_explorer_panel.h"
#include "../../items/voltage_source_item.h"
#include "../../items/schematic_spice_directive_item.h"
#include "../../items/schematic_page_item.h"
#include "../../items/simulation_net_table_item.h"
#include "../../items/wire_item.h"
#include "../../../simulator/core/sim_value_parser.h"
#include "simulator/core/raw_data_parser.h"
#include "waveform_viewer.h"
#include "simulation_log_dialog.h"
#include "../../../simulator/bridge/sim_audio_engine.h"
#include "theme_manager.h"
#include "config_manager.h"
#include "simulation_manager.h"
#include "../../io/netlist_generator.h"
#include "../../items/schematic_item.h"
#include "../../analysis/spice_netlist_generator.h"
#include "../../io/schematic_file_io.h"
#include "../../analysis/sim_schematic_bridge.h"
#include "../../analysis/net_manager.h"
#include "../../editor/schematic_editor.h"
#include "../../dialogs/spice_step_dialog.h"
#include "../../dialogs/pre_simulation_validation_dialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QLabel>
#include <QDebug>
#include <QDateTime>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QTemporaryFile>
#include <QTextStream>
#include <QTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QChart>
#include <QChartView>
#include <QLineSeries>
#include <QValueAxis>
#include <QLogValueAxis>
#include <QCategoryAxis>
#include <QListWidget>
#include <QSplitter>
#include <QGraphicsView>
#include <QCheckBox>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QToolBar>
#include <QTabWidget>
#include <QStackedWidget>
#include <QScrollArea>
#include <QFileDialog>
#include <QMenu>
#include <QColorDialog>
#include <QInputDialog>
#include <QApplication>
#include <QClipboard>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QShortcut>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QTableWidget>
#include <QSet>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include "../virtual_instruments.h"
#include "si_formatter.h"
#include "../../../simulator/core/sim_math.h"

void SimulationPanel::setupUI() {
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    setObjectName("SimulationPanel");
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString bg = theme ? theme->windowBackground().name() : "#14161a";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");
    setStyleSheet(QString("#SimulationPanel { background-color: %1; }").arg(bg));

    createToolbar(mainLayout);

    QSplitter* mainSplitter = new QSplitter(Qt::Horizontal, this);
    mainSplitter->setHandleWidth(1);
    mainSplitter->setStyleSheet(QString("QSplitter::handle { background-color: %1; }").arg(borderColor));

    createSidebar(mainSplitter);
    createMainView(mainSplitter);

    mainSplitter->setSizes({276, 980});
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainLayout->addWidget(mainSplitter, 1);

    onAnalysisChanged(m_analysisType->currentIndex());
    applyPlotQuality();
    updateCommandDisplay();
    setSimStatus("IDLE", "#64748b");
}

void SimulationPanel::setSimStatus(const QString& stateText, const QString& colorHex) {
    if (!m_statusBadge) return;
    QColor c(colorHex);
    m_statusBadge->setText(QStringLiteral("● ") + stateText);
    m_statusBadge->setStyleSheet(QString(
        "QLabel { color: %1; background: rgba(%2,%3,%4,28); border: 1px solid rgba(%2,%3,%4,95); "
        "border-radius: 10px; padding: 2px 9px; font-size: 10px; font-weight: 700; letter-spacing: 0.5px; }"
    ).arg(colorHex).arg(c.red()).arg(c.green()).arg(c.blue()));

    const bool active = (stateText == "RUNNING" || stateText == "BUILDING" || stateText == "PAUSED");
    if (m_stopButton) {
        m_stopButton->setEnabled(active);
    }
    if (m_runButton) {
        if (stateText == "PAUSED") {
            m_runButton->setText("Resume");
        } else if (stateText == "RUNNING") {
            m_runButton->setText("Restart");
        } else {
            m_runButton->setText("Run");
        }
    }
}

void SimulationPanel::updateIssueHeaderBadge() {
    if (!m_issueHeaderLabel || !m_issueList) return;
    const int n = m_issueList->count();
    m_issueHeaderLabel->setText(n > 0 ? QString("SIM ISSUES (%1)").arg(n) : QString("SIM ISSUES"));
}

void SimulationPanel::filterSignalList(const QString& pattern) {
    if (!m_signalList) return;
    const QString needle = pattern.trimmed();
    for (int i = 0; i < m_signalList->count(); ++i) {
        QListWidgetItem* item = m_signalList->item(i);
        if (!item) continue;
        const bool match = needle.isEmpty() || item->text().contains(needle, Qt::CaseInsensitive);
        item->setHidden(!match);
    }
}

void SimulationPanel::createToolbar(QVBoxLayout* layout) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : (isLight ? "#f8fafc" : "#181b20");
    const QString surfaceBg = isLight ? "#ffffff" : "#22262e";
    const QString hoverBg = isLight ? "#e2e8f0" : "#2d333d";
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";
    const QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#2c313a");

    auto neutralBtnStyle = [&]() {
        return QString(
            "QPushButton { background-color: %1; color: %2; font-weight: 600; font-size: 11px; "
            "padding: 4px 10px; min-height: 20px; border-radius: 4px; border: 1px solid %3; }"
            "QPushButton:hover { background-color: %4; border-color: %5; }"
            "QPushButton:pressed { background-color: %3; }"
            "QPushButton:disabled { color: %6; background-color: %7; border-color: %3; }"
            "QPushButton::menu-indicator { subcontrol-position: right center; subcontrol-origin: padding; right: 5px; }"
        ).arg(surfaceBg, textColor, borderColor, hoverBg, accent, mutedText, panelBg);
    };
    auto accentBtnStyle = [&](const QString& bgColor, const QString& hoverColor) {
        return QString(
            "QPushButton { background-color: %1; color: #ffffff; font-weight: 700; font-size: 11px; "
            "padding: 4px 12px; min-height: 20px; border-radius: 4px; border: 1px solid %1; }"
            "QPushButton:hover { background-color: %2; border-color: %2; }"
            "QPushButton:disabled { background-color: %3; color: %4; border-color: %5; }"
        ).arg(bgColor, hoverColor, surfaceBg, mutedText, borderColor);
    };
    const QString checkboxStyle = QString(
        "QCheckBox { color: %1; font-size: 11px; font-weight: 600; spacing: 5px; padding: 0 3px; }"
        "QCheckBox::indicator { width: 13px; height: 13px; border-radius: 3px; border: 1px solid %2; background: %3; }"
        "QCheckBox::indicator:checked { background: %4; border-color: %4; image: url(:/icons/check.svg); }"
    ).arg(textColor, borderColor, surfaceBg, accent);

    QWidget* bar = new QWidget(this);
    bar->setObjectName("SimTopBar");
    bar->setFixedHeight(40);
    bar->setStyleSheet(QString("#SimTopBar { background-color: %1; border-bottom: 1px solid %2; }").arg(panelBg, borderColor));
    QHBoxLayout* barLay = new QHBoxLayout(bar);
    barLay->setContentsMargins(10, 6, 10, 6);
    barLay->setSpacing(6);

    auto addDivider = [&]() {
        QFrame* sep = new QFrame(bar);
        sep->setFrameShape(QFrame::VLine);
        sep->setFixedWidth(1);
        sep->setFixedHeight(18);
        sep->setStyleSheet(QString("background-color: %1; border: none;").arg(borderColor));
        barLay->addWidget(sep);
    };

    m_runButton = new QPushButton("Run", bar);
    m_runButton->setToolTip("Run or resume simulation (F8)");
    m_runButton->setStyleSheet(accentBtnStyle("#059669", "#10b981"));
    connect(m_runButton, &QPushButton::clicked, this, &SimulationPanel::onRunSimulation);
    barLay->addWidget(m_runButton);

    m_stopButton = new QPushButton("Stop", bar);
    m_stopButton->setToolTip("Stop active simulation");
    m_stopButton->setEnabled(false);
    m_stopButton->setStyleSheet(accentBtnStyle("#b91c1c", "#dc2626"));
    connect(m_stopButton, &QPushButton::clicked, this, [this]() {
        cancelPendingRun();
        SimManager::instance().stopAll();
        setSimStatus("STOPPED", "#94a3b8");
    });
    barLay->addWidget(m_stopButton);

    addDivider();

    QPushButton* probePinBtn = new QPushButton("Probe Canvas", bar);
    probePinBtn->setToolTip("Activate interactive schematic probe tool");
    probePinBtn->setStyleSheet(accentBtnStyle("#2563eb", "#3b82f6"));
    connect(probePinBtn, &QPushButton::clicked, this, [this]() { Q_EMIT placementToolRequested("Probe"); });
    barLay->addWidget(probePinBtn);

    QPushButton* clearProbesBtn = new QPushButton("Clear Probes", bar);
    clearProbesBtn->setToolTip("Clear plotted traces while keeping simulation data");
    clearProbesBtn->setStyleSheet(neutralBtnStyle());
    connect(clearProbesBtn, &QPushButton::clicked, this, [this]() {
        clearAllProbes(ProbeClearScope::ViewsOnly);
    });
    barLay->addWidget(clearProbesBtn);

    addDivider();

    QLabel* overlayLbl = new QLabel("Overlays:", bar);
    overlayLbl->setStyleSheet(QString("color: %1; font-size: 10px; font-weight: 700;").arg(mutedText));
    barLay->addWidget(overlayLbl);

    QCheckBox* showVoltageCheck = new QCheckBox("V", bar);
    showVoltageCheck->setChecked(true);
    showVoltageCheck->setToolTip("Toggle schematic node voltage overlays");
    showVoltageCheck->setStyleSheet(checkboxStyle);
    barLay->addWidget(showVoltageCheck);

    QCheckBox* showCurrentCheck = new QCheckBox("I", bar);
    showCurrentCheck->setChecked(true);
    showCurrentCheck->setToolTip("Toggle schematic branch current overlays");
    showCurrentCheck->setStyleSheet(checkboxStyle);
    barLay->addWidget(showCurrentCheck);

    auto updateOverlays = [this, showVoltageCheck, showCurrentCheck]() {
        Q_EMIT overlayVisibilityChanged(showVoltageCheck->isChecked(), showCurrentCheck->isChecked());
    };
    connect(showVoltageCheck, &QCheckBox::toggled, this, updateOverlays);
    connect(showCurrentCheck, &QCheckBox::toggled, this, updateOverlays);

    m_overlayPreviousRun = new QCheckBox("Prev Run", bar);
    m_overlayPreviousRun->setToolTip("Overlay previous simulation run traces for comparison");
    m_overlayPreviousRun->setStyleSheet(checkboxStyle);
    connect(m_overlayPreviousRun, &QCheckBox::toggled, this, [this](bool) {
        if (m_hasLastResults) plotBuiltinResults(m_lastResults);
    });
    barLay->addWidget(m_overlayPreviousRun);

    barLay->addStretch();

    QPushButton* exportBtn = new QPushButton("Export", bar);
    exportBtn->setToolTip("Export simulation waveforms and measurements");
    exportBtn->setStyleSheet(neutralBtnStyle());
    QMenu* exportMenu = new QMenu(exportBtn);
    exportMenu->setStyleSheet(QString(
        "QMenu { background-color: %1; color: %2; border: 1px solid %3; padding: 4px; }"
        "QMenu::item { padding: 5px 16px; border-radius: 3px; }"
        "QMenu::item:selected { background-color: %4; color: #ffffff; }"
    ).arg(panelBg, textColor, borderColor, accent));
    exportMenu->addAction("Export CSV (.csv)...", this, &SimulationPanel::onExportResultsCsv);
    exportMenu->addAction("Export JSON (.json)...", this, &SimulationPanel::onExportResultsJson);
    exportMenu->addAction("Export Report (.md)...", this, &SimulationPanel::onExportResultsReport);
    exportBtn->setMenu(exportMenu);
    barLay->addWidget(exportBtn);

    QPushButton* netlistBtn = new QPushButton("Netlist", bar);
    netlistBtn->setToolTip("Inspect generated SPICE netlist");
    netlistBtn->setStyleSheet(neutralBtnStyle());
    connect(netlistBtn, &QPushButton::clicked, this, &SimulationPanel::onViewNetlist);
    barLay->addWidget(netlistBtn);

    addDivider();

    m_statusBadge = new QLabel("● IDLE", bar);
    barLay->addWidget(m_statusBadge);

    layout->addWidget(bar);
}

void SimulationPanel::createSidebar(QSplitter* splitter) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : (isLight ? "#f8fafc" : "#181b20");
    const QString surfaceBg = isLight ? "#ffffff" : "#111317";
    const QString hoverBg = isLight ? "#e2e8f0" : "#262b33";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");
    const QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";

    QWidget* sidebar = new QWidget();
    sidebar->setMinimumWidth(220);
    sidebar->setStyleSheet(QString("QWidget { background-color: %1; color: %2; }").arg(panelBg, textColor));
    QVBoxLayout* sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(8, 8, 8, 8);
    sidebarLayout->setSpacing(8);

    m_schematicNameLabel = new QLabel("SOURCE: Active Tab");
    m_schematicNameLabel->setStyleSheet(QString(
        "QLabel { font-weight: 700; font-size: 10px; color: %1; background-color: %2; "
        "padding: 5px 8px; border-radius: 4px; border: 1px solid %3; letter-spacing: 0.3px; }"
    ).arg(accent, surfaceBg, borderColor));
    m_schematicNameLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    sidebarLayout->addWidget(m_schematicNameLabel);

    sidebarLayout->addWidget(createAnalysisSetupWidget());
    sidebarLayout->addWidget(createMonitorWidget(), 1);

    // Log section header + button
    QHBoxLayout* logHdr = new QHBoxLayout();
    logHdr->setContentsMargins(0, 2, 0, 0);
    QLabel* logLbl = new QLabel("ENGINE LOG");
    logLbl->setStyleSheet(QString("font-weight: 700; font-size: 10px; color: %1; letter-spacing: 0.6px;").arg(mutedText));
    logHdr->addWidget(logLbl);
    logHdr->addStretch();

    QPushButton* showFullLogBtn = new QPushButton("Full Log");
    showFullLogBtn->setStyleSheet(QString(
        "QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 3px; "
        "padding: 2px 8px; font-size: 10px; font-weight: 600; }"
        "QPushButton:hover { background: %4; }"
    ).arg(surfaceBg, textColor, borderColor, hoverBg));
    connect(showFullLogBtn, &QPushButton::clicked, this, &SimulationPanel::showDetailedLog);
    logHdr->addWidget(showFullLogBtn);
    sidebarLayout->addLayout(logHdr);

    m_logOutput = new QTextEdit();
    m_logOutput->setReadOnly(true);
    m_logOutput->setMaximumHeight(88);
    m_logOutput->document()->setMaximumBlockCount(1000);
    m_logOutput->setStyleSheet(QString(
        "QTextEdit { background: %1; border: 1px solid %2; border-radius: 4px; "
        "font-family: monospace; font-size: 10px; color: %3; padding: 4px; }"
    ).arg(surfaceBg, borderColor, textColor));
    sidebarLayout->addWidget(m_logOutput);

    QScrollArea* sidebarScroll = new QScrollArea();
    sidebarScroll->setWidgetResizable(true);
    sidebarScroll->setFrameShape(QFrame::NoFrame);
    sidebarScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sidebarScroll->setStyleSheet(QString("QScrollArea { background-color: %1; border-right: 1px solid %2; }").arg(panelBg, borderColor));
    sidebarScroll->setWidget(sidebar);
    splitter->addWidget(sidebarScroll);
}

QWidget* SimulationPanel::createAnalysisSetupWidget() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";
    const QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    const QString cardBg = isLight ? "#ffffff" : "#13161b";
    const QString inputBg = isLight ? "#f8fafc" : "#0e1014";
    const QString inputStyle = QString(
        "QLineEdit, QComboBox, QDoubleSpinBox { background: %1; color: %2; border: 1px solid %3; "
        "border-radius: 3px; padding: 3px 6px; font-size: 11px; }"
        "QLineEdit:focus, QComboBox:focus { border-color: %4; }"
    ).arg(inputBg, textColor, borderColor, accent);
    const QString commandStyle = QString(
        "QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 3px; "
        "padding: 4px 6px; font-family: monospace; font-size: 11px; font-weight: 700; }"
    ).arg(isLight ? "#eff6ff" : "#0f2238", isLight ? "#1d4ed8" : "#60a5fa", isLight ? "#93c5fd" : "#1e3a5f");

    QFrame* card = new QFrame(this);
    card->setObjectName("SimAnalysisCard");
    card->setStyleSheet(QString(
        "#SimAnalysisCard { background: %1; border: 1px solid %2; border-radius: 6px; }"
    ).arg(cardBg, borderColor));

    QVBoxLayout* cardLay = new QVBoxLayout(card);
    cardLay->setContentsMargins(8, 7, 8, 8);
    cardLay->setSpacing(6);

    QLabel* hdr = new QLabel("ANALYSIS SETUP", card);
    hdr->setStyleSheet(QString("font-weight: 700; font-size: 10px; color: %1; letter-spacing: 0.6px; background: transparent;").arg(mutedText));
    cardLay->addWidget(hdr);

    QWidget* formHost = new QWidget(card);
    formHost->setStyleSheet("background: transparent;");
    QFormLayout* layout = new QFormLayout(formHost);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(5);
    layout->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    cardLay->addWidget(formHost);

    m_analysisType = new QComboBox(formHost);
    m_analysisType->addItems({
        "Auto-Detect", "Transient", "DC OP", "DC Sweep", "AC Sweep",
        "RF S-Parameter", "Monte Carlo", "Parametric Sweep", "Sensitivity", "Interactive (Live)"
    });
    m_analysisType->setStyleSheet(inputStyle);
    layout->addRow("Mode:", m_analysisType);

    m_commandLine = new QLineEdit(formHost);
    m_commandLine->setReadOnly(true);
    m_commandLine->setPlaceholderText("Schematic directive (.tran/.ac/...)");
    m_commandLine->setStyleSheet(commandStyle);
    layout->addRow("Active:", m_commandLine);

    m_acSweepType = new QComboBox(formHost);
    m_acSweepType->addItems({"Decade", "Octave", "Linear"});
    m_acSweepType->setStyleSheet(inputStyle);

    m_param1 = new QLineEdit("1u", formHost);
    m_param2 = new QLineEdit("10m", formHost);
    m_param3 = new QLineEdit("0", formHost);
    m_param4 = new QLineEdit(formHost);
    m_param5 = new QLineEdit(formHost);
    m_param6 = new QLineEdit("50", formHost);

    m_steadyCheck = new QCheckBox("Steady State", formHost);
    m_steadyCheck->setStyleSheet(QString(
        "QCheckBox { color: %1; font-size: 11px; spacing: 6px; }"
        "QCheckBox::indicator { width: 13px; height: 13px; border-radius: 3px; border: 1px solid %2; background: %3; }"
        "QCheckBox::indicator:checked { background: %4; border-color: %4; image: url(:/icons/check.svg); }"
    ).arg(textColor, borderColor, inputBg, accent));
    m_steadyTolEdit = new QLineEdit(formHost);
    m_steadyDelayEdit = new QLineEdit(formHost);

    for (QLineEdit* ed : {m_param1, m_param2, m_param3, m_param4, m_param5, m_param6, m_steadyTolEdit, m_steadyDelayEdit}) {
        ed->setStyleSheet(inputStyle);
    }

    layout->addRow("Step:", m_param1);
    layout->addRow("Stop:", m_param2);
    layout->addRow("Start:", m_param3);
    layout->addRow("Source:", m_param4);
    layout->addRow("Port 2:", m_param5);
    layout->addRow("Z0:", m_param6);
    layout->addRow("Sweep:", m_acSweepType);
    layout->addRow("", m_steadyCheck);
    layout->addRow("Tol:", m_steadyTolEdit);
    layout->addRow("Delay:", m_steadyDelayEdit);

    // Hide parameter rows by default (index 0: Auto-Detect)
    for (QWidget* w : {
            static_cast<QWidget*>(m_param1), static_cast<QWidget*>(m_param2), static_cast<QWidget*>(m_param3),
            static_cast<QWidget*>(m_param4), static_cast<QWidget*>(m_param5), static_cast<QWidget*>(m_param6),
            static_cast<QWidget*>(m_acSweepType), static_cast<QWidget*>(m_steadyCheck),
            static_cast<QWidget*>(m_steadyTolEdit), static_cast<QWidget*>(m_steadyDelayEdit)}) {
        w->setVisible(false);
        if (QWidget* lbl = layout->labelForField(w)) lbl->setVisible(false);
    }

    connect(m_analysisType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::onAnalysisChanged);
    connect(m_analysisType, QOverload<int>::of(&QComboBox::activated), this, [this](int) {
        SimManager::instance().stopRealTime();
    });
    connect(m_analysisType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::updateSchematicDirective);
    connect(m_analysisType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::updateCommandDisplay);
    connect(m_param1, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param1, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_param2, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param2, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_param3, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param3, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_param4, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param4, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_param5, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param5, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_param6, &QLineEdit::textChanged, this, &SimulationPanel::updateSchematicDirective);
    connect(m_param6, &QLineEdit::textChanged, this, &SimulationPanel::updateCommandDisplay);
    connect(m_acSweepType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::onAcSweepTypeChanged);
    connect(m_acSweepType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::updateSchematicDirective);
    connect(m_acSweepType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &SimulationPanel::updateCommandDisplay);
    connect(m_steadyCheck, &QCheckBox::toggled, this, [this](bool) {
        if (m_analysisType && m_analysisType->currentIndex() == 1) onAnalysisChanged(1);
    });
    connect(m_steadyCheck, &QCheckBox::toggled, this, &SimulationPanel::updateSchematicDirective);
    connect(m_steadyCheck, &QCheckBox::toggled, this, &SimulationPanel::updateCommandDisplay);
    connect(m_commandLine, &QLineEdit::editingFinished, this, [this]() { parseCommandText(m_commandLine->text()); });

    return card;
}

QWidget* SimulationPanel::createMonitorWidget() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString surfaceBg = isLight ? "#ffffff" : "#111317";
    const QString hoverBg = isLight ? "#e2e8f0" : "#262b33";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");
    const QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";

    QWidget* monitor = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(monitor);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(5);

    // Header row with All / None quick buttons
    QHBoxLayout* hdr = new QHBoxLayout();
    hdr->setContentsMargins(0, 0, 0, 0);
    hdr->setSpacing(4);
    QLabel* title = new QLabel("TRACE MONITOR");
    title->setStyleSheet(QString("font-weight: 700; font-size: 10px; color: %1; letter-spacing: 0.6px;").arg(mutedText));
    hdr->addWidget(title);
    hdr->addStretch();

    const QString miniBtnStyle = QString(
        "QPushButton { background: %1; color: %2; border: 1px solid %3; border-radius: 3px; "
        "padding: 1px 6px; font-size: 9px; font-weight: 600; }"
        "QPushButton:hover { background: %4; }"
    ).arg(surfaceBg, mutedText, borderColor, hoverBg);

    QPushButton* allBtn = new QPushButton("All");
    allBtn->setToolTip("Show all visible traces");
    allBtn->setStyleSheet(miniBtnStyle);
    connect(allBtn, &QPushButton::clicked, this, [this]() {
        if (!m_signalList) return;
        for (int i = 0; i < m_signalList->count(); ++i) {
            if (auto* item = m_signalList->item(i); item && !item->isHidden()) {
                item->setCheckState(Qt::Checked);
            }
        }
    });
    hdr->addWidget(allBtn);

    QPushButton* noneBtn = new QPushButton("None");
    noneBtn->setToolTip("Hide all visible traces");
    noneBtn->setStyleSheet(miniBtnStyle);
    connect(noneBtn, &QPushButton::clicked, this, [this]() {
        if (!m_signalList) return;
        for (int i = 0; i < m_signalList->count(); ++i) {
            if (auto* item = m_signalList->item(i); item && !item->isHidden()) {
                item->setCheckState(Qt::Unchecked);
            }
        }
    });
    hdr->addWidget(noneBtn);
    layout->addLayout(hdr);

    // Inline trace filter search box
    m_signalFilterEdit = new QLineEdit();
    m_signalFilterEdit->setPlaceholderText("Filter traces (e.g. V(, I()...");
    m_signalFilterEdit->setClearButtonEnabled(true);
    m_signalFilterEdit->setStyleSheet(QString(
        "QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 4px; "
        "padding: 3px 7px; font-size: 11px; }"
        "QLineEdit:focus { border-color: %4; }"
    ).arg(surfaceBg, textColor, borderColor, accent));
    connect(m_signalFilterEdit, &QLineEdit::textChanged, this, &SimulationPanel::filterSignalList);
    layout->addWidget(m_signalFilterEdit);

    m_signalList = new QListWidget();
    m_signalList->setStyleSheet(QString(
        "QListWidget { background: %1; border: 1px solid %2; border-radius: 4px; color: %3; font-size: 11px; outline: none; }"
        "QListWidget::item { padding: 4px 6px; border-bottom: 1px solid %2; }"
        "QListWidget::item:selected { background: rgba(59,130,246,45); color: %3; }"
        "QListWidget::indicator { width: 13px; height: 13px; border-radius: 3px; border: 1px solid %2; background: %1; }"
        "QListWidget::indicator:checked { background: %4; border-color: %4; image: url(:/icons/check.svg); }"
    ).arg(surfaceBg, borderColor, textColor, accent));
    m_signalList->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_signalList, 2);

    connect(m_signalList, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        QString seriesName = item->text();
        bool isVisible = (item->checkState() == Qt::Checked);

        if (isVisible) {
            m_persistentCheckedSignals.insert(seriesName);
        } else {
            QMutableSetIterator<QString> it(m_persistentCheckedSignals);
            while (it.hasNext()) {
                if (it.next().compare(seriesName, Qt::CaseInsensitive) == 0) {
                    it.remove();
                }
            }

            if (m_realTimeSeries.contains(seriesName)) {
                if (QLineSeries* rtSeries = m_realTimeSeries.take(seriesName).data()) {
                    if (m_chart && m_chart->series().contains(rtSeries)) {
                        m_chart->removeSeries(rtSeries);
                    }
                    delete rtSeries;
                }
            }
        }

        if (m_waveformViewer) {
            m_waveformViewer->setSignalChecked(seriesName, isVisible);
            m_waveformViewer->updatePlot(false);
        }
        m_spectrumDirty = true;
    });
    connect(m_signalList, &QListWidget::customContextMenuRequested, this, &SimulationPanel::onSignalListContextMenuRequested);

    m_issueHeaderLabel = new QLabel("SIM ISSUES");
    m_issueHeaderLabel->setStyleSheet(QString("font-weight: 700; font-size: 10px; color: %1; letter-spacing: 0.6px; margin-top: 4px;").arg(mutedText));
    layout->addWidget(m_issueHeaderLabel);

    m_issueList = new QListWidget();
    m_issueList->setStyleSheet(QString(
        "QListWidget { background: %1; border: 1px solid %2; border-radius: 4px; color: %3; font-size: 10px; outline: none; }"
        "QListWidget::item { padding: 3px 5px; border-bottom: 1px solid %2; }"
        "QListWidget::item:hover { background: %4; }"
    ).arg(surfaceBg, borderColor, textColor, hoverBg));
    auto emitTargetForItem = [this](QListWidgetItem* item) {
        if (!item) return;
        const QString targetType = item->data(Qt::UserRole + 1).toString();
        const QString targetId = item->data(Qt::UserRole + 2).toString();
        if (!targetType.isEmpty() && !targetId.isEmpty()) {
            Q_EMIT simulationTargetRequested(targetType, targetId);
        }
    };
    connect(m_issueList, &QListWidget::itemClicked, this, emitTargetForItem);
    connect(m_issueList, &QListWidget::itemDoubleClicked, this, emitTargetForItem);
    layout->addWidget(m_issueList, 1);

    return monitor;
}

void SimulationPanel::createMainView(QSplitter* splitter) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString chartBg = isLight ? "#ffffff" : "#0b0d11";
    const QString chartPlotBg = isLight ? "#f8fafc" : "#0e1117";
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";
    const QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");
    const QString panelBg = theme ? theme->panelBackground().name() : (isLight ? "#f8fafc" : "#181b20");

    QWidget* container = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(container);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_viewTabs = new QTabWidget();
    m_viewTabs->setDocumentMode(true);
    m_viewTabs->setStyleSheet(QString(
        "QTabWidget::pane { border: 1px solid %1; border-radius: 4px; background: %2; }"
        "QTabBar::tab { background: transparent; color: %3; padding: 6px 14px; font-size: 11px; font-weight: 600; "
        "border-bottom: 2px solid transparent; margin-right: 2px; }"
        "QTabBar::tab:hover { color: %4; background: rgba(148,163,184,18); }"
        "QTabBar::tab:selected { color: %5; border-bottom: 2px solid %5; }"
    ).arg(borderColor, panelBg, mutedText, textColor, accent));

    m_chart = new QChart();
    m_chart->setBackgroundBrush(QBrush(QColor(chartBg)));
    m_chart->setPlotAreaBackgroundBrush(QBrush(QColor(chartPlotBg)));
    m_chart->setPlotAreaBackgroundVisible(true);
    m_plotView = new QChartView(m_chart);
    m_plotView->setStyleSheet(QString("border: none; background: %1;").arg(chartBg));

    m_waveformViewer = new WaveformViewer();
    // Full-panel mode already shows TRACE MONITOR and SOURCE in the sidebar;
    // hide WaveformViewer's redundant inner list & source label until detached to dock.
    m_waveformViewer->setNodeListVisible(false);
    m_waveformViewer->setSourceLabelVisible(false);
    connect(m_waveformViewer, &WaveformViewer::signalCrossProbeRequested,
            this, &SimulationPanel::simulationTargetRequested);

    QStackedWidget* wavesStack = new QStackedWidget();
    wavesStack->addWidget(m_waveformViewer);
    wavesStack->addWidget(m_plotView);

    m_viewTabs->addTab(wavesStack, "Waves");

    m_spectrumChart = new QChart();
    m_spectrumChart->setBackgroundBrush(QBrush(QColor(chartBg)));
    m_spectrumChart->setPlotAreaBackgroundBrush(QBrush(QColor(chartPlotBg)));
    m_spectrumChart->setPlotAreaBackgroundVisible(true);
    m_spectrumChart->legend()->setLabelColor(QColor(textColor));
    m_spectrumView = new QChartView(m_spectrumChart);
    m_spectrumView->setStyleSheet(QString("border: none; background: %1;").arg(chartBg));
    m_spectrumTab = new QWidget();
    QVBoxLayout* specLay = new QVBoxLayout(m_spectrumTab);
    specLay->setContentsMargins(6, 6, 6, 6);
    specLay->setSpacing(6);

    m_designExplorerPanel = new SimulationDesignExplorerPanel(this);
    m_designExplorerPanel->setSpectrumChart(m_spectrumChart);

    QHBoxLayout* specHeader = new QHBoxLayout();
    const QString comboStyle = QString(
        "QComboBox { background: %1; color: %2; border: 1px solid %3; border-radius: 3px; padding: 2px 6px; font-size: 11px; }"
    ).arg(chartBg, textColor, borderColor);
    m_designExplorerPanel->steppedMeasSeriesCombo()->setStyleSheet(comboStyle);
    m_designExplorerPanel->steppedMeasAxisCombo()->setStyleSheet(comboStyle);
    specHeader->addWidget(new QLabel("Stepped:"));
    specHeader->addWidget(m_designExplorerPanel->steppedMeasSeriesCombo());
    specHeader->addWidget(new QLabel("Axis:"));
    specHeader->addWidget(m_designExplorerPanel->steppedMeasAxisCombo());
    specHeader->addStretch();
    specLay->addLayout(specHeader);

    specLay->addWidget(m_spectrumView);
    m_viewTabs->addTab(m_spectrumTab, "Spectrum");

    m_rfTab = new QWidget();
    QVBoxLayout* rfLay = new QVBoxLayout(m_rfTab);
    rfLay->setContentsMargins(6, 6, 6, 6);
    m_smithChart = new SmithChartWidget();
    rfLay->addWidget(m_smithChart);
    m_viewTabs->addTab(m_rfTab, "RF Analysis");

    m_generatorPanel = new SimulationGeneratorPanel(m_scene, m_netManager, m_projectDir, this);
    connect(m_generatorPanel, &SimulationGeneratorPanel::commandLineTextRequested, this, [this](QString& text) {
        if (m_commandLine) text = m_commandLine->text();
    });
    connect(m_generatorPanel, &SimulationGeneratorPanel::commandLineTextChanged, this, [this](const QString& text) {
        if (m_commandLine) m_commandLine->setText(text);
    });
    connect(m_generatorPanel, &SimulationGeneratorPanel::logMessage, this, &SimulationPanel::onLogReceived);
    m_viewTabs->addTab(m_generatorPanel, "Generators");

    QWidget* measTab = createMeasurementsWidget();
    m_viewTabs->addTab(measTab, "Measurements");

    m_efficiencyTab = new QWidget();
    QVBoxLayout* effLay = new QVBoxLayout(m_efficiencyTab);
    effLay->setContentsMargins(10, 10, 10, 10);
    effLay->setSpacing(8);

    m_efficiencySummaryLabel = new QLabel("Run a transient simulation to compute power efficiency.");
    m_efficiencySummaryLabel->setStyleSheet(QString(
        "QLabel { color: %1; font-weight: 700; font-size: 12px; padding: 6px 10px; "
        "background: %2; border: 1px solid %3; border-radius: 4px; }"
    ).arg(textColor, chartBg, borderColor));
    effLay->addWidget(m_efficiencySummaryLabel);

    m_efficiencyTable = new QTableWidget(0, 2);
    m_efficiencyTable->setHorizontalHeaderLabels({"Metric", "Value"});
    m_efficiencyTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_efficiencyTable->verticalHeader()->hide();
    m_efficiencyTable->setAlternatingRowColors(true);
    m_efficiencyTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_efficiencyTable->setStyleSheet(QString(
        "QTableWidget { background: %1; alternate-background-color: %2; color: %3; border: 1px solid %4; gridline-color: %4; }"
        "QHeaderView::section { background: %2; color: %5; font-weight: 700; font-size: 11px; padding: 5px; border: none; border-bottom: 1px solid %4; }"
    ).arg(chartBg, panelBg, textColor, borderColor, mutedText));
    effLay->addWidget(m_efficiencyTable);
    m_viewTabs->addTab(m_efficiencyTab, "Efficiency");

    m_designExplorerTab = m_designExplorerPanel;
    m_viewTabs->addTab(m_designExplorerTab, "Explorer");

    m_scopeContainer = wavesStack;
    layout->addWidget(m_viewTabs);

    // Timeline / Time-Travel Control
    QWidget* timelineContainer = new QWidget();
    timelineContainer->setStyleSheet(QString("background: %1; border: 1px solid %2; border-radius: 4px;").arg(panelBg, borderColor));
    QHBoxLayout* timelineLay = new QHBoxLayout(timelineContainer);
    timelineLay->setContentsMargins(8, 4, 8, 4);
    timelineLay->setSpacing(8);

    m_timelineIcon = new QLabel("TIME");
    m_timelineIcon->setStyleSheet(QString(
        "QLabel { color: %1; background: rgba(59,130,246,24); border: 1px solid rgba(59,130,246,75); "
        "border-radius: 3px; padding: 2px 6px; font-size: 9px; font-weight: 700; letter-spacing: 0.6px; }"
    ).arg(accent));
    timelineLay->addWidget(m_timelineIcon);

    m_timelineSlider = new QSlider(Qt::Horizontal);
    m_timelineSlider->setRange(0, 1000);
    m_timelineSlider->setEnabled(false);
    m_timelineSlider->setMinimumHeight(24);
    m_timelineSlider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_timelineSlider->setStyleSheet(QString(
        "QSlider { background: transparent; border: none; }"
        "QSlider::groove:horizontal { border: 1px solid %1; height: 4px; background: %2; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: %3; border-radius: 2px; }"
        "QSlider::handle:horizontal { background: %3; border: 2px solid %4; width: 12px; height: 12px; margin: -5px 0; border-radius: 7px; }"
    ).arg(borderColor, chartBg, accent, panelBg));
    timelineLay->addWidget(m_timelineSlider);

    m_timelineLabel = new QLabel("---");
    m_timelineLabel->setFixedWidth(92);
    m_timelineLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_timelineLabel->setStyleSheet(QString("font-family: monospace; font-size: 11px; font-weight: 700; color: %1; border: none; background: transparent;").arg(textColor));
    timelineLay->addWidget(m_timelineLabel);

    layout->addWidget(timelineContainer);
    splitter->addWidget(container);

    // Lazy spectrum rebuild only when switching to Spectrum tab (avoid full WaveformViewer teardown on every tab click)
    connect(m_viewTabs, &QTabWidget::currentChanged, this, [this](int) {
        if (m_hasLastResults && m_spectrumDirty && m_viewTabs->currentWidget() == m_spectrumTab) {
            rebuildSpectrumChart(m_lastResults);
        }
    });

    connect(m_timelineSlider, &QSlider::valueChanged, this, &SimulationPanel::onTimelineValueChanged);
}

QWidget* SimulationPanel::createMeasurementsWidget() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString bg = isLight ? "#ffffff" : "#0b0d11";
    const QString altBg = isLight ? "#f8fafc" : "#13161c";
    const QString textColor = theme ? theme->textColor().name() : (isLight ? "#0f172a" : "#e2e8f0");
    const QString mutedText = isLight ? "#475569" : "#94a3b8";
    const QString borderColor = theme ? theme->panelBorder().name() : (isLight ? "#cbd5e1" : "#272b33");

    QWidget* widget = new QWidget();
    QVBoxLayout* layout = new QVBoxLayout(widget);
    layout->setContentsMargins(8, 8, 8, 8);

    m_measurementsTable = new QTableWidget(0, 7);
    m_measurementsTable->setHorizontalHeaderLabels({"Signal", "Pk-Pk", "Mean", "RMS", "Min / Max", "Freq", "Δ(Cursor)"});
    m_measurementsTable->setStyleSheet(QString(
        "QTableWidget { background: %1; alternate-background-color: %2; color: %3; border: 1px solid %4; "
        "gridline-color: %4; font-family: monospace; font-size: 11px; }"
        "QHeaderView::section { background: %2; color: %5; font-family: sans-serif; font-weight: 700; "
        "font-size: 10px; padding: 5px 6px; border: none; border-bottom: 1px solid %4; }"
    ).arg(bg, altBg, textColor, borderColor, mutedText));
    m_measurementsTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_measurementsTable->horizontalHeader()->setStretchLastSection(true);
    m_measurementsTable->verticalHeader()->hide();
    m_measurementsTable->setAlternatingRowColors(true);
    m_measurementsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);

    layout->addWidget(m_measurementsTable);
    return widget;
}

void SimulationPanel::onViewNetlist() {
    updateSchematicDirective();
    QDialog* dlg = new QDialog(this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->setWindowTitle("Generated SPICE Netlist");
    dlg->resize(640, 520);
    if (ThemeManager::theme()) {
        dlg->setStyleSheet(ThemeManager::theme()->widgetStylesheet());
    }
    QVBoxLayout* lay = new QVBoxLayout(dlg);
    QTextEdit* edit = new QTextEdit;
    edit->setReadOnly(true);
    edit->setPlainText(generateSpiceNetlist());
    edit->setStyleSheet("font-family: monospace;");
    lay->addWidget(edit);
    dlg->show();
}

void SimulationPanel::onAnalysisChanged(int index) {
    if (m_waveformViewer) {
        m_waveformViewer->setAcMode(index == 4 || index == 5); // AC or S-Parameter
    }
    Q_EMIT analysisModeChanged();

    if (m_commandLine) {
        m_commandLine->setReadOnly(index == 0);
    }

    if (!m_param1 || !m_param1->parentWidget()) return;
    QFormLayout* layout = qobject_cast<QFormLayout*>(m_param1->parentWidget()->layout());
    if (!layout) return;

    auto setLabel = [&](QWidget* field, const QString& text) {
        if (!field) return;
        field->setVisible(true);
        if (auto* lbl = qobject_cast<QLabel*>(layout->labelForField(field))) {
            lbl->setText(text);
            lbl->setVisible(true);
        }
    };

    auto hideAll = [&]() {
        for (QWidget* w : {
                static_cast<QWidget*>(m_param1), static_cast<QWidget*>(m_param2), static_cast<QWidget*>(m_param3),
                static_cast<QWidget*>(m_param4), static_cast<QWidget*>(m_param5), static_cast<QWidget*>(m_param6),
                static_cast<QWidget*>(m_acSweepType), static_cast<QWidget*>(m_steadyCheck),
                static_cast<QWidget*>(m_steadyTolEdit), static_cast<QWidget*>(m_steadyDelayEdit)}) {
            if (w) {
                w->setVisible(false);
                if (QWidget* lbl = layout->labelForField(w)) lbl->setVisible(false);
            }
        }
    };

    hideAll();

    if (index == 0) { // Auto-Detect
        if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
    } else if (index == 1) { // Transient
        setLabel(m_param1, "Step:");
        setLabel(m_param2, "Stop Time:");
        setLabel(m_param3, "Start Time:");
        setLabel(m_steadyCheck, "Steady:");
        if (m_steadyCheck && m_steadyCheck->isChecked()) {
            setLabel(m_steadyTolEdit, "ssTol:");
            setLabel(m_steadyDelayEdit, "ssDelay:");
        }
        if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
    } else if (index == 2) { // DC OP
        if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
    } else if (index == 3) { // DC Sweep
        setLabel(m_param1, "Start:");
        setLabel(m_param2, "Stop:");
        setLabel(m_param3, "Step:");
        setLabel(m_param4, "Source:");
        if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
    } else if (index == 4) { // AC Sweep
        setLabel(m_param1, "Start Freq:");
        setLabel(m_param2, "Stop Freq:");
        setLabel(m_param3, "Pts/Dec:");
        setLabel(m_param4, "Source:");
        setLabel(m_acSweepType, "Sweep:");
        onAcSweepTypeChanged();
        if (m_viewTabs) m_viewTabs->setCurrentIndex(0);
    } else if (index == 5) { // RF S-Parameter
        setLabel(m_param1, "Start Freq:");
        setLabel(m_param2, "Stop Freq:");
        setLabel(m_param3, "Pts/Dec:");
        setLabel(m_param4, "Port 1 Src:");
        setLabel(m_param5, "Port 2 Node:");
        setLabel(m_param6, "Z0:");
        setLabel(m_acSweepType, "Sweep:");
        onAcSweepTypeChanged();
        if (m_viewTabs) m_viewTabs->setCurrentIndex(2); // RF Analysis tab
    } else if (index == 6) { // Monte Carlo
        setLabel(m_param1, "Runs:");
        setLabel(m_param2, "Seed:");
        if (m_param1->text().isEmpty() || m_param1->text() == "1u") m_param1->setText("50");
    } else if (index == 7) { // Parametric Sweep
        setLabel(m_param1, "Component:");
        setLabel(m_param2, "Param:");
        setLabel(m_param3, "Start:");
        setLabel(m_param4, "Stop:");
        setLabel(m_param5, "Steps:");
        if (m_param1->text().isEmpty() || m_param1->text() == "1u") {
            m_param1->setText("R1");
            m_param2->setText("resistance");
            m_param3->setText("1k");
            m_param4->setText("10k");
            m_param5->setText("10");
        }
    } else if (index == 8) { // Sensitivity
        setLabel(m_param1, "Target Signal:");
        if (m_param1->text().isEmpty() || m_param1->text() == "1u") m_param1->setText("V(OUT)");
    } else if (index == 9) { // Interactive (Live)
        setLabel(m_param1, "Max Step (s):");
        setLabel(m_param2, "Max Time (s):");
        setLabel(m_param3, "Max Points:");
        m_param1->setText("1e-3");
        m_param2->setText("0");
        m_param3->setText("100000");
    }
}

void SimulationPanel::onExportResultsCsv() {
    QString path = QFileDialog::getSaveFileName(this, "Export Results CSV", m_projectDir, "CSV Files (*.csv)");
    if (!path.isEmpty()) exportResultsCsvFile(path);
}

void SimulationPanel::onExportResultsJson() {
    QString path = QFileDialog::getSaveFileName(this, "Export Results JSON", m_projectDir, "JSON Files (*.json)");
    if (!path.isEmpty()) exportResultsJsonFile(path);
}

void SimulationPanel::onExportResultsReport() {
    QString path = QFileDialog::getSaveFileName(this, "Export Results Report", m_projectDir, "Markdown Files (*.md)");
    if (!path.isEmpty()) exportResultsReportFile(path);
}

void SimulationPanel::setAnalysisConfig(const AnalysisConfig& cfg) {
    if (!m_analysisType) return;

    bool oldBuild = m_buildInProgress;
    m_buildInProgress = true;

    int idx = 0; // Default to Auto-Detect
    switch (cfg.type) {
        case SimAnalysisType::Transient:       idx = 1; break;
        case SimAnalysisType::OP:              idx = 2; break;
        case SimAnalysisType::DC:              idx = 3; break;
        case SimAnalysisType::AC:              idx = 4; break;
        case SimAnalysisType::SParameter:      idx = 5; break;
        case SimAnalysisType::MonteCarlo:      idx = 6; break;
        case SimAnalysisType::ParametricSweep: idx = 7; break;
        case SimAnalysisType::Sensitivity:     idx = 8; break;
        case SimAnalysisType::RealTime:        idx = 9; break;
        default: {
            if (static_cast<int>(cfg.type) == 12) idx = 5;
            else idx = 0;
            break;
        }
    }

    if (idx >= 0 && idx < m_analysisType->count()) {
        m_analysisType->setCurrentIndex(idx);
    }

    Q_EMIT analysisModeChanged();

    // Properly aligned indices (1=Transient, 3=DC Sweep, 4=AC Sweep, 5=RF S-Parameter)
    if (cfg.commandText.isEmpty()) {
        if (idx == 1) { // Transient
            if (cfg.step > 0) m_param1->setText(QString::number(cfg.step, 'g', 10));
            if (cfg.stop > 0) m_param2->setText(QString::number(cfg.stop, 'g', 10));
            if (m_steadyCheck) m_steadyCheck->setChecked(cfg.transientSteady);
            if (m_steadyTolEdit) m_steadyTolEdit->setText(cfg.steadyStateTol > 0.0 ? QString::number(cfg.steadyStateTol, 'g', 12) : QString());
            if (m_steadyDelayEdit) m_steadyDelayEdit->setText(cfg.steadyStateDelay > 0.0 ? QString::number(cfg.steadyStateDelay, 'g', 12) : QString());
        } else if (idx == 3) { // DC Sweep
            m_param1->setText(QString::number(cfg.fStart, 'g', 12));
            m_param2->setText(QString::number(cfg.fStop, 'g', 12));
            m_param3->setText(QString::number(cfg.step, 'g', 12));
            m_param4->setText(cfg.dcSource);
        } else if (idx == 4) { // AC Sweep
            const double fStart = (cfg.fStart > 0.0) ? cfg.fStart : 10.0;
            const double fStop = (cfg.fStop > 0.0) ? cfg.fStop : 1e6;
            const int pts = (cfg.pts > 0) ? cfg.pts : 10;
            m_param1->setText(QString::number(fStart, 'g', 12));
            m_param2->setText(QString::number(fStop, 'g', 12));
            m_param3->setText(QString::number(pts));
            if (m_acSweepType) m_acSweepType->setCurrentIndex(static_cast<int>(cfg.acSweepType));
        } else if (idx == 5) { // RF S-Parameter
            m_param1->setText(QString::number(cfg.fStart, 'g', 12));
            m_param2->setText(QString::number(cfg.fStop, 'g', 12));
            m_param3->setText(QString::number(cfg.pts));
            m_param4->setText(cfg.rfPort1Source);
            m_param5->setText(cfg.rfPort2Node);
            m_param6->setText(QString::number(cfg.rfZ0, 'g', 12));
            if (m_acSweepType) m_acSweepType->setCurrentIndex(static_cast<int>(cfg.acSweepType));
        }
    }

    if (!cfg.commandText.isEmpty()) {
        m_commandLine->setText(cfg.commandText);
        const bool isSParameter = (idx == 5);
        parseCommandText(cfg.commandText, isSParameter);
    } else {
        updateCommandDisplay();
    }
    m_buildInProgress = oldBuild;
}

SimulationPanel::AnalysisConfig SimulationPanel::getAnalysisConfig() const {
    AnalysisConfig cfg{};
    const int idx = m_analysisType ? m_analysisType->currentIndex() : 0;
    if (idx == 0) {
        if (m_commandLine && m_commandLine->text().trimmed().startsWith(".op", Qt::CaseInsensitive)) {
            cfg.type = SimAnalysisType::OP;
        } else if (m_commandLine && m_commandLine->text().trimmed().startsWith(".ac", Qt::CaseInsensitive)) {
            cfg.type = SimAnalysisType::AC;
        } else if (m_commandLine && m_commandLine->text().trimmed().startsWith(".dc", Qt::CaseInsensitive)) {
            cfg.type = SimAnalysisType::DC;
        } else {
            cfg.type = SimAnalysisType::Transient;
            cfg.step = parseValue(m_param1 ? m_param1->text() : QString(), 1e-6);
            cfg.stop = parseValue(m_param2 ? m_param2->text() : QString(), 10e-3);
        }
    } else if (idx == 1) {
        cfg.type = SimAnalysisType::Transient;
        cfg.step = parseValue(m_param1 ? m_param1->text() : QString(), 1e-6);
        cfg.stop = parseValue(m_param2 ? m_param2->text() : QString(), 10e-3);
        cfg.transientSteady = m_steadyCheck && m_steadyCheck->isChecked();
        cfg.steadyStateTol = parseValue(m_steadyTolEdit ? m_steadyTolEdit->text() : QString(), 0.0);
        cfg.steadyStateDelay = parseValue(m_steadyDelayEdit ? m_steadyDelayEdit->text() : QString(), 0.0);
    } else if (idx == 2) {
        cfg.type = SimAnalysisType::OP;
    } else if (idx == 3) {
        cfg.type = SimAnalysisType::DC;
        cfg.fStart = parseValue(m_param1 ? m_param1->text() : QString(), 0);
        cfg.fStop = parseValue(m_param2 ? m_param2->text() : QString(), 5);
        cfg.step = parseValue(m_param3 ? m_param3->text() : QString(), 0.1);
        cfg.dcSource = m_param4 ? m_param4->text().trimmed() : "V1";
    } else if (idx == 4) {
        cfg.type = SimAnalysisType::AC;
        cfg.fStart = parseValue(m_param1 ? m_param1->text() : QString(), 10);
        cfg.fStop = parseValue(m_param2 ? m_param2->text() : QString(), 1e6);
        cfg.pts = std::max(1, (m_param3 ? m_param3->text().trimmed().toInt() : 10));
        if (m_acSweepType) cfg.acSweepType = static_cast<SimAcSweepType>(m_acSweepType->currentIndex());
    } else if (idx == 5) {
        cfg.type = SimAnalysisType::SParameter;
        cfg.fStart = parseValue(m_param1 ? m_param1->text() : QString(), 10);
        cfg.fStop = parseValue(m_param2 ? m_param2->text() : QString(), 1e6);
        cfg.pts = std::max(1, (m_param3 ? m_param3->text().trimmed().toInt() : 10));
        if (m_acSweepType) cfg.acSweepType = static_cast<SimAcSweepType>(m_acSweepType->currentIndex());
        cfg.rfPort1Source = m_param4 ? m_param4->text().trimmed() : "V1";
        cfg.rfPort2Node = m_param5 ? m_param5->text().trimmed() : "OUT";
        cfg.rfZ0 = parseValue(m_param6 ? m_param6->text().trimmed() : QString(), 50.0);
    } else if (idx == 6) {
        cfg.type = SimAnalysisType::MonteCarlo;
    } else if (idx == 7) {
        cfg.type = SimAnalysisType::ParametricSweep;
    } else if (idx == 8) {
        cfg.type = SimAnalysisType::Sensitivity;
    } else if (idx == 9) {
        cfg.type = SimAnalysisType::RealTime;
    }

    cfg.commandText = m_commandLine ? m_commandLine->text() : QString();
    return cfg;
}

bool SimulationPanel::isRealTimeMode() const {
    return m_analysisType && m_analysisType->currentIndex() == 9;
}

void SimulationPanel::setSchematicName(const QString& name) {
    if (m_schematicNameLabel) {
        if (name.isEmpty()) {
            m_schematicNameLabel->setText("SOURCE: Active Tab");
        } else {
            m_schematicNameLabel->setText("SOURCE: " + name);
        }
    }

    if (m_waveformViewer) {
        m_waveformViewer->setSourceSchematicName(name);
        const bool inFullPanel = (m_viewTabs && m_scopeContainer && m_viewTabs->indexOf(m_scopeContainer) >= 0);
        m_waveformViewer->setSourceLabelVisible(!inFullPanel);
    }
}

void SimulationPanel::onAcSweepTypeChanged() {
    if (!m_param1 || !m_param1->parentWidget()) return;
    QFormLayout* layout = qobject_cast<QFormLayout*>(m_param1->parentWidget()->layout());
    if (!layout) return;

    auto* ptsLabel = qobject_cast<QLabel*>(layout->labelForField(m_param3));
    if (!ptsLabel) return;

    int typeIdx = m_acSweepType->currentIndex();
    if (typeIdx == 0) ptsLabel->setText("Pts/Dec:");
    else if (typeIdx == 1) ptsLabel->setText("Pts/Oct:");
    else if (typeIdx == 2) ptsLabel->setText("Total Pts:");
}
