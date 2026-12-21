/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "settings_dialog.h"
#include "config_manager.h"
#include "theme_manager.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QLabel>
#include <QFrame>
#include <QIcon>

namespace {
std::function<void()> g_libraryReloadCallback;
}

void SettingsDialog::setLibraryReloadCallback(std::function<void()> callback) {
    g_libraryReloadCallback = std::move(callback);
}

SettingsDialog::SettingsDialog(QWidget* parent)
    : QDialog(parent) {
    setWindowFlags(windowFlags() | Qt::WindowMinimizeButtonHint | Qt::WindowMaximizeButtonHint);
    setupUI();
    loadSettings();
}

SettingsDialog::~SettingsDialog() {}

void SettingsDialog::setupUI() {
    setWindowTitle("viospice Settings");
    resize(750, 550);

    PCBTheme* theme = ThemeManager::theme();
    QString bg = theme ? theme->windowBackground().name() : "#121215";
    QString panelBg = theme ? theme->panelBackground().name() : "#1e1e23";
    QString border = theme ? theme->panelBorder().name() : "#2d2d32";
    QString text = theme ? theme->textColor().name() : "#dcdce6";
    QString textSec = theme ? theme->textSecondary().name() : "#8c8c96";
    QString accent = theme ? theme->accentColor().name() : "#3b82f6";
    QString itemHoverBg = theme ? (theme->type() == PCBTheme::Light ? "#f1f5f9" : "#1e1e23") : "#1e1e23";
    QString inputFocusBg = theme ? (theme->type() == PCBTheme::Light ? "#ffffff" : "#25252b") : "#25252b";
    QString accentRgba = theme ? QString("rgba(%1, %2, %3, 0.1)").arg(theme->accentColor().red()).arg(theme->accentColor().green()).arg(theme->accentColor().blue()) : "rgba(59, 130, 246, 0.1)";

    if (theme) {
        theme->applyToWidget(this);
    }

    QHBoxLayout* mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // --- Sidebar Navigation ---
    QWidget* sidebar = new QWidget(this);
    sidebar->setFixedWidth(200);
    sidebar->setStyleSheet(QString(
        "QWidget { background-color: %1; border-right: 1px solid %2; }"
        "QListWidget { background: transparent; border: none; outline: none; }"
        "QListWidget::item { padding: 10px 10px; margin: 4px 10px; color: %3; font-weight: 600; border-radius: 6px; border-left: 3px solid transparent; }"
        "QListWidget::item:hover { background-color: %4; color: %5; }"
        "QListWidget::item:selected { background-color: %6; color: %7; border-left-color: %7; font-weight: bold; }"
    ).arg(bg, border, textSec, itemHoverBg, text, accentRgba, accent));

    QVBoxLayout* sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(0, 20, 0, 20);

    QLabel* titleLabel = new QLabel("PREFERENCES", sidebar);
    titleLabel->setStyleSheet(QString("color: %1; font-weight: 800; font-size: 10px; letter-spacing: 2px; padding-left: 20px; margin-bottom: 10px; border: none;").arg(textSec));
    sidebarLayout->addWidget(titleLabel);

    m_navMenu = new QListWidget(sidebar);
    m_navMenu->setIconSize(QSize(18, 18));
    m_navMenu->setSpacing(10);
    
    auto addNavItem = [&](const QString& txt, const QString& iconPath) {
        QListWidgetItem* item = new QListWidgetItem(QIcon(iconPath), txt);
        m_navMenu->addItem(item);
    };

    addNavItem("General", ":/icons/tool_gear.svg");
    addNavItem("Simulator", ":/icons/tool_run.svg");
    addNavItem("PCB", ":/icons/nav_pcb.svg");
    addNavItem("Libraries", ":/icons/folder_open.svg");
    addNavItem("AI Assistant", ":/icons/tool_search.svg");
    addNavItem("Connectivity", ":/icons/tool_pad_settings.svg");
    
    sidebarLayout->addWidget(m_navMenu);
    mainLayout->addWidget(sidebar);

    // --- Content Area ---
    QWidget* contentArea = new QWidget(this);
    contentArea->setStyleSheet(QString(
        "QWidget { background-color: %1; color: %2; }"
        "QGroupBox { font-weight: bold; padding-top: 15px; margin-top: 10px; border: 1px solid %3; border-radius: 4px; color: %2; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; padding: 0 5px; color: %4; }"
        "QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox, QTextEdit { background: %5; border: 1px solid %3; border-radius: 4px; padding: 6px; color: %2; }"
        "QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus, QTextEdit:focus { border: 1px solid %4; background: %6; }"
        "QLabel { color: %2; border: none; }"
        "QCheckBox { color: %2; border: none; }"
    ).arg(bg, text, border, accent, panelBg, inputFocusBg));
    QVBoxLayout* contentLayout = new QVBoxLayout(contentArea);
    contentLayout->setContentsMargins(20, 20, 20, 20);

    m_pagesStack = new QStackedWidget(contentArea);

    // Page 1: General
    QWidget* pageGeneral = new QWidget();
    QVBoxLayout* layGeneral = new QVBoxLayout(pageGeneral);
    layGeneral->setSpacing(15);
    
    QGroupBox* grpAppearance = new QGroupBox("Appearance");
    QFormLayout* formApp = new QFormLayout(grpAppearance);
    m_themeCombo = new QComboBox();
    m_themeCombo->addItems({"Dark", "Engineering", "Light"});
    formApp->addRow("Application Theme:", m_themeCombo);
    layGeneral->addWidget(grpAppearance);

    QGroupBox* grpBehavior = new QGroupBox("Editor Behavior");
    QVBoxLayout* layBeh = new QVBoxLayout(grpBehavior);
    layBeh->setSpacing(10);

    m_autoSaveCheck = new QCheckBox("Enable Auto-Save Background Tasks");
    QHBoxLayout* saveIntervalLayout = new QHBoxLayout();
    saveIntervalLayout->addWidget(new QLabel("Auto-Save Interval:"));
    m_autoSaveSpin = new QSpinBox();
    m_autoSaveSpin->setRange(1, 60);
    m_autoSaveSpin->setSuffix(" min");
    saveIntervalLayout->addWidget(m_autoSaveSpin);
    saveIntervalLayout->addStretch();

    m_snapGridCheck = new QCheckBox("Snap to Grid by Default");
    m_autoFocusCrossProbeCheck = new QCheckBox("Auto-focus viewport on cross-probe clicks");
    m_realtimeWireUpdateCheck = new QCheckBox("Real-time Wire Updates (High Performance)");

    layBeh->addWidget(m_autoSaveCheck);
    layBeh->addLayout(saveIntervalLayout);
    layBeh->addWidget(m_snapGridCheck);
    layBeh->addWidget(m_autoFocusCrossProbeCheck);
    layBeh->addWidget(m_realtimeWireUpdateCheck);
    layGeneral->addWidget(grpBehavior);

    QGroupBox* grpSchematic = new QGroupBox("Schematic Defaults");
    QFormLayout* formSchematic = new QFormLayout(grpSchematic);
    m_wireColorBtn = new ColorButton(QColor("#10b981"));
    m_wireColorBtn->setFixedHeight(22);
    formSchematic->addRow("Default Wire Color:", m_wireColorBtn);
    layGeneral->addWidget(grpSchematic);

    layGeneral->addStretch();
    m_pagesStack->addWidget(pageGeneral);

    // Page 2: Simulator
    QWidget* pageSim = new QWidget();
    QVBoxLayout* laySim = new QVBoxLayout(pageSim);
    laySim->setSpacing(15);

    QGroupBox* grpSolver = new QGroupBox("Solver & Algorithms");
    QFormLayout* formSolver = new QFormLayout(grpSolver);
    m_solverCombo = new QComboBox();
    m_solverCombo->addItems({"SparseLU", "KLU (SuiteSparse)", "Dense"});
    m_integrationCombo = new QComboBox();
    m_integrationCombo->addItems({"Trapezoidal", "Gear (2nd Order)"});
    m_maxIterSpin = new QSpinBox();
    m_maxIterSpin->setRange(10, 1000);
    formSolver->addRow("Linear Solver:", m_solverCombo);
    formSolver->addRow("Integration Method:", m_integrationCombo);
    formSolver->addRow("Max NR Iterations:", m_maxIterSpin);
    laySim->addWidget(grpSolver);

    QGroupBox* grpSimUi = new QGroupBox("Simulation UI");
    QVBoxLayout* laySimUi = new QVBoxLayout(grpSimUi);
    m_showFullSimulationPanelCheck = new QCheckBox("Show full simulation panel in the Waveforms dock");
    m_autoShowSimulationTabCheck = new QCheckBox("Automatically switch to Simulation tab when running");
    m_showNetTableCheck = new QCheckBox("Show net voltage summary table on schematic after transient simulation");
    m_showNetTableCheck->setChecked(true);
    m_showVoltageOverlayCheck = new QCheckBox("Show voltage annotations on schematic after simulation");
    m_showVoltageOverlayCheck->setChecked(true);
    m_showCurrentOverlayCheck = new QCheckBox("Show current annotations on schematic after simulation");
    m_showCurrentOverlayCheck->setChecked(true);
    laySimUi->addWidget(m_showFullSimulationPanelCheck);
    laySimUi->addWidget(m_autoShowSimulationTabCheck);
    laySimUi->addWidget(m_showNetTableCheck);
    laySimUi->addWidget(m_showVoltageOverlayCheck);
    laySimUi->addWidget(m_showCurrentOverlayCheck);
    laySim->addWidget(grpSimUi);

    QGroupBox* grpTols = new QGroupBox("Tolerances & Accuracy");
    QFormLayout* formTols = new QFormLayout(grpTols);
    auto setupDoubleSpin = [](QDoubleSpinBox* s) {
        s->setRange(1e-20, 1.0);
        s->setDecimals(15);
        s->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    };
    m_reltolSpin = new QDoubleSpinBox(); setupDoubleSpin(m_reltolSpin);
    m_abstolSpin = new QDoubleSpinBox(); setupDoubleSpin(m_abstolSpin);
    m_vntolSpin = new QDoubleSpinBox();  setupDoubleSpin(m_vntolSpin);
    m_gminSpin = new QDoubleSpinBox();   setupDoubleSpin(m_gminSpin);
    formTols->addRow("RELTOL (Relative Tolerance):", m_reltolSpin);
    formTols->addRow("ABSTOL (Absolute Current):", m_abstolSpin);
    formTols->addRow("VNTOL (Absolute Voltage):", m_vntolSpin);
    formTols->addRow("GMIN (Shunt Conductance):", m_gminSpin);
    laySim->addWidget(grpTols);
    laySim->addStretch();
    m_pagesStack->addWidget(pageSim);

    // Page 3: PCB
    QWidget* pagePcb = new QWidget();
    QVBoxLayout* layPcb = new QVBoxLayout(pagePcb);
    layPcb->setSpacing(15);

    QGroupBox* grpPcbEditors = new QGroupBox("PCB Editors");
    QVBoxLayout* layPcbEditors = new QVBoxLayout(grpPcbEditors);
    m_enablePcbEditorsCheck = new QCheckBox("Enable PCB and Footprint editors");
    layPcbEditors->addWidget(m_enablePcbEditorsCheck);

    QLabel* pcbDesc = new QLabel(
        "When enabled, the Project Manager shows PCB and Footprint editor launchers, "
        "and the schematic editor exposes the Update PCB from Schematic command."
    );
    pcbDesc->setWordWrap(true);
    pcbDesc->setStyleSheet(QString("color: %1;").arg(textSec));
    layPcbEditors->addWidget(pcbDesc);
    layPcb->addWidget(grpPcbEditors);
    layPcb->addStretch();
    m_pagesStack->addWidget(pagePcb);

    // Page 4: Libraries
    QWidget* pageLibs = new QWidget();
    QVBoxLayout* layLibs = new QVBoxLayout(pageLibs);
    QGroupBox* grpSyms = new QGroupBox("Symbol Library Paths");
    QVBoxLayout* laySyms = new QVBoxLayout(grpSyms);
    m_symbolPathsEdit = new QTextEdit();
    laySyms->addWidget(m_symbolPathsEdit);
    layLibs->addWidget(grpSyms);

    QGroupBox* grpRoots = new QGroupBox("Library Root Paths (Standard Model Folders)");
    QVBoxLayout* layRoots = new QVBoxLayout(grpRoots);
    m_libraryRootsEdit = new QTextEdit();
    layRoots->addWidget(m_libraryRootsEdit);
    layLibs->addWidget(grpRoots);

    QGroupBox* grpModels = new QGroupBox("SPICE Model Paths");
    QVBoxLayout* layGrpModels = new QVBoxLayout(grpModels);
    m_modelPathsEdit = new QTextEdit();
    layGrpModels->addWidget(m_modelPathsEdit);
    layLibs->addWidget(grpModels);

    QGroupBox* grpScanning = new QGroupBox("Library Scanning");
    QVBoxLayout* layScanning = new QVBoxLayout(grpScanning);
    m_kicadDisabledCheck = new QCheckBox("Disable KiCad library scanning (Recommended for Debug)");
    m_kicadDisabledCheck->setStyleSheet("font-weight: bold; color: #fb7185;"); 
    
    m_kicadBasicsOnlyCheck = new QCheckBox("Load only basic KiCad libraries (faster startup)");
    m_kicadBasicsOnlyCheck->setStyleSheet("margin-left: 20px; color: #a1a1aa;");
    
    layScanning->addWidget(m_kicadDisabledCheck);
    layScanning->addWidget(m_kicadBasicsOnlyCheck);
    layLibs->addWidget(grpScanning);

    layLibs->addStretch();
    m_pagesStack->addWidget(pageLibs);

    // Page 5: AI Assistant
    QWidget* pageAI = new QWidget();
    QVBoxLayout* layAI = new QVBoxLayout(pageAI);
    layAI->setSpacing(15);

    QGroupBox* grpAPI = new QGroupBox("Gemini API Configuration");
    QFormLayout* formAPI = new QFormLayout(grpAPI);
    m_geminiKeyEdit = new QLineEdit();
    m_geminiKeyEdit->setEchoMode(QLineEdit::Password);
    m_geminiKeyEdit->setPlaceholderText("Enter your Google Gemini API Key...");
    formAPI->addRow("API Key:", m_geminiKeyEdit);
    layAI->addWidget(grpAPI);
    
    QGroupBox* grpAiModels = new QGroupBox("Model Selection");
    QFormLayout* formModels = new QFormLayout(grpAiModels);
    m_geminiChatModelCombo = new QComboBox();
    m_geminiOverlayModelCombo = new QComboBox();
    
    m_refreshModelsBtn = new QPushButton("Refresh Available Models");
    m_refreshModelsBtn->setIcon(QIcon(":/icons/tool_reload.svg"));
    m_refreshModelsBtn->setFixedWidth(200);

    formModels->addRow("Chat Assistant Model:", m_geminiChatModelCombo);
    formModels->addRow("Net Info Overlay Model:", m_geminiOverlayModelCombo);
    formModels->addRow("", m_refreshModelsBtn);
    layAI->addWidget(grpAiModels);

    connect(m_refreshModelsBtn, &QPushButton::clicked, this, []() {
        Q_EMIT ConfigManager::instance().requestModelRefresh();
    });

    QGroupBox* grpFeatures = new QGroupBox("AI Feature Toggles");
    QVBoxLayout* layFeat = new QVBoxLayout(grpFeatures);
    m_aiChatCheck = new QCheckBox("Enable AI Chat Assistant (sidebar)");
    m_aiOverlayCheck = new QCheckBox("Enable Smart Probe Net Information Overlay");
    m_aiErcCheck = new QCheckBox("Enable Real-time ERC Debugging Suggestions");
    layFeat->addWidget(m_aiChatCheck);
    layFeat->addWidget(m_aiOverlayCheck);
    layFeat->addWidget(m_aiErcCheck);
    layAI->addWidget(grpFeatures);
    
    QLabel* aiDesc = new QLabel(
        "viospice uses Gemini Flash models to provide intelligent design assistance, "
        "automated simulation analysis, and FluxScript generation."
    );
    aiDesc->setWordWrap(true);
    aiDesc->setStyleSheet(QString("color: %1; margin-top: 10px; font-style: italic;").arg(textSec));
    layAI->addWidget(aiDesc);
    layAI->addStretch();
    m_pagesStack->addWidget(pageAI);

    // Page 6: Connectivity
    QWidget* pageConn = new QWidget();
    QVBoxLayout* layConn = new QVBoxLayout(pageConn);
    layConn->setSpacing(15);

    QGroupBox* grpUiServer = new QGroupBox("UI Command Server (Python/MCP Interaction)");
    QVBoxLayout* layUiServer = new QVBoxLayout(grpUiServer);
    
    m_enableUiServerCheck = new QCheckBox("Enable UI Command Server");
    layUiServer->addWidget(m_enableUiServerCheck);

    QFormLayout* formConn = new QFormLayout();
    m_uiServerPortSpin = new QSpinBox();
    m_uiServerPortSpin->setRange(1024, 65535);
    formConn->addRow("Server Port:", m_uiServerPortSpin);
    layUiServer->addLayout(formConn);

    QLabel* connDesc = new QLabel(
        "The UI Command Server allows external scripts (Python, MCP, CLI) to interact with "
        "the running VioSpice GUI. This is required for 'Launch' commands and real-time "
        "automation."
    );
    connDesc->setWordWrap(true);
    connDesc->setStyleSheet(QString("color: %1; margin-top: 10px;").arg(textSec));
    layUiServer->addWidget(connDesc);
    layConn->addWidget(grpUiServer);

    layConn->addStretch();
    m_pagesStack->addWidget(pageConn);

    contentLayout->addWidget(m_pagesStack);

    // Bottom Action Buttons
    QFrame* actionFrame = new QFrame();
    actionFrame->setStyleSheet(QString("border-top: 1px solid %1; background: transparent; padding-top: 10px;").arg(border));
    QHBoxLayout* btnLayout = new QHBoxLayout(actionFrame);
    
    QPushButton* okBtn = new QPushButton("Save Preferences");
    okBtn->setStyleSheet(QString("background-color: %1; color: white; border-radius: 4px; padding: 8px 18px; font-weight: bold;").arg(accent));
    QPushButton* cancelBtn = new QPushButton("Cancel");
    cancelBtn->setStyleSheet(QString("background-color: %1; color: %2; border-radius: 4px; padding: 8px 18px;").arg(border, text));
    QPushButton* resetBtn = new QPushButton("Reset to Defaults");
    resetBtn->setStyleSheet(QString("background-color: transparent; color: %1; border: 1px solid %2; border-radius: 4px; padding: 8px 18px;").arg(textSec, border));
    
    connect(okBtn, &QPushButton::clicked, this, &SettingsDialog::onAccept);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    
    btnLayout->addWidget(resetBtn);
    btnLayout->addStretch();
    btnLayout->addWidget(cancelBtn);
    btnLayout->addWidget(okBtn);
    contentLayout->addWidget(actionFrame);
    
    mainLayout->addWidget(contentArea);
    connect(m_navMenu, &QListWidget::currentRowChanged, m_pagesStack, &QStackedWidget::setCurrentIndex);
    m_navMenu->setCurrentRow(0);
}

