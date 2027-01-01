/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mainwindow.h"
#include <QWidgetAction>
#include "pcb_panelizer.h"
#include "pcb_export_manager.h"
#include "pcb_api.h"
#include "pcb_eco_resolver.h"
#include "pcb_via_stitcher.h"
#include "pcb_view.h"
#include "pcb_item_registry.h"
#include "pcb_tool_registry_builtin.h"
#include "pcb_component_tool.h"
#include "pcb_plugin_manager.h"
#include "pcb_layer.h"
#include "pcb_layer_panel.h"
#include "pcb_drc_panel.h"
#include "../dialogs/board_setup_dialog.h"
#include "pcb_sync_dialog.h"
#include "../dialogs/via_stitching_dialog.h"
#include "../dialogs/gerber_export_dialog.h"
#include "../dialogs/netlist_import_dialog.h"
#include "../dialogs/pick_place_export_dialog.h"
#include "../dialogs/auto_router_dialog.h"
#include "../dialogs/length_matching_dialog.h"
#include "../dialogs/pcb_diff_viewer.h"
#include "../dialogs/design_report_dialog.h"
#include "../dialogs/pdf_viewer_dialog.h"
#include "../analysis/pcb_diff_engine.h"
#include "../gerber/gerber_exporter.h"
#include "../manufacturing/manufacturing_exporter.h"
#include "../mcad/mcad_exporter.h"
#include "../gerber/gerber_parser.h"
#include "../gerber/gerber_view.h"
#include <QPdfWriter>
#include <QPrinter>
#include <QStandardPaths>
#include <QSvgGenerator>
#include "ui/selection_filter_widget.h"
#include "theme_manager.h"
#include "../../footprints/footprint_editor.h"
#include "../../footprints/footprint_library.h"
#include "../gerber/gerber_viewer_window.h"
#include "../ui/pcb_components_widget.h"
#include "../../python/cpp/dialogs/gemini_dialog.h"
#include "../../python/cpp/gemini/gemini_panel.h"
#include "component_item.h"
#include "pcb_commands.h"
#include "../analysis/pcb_ratsnest_manager.h"
#include "pad_item.h"
#include "trace_item.h"
#include "via_item.h"
#include "../ui/pcb_3d_window.h"
#include "copper_pour_item.h"
#include "shape_item.h"
#include "image_item.h"
#include "ui/command_palette.h"
#include <QMenuBar>
#include <QMenu>
#include <QScreen>
#include <QFile>
#include "ratsnest_item.h"
#include "sync_manager.h"
#include "../io/pcb_file_io.h"
#include "settings_dialog.h"
#include "config_manager.h"
#include <QTreeWidget>
#include <QTabWidget>
#include <QLineEdit>
#include <QActionGroup>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFileInfo>
#include <QFileDialog>
#include <QDir>
#include <QMessageBox>
#include <QInputDialog>
#include <QHeaderView>
#include <QCloseEvent>
#include <QWheelEvent>
#include <QScrollBar>
#include <QFrame>
#include <QTimer>
#include <QSet>
#include <QApplication>
#include <QPainter>
#include <QProcess>
#include <QLineF>
#include <QPixmap>
#include <QImageReader>
#include <QTemporaryDir>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <vector>
#include <algorithm>
#include <cmath>

void MainWindow::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;
    theme->applyToWidget(this);
    
    const bool isLightTheme = (theme->type() == PCBTheme::Light);
    const bool isEngTheme = (theme->type() == PCBTheme::Engineering);
    const QString panelBgCss = theme->panelBackground().name();
    const QString borderCss = theme->panelBorder().name();
    const QString fgCss = theme->textColor().name();
    const QString mutedCss = theme->textSecondary().name();
    const QString accentCss = theme->accentColor().name();
    const QString inputBgCss = isLightTheme ? QStringLiteral("#ffffff") : (isEngTheme ? QStringLiteral("#0b1220") : QStringLiteral("#111318"));
    const QString dockTitleBgCss = isLightTheme ? QStringLiteral("#f1f5f9") : (isEngTheme ? QStringLiteral("#0b1220") : QStringLiteral("#161920"));
    const QString dockHoverBgCss = isLightTheme ? QStringLiteral("#e2e8f0") : (isEngTheme ? QStringLiteral("#1e3a5f") : QStringLiteral("#2d3340"));
    const QString arrowIconCss = isLightTheme ? QStringLiteral(":/icons/arrow_down_dark.svg") : QStringLiteral(":/icons/arrow_down.svg");

    // 1px studio splitters + crisp dock tabs + menu bar across MainWindow
    QString mwStudioCss = QStringLiteral(
        "QMainWindow::separator { background: @border; width: 1px; height: 1px; }"
        "QMainWindow::separator:hover { background: @accent; }"
        "QMainWindow > QTabBar::tab { background: @dockTitleBg; color: @muted; border: none; border-right: 1px solid @border; border-top: 1px solid @border; padding: 4px 10px; font-size: 10px; font-weight: 600; min-height: 20px; }"
        "QMainWindow > QTabBar::tab:selected { background: @panelBg; color: @accent; border-bottom: 2px solid @accent; font-weight: 700; }"
        "QMainWindow > QTabBar::tab:hover:!selected { color: @fg; }"
        "QMenuBar { background: @dockTitleBg; color: @fg; border-bottom: 1px solid @border; padding: 2px 4px; font-size: 11px; }"
        "QMenuBar::item { background: transparent; padding: 4px 8px; border-radius: 4px; }"
        "QMenuBar::item:selected { background: @dockHoverBg; color: @accent; }"
    );
    mwStudioCss.replace("@border", borderCss).replace("@accent", accentCss)
               .replace("@dockTitleBg", dockTitleBgCss).replace("@muted", mutedCss)
               .replace("@panelBg", panelBgCss).replace("@fg", fgCss).replace("@dockHoverBg", dockHoverBgCss);
    setStyleSheet(theme->widgetStylesheet() + QStringLiteral("\n") + mwStudioCss);

    QString tbComboExtra = QStringLiteral(
        "QToolBar QLabel { background: transparent; color: @muted; font-size: 11px; font-weight: 600; }"
        "QToolBar QComboBox { background-color: @inputBg; color: @fg; border: 1px solid @border; border-radius: 5px; padding: 2px 20px 2px 7px; font-size: 11px; font-weight: 600; min-height: 20px; }"
        "QToolBar QComboBox:hover, QToolBar QComboBox:focus { border-color: @accent; }"
        "QToolBar QComboBox::drop-down { border: none; width: 18px; background: transparent; }"
        "QToolBar QComboBox::down-arrow { image: url(@arrowIcon); width: 10px; height: 10px; }"
        "QToolBar QComboBox QAbstractItemView { background-color: @inputBg; color: @fg; selection-background-color: @accent; selection-color: #ffffff; border: 1px solid @border; }"
    );
    tbComboExtra.replace("@muted", mutedCss).replace("@inputBg", inputBgCss).replace("@fg", fgCss)
                .replace("@border", borderCss).replace("@accent", accentCss).replace("@arrowIcon", arrowIconCss);

    for (auto toolbar : findChildren<QToolBar*>()) {
        toolbar->setStyleSheet(theme->toolbarStylesheet() + QStringLiteral("\n") + tbComboExtra);
    }

    QString studioDockCss = QStringLiteral(
        "QDockWidget { background: @panelBg; border: none; color: @fg; }"
        "QWidget#studioDockTitle { background: @dockTitleBg; border-bottom: 1px solid @border; min-height: 28px; max-height: 28px; }"
        "QLabel#studioDockTitleLabel { background: transparent; color: @muted; font-size: 10px; font-weight: 700; letter-spacing: 0.9px; padding: 0; margin: 0; }"
        "QToolButton#studioDockCloseBtn { background: transparent; border: none; border-radius: 3px; color: @muted; font-size: 14px; font-weight: 600; padding: 0; }"
        "QToolButton#studioDockCloseBtn:hover { background: @dockHoverBg; color: @fg; }"
        "QTreeWidget, QListWidget { border: none; }"
    );
    studioDockCss.replace("@panelBg", panelBgCss).replace("@dockTitleBg", dockTitleBgCss)
                 .replace("@border", borderCss).replace("@muted", mutedCss)
                 .replace("@dockHoverBg", dockHoverBgCss).replace("@fg", fgCss);

    for (auto dock : findChildren<QDockWidget*>()) {
        dock->setStyleSheet(studioDockCss);
    }
    for (QTabBar* tb : findChildren<QTabBar*>()) {
        QFont f = tb->font();
        f.setPixelSize(11);
        f.setWeight(QFont::DemiBold);
        tb->setFont(f);
        tb->setElideMode(Qt::ElideNone);
        tb->setExpanding(false);
        tb->setUsesScrollButtons(false);
    }
    
    const bool isLight = (theme->type() == PCBTheme::Light);
    const QString hoverBg = isLight ? "#e2e8f0" : theme->panelBorder().lighter(115).name();
    const QString widthCol = isLight ? "#047857" : "#34d399";
    const QString viaCol   = isLight ? "#b45309" : "#e5b55c";
    const QString layerCol = theme->textColor().name();
    const QString sepCol   = theme->panelBorder().name();

    if (statusBar()) {
        statusBar()->setStyleSheet(theme->statusBarStylesheet() + QString(
            "QComboBox#StatusWidthCombo { border: none; padding: 2px 8px; background: transparent; font-weight: 500; min-width: 140px; color: %1; }"
            "QComboBox#StatusWidthCombo:hover { background: %3; }"
            "QComboBox#StatusViaCombo { border: none; padding: 2px 8px; background: transparent; font-weight: 500; min-width: 145px; color: %2; }"
            "QComboBox#StatusViaCombo:hover { background: %3; }"
            "QComboBox#StatusLayerCombo { border: none; padding: 2px 10px; background: transparent; font-weight: 500; min-width: 140px; color: %6; }"
            "QComboBox#StatusLayerCombo:hover { background: %3; }"
            "QComboBox#StatusLayerCombo::drop-down { border: none; }"
            "QComboBox#StatusGridCombo { border: none; padding: 2px 10px; background: transparent; font-weight: 500; min-width: 115px; color: %6; }"
            "QComboBox#StatusGridCombo:hover { background: %3; }"
            "QComboBox#StatusGridCombo::drop-down { border: none; }"
            "QPushButton#StatusUnitsBtn { color: %4; font-weight: 600; border: 1px solid transparent; border-radius: 3px; padding: 1px 6px; background: transparent; }"
            "QPushButton#StatusUnitsBtn:hover { color: %5; background: %3; }"
            "QLabel#StatusRatsnestLabel { color: %1; font-weight: 600; padding: 0 8px; }"
            "QPushButton#StatusThemeBtn { color: %4; font-weight: bold; border: none; padding: 0 5px; background: transparent; }"
            "QPushButton#StatusThemeBtn:hover { color: %5; }"
        ).arg(widthCol, viaCol, hoverBg, theme->textSecondary().name(), theme->textColor().name(), layerCol));

        for (auto* sep : statusBar()->findChildren<QFrame*>("StatusSeparator")) {
            sep->setStyleSheet(QString("QFrame { background-color: %1; margin: 4px 8px; border: none; }").arg(sepCol));
        }
    }
    for (auto* extBtn : findChildren<QToolButton*>("ToolbarExtBtn")) {
        extBtn->setStyleSheet(QString("QToolButton { background: %1; border-radius: 4px; padding: 2px; }").arg(hoverBg));
    }

    // Fan out theme refresh to all PCB docks
    if (m_layerPanel) m_layerPanel->applyTheme();
    if (m_selectionFilter) m_selectionFilter->applyTheme();
    if (m_propertyEditor) m_propertyEditor->applyTheme();
    if (m_drcPanel) m_drcPanel->applyTheme();
    if (m_rulesEditor) m_rulesEditor->applyTheme();
    if (m_componentsPanel) m_componentsPanel->applyTheme();
    if (m_geminiPanel) {
        m_geminiPanel->applyTheme();
    } else if (m_geminiDock) {
        if (auto* ph = m_geminiDock->findChild<QLabel*>("GeminiPlaceholderLabel")) {
            ph->setStyleSheet(QString("color: %1; padding: 24px;").arg(theme->textSecondary().name()));
        }
    }
    
    // Sync board layer palette with active theme
    PCBLayerManager::instance().syncColorsFromTheme(theme);
    if (m_layerCombo) {
        auto makeLayerSwatch = [isLight](const QColor& col) -> QIcon {
            QPixmap pix(20, 20);
            pix.fill(Qt::transparent);
            QPainter p(&pix);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setBrush(col);
            p.setPen(QPen(isLight ? QColor(15, 23, 42, 70) : QColor(255, 255, 255, 60), 1.4));
            p.drawRoundedRect(QRectF(2.5, 2.5, 15.0, 15.0), 3.5, 3.5);
            p.end();
            pix.setDevicePixelRatio(2.0);
            return QIcon(pix);
        };
        m_layerCombo->setIconSize(QSize(10, 10));
        for (int i = 0; i < m_layerCombo->count(); ++i) {
            int lid = m_layerCombo->itemData(i).toInt();
            if (PCBLayer* lyr = PCBLayerManager::instance().layer(lid)) {
                m_layerCombo->setItemIcon(i, makeLayerSwatch(lyr->color()));
            }
        }
    }

    if (m_view) {
        m_view->setBackgroundBrush(QBrush(theme->canvasBackground()));
        m_view->resetCachedContent();
        m_view->invalidateMinimap();
    }
    if (m_explorerDock) {
        const QString panelBg = theme->panelBackground().name();
        const QString inputBg = isLight ? QStringLiteral("#ffffff") : theme->windowBackground().name();
        const QString border = theme->panelBorder().name();
        const QString txt = theme->textColor().name();
        const QString txtSec = theme->textSecondary().name();
        const QString acc = theme->accentColor().name();
        if (QWidget* w = m_explorerDock->widget()) {
            w->setStyleSheet(QString(
                "QWidget#DesignExplorerRoot { background: %1; color: %4; }"
                "QTabWidget::pane { background: %1; border: none; }"
                "QTabBar::tab { background: %1; color: %5; border: none; border-bottom: 2px solid transparent; padding: 5px 12px; font-weight: 600; }"
                "QTabBar::tab:selected { color: %4; border-bottom-color: %6; }"
                "QLineEdit { background: %2; color: %4; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; }"
                "QTreeWidget { background: %2; color: %4; border: 1px solid %3; border-radius: 4px; font-size: 11px; }"
                "QHeaderView::section { background: %1; color: %5; border: none; border-bottom: 1px solid %3; padding: 4px 6px; font-size: 10px; font-weight: 600; }"
                "QPushButton { background: %2; color: %4; border: 1px solid %3; border-radius: 4px; padding: 3px 8px; font-size: 11px; }"
                "QPushButton:hover { border-color: %6; }"
                "QLabel { color: %5; font-size: 11px; }"
            ).arg(panelBg, inputBg, border, txt, txtSec, acc));
        }
    }
    for (QAction* act : findChildren<QAction*>()) {
        const QString iconPath = act->property("themeIconPath").toString();
        if (!iconPath.isEmpty()) {
            act->setIcon(getThemeIcon(iconPath));
        } else {
            const QString pcbName = act->property("pcbIconName").toString();
            if (!pcbName.isEmpty()) act->setIcon(createPCBIcon(pcbName));
        }
    }
    for (QToolButton* btn : findChildren<QToolButton*>()) {
        const QString iconPath = btn->property("themeIconPath").toString();
        if (!iconPath.isEmpty()) {
            btn->setIcon(getThemeIcon(iconPath));
        } else {
            const QString pcbName = btn->property("pcbIconName").toString();
            if (!pcbName.isEmpty()) btn->setIcon(createPCBIcon(pcbName));
        }
    }
    if (m_highContrastAction) {
        m_highContrastAction->setIcon(createPCBIcon("High Contrast"));
    }
    invalidateCachedSceneItems(true);
    onActiveLayerChanged(PCBLayerManager::instance().activeLayerId());
}

