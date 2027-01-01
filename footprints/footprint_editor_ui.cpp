/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_editor.h"
#include "footprint_library.h"
#include "footprint_commands.h"
#include "kicad_footprint_importer.h"
#include "ui/footprint_wizard_dialog.h"
#include "ui/footprint_library_browser_panel.h"
#include "ui/footprint_wizard_panel.h"
#include "ui/footprint_model_3d_panel.h"
#include "../core/visuals/theme_manager.h"
#include "../core/project/config_manager.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QUndoStack>
#include <QGraphicsSceneMouseEvent>
#include <QGraphicsRectItem>
#include <QGraphicsLineItem>
#include <QGraphicsEllipseItem>
#include <QGraphicsPathItem>
#include <QMessageBox>
#include <QMenu>
#include <QAction>
#include <QIcon>
#include <QSvgRenderer>
#include <QFile>
#include <QEvent>
#include <QActionGroup>
#include <QHeaderView>
#include <QInputDialog>
#include <cmath>
#include <algorithm>
#include <QGraphicsTextItem>
#include <QGraphicsDropShadowEffect>
#include <QScrollBar>
#include <QWheelEvent>
#include <QFileDialog>
#include <QCheckBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QPainter>
#include <QCloseEvent>
#include <QShowEvent>
#include <QScreen>
#include <QGuiApplication>
#include <QApplication>
#include <QCursor>
#include <QSignalBlocker>
#include "items/footprint_primitive_item.h"
#include "analysis/footprint_engine.h"

using namespace Flux::Model;
using namespace Flux::Item;
using namespace Flux::Analysis;

namespace {
constexpr const char* kFootprintEditorStateKey = "FootprintEditor";

QIcon getThemeIcon(const QString& path, bool tinted = true, const QColor& overrideColor = QColor()) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor fg = overrideColor.isValid() ? overrideColor
                                              : (theme ? theme->textColor() : QColor("#e2e8f0"));

    if (path.endsWith(".svg", Qt::CaseInsensitive)) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            QString svg = QString::fromUtf8(f.readAll());
            f.close();
            if (tinted) {
                svg.replace("currentColor", fg.name(), Qt::CaseInsensitive);
                if (isLight) {
                    svg.replace("#ffffff", "#1e293b", Qt::CaseInsensitive);
                    svg.replace("#f8fafc", "#1e293b", Qt::CaseInsensitive);
                    svg.replace("#e2e8f0", "#334155", Qt::CaseInsensitive);
                    svg.replace("#cbd5e1", "#475569", Qt::CaseInsensitive);
                    svg.replace("#94a3b8", "#475569", Qt::CaseInsensitive);
                    svg.replace("#38bdf8", "#0284c7", Qt::CaseInsensitive);
                    svg.replace("#22d3ee", "#0891b2", Qt::CaseInsensitive);
                    svg.replace("#fbbf24", "#d97706", Qt::CaseInsensitive);
                    svg.replace("#34d399", "#059669", Qt::CaseInsensitive);
                    svg.replace("#f472b6", "#db2777", Qt::CaseInsensitive);
                    svg.replace("#a78bfa", "#7c3aed", Qt::CaseInsensitive);
                } else {
                    svg.replace("#000000", fg.name(), Qt::CaseInsensitive);
                    svg.replace("#111827", fg.name(), Qt::CaseInsensitive);
                    svg.replace("#1e293b", fg.name(), Qt::CaseInsensitive);
                }
            }
            QSvgRenderer renderer(svg.toUtf8());
            if (renderer.isValid()) {
                QPixmap normalPx(64, 64);
                normalPx.fill(Qt::transparent);
                normalPx.setDevicePixelRatio(2.0);
                {
                    QPainter p(&normalPx);
                    p.setRenderHint(QPainter::Antialiasing);
                    p.setRenderHint(QPainter::SmoothPixmapTransform);
                    renderer.render(&p, QRectF(0, 0, 32, 32));
                }
                QPixmap disabledPx(64, 64);
                disabledPx.fill(Qt::transparent);
                disabledPx.setDevicePixelRatio(2.0);
                {
                    QPainter p(&disabledPx);
                    p.setOpacity(0.38);
                    p.drawPixmap(0, 0, normalPx);
                }
                QIcon result;
                result.addPixmap(normalPx, QIcon::Normal, QIcon::Off);
                result.addPixmap(normalPx, QIcon::Active, QIcon::Off);
                result.addPixmap(normalPx, QIcon::Selected, QIcon::Off);
                result.addPixmap(disabledPx, QIcon::Disabled, QIcon::Off);
                return result;
            }
        }
    }
    return QIcon(path);
}

QIcon makeStudioPanelIcon(const QString& type) {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEng = theme && theme->type() == PCBTheme::Engineering;
    const QColor stroke = isLight ? QColor("#334155") : QColor("#cbd5e1");
    const QColor fill = isEng ? QColor("#06b6d4") : (isLight ? QColor("#2563eb") : QColor("#3b82f6"));

    QPixmap px(48, 48);
    px.fill(Qt::transparent);
    px.setDevicePixelRatio(2.0);
    QPainter painter(&px);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(stroke, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(3.5, 4.5, 17, 15), 2.5, 2.5);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    if (type == "left") {
        painter.drawRoundedRect(QRectF(4.8, 5.8, 5.2, 12.4), 1.5, 1.5);
    } else if (type == "bottom") {
        painter.drawRoundedRect(QRectF(4.8, 13.5, 14.4, 4.7), 1.5, 1.5);
    } else if (type == "right") {
        painter.drawRoundedRect(QRectF(14.0, 5.8, 5.2, 12.4), 1.5, 1.5);
    }
    return QIcon(px);
}

QString footprintLayerName(FootprintPrimitive::Layer layer) {
    switch (layer) {
        case FootprintPrimitive::Top_Silkscreen: return "Top Silk";
        case FootprintPrimitive::Top_Courtyard: return "Top Court";
        case FootprintPrimitive::Top_Fabrication: return "Top Fab";
        case FootprintPrimitive::Top_Copper: return "Top Cu";
        case FootprintPrimitive::Bottom_Copper: return "Bottom Cu";
        case FootprintPrimitive::Bottom_Silkscreen: return "Bottom Silk";
        case FootprintPrimitive::Top_SolderMask: return "Top Mask";
        case FootprintPrimitive::Bottom_SolderMask: return "Bottom Mask";
        case FootprintPrimitive::Top_SolderPaste: return "Top Paste";
        case FootprintPrimitive::Bottom_SolderPaste: return "Bottom Paste";
        case FootprintPrimitive::Top_Adhesive: return "Top Adhesive";
        case FootprintPrimitive::Bottom_Adhesive: return "Bottom Adhesive";
        case FootprintPrimitive::Bottom_Courtyard: return "Bottom Court";
        case FootprintPrimitive::Bottom_Fabrication: return "Bottom Fab";
        case FootprintPrimitive::Inner_Copper_1: return "In Cu 1";
        case FootprintPrimitive::Inner_Copper_2: return "In Cu 2";
        case FootprintPrimitive::Inner_Copper_3: return "In Cu 3";
        case FootprintPrimitive::Inner_Copper_4: return "In Cu 4";
    }
    return "Layer";
}

QColor footprintLayerColor(FootprintPrimitive::Layer layer) {
    if (PCBTheme* theme = ThemeManager::theme()) {
        switch (layer) {
            case FootprintPrimitive::Top_Copper: return theme->topCopper();
            case FootprintPrimitive::Bottom_Copper: return theme->bottomCopper();
            case FootprintPrimitive::Top_Silkscreen: return theme->topSilkscreen();
            case FootprintPrimitive::Bottom_Silkscreen: return theme->bottomSilkscreen();
            case FootprintPrimitive::Top_SolderMask: return theme->topSoldermask();
            case FootprintPrimitive::Bottom_SolderMask: return theme->bottomSoldermask();
            case FootprintPrimitive::Top_Courtyard:
            case FootprintPrimitive::Bottom_Courtyard: return QColor(148, 163, 184);
            case FootprintPrimitive::Top_Fabrication:
            case FootprintPrimitive::Bottom_Fabrication: return QColor(203, 213, 225);
            default: break;
        }
    }
    switch (layer) {
        case FootprintPrimitive::Top_Copper: return QColor("#ef4444");
        case FootprintPrimitive::Bottom_Copper: return QColor("#3b82f6");
        case FootprintPrimitive::Top_Silkscreen: return QColor("#f8fafc");
        case FootprintPrimitive::Bottom_Silkscreen: return QColor("#94a3b8");
        case FootprintPrimitive::Top_Courtyard:
        case FootprintPrimitive::Bottom_Courtyard: return QColor("#94a3b8");
        case FootprintPrimitive::Top_Fabrication:
        case FootprintPrimitive::Bottom_Fabrication: return QColor("#cbd5e1");
        default: return QColor("#fbbf24");
    }
}

QList<FootprintPrimitive::Layer> quickLayerChipOrder() {
    return {
        FootprintPrimitive::Top_Copper,
        FootprintPrimitive::Bottom_Copper,
        FootprintPrimitive::Top_Silkscreen,
        FootprintPrimitive::Bottom_Silkscreen,
        FootprintPrimitive::Top_Fabrication,
        FootprintPrimitive::Top_Courtyard
    };
}
}