void SettingsDialog::loadSettings() {
    auto& config = ConfigManager::instance();
    m_themeCombo->setCurrentText(config.currentTheme());
    m_autoSaveCheck->setChecked(config.autoSaveEnabled());
    m_autoSaveSpin->setValue(config.autoSaveInterval());
    m_snapGridCheck->setChecked(config.snapToGrid());
    m_autoFocusCrossProbeCheck->setChecked(config.autoFocusOnCrossProbe());
    m_realtimeWireUpdateCheck->setChecked(config.isRealtimeWireUpdateEnabled());
    if (m_wireColorBtn) {
        const QString wireColorStr = config.toolProperty("Wire", "Color", "#10b981").toString();
        m_wireColorBtn->setColor(QColor(wireColorStr));
    }
    
    m_solverCombo->setCurrentText(config.defaultSolver());
    m_integrationCombo->setCurrentText(config.integrationMethod());
    m_reltolSpin->setValue(config.reltol());
    m_abstolSpin->setValue(config.abstol());
    m_vntolSpin->setValue(config.vntol());
    m_gminSpin->setValue(config.gmin());
    m_maxIterSpin->setValue(config.maxIterations());
    m_showFullSimulationPanelCheck->setChecked(
        config.toolProperty("SimulationPanel", "showFullPanelInDock", false).toBool());
    m_autoShowSimulationTabCheck->setChecked(config.autoShowSimulationTab());
    m_showNetTableCheck->setChecked(config.showNetTableOverlay());
    m_showVoltageOverlayCheck->setChecked(config.showVoltageOverlay());
    m_showCurrentOverlayCheck->setChecked(config.showCurrentOverlay());
    m_enablePcbEditorsCheck->setChecked(config.isFeatureEnabled("pcb_tools", true));

    m_geminiKeyEdit->setText(config.geminiApiKey());
    
    // Model Selection Setup
    QStringList models = config.availableGeminiModels();
    if (models.isEmpty()) {
        models << "gemini-2.0-flash" << "gemini-2.0-flash-lite" << "gemini-1.5-flash" << "gemini-1.5-pro";
    }
    m_geminiChatModelCombo->clear();
    m_geminiChatModelCombo->addItems(models);
    m_geminiChatModelCombo->setCurrentText(config.geminiChatModel());
    
    m_geminiOverlayModelCombo->clear();
    m_geminiOverlayModelCombo->addItems(models);
    m_geminiOverlayModelCombo->setCurrentText(config.geminiOverlayModel());
    
    // Features
    m_aiChatCheck->setChecked(config.aiChatEnabled());
    m_aiOverlayCheck->setChecked(config.aiOverlayEnabled());
    m_aiErcCheck->setChecked(config.aiErcEnabled());

    // Connectivity
    m_enableUiServerCheck->setChecked(config.isFeatureEnabled("ui_command_server", true));
    m_uiServerPortSpin->setValue(config.toolProperty("Connectivity", "Port", 18790).toInt());

    m_symbolPathsEdit->setPlainText(config.rawSymbolPaths().join("\n"));
    m_modelPathsEdit->setPlainText(config.rawModelPaths().join("\n"));
    m_libraryRootsEdit->setPlainText(config.libraryRoots().join("\n"));
    m_kicadDisabledCheck->setChecked(config.kicadDisabled());
    m_kicadBasicsOnlyCheck->setChecked(config.kicadBasicsOnly());
    
    // Disable basics checkbox if KiCad is disabled entirely
    m_kicadBasicsOnlyCheck->setEnabled(!m_kicadDisabledCheck->isChecked());
    connect(m_kicadDisabledCheck, &QCheckBox::toggled, m_kicadBasicsOnlyCheck, &QCheckBox::setDisabled);
}