void MainWindow::invalidateCachedSceneItems(bool refreshComponents) {
    if (!m_scene) return;
    for (QGraphicsItem* item : m_scene->items()) {
        if (refreshComponents) {
            if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
                comp->refreshTheme();
            }
        }
        if (item->cacheMode() != QGraphicsItem::NoCache) {
            const auto mode = item->cacheMode();
            item->setCacheMode(QGraphicsItem::NoCache);
            item->setCacheMode(mode);
        }
        item->update();
    }
    m_scene->update();
    if (m_view && m_view->viewport()) {
        m_view->viewport()->update();
    }
}

void MainWindow::setupCanvas() {
    m_scene = new QGraphicsScene(this);
    m_scene->setSceneRect(-5000, -5000, 10000, 10000);
    if (m_api) m_api->setScene(m_scene);
    updateGrid();
    
    // Initialize Ratsnest
    PCBRatsnestManager::instance().setScene(m_scene);

    m_view = new PCBView(this);
    m_view->setScene(m_scene);
    m_view->setUndoStack(m_undoStack);
    connect(m_scene, &QGraphicsScene::selectionChanged, m_view, &PCBView::selectionChanged);
    connect(m_scene, &QGraphicsScene::selectionChanged, this, &MainWindow::updatePropertyBar);
    
    // Live Ratsnest and Copper Pour Updates
    connect(m_undoStack, &QUndoStack::indexChanged, this, [this](){
        PCBRatsnestManager::instance().update();
        for (auto* item : m_scene->items()) {
            if (CopperPourItem* pour = dynamic_cast<CopperPourItem*>(item)) {
                pour->rebuild();
                pour->update();
            }
        }
        if (m_3dWindow) m_3dWindow->updateView();
    });

    setCentralWidget(m_view);
    connect(m_view, &PCBView::toolChanged, this, &MainWindow::updateOptionsBar);
    connect(m_view, &PCBView::coordinatesChanged, this, &MainWindow::updateCoordinates);
    connect(m_view, &PCBView::statusMessage, this, [this](const QString& msg){
        statusBar()->showMessage(msg, 3000);
    });
}

void MainWindow::updateGrid() {
    // Grid size is managed by m_gridCombo selection
}

void MainWindow::createMenuBar() {
    QMenuBar *menuBar = this->menuBar();

    QMenu *fileMenu = menuBar->addMenu("&File");
    fileMenu->addAction("&New", QKeySequence::New, this, &MainWindow::onNewProject);
    fileMenu->addAction("&Open", QKeySequence::Open, this, &MainWindow::onOpenProject);
    fileMenu->addAction("Open Gerber Viewer...", QKeySequence(), this, &MainWindow::onOpenGerberViewer);
    fileMenu->addAction("&Save", QKeySequence::Save, this, &MainWindow::onSaveProject);
    fileMenu->addAction("Save &As...", QKeySequence::SaveAs, this, &MainWindow::onSaveProjectAs);

    fileMenu->addSeparator();
    fileMenu->addAction("Import Netlist...", QKeySequence("Ctrl+I"), this, &MainWindow::onImportNetlist);
    fileMenu->addAction("Import Image...", QKeySequence("Ctrl+Shift+I"), this, &MainWindow::onImportImage);
    fileMenu->addAction("Import KiCad PCB...", QKeySequence("Ctrl+K"), this, &MainWindow::onImportKiCadPCB);

    fileMenu->addSeparator();
    QMenu* exportMenu = fileMenu->addMenu("Export");
    exportMenu->addAction("Generate One-Click Manufacturing Package (ZIP)...", QKeySequence("Ctrl+Shift+M"), this, &MainWindow::onExportManufacturingPackage);
    exportMenu->addSeparator();
    exportMenu->addAction("Export KiCad PCB (.kicad_pcb)...", QKeySequence("Ctrl+Shift+K"), this, &MainWindow::onExportKiCadPCB);
    exportMenu->addSeparator();
    exportMenu->addAction("Export as Image...", QKeySequence(), this, &MainWindow::onExportImage);
    exportMenu->addAction("Export as PDF...", QKeySequence(), this, &MainWindow::onExportPDF);
    exportMenu->addAction("Export as SVG...", QKeySequence(), this, &MainWindow::onExportSVG);
    exportMenu->addAction("Export Assembly Drawing...", QKeySequence(), this, &MainWindow::onExportAssemblyDrawing);
    exportMenu->addSeparator();
    exportMenu->addAction("Export IPC-2581...", QKeySequence(), this, &MainWindow::onExportIPC2581);
    exportMenu->addAction("Export ODB++ Package...", QKeySequence(), this, &MainWindow::onExportODBpp);
    exportMenu->addSeparator();
    exportMenu->addAction("Export Pick and Place...", QKeySequence(), this, &MainWindow::onExportPickPlace);
    exportMenu->addSeparator();
    exportMenu->addAction("Export STEP (Wireframe)...", QKeySequence(), this, &MainWindow::onExportSTEP);
    exportMenu->addAction("Export IGES (Wireframe)...", QKeySequence(), this, &MainWindow::onExportIGES);
    
    fileMenu->addAction("Generate Gerber Files...", QKeySequence(), this, &MainWindow::onGenerateGerbers);
    
    fileMenu->addSeparator();
    fileMenu->addAction("E&xit", QKeySequence::Quit, this, &QWidget::close);

    QMenu *editMenu = menuBar->addMenu("&Edit");
    m_undoAction = m_undoStack->createUndoAction(this, "&Undo");
    m_undoAction->setShortcut(QKeySequence::Undo);
    editMenu->addAction(m_undoAction);
    addAction(m_undoAction);

    m_redoAction = m_undoStack->createRedoAction(this, "&Redo");
    m_redoAction->setShortcut(QKeySequence::Redo);
    editMenu->addAction(m_redoAction);
    addAction(m_redoAction);
    editMenu->addSeparator();

    QAction* cutAct = editMenu->addAction("Cu&t", QKeySequence::Cut, this, &MainWindow::onCut);
    addAction(cutAct);
    QAction* copyAct = editMenu->addAction("&Copy", QKeySequence::Copy, this, &MainWindow::onCopy);
    addAction(copyAct);
    QAction* pasteAct = editMenu->addAction("&Paste", QKeySequence::Paste, this, &MainWindow::onPaste);
    addAction(pasteAct);
    QAction* duplicateAct = editMenu->addAction("Duplicate", QKeySequence("Ctrl+D"), this, &MainWindow::onDuplicate);
    addAction(duplicateAct);
    editMenu->addSeparator();
    editMenu->addAction("&Delete", QKeySequence::Delete, this, &MainWindow::onDeleteSelection);
    QAction* bringToFrontAct = editMenu->addAction("Bring To Front");
    bringToFrontAct->setShortcut(QKeySequence("Ctrl+]"));
    connect(bringToFrontAct, &QAction::triggered, this, &MainWindow::onBringToFront);
    QAction* sendToBackAct = editMenu->addAction("Send To Back");
    sendToBackAct->setShortcut(QKeySequence("Ctrl+["));
    connect(sendToBackAct, &QAction::triggered, this, &MainWindow::onSendToBack);
    editMenu->addSeparator();

    QAction* selectAllAct = editMenu->addAction("Select &All");
    selectAllAct->setShortcut(QKeySequence::SelectAll);
    connect(selectAllAct, &QAction::triggered, this, [this]() {
        if (!m_scene) return;
        int count = 0;
        for (QGraphicsItem* item : m_scene->items()) {
            PCBItem* pcbItem = dynamic_cast<PCBItem*>(item);
            if (!pcbItem) continue;
            if (!pcbItem->isVisible()) continue;

            pcbItem->setSelected(true);
            ++count;
        }

        statusBar()->showMessage(QString("Selected %1 item(s)").arg(count), 2000);
    });
    editMenu->addSeparator();
    editMenu->addAction("Settings...", QKeySequence(), this, &MainWindow::onSettings);

    QMenu *viewMenu = menuBar->addMenu("&View");
    viewMenu->addAction("Zoom &In", QKeySequence::ZoomIn, this, &MainWindow::onZoomIn);
    viewMenu->addAction("Zoom &Out", QKeySequence::ZoomOut, this, &MainWindow::onZoomOut);
    viewMenu->addAction("&Fit to Window", QKeySequence("F"), this, &MainWindow::onZoomFit);
    viewMenu->addAction("Zoom to &Components", QKeySequence("Alt+F"), this, &MainWindow::onZoomAllComponents);
    viewMenu->addSeparator();
    QAction* netFocusAct = viewMenu->addAction("Highlight Selected Net");
    netFocusAct->setCheckable(true);
    netFocusAct->setShortcut(QKeySequence("H"));
    connect(netFocusAct, &QAction::toggled, this, [this](bool on) {
        m_netHighlightEnabled = on;
        if (!on) {
            clearNetHighlighting();
            statusBar()->showMessage("Net highlighting disabled", 2000);
            return;
        }
        applyNetHighlighting();
    });
    m_highContrastAction = new QAction(createPCBIcon("High Contrast"), "High-Contrast Mode (Dim Inactive Layers)", this);
    m_highContrastAction->setObjectName("actionHighContrastMode");
    m_highContrastAction->setCheckable(true);
    m_highContrastAction->setChecked(PCBLayerManager::instance().dimInactiveLayers());
    m_highContrastAction->setShortcut(QKeySequence("Shift+H"));
    m_highContrastAction->setToolTip("High-Contrast Mode: dim inactive layers (Shift+H)");
    connect(m_highContrastAction, &QAction::toggled, this, &MainWindow::onToggleHighContrast);
    viewMenu->addAction(m_highContrastAction);
    viewMenu->addAction("3D View", QKeySequence("Alt+3"), this, &MainWindow::onToggle3DView);
    viewMenu->addSeparator();
    viewMenu->addAction("Reset Default Layout", this, [this]() {
        ensureRightBottomDockTabs();
        
        if (m_libraryDock) m_libraryDock->show();

        // Clear saved state so it sticks
        ConfigManager::instance().saveWindowState("PCBEditor", saveGeometry(), saveState());
        statusBar()->showMessage("Workspace layout reset to default tabs", 3000);
    });
    
    QMenu *routeMenu = menuBar->addMenu("&Route");
    QAction* singleRouteAct = routeMenu->addAction("Single Track");
    singleRouteAct->setShortcut(QKeySequence("X"));
    connect(singleRouteAct, &QAction::triggered, this, [this]() {
        if (m_view) m_view->setCurrentTool("Trace");
    });

    QAction* diffPairAct = routeMenu->addAction("Differential Pair");
    diffPairAct->setShortcut(QKeySequence("Alt+X"));
    connect(diffPairAct, &QAction::triggered, this, [this]() {
        if (m_view) m_view->setCurrentTool("Diff Pair");
    });

    QAction* lengthTuningAct = routeMenu->addAction("Interactive Length Tuning / Meander");
    lengthTuningAct->setShortcut(QKeySequence("Shift+U"));
    connect(lengthTuningAct, &QAction::triggered, this, [this]() {
        if (m_view) m_view->setCurrentTool("Length Tuning");
    });

    QAction* viaAct = routeMenu->addAction("Via Placement");
    viaAct->setShortcut(QKeySequence("V"));
    connect(viaAct, &QAction::triggered, this, [this]() {
        if (m_view) m_view->setCurrentTool("Via");
    });

    routeMenu->addSeparator();
    QAction* routeLenMatchAct = routeMenu->addAction("Length Matching Manager...");
    routeLenMatchAct->setShortcut(QKeySequence("Ctrl+Shift+L"));
    connect(routeLenMatchAct, &QAction::triggered, this, &MainWindow::onLengthMatching);

    QAction* routeAutoRouteAct = routeMenu->addAction("Auto-Router...");
    routeAutoRouteAct->setShortcut(QKeySequence("Ctrl+Shift+R"));
    connect(routeAutoRouteAct, &QAction::triggered, this, &MainWindow::onAutoRoute);

    QMenu *toolsMenu = menuBar->addMenu("&Tools");
    QAction* drcAction = toolsMenu->addAction("Design Rule Check");
    drcAction->setShortcut(QKeySequence("Shift+D"));
    connect(drcAction, &QAction::triggered, this, &MainWindow::onRunDRC);
    QAction* courtyardAction = toolsMenu->addAction("Courtyard Validation");
    courtyardAction->setShortcut(QKeySequence("Shift+C"));
    connect(courtyardAction, &QAction::triggered, this, &MainWindow::onRunCourtyardValidation);
    QAction* arrayAction = toolsMenu->addAction("Create Linear Array...");
    arrayAction->setShortcut(QKeySequence("Ctrl+Shift+A"));
    connect(arrayAction, &QAction::triggered, this, &MainWindow::onCreateLinearArray);
    QAction* circularArrayAction = toolsMenu->addAction("Create Circular Array...");
    circularArrayAction->setShortcut(QKeySequence("Ctrl+Alt+A"));
    connect(circularArrayAction, &QAction::triggered, this, &MainWindow::onCreateCircularArray);
    QAction* panelizeAction = toolsMenu->addAction("Panelize Board...");
    panelizeAction->setShortcut(QKeySequence("Ctrl+Shift+P"));
    connect(panelizeAction, &QAction::triggered, this, &MainWindow::onPanelizeBoard);
    QAction* measureAction = toolsMenu->addAction("Measure Distance");
    measureAction->setShortcut(QKeySequence("M"));
    connect(measureAction, &QAction::triggered, this, [this]() {
        if (m_view) m_view->setCurrentTool("Measure");
    });
    toolsMenu->addAction("Board Setup", this, &MainWindow::onBoardSetup);
    toolsMenu->addAction("Board Layer Stackup & Impedance...", this, &MainWindow::onLayerStackup);
    toolsMenu->addAction("Via Stitching...", this, &MainWindow::onViaStitching);
    toolsMenu->addSeparator();
    QAction* autoRouteAction = toolsMenu->addAction("Auto-Router...");
    autoRouteAction->setShortcut(QKeySequence("Ctrl+Shift+R"));
    connect(autoRouteAction, &QAction::triggered, this, &MainWindow::onAutoRoute);

    QAction* lengthMatchAction = toolsMenu->addAction("Length Matching...");
    lengthMatchAction->setShortcut(QKeySequence("Ctrl+Shift+L"));
    connect(lengthMatchAction, &QAction::triggered, this, &MainWindow::onLengthMatching);

    QAction* compareBoardAction = toolsMenu->addAction("Compare Board...");
    compareBoardAction->setShortcut(QKeySequence("Ctrl+Shift+D"));
    connect(compareBoardAction, &QAction::triggered, this, &MainWindow::onCompareBoard);

    QAction* reportAction = toolsMenu->addAction("Generate Design Report...");
    reportAction->setShortcut(QKeySequence("Ctrl+Shift+P"));
    connect(reportAction, &QAction::triggered, this, &MainWindow::onGenerateDesignReport);

    toolsMenu->addSeparator();
    QAction* syncAction = toolsMenu->addAction(getThemeIcon(":/icons/tool_sync.svg"), "Check for Schematic Updates");
    syncAction->setProperty("themeIconPath", ":/icons/tool_sync.svg");
    syncAction->setShortcut(QKeySequence("Ctrl+Shift+U"));
    connect(syncAction, &QAction::triggered, this, &MainWindow::handleIncomingECO);

    toolsMenu->addSeparator();
    QAction* paletteAction = toolsMenu->addAction("Command Palette...");
    paletteAction->setShortcut(QKeySequence("Ctrl+K"));
    connect(paletteAction, &QAction::triggered, this, &MainWindow::onOpenCommandPalette);
}

