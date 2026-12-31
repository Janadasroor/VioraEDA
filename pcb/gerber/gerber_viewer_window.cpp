/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "gerber_viewer_window.h"
#include "theme_manager.h"
#include "../dialogs/pcb_dialog_style.h"
#include "gerber_parser.h"
#include "config_manager.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QToolBar>
#include <QFileDialog>
#include <QFileInfo>
#include <QColorDialog>
#include <QDockWidget>
#include <QLabel>
#include <QStatusBar>

namespace {
QColor gerberLayerColor(const QString& fileName) {
    const QString name = fileName.toLower();
    if (name.contains("drill") || name.endsWith(".drl")) {
        return QColor(35, 35, 35);
    }
    if (name.contains("edge") || name.contains("outline") || name.endsWith(".gko")) {
        return QColor(255, 208, 92);
    }
    if (name.endsWith(".gm1") || name.contains("mech.1") || name.contains("mech_1")) {
        return QColor(34, 211, 238);
    }
    if (name.endsWith(".gm2") || name.contains("mech.2") || name.contains("mech_2")) {
        return QColor(192, 132, 252);
    }
    if (name.endsWith(".gm3") || name.contains("mech.3") || name.contains("mech_3")) {
        return QColor(251, 191, 36);
    }
    if (name.endsWith(".gm4") || name.contains("mech.4") || name.contains("mech_4") || name.contains("mech")) {
        return QColor(244, 114, 182);
    }
    if (name.endsWith(".gtl") || (name.contains("top") && name.contains("copper"))) {
        return QColor(232, 119, 34);
    }
    if (name.endsWith(".gbl") || (name.contains("bottom") && name.contains("copper"))) {
        return QColor(59, 130, 246);
    }
    if (name.endsWith(".gts") || (name.contains("top") && name.contains("mask"))) {
        return QColor(35, 111, 62, 150);
    }
    if (name.endsWith(".gbs") || (name.contains("bottom") && name.contains("mask"))) {
        return QColor(27, 83, 49, 150);
    }
    if (name.endsWith(".gto") || name.endsWith(".gbo") || name.contains("silk") || name.contains("legend")) {
        return QColor(238, 238, 232);
    }
    if (name.contains("paste")) {
        return QColor(180, 180, 180, 180);
    }
    if (name.contains("courtyard")) {
        return QColor(125, 180, 255);
    }
    if (name.contains("fabrication")) {
        return QColor(150, 150, 180);
    }
    return QColor("#ffffff");
}
}

GerberViewerWindow::GerberViewerWindow(QWidget* parent)
    : QMainWindow(parent),
      m_backgroundColor(ConfigManager::instance().toolProperty("gerber_viewer", "background_color", QColor(Qt::black)).value<QColor>()) {
    setObjectName("GerberViewerWindow");
    setWindowTitle("Viora EDA - Gerber Viewer");
    resize(1100, 750);
    setupUI();
    applyTheme();
    ThemeManager::instance().registerThemeCallback(this, [this]() { applyTheme(); });
}

GerberViewerWindow::~GerberViewerWindow() {
    ThemeManager::instance().unregisterThemeCallback(this);
    qDeleteAll(m_loadedLayers);
}