void FootprintEditor::setupUI() {
    setWindowTitle("Footprint Editor - Design Mode");
    resize(1240, 850);
    setWindowFlags(Qt::Window | Qt::WindowMaximizeButtonHint | Qt::WindowMinimizeButtonHint | Qt::WindowCloseButtonHint);
    setAcceptDrops(true);
    for (int layer = int(FootprintPrimitive::Top_Silkscreen); layer <= int(FootprintPrimitive::Inner_Copper_4); ++layer) {
        m_visibleLayers.insert(layer);
    }
    
    // Global Dark Style patterned after components-library-panel.html
    setStyleSheet(
        "QDialog { background-color: #2b2b2b; color: #cccccc; font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif; }"
        "QGroupBox { border: 1px solid #1e1e1e; margin-top: 15px; padding-top: 15px; color: #cccccc; font-size: 13px; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 10px; padding: 0 5px; }"
        "QLineEdit, QComboBox, QTreeWidget, QSpinBox, QDoubleSpinBox { background-color: #1e1e1e; border: 1px solid #3c3c3c; padding: 4px 8px; color: #cccccc; selection-background-color: #094771; font-size: 12px; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border: 1px solid #007acc; }"
        "QComboBox::drop-down { border: none; width: 20px; }"
        "QComboBox::down-arrow { image: url(:/icons/arrow_down.svg); width: 12px; height: 12px; }"
        "QTreeWidget::item { padding: 3px 0; border: none; }"
        "QTreeWidget::item:hover { background-color: #2a2d2e; }"
        "QTreeWidget::item:selected { background-color: #094771; color: white; }"
        "QPushButton { background-color: #2d2d30; border: 1px solid #555; padding: 6px 12px; color: #cccccc; }"
        "QPushButton:hover { background-color: #3c3c3c; }"
        "QPushButton:pressed { background-color: #094771; color: white; }"
        "QToolBar { background-color: #2d2d30; border-bottom: 1px solid #1e1e1e; padding: 8px 10px; spacing: 4px; }"
        "QToolBar#LeftToolBar { border-bottom: none; border-right: 1px solid #1e1e1e; padding: 4px; }"
        "QToolButton { background: transparent; border: 1px solid transparent; padding: 4px; color: #cccccc; }"
        "QToolButton:hover { border-color: #555; background-color: #3c3c3c; }"
        "QToolButton:checked { background-color: #094771; border-color: #094771; color: white; }"
        "QLabel { color: #cccccc; font-size: 13px; }"
        "QScrollBar:vertical { background: #2d2d30; width: 10px; margin: 0; }"
        "QScrollBar::handle:vertical { background: #555; border-radius: 2px; min-height: 20px; }"
        "QScrollBar::handle:vertical:hover { background: #666; }"
        "QScrollArea { border: none; background-color: #2b2b2b; }"
    );
    
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    
    // Top Utility ToolBar
    createToolBar();
    mainLayout->addWidget(m_toolbar);
    
    // Create separator (hidden when toolbar uses flush bottom border)
    m_topSeparator = new QFrame();
    m_topSeparator->setFrameShape(QFrame::HLine);
    m_topSeparator->setFixedHeight(1);
    m_topSeparator->hide();
    mainLayout->addWidget(m_topSeparator);
    
    // Main Content (View + Lateral Toolbars + Side Panel)
    QHBoxLayout* contentLayout = new QHBoxLayout();
    contentLayout->setSpacing(0);
    contentLayout->setContentsMargins(0, 0, 0, 0);

    // Lateral Drawing Bar
    contentLayout->addWidget(m_leftToolbar);
    
    // -- Left Navigator --
    m_leftTabWidget = new QTabWidget();
    m_leftTabWidget->setFixedWidth(256);
    m_leftTabWidget->setDocumentMode(true);
    m_leftTabWidget->setTabPosition(QTabWidget::North);
    m_leftTabWidget->setStyleSheet(
        "QTabWidget::pane { border: 1px solid #1e1e1e; background-color: #252526; }"
        "QTabBar::tab { background-color: #2d2d30; color: #9ca3af; padding: 8px 14px; border: 1px solid #1e1e1e; }"
        "QTabBar::tab:selected { background-color: #252526; color: #e5e7eb; border-bottom: 2px solid #10b981; }"
        "QTabBar::tab:hover:!selected { background-color: #3c3c3c; }");
    m_leftNavigatorPanel = m_leftTabWidget;

    m_libraryBrowserPanel = new FootprintLibraryBrowserPanel(this);
    connect(m_libraryBrowserPanel, &FootprintLibraryBrowserPanel::footprintSelected, this, &FootprintEditor::onLoadFootprint);
    m_leftTabWidget->addTab(m_libraryBrowserPanel, "Library Browser");

    m_wizardPanel = new FootprintWizardPanel(this);
    connect(m_wizardPanel, &FootprintWizardPanel::footprintGenerated, this, &FootprintEditor::onWizardGenerate);
    connect(m_wizardPanel, &FootprintWizardPanel::importKicadFootprintRequested, this, &FootprintEditor::onImportKicadFootprint);
    m_leftTabWidget->addTab(m_wizardPanel, "Wizard");
    contentLayout->addWidget(m_leftTabWidget);

    // -- Viewport Area --
    m_scene = new QGraphicsScene(this);
    m_scene->setSceneRect(-200, -200, 400, 400); // 400x400 mm workspace
    connect(m_scene, &QGraphicsScene::selectionChanged, this, &FootprintEditor::onSelectionChanged);
    
    m_view = new FootprintEditorView(this);
    m_view->setScene(m_scene);
    m_view->setCrosshairEnabled(ConfigManager::instance().toolProperty("FootprintEditor", "showCrosshair", true).toBool());
    connect(m_view, &FootprintEditorView::contextMenuRequested, this, &FootprintEditor::onContextMenu);

    QWidget* centerPane = new QWidget(this);
    QVBoxLayout* centerLayout = new QVBoxLayout(centerPane);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);

    m_layerChipsBar = new QWidget(centerPane);
    m_layerChipsBar->setStyleSheet("background-color: #17181b; border-bottom: 1px solid #26272b;");
    QHBoxLayout* chipsLayout = new QHBoxLayout(m_layerChipsBar);
    chipsLayout->setContentsMargins(10, 6, 10, 6);
    chipsLayout->setSpacing(6);

    auto makeChip = [this, chipsLayout](const QString& label, FootprintPrimitive::Layer layer) {
        auto* button = new QToolButton(m_layerChipsBar);
        button->setText(label);
        button->setCheckable(true);
        button->setAutoRaise(false);
        button->setCursor(Qt::PointingHandCursor);
        chipsLayout->addWidget(button);
        m_layerChipButtons[int(layer)] = button;
        connect(button, &QToolButton::clicked, this, [this, layer]() {
            isolateLayer(layer);
        });
    };

    for (FootprintPrimitive::Layer layer : quickLayerChipOrder()) {
        makeChip(footprintLayerName(layer), layer);
    }

    chipsLayout->addStretch();

    m_chipHintLabel = new QLabel("Click a chip to set the active layer.", m_layerChipsBar);
    m_chipHintLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    chipsLayout->addWidget(m_chipHintLabel);

    centerLayout->addWidget(m_layerChipsBar);
    centerLayout->addWidget(m_view, 1);
    contentLayout->addWidget(centerPane, 1);
    
    // -- Right Side Configuration Panel --
    QScrollArea* sideScroll = new QScrollArea();
    sideScroll->setFixedWidth(316);
    sideScroll->setWidgetResizable(true);
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rightPanel = sideScroll;
    
    m_sideWidget = new QWidget();
    m_sideWidget->setObjectName("SidePanel");
    QWidget* sideWidget = m_sideWidget;
    
    QVBoxLayout* sideLayout = new QVBoxLayout(sideWidget);
    sideLayout->setContentsMargins(10, 10, 10, 10);
    sideLayout->setSpacing(10);
    
    m_rightTabWidget = new QTabWidget();
    m_rightTabWidget->setDocumentMode(true);
    m_rightTabWidget->setTabPosition(QTabWidget::North);
    m_rightTabWidget->tabBar()->setExpanding(false);

    // 1. Identity Group
    QGroupBox* infoGroup = new QGroupBox("Footprint Metadata");
    QFormLayout* infoForm = new QFormLayout(infoGroup);
    infoForm->setSpacing(10);
    infoForm->setContentsMargins(15, 25, 15, 15);
    infoForm->setLabelAlignment(Qt::AlignRight);
    
    createInfoPanel();
    infoForm->addRow("Footprint Name", m_nameEdit);
    infoForm->addRow("Desc", m_descriptionEdit);
    infoForm->addRow("Category", m_categoryCombo);
    infoForm->addRow("Class", m_classificationCombo);
    infoForm->addRow("Keywords", m_keywordsEdit);
    infoForm->addRow("", m_excludeBOMCheck);
    infoForm->addRow("", m_excludePosCheck);
    infoForm->addRow("", m_dnpCheck);
    infoForm->addRow("", m_netTieCheck);

    connect(m_nameEdit, &QLineEdit::textChanged, this, [this]() { updatePreview(); });
    connect(m_descriptionEdit, &QLineEdit::textChanged, this, [this]() { updatePreview(); });
    connect(m_categoryCombo, &QComboBox::currentTextChanged, this, [this]() { updatePreview(); });
    connect(m_classificationCombo, &QComboBox::currentTextChanged, this, [this]() { updatePreview(); });
    connect(m_keywordsEdit, &QLineEdit::textChanged, this, [this]() { updatePreview(); });
    connect(m_excludeBOMCheck, &QCheckBox::toggled, this, [this](bool) { updatePreview(); });
    connect(m_excludePosCheck, &QCheckBox::toggled, this, [this](bool) { updatePreview(); });
    connect(m_dnpCheck, &QCheckBox::toggled, this, [this](bool) { updatePreview(); });
    connect(m_netTieCheck, &QCheckBox::toggled, this, [this](bool) { updatePreview(); });
    QWidget* metadataPage = new QWidget();
    QVBoxLayout* metadataLayout = new QVBoxLayout(metadataPage);
    metadataLayout->setContentsMargins(0, 0, 0, 0);
    metadataLayout->addWidget(infoGroup);
    metadataLayout->addStretch();
    
    // 3D Model Group
    m_model3DPanel = new FootprintModel3DPanel(this);

    QWidget* modelPage = new QWidget();
    QVBoxLayout* modelPageLayout = new QVBoxLayout(modelPage);
    modelPageLayout->setContentsMargins(0, 0, 0, 0);
    modelPageLayout->addWidget(m_model3DPanel);
    
    // 2. Properties Editor Group
    QWidget* propsPage = new QWidget();
    QVBoxLayout* propsLayout = new QVBoxLayout(propsPage);
    propsLayout->setContentsMargins(5, 5, 5, 5);
    propsLayout->setSpacing(0);
    createPropertiesPanel();
    propsLayout->addWidget(m_propertyEditor, 1);

    m_rightTabWidget->addTab(propsPage, "Selection");
    m_rightTabWidget->addTab(metadataPage, "Metadata");
    m_rightTabWidget->addTab(modelPage, "3D");
    sideLayout->addWidget(m_rightTabWidget, 1);
    
    // Bottom Action Bar
    QHBoxLayout* actionLayout = new QHBoxLayout();
    actionLayout->setSpacing(6);
    
    m_closeBtn = new QPushButton("Close");
    m_cloneBtn = new QPushButton("Clone...");
    m_saveBtn = new QPushButton("Save All");
    m_saveBtn->setObjectName("fpPrimaryBtn");
    QPushButton* closeBtn = m_closeBtn;
    QPushButton* saveAsBtn = m_cloneBtn;
    QPushButton* saveBtn = m_saveBtn;

    connect(saveBtn, &QPushButton::clicked, this, &FootprintEditor::onSave);
    connect(saveAsBtn, &QPushButton::clicked, this, &FootprintEditor::onSaveToLibrary);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::reject);
    
    actionLayout->addWidget(closeBtn);
    actionLayout->addWidget(saveAsBtn);
    actionLayout->addWidget(saveBtn);
    sideLayout->addLayout(actionLayout);
    
    sideScroll->setWidget(sideWidget);
    contentLayout->addWidget(sideScroll);

    mainLayout->addLayout(contentLayout);
    
    // Bottom Console (collapsed by default to maximize CAD canvas area)
    QWidget* bottomConsole = new QWidget(this);
    QVBoxLayout* bottomLayout = new QVBoxLayout(bottomConsole);
    bottomLayout->setContentsMargins(0, 0, 0, 0);
    bottomLayout->setSpacing(0);

    m_statusBarFrame = new QFrame(bottomConsole);
    m_statusBarFrame->setObjectName("fpStatusBar");
    m_statusBarFrame->setFixedHeight(28);
    auto* statusRow = new QHBoxLayout(m_statusBarFrame);
    statusRow->setContentsMargins(12, 0, 10, 0);
    statusRow->setSpacing(8);

    m_statusLabel = new QLabel("Ready  |  Grid: 1.27 mm  |  Snap: ON", m_statusBarFrame);
    m_statusLabel->setObjectName("fpStatusLabel");
    statusRow->addWidget(m_statusLabel, 1);

    m_consoleToggleBtn = new QPushButton("Console (JSON / DRC) ▴", m_statusBarFrame);
    m_consoleToggleBtn->setObjectName("fpConsoleToggleBtn");
    m_consoleToggleBtn->setCheckable(true);
    m_consoleToggleBtn->setChecked(false);
    m_consoleToggleBtn->setCursor(Qt::PointingHandCursor);
    connect(m_consoleToggleBtn, &QPushButton::toggled, this, &FootprintEditor::setConsoleExpanded);
    statusRow->addWidget(m_consoleToggleBtn);
    bottomLayout->addWidget(m_statusBarFrame);

    m_bottomTabWidget = new QTabWidget(bottomConsole);
    m_bottomTabWidget->setDocumentMode(true);
    m_bottomTabWidget->setMaximumHeight(190);
    m_codePreview = new QTextEdit(bottomConsole);
    m_codePreview->setReadOnly(true);
    m_codePreview->setFont(QFont("Monospace", 9));
    m_ruleList = new QListWidget(bottomConsole);
    auto navigateToViolation = [this](QListWidgetItem* item) {
        if (!item) return;
        const int idx = item->data(Qt::UserRole).toInt();
        const QPointF loc = item->data(Qt::UserRole + 1).toPointF();
        if (idx >= 0 && idx < m_drawnItems.size() && m_scene) {
            m_scene->clearSelection();
            if (QGraphicsItem* gi = m_drawnItems[idx]) {
                gi->setSelected(true);
            }
        }
        if (m_view && (idx >= 0 || !loc.isNull())) {
            m_view->centerOn(loc);
        }
    };
    connect(m_ruleList, &QListWidget::itemClicked, this, navigateToViolation);
    connect(m_ruleList, &QListWidget::itemDoubleClicked, this, navigateToViolation);
    m_bottomTabWidget->addTab(m_codePreview, "JSON Source");
    m_bottomTabWidget->addTab(m_ruleList, "Rule Checker");
    m_bottomTabWidget->setVisible(false);
    bottomLayout->addWidget(m_bottomTabWidget);

    m_bottomPanel = bottomConsole;
    mainLayout->addWidget(bottomConsole);
    
    // Connect View Signals
    connect(m_view, &FootprintEditorView::pointClicked, [this](QPointF pos){
         if (m_currentTool == ZoomArea) {
             m_view->scale(1/1.2, 1/1.2);
             m_view->notifyZoomChanged();
             return;
         }
         
         if (m_currentTool == Pad) {
             QString num = getNextPadNumber();
             QString shape = m_currentPadShape.isEmpty() ? QString("Rect") : m_currentPadShape;
             FootprintPrimitive prim = FootprintPrimitive::createPad(pos, num, shape, QSizeF(1.5, 1.5));
             applyPadToolbarDefaults(prim);
             prim.layer = m_activeLayer;
             m_undoStack->push(new AddFootprintPrimitiveCommand(this, prim));
         } else if (m_currentTool == Text) {
             bool ok;
             QString text = QInputDialog::getText(this, "Add Text", "Text:", QLineEdit::Normal, "Ref", &ok);
             if (ok && !text.isEmpty()) {
                 FootprintPrimitive prim = FootprintPrimitive::createText(text, pos);
                 prim.layer = m_activeLayer;
                 m_undoStack->push(new AddFootprintPrimitiveCommand(this, prim));
             }
         } else if (m_currentTool == Line || m_currentTool == Rect || m_currentTool == Circle) {
             m_polyPoints.append(pos);
             if (m_polyPoints.size() == 2) {
                 const QPointF p1 = m_polyPoints[0];
                 const QPointF p2 = m_polyPoints[1];
                 FootprintPrimitive prim;

                 if (m_currentTool == Line) {
                     prim = FootprintPrimitive::createLine(p1, p2);
                 } else if (m_currentTool == Rect) {
                     prim = FootprintPrimitive::createRect(QRectF(p1, p2).normalized());
                 } else {
                     prim = FootprintPrimitive::createCircle(p1, QLineF(p1, p2).length());
                 }

                 prim.layer = m_activeLayer;
                 m_polyPoints.clear();
                 if (m_previewItem) {
                     m_scene->removeItem(m_previewItem);
                     delete m_previewItem;
                     m_previewItem = nullptr;
                 }
                 m_undoStack->push(new AddFootprintPrimitiveCommand(this, prim));
             }
         } else if (m_currentTool == Anchor) {
             onSetAnchor(pos);
             // Revert to select tool after setting anchor
             if (m_view) {
                 m_currentTool = Select;
                 m_view->setCurrentTool(Select);
                 m_polyPoints.clear();
                 if (m_toolActions.contains("Select")) {
                     m_toolActions["Select"]->setChecked(true);
                 }
             }
         }
     });

    connect(m_view, &FootprintEditorView::drawingFinished, [this](QPointF start, QPointF end){
        if (m_currentTool == ZoomArea) {
             const QRectF rect = QRectF(start, end).normalized();
             if (rect.width() > 1e-3 && rect.height() > 1e-3) {
                 m_view->fitInView(rect, Qt::KeepAspectRatio);
                 m_view->notifyZoomChanged();
             }
             m_view->setCurrentTool(Select);
             m_currentTool = Select;
             if (m_toolActions.contains("Select")) {
                 m_toolActions["Select"]->setChecked(true);
             }
             return;
        }
        
        if (m_currentTool == Measure) {
             onMeasure(start, end);
             // Keep measurement tool active as per user request
             return;
        }

        Q_UNUSED(start);
        Q_UNUSED(end);
    });
    
    connect(m_view, &FootprintEditorView::toolCancelled, [this](){
        m_currentTool = Select;
        m_view->setCurrentTool(Select);
        m_polyPoints.clear();
        if (m_previewItem) {
            m_scene->removeItem(m_previewItem);
            delete m_previewItem;
            m_previewItem = nullptr;
        }
        // Find select action and check it
        if (m_toolActions.contains("Select")) {
             m_toolActions["Select"]->setChecked(true);
        }
    });
    
    connect(m_view, &FootprintEditorView::mouseMoved, [this](QPointF pos){
        m_lastMouseScenePos = pos;
        if (m_previewItem) {
            m_scene->removeItem(m_previewItem);
            delete m_previewItem;
            m_previewItem = nullptr;
        }

        if (m_currentTool == Pad) {
            QString shape = m_currentPadShape.isEmpty() ? QString("Rect") : m_currentPadShape;
            FootprintPrimitive prim = FootprintPrimitive::createPad(pos, "", shape, QSizeF(1.5, 1.5));
            applyPadToolbarDefaults(prim);
            prim.layer = m_activeLayer;

            m_previewItem = buildVisual(prim, -1);
            if (m_previewItem) {
                m_previewItem->setOpacity(0.58);
                m_previewItem->setZValue(2500);
                m_previewItem->setAcceptedMouseButtons(Qt::NoButton);
                m_previewItem->setFlag(QGraphicsItem::ItemIsSelectable, false);
                m_previewItem->setFlag(QGraphicsItem::ItemIsMovable, false);
                m_scene->addItem(m_previewItem);
            }
        } else if (m_currentTool == Line || m_currentTool == Rect || m_currentTool == Circle) {
            const QPen previewPen(Qt::cyan, 1, Qt::DashLine);
            const QPointF start = m_polyPoints.isEmpty() ? pos : m_polyPoints.first();

            if (m_currentTool == Line) {
                m_previewItem = m_scene->addLine(QLineF(start, pos), previewPen);
            } else if (m_currentTool == Rect) {
                m_previewItem = m_scene->addRect(QRectF(start, pos).normalized(), previewPen);
            } else if (m_currentTool == Circle) {
                const qreal radius = QLineF(start, pos).length();
                m_previewItem = m_scene->addEllipse(start.x() - radius, start.y() - radius,
                                                    radius * 2, radius * 2, previewPen);
            }
        }

        if (m_statusLabel) {
            m_statusLabel->setText(QString("X: %1 mm  Y: %2 mm | Grid: %3 mm | Snap: %4 | Alt = free")
                                   .arg(pos.x(), 0, 'f', 2)
                                   .arg(pos.y(), 0, 'f', 2)
                                   .arg(m_view->gridSize(), 0, 'f', 2)
                                   .arg(m_view->snapToGridEnabled() ? "ON" : "OFF"));
        }
    });

    connect(m_view, &FootprintEditorView::rectResizeStarted, this, &FootprintEditor::onRectResizeStarted);
    connect(m_view, &FootprintEditorView::rectResizeUpdated, this, &FootprintEditor::onRectResizeUpdated);
    connect(m_view, &FootprintEditorView::rectResizeFinished, this, &FootprintEditor::onRectResizeFinished);
    connect(m_view, &FootprintEditorView::originDragFinished, this, &FootprintEditor::onSetAnchor);
    connect(m_view, &FootprintEditorView::zoomChanged, this, &FootprintEditor::updateZoomHud);
    setupCanvasHud();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &FootprintEditor::applyTheme);
    applyTheme();
    updatePreview();
    refreshLayerChipStates();

    QByteArray geom = ConfigManager::instance().windowGeometry(kFootprintEditorStateKey);
    if (!geom.isEmpty()) {
        restoreGeometry(geom);
    }
    const QByteArray stateBytes = ConfigManager::instance().windowState(kFootprintEditorStateKey);
    if (!stateBytes.isEmpty()) {
        const QJsonObject state = QJsonDocument::fromJson(stateBytes).object();
        if (m_leftToolbar) m_leftToolbar->setVisible(state.value("leftToolbarVisible").toBool(true));
        if (m_leftNavigatorPanel) m_leftNavigatorPanel->setVisible(state.value("leftNavigatorVisible").toBool(true));
        setConsoleExpanded(state.value("consoleExpanded").toBool(false));
        if (m_rightPanel) m_rightPanel->setVisible(state.value("rightPanelVisible").toBool(true));
        if (m_leftTabWidget) {
            const int idx = state.value("leftTabIndex").toInt(0);
            if (idx >= 0 && idx < m_leftTabWidget->count()) m_leftTabWidget->setCurrentIndex(idx);
            const int width = state.value("leftNavigatorWidth").toInt(m_leftTabWidget->width());
            if (width > 0) m_leftTabWidget->setFixedWidth(width);
        }
        if (m_rightTabWidget) {
            const int idx = state.value("rightTabIndex").toInt(0);
            if (idx >= 0 && idx < m_rightTabWidget->count()) m_rightTabWidget->setCurrentIndex(idx);
        }
        if (m_bottomTabWidget) {
            const int idx = state.value("bottomTabIndex").toInt(0);
            if (idx >= 0 && idx < m_bottomTabWidget->count()) m_bottomTabWidget->setCurrentIndex(idx);
        }
        if (QScrollArea* scroll = qobject_cast<QScrollArea*>(m_rightPanel)) {
            const int width = state.value("rightPanelWidth").toInt(scroll->width());
            if (width > 0) scroll->setFixedWidth(width);
        }
    }
}