void MainWindow::createToolBar() {
    QToolBar *toolbar = addToolBar("Main Toolbar");
    toolbar->setObjectName("MainToolbar");
    toolbar->setIconSize(QSize(20, 20));
    toolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    toolbar->setMovable(false);
    toolbar->setOrientation(Qt::Vertical);
    addToolBar(Qt::LeftToolBarArea, toolbar);
    toolbar->setStyleSheet(
        "QToolBar#MainToolbar {"
        "  background-color: #1a1a1c;"
        "  border-right: 1px solid #101010;"
        "  padding: 8px 6px;"
        "  spacing: 8px;"
        "}"
        "QToolBar#MainToolbar QToolButton {"
        "  background: transparent;"
        "  border: 1px solid transparent;"
        "  border-radius: 4px;"
        "  padding: 5px;"
        "  margin: 1px 2px;"
        "  color: #cccccc;"
        "}"
        "QToolBar#MainToolbar QToolButton:hover {"
        "  border-color: #555;"
        "  background-color: #3c3c3c;"
        "}"
        "QToolBar#MainToolbar QToolButton:checked, QToolBar#MainToolbar QToolButton:pressed {"
        "  background-color: #094771;"
        "  border-color: #094771;"
        "  color: white;"
        "}"
    );

    QActionGroup* toolGroup = new QActionGroup(this);
    toolGroup->setExclusive(true);
    
    QStringList coreTools = {"Select", "Erase", "Zoom Area", "Trace", "Diff Pair", "Length Tuning", "Pad", "Via"};
    QStringList shapeTools = {"Rectangle", "Filled Zone", "Line", "Circle", "Arc"};
    QStringList extraTools = {"Measure"};

    QMap<QString, QString> toolIconPaths;
    toolIconPaths["Select"] = ":/icons/tool_select.svg";
    toolIconPaths["Erase"] = ":/icons/tool_erase.svg";
    toolIconPaths["Zoom Area"] = ":/icons/tool_zoom_area.svg";
    toolIconPaths["Trace"] = ":/icons/tool_trace.svg";
    toolIconPaths["Diff Pair"] = ":/icons/tool_diff_pair.svg";
    toolIconPaths["Length Tuning"] = ":/icons/tool_meander.svg";
    toolIconPaths["Pad"] = ":/icons/tool_pad.svg";
    toolIconPaths["Via"] = ":/icons/tool_via.svg";
    toolIconPaths["Rectangle"] = ":/icons/tool_rect.svg";
    toolIconPaths["Filled Zone"] = ":/icons/tool_polygon.svg";
    toolIconPaths["Line"] = ":/icons/tool_line.svg";
    toolIconPaths["Circle"] = ":/icons/tool_circle.svg";
    toolIconPaths["Arc"] = ":/icons/tool_arc.svg";
    toolIconPaths["Measure"] = ":/icons/tool_measure.svg";
    
    auto availableTools = PCBToolRegistry::instance().registeredTools();
    
    // 1. Add Core Tools
    for (const QString& toolName : coreTools) {
        if (availableTools.contains(toolName)) {
            QString iconPath = toolIconPaths.value(toolName, ":/icons/tool_generic.svg");
            QIcon icon = getThemeIcon(iconPath);
            if (icon.isNull()) {
                iconPath = ":/icons/tool_generic.svg";
                icon = getThemeIcon(iconPath);
            }
            
            QAction* action = toolbar->addAction(icon, toolName);
            action->setProperty("themeIconPath", iconPath);
            action->setCheckable(true);
            action->setData(toolName);
            
            m_toolActions[toolName] = action;
            toolGroup->addAction(action);
            connect(action, &QAction::triggered, this, &MainWindow::onToolSelected);
        }
    }

    // 2. Add Shape Tools Group
    QToolButton* shapesBtn = new QToolButton(toolbar);
    shapesBtn->setIcon(getThemeIcon(":/icons/tool_rect.svg"));
    shapesBtn->setProperty("themeIconPath", ":/icons/tool_rect.svg");
    shapesBtn->setToolTip("Geometric Shapes...");
    shapesBtn->setPopupMode(QToolButton::InstantPopup);
    QMenu* shapesMenu = new QMenu(shapesBtn);
    for (const QString& toolName : shapeTools) {
        if (availableTools.contains(toolName)) {
            const QString iconPath = toolIconPaths.value(toolName, ":/icons/tool_generic.svg");
            QAction* action = new QAction(getThemeIcon(iconPath), toolName, this);
            action->setProperty("themeIconPath", iconPath);
            action->setCheckable(true);
            action->setData(toolName);
            m_toolActions[toolName] = action;
            toolGroup->addAction(action);
            shapesMenu->addAction(action);
            connect(action, &QAction::triggered, this, &MainWindow::onToolSelected);
            
            // If sub-tool selected, update the main button icon
            connect(action, &QAction::triggered, this, [shapesBtn, action, iconPath](){
                shapesBtn->setProperty("themeIconPath", iconPath);
                shapesBtn->setIcon(action->icon());
            });
        }
    }
    shapesBtn->setMenu(shapesMenu);
    toolbar->addWidget(shapesBtn);

    // 3. Add Extra Tools
    for (const QString& toolName : extraTools) {
        if (availableTools.contains(toolName)) {
            const QString iconPath = toolIconPaths.value(toolName, ":/icons/tool_generic.svg");
            QAction* action = toolbar->addAction(getThemeIcon(iconPath), toolName);
            action->setProperty("themeIconPath", iconPath);
            action->setCheckable(true);
            action->setData(toolName);
            m_toolActions[toolName] = action;
            toolGroup->addAction(action);
            connect(action, &QAction::triggered, this, &MainWindow::onToolSelected);
        }
    }

    if (m_toolActions.contains("Select")) {
        m_toolActions["Select"]->setChecked(true);
    }

    toolbar->addSeparator();

    // 4. Component Tool
    if (availableTools.contains("Component")) {
        QAction* action = toolbar->addAction(getThemeIcon(":/icons/comp_ic.svg"), "Component");
        action->setProperty("themeIconPath", ":/icons/comp_ic.svg");
        action->setCheckable(true);
        action->setData("Component");
        m_toolActions["Component"] = action;
        toolGroup->addAction(action);
        connect(action, &QAction::triggered, this, &MainWindow::onToolSelected);
        toolbar->addSeparator();
    }

    // 5. More Tools Button (Global Access)
    QToolButton* moreBtn = new QToolButton(toolbar);
    moreBtn->setObjectName("MoreToolsButton");
    moreBtn->setIcon(getThemeIcon(":/icons/tool_more.svg"));
    moreBtn->setProperty("themeIconPath", ":/icons/tool_more.svg");
    moreBtn->setStyleSheet("QToolButton#MoreToolsButton::menu-indicator { image: none; width: 0px; }");
    moreBtn->setToolTip("All Tools...");
    moreBtn->setPopupMode(QToolButton::InstantPopup);
    QMenu* moreMenu = new QMenu(moreBtn);
    connect(moreMenu, &QMenu::aboutToShow, this, [this, moreMenu, coreTools, shapeTools, extraTools]() {
        moreMenu->clear();
        QStringList all = coreTools + shapeTools + extraTools;
        all << "Component";
        for (const QString& key : all) {
            QAction* a = m_toolActions.value(key, nullptr);
            if (!a) continue;
            QAction* proxy = moreMenu->addAction(a->icon(), a->text(), [a]() { a->trigger(); });
            proxy->setCheckable(true);
            proxy->setChecked(a->isChecked());
        }
    });
    moreBtn->setMenu(moreMenu);
    toolbar->addWidget(moreBtn);

    // 6. Explicitly style the standard Qt extension button if it appears
    QTimer::singleShot(0, this, [this, toolbar]() {
        if (QToolButton* extBtn = toolbar->findChild<QToolButton*>("qt_toolbar_ext_button")) {
            extBtn->setIcon(getThemeIcon(":/icons/chevron_down.svg"));
            extBtn->setProperty("themeIconPath", ":/icons/chevron_down.svg");
            extBtn->setToolTip("Hidden Tools");
            extBtn->setObjectName("ToolbarExtBtn");
        }
    });

    QAction* deleteAction = toolbar->addAction(getThemeIcon(":/icons/tool_delete.svg"), "Delete");
    deleteAction->setProperty("themeIconPath", ":/icons/tool_delete.svg");
    deleteAction->setToolTip("Delete selected items (Del / Bksp)");
    deleteAction->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    connect(deleteAction, &QAction::triggered, this, &MainWindow::onDeleteSelection);

    toolbar->addSeparator();
    QAction* drcToolbarAction = toolbar->addAction(getThemeIcon(":/icons/tool_drc.svg"), "DRC");
    drcToolbarAction->setProperty("themeIconPath", ":/icons/tool_drc.svg");
    drcToolbarAction->setToolTip("Run Design Rule Check (Shift+D)");
    connect(drcToolbarAction, &QAction::triggered, this, &MainWindow::onRunDRC);

    // Layer shortcuts
    QAction* layer1Act = new QAction(this);
    layer1Act->setShortcut(QKeySequence("1"));
    connect(layer1Act, &QAction::triggered, this, [this](){ onActiveLayerChanged(0); m_layerPanel->selectLayer(0); });
    addAction(layer1Act);

    QAction* layer2Act = new QAction(this);
    layer2Act->setShortcut(QKeySequence("2"));
    connect(layer2Act, &QAction::triggered, this, [this](){ onActiveLayerChanged(1); m_layerPanel->selectLayer(1); });
    addAction(layer2Act);
    
    QAction* rotateAction = toolbar->addAction(getThemeIcon(":/icons/tool_rotate.svg"), "Rotate");
    rotateAction->setProperty("themeIconPath", ":/icons/tool_rotate.svg");
    rotateAction->setToolTip("Rotate selected items (R)");
    rotateAction->setShortcut(QKeySequence("R"));
    connect(rotateAction, &QAction::triggered, this, &MainWindow::onRotate);
    addAction(rotateAction);
    
    QAction* mirrorAction = toolbar->addAction(getThemeIcon(":/icons/flip_h.svg"), "Mirror");
    mirrorAction->setProperty("themeIconPath", ":/icons/flip_h.svg");
    mirrorAction->setToolTip("Mirror selected items (H)");
    mirrorAction->setShortcut(QKeySequence("H"));
    connect(mirrorAction, &QAction::triggered, this, &MainWindow::onMirror);
    addAction(mirrorAction);

    QAction* flipAction = toolbar->addAction(getThemeIcon(":/icons/tool_flip_layer.svg"), "Flip Layer");
    flipAction->setProperty("themeIconPath", ":/icons/tool_flip_layer.svg");
    flipAction->setToolTip("Flip selected items to opposite layer (F)");
    flipAction->setShortcut(QKeySequence("F"));
    connect(flipAction, &QAction::triggered, this, &MainWindow::onFlip);
    addAction(flipAction);

    toolbar->addSeparator();

    QAction* snapAction = toolbar->addAction(getThemeIcon(":/icons/snap_grid.svg"), "Snap Grid");
    snapAction->setProperty("themeIconPath", ":/icons/snap_grid.svg");
    snapAction->setCheckable(true);
    snapAction->setChecked(true);
    snapAction->setToolTip("Enable/Disable Grid Snapping (S)");
    snapAction->setShortcut(QKeySequence("S"));
    connect(snapAction, &QAction::toggled, this, [this](bool checked){
        if (m_view) m_view->setSnapToGrid(checked);
    });



    // ─── Property Bar (Dynamic Ribbon) ──────────────────────────────────────
    m_propertyBar = new QToolBar("Selection Properties", this);
    m_propertyBar->setObjectName("PropertyBar");
    m_propertyBar->setIconSize(QSize(18, 18));
    m_propertyBar->setMovable(false);
    m_propertyBar->setFixedHeight(40);
    m_propertyBar->setStyleSheet(
        "QToolBar#PropertyBar {"
        "  background: #1e1e20;"
        "  border-bottom: 1px solid #333336;"
        "  spacing: 15px;"
        "  padding-left: 15px;"
        "}"
        "QLabel { color: #3b82f6; font-weight: 600; font-size: 11px; text-transform: uppercase; }"
        "QLineEdit, QComboBox, QDoubleSpinBox {"
        "  background: #121214;"
        "  border: 1px solid #3f3f46;"
        "  border-radius: 4px;"
        "  padding: 3px 8px;"
        "  color: #ffffff;"
        "  min-width: 80px;"
        "}"
        "QLineEdit:focus { border-color: #3b82f6; }"
    );
    addToolBar(Qt::TopToolBarArea, m_propertyBar);
    
    updatePropertyBar();

    // 3D View lives on TopMainToolbar with Alt+3 shortcut to avoid duplicating it here.

    // ─── Top Main Menu Bar Replacement ──────────────────────────────────────────
    QToolBar *topToolbar = addToolBar("Top Main Config");
    topToolbar->setObjectName("TopMainToolbar");
    topToolbar->setIconSize(QSize(20, 20));
    topToolbar->setMovable(false);
    topToolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    
    if (m_undoAction) {
        m_undoAction->setIcon(getThemeIcon(":/icons/undo.svg"));
        m_undoAction->setProperty("themeIconPath", ":/icons/undo.svg");
        m_undoAction->setToolTip("Undo last action (Ctrl+Z)");
        topToolbar->addAction(m_undoAction);
    }
    if (m_redoAction) {
        m_redoAction->setIcon(getThemeIcon(":/icons/redo.svg"));
        m_redoAction->setProperty("themeIconPath", ":/icons/redo.svg");
        m_redoAction->setToolTip("Redo last action (Ctrl+Shift+Z)");
        topToolbar->addAction(m_redoAction);
    }
    topToolbar->addSeparator();
    topToolbar->setStyleSheet(
        "QToolBar#TopMainToolbar {"
        "  background-color: #2d2d30;"
        "  border-bottom: 1px solid #1e1e1e;"
        "  padding: 4px 8px;"
        "  spacing: 3px;"
        "}"
        "QToolBar#TopMainToolbar QToolButton {"
        "  background: transparent;"
        "  border: 1px solid transparent;"
        "  border-radius: 3px;"
        "  padding: 4px;"
        "  color: #cccccc;"
        "}"
        "QToolBar#TopMainToolbar QToolButton:hover {"
        "  border-color: #555;"
        "  background-color: #3c3c3c;"
        "}"
        "QToolBar#TopMainToolbar QToolButton:checked, QToolBar#TopMainToolbar QToolButton:pressed {"
        "  background-color: #094771;"
        "  border-color: #094771;"
        "}"
        "QToolBar#TopMainToolbar QLabel {"
        "  color: #888;"
        "  font-size: 11px;"
        "}"
        "QToolBar#TopMainToolbar QComboBox {"
        "  background-color: #1e1e1e;"
        "  color: #cccccc;"
        "  border: 1px solid #3c3c3c;"
        "  border-radius: 3px;"
        "  padding: 2px 6px;"
        "  font-size: 11px;"
        "}"
    );

    // Grid size to Top Toolbar
    topToolbar->addSeparator();
    topToolbar->addWidget(new QLabel("  Grid: "));
    auto* gridCombo = new QComboBox();
    gridCombo->addItems({"0.1", "0.5", "1.0", "2.5", "5.0", "10.0", "25.0", "50.0"});
    gridCombo->setCurrentText(QString::number(1.0, 'f', 1));
    gridCombo->setFixedWidth(60);
    connect(gridCombo, &QComboBox::currentTextChanged, this, [this](const QString& text){
        if (m_view) {
            m_view->setGridSize(text.toDouble());
        }
    });
    topToolbar->addWidget(gridCombo);

    // Zoom & View controls (match schematic editor experience)
    topToolbar->addSeparator();

    QAction* topZoomInAct = topToolbar->addAction(getThemeIcon(":/icons/view_zoom_in.svg"), "Zoom In");
    topZoomInAct->setProperty("themeIconPath", ":/icons/view_zoom_in.svg");
    connect(topZoomInAct, &QAction::triggered, this, &MainWindow::onZoomIn);

    QAction* topZoomOutAct = topToolbar->addAction(getThemeIcon(":/icons/view_zoom_out.svg"), "Zoom Out");
    topZoomOutAct->setProperty("themeIconPath", ":/icons/view_zoom_out.svg");
    connect(topZoomOutAct, &QAction::triggered, this, &MainWindow::onZoomOut);

    QAction* topFitAct = topToolbar->addAction(getThemeIcon(":/icons/view_fit.svg"), "Fit All");
    topFitAct->setShortcut(QKeySequence("F"));
    topFitAct->setProperty("themeIconPath", ":/icons/view_fit.svg");
    connect(topFitAct, &QAction::triggered, this, &MainWindow::onZoomFit);

    QAction* topCompAct = topToolbar->addAction(getThemeIcon(":/icons/view_zoom_components.svg"), "Zoom Components");
    topCompAct->setShortcut(QKeySequence("Alt+F"));
    topCompAct->setProperty("themeIconPath", ":/icons/view_zoom_components.svg");
    connect(topCompAct, &QAction::triggered, this, &MainWindow::onZoomAllComponents);

    QAction* topZoomSelAct = topToolbar->addAction(getThemeIcon(":/icons/view_zoom_selection.svg"), "Zoom Selection");
    topZoomSelAct->setShortcut(QKeySequence("Ctrl+0"));
    topZoomSelAct->setProperty("themeIconPath", ":/icons/view_zoom_selection.svg");
    connect(topZoomSelAct, &QAction::triggered, this, &MainWindow::onZoomSelection);

    QAction* topZoomAreaAct = topToolbar->addAction(getThemeIcon(":/icons/tool_zoom_area.svg"), "Zoom Area");
    topZoomAreaAct->setProperty("themeIconPath", ":/icons/tool_zoom_area.svg");
    topZoomAreaAct->setToolTip("Drag a rectangle to zoom in (Z)");
    connect(topZoomAreaAct, &QAction::triggered, this, [this]() {
        if (m_view) {
            m_view->setCurrentTool("Zoom Area");
        }
    });

    topToolbar->addSeparator();

    if (m_highContrastAction) {
        topToolbar->addAction(m_highContrastAction);
    }

    QAction* top3DAct = topToolbar->addAction(getThemeIcon(":/icons/tool_3d.svg"), "3D View");
    top3DAct->setProperty("themeIconPath", ":/icons/tool_3d.svg");
    top3DAct->setToolTip("Open PCB 3D Preview (Alt+3)");
    top3DAct->setShortcut(QKeySequence("Alt+3"));
    connect(top3DAct, &QAction::triggered, this, &MainWindow::onToggle3DView);

    QAction* topAutoRouterAct = topToolbar->addAction(getThemeIcon(":/icons/tool_route.svg"), "Auto-Router");
    topAutoRouterAct->setProperty("themeIconPath", ":/icons/tool_route.svg");
    topAutoRouterAct->setToolTip("Open Multi-Layer Auto-Router (Ctrl+Shift+R)");
    topAutoRouterAct->setShortcut(QKeySequence("Ctrl+Shift+R"));
    connect(topAutoRouterAct, &QAction::triggered, this, &MainWindow::onAutoRoute);

    topToolbar->addSeparator();

    auto addCanvasToggleBtn = [&](const QString& label, const QString& tip, bool initOn, const QKeySequence& ks, auto onToggle) {
        QToolButton* tb = new QToolButton(this);
        tb->setText(label);
        tb->setToolTip(tip);
        tb->setCheckable(true);
        tb->setChecked(initOn);
        tb->setToolButtonStyle(Qt::ToolButtonTextOnly);
        if (!ks.isEmpty()) tb->setShortcut(ks);
        connect(tb, &QToolButton::toggled, this, onToggle);
        topToolbar->addWidget(tb);
        return tb;
    };
    addCanvasToggleBtn("Rulers", "Toggle live mm/mil edge rulers", true, QKeySequence(), [this](bool on) {
        if (m_view) m_view->setShowRulers(on);
    });
    addCanvasToggleBtn("Minimap", "Toggle interactive board navigator minimap", true, QKeySequence(), [this](bool on) {
        if (m_view) m_view->setShowMinimap(on);
    });
    addCanvasToggleBtn("Crosshair", "Toggle full-viewport precision crosshair (X)", false, QKeySequence("X"), [this](bool on) {
        if (m_view) m_view->setShowCrosshair(on);
    });

    // --- PANEL TOGGLES (VS CODE STYLE) ---
    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    topToolbar->addWidget(spacer);

    auto addPanelToggle = [&](const QString& iconName, const QString& tooltip, auto slot) {
        QToolButton* btn = new QToolButton(this);
        btn->setIcon(createPCBIcon(iconName));
        btn->setProperty("pcbIconName", iconName);
        btn->setToolTip(tooltip);
        btn->setCheckable(true);
        btn->setChecked(true);
        connect(btn, &QToolButton::clicked, this, slot);
        topToolbar->addWidget(btn);
        return btn;
    };

    addPanelToggle("Panel Sidebar Left", "Toggle Left Sidebar", &MainWindow::onToggleLeftSidebar);
    addPanelToggle("Panel Bottom", "Toggle Bottom Panel (DRC)", &MainWindow::onToggleBottomPanel);
    addPanelToggle("Panel Sidebar Right", "Toggle Right Sidebar", &MainWindow::onToggleRightSidebar);

    // ─── Options Toolbar (Context Settings) ──────────────────────────────────
    m_optionsToolbar = new QToolBar("Tool Settings", this);
    m_optionsToolbar->setObjectName("OptionsToolbar");
    m_optionsToolbar->setIconSize(QSize(18, 18));
    m_optionsToolbar->setMovable(false);
    m_optionsToolbar->setFixedHeight(40);
    m_optionsToolbar->setStyleSheet(
        "QToolBar#OptionsToolbar {"
        "  background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 #252528, stop:1 #1e1e20);"
        "  border-bottom: 1px solid #333336;"
        "  spacing: 12px;"
        "  padding-left: 10px;"
        "}"
        "QLabel { color: #aaaaaa; font-weight: 500; font-size: 11px; }"
        "QComboBox, QSpinBox, QDoubleSpinBox {"
        "  background: #2d2d30;"
        "  border: 1px solid #3f3f46;"
        "  border-radius: 4px;"
        "  padding: 2px 6px;"
        "  color: #eeeeee;"
        "}"
    );
    addToolBar(Qt::TopToolBarArea, m_optionsToolbar);
    insertToolBarBreak(m_optionsToolbar);

    // ─── Layout Toolbar (Alignment & Distribution) ──────────────────────────
    QToolBar *layoutToolbar = addToolBar("Layout");
    layoutToolbar->setObjectName("LayoutToolbar");
    layoutToolbar->setIconSize(QSize(20, 20));
    layoutToolbar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    layoutToolbar->setMovable(false);
    layoutToolbar->setOrientation(Qt::Vertical);
    addToolBar(Qt::LeftToolBarArea, layoutToolbar);
    layoutToolbar->setStyleSheet(
        "QToolBar#LayoutToolbar {"
        "  background-color: #1a1a1c;"
        "  border-right: 1px solid #101010;"
        "  padding: 8px 6px;"
        "  spacing: 8px;"
        "}"
        "QToolBar#LayoutToolbar QToolButton {"
        "  background: transparent;"
        "  border: 1px solid transparent;"
        "  border-radius: 4px;"
        "  padding: 5px;"
        "  margin: 1px 2px;"
        "  color: #cccccc;"
        "}"
        "QToolBar#LayoutToolbar QToolButton:hover {"
        "  border-color: #555;"
        "  background-color: #3c3c3c;"
        "}"
    );
    auto addAlignAct = [this, layoutToolbar](const QString& text, const QString& tooltip, const QKeySequence& shortcut, auto slot) {
        QAction* act = layoutToolbar->addAction(createPCBIcon(text), text);
        act->setProperty("pcbIconName", text);
        act->setToolTip(tooltip);
        if (!shortcut.isEmpty()) {
            act->setShortcut(shortcut);
            addAction(act);
        }
        connect(act, &QAction::triggered, this, slot);
    };

    addAlignAct("Align Left", "Align Left (Ctrl+Alt+Left)", QKeySequence("Ctrl+Alt+Left"), &MainWindow::onAlignLeft);
    addAlignAct("Align Right", "Align Right (Ctrl+Alt+Right)", QKeySequence("Ctrl+Alt+Right"), &MainWindow::onAlignRight);
    addAlignAct("Align Top", "Align Top (Ctrl+Alt+Up)", QKeySequence("Ctrl+Alt+Up"), &MainWindow::onAlignTop);
    addAlignAct("Align Bottom", "Align Bottom (Ctrl+Alt+Down)", QKeySequence("Ctrl+Alt+Down"), &MainWindow::onAlignBottom);
    
    layoutToolbar->addSeparator();

    addAlignAct("Center X", "Center Horizontal (Ctrl+Alt+H)", QKeySequence("Ctrl+Alt+H"), &MainWindow::onAlignCenterX);
    addAlignAct("Center Y", "Center Vertical (Ctrl+Alt+V)", QKeySequence("Ctrl+Alt+V"), &MainWindow::onAlignCenterY);
    
    layoutToolbar->addSeparator();

    addAlignAct("Distribute H", "Distribute Horizontally", QKeySequence(), &MainWindow::onDistributeH);
    addAlignAct("Distribute V", "Distribute Vertically", QKeySequence(), &MainWindow::onDistributeV);
}