void GerberViewerWindow::setupUI() {
    // Toolbar
    QToolBar* toolbar = addToolBar("Files");
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setIconSize(QSize(16, 16));
    
    QAction* openAct = toolbar->addAction("Open Gerber Files...");
    openAct->setProperty("themeIconPath", QStringLiteral(":/icons/folder_closed.svg"));
    connect(openAct, &QAction::triggered, this, &GerberViewerWindow::onOpenFiles);

    QAction* backgroundAct = toolbar->addAction("Background...");
    connect(backgroundAct, &QAction::triggered, this, &GerberViewerWindow::onSelectBackgroundColor);
    
    toolbar->addSeparator();

    QAction* wireframeAct = toolbar->addAction("Wireframe");
    wireframeAct->setCheckable(true);
    connect(wireframeAct, &QAction::toggled, this, [this](bool on) { if (m_view) m_view->setWireframeMode(on); });

    QAction* dcodeAct = toolbar->addAction("D-Codes");
    dcodeAct->setCheckable(true);
    connect(dcodeAct, &QAction::toggled, this, [this](bool on) { if (m_view) m_view->setShowDCodes(on); });

    QAction* measureAct = toolbar->addAction("Measure (M)");
    measureAct->setProperty("themeIconPath", QStringLiteral(":/icons/tool_measure.svg"));
    measureAct->setCheckable(true);
    connect(measureAct, &QAction::toggled, this, [this](bool on) { if (m_view) m_view->setMeasureMode(on); });

    QAction* inspectAct = toolbar->addAction("D-Code List...");
    connect(inspectAct, &QAction::triggered, this, &GerberViewerWindow::onInspectApertures);
    
    toolbar->addSeparator();
    
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);
    
    QAction* zoomFitAct = toolbar->addAction("Zoom Fit");
    zoomFitAct->setProperty("themeIconPath", QStringLiteral(":/icons/view_zoom_components.svg"));
    connect(zoomFitAct, &QAction::triggered, [this](){ 
        if (m_tabWidget->currentIndex() == 0) {
            if (m_view) m_view->zoomFit();
        } else if (m_3dView) {
            m_3dView->fitToBoard();
        }
    });
    
    QAction* zoomInAct = toolbar->addAction("Zoom In");
    zoomInAct->setProperty("themeIconPath", QStringLiteral(":/icons/view_zoom_in.svg"));
    connect(zoomInAct, &QAction::triggered, [this](){ 
        if (m_tabWidget->currentIndex() == 0) {
            if (m_view) m_view->scale(1.2, 1.2);
        } else if (m_3dView) {
            m_3dView->zoomIn();
        }
    });
    
    QAction* zoomOutAct = toolbar->addAction("Zoom Out");
    zoomOutAct->setProperty("themeIconPath", QStringLiteral(":/icons/view_zoom_out.svg"));
    connect(zoomOutAct, &QAction::triggered, [this](){ 
        if (m_tabWidget->currentIndex() == 0) {
            if (m_view) m_view->scale(1.0/1.2, 1.0/1.2);
        } else if (m_3dView) {
            m_3dView->zoomOut();
        }
    });

    // Main Tabbed Views
    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setStyleSheet("QTabWidget::pane { border: none; } QTabBar::tab { padding: 8px 20px; }");
    
    m_view = new GerberView(this);
    m_3dView = nullptr;
    m_3dPage = new QWidget(this);
    QVBoxLayout* pageLayout = new QVBoxLayout(m_3dPage);
    pageLayout->setContentsMargins(0, 0, 0, 0);
    QLabel* hint = new QLabel("3D View loads on demand when this tab is opened.", m_3dPage);
    hint->setAlignment(Qt::AlignCenter);
    pageLayout->addWidget(hint);
    applyBackgroundColor(m_backgroundColor);
    
    m_tabWidget->addTab(m_view, "2D View");
    m_tabWidget->addTab(m_3dPage, "3D View");
    connect(m_tabWidget, &QTabWidget::currentChanged, this, &GerberViewerWindow::onTabChanged);
    
    setCentralWidget(m_tabWidget);

    // Layer List Dock
    QDockWidget* dock = new QDockWidget("Layers", this);
    m_layerList = new QListWidget(this);
    m_layerList->setObjectName("GerberLayerList");
    connect(m_layerList, &QListWidget::itemChanged, this, &GerberViewerWindow::onLayerToggled);
    dock->setWidget(m_layerList);
    addDockWidget(Qt::LeftDockWidgetArea, dock);

    statusBar()->showMessage("Ready");
}