void FootprintEditor::createInfoPanel() {
    m_nameEdit = new QLineEdit();
    m_nameEdit->setPlaceholderText("Footprint Name");
    
    m_descriptionEdit = new QLineEdit();
    m_descriptionEdit->setPlaceholderText("Description");
    
    m_categoryCombo = new QComboBox();
    m_categoryCombo->addItems({"Through-Hole", "SMD", "Connectors", "Discrete", "IC"});
    m_categoryCombo->setEditable(true);

    m_classificationCombo = new QComboBox();
    m_classificationCombo->addItems({"Unspecified", "SMD", "Through-Hole", "Virtual"});

    m_keywordsEdit = new QLineEdit();
    m_keywordsEdit->setPlaceholderText("Keywords, comma-separated");

    m_excludeBOMCheck = new QCheckBox("Exclude from BOM");
    m_excludePosCheck = new QCheckBox("Exclude from Position Files");
    m_dnpCheck = new QCheckBox("DNP (Do Not Populate)");
    m_netTieCheck = new QCheckBox("Net Tie Footprint");
}

void FootprintEditor::createToolBar() {
    // Top ToolBar (Settings, Utilities)
    m_toolbar = new QToolBar("Tools", this);
    m_toolbar->setObjectName("TopToolbar");
    m_toolbar->setIconSize(QSize(18, 18));
    m_toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_toolbar->setMovable(false);
    m_toolbar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    
    m_toolbar->setStyleSheet(
        "QToolBar#TopToolbar {"
        "  background: #252526;"
        "  border: 1px solid #3e3e42;"
        "  border-radius: 8px;"
        "  margin: 5px;"
        "  padding: 2px;"
        "}"
        "QToolBar#TopToolbar QToolButton {"
        "  border-radius: 4px;"
        "  padding: 4px;"
        "  margin: 1px;"
        "  background: transparent;"
        "}"
        "QToolBar#TopToolbar QToolButton:hover {"
        "  background: #3e3e42;"
        "}"
        "QToolBar#TopToolbar QToolButton:pressed {"
        "  background: #4e4e52;"
        "}"
    );
    
    // Left ToolBar (Drawing Tools)
    m_leftToolbar = new QToolBar("Drawing", this);
    m_leftToolbar->setObjectName("LeftToolBar");
    m_leftToolbar->setOrientation(Qt::Vertical);
    m_leftToolbar->setIconSize(QSize(22, 22));
    m_leftToolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_leftToolbar->setMovable(false);

    QActionGroup* group = new QActionGroup(this);
    group->setExclusive(true);
    
    // Helper to add tool to appropriate toolbar
    auto addTool = [&](QToolBar* bar, const QString& name, Tool tool, const QString& iconFile, const QString& shortcut = "", const QColor& overrideColor = QColor(), bool tinted = true) {
        const QString fullIconPath = ":/icons/" + iconFile;
        QAction* action = new QAction(getThemeIcon(fullIconPath, tinted, overrideColor), name, this);
        m_themedActions.append({action, fullIconPath});
        action->setData(static_cast<int>(tool));
        action->setCheckable(true);
        if (!shortcut.isEmpty()) {
             action->setShortcut(QKeySequence(shortcut));
             action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
             action->setToolTip(name + " (" + shortcut + ")");
             this->addAction(action);
        }
        bar->addAction(action);
        group->addAction(action);
        if (tool == Select) action->setChecked(true);
        connect(action, &QAction::triggered, this, &FootprintEditor::onToolSelected);
        m_toolActions[name] = action;
        return action;
    };
    
    // Top Toolbar Items
    addTool(m_toolbar, "Select", Select, "tool_select.svg", "Esc");
    m_toolbar->addSeparator();
    
    m_undoAction = m_toolbar->addAction(getThemeIcon(":/icons/undo.svg"), "Undo");
    m_themedActions.append({m_undoAction, ":/icons/undo.svg"});
    m_undoAction->setShortcut(QKeySequence::Undo);
    m_undoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_undoAction, &QAction::triggered, this, &FootprintEditor::onUndo);
    this->addAction(m_undoAction);
    
    m_redoAction = m_toolbar->addAction(getThemeIcon(":/icons/redo.svg"), "Redo");
    m_themedActions.append({m_redoAction, ":/icons/redo.svg"});
    m_redoAction->setShortcut(QKeySequence::Redo);
    m_redoAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_redoAction, &QAction::triggered, this, &FootprintEditor::onRedo);
    this->addAction(m_redoAction);

    QAction* saveAction = new QAction(getThemeIcon(":/icons/check.svg"), "Save", this);
    saveAction->setShortcut(QKeySequence::Save);
    saveAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(saveAction, &QAction::triggered, this, &FootprintEditor::onSave);
    this->addAction(saveAction);

    m_toolbar->addSeparator();

    QAction* deleteAction = m_toolbar->addAction(getThemeIcon(":/icons/tool_delete.svg"), "Delete");
    m_themedActions.append({deleteAction, ":/icons/tool_delete.svg"});
    deleteAction->setShortcuts({QKeySequence::Delete, QKeySequence(Qt::Key_Backspace)});
    deleteAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(deleteAction, &QAction::triggered, this, &FootprintEditor::onDelete);
    this->addAction(deleteAction);
    
    m_toolbar->addSeparator();

    // Alignment Tools
    m_alignMenuBtn = new QToolButton(this);
    QToolButton* alignBtn = m_alignMenuBtn;
    alignBtn->setIcon(getThemeIcon(":/icons/tool_align_left.svg"));
    alignBtn->setToolTip("Alignment & Distribution Tools");
    alignBtn->setPopupMode(QToolButton::InstantPopup);
    alignBtn->setAutoRaise(true);

    QMenu* alignMenu = new QMenu(alignBtn);
    auto addAlignAct = [&](const QString& text, const QString& tooltip, void (FootprintEditor::*member)()) {
        QAction* act = alignMenu->addAction(text, this, member);
        act->setToolTip(tooltip);
    };

    addAlignAct("←  Align Left",   "Align Left",   &FootprintEditor::onAlignLeft);
    addAlignAct("→  Align Right",  "Align Right",  &FootprintEditor::onAlignRight);
    addAlignAct("↑  Align Top",    "Align Top",    &FootprintEditor::onAlignTop);
    addAlignAct("↓  Align Bottom", "Align Bottom", &FootprintEditor::onAlignBottom);
    alignMenu->addSeparator();
    addAlignAct("⬌  Center H",     "Center H",     &FootprintEditor::onAlignCenterH);
    addAlignAct("⬍  Center V",     "Center V",     &FootprintEditor::onAlignCenterV);
    alignMenu->addSeparator();
    addAlignAct("⇥  Distribute H", "Distribute H", &FootprintEditor::onDistributeH);
    addAlignAct("⤒  Distribute V", "Distribute V", &FootprintEditor::onDistributeV);
    addAlignAct("↔  Match Spacing","Match Spacing",&FootprintEditor::onMatchSpacing);
    alignMenu->addSeparator();
    addAlignAct(" Arrows  Move Exactly", "Move Exactly", &FootprintEditor::onMoveExactly);

    alignBtn->setMenu(alignMenu);
    m_toolbar->addWidget(alignBtn);

    m_toolbar->addSeparator();

    m_padShapeCombo = new QComboBox(this);
    m_padShapeCombo->addItems({"Rect", "Round", "Oblong", "RoundedRect", "Trapezoid"});
    m_padShapeCombo->setCurrentText(m_currentPadShape.isEmpty() ? "Rect" : m_currentPadShape);

    m_padWidthSpin = new QDoubleSpinBox(this);
    m_padWidthSpin->setDecimals(3);
    m_padWidthSpin->setRange(0.1, 50.0);
    m_padWidthSpin->setValue(1.5);
    m_padWidthSpin->setPrefix("W ");
    m_padWidthSpin->setSuffix(" mm");
    m_padWidthSpin->setSingleStep(0.1);
    m_padWidthSpin->setToolTip("Pad width");

    m_padHeightSpin = new QDoubleSpinBox(this);
    m_padHeightSpin->setDecimals(3);
    m_padHeightSpin->setRange(0.1, 50.0);
    m_padHeightSpin->setValue(1.5);
    m_padHeightSpin->setPrefix("H ");
    m_padHeightSpin->setSuffix(" mm");
    m_padHeightSpin->setSingleStep(0.1);
    m_padHeightSpin->setToolTip("Pad height");

    m_padDrillSpin = new QDoubleSpinBox(this);
    m_padDrillSpin->setDecimals(3);
    m_padDrillSpin->setRange(0.0, 20.0);
    m_padDrillSpin->setValue(0.0);
    m_padDrillSpin->setPrefix("D ");
    m_padDrillSpin->setSuffix(" mm");
    m_padDrillSpin->setSingleStep(0.05);
    m_padDrillSpin->setToolTip("Drill size. Zero keeps the pad SMD.");

    m_padNumberStepSpin = new QSpinBox(this);
    m_padNumberStepSpin->setRange(1, 64);
    m_padNumberStepSpin->setValue(1);
    m_padNumberStepSpin->setPrefix("#+");
    m_padNumberStepSpin->setToolTip("Pad number increment for repeated placement");

    // These controls store pad defaults for openPadSettingsDialog() rather than living on the main toolbar.
    m_padShapeCombo->hide();
    m_padWidthSpin->hide();
    m_padHeightSpin->hide();
    m_padDrillSpin->hide();
    m_padNumberStepSpin->hide();

    m_padSettingsButton = new QToolButton(this);
    m_padSettingsButton->setIcon(getThemeIcon(":/icons/tool_pad_settings.svg", false));
    m_padSettingsButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_padSettingsButton->setPopupMode(QToolButton::DelayedPopup);
    m_padSettingsButton->setToolTip("Pad settings");
    m_padSettingsButton->setAutoRaise(true);
    connect(m_padSettingsButton, &QToolButton::clicked, this, &FootprintEditor::openPadSettingsDialog);
    m_toolbar->addWidget(m_padSettingsButton);

    connect(m_padShapeCombo, &QComboBox::currentTextChanged, this, [this](const QString& shape) {
        setPadShape(shape);
        m_currentTool = Pad;
        if (m_view) m_view->setCurrentTool(Pad);
        if (m_toolActions.contains("Pad")) m_toolActions["Pad"]->setChecked(true);
    });

    connect(m_padDrillSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double) {
        applyPadPresetFromDrill();
    });
    
    m_toolbar->addSeparator();

    // Zoom Tools
    addTool(m_toolbar, "Zoom Area", ZoomArea, "tool_zoom_area.svg", "Z");
    
    QAction* zoomIn = m_toolbar->addAction(getThemeIcon(":/icons/view_zoom_in.svg"), "Zoom In");
    m_themedActions.append({zoomIn, ":/icons/view_zoom_in.svg"});
    connect(zoomIn, &QAction::triggered, this, &FootprintEditor::onZoomIn);
    
    QAction* zoomOut = m_toolbar->addAction(getThemeIcon(":/icons/view_zoom_out.svg"), "Zoom Out");
    m_themedActions.append({zoomOut, ":/icons/view_zoom_out.svg"});
    connect(zoomOut, &QAction::triggered, this, &FootprintEditor::onZoomOut);
    
    QAction* zoomFit = m_toolbar->addAction(getThemeIcon(":/icons/view_fit.svg"), "Zoom Fit");
    m_themedActions.append({zoomFit, ":/icons/view_fit.svg"});
    connect(zoomFit, &QAction::triggered, this, &FootprintEditor::onZoomFit);
    
    QAction* wizardAction = m_toolbar->addAction(getThemeIcon(":/icons/tool_footprint_wizard.svg", false), "Footprint Wizard");
    wizardAction->setToolTip("Advanced Footprint Wizard — generate standard packages with live preview");
    wizardAction->setShortcut(QKeySequence("Ctrl+W"));
    connect(wizardAction, &QAction::triggered, this, &FootprintEditor::onOpenWizard);
    
    m_toolbar->addSeparator();

    // Grid Selector 
    QLabel* gridLabel = new QLabel(" Grid:");
    gridLabel->setObjectName("tbMetaLabel");
    m_toolbar->addWidget(gridLabel);
    
    m_gridCombo = new QComboBox();
    QComboBox* gridCombo = m_gridCombo;
    gridCombo->addItem("0.1 mm", 0.1);
    gridCombo->addItem("0.25 mm", 0.25);
    gridCombo->addItem("0.5 mm", 0.5);
    gridCombo->addItem("1.0 mm", 1.0);
    gridCombo->addItem("1.27 mm (50mil)", 1.27);
    gridCombo->addItem("2.54 mm (100mil)", 2.54);
    gridCombo->setCurrentText("1.27 mm (50mil)");
    gridCombo->setMaximumWidth(134);
    m_toolbar->addWidget(gridCombo);
    
    connect(gridCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this, gridCombo](int index){
        onGridSizeChanged(gridCombo->itemData(index).toString());
        updateCanvasHudInfo();
    });

    m_toolbar->addSeparator();

    // Layer Selector
    QLabel* layerLabel = new QLabel(" Layer:");
    layerLabel->setObjectName("tbMetaLabel");
    m_toolbar->addWidget(layerLabel);

    m_layerCombo = new QComboBox();
    m_layerCombo->addItem("Top Silkscreen", FootprintPrimitive::Top_Silkscreen);
    m_layerCombo->addItem("Top Courtyard", FootprintPrimitive::Top_Courtyard);
    m_layerCombo->addItem("Top Fabrication", FootprintPrimitive::Top_Fabrication);
    m_layerCombo->addItem("Top Copper", FootprintPrimitive::Top_Copper);
    m_layerCombo->addItem("Bottom Copper", FootprintPrimitive::Bottom_Copper);
    m_layerCombo->addItem("Bottom Silkscreen", FootprintPrimitive::Bottom_Silkscreen);
    m_layerCombo->addItem("Top Solder Mask", FootprintPrimitive::Top_SolderMask);
    m_layerCombo->addItem("Bottom Solder Mask", FootprintPrimitive::Bottom_SolderMask);
    m_layerCombo->addItem("Top Solder Paste", FootprintPrimitive::Top_SolderPaste);
    m_layerCombo->addItem("Bottom Solder Paste", FootprintPrimitive::Bottom_SolderPaste);
    m_layerCombo->addItem("Top Adhesive", FootprintPrimitive::Top_Adhesive);
    m_layerCombo->addItem("Bottom Adhesive", FootprintPrimitive::Bottom_Adhesive);
    m_layerCombo->addItem("Bottom Courtyard", FootprintPrimitive::Bottom_Courtyard);
    m_layerCombo->addItem("Bottom Fabrication", FootprintPrimitive::Bottom_Fabrication);
    m_layerCombo->addItem("Inner Copper 1", FootprintPrimitive::Inner_Copper_1);
    m_layerCombo->addItem("Inner Copper 2", FootprintPrimitive::Inner_Copper_2);
    m_layerCombo->addItem("Inner Copper 3", FootprintPrimitive::Inner_Copper_3);
    m_layerCombo->addItem("Inner Copper 4", FootprintPrimitive::Inner_Copper_4);
    m_layerCombo->setCurrentIndex(0);
    m_layerCombo->setMaximumWidth(136);
    m_toolbar->addWidget(m_layerCombo);

    connect(m_layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this](int index){
        m_activeLayer = static_cast<FootprintPrimitive::Layer>(m_layerCombo->itemData(index).toInt());
        refreshLayerChipStates();
        updateCanvasHudInfo();
    });

    m_toolbar->addSeparator();

    QAction* snapAction = m_toolbar->addAction(getThemeIcon(":/icons/snap_grid.svg"), "Snap");
    m_themedActions.append({snapAction, ":/icons/snap_grid.svg"});
    snapAction->setCheckable(true);
    snapAction->setChecked(true);
    snapAction->setToolTip("Toggle Grid Snapping (S)");
    snapAction->setShortcut(QKeySequence("S"));
    connect(snapAction, &QAction::toggled, this, [this](bool checked){
        if (m_view) m_view->setSnapToGrid(checked);
        if (m_statusLabel) {
            m_statusLabel->setText(QString("Grid snap %1. Alt temporarily bypasses snap while placing pads/shapes.")
                                   .arg(checked ? "enabled" : "disabled"));
        }
    });
    
    m_toolbar->addSeparator();
    
    // Alignment / Orientation
    QAction* rotate = m_toolbar->addAction(getThemeIcon(":/icons/tool_rotate.svg"), "Rotate");
    m_themedActions.append({rotate, ":/icons/tool_rotate.svg"});
    rotate->setShortcut(QKeySequence("Ctrl+R"));
    this->addAction(rotate);
    connect(rotate, &QAction::triggered, this, &FootprintEditor::onRotate);

    QAction* flipH = m_toolbar->addAction(getThemeIcon(":/icons/flip_h.svg"), "Flip H");
    m_themedActions.append({flipH, ":/icons/flip_h.svg"});
    connect(flipH, &QAction::triggered, this, &FootprintEditor::onFlipHorizontal);
    
    QAction* flipV = m_toolbar->addAction(getThemeIcon(":/icons/flip_v.svg"), "Flip V");
    m_themedActions.append({flipV, ":/icons/flip_v.svg"});
    connect(flipV, &QAction::triggered, this, &FootprintEditor::onFlipVertical);

    QAction* pairAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_mirror_pair.svg"), "Mirror Pair");
    m_themedActions.append({pairAct, ":/icons/tool_mirror_pair.svg"});
    pairAct->setToolTip("Create mirrored copies (with optional top/bottom layer swap)");
    connect(pairAct, &QAction::triggered, this, &FootprintEditor::onCreateMirroredPair);

    m_toolbar->addSeparator();
    
    QAction* arrayAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_array.svg"), "Array Tool");
    m_themedActions.append({arrayAct, ":/icons/tool_array.svg"});
    arrayAct->setToolTip("Create Linear or Circular Array of items");
    connect(arrayAct, &QAction::triggered, this, &FootprintEditor::onArrayTool);

    QAction* polarAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_pad.svg"), "Polar Grid");
    m_themedActions.append({polarAct, ":/icons/tool_pad.svg"});
    polarAct->setToolTip("Generate pads arranged on a circular/radial grid");
    connect(polarAct, &QAction::triggered, this, &FootprintEditor::onPolarGridTool);

    QAction* fabOutlineAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_rect.svg"), "Fab From Selection");
    m_themedActions.append({fabOutlineAct, ":/icons/tool_rect.svg"});
    fabOutlineAct->setToolTip("Generate a fabrication outline rectangle from the current selection");
    connect(fabOutlineAct, &QAction::triggered, this, [this]() {
        generateOutlineFromSelection(FootprintPrimitive::Top_Fabrication, 0.25, "Generate Fab Outline");
    });

    QAction* courtOutlineAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_rect.svg"), "Courtyard From Selection");
    m_themedActions.append({courtOutlineAct, ":/icons/tool_rect.svg"});
    courtOutlineAct->setToolTip("Generate a courtyard rectangle from the current selection");
    connect(courtOutlineAct, &QAction::triggered, this, [this]() {
        generateOutlineFromSelection(FootprintPrimitive::Top_Courtyard, 0.5, "Generate Courtyard");
    });

    QAction* renumberAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_text.svg"), "Renumber Pads");
    m_themedActions.append({renumberAct, ":/icons/tool_text.svg"});
    renumberAct->setToolTip("Renumber selected pads by layout pattern");
    connect(renumberAct, &QAction::triggered, this, [this]() {
        QMenu menu(this);
        menu.addAction("Left to Right", this, [this]() { renumberPads("left-right"); });
        menu.addAction("Top to Bottom", this, [this]() { renumberPads("top-bottom"); });
        menu.addAction("Clockwise", this, [this]() { renumberPads("clockwise"); });
        menu.exec(QCursor::pos());
    });

    QAction* drcAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_drc.svg"), "Check Footprint");
    m_themedActions.append({drcAct, ":/icons/tool_drc.svg"});
    drcAct->setToolTip("Run Footprint Rule Check (DRC)");
    connect(drcAct, &QAction::triggered, this, &FootprintEditor::onRunDRC);

    QAction* importKiCadAct = m_toolbar->addAction(getThemeIcon(":/icons/folder_open.svg"), "Import KiCad");
    m_themedActions.append({importKiCadAct, ":/icons/folder_open.svg"});
    importKiCadAct->setToolTip("Import KiCad footprint (.kicad_mod)");
    connect(importKiCadAct, &QAction::triggered, this, &FootprintEditor::onImportKicadFootprint);

    QAction* view3DAct = m_toolbar->addAction(getThemeIcon(":/icons/tool_3d.svg"), "3D View");
    m_themedActions.append({view3DAct, ":/icons/tool_3d.svg"});
    view3DAct->setToolTip("Open 3D preview for current footprint");
    connect(view3DAct, &QAction::triggered, this, &FootprintEditor::onOpen3DPreview);

    m_toolbar->addSeparator();

    QAction* leftToggle = new QAction(makeStudioPanelIcon("left"), "Toggle Left Sidebar", this);
    m_panelToggleActions.append({leftToggle, "left"});
    leftToggle->setToolTip("Toggle Left Sidebar");
    leftToggle->setCheckable(true);
    leftToggle->setChecked(true);
    m_toolbar->addAction(leftToggle);
    connect(leftToggle, &QAction::toggled, this, [this](bool visible) {
        if (m_leftToolbar) m_leftToolbar->setVisible(visible);
        if (m_leftNavigatorPanel) m_leftNavigatorPanel->setVisible(visible);
    });

    m_bottomToggleAction = new QAction(makeStudioPanelIcon("bottom"), "Toggle Console (JSON / DRC)", this);
    m_panelToggleActions.append({m_bottomToggleAction, "bottom"});
    m_bottomToggleAction->setToolTip("Toggle Console (JSON / DRC)");
    m_bottomToggleAction->setCheckable(true);
    m_bottomToggleAction->setChecked(false);
    m_toolbar->addAction(m_bottomToggleAction);
    connect(m_bottomToggleAction, &QAction::toggled, this, &FootprintEditor::setConsoleExpanded);

    QAction* rightToggle = new QAction(makeStudioPanelIcon("right"), "Toggle Right Sidebar", this);
    m_panelToggleActions.append({rightToggle, "right"});
    rightToggle->setToolTip("Toggle Right Sidebar");
    rightToggle->setCheckable(true);
    rightToggle->setChecked(true);
    m_toolbar->addAction(rightToggle);
    connect(rightToggle, &QAction::toggled, this, [this](bool visible) {
        if (m_rightPanel) m_rightPanel->setVisible(visible);
    });

    // Left Toolbar Items (Drawing Tools)
    addTool(m_leftToolbar, "Pad", Pad, "tool_pad.svg", "P");
    m_leftToolbar->addSeparator();
    addTool(m_leftToolbar, "Line", Line, "tool_line.svg", "L");
    addTool(m_leftToolbar, "Rect", Rect, "tool_rect.svg", "R");
    addTool(m_leftToolbar, "Circle", Circle, "tool_circle.svg", "C");
    // Text tool
    addTool(m_leftToolbar, "Text", Text, "tool_text.svg", "T");
    // Measure tool
    addTool(m_leftToolbar, "Measure", Measure, "tool_measure.svg", "M");
    // Anchor tool
    addTool(m_leftToolbar, "Set Anchor", Anchor, "tool_anchor.svg", "H");
    
    QAction* addExactAct = m_leftToolbar->addAction(getThemeIcon(":/icons/tool_line.svg"), "Exact Dimensions...");
    m_themedActions.append({addExactAct, ":/icons/tool_line.svg"});
    addExactAct->setToolTip("Add Primitive (Exact Dimensions)...");
    connect(addExactAct, &QAction::triggered, this, &FootprintEditor::onAddPrimitiveExact);
    
    // Spacer for left toolbar
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_leftToolbar->addWidget(spacer);
}