namespace {
class DockTabBarFixFilter : public QObject {
public:
    explicit DockTabBarFixFilter(QMainWindow* win) : QObject(win), m_win(win) {}

    static void configureTabBar(QTabBar* tb) {
        if (!tb) return;
        QFont f = tb->font();
        const bool fontNeedsUpdate = (f.pixelSize() != 11 || f.weight() != QFont::DemiBold);
        if (fontNeedsUpdate) {
            f.setPixelSize(11);
            f.setWeight(QFont::DemiBold);
            tb->setFont(f);
        }
        if (tb->elideMode() != Qt::ElideNone) {
            tb->setElideMode(Qt::ElideNone);
        }
        if (tb->expanding()) {
            tb->setExpanding(false);
        }
        if (tb->usesScrollButtons()) {
            tb->setUsesScrollButtons(false);
        }
    }

    void configureAll() {
        if (!m_win) return;
        for (QTabBar* tb : m_win->findChildren<QTabBar*>()) {
            configureTabBar(tb);
            if (!tb->property("_vioraTabBarFiltered").toBool()) {
                tb->setProperty("_vioraTabBarFiltered", true);
                tb->installEventFilter(this);
            }
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_win) {
            const QEvent::Type t = event->type();
            if (t == QEvent::ChildPolished || t == QEvent::Show || t == QEvent::LayoutRequest) {
                configureAll();
            }
        } else if (auto* tb = qobject_cast<QTabBar*>(watched)) {
            const QEvent::Type t = event->type();
            if (t == QEvent::Show || t == QEvent::Polish || t == QEvent::StyleChange || t == QEvent::LayoutRequest) {
                configureTabBar(tb);
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QMainWindow* m_win = nullptr;
};
} // namespace

void MainWindow::ensureRightBottomDockTabs() {
    if (!m_layerDock || !m_propertiesDock || !m_drcDock || !m_geminiDock) {
        return;
    }

    addDockWidget(Qt::RightDockWidgetArea, m_layerDock);
    tabifyDockWidget(m_layerDock, m_propertiesDock);
    tabifyDockWidget(m_layerDock, m_drcDock);
    tabifyDockWidget(m_layerDock, m_geminiDock);
    setTabPosition(Qt::RightDockWidgetArea, QTabWidget::South);
    m_layerDock->raise();

    auto* filter = static_cast<DockTabBarFixFilter*>(findChild<QObject*>("DockTabBarFixFilter"));
    if (!filter) {
        filter = new DockTabBarFixFilter(this);
        filter->setObjectName("DockTabBarFixFilter");
        installEventFilter(filter);
    }
    filter->configureAll();
    QTimer::singleShot(0, filter, [filter]() { filter->configureAll(); });
}

void MainWindow::ensureGeminiPanelInitialized() {
    if (m_geminiPanel || !m_geminiDock) return;

    if (QWidget* oldWidget = m_geminiDock->widget()) {
        oldWidget->deleteLater();
    }

    m_geminiPanel = new GeminiPanel(m_scene, this);
    m_geminiPanel->setMode("pcb");
    m_geminiPanel->setUndoStack(m_undoStack);
    connect(m_geminiPanel, &GeminiPanel::snippetGenerated, this, &MainWindow::onSnippetGenerated);

    m_geminiDock->setWidget(m_geminiPanel);
    m_geminiPanel->applyTheme();
}

void MainWindow::createDockWidgets() {
    setDockNestingEnabled(true);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks | QMainWindow::AllowTabbedDocks | QMainWindow::GroupedDragging);

    auto makeStudioDockTitle = [this](QDockWidget* dock, const QString& title, bool closable) {
        auto* bar = new QWidget(dock);
        bar->setObjectName("studioDockTitle");
        bar->setMinimumHeight(28);
        bar->setFixedHeight(28);
        bar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto* lay = new QHBoxLayout(bar);
        lay->setContentsMargins(10, 4, 6, 4);
        lay->setSpacing(4);
        auto* lbl = new QLabel(title.toUpper(), bar);
        lbl->setObjectName("studioDockTitleLabel");
        lbl->setMinimumHeight(18);
        lbl->setAlignment(Qt::AlignVCenter | Qt::AlignLeft);
        lay->addWidget(lbl);
        lay->addStretch();
        if (closable) {
            auto* closeBtn = new QToolButton(bar);
            closeBtn->setObjectName("studioDockCloseBtn");
            closeBtn->setText(QString::fromUtf8("×"));
            closeBtn->setFixedSize(18, 18);
            closeBtn->setToolTip("Close panel");
            closeBtn->setCursor(Qt::PointingHandCursor);
            connect(closeBtn, &QToolButton::clicked, dock, &QDockWidget::close);
            lay->addWidget(closeBtn);
        }
        dock->setTitleBarWidget(bar);
    };

    // === Layer Dock ===
    m_layerDock = new QDockWidget("Layers", this);
    m_layerDock->setObjectName("LayerDock");
    m_layerDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    makeStudioDockTitle(m_layerDock, "Layers", true);
    m_layerDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_layerPanel = new PCBLayerPanel(m_layerDock);

    QWidget* layerContainer = new QWidget(this);
    QVBoxLayout* layerLayout = new QVBoxLayout(layerContainer);
    layerLayout->setContentsMargins(0, 0, 0, 0);
    layerLayout->setSpacing(0);

    m_selectionFilter = new SelectionFilterWidget(this);
    m_selectionFilter->setPCBMode(true);
    connect(m_selectionFilter, &SelectionFilterWidget::filterChanged, this, &MainWindow::onFilterChanged);

    layerLayout->addWidget(m_layerPanel, 1);
    layerLayout->addWidget(m_selectionFilter);

    m_layerDock->setWidget(layerContainer);

    connect(m_layerPanel, &PCBLayerPanel::activeLayerChanged, 
            this, &MainWindow::onActiveLayerChanged);
    connect(m_layerPanel, &PCBLayerPanel::layerVisibilityChanged,
            this, [this](int, bool) { updateGrid(); });

    // === DRC Dock ===
    m_drcDock = new QDockWidget("DRC", this);
    m_drcDock->setObjectName("DRCDock");
    m_drcDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    makeStudioDockTitle(m_drcDock, "Design Rules Check", true);
    m_drcDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_drcPanel = new PCBDRCPanel(m_drcDock);
    m_drcPanel->setScene(m_scene);
    m_drcDock->setWidget(m_drcPanel);

    connect(m_drcPanel, &PCBDRCPanel::violationSelected,
            this, &MainWindow::onDRCViolationSelected);

    // === Properties Dock ===
    m_propertiesDock = new QDockWidget("Properties", this);
    m_propertiesDock->setObjectName("PropertiesDock");
    m_propertiesDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    makeStudioDockTitle(m_propertiesDock, "Properties", true);
    m_propertiesDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    m_propertyEditor = new Flux::PCBPropertyEditor();
    m_propertiesDock->setWidget(m_propertyEditor);

    connect(m_propertyEditor, &Flux::PCBPropertyEditor::propertyChanged, this, &MainWindow::onPropertyChanged);

    // === Gemini Assistant Dock (Lazy-initialized on visibility) ===
    m_geminiDock = new QDockWidget("AI", this);
    m_geminiDock->setObjectName("GeminiDock");
    m_geminiDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    makeStudioDockTitle(m_geminiDock, "AI Co-Pilot", true);
    m_geminiDock->setAllowedAreas(Qt::AllDockWidgetAreas);

    QLabel* placeholder = new QLabel("AI Assistant panel will initialize when opened.", m_geminiDock);
    placeholder->setObjectName("GeminiPlaceholderLabel");
    placeholder->setAlignment(Qt::AlignCenter);
    placeholder->setWordWrap(true);
    placeholder->setStyleSheet(QString("color: %1; padding: 24px;").arg(ThemeManager::theme() ? ThemeManager::theme()->textSecondary().name() : "#94a3b8"));

    m_geminiDock->setWidget(placeholder);

    connect(m_geminiDock, &QDockWidget::visibilityChanged, this, [this](bool visible) {
        if (visible) {
            ensureGeminiPanelInitialized();
        }
    });

    // === Tabify All Right Docks ===
    ensureRightBottomDockTabs();

    // === Left Side: Library ===
    m_libraryDock = new QDockWidget("Parts", this);
    m_libraryDock->setObjectName("LibraryDock");
    m_libraryDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    m_libraryDock->setAllowedAreas(Qt::AllDockWidgetAreas);
    makeStudioDockTitle(m_libraryDock, "Components", true);
    m_componentsPanel = new PCBComponentsWidget(this);
    m_libraryDock->setWidget(m_componentsPanel);
    addDockWidget(Qt::LeftDockWidgetArea, m_libraryDock);

    // === Left Side Tab 2: Design Explorer (Nets & Placed Parts) ===
    m_explorerDock = new QDockWidget("Explorer", this);
    m_explorerDock->setObjectName("DesignExplorerDock");
    m_explorerDock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
    makeStudioDockTitle(m_explorerDock, "Design Explorer", true);
    m_explorerDock->setAllowedAreas(Qt::AllDockWidgetAreas);

    QWidget* expRoot = new QWidget(m_explorerDock);
    expRoot->setObjectName("DesignExplorerRoot");
    QVBoxLayout* expLay = new QVBoxLayout(expRoot);
    expLay->setContentsMargins(6, 6, 6, 6);
    expLay->setSpacing(6);

    QTabWidget* expTabs = new QTabWidget(expRoot);

    // Nets Tab
    QWidget* netsPage = new QWidget(expTabs);
    QVBoxLayout* netsLay = new QVBoxLayout(netsPage);
    netsLay->setContentsMargins(2, 6, 2, 2);
    netsLay->setSpacing(6);
    m_explorerNetsSearch = new QLineEdit(netsPage);
    m_explorerNetsSearch->setPlaceholderText("Filter nets...");
    m_explorerNetsSearch->setClearButtonEnabled(true);
    netsLay->addWidget(m_explorerNetsSearch);

    m_explorerNetsTree = new QTreeWidget(netsPage);
    m_explorerNetsTree->setHeaderLabels({"Net", "Pads", "Traces"});
    m_explorerNetsTree->setRootIsDecorated(false);
    m_explorerNetsTree->setUniformRowHeights(true);
    m_explorerNetsTree->header()->setStretchLastSection(false);
    m_explorerNetsTree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_explorerNetsTree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_explorerNetsTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    netsLay->addWidget(m_explorerNetsTree, 1);

    QPushButton* clearNetHlBtn = new QPushButton("Clear Net Highlight", netsPage);
    connect(clearNetHlBtn, &QPushButton::clicked, this, [this]() {
        m_netHighlightEnabled = false;
        m_highlightedNet.clear();
        clearNetHighlighting();
        if (m_explorerNetsTree) m_explorerNetsTree->clearSelection();
    });
    netsLay->addWidget(clearNetHlBtn);
    expTabs->addTab(netsPage, "Nets");

    connect(m_explorerNetsSearch, &QLineEdit::textChanged, this, [this](const QString& q) {
        if (!m_explorerNetsTree) return;
        const QString needle = q.trimmed();
        for (int i = 0; i < m_explorerNetsTree->topLevelItemCount(); ++i) {
            auto* it = m_explorerNetsTree->topLevelItem(i);
            it->setHidden(!needle.isEmpty() && !it->text(0).contains(needle, Qt::CaseInsensitive));
        }
    });
    connect(m_explorerNetsTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item || !m_scene) return;
        const QString net = item->text(0);
        m_highlightedNet = net;
        m_netHighlightEnabled = true;
        applyNetHighlighting();
        QRectF bounds;
        for (QGraphicsItem* gi : m_scene->items()) {
            if (auto* pi = dynamic_cast<PCBItem*>(gi)) {
                if (pi->netName() == net) {
                    bounds = bounds.isNull() ? pi->sceneBoundingRect() : bounds.united(pi->sceneBoundingRect());
                }
            }
        }
        if (!bounds.isNull() && m_view) m_view->centerOn(bounds.center());
    });
    connect(m_explorerNetsTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        if (!item || !m_scene || !m_view) return;
        const QString net = item->text(0);
        QRectF bounds;
        for (QGraphicsItem* gi : m_scene->items()) {
            if (auto* pi = dynamic_cast<PCBItem*>(gi)) {
                if (pi->netName() == net) {
                    bounds = bounds.isNull() ? pi->sceneBoundingRect() : bounds.united(pi->sceneBoundingRect());
                }
            }
        }
        if (!bounds.isNull()) {
            m_view->fitInView(bounds.adjusted(-5, -5, 5, 5), Qt::KeepAspectRatio);
        }
    });

    // Placed Parts Tab
    QWidget* partsPage = new QWidget(expTabs);
    QVBoxLayout* partsLay = new QVBoxLayout(partsPage);
    partsLay->setContentsMargins(2, 6, 2, 2);
    partsLay->setSpacing(6);
    m_explorerPartsSearch = new QLineEdit(partsPage);
    m_explorerPartsSearch->setPlaceholderText("Filter placed parts...");
    m_explorerPartsSearch->setClearButtonEnabled(true);
    partsLay->addWidget(m_explorerPartsSearch);

    m_explorerPartsTree = new QTreeWidget(partsPage);
    m_explorerPartsTree->setHeaderLabels({"Ref", "Type", "Side"});
    m_explorerPartsTree->setRootIsDecorated(false);
    m_explorerPartsTree->setUniformRowHeights(true);
    m_explorerPartsTree->header()->setStretchLastSection(false);
    m_explorerPartsTree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_explorerPartsTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_explorerPartsTree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    partsLay->addWidget(m_explorerPartsTree, 1);
    expTabs->addTab(partsPage, "Parts");

    connect(m_explorerPartsSearch, &QLineEdit::textChanged, this, [this](const QString& q) {
        if (!m_explorerPartsTree) return;
        const QString needle = q.trimmed();
        for (int i = 0; i < m_explorerPartsTree->topLevelItemCount(); ++i) {
            auto* it = m_explorerPartsTree->topLevelItem(i);
            const bool match = needle.isEmpty()
                || it->text(0).contains(needle, Qt::CaseInsensitive)
                || it->text(1).contains(needle, Qt::CaseInsensitive);
            it->setHidden(!match);
        }
    });
    auto focusPartItem = [this](QTreeWidgetItem* item, bool zoomFit) {
        if (!item || !m_scene || !m_view) return;
        const QString ref = item->text(0);
        for (QGraphicsItem* gi : m_scene->items()) {
            if (auto* comp = dynamic_cast<ComponentItem*>(gi)) {
                if (comp->name() == ref) {
                    m_scene->clearSelection();
                    comp->setSelected(true);
                    if (zoomFit) {
                        m_view->fitInView(comp->sceneBoundingRect().adjusted(-4, -4, 4, 4), Qt::KeepAspectRatio);
                    } else {
                        m_view->centerOn(comp);
                    }
                    break;
                }
            }
        }
    };
    connect(m_explorerPartsTree, &QTreeWidget::itemClicked, this, [focusPartItem](QTreeWidgetItem* item, int) {
        focusPartItem(item, false);
    });
    connect(m_explorerPartsTree, &QTreeWidget::itemDoubleClicked, this, [focusPartItem](QTreeWidgetItem* item, int) {
        focusPartItem(item, true);
    });

    expLay->addWidget(expTabs, 1);

    QHBoxLayout* expFooter = new QHBoxLayout();
    expFooter->setContentsMargins(2, 0, 2, 0);
    m_explorerSummaryLabel = new QLabel("0 parts · 0 nets", expRoot);
    QPushButton* expRefreshBtn = new QPushButton("Refresh", expRoot);
    connect(expRefreshBtn, &QPushButton::clicked, this, &MainWindow::refreshDesignExplorer);
    expFooter->addWidget(m_explorerSummaryLabel, 1);
    expFooter->addWidget(expRefreshBtn);
    expLay->addLayout(expFooter);

    m_explorerDock->setWidget(expRoot);
    addDockWidget(Qt::LeftDockWidgetArea, m_explorerDock);
    tabifyDockWidget(m_libraryDock, m_explorerDock);
    m_libraryDock->raise();

    m_explorerRefreshTimer = new QTimer(this);
    m_explorerRefreshTimer->setSingleShot(true);
    m_explorerRefreshTimer->setInterval(300);
    connect(m_explorerRefreshTimer, &QTimer::timeout, this, &MainWindow::refreshDesignExplorer);
    if (m_scene) {
        connect(m_scene, &QGraphicsScene::changed, this, [this](const QList<QRectF>&) {
            if (m_explorerRefreshTimer && !m_explorerRefreshTimer->isActive()) {
                m_explorerRefreshTimer->start();
            }
        });
    }

    connect(m_componentsPanel, &PCBComponentsWidget::footprintSelected, this, [this](const QString& fpName){
        m_view->setCurrentTool("Component");
        PCBTool* current = m_view->currentTool();
        if (PCBComponentTool* compTool = dynamic_cast<PCBComponentTool*>(current)) {
             compTool->setComponentType(fpName);
             statusBar()->showMessage("Selected component: " + fpName, 3000);
        }

        if (m_toolActions.contains("Component")) {
             m_toolActions["Component"]->setChecked(true);
        }
    });

    connect(m_componentsPanel, &PCBComponentsWidget::footprintCreated, this, &MainWindow::onOpenFootprintEditor);

    connect(m_scene, &QGraphicsScene::selectionChanged, this, [this](){
        if (!m_scene) return;
        QList<QGraphicsItem*> selected = m_scene->selectedItems();
        QList<PCBItem*> pItems;
        for (auto* item : selected) {
            if (auto* pi = dynamic_cast<PCBItem*>(item)) {
                if (dynamic_cast<PCBItem*>(pi->parentItem()) == nullptr || pi->itemType() == PCBItem::PadType) {
                    pItems.append(pi);
                }
            }
        }

        if (!pItems.isEmpty()) {
            m_propertyEditor->setPCBItems(pItems);
            if (m_propertiesDock) {
                m_propertiesDock->show();
                m_propertiesDock->raise();
            }

            // Cross-probing trigger from 2D PCB view to Schematic
            QString refDes;
            QString netName;
            for (auto* pi : pItems) {
                if (auto* comp = dynamic_cast<ComponentItem*>(pi)) {
                    refDes = comp->name().trimmed();
                    if (!refDes.isEmpty()) break;
                } else if (netName.isEmpty() && !pi->netName().trimmed().isEmpty()) {
                    netName = pi->netName().trimmed();
                }
            }
            if (!refDes.isEmpty() || !netName.isEmpty()) {
                SyncManager::instance().pushCrossProbe(refDes, netName);
            }
        } else {
            m_propertyEditor->clear();
        }

        if (m_netHighlightEnabled) {
            applyNetHighlighting();
        }

        updateSelectionQuickInfo(pItems);
    });
}