void GerberViewerWindow::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = PcbDialogStyle::isLightTheme(theme);
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#d8d8dc";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = PcbDialogStyle::accentColor(theme);
    const QString accentFg = PcbDialogStyle::accentForeground(theme);
    const QString btnBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(120).name() : "#222227");
    const QString btnHover = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(120).name() : "#2e2e35");

    setStyleSheet(QString(
        "QMainWindow#GerberViewerWindow { background: %1; color: %4; }"
        "QMainWindow#GerberViewerWindow QToolBar { background: %2; border-bottom: 1px solid %3; spacing: 6px; padding: 6px; }"
        "QMainWindow#GerberViewerWindow QToolButton { color: %4; background: %6; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
        "QMainWindow#GerberViewerWindow QToolButton:hover { background: %7; border-color: %5; }"
        "QMainWindow#GerberViewerWindow QToolButton:checked { background: %5; color: %8; border-color: %5; }"
        "QListWidget#GerberLayerList { background: %2; color: %4; border: none; }"
        "QDockWidget { color: %4; }"
        "QDockWidget::title { background: %2; padding: 6px 10px; border-bottom: 1px solid %3; }"
    ).arg(winBg, panelBg, border, text, accent, btnBg, btnHover, accentFg));

    const QColor iconCol = theme ? theme->textColor() : QColor("#d8d8dc");
    for (QAction* act : findChildren<QAction*>()) {
        const QString iconPath = act->property("themeIconPath").toString();
        if (!iconPath.isEmpty()) {
            act->setIcon(PcbDialogStyle::tintedIcon(iconPath, iconCol, 16));
        }
    }

    if (statusBar()) {
        statusBar()->setStyleSheet(QString("QStatusBar { background: %1; color: %2; border-top: 1px solid %3; font-size: 11px; }")
            .arg(panelBg, textSec, border));
    }
}

void GerberViewerWindow::onOpenFiles() {
    QStringList paths = QFileDialog::getOpenFileNames(this, "Open Gerber Files", "", 
        "Gerber Files (*.gbr *.gtl *.gbl *.gto *.gbo *.gts *.gbs *.gko *.gm1 *.gm2 *.gm3 *.gm4 *.drl);;All Files (*)");
    
    if (paths.isEmpty()) return;

    openFiles(paths);
}

void GerberViewerWindow::openFiles(const QStringList& paths) {
    if (paths.isEmpty()) return;

    m_isBulkLoading = true;
    const QSignalBlocker blocker(m_layerList);
    for (const QString& path : paths) {
        addGerberFile(path);
    }
    m_isBulkLoading = false;
    
    refreshViews();
    m_view->zoomFit();
}

void GerberViewerWindow::addGerberFile(const QString& path) {
GerberLayer* layer = GerberParser::parse(path);
    if (!layer) return;

    layer->setName(QFileInfo(path).fileName());
    layer->setColor(gerberLayerColor(layer->name()));

    m_loadedLayers.append(layer);

    // Add to list widget
    QListWidgetItem* item = new QListWidgetItem(layer->name(), m_layerList);
    item->setCheckState(Qt::Checked);
    
    // Show color in icon
    QPixmap pix(16, 16);
    pix.fill(layer->color());
    item->setIcon(QIcon(pix));
}

void GerberViewerWindow::onClearAll() {
    m_view->clear();
    if (m_3dView) {
        m_3dView->setLayers({});
    }
    m_layerList->clear();
    qDeleteAll(m_loadedLayers);
    m_loadedLayers.clear();
}

void GerberViewerWindow::onLayerToggled(QListWidgetItem* item) {
    if (m_isBulkLoading) {
        return;
    }

    int idx = m_layerList->row(item);
    if (idx >= 0 && idx < m_loadedLayers.size()) {
        m_loadedLayers[idx]->setVisible(item->checkState() == Qt::Checked);
        refreshViews();
    }
}

void GerberViewerWindow::onSelectBackgroundColor() {
    const QColor color = QColorDialog::getColor(
        m_backgroundColor,
        this,
        "Gerber Viewer Background",
        QColorDialog::ShowAlphaChannel);
    if (!color.isValid()) {
        return;
    }

    applyBackgroundColor(color);
    ConfigManager::instance().setToolProperty("gerber_viewer", "background_color", color);
}