void SettingsDialog::onAccept() {
    auto& config = ConfigManager::instance();
    config.setCurrentTheme(m_themeCombo->currentText());
    config.setAutoSaveEnabled(m_autoSaveCheck->isChecked());
    config.setAutoSaveInterval(m_autoSaveSpin->value());
    config.setSnapToGrid(m_snapGridCheck->isChecked());
    config.setAutoFocusOnCrossProbe(m_autoFocusCrossProbeCheck->isChecked());
    config.setRealtimeWireUpdateEnabled(m_realtimeWireUpdateCheck->isChecked());
    if (m_wireColorBtn) {
        config.setToolProperty("Wire", "Color", m_wireColorBtn->color().name());
    }
    
    config.setDefaultSolver(m_solverCombo->currentText());
    config.setIntegrationMethod(m_integrationCombo->currentText());
    config.setReltol(m_reltolSpin->value());
    config.setAbstol(m_abstolSpin->value());
    config.setVntol(m_vntolSpin->value());
    config.setGmin(m_gminSpin->value());
    config.setMaxIterations(m_maxIterSpin->value());
    config.setToolProperty("SimulationPanel", "showFullPanelInDock",
                           m_showFullSimulationPanelCheck->isChecked());
    config.setAutoShowSimulationTab(m_autoShowSimulationTabCheck->isChecked());
    config.setShowNetTableOverlay(m_showNetTableCheck->isChecked());
    config.setShowVoltageOverlay(m_showVoltageOverlayCheck->isChecked());
    config.setShowCurrentOverlay(m_showCurrentOverlayCheck->isChecked());
    config.setFeatureEnabled("pcb_tools", m_enablePcbEditorsCheck->isChecked());

    config.setGeminiApiKey(m_geminiKeyEdit->text());
    config.setGeminiOverlayModel(m_geminiOverlayModelCombo->currentText());
    config.setGeminiChatModel(m_geminiChatModelCombo->currentText());
    config.setAiChatEnabled(m_aiChatCheck->isChecked());
    config.setAiOverlayEnabled(m_aiOverlayCheck->isChecked());
    config.setAiErcEnabled(m_aiErcCheck->isChecked());

    // Connectivity
    config.setFeatureEnabled("ui_command_server", m_enableUiServerCheck->isChecked());
    config.setToolProperty("Connectivity", "Port", m_uiServerPortSpin->value());

    config.setSymbolPaths(m_symbolPathsEdit->toPlainText().split('\n', Qt::SkipEmptyParts));
    config.setModelPaths(m_modelPathsEdit->toPlainText().split('\n', Qt::SkipEmptyParts));
    config.setLibraryRoots(m_libraryRootsEdit->toPlainText().split('\n', Qt::SkipEmptyParts));
    config.setKicadDisabled(m_kicadDisabledCheck->isChecked());
    config.setKicadBasicsOnly(m_kicadBasicsOnlyCheck->isChecked());
    
    config.save();
    
    // Trigger library reload to reflect KiCad disable/enable toggle
    if (g_libraryReloadCallback) {
        g_libraryReloadCallback();
    }
    
    accept();
}