void MainWindow::createStatusBar() {
    m_coordLabel = new QLabel("X: 0.0mm  Y: 0.0mm");
    m_coordLabel->setFixedWidth(188);
    m_coordLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    m_coordLabel->setStyleSheet("QLabel { padding: 2px 8px; font-weight: 500; font-family: monospace; font-size: 11px; }");
    
    // Grid Size Selector
    m_gridCombo = new QComboBox();
    m_gridCombo->addItem("Grid: 0.01mm", 0.01);
    m_gridCombo->addItem("Grid: 0.05mm", 0.05);
    m_gridCombo->addItem("Grid: 0.1mm", 0.1);
    m_gridCombo->addItem("Grid: 0.25mm", 0.25);
    m_gridCombo->addItem("Grid: 0.5mm", 0.5);
    m_gridCombo->addItem("Grid: 1.0mm", 1.0);
    m_gridCombo->addItem("Grid: 1.27mm", 1.27);
    m_gridCombo->addItem("Grid: 2.54mm", 2.54);
    m_gridCombo->addItem("Grid: 5.0mm", 5.0);
    m_gridCombo->setCurrentIndex(7); // Default to 2.54mm
    m_gridCombo->setToolTip("Select Snap Grid Size");
    m_gridCombo->setObjectName("StatusGridCombo");
    
    connect(m_gridCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index){
        double size = m_gridCombo->itemData(index).toDouble();
        if (m_view) m_view->setGridSize(size);
    });

    // Layer Switcher
    m_layerCombo = new QComboBox();
    for (const auto& layer : PCBLayerManager::instance().layers()) {
        if (layer.isCopperLayer() || layer.type() == PCBLayer::EdgeCuts || layer.isMechanicalLayer()) {
            m_layerCombo->addItem(layer.name(), layer.id());
        }
    }
    m_layerCombo->setObjectName("StatusLayerCombo");
    m_layerCombo->setToolTip("Select Active Routing Layer");
    connect(m_layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index){
        int layerId = m_layerCombo->itemData(index).toInt();
        onActiveLayerChanged(layerId);
        if (m_layerPanel) m_layerPanel->selectLayer(layerId);
    });

    m_layerLabel = new QLabel("Layer:");
    m_layerLabel->setStyleSheet("QLabel { padding: 0 0 0 12px; }");

    m_selectionInfoLabel = new QLabel("Selection: none");
    m_selectionInfoLabel->setMinimumWidth(320);
    m_selectionInfoLabel->setStyleSheet("QLabel { padding: 4px 12px; }");

    // Track Width Quick Preset Selector
    QComboBox* widthCombo = new QComboBox();
    widthCombo->addItem("Trace: 0.15mm (Signal)", 0.15);
    widthCombo->addItem("Trace: 0.25mm (Std)", 0.25);
    widthCombo->addItem("Trace: 0.50mm (Medium)", 0.50);
    widthCombo->addItem("Trace: 1.00mm (Power)", 1.00);
    widthCombo->addItem("Trace: 2.00mm (High Power)", 2.00);
    widthCombo->setCurrentIndex(1);
    widthCombo->setToolTip("Quick Track Width Selection");
    widthCombo->setObjectName("StatusWidthCombo");
    connect(widthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, widthCombo](int index){
        double w = widthCombo->itemData(index).toDouble();
        if (m_view && m_view->currentTool()) {
            m_view->currentTool()->setToolProperty("Width (mm)", w);
        }
    });

    // Via Size Quick Preset Selector
    QComboBox* viaCombo = new QComboBox();
    viaCombo->addItem("Via: 0.6 / 0.3 mm (Micro)", QPointF(0.6, 0.3));
    viaCombo->addItem("Via: 0.8 / 0.4 mm (Std)", QPointF(0.8, 0.4));
    viaCombo->addItem("Via: 1.0 / 0.5 mm (Large)", QPointF(1.0, 0.5));
    viaCombo->addItem("Via: 1.2 / 0.6 mm (Power)", QPointF(1.2, 0.6));
    viaCombo->setCurrentIndex(1);
    viaCombo->setToolTip("Quick Via Diameter & Drill Selection");
    viaCombo->setObjectName("StatusViaCombo");
    connect(viaCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, viaCombo](int index){
        QPointF sizes = viaCombo->itemData(index).toPointF();
        if (m_view && m_view->currentTool()) {
            m_view->currentTool()->setToolProperty("Via Diameter (mm)", sizes.x());
            m_view->currentTool()->setToolProperty("Via Drill (mm)", sizes.y());
        }
    });

    statusBar()->addWidget(m_coordLabel);
    statusBar()->addWidget(createStatusSeparator());
    statusBar()->addPermanentWidget(m_gridCombo);
    statusBar()->addPermanentWidget(widthCombo);
    statusBar()->addPermanentWidget(viaCombo);
    statusBar()->addWidget(createStatusSeparator());
    statusBar()->addPermanentWidget(m_layerLabel);
    statusBar()->addPermanentWidget(m_layerCombo);
    statusBar()->addWidget(createStatusSeparator());
    statusBar()->addPermanentWidget(m_selectionInfoLabel, 1);
    statusBar()->addWidget(createStatusSeparator());

    m_ratsnestLabel = new QLabel("Unrouted: 0");
    m_ratsnestLabel->setObjectName("StatusRatsnestLabel");
    m_ratsnestLabel->setToolTip("Unrouted airwires (ratsnest connections)");
    statusBar()->addPermanentWidget(m_ratsnestLabel);
    statusBar()->addWidget(createStatusSeparator());

    m_unitsBtn = new QPushButton("mm");
    m_unitsBtn->setFlat(true);
    m_unitsBtn->setCursor(Qt::PointingHandCursor);
    m_unitsBtn->setObjectName("StatusUnitsBtn");
    m_unitsBtn->setToolTip("Switch display units between mm and mil");
    connect(m_unitsBtn, &QPushButton::clicked, this, [this]() {
        if (!m_view) return;
        const bool nextMil = !m_view->displayMil();
        m_view->setDisplayMil(nextMil);
        m_unitsBtn->setText(nextMil ? "mil" : "mm");
    });
    statusBar()->addPermanentWidget(m_unitsBtn);
    statusBar()->addWidget(createStatusSeparator());

    QPushButton* themeBtn = new QPushButton("Theme");
    themeBtn->setFlat(true);
    themeBtn->setCursor(Qt::PointingHandCursor);
    themeBtn->setObjectName("StatusThemeBtn");
    connect(themeBtn, &QPushButton::clicked, this, []() {
        auto& tm = ThemeManager::instance();
        if (tm.currentTheme()->type() == PCBTheme::Engineering) tm.setTheme(PCBTheme::Dark);
        else if (tm.currentTheme()->type() == PCBTheme::Dark) tm.setTheme(PCBTheme::Light);
        else tm.setTheme(PCBTheme::Engineering);
    });
    statusBar()->addPermanentWidget(themeBtn);
}