void FootprintEditor::createPropertiesPanel() {
    m_propertyEditor = new PropertyEditor();
    m_propertyEditor->setEmptyStateText(
        "Click a pad, outline, or label on the canvas\nto inspect and edit its properties.",
        "P Pad   •   L Line   •   R Rect   •   C Circle   •   T Text");
    
    connect(m_propertyEditor, &PropertyEditor::propertyChanged, this, [this](const QString& name, const QVariant& value){
        QList<QGraphicsItem*> selected = m_scene->selectedItems();
        if (selected.size() != 1) {
            FootprintDefinition oldDef = m_footprint;
            FootprintDefinition newDef = oldDef;
            bool changed = false;

            if (name == "Footprint Name") {
                newDef.setName(value.toString());
                changed = true;
            } else if (name == "Description") {
                newDef.setDescription(value.toString());
                changed = true;
            } else if (name == "Category") {
                newDef.setCategory(value.toString());
                changed = true;
            } else if (name == "Classification") {
                newDef.setClassification(value.toString());
                changed = true;
            } else if (name == "Keywords") {
                QStringList keywords;
                for (const QString& token : value.toString().split(',', Qt::SkipEmptyParts)) {
                    const QString trimmed = token.trimmed();
                    if (!trimmed.isEmpty()) keywords.append(trimmed);
                }
                newDef.setKeywords(keywords);
                changed = true;
            } else if (name == "Exclude From BOM") {
                newDef.setExcludeFromBOM(value.toBool());
                changed = true;
            } else if (name == "Exclude From Position Files") {
                newDef.setExcludeFromPosFiles(value.toBool());
                changed = true;
            } else if (name == "DNP") {
                newDef.setDnp(value.toBool());
                changed = true;
            } else if (name == "Net Tie") {
                newDef.setIsNetTie(value.toBool());
                changed = true;
            }

            if (changed && m_undoStack) {
                m_undoStack->push(new UpdateFootprintCommand(this, oldDef, newDef, "Update Footprint Properties"));
            }
            return;
        }
        
        QGraphicsItem* item = selected.first();
        int index = m_drawnItems.indexOf(item);
        if (index == -1 || index >= m_footprint.primitives().size()) return;
        
        FootprintDefinition oldDef = m_footprint;
        FootprintDefinition newDef = oldDef;
        FootprintPrimitive& prim = newDef.primitives()[index];
        
        bool changed = false;
        
        if (name == "Layer") {
            QString val = value.toString();
            if (val == "Top Silkscreen") prim.layer = FootprintPrimitive::Top_Silkscreen;
            else if (val == "Top Courtyard") prim.layer = FootprintPrimitive::Top_Courtyard;
            else if (val == "Top Fabrication") prim.layer = FootprintPrimitive::Top_Fabrication;
            else if (val == "Top Copper") prim.layer = FootprintPrimitive::Top_Copper;
            else if (val == "Bottom Copper") prim.layer = FootprintPrimitive::Bottom_Copper;
            else if (val == "Bottom Silkscreen") prim.layer = FootprintPrimitive::Bottom_Silkscreen;
            else if (val == "Top Solder Mask") prim.layer = FootprintPrimitive::Top_SolderMask;
            else if (val == "Bottom Solder Mask") prim.layer = FootprintPrimitive::Bottom_SolderMask;
            else if (val == "Top Solder Paste") prim.layer = FootprintPrimitive::Top_SolderPaste;
            else if (val == "Bottom Solder Paste") prim.layer = FootprintPrimitive::Bottom_SolderPaste;
            else if (val == "Top Adhesive") prim.layer = FootprintPrimitive::Top_Adhesive;
            else if (val == "Bottom Adhesive") prim.layer = FootprintPrimitive::Bottom_Adhesive;
            else if (val == "Bottom Courtyard") prim.layer = FootprintPrimitive::Bottom_Courtyard;
            else if (val == "Bottom Fabrication") prim.layer = FootprintPrimitive::Bottom_Fabrication;
            else if (val == "Inner Copper 1") prim.layer = FootprintPrimitive::Inner_Copper_1;
            else if (val == "Inner Copper 2") prim.layer = FootprintPrimitive::Inner_Copper_2;
            else if (val == "Inner Copper 3") prim.layer = FootprintPrimitive::Inner_Copper_3;
            else if (val == "Inner Copper 4") prim.layer = FootprintPrimitive::Inner_Copper_4;
            changed = true;
        }

        if (prim.type == FootprintPrimitive::Pad) {
             if (name == "Number") { prim.data["number"] = value.toString(); changed = true; }
             else if (name == "Pad Type") {
                 const QString padType = value.toString();
                 prim.data["pad_type"] = padType;
                 if (padType == "SMD") {
                     prim.data["drill_size"] = 0.0;
                     prim.data["plated"] = true;
                 } else if (padType == "Through-Hole") {
                     if (prim.data["drill_size"].toDouble() <= 0.0) {
                         prim.data["drill_size"] = 0.8;
                     }
                     prim.data["plated"] = true;
                 } else if (padType == "Connector") {
                     prim.data["drill_size"] = 0.0;
                     prim.data["plated"] = true;
                 }
                 changed = true;
             }
             else if (name == "Shape") { prim.data["shape"] = value.toString(); changed = true; }
             else if (name == "Width") { prim.data["width"] = value.toDouble(); changed = true; }
             else if (name == "Height") { prim.data["height"] = value.toDouble(); changed = true; }
             else if (name == "X") { prim.data["x"] = value.toDouble(); changed = true; }
             else if (name == "Y") { prim.data["y"] = value.toDouble(); changed = true; }
             else if (name == "Rotation") { prim.data["rotation"] = value.toDouble(); changed = true; }
             else if (name == "Corner Radius") { prim.data["corner_radius"] = value.toDouble(); changed = true; }
             else if (name == "Trapezoid Delta X") { prim.data["trapezoid_delta_x"] = value.toDouble(); changed = true; }
             else if (name == "Drill Size") { prim.data["drill_size"] = value.toDouble(); changed = true; }
             else if (name == "Clearance Override") { prim.data["net_clearance_override_enabled"] = (value.typeId() == QMetaType::Bool ? value.toBool() : value.toString().compare("true", Qt::CaseInsensitive) == 0); changed = true; }
             else if (name == "Net Clearance") { prim.data["net_clearance"] = value.toDouble(); changed = true; }
             else if (name == "Thermal Relief") { prim.data["thermal_relief_enabled"] = (value.typeId() == QMetaType::Bool ? value.toBool() : value.toString().compare("true", Qt::CaseInsensitive) == 0); changed = true; }
             else if (name == "Thermal Spoke Width") { prim.data["thermal_spoke_width"] = value.toDouble(); changed = true; }
             else if (name == "Thermal Relief Gap") { prim.data["thermal_relief_gap"] = value.toDouble(); changed = true; }
             else if (name == "Thermal Spoke Count") { prim.data["thermal_spoke_count"] = value.toInt(); changed = true; }
             else if (name == "Thermal Spoke Angle") { prim.data["thermal_spoke_angle_deg"] = value.toDouble(); changed = true; }
             else if (name == "Jumper Group") { prim.data["jumper_group"] = qMax(0, value.toInt()); changed = true; }
             else if (name == "Net Tie Group") { prim.data["net_tie_group"] = qMax(0, value.toInt()); changed = true; }
             else if (name == "Solder Mask Exp") { prim.data["solder_mask_expansion"] = value.toDouble(); changed = true; }
             else if (name == "Paste Mask Exp") { prim.data["paste_mask_expansion"] = value.toDouble(); changed = true; }
             else if (name == "Plated") { prim.data["plated"] = (value.typeId() == QMetaType::Bool ? value.toBool() : value.toString().compare("true", Qt::CaseInsensitive) == 0); changed = true; }
        } else if (prim.type == FootprintPrimitive::Text) {
             if (name == "Text") { prim.data["text"] = value.toString(); changed = true; }
             else if (name == "Height") { prim.data["height"] = value.toDouble(); changed = true; }
             else if (name == "X") { prim.data["x"] = value.toDouble(); changed = true; }
             else if (name == "Y") { prim.data["y"] = value.toDouble(); changed = true; }
             else if (name == "Rotation") { prim.data["rotation"] = value.toDouble(); changed = true; }
        } else if (prim.type == FootprintPrimitive::Line || prim.type == FootprintPrimitive::Dimension) {
             if (name == "X1") { prim.data["x1"] = value.toDouble(); changed = true; }
             else if (name == "Y1") { prim.data["y1"] = value.toDouble(); changed = true; }
             else if (name == "X2") { prim.data["x2"] = value.toDouble(); changed = true; }
             else if (name == "Y2") { prim.data["y2"] = value.toDouble(); changed = true; }
             else if (name == "Width" || name == "Line Width") { prim.data["width"] = value.toDouble(); changed = true; }
        } else if (prim.type == FootprintPrimitive::Rect) {
             if (name == "X") { prim.data["x"] = value.toDouble(); changed = true; }
             else if (name == "Y") { prim.data["y"] = value.toDouble(); changed = true; }
             else if (name == "Width") { prim.data["width"] = value.toDouble(); changed = true; }
             else if (name == "Height") { prim.data["height"] = value.toDouble(); changed = true; }
             else if (name == "Filled") { prim.data["filled"] = value.toBool(); changed = true; }
             else if (name == "Line Width") { prim.data["lineWidth"] = value.toDouble(); changed = true; }
        } else if (prim.type == FootprintPrimitive::Circle) {
             if (name == "Center X") { prim.data["cx"] = value.toDouble(); changed = true; }
             else if (name == "Center Y") { prim.data["cy"] = value.toDouble(); changed = true; }
             else if (name == "Radius") { prim.data["radius"] = value.toDouble(); changed = true; }
             else if (name == "Filled") { prim.data["filled"] = value.toBool(); changed = true; }
             else if (name == "Line Width") { prim.data["lineWidth"] = value.toDouble(); changed = true; }
        } else if (prim.type == FootprintPrimitive::Arc) {
             if (name == "Center X") { prim.data["cx"] = value.toDouble(); changed = true; }
             else if (name == "Center Y") { prim.data["cy"] = value.toDouble(); changed = true; }
             else if (name == "Radius") { prim.data["radius"] = value.toDouble(); changed = true; }
             else if (name == "Start Angle") { prim.data["startAngle"] = value.toDouble(); changed = true; }
             else if (name == "Span Angle") { prim.data["spanAngle"] = value.toDouble(); changed = true; }
             else if (name == "Line Width") { prim.data["width"] = value.toDouble(); changed = true; }
        }
        
        if (changed) {
            m_undoStack->push(new UpdateFootprintCommand(this, oldDef, newDef, "Update Primitive Properties"));
        }
    });
}