void GerberViewerWindow::applyBackgroundColor(const QColor& color) {
    if (!color.isValid()) {
        return;
    }

    m_backgroundColor = color;
    if (m_view) {
        m_view->setBackgroundColor(color);
    }
    if (m_3dView) {
        m_3dView->setBackgroundColor(color);
    }
}

void GerberViewerWindow::onTabChanged(int index) {
    if (index == m_tabWidget->indexOf(m_3dPage)) {
        ensure3DView();
    }
}

void GerberViewerWindow::ensure3DView() {
    if (m_3dView || !m_3dPage) {
        return;
    }

    QVBoxLayout* layout = qobject_cast<QVBoxLayout*>(m_3dPage->layout());
    if (!layout) {
        layout = new QVBoxLayout(m_3dPage);
        layout->setContentsMargins(0, 0, 0, 0);
    }

    while (QLayoutItem* child = layout->takeAt(0)) {
        if (child->widget()) {
            child->widget()->deleteLater();
        }
        delete child;
    }

    m_3dView = new Gerber3DView(m_3dPage);
    m_3dView->setBackgroundColor(m_backgroundColor);
    layout->addWidget(m_3dView);
    m_3dView->setLayers(m_loadedLayers);
}

void GerberViewerWindow::refreshViews() {
    if (m_view) {
        m_view->setLayers(m_loadedLayers);
    }
    if (m_3dView) {
        m_3dView->setLayers(m_loadedLayers);
    }
}

#include <QDialog>
#include <QTableWidget>
#include <QHeaderView>

void GerberViewerWindow::onInspectApertures() {
    QDialog dlg(this);
    dlg.setWindowTitle("D-Code & Aperture Table Inspection");
    dlg.resize(680, 480);
    QVBoxLayout* layout = new QVBoxLayout(&dlg);

    QTableWidget* table = new QTableWidget(&dlg);
    table->setColumnCount(6);
    table->setHorizontalHeaderLabels({"Layer", "D-Code", "Type", "Dimensions (mm)", "Flashes", "Draws"});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);

    int row = 0;
    for (GerberLayer* layer : m_loadedLayers) {
        if (!layer) continue;
        QMap<int, int> flashCounts;
        QMap<int, int> drawCounts;
        for (const auto& prim : layer->primitives()) {
            if (prim.type == GerberPrimitive::Flash) flashCounts[prim.apertureId]++;
            else if (prim.type == GerberPrimitive::Line) drawCounts[prim.apertureId]++;
        }

        for (auto it = flashCounts.begin(); it != flashCounts.end(); ++it) {
            const int apId = it.key();
            GerberAperture ap = layer->getAperture(apId);
            table->insertRow(row);
            table->setItem(row, 0, new QTableWidgetItem(layer->name()));
            table->setItem(row, 1, new QTableWidgetItem(QString("D%1").arg(apId)));
            
            QString typeStr = "Circle";
            if (ap.type == GerberAperture::Rectangle) typeStr = "Rectangle";
            else if (ap.type == GerberAperture::Obround) typeStr = "Obround";
            else if (ap.type == GerberAperture::Polygon) typeStr = "Polygon";
            else if (ap.type == GerberAperture::Macro) typeStr = "Macro";
            table->setItem(row, 2, new QTableWidgetItem(typeStr));

            QString dims = ap.params.isEmpty() ? "-" : QString::number(ap.params[0], 'f', 3);
            if (ap.params.size() > 1) dims += QString(" x %1").arg(ap.params[1], 0, 'f', 3);
            table->setItem(row, 3, new QTableWidgetItem(dims));

            table->setItem(row, 4, new QTableWidgetItem(QString::number(it.value())));
            table->setItem(row, 5, new QTableWidgetItem(QString::number(drawCounts.value(apId, 0))));
            row++;
        }
    }

    layout->addWidget(table);
    dlg.exec();
}