void MainWindow::updateSelectionQuickInfo(const QList<PCBItem*>& items) {
    if (!m_selectionInfoLabel) {
        return;
    }

    if (items.isEmpty()) {
        m_selectionInfoLabel->setText("Selection: none");
        return;
    }

    if (items.size() == 1 && items.first()) {
        m_selectionInfoLabel->setText(selectionQuickInfoText(items.first()));
        return;
    }

    QMap<QString, int> typeCounts;
    for (PCBItem* item : items) {
        if (item) {
            typeCounts[item->itemTypeName()] += 1;
        }
    }

    QStringList parts;
    for (auto it = typeCounts.cbegin(); it != typeCounts.cend(); ++it) {
        parts << QString("%1 %2").arg(it.value()).arg(it.key());
    }

    m_selectionInfoLabel->setText(QString("Selection: %1 item(s) | %2")
        .arg(items.size())
        .arg(parts.join(", ")));
}

QString MainWindow::selectionQuickInfoText(PCBItem* item) const {
    if (!item) {
        return "Selection: none";
    }

    auto layerNameFor = [](int layerId) -> QString {
        if (PCBLayer* layer = PCBLayerManager::instance().layer(layerId)) {
            return layer->name();
        }
        return QString("Layer %1").arg(layerId);
    };
    auto fmt = [](double value) -> QString {
        return QString::number(value, 'f', 2);
    };

    const QString layerName = layerNameFor(item->layer());

    if (auto* trace = dynamic_cast<TraceItem*>(item)) {
        const double length = QLineF(trace->startPoint(), trace->endPoint()).length();
        return QString("Trace | L: %1 mm | W: %2 mm | Layer: %3")
            .arg(fmt(length))
            .arg(fmt(trace->width()))
            .arg(layerName);
    }

    if (auto* shape = dynamic_cast<PCBShapeItem*>(item)) {
        const QSizeF size = shape->sizeMm();
        QString text = QString("%1 | W: %2 mm | H: %3 mm | Stroke: %4 mm | Layer: %5")
            .arg(shape->shapeKindName())
            .arg(fmt(size.width()))
            .arg(fmt(size.height()))
            .arg(fmt(shape->strokeWidth()))
            .arg(layerName);
        if (shape->shapeKind() == PCBShapeItem::ShapeKind::Arc) {
            text += QString(" | Start: %1° | Span: %2°")
                .arg(fmt(shape->startAngleDeg()))
                .arg(fmt(shape->spanAngleDeg()));
        }
        return text;
    }

    if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
        const QRectF bounds = pour->polygon().boundingRect();
        return QString("Shape | W: %1 mm | H: %2 mm | Clearance: %3 mm | Layer: %4")
            .arg(fmt(bounds.width()))
            .arg(fmt(bounds.height()))
            .arg(fmt(pour->clearance()))
            .arg(layerName);
    }

    if (auto* image = dynamic_cast<PCBImageItem*>(item)) {
        const QSizeF size = image->sizeMm();
        return QString("Image | W: %1 mm | H: %2 mm | Layer: %3")
            .arg(fmt(size.width()))
            .arg(fmt(size.height()))
            .arg(layerName);
    }

    if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
        const QSizeF size = comp->size();
        return QString("Component %1 | W: %2 mm | H: %3 mm | Layer: %4")
            .arg(comp->componentType())
            .arg(fmt(size.width()))
            .arg(fmt(size.height()))
            .arg(layerName);
    }

    if (auto* pad = dynamic_cast<PadItem*>(item)) {
        const QSizeF size = pad->size();
        return QString("Pad | W: %1 mm | H: %2 mm | Drill: %3 mm | Layer: %4")
            .arg(fmt(size.width()))
            .arg(fmt(size.height()))
            .arg(fmt(pad->drillSize()))
            .arg(layerName);
    }

    if (auto* via = dynamic_cast<ViaItem*>(item)) {
        return QString("Via | Dia: %1 mm | Drill: %2 mm | %3-%4")
            .arg(fmt(via->diameter()))
            .arg(fmt(via->drillSize()))
            .arg(layerNameFor(via->startLayer()))
            .arg(layerNameFor(via->endLayer()));
    }

    return QString("%1 | Layer: %2").arg(item->itemTypeName()).arg(layerName);
}

QWidget* MainWindow::createStatusSeparator() {
    QFrame* separator = new QFrame();
    separator->setFrameShape(QFrame::NoFrame);
    separator->setFixedWidth(1);
    bool isDark = (ThemeManager::theme() && ThemeManager::theme()->type() != PCBTheme::Light);
    QString sepColor = isDark ? "#3f3f46" : "#d1d5db";
    separator->setObjectName("StatusSeparator");
    separator->setStyleSheet(QString("QFrame { background-color: %1; margin: 4px 8px; border: none; }").arg(sepColor));
    return separator;
}