void FootprintEditor::updatePropertiesPanel() {
    if (!m_propertyEditor) return;

    m_propertyEditor->beginUpdate();
    const QList<QGraphicsItem*> selected = m_scene ? m_scene->selectedItems() : QList<QGraphicsItem*>();
    if (selected.size() == 1) {
        const int index = m_drawnItems.indexOf(selected.first());
        if (index >= 0 && index < m_footprint.primitives().size()) {
            populatePropertiesFor(index);
            m_propertyEditor->endUpdate();
            return;
        }
    }

    m_propertyEditor->clear();
    m_propertyEditor->addSectionHeader("Footprint Settings");
    m_propertyEditor->addProperty("Footprint Name", m_nameEdit ? m_nameEdit->text() : QString());
    m_propertyEditor->addProperty("Description", m_descriptionEdit ? m_descriptionEdit->text() : QString());
    m_propertyEditor->addProperty("Category", m_categoryCombo ? m_categoryCombo->currentText() : QString(),
                                  "enum|Through-Hole,SMD,Connectors,Discrete,IC");
    m_propertyEditor->addProperty("Classification", m_classificationCombo ? m_classificationCombo->currentText() : QString(),
                                  "enum|Unspecified,SMD,Through-Hole,Virtual");
    m_propertyEditor->addProperty("Keywords", m_keywordsEdit ? m_keywordsEdit->text() : QString());
    m_propertyEditor->addProperty("Exclude From BOM", m_excludeBOMCheck && m_excludeBOMCheck->isChecked());
    m_propertyEditor->addProperty("Exclude From Position Files", m_excludePosCheck && m_excludePosCheck->isChecked());
    m_propertyEditor->addProperty("DNP", m_dnpCheck && m_dnpCheck->isChecked());
    m_propertyEditor->addProperty("Net Tie", m_netTieCheck && m_netTieCheck->isChecked());
    m_propertyEditor->addSectionHeader("Geometry");
    m_propertyEditor->addProperty("Primitive Count", m_footprint.primitives().size());
    m_propertyEditor->addProperty("Bounds Width", m_footprint.boundingRect().width());
    m_propertyEditor->addProperty("Bounds Height", m_footprint.boundingRect().height());
    m_propertyEditor->endUpdate();
}