QIcon MainWindow::getThemeIcon(const QString& path) {
    QIcon icon(path);
    if (!ThemeManager::theme()) return icon;

    // List of icons that should keep their original multi-color design
    static const QStringList multiColorIcons = {
        "probe", "ammeter", "voltmeter", "power_meter", "scissor", "n-v-probe", "p-v-probe"
    };

    bool isMultiColor = false;
    for (const auto& tag : multiColorIcons) {
        if (path.contains(tag, Qt::CaseInsensitive)) {
            isMultiColor = true;
            break;
        }
    }

    if (isMultiColor) {
        return icon;
    }

    // Tint monochrome icons for the active theme so they remain visible on both
    // light and dark backgrounds.
    QPixmap pixmap = icon.pixmap(QSize(64, 64));
    if (pixmap.isNull()) return icon;

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), ThemeManager::theme()->textColor());
    painter.end();
    pixmap.setDevicePixelRatio(2.0);
    return QIcon(pixmap);
}

QIcon MainWindow::createPCBIcon(const QString& name) {
    QPixmap pixmap(64, 64);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    QColor color = Qt::white;
    if (ThemeManager::theme()) {
        color = ThemeManager::theme()->textColor();
    }
    const QColor accent = ThemeManager::theme() ? ThemeManager::theme()->accentColor() : color;
    QPen pen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    painter.setPen(pen);

    if (name == "Align Left") {
        painter.drawLine(5, 5, 5, 27);
        painter.drawRoundedRect(9, 8, 10, 5, 1.5, 1.5);
        painter.drawRoundedRect(9, 17, 18, 5, 1.5, 1.5);
    } else if (name == "Align Right") {
        painter.drawLine(27, 5, 27, 27);
        painter.drawRoundedRect(13, 8, 10, 5, 1.5, 1.5);
        painter.drawRoundedRect(5, 17, 18, 5, 1.5, 1.5);
    } else if (name == "Align Top") {
        painter.drawLine(5, 5, 27, 5);
        painter.drawRoundedRect(8, 9, 5, 10, 1.5, 1.5);
        painter.drawRoundedRect(17, 9, 5, 18, 1.5, 1.5);
    } else if (name == "Align Bottom") {
        painter.drawLine(5, 27, 27, 27);
        painter.drawRoundedRect(8, 13, 5, 10, 1.5, 1.5);
        painter.drawRoundedRect(17, 5, 5, 18, 1.5, 1.5);
    } else if (name == "Center X") {
        painter.setPen(QPen(color, 1.5, Qt::DashLine, Qt::RoundCap));
        painter.drawLine(16, 4, 16, 28);
        painter.setPen(pen);
        painter.drawRoundedRect(10, 8, 12, 5, 1.5, 1.5);
        painter.drawRoundedRect(6, 18, 20, 5, 1.5, 1.5);
    } else if (name == "Center Y") {
        painter.setPen(QPen(color, 1.5, Qt::DashLine, Qt::RoundCap));
        painter.drawLine(4, 16, 28, 16);
        painter.setPen(pen);
        painter.drawRoundedRect(8, 10, 5, 12, 1.5, 1.5);
        painter.drawRoundedRect(18, 6, 5, 20, 1.5, 1.5);
    } else if (name == "Distribute H") {
        painter.drawLine(5, 5, 5, 27);
        painter.drawLine(27, 5, 27, 27);
        painter.drawRoundedRect(10, 11, 4, 10, 1.2, 1.2);
        painter.drawRoundedRect(18, 11, 4, 10, 1.2, 1.2);
    } else if (name == "Distribute V") {
        painter.drawLine(5, 5, 27, 5);
        painter.drawLine(5, 27, 27, 27);
        painter.drawRoundedRect(11, 10, 10, 4, 1.2, 1.2);
        painter.drawRoundedRect(11, 18, 10, 4, 1.2, 1.2);
    } else if (name == "High Contrast") {
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QRectF(6, 6, 20, 20));
        painter.setBrush(color);
        painter.drawPie(QRectF(6, 6, 20, 20), 90 * 16, 180 * 16);
    } else if (name == "Panel Sidebar Left") {
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawRoundedRect(QRectF(5, 7, 7, 18), 2.0, 2.0);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(5, 7, 22, 18), 2.5, 2.5);
        painter.drawLine(12, 7, 12, 25);
    } else if (name == "Panel Bottom") {
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawRoundedRect(QRectF(5, 19, 22, 6), 2.0, 2.0);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(5, 7, 22, 18), 2.5, 2.5);
        painter.drawLine(5, 19, 27, 19);
    } else if (name == "Panel Sidebar Right") {
        painter.setPen(Qt::NoPen);
        painter.setBrush(accent);
        painter.drawRoundedRect(QRectF(20, 7, 7, 18), 2.0, 2.0);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(5, 7, 22, 18), 2.5, 2.5);
        painter.drawLine(20, 7, 20, 25);
    } else {
        painter.drawText(QRect(0, 0, 32, 32), Qt::AlignCenter, name.left(1));
    }

    return QIcon(pixmap);
}

static void clearToolbarWidgets(QToolBar* tb) {
    if (!tb) return;
    const QList<QAction*> acts = tb->actions();
    for (QAction* act : acts) {
        if (auto* wa = qobject_cast<QWidgetAction*>(act)) {
            if (QWidget* w = wa->defaultWidget()) {
                w->hide();
                w->deleteLater();
            }
        }
    }
    tb->clear();
}

void MainWindow::updateOptionsBar(const QString& toolName) {
    if (!m_optionsToolbar) return;
    
    // Sync toolbar buttons visually
    if (m_toolActions.contains(toolName)) {
        m_toolActions[toolName]->setChecked(true);
    }
    
    clearToolbarWidgets(m_optionsToolbar);
    
    QLabel* title = new QLabel("<b>" + toolName.toUpper() + " SETTINGS:</b>  ");
    const QString optAccent = ThemeManager::theme() ? (ThemeManager::theme()->type() == PCBTheme::Light ? ThemeManager::theme()->accentColor().name() : ThemeManager::theme()->accentHover().name()) : "#3b82f6";
    title->setStyleSheet(QString("color: %1; margin-right: 5px;").arg(optAccent));
    m_optionsToolbar->addWidget(title);

    if (!m_view || !m_view->currentTool()) return;

    if (toolName == "Trace") {
        PCBTool* tool = m_view->currentTool();
        double currentWidth = tool->toolProperties().value("Trace Width (mm)", 0.25).toDouble();
        int currentLayer = tool->toolProperties().value("Active Layer", 0).toInt();

        m_optionsToolbar->addWidget(new QLabel("Width: "));
        QDoubleSpinBox* widthSpin = new QDoubleSpinBox();
        widthSpin->setRange(0.05, 10.0);
        widthSpin->setSingleStep(0.05);
        widthSpin->setValue(currentWidth);
        widthSpin->setSuffix(" mm");
        m_optionsToolbar->addWidget(widthSpin);
        
        connect(widthSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double val){
            if (m_view && m_view->currentTool()) {
                m_view->currentTool()->setToolProperty("Trace Width (mm)", val);
                // If we have items selected, apply to them too
                if (!m_scene->selectedItems().isEmpty()) {
                    onPropertyChanged("Width (mm)", val);
                }
            }
        });
        
        m_optionsToolbar->addSeparator();
        
        m_optionsToolbar->addWidget(new QLabel("Layer: "));
        QComboBox* layerCombo = new QComboBox();
        layerCombo->addItems({"Top Copper", "Bottom Copper"});
        layerCombo->setCurrentIndex(currentLayer);
        m_optionsToolbar->addWidget(layerCombo);
        
        connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx){
            onActiveLayerChanged(idx);
            if (m_layerPanel) m_layerPanel->selectLayer(idx);
            // If we have items selected, apply to them too
            if (!m_scene->selectedItems().isEmpty()) {
                onPropertyChanged("Layer", idx);
            }
        });
        
        m_optionsToolbar->addSeparator();
        
        m_optionsToolbar->addWidget(new QLabel("Mode: "));
        QComboBox* modeCombo = new QComboBox();
        modeCombo->addItems({"45 Degree", "90 Degree", "Free"});
        m_optionsToolbar->addWidget(modeCombo);

        m_optionsToolbar->addSeparator();
        
        QCheckBox* shoveCheck = new QCheckBox("Shove Traces");
        bool isShoveEnabled = tool->toolProperties().value("Enable Shoving", true).toBool();
        shoveCheck->setChecked(isShoveEnabled);
        m_optionsToolbar->addWidget(shoveCheck);
        connect(shoveCheck, &QCheckBox::toggled, this, [tool](bool checked){
            tool->setToolProperty("Enable Shoving", checked);
        });
    } 
    else if (toolName == "Pad") {
        m_optionsToolbar->addWidget(new QLabel("Size X: "));
        QDoubleSpinBox* sx = new QDoubleSpinBox();
        sx->setRange(0.1, 10.0);
        sx->setValue(1.5);
        m_optionsToolbar->addWidget(sx);
        
        m_optionsToolbar->addWidget(new QLabel("Size Y: "));
        QDoubleSpinBox* sy = new QDoubleSpinBox();
        sy->setRange(0.1, 10.0);
        sy->setValue(1.5);
        m_optionsToolbar->addWidget(sy);
        
        m_optionsToolbar->addSeparator();
        
        m_optionsToolbar->addWidget(new QLabel("Shape: "));
        QComboBox* shape = new QComboBox();
        shape->addItems({"Rect", "Round", "Oval"});
        m_optionsToolbar->addWidget(shape);
    }
    else if (toolName == "Via") {
        m_optionsToolbar->addWidget(new QLabel("Diameter: "));
        QDoubleSpinBox* d = new QDoubleSpinBox();
        d->setRange(0.1, 5.0);
        d->setValue(0.6);
        m_optionsToolbar->addWidget(d);
        
        m_optionsToolbar->addWidget(new QLabel("Drill: "));
        QDoubleSpinBox* dr = new QDoubleSpinBox();
        dr->setRange(0.1, 5.0);
        dr->setValue(0.3);
        m_optionsToolbar->addWidget(dr);
    }
    else if (toolName == "Length Tuning") {
        PCBTool* tool = m_view->currentTool();
        double currentTarget = tool->toolProperties().value("Target Length (mm)", 50.0).toDouble();
        double currentAmp = tool->toolProperties().value("Amplitude (mm)", 2.0).toDouble();

        m_optionsToolbar->addWidget(new QLabel("Target: "));
        QDoubleSpinBox* targetSpin = new QDoubleSpinBox();
        targetSpin->setRange(1.0, 1000.0);
        targetSpin->setValue(currentTarget);
        targetSpin->setSuffix(" mm");
        m_optionsToolbar->addWidget(targetSpin);
        connect(targetSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [tool](double val){
            tool->setToolProperty("Target Length (mm)", val);
        });

        m_optionsToolbar->addSeparator();

        m_optionsToolbar->addWidget(new QLabel("Amplitude: "));
        QDoubleSpinBox* ampSpin = new QDoubleSpinBox();
        ampSpin->setRange(0.1, 20.0);
        ampSpin->setValue(currentAmp);
        ampSpin->setSuffix(" mm");
        m_optionsToolbar->addWidget(ampSpin);
        connect(ampSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [tool](double val){
            tool->setToolProperty("Amplitude (mm)", val);
        });
    }
    else if (toolName == "Rectangle" || toolName == "Filled Zone" || toolName == "Polygon Pour") {
        PCBTool* tool = m_view->currentTool();
        int currentLayer = tool->toolProperties().value("Active Layer", 0).toInt();

        m_optionsToolbar->addWidget(new QLabel("Layer: "));
        QComboBox* layerCombo = new QComboBox();
        
        // Add all available layers
        for (const auto& layer : PCBLayerManager::instance().layers()) {
            layerCombo->addItem(layer.name(), layer.id());
        }
        
        // Set current selection
        int initialIdx = layerCombo->findData(currentLayer);
        if (initialIdx != -1) layerCombo->setCurrentIndex(initialIdx);
        
        m_optionsToolbar->addWidget(layerCombo);
        
        connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, tool, layerCombo](int index){
            int layerId = layerCombo->itemData(index).toInt();
            tool->setToolProperty("Active Layer", layerId);
            
            // Also sync active layer global state if user expects it to follow
            onActiveLayerChanged(layerId);
            if (m_layerPanel) m_layerPanel->selectLayer(layerId);
        });

        if (toolName == "Filled Zone" || toolName == "Polygon Pour") {
            m_optionsToolbar->addSeparator();
            m_optionsToolbar->addWidget(new QLabel("Net: "));
            QLineEdit* netEdit = new QLineEdit(tool->toolProperties().value("Net Name", "GND").toString());
            netEdit->setMaximumWidth(80);
            m_optionsToolbar->addWidget(netEdit);
            connect(netEdit, &QLineEdit::textChanged, this, [tool](const QString& text){
                tool->setToolProperty("Net Name", text);
            });

            m_optionsToolbar->addSeparator();
            m_optionsToolbar->addWidget(new QLabel("Clearance: "));
            QDoubleSpinBox* clearSpin = new QDoubleSpinBox();
            clearSpin->setRange(0.05, 5.0);
            clearSpin->setSingleStep(0.05);
            clearSpin->setValue(tool->toolProperties().value("Clearance (mm)", 0.3).toDouble());
            m_optionsToolbar->addWidget(clearSpin);
            connect(clearSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [tool](double val){
                tool->setToolProperty("Clearance (mm)", val);
            });
        }
    }
    else if (toolName == "Line" || toolName == "Circle" || toolName == "Arc") {
        PCBTool* tool = m_view->currentTool();
        int currentLayer = tool->toolProperties().value("Active Layer", 0).toInt();
        double stroke = tool->toolProperties().value("Stroke Width (mm)", 0.25).toDouble();

        m_optionsToolbar->addWidget(new QLabel("Layer: "));
        QComboBox* layerCombo = new QComboBox();
        for (const auto& layer : PCBLayerManager::instance().layers()) {
            layerCombo->addItem(layer.name(), layer.id());
        }
        int initialIdx = layerCombo->findData(currentLayer);
        if (initialIdx != -1) layerCombo->setCurrentIndex(initialIdx);
        m_optionsToolbar->addWidget(layerCombo);
        connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, tool, layerCombo](int index){
            int layerId = layerCombo->itemData(index).toInt();
            tool->setToolProperty("Active Layer", layerId);
            onActiveLayerChanged(layerId);
            if (m_layerPanel) m_layerPanel->selectLayer(layerId);
            if (!m_scene->selectedItems().isEmpty()) onPropertyChanged("Layer", layerId);
        });

        m_optionsToolbar->addSeparator();
        m_optionsToolbar->addWidget(new QLabel("Stroke: "));
        QDoubleSpinBox* strokeSpin = new QDoubleSpinBox();
        strokeSpin->setRange(0.05, 10.0);
        strokeSpin->setSingleStep(0.05);
        strokeSpin->setValue(stroke);
        strokeSpin->setSuffix(" mm");
        m_optionsToolbar->addWidget(strokeSpin);
        connect(strokeSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, tool](double val){
            tool->setToolProperty("Stroke Width (mm)", val);
            if (!m_scene->selectedItems().isEmpty()) onPropertyChanged("Shape Stroke Width (mm)", val);
        });

        if (toolName == "Arc") {
            m_optionsToolbar->addSeparator();
            m_optionsToolbar->addWidget(new QLabel("Start: "));
            QDoubleSpinBox* startSpin = new QDoubleSpinBox();
            startSpin->setRange(-360.0, 360.0);
            startSpin->setValue(tool->toolProperties().value("Arc Start Angle (deg)", 0.0).toDouble());
            m_optionsToolbar->addWidget(startSpin);
            connect(startSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [tool](double val){
                tool->setToolProperty("Arc Start Angle (deg)", val);
            });

            m_optionsToolbar->addWidget(new QLabel("Span: "));
            QDoubleSpinBox* spanSpin = new QDoubleSpinBox();
            spanSpin->setRange(-360.0, 360.0);
            spanSpin->setValue(tool->toolProperties().value("Arc Span Angle (deg)", 180.0).toDouble());
            m_optionsToolbar->addWidget(spanSpin);
            connect(spanSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [tool](double val){
                tool->setToolProperty("Arc Span Angle (deg)", val);
            });
        }
    }
    else if (toolName == "Select") {
        m_optionsToolbar->addWidget(new QLabel("Select footprints and traces to edit properties."));
    }
    else {
        m_optionsToolbar->addWidget(new QLabel("Ready."));
    }

    QWidget* spacer = new QWidget();
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_optionsToolbar->addWidget(spacer);
}

void MainWindow::updatePropertyBar() {
    if (!m_propertyBar || !m_scene) return;

    clearToolbarWidgets(m_propertyBar);
    QList<QGraphicsItem*> selected = m_scene->selectedItems();

    if (selected.isEmpty()) {
        m_propertyBar->addWidget(new QLabel(" NO SELECTION"));
        return;
    }

    if (selected.size() == 1) {
        PCBItem* pItem = dynamic_cast<PCBItem*>(selected.first());
        if (!pItem) return;

        if (pItem->itemType() == PCBItem::TraceType) {
            TraceItem* trace = static_cast<TraceItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(" TRACE: "));

            m_propertyBar->addWidget(new QLabel(" Width:"));
            QDoubleSpinBox* wSpin = new QDoubleSpinBox();
            wSpin->setRange(0.1, 10.0);
            wSpin->setSingleStep(0.05);
            wSpin->setValue(trace->width());
            connect(wSpin, &QDoubleSpinBox::valueChanged, this, [this, trace](double val) {
                onPropertyChanged("Width (mm)", val);
            });
            m_propertyBar->addWidget(wSpin);

            m_propertyBar->addWidget(new QLabel(" Net:"));
            QLineEdit* netEdit = new QLineEdit(trace->netName());
            netEdit->setMaximumWidth(100);
            connect(netEdit, &QLineEdit::editingFinished, this, [this, trace, netEdit]() {
                onPropertyChanged("Net", netEdit->text());
            });
            m_propertyBar->addWidget(netEdit);

            m_propertyBar->addWidget(new QLabel(" Layer:"));
            QComboBox* layerCombo = new QComboBox();
            for (const auto& layer : PCBLayerManager::instance().layers()) {
                layerCombo->addItem(layer.name(), layer.id());
            }
            layerCombo->setCurrentIndex(layerCombo->findData(trace->layer()));
            connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, trace, layerCombo](int index){
                onPropertyChanged("Layer", layerCombo->itemData(index).toInt());
            });
            m_propertyBar->addWidget(layerCombo);

        } else if (pItem->itemType() == PCBItem::ViaType) {
            ViaItem* via = static_cast<ViaItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(" VIA: "));

            m_propertyBar->addWidget(new QLabel(" Outer:"));
            QDoubleSpinBox* dSpin = new QDoubleSpinBox();
            dSpin->setRange(0.2, 5.0);
            dSpin->setValue(via->diameter());
            connect(dSpin, &QDoubleSpinBox::valueChanged, this, [this, via](double val) {
                onPropertyChanged("Diameter (mm)", val);
            });
            m_propertyBar->addWidget(dSpin);

            m_propertyBar->addWidget(new QLabel(" Drill:"));
            QDoubleSpinBox* drSpin = new QDoubleSpinBox();
            drSpin->setRange(0.1, 4.0);
            drSpin->setValue(via->drillSize());
            connect(drSpin, &QDoubleSpinBox::valueChanged, this, [this, via](double val) {
                onPropertyChanged("Drill Size (mm)", val);
            });
            m_propertyBar->addWidget(drSpin);

            m_propertyBar->addWidget(new QLabel(" Net:"));
            QLineEdit* netEdit = new QLineEdit(via->netName());
            netEdit->setMaximumWidth(100);
            connect(netEdit, &QLineEdit::editingFinished, this, [this, via, netEdit]() {
                onPropertyChanged("Net", netEdit->text());
            });
            m_propertyBar->addWidget(netEdit);

        } else if (pItem->itemType() == PCBItem::ComponentType) {
            ComponentItem* comp = static_cast<ComponentItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(" COMPONENT: "));

            m_propertyBar->addWidget(new QLabel(" Ref:"));
            QLineEdit* refEdit = new QLineEdit(comp->name());
            refEdit->setMaximumWidth(80);
            connect(refEdit, &QLineEdit::editingFinished, this, [this, comp, refEdit]() {
                onPropertyChanged("Name", refEdit->text());
            });
            m_propertyBar->addWidget(refEdit);

            m_propertyBar->addWidget(new QLabel(" Rot:"));
            QDoubleSpinBox* rotSpin = new QDoubleSpinBox();
            rotSpin->setRange(-360, 360);
            rotSpin->setValue(comp->rotation());
            connect(rotSpin, &QDoubleSpinBox::valueChanged, this, [this, comp](double val) {
                onPropertyChanged("Rotation (deg)", val);
            });
            m_propertyBar->addWidget(rotSpin);

            m_propertyBar->addWidget(new QLabel(" Layer:"));
            QComboBox* layerCombo = new QComboBox();
            layerCombo->addItem("Top", 0);
            layerCombo->addItem("Bottom", 1);
            layerCombo->setCurrentIndex(comp->layer() == 0 ? 0 : 1);
            connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, comp, layerCombo](int index){
                onPropertyChanged("Layer", layerCombo->itemData(index).toInt());
            });
            m_propertyBar->addWidget(layerCombo);

        } else if (pItem->itemType() == PCBItem::CopperPourType) {
            CopperPourItem* pour = static_cast<CopperPourItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(" SHAPE/POUR: "));

            m_propertyBar->addWidget(new QLabel(" Layer:"));
            QComboBox* layerCombo = new QComboBox();
            for (const auto& layer : PCBLayerManager::instance().layers()) {
                layerCombo->addItem(layer.name(), layer.id());
            }
            layerCombo->setCurrentIndex(layerCombo->findData(pour->layer()));
            connect(layerCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, pour, layerCombo](int index){
                onPropertyChanged("Layer", layerCombo->itemData(index).toInt());
            });
            m_propertyBar->addWidget(layerCombo);

            m_propertyBar->addWidget(new QLabel(" Net:"));
            QLineEdit* netEdit = new QLineEdit(pour->netName());
            netEdit->setMaximumWidth(80);
            connect(netEdit, &QLineEdit::editingFinished, this, [this, pour, netEdit]() {
                onPropertyChanged("Net", netEdit->text());
            });
            m_propertyBar->addWidget(netEdit);

            m_propertyBar->addWidget(new QLabel(" Clearance:"));
            QDoubleSpinBox* cSpin = new QDoubleSpinBox();
            cSpin->setRange(0.0, 5.0);
            cSpin->setSingleStep(0.05);
            cSpin->setValue(pour->clearance());
            connect(cSpin, &QDoubleSpinBox::valueChanged, this, [this, pour](double val) {
                onPropertyChanged("Clearance (mm)", val);
            });
            m_propertyBar->addWidget(cSpin);

        } else if (pItem->itemType() == PCBItem::ShapeType) {
            PCBShapeItem* shape = static_cast<PCBShapeItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(QString(" %1: ").arg(shape->shapeKindName().toUpper())));

            m_propertyBar->addWidget(new QLabel(" W:"));
            QDoubleSpinBox* wSpin = new QDoubleSpinBox();
            wSpin->setRange(0.2, 1000.0);
            wSpin->setValue(shape->sizeMm().width());
            connect(wSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
                onPropertyChanged("Shape Width (mm)", val);
            });
            m_propertyBar->addWidget(wSpin);

            m_propertyBar->addWidget(new QLabel(" H:"));
            QDoubleSpinBox* hSpin = new QDoubleSpinBox();
            hSpin->setRange(0.2, 1000.0);
            hSpin->setValue(shape->sizeMm().height());
            connect(hSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
                onPropertyChanged("Shape Height (mm)", val);
            });
            m_propertyBar->addWidget(hSpin);

            m_propertyBar->addWidget(new QLabel(" Stroke:"));
            QDoubleSpinBox* sSpin = new QDoubleSpinBox();
            sSpin->setRange(0.05, 10.0);
            sSpin->setSingleStep(0.05);
            sSpin->setValue(shape->strokeWidth());
            connect(sSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
                onPropertyChanged("Shape Stroke Width (mm)", val);
            });
            m_propertyBar->addWidget(sSpin);

            if (shape->shapeKind() == PCBShapeItem::ShapeKind::Arc) {
                m_propertyBar->addWidget(new QLabel(" Start:"));
                QDoubleSpinBox* startSpin = new QDoubleSpinBox();
                startSpin->setRange(-360.0, 360.0);
                startSpin->setValue(shape->startAngleDeg());
                connect(startSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
                    onPropertyChanged("Arc Start Angle (deg)", val);
                });
                m_propertyBar->addWidget(startSpin);

                m_propertyBar->addWidget(new QLabel(" Span:"));
                QDoubleSpinBox* spanSpin = new QDoubleSpinBox();
                spanSpin->setRange(-360.0, 360.0);
                spanSpin->setValue(shape->spanAngleDeg());
                connect(spanSpin, &QDoubleSpinBox::valueChanged, this, [this](double val) {
                    onPropertyChanged("Arc Span Angle (deg)", val);
                });
                m_propertyBar->addWidget(spanSpin);
            }

        } else if (pItem->itemType() == PCBItem::PadType) {
            PadItem* pad = static_cast<PadItem*>(pItem);
            m_propertyBar->addWidget(new QLabel(QString(" PAD (%1)").arg(pad->padShape())));
            m_propertyBar->addWidget(new QLabel(" Net:"));
            QLineEdit* netEdit = new QLineEdit(pad->netName());
            netEdit->setMaximumWidth(100);
            connect(netEdit, &QLineEdit::editingFinished, this, [this, pad, netEdit]() {
                onPropertyChanged("Net", netEdit->text());
            });
            m_propertyBar->addWidget(netEdit);
        }
    } else {
        m_propertyBar->addWidget(new QLabel(QString(" MULTI-SELECTION (%1 items)").arg(selected.size())));
    }
}


void MainWindow::refreshDesignExplorer() {
    if (!m_scene) return;
    struct NetStats { int pads = 0; int traces = 0; };
    QMap<QString, NetStats> netMap;
    struct PartRow { QString ref; QString type; QString side; };
    QList<PartRow> parts;
    int airwires = 0;

    for (QGraphicsItem* gi : m_scene->items()) {
        if (dynamic_cast<RatsnestItem*>(gi)) {
            ++airwires;
            continue;
        }
        if (auto* comp = dynamic_cast<ComponentItem*>(gi)) {
            const QString t = comp->componentType().isEmpty() ? comp->value() : comp->componentType();
            const QString side = (comp->layer() == 1) ? QStringLiteral("Bot") : QStringLiteral("Top");
            parts.append({comp->name(), t, side});
            continue;
        }
        if (auto* pad = dynamic_cast<PadItem*>(gi)) {
            const QString net = pad->netName().trimmed();
            if (!net.isEmpty() && net != "No Net") netMap[net].pads += 1;
            continue;
        }
        if (auto* tr = dynamic_cast<TraceItem*>(gi)) {
            const QString net = tr->netName().trimmed();
            if (!net.isEmpty() && net != "No Net") netMap[net].traces += 1;
            continue;
        }
    }

    if (m_explorerNetsTree) {
        m_explorerNetsTree->blockSignals(true);
        m_explorerNetsTree->clear();
        for (auto it = netMap.cbegin(); it != netMap.cend(); ++it) {
            auto* row = new QTreeWidgetItem(m_explorerNetsTree);
            row->setText(0, it.key());
            row->setText(1, QString::number(it.value().pads));
            row->setText(2, QString::number(it.value().traces));
        }
        m_explorerNetsTree->blockSignals(false);
    }

    std::sort(parts.begin(), parts.end(), [](const PartRow& a, const PartRow& b) {
        return a.ref.localeAwareCompare(b.ref) < 0;
    });
    if (m_explorerPartsTree) {
        m_explorerPartsTree->blockSignals(true);
        m_explorerPartsTree->clear();
        for (const auto& p : parts) {
            auto* row = new QTreeWidgetItem(m_explorerPartsTree);
            row->setText(0, p.ref);
            row->setText(1, p.type);
            row->setText(2, p.side);
        }
        m_explorerPartsTree->blockSignals(false);
    }

    if (m_explorerSummaryLabel) {
        m_explorerSummaryLabel->setText(QStringLiteral("%1 parts · %2 nets").arg(parts.size()).arg(netMap.size()));
    }
    if (m_ratsnestLabel) {
        if (airwires > 0) {
            m_ratsnestLabel->setText(QStringLiteral("Unrouted: %1").arg(airwires));
        } else {
            m_ratsnestLabel->setText(QStringLiteral("Routed"));
        }
    }
}