void FootprintEditor::updatePreview() {
    if (!m_codePreview) return;

    FootprintDefinition previewDef = m_footprint;
    previewDef.setName(m_nameEdit ? m_nameEdit->text().trimmed() : previewDef.name());
    previewDef.setDescription(m_descriptionEdit ? m_descriptionEdit->text().trimmed() : previewDef.description());
    previewDef.setCategory(m_categoryCombo ? m_categoryCombo->currentText().trimmed() : previewDef.category());
    previewDef.setClassification(m_classificationCombo ? m_classificationCombo->currentText().trimmed() : previewDef.classification());
    previewDef.setExcludeFromBOM(m_excludeBOMCheck && m_excludeBOMCheck->isChecked());
    previewDef.setExcludeFromPosFiles(m_excludePosCheck && m_excludePosCheck->isChecked());
    previewDef.setDnp(m_dnpCheck && m_dnpCheck->isChecked());
    previewDef.setIsNetTie(m_netTieCheck && m_netTieCheck->isChecked());

    QStringList keywords;
    if (m_keywordsEdit) {
        for (const QString& token : m_keywordsEdit->text().split(',', Qt::SkipEmptyParts)) {
            const QString trimmed = token.trimmed();
            if (!trimmed.isEmpty()) keywords.append(trimmed);
        }
    }
    previewDef.setKeywords(keywords);
    previewDef.setModels3D(m_models3D);
    if (!m_models3D.isEmpty()) previewDef.setModel3D(m_models3D.first());

    m_codePreview->setPlainText(QJsonDocument(previewDef.toJson()).toJson(QJsonDocument::Indented));
}

void FootprintEditor::drawGrid() {}

void FootprintEditor::updateSceneFromDefinition() {
    clearResizeHandles();
    m_scene->clear();
    m_previewItem = nullptr; 
    m_drawnItems.clear(); 
    
    for (int i = 0; i < m_footprint.primitives().size(); ++i) {
        if (!isLayerVisible(m_footprint.primitives()[i].layer)) {
            m_drawnItems.append(nullptr);
            continue;
        }
        QGraphicsItem* item = buildVisual(m_footprint.primitives()[i], i);
        if (item) {
            m_scene->addItem(item);
        }
        m_drawnItems.append(item);
    }

    updatePropertiesPanel();
    updatePreview();
    updateResizeHandles();
}

QGraphicsItem* FootprintEditor::buildVisual(const FootprintPrimitive& prim, int index) {
    FootprintPrimitiveItem* visual = nullptr;

    switch (prim.type) {
        case FootprintPrimitive::Line:    visual = new FootprintLineItem(prim); break;
        case FootprintPrimitive::Rect:    visual = new FootprintRectItem(prim); break;
        case FootprintPrimitive::Circle:  visual = new FootprintCircleItem(prim); break;
        case FootprintPrimitive::Arc:     visual = new FootprintArcItem(prim); break;
        case FootprintPrimitive::Pad:     visual = new FootprintPadItem(prim); break;
        case FootprintPrimitive::Text:    visual = new FootprintTextItem(prim); break;
        case FootprintPrimitive::Polygon: visual = new FootprintPolygonItem(prim); break;
        default: return nullptr;
    }

    if (visual) {
        visual->setPrimitiveIndex(index);
        qreal z = 0.0;
        switch (prim.layer) {
            case FootprintPrimitive::Bottom_Courtyard:   z = 1.0; break;
            case FootprintPrimitive::Bottom_Fabrication: z = 2.0; break;
            case FootprintPrimitive::Bottom_Adhesive:    z = 3.0; break;
            case FootprintPrimitive::Bottom_SolderPaste: z = 4.0; break;
            case FootprintPrimitive::Bottom_SolderMask:  z = 5.0; break;
            case FootprintPrimitive::Bottom_Copper:      z = 6.0; break;
            case FootprintPrimitive::Bottom_Silkscreen:  z = 7.0; break;
            case FootprintPrimitive::Inner_Copper_4:     z = 10.0; break;
            case FootprintPrimitive::Inner_Copper_3:     z = 11.0; break;
            case FootprintPrimitive::Inner_Copper_2:     z = 12.0; break;
            case FootprintPrimitive::Inner_Copper_1:     z = 13.0; break;
            case FootprintPrimitive::Top_Copper:         z = 20.0; break;
            case FootprintPrimitive::Top_SolderMask:     z = 21.0; break;
            case FootprintPrimitive::Top_SolderPaste:    z = 22.0; break;
            case FootprintPrimitive::Top_Adhesive:       z = 23.0; break;
            case FootprintPrimitive::Top_Silkscreen:     z = 24.0; break;
            case FootprintPrimitive::Top_Fabrication:    z = 25.0; break;
            case FootprintPrimitive::Top_Courtyard:      z = 26.0; break;
        }
        if (prim.type == FootprintPrimitive::Pad) z += 0.5;
        else if (prim.type == FootprintPrimitive::Text) z += 0.8;
        visual->setZValue(z);
    }
    return visual;
}

bool FootprintEditor::isLayerVisible(FootprintPrimitive::Layer layer) const {
    return m_visibleLayers.isEmpty() || m_visibleLayers.contains(int(layer));
}

void FootprintEditor::setLayerVisibility(FootprintPrimitive::Layer layer, bool visible) {
    if (visible) {
        m_visibleLayers.insert(int(layer));
    } else {
        m_visibleLayers.remove(int(layer));
    }
    updateSceneFromDefinition();
    refreshLayerChipStates();
}

void FootprintEditor::isolateLayer(FootprintPrimitive::Layer layer) {
    m_activeLayer = layer;
    if (m_layerCombo) {
        const int idx = m_layerCombo->findData(layer);
        if (idx >= 0) m_layerCombo->setCurrentIndex(idx);
    }
    refreshLayerChipStates();
}

void FootprintEditor::restoreAllLayerVisibility() {
    for (int layer = int(FootprintPrimitive::Top_Silkscreen); layer <= int(FootprintPrimitive::Inner_Copper_4); ++layer) {
        m_visibleLayers.insert(layer);
    }
    updateSceneFromDefinition();
    refreshLayerChipStates();
}

void FootprintEditor::refreshLayerChipStates() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEng = theme && theme->type() == PCBTheme::Engineering;
    const QString inactiveBg = isLight ? "#f1f5f9" : (isEng ? "#0f1a2e" : "#1f2430");
    const QString inactiveFg = isLight ? "#334155" : "#cbd5e1";

    for (auto it = m_layerChipButtons.begin(); it != m_layerChipButtons.end(); ++it) {
        if (!it.value()) continue;
        const FootprintPrimitive::Layer layer = static_cast<FootprintPrimitive::Layer>(it.key());
        const QColor rawColor = footprintLayerColor(layer);
        const QColor borderColor = (isLight && rawColor.lightness() > 200) ? QColor("#64748b") : rawColor;
        const QColor activeBg = (isLight && rawColor.lightness() > 200) ? QColor("#0f172a") : rawColor;
        const QString activeFg = (activeBg.lightness() > 145) ? "#0f172a" : "#ffffff";
        const bool active = (m_activeLayer == layer);
        it.value()->setChecked(active);
        it.value()->setStyleSheet(QString(
            "QToolButton { border: 1px solid %1; border-radius: 10px; padding: 3px 10px; background-color: %2; color: %3; font-size: 11px; font-weight: %4; }"
            "QToolButton:hover { border-color: %5; }")
            .arg(active ? borderColor.name() : borderColor.darker(isLight ? 110 : 140).name())
            .arg(active ? activeBg.name() : inactiveBg)
            .arg(active ? activeFg : inactiveFg)
            .arg(active ? "700" : "600")
            .arg(borderColor.name()));
        it.value()->setToolTip(QString("%1\nClick: make active layer").arg(footprintLayerName(layer)));
    }
    updateCanvasHudInfo();
}

void FootprintEditor::setFootprintDefinition(const FootprintDefinition& def) {
    m_footprint = def;
    const QSignalBlocker nameBlocker(m_nameEdit);
    const QSignalBlocker descriptionBlocker(m_descriptionEdit);
    const QSignalBlocker categoryBlocker(m_categoryCombo);
    const QSignalBlocker classificationBlocker(m_classificationCombo);
    const QSignalBlocker keywordsBlocker(m_keywordsEdit);
    const QSignalBlocker bomBlocker(m_excludeBOMCheck);
    const QSignalBlocker posBlocker(m_excludePosCheck);
    const QSignalBlocker dnpBlocker(m_dnpCheck);
    const QSignalBlocker netTieBlocker(m_netTieCheck);

    // update fields
    m_nameEdit->setText(def.name());
    m_descriptionEdit->setText(def.description());
    m_categoryCombo->setCurrentText(def.category());
    m_classificationCombo->setCurrentText(def.classification());
    m_keywordsEdit->setText(def.keywords().join(", "));
    m_excludeBOMCheck->setChecked(def.excludeFromBOM());
    m_excludePosCheck->setChecked(def.excludeFromPosFiles());
    m_dnpCheck->setChecked(def.dnp());
    m_netTieCheck->setChecked(def.isNetTie());
    
    // 3D Models
    m_models3D = def.models3D();
    if (m_models3D.isEmpty()) {
        m_models3D.append(def.model3D());
    }
    if (m_models3D.isEmpty()) {
        Footprint3DModel model;
        model.scale = QVector3D(1.0f, 1.0f, 1.0f);
        m_models3D.append(model);
    }
    if (m_model3DPanel) {
        m_model3DPanel->updatePanelFromModels();
    }
    
    updateSceneFromDefinition();
    updatePreview();
}


bool FootprintEditor::eventFilter(QObject* watched, QEvent* event) {
    if (m_view && watched == m_view->viewport() &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        repositionCanvasHud();
    }
    return QDialog::eventFilter(watched, event);
}

void FootprintEditor::setupCanvasHud() {
    if (!m_view || !m_view->viewport()) return;
    m_view->viewport()->installEventFilter(this);

    // Top-left floating telemetry HUD
    m_canvasHudTop = new QFrame(m_view->viewport());
    m_canvasHudTop->setObjectName("canvasHudTop");
    auto* topLay = new QHBoxLayout(m_canvasHudTop);
    topLay->setContentsMargins(10, 5, 10, 5);
    topLay->setSpacing(8);

    m_hudFpTitle = new QLabel("Footprint", m_canvasHudTop);
    m_hudFpTitle->setObjectName("hudFpTitle");
    m_hudFpMeta = new QLabel("•  0 pads  •  Grid 1.27 mm", m_canvasHudTop);
    m_hudFpMeta->setObjectName("hudFpMeta");
    m_hudLayerBadge = new QLabel("Top Silk", m_canvasHudTop);
    m_hudLayerBadge->setObjectName("hudLayerBadge");

    topLay->addWidget(m_hudFpTitle);
    topLay->addWidget(m_hudFpMeta);
    topLay->addWidget(m_hudLayerBadge);
    m_canvasHudTop->adjustSize();
    m_canvasHudTop->show();

    // Bottom-right floating viewport controls
    m_canvasHudBottom = new QFrame(m_view->viewport());
    m_canvasHudBottom->setObjectName("canvasHudBottom");
    auto* botLay = new QHBoxLayout(m_canvasHudBottom);
    botLay->setContentsMargins(6, 4, 6, 4);
    botLay->setSpacing(2);

    auto makeBotBtn = [&](const QString& text, const QString& tip, auto slot, const QString& objName = QString()) {
        auto* btn = new QPushButton(text, m_canvasHudBottom);
        if (!objName.isEmpty()) btn->setObjectName(objName);
        btn->setToolTip(tip);
        btn->setCursor(Qt::PointingHandCursor);
        connect(btn, &QPushButton::clicked, this, slot);
        botLay->addWidget(btn);
        return btn;
    };

    makeBotBtn("-", "Zoom Out", &FootprintEditor::onZoomOut);
    m_hudZoomBtn = makeBotBtn("100%", "Zoom Level — Click to Fit Footprint", &FootprintEditor::onZoomFit, "hudZoomBtn");
    makeBotBtn("+", "Zoom In", &FootprintEditor::onZoomIn);
    makeBotBtn("DRC", "Run Footprint Rule Check (DRC)", &FootprintEditor::onRunDRC);
    makeBotBtn("3D", "Open 3D Footprint Preview", &FootprintEditor::onOpen3DPreview, "hudPrimaryBtn");

    m_canvasHudBottom->adjustSize();
    m_canvasHudBottom->show();

    // Bottom-left floating Align & Distribute HUD strip
    m_canvasHudAlign = new QFrame(m_view->viewport());
    m_canvasHudAlign->setObjectName("canvasHudAlign");
    auto* alignLay = new QHBoxLayout(m_canvasHudAlign);
    alignLay->setContentsMargins(7, 4, 7, 4);
    alignLay->setSpacing(2);

    m_hudSelBadge = new QLabel("Align", m_canvasHudAlign);
    m_hudSelBadge->setObjectName("hudSelBadge");
    m_hudSelBadge->setProperty("active", false);
    alignLay->addWidget(m_hudSelBadge);

    auto makeAlignBtn = [&](const QString& iconPath, const QString& tip, auto slot) -> QToolButton* {
        auto* btn = new QToolButton(m_canvasHudAlign);
        btn->setIcon(getThemeIcon(iconPath));
        btn->setIconSize(QSize(18, 18));
        btn->setFixedSize(26, 26);
        btn->setToolTip(tip);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setAutoRaise(true);
        btn->setEnabled(false);
        connect(btn, &QToolButton::clicked, this, slot);
        alignLay->addWidget(btn);
        return btn;
    };

    m_hudAlignLeftBtn   = makeAlignBtn(":/icons/tool_align_left.svg",   "Align Left (2+ items)",   &FootprintEditor::onAlignLeft);
    m_hudAlignRightBtn  = makeAlignBtn(":/icons/tool_align_right.svg",  "Align Right (2+ items)",  &FootprintEditor::onAlignRight);
    m_hudAlignTopBtn    = makeAlignBtn(":/icons/tool_align_top.svg",    "Align Top (2+ items)",    &FootprintEditor::onAlignTop);
    m_hudAlignBottomBtn = makeAlignBtn(":/icons/tool_align_bottom.svg", "Align Bottom (2+ items)", &FootprintEditor::onAlignBottom);

    auto* alignDiv = new QFrame(m_canvasHudAlign);
    alignDiv->setObjectName("hudAlignDivider");
    alignDiv->setFixedSize(1, 16);
    alignLay->addWidget(alignDiv);

    m_hudDistributeHBtn = makeAlignBtn(":/icons/tool_distribute_h.svg", "Distribute Horizontally (3+ items)", &FootprintEditor::onDistributeH);
    m_hudDistributeVBtn = makeAlignBtn(":/icons/tool_distribute_v.svg", "Distribute Vertically (3+ items)",   &FootprintEditor::onDistributeV);

    m_canvasHudAlign->adjustSize();
    m_canvasHudAlign->show();

    auto attachShadow = [](QWidget* w) {
        auto* fx = new QGraphicsDropShadowEffect(w);
        fx->setBlurRadius(14);
        fx->setOffset(0, 3);
        fx->setColor(QColor(0, 0, 0, 68));
        w->setGraphicsEffect(fx);
    };
    attachShadow(m_canvasHudTop);
    attachShadow(m_canvasHudBottom);
    attachShadow(m_canvasHudAlign);

    updateCanvasHudInfo();
    updateAlignHudState();
    updateZoomHud(m_view->zoomPercent());
    repositionCanvasHud();
}

void FootprintEditor::setConsoleExpanded(bool expanded) {
    if (m_bottomTabWidget) m_bottomTabWidget->setVisible(expanded);
    if (m_consoleToggleBtn) {
        const QSignalBlocker b(m_consoleToggleBtn);
        m_consoleToggleBtn->setChecked(expanded);
        m_consoleToggleBtn->setText(expanded ? "Console (JSON / DRC) ▾" : "Console (JSON / DRC) ▴");
    }
    if (m_bottomToggleAction) {
        const QSignalBlocker b(m_bottomToggleAction);
        m_bottomToggleAction->setChecked(expanded);
    }
}

void FootprintEditor::updateZoomHud(double percent) {
    if (!m_hudZoomBtn) return;
    const int rounded = qMax(1, qRound(percent));
    m_hudZoomBtn->setText(QString("%1%").arg(rounded));
    repositionCanvasHud();
}

void FootprintEditor::repositionCanvasHud() {
    if (!m_view || !m_view->viewport()) return;
    const QSize vp = m_view->viewport()->size();
    if (m_canvasHudTop) {
        m_canvasHudTop->adjustSize();
        m_canvasHudTop->move(38, 30);
        m_canvasHudTop->raise();
    }
    if (m_canvasHudBottom) {
        m_canvasHudBottom->adjustSize();
        m_canvasHudBottom->move(qMax(38, vp.width() - m_canvasHudBottom->width() - 12),
                                qMax(30, vp.height() - m_canvasHudBottom->height() - 12));
        m_canvasHudBottom->raise();
    }
    if (m_canvasHudAlign) {
        m_canvasHudAlign->adjustSize();
        m_canvasHudAlign->move(38, qMax(30, vp.height() - m_canvasHudAlign->height() - 12));
        m_canvasHudAlign->raise();
    }
}

void FootprintEditor::updateCanvasHudInfo() {
    if (!m_canvasHudTop) return;
    const QString fpName = (m_nameEdit && !m_nameEdit->text().trimmed().isEmpty())
                               ? m_nameEdit->text().trimmed()
                               : (!m_footprint.name().isEmpty() ? m_footprint.name() : QStringLiteral("Untitled Footprint"));
    int padCount = 0;
    for (const auto& prim : m_footprint.primitives()) {
        if (prim.type == FootprintPrimitive::Pad) ++padCount;
    }
    const QString gridStr = m_gridCombo ? m_gridCombo->currentText().section(' ', 0, 1) : QStringLiteral("1.27 mm");
    if (m_hudFpTitle) m_hudFpTitle->setText(fpName);
    if (m_hudFpMeta) m_hudFpMeta->setText(QString("•  %1 pad%2  •  Grid %3").arg(padCount).arg(padCount == 1 ? "" : "s", gridStr));
    if (m_hudLayerBadge) m_hudLayerBadge->setText(footprintLayerName(m_activeLayer));
    repositionCanvasHud();
}

void FootprintEditor::updateAlignHudState() {
    if (!m_canvasHudAlign) return;
    const int count = m_scene ? m_scene->selectedItems().size() : 0;
    const bool canAlign = count >= 2;
    const bool canDist  = count >= 3;

    if (m_hudSelBadge) {
        m_hudSelBadge->setText(count > 0 ? QString("%1 sel").arg(count) : QStringLiteral("Align"));
        if (m_hudSelBadge->property("active").toBool() != canAlign) {
            m_hudSelBadge->setProperty("active", canAlign);
            m_hudSelBadge->style()->unpolish(m_hudSelBadge);
            m_hudSelBadge->style()->polish(m_hudSelBadge);
        }
    }
    if (m_hudAlignLeftBtn)   m_hudAlignLeftBtn->setEnabled(canAlign);
    if (m_hudAlignRightBtn)  m_hudAlignRightBtn->setEnabled(canAlign);
    if (m_hudAlignTopBtn)    m_hudAlignTopBtn->setEnabled(canAlign);
    if (m_hudAlignBottomBtn) m_hudAlignBottomBtn->setEnabled(canAlign);
    if (m_hudDistributeHBtn) m_hudDistributeHBtn->setEnabled(canDist);
    if (m_hudDistributeVBtn) m_hudDistributeVBtn->setEnabled(canDist);
    repositionCanvasHud();
}

void FootprintEditor::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEng = theme && theme->type() == PCBTheme::Engineering;

    const QString winBg     = isLight ? "#f8fafc" : (isEng ? "#080f1d" : "#14161b");
    const QString panelBg   = isLight ? "#ffffff" : (isEng ? "#0b1220" : "#16181d");
    const QString cardBg    = isLight ? "#f1f5f9" : (isEng ? "#0f1a2e" : "#1c1f26");
    const QString inputBg   = isLight ? "#ffffff" : (isEng ? "#070d19" : "#111318");
    const QString hoverBg   = isLight ? "#e2e8f0" : (isEng ? "#172554" : "#252a36");
    const QString border    = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString fg        = isLight ? "#0f172a" : "#e2e8f0";
    const QString muted     = isLight ? "#475569" : "#94a3b8";
    const QString accent    = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString selBg     = isLight ? "#dbeafe" : (isEng ? "#0e7490" : "#2563eb");
    const QString selFg     = isLight ? "#0f172a" : "#ffffff";

    QPalette pal = palette();
    pal.setColor(QPalette::Window, QColor(winBg));
    pal.setColor(QPalette::WindowText, QColor(fg));
    pal.setColor(QPalette::ButtonText, QColor(fg));
    pal.setColor(QPalette::Base, QColor(inputBg));
    pal.setColor(QPalette::Text, QColor(fg));
    pal.setColor(QPalette::PlaceholderText, QColor(muted));
    pal.setColor(QPalette::Highlight, QColor(accent));
    pal.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    setPalette(pal);

    QString rootCss = QStringLiteral(
        "QDialog { background-color: @winBg; color: @fg; font-family: 'Inter', 'Segoe UI', sans-serif; }"
        "QGroupBox { border: 1px solid @border; border-radius: 6px; margin-top: 14px; padding-top: 14px; color: @fg; font-size: 12px; font-weight: 600; background-color: @panelBg; }"
        "QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 10px; padding: 0 6px; color: @accent; }"
        "QLineEdit, QComboBox, QListWidget, QTextEdit, QSpinBox, QDoubleSpinBox { background-color: @inputBg; border: 1px solid @border; border-radius: 5px; padding: 4px 8px; color: @fg; selection-background-color: @accent; selection-color: #ffffff; font-size: 12px; }"
        "QTreeWidget { background-color: transparent; border: none; padding: 2px; color: @fg; font-size: 12px; }"
        "QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border: 1px solid @accent; }"
        "QComboBox::drop-down { border: none; width: 20px; background: transparent; }"
        "QComboBox::down-arrow { image: url(@arrowIcon); width: 10px; height: 10px; }"
        "QComboBox QAbstractItemView { background-color: @inputBg; color: @fg; border: 1px solid @border; selection-background-color: @accent; selection-color: #ffffff; }"
        "QTreeWidget::item { padding: 3px 4px; border-radius: 4px; }"
        "QTreeWidget::item:hover { background-color: @hoverBg; }"
        "QTreeWidget::item:selected { background-color: @selBg; color: @selFg; }"
        "QPushButton { background-color: @cardBg; border: 1px solid @border; border-radius: 6px; padding: 6px 12px; color: @fg; font-weight: 600; font-size: 12px; }"
        "QPushButton:hover { background-color: @hoverBg; border-color: @accent; }"
        "QPushButton:pressed { background-color: @accent; color: #ffffff; }"
        "QPushButton#fpPrimaryBtn { background-color: @accent; color: #ffffff; border-color: @accent; }"
        "QPushButton#fpPrimaryBtn:hover { opacity: 0.92; }"
        "QToolBar { background-color: @panelBg; border-bottom: 1px solid @border; padding: 5px 8px; spacing: 4px; }"
        "QToolBar#LeftToolBar { background-color: @panelBg; border-bottom: none; border-right: 1px solid @border; padding: 5px 4px; spacing: 3px; }"
        "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 6px; padding: 4px; color: @fg; }"
        "QToolButton:hover { border-color: @border; background-color: @hoverBg; }"
        "QToolButton:checked { background-color: @selBg; border-color: @accent; color: @selFg; }"
        "QLabel { color: @fg; font-size: 12px; background: transparent; }"
        "QCheckBox { color: @fg; spacing: 6px; }"
        "QScrollBar:vertical { background: @panelBg; width: 8px; margin: 0; }"
        "QScrollBar::handle:vertical { background: @border; border-radius: 4px; min-height: 24px; }"
        "QScrollBar::handle:vertical:hover { background: @accent; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }"
        "QScrollBar:horizontal { background: @panelBg; height: 8px; margin: 0; }"
        "QScrollBar::handle:horizontal { background: @border; border-radius: 4px; min-width: 24px; }"
        "QScrollBar::handle:horizontal:hover { background: @accent; }"
        "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; }"
        "QScrollArea { border: none; background-color: @panelBg; }"
    );
    const QString arrowIcon = isLight ? ":/icons/arrow_down_dark.svg" : ":/icons/arrow_down.svg";
    rootCss.replace("@winBg", winBg).replace("@panelBg", panelBg).replace("@cardBg", cardBg)
           .replace("@inputBg", inputBg).replace("@hoverBg", hoverBg).replace("@border", border)
           .replace("@fg", fg).replace("@muted", muted).replace("@accent", accent)
           .replace("@selBg", selBg).replace("@selFg", selFg).replace("@arrowIcon", arrowIcon);
    setStyleSheet(rootCss);

    if (m_toolbar) {
        QString topTbCss = QStringLiteral(
            "QToolBar#TopToolbar { background-color: @panelBg; border: none; border-bottom: 1px solid @border; border-radius: 0px; margin: 0px; padding: 3px 6px; spacing: 1px; }"
            "QToolBar#TopToolbar::separator { background-color: @border; width: 1px; margin: 5px 3px; }"
            "QToolBar#TopToolbar QToolButton { border-radius: 6px; padding: 3px; margin: 0px; background: transparent; border: 1px solid transparent; }"
            "QToolBar#TopToolbar QToolButton:hover { background-color: @hoverBg; border-color: @border; }"
            "QToolBar#TopToolbar QToolButton:checked { background-color: @selBg; border-color: @accent; }"
        );
        topTbCss.replace("@panelBg", panelBg).replace("@border", border)
                .replace("@hoverBg", hoverBg).replace("@selBg", selBg).replace("@accent", accent);
        m_toolbar->setStyleSheet(topTbCss);
    }

    const QString metaCss = QString("QLabel#tbMetaLabel { background: transparent; color: %1; font-size: 11px; font-weight: 600; padding: 0 4px 0 6px; }").arg(muted);
    for (auto* lbl : findChildren<QLabel*>("tbMetaLabel")) {
        lbl->setStyleSheet(metaCss);
        QPalette lp = lbl->palette();
        lp.setColor(QPalette::WindowText, QColor(muted));
        lp.setColor(QPalette::ButtonText, QColor(muted));
        lbl->setPalette(lp);
    }

    if (m_topSeparator) m_topSeparator->setStyleSheet(QString("background-color: %1; border: none;").arg(border));
    if (m_layerChipsBar) m_layerChipsBar->setStyleSheet(QString("background-color: %1; border-bottom: 1px solid %2;").arg(panelBg, border));
    if (m_chipHintLabel) m_chipHintLabel->setStyleSheet(QString("color: %1; font-size: 11px; background: transparent;").arg(muted));
    if (m_sideWidget) m_sideWidget->setStyleSheet(QString("#SidePanel { background-color: %1; border-left: 1px solid %2; }").arg(panelBg, border));
    if (m_statusBarFrame) {
        QString sbCss = QStringLiteral(
            "QFrame#fpStatusBar { background-color: @winBg; border-top: 1px solid @border; }"
            "QLabel#fpStatusLabel { background: transparent; color: @muted; font-size: 11px; font-weight: 600; font-family: 'JetBrains Mono', 'Monospace'; }"
            "QPushButton#fpConsoleToggleBtn { background-color: @cardBg; color: @fg; border: 1px solid @border; border-radius: 4px; padding: 2px 10px; font-size: 10px; font-weight: 700; min-height: 18px; }"
            "QPushButton#fpConsoleToggleBtn:hover { border-color: @accent; color: @accent; }"
            "QPushButton#fpConsoleToggleBtn:checked { background-color: @selBg; color: @selFg; border-color: @accent; }"
        );
        sbCss.replace("@winBg", winBg).replace("@border", border).replace("@muted", muted)
             .replace("@cardBg", cardBg).replace("@fg", fg).replace("@accent", accent)
             .replace("@selBg", selBg).replace("@selFg", selFg);
        m_statusBarFrame->setStyleSheet(sbCss);
    }

    if (m_leftTabWidget) {
        QString ltCss = QStringLiteral(
            "QTabWidget::pane { border-right: 1px solid @border; background-color: @panelBg; }"
            "QTabBar::tab { background-color: @cardBg; color: @muted; padding: 7px 14px; font-weight: 700; font-size: 11px; border: none; border-bottom: 2px solid transparent; }"
            "QTabBar::tab:selected { background-color: @panelBg; color: @accent; border-bottom: 2px solid @accent; }"
            "QTabBar::tab:hover:!selected { background-color: @hoverBg; color: @fg; }"
        );
        ltCss.replace("@border", border).replace("@panelBg", panelBg).replace("@cardBg", cardBg)
             .replace("@muted", muted).replace("@accent", accent).replace("@hoverBg", hoverBg).replace("@fg", fg);
        m_leftTabWidget->setStyleSheet(ltCss);
    }

    if (m_rightTabWidget) {
        QString rtCss = QStringLiteral(
            "QTabWidget::pane { border: none; background-color: transparent; }"
            "QTabBar::tab { background-color: @cardBg; color: @muted; padding: 6px 12px; font-weight: 700; font-size: 11px; border: none; border-bottom: 2px solid transparent; }"
            "QTabBar::tab:selected { background-color: @panelBg; color: @accent; border-bottom: 2px solid @accent; }"
            "QTabBar::tab:hover:!selected { background-color: @hoverBg; color: @fg; }"
        );
        rtCss.replace("@panelBg", panelBg).replace("@cardBg", cardBg)
             .replace("@muted", muted).replace("@accent", accent).replace("@hoverBg", hoverBg).replace("@fg", fg);
        m_rightTabWidget->setStyleSheet(rtCss);
    }

    if (m_bottomTabWidget) {
        QString btCss = QStringLiteral(
            "QTabWidget::pane { border-top: 1px solid @border; background-color: @inputBg; }"
            "QTabBar::tab { background-color: @cardBg; color: @muted; padding: 6px 14px; font-weight: 700; font-size: 11px; border: none; border-bottom: 2px solid transparent; }"
            "QTabBar::tab:selected { background-color: @inputBg; color: @accent; border-bottom: 2px solid @accent; }"
            "QTabBar::tab:hover:!selected { background-color: @hoverBg; color: @fg; }"
        );
        btCss.replace("@border", border).replace("@inputBg", inputBg).replace("@cardBg", cardBg)
             .replace("@muted", muted).replace("@accent", accent).replace("@hoverBg", hoverBg).replace("@fg", fg);
        m_bottomTabWidget->setStyleSheet(btCss);
    }

    // Refresh all 2x DPR duotone icons
    for (const auto& pair : m_themedActions) {
        if (pair.first) pair.first->setIcon(getThemeIcon(pair.second));
    }
    for (const auto& pair : m_panelToggleActions) {
        if (pair.first) pair.first->setIcon(makeStudioPanelIcon(pair.second));
    }
    if (m_alignMenuBtn) m_alignMenuBtn->setIcon(getThemeIcon(":/icons/tool_align_left.svg"));

    // Refresh Library Browser placeholder palette
    if (m_libraryBrowserPanel) {
        for (auto* le : m_libraryBrowserPanel->findChildren<QLineEdit*>()) {
            QPalette lp = le->palette();
            lp.setColor(QPalette::PlaceholderText, QColor(muted));
            lp.setColor(QPalette::Text, QColor(fg));
            le->setPalette(lp);
        }
    }

    if (m_propertyEditor) m_propertyEditor->applyTheme();
    refreshLayerChipStates();

    // Theme floating canvas HUDs
    if (m_canvasHudTop && m_canvasHudBottom) {
        const QString hudBg = isLight ? "rgba(255, 255, 255, 232)" : (isEng ? "rgba(11, 18, 32, 224)" : "rgba(22, 24, 29, 224)");
        const QString hudHover = isLight ? "#e2e8f0" : (isEng ? "#1e3a5f" : "#323a4c");
        const QString badgeBg = isEng ? "rgba(6,182,212,0.18)" : (isLight ? "rgba(37,99,235,0.12)" : "rgba(59,130,246,0.20)");

        QString topCss = QStringLiteral(
            "QFrame#canvasHudTop { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
            "QLabel#hudFpTitle { background: transparent; color: @fg; font-size: 11px; font-weight: 700; }"
            "QLabel#hudFpMeta { background: transparent; color: @muted; font-size: 10px; font-weight: 600; }"
            "QLabel#hudLayerBadge { background-color: @badgeBg; color: @accent; border: 1px solid @accent; border-radius: 6px; padding: 1px 6px; font-size: 10px; font-weight: 700; }"
        );
        topCss.replace("@hudBg", hudBg).replace("@border", border).replace("@fg", fg)
              .replace("@muted", muted).replace("@badgeBg", badgeBg).replace("@accent", accent);
        m_canvasHudTop->setStyleSheet(topCss);

        QString botCss = QStringLiteral(
            "QFrame#canvasHudBottom { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
            "QPushButton { background: transparent; color: @fg; border: none; border-radius: 5px; padding: 3px 8px; font-size: 11px; font-weight: 600; min-height: 20px; }"
            "QPushButton#hudZoomBtn { font-family: 'JetBrains Mono', 'Monospace'; font-size: 11px; font-weight: 700; min-width: 44px; padding: 3px 6px; }"
            "QPushButton:hover { background-color: @hudHover; color: @accent; }"
            "QPushButton#hudPrimaryBtn { background-color: @accent; color: #ffffff; border-radius: 5px; padding: 3px 9px; font-weight: 700; }"
        );
        botCss.replace("@hudBg", hudBg).replace("@border", border).replace("@fg", fg)
              .replace("@hudHover", hudHover).replace("@accent", accent);
        m_canvasHudBottom->setStyleSheet(botCss);

        if (m_canvasHudAlign) {
            QString alignCss = QStringLiteral(
                "QFrame#canvasHudAlign { background-color: @hudBg; border: 1px solid @border; border-radius: 8px; }"
                "QLabel#hudSelBadge { background: transparent; color: @muted; font-size: 10px; font-weight: 700; padding: 2px 6px; border-radius: 5px; }"
                "QLabel#hudSelBadge[active=\"true\"] { background-color: @badgeBg; color: @accent; }"
                "QFrame#hudAlignDivider { background-color: @border; border: none; margin: 0 3px; }"
                "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 5px; padding: 2px; }"
                "QToolButton:hover:enabled { background-color: @hudHover; border-color: @accent; }"
                "QToolButton:pressed:enabled { background-color: @badgeBg; }"
                "QToolButton:disabled { background: transparent; border-color: transparent; }"
            );
            alignCss.replace("@hudBg", hudBg).replace("@border", border).replace("@muted", muted)
                    .replace("@badgeBg", badgeBg).replace("@accent", accent).replace("@hudHover", hudHover);
            m_canvasHudAlign->setStyleSheet(alignCss);
            if (m_hudAlignLeftBtn)   m_hudAlignLeftBtn->setIcon(getThemeIcon(":/icons/tool_align_left.svg"));
            if (m_hudAlignRightBtn)  m_hudAlignRightBtn->setIcon(getThemeIcon(":/icons/tool_align_right.svg"));
            if (m_hudAlignTopBtn)    m_hudAlignTopBtn->setIcon(getThemeIcon(":/icons/tool_align_top.svg"));
            if (m_hudAlignBottomBtn) m_hudAlignBottomBtn->setIcon(getThemeIcon(":/icons/tool_align_bottom.svg"));
            if (m_hudDistributeHBtn) m_hudDistributeHBtn->setIcon(getThemeIcon(":/icons/tool_distribute_h.svg"));
            if (m_hudDistributeVBtn) m_hudDistributeVBtn->setIcon(getThemeIcon(":/icons/tool_distribute_v.svg"));
        }
        const QColor shadowColor = isLight ? QColor(15, 23, 42, 34) : QColor(0, 0, 0, 88);
        for (QWidget* hud : {static_cast<QWidget*>(m_canvasHudTop), static_cast<QWidget*>(m_canvasHudBottom), static_cast<QWidget*>(m_canvasHudAlign)}) {
            if (hud) {
                if (auto* fx = qobject_cast<QGraphicsDropShadowEffect*>(hud->graphicsEffect())) {
                    fx->setColor(shadowColor);
                }
            }
        }
        updateCanvasHudInfo();
        updateAlignHudState();
    }

    if (m_view) m_view->viewport()->update();
}
