/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QGraphicsScene>
#include <QToolBar>
#include <QDockWidget>
#include <QListWidget>
#include <QTableWidget>
#include <QLabel>
#include <QStatusBar>
#include <QComboBox>
#include <QMap>
#include <QUndoStack>

#include "pcb_view.h"
#include "pcb_component_tool.h"
#include "theme_manager.h"
#include "../ui/pcb_property_editor.h"
#include "../drc/pcb_design_rules_editor.h"
#include "eco_types.h"

// Forward declarations
class PCBLayerPanel;
class PCBDRCPanel;
class SelectionFilterWidget;

namespace Flux {
    class PCBPropertyEditor;
    class PCBDesignRulesEditor;
}

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();
    void applyTheme();

    bool openFile(const QString& filePath);
    void setProjectContext(const QString& projectName, const QString& projectDir);
    QString projectName() const { return m_projectName; }
    QString currentFilePath() const { return m_currentFilePath; }
    Q_INVOKABLE void handleIncomingECO();

private slots:
    void onToolSelected();
    void onNewProject();
    void onOpenProject();
    void onSaveProject();
    void onSaveProjectAs();
    void onZoomIn();
    void onZoomOut();
    void onZoomFit();
    void onZoomAllComponents();
    void onZoomSelection();
    void onRunDRC();
    void onRunCourtyardValidation();
    void onCreateLinearArray();
    void onCreateCircularArray();
    void onPanelizeBoard();
    void onToggle3DView();
    void onToggleHighContrast(bool enabled);
    void onDRCViolationSelected(QPointF location);
    void onActiveLayerChanged(int layerId);
    void updateCoordinates(QPointF pos);
    void onOpenFootprintEditor();
    void onOpenGeminiAI();
    void onOpenGerberViewer();
    void onBoardSetup();
    void onViaStitching();
    void onGenerateGerbers();
    void onExportPDF();
    void onExportSVG();
    void onExportImage();
    void onExportAssemblyDrawing();
    void onExportIPC2581();
    void onExportODBpp();
    void onExportManufacturingPackage();
    void onExportPickPlace();
    void onExportSTEP();
    void onExportIGES();
    void onSettings();
    void onImportNetlist();
    void onImportImage();
    void onImportKiCadPCB();
    void onExportKiCadPCB();
    void onPropertyChanged(const QString& name, const QVariant& value);
    void onFilterChanged();
    void onOpenCommandPalette();
    void onAutoRoute();
    void onLengthMatching();
    void onCompareBoard();
    void onGenerateDesignReport();
    void onLayerStackup();
    
    // Alignment slots
    void onAlignLeft();
    void onAlignRight();
    void onAlignTop();
    void onAlignBottom();
    void onAlignCenterX();
    void onAlignCenterY();
    void onDistributeH();
    void onDistributeV();
    void onRotate();
    void onMirror();
    void onFlip();
    void onDeleteSelection();
    void onCopy();
    void onCut();
    void onPaste();
    void onDuplicate();
    void onToggleLeftSidebar();
    void onToggleBottomPanel();
    void onToggleRightSidebar();
    void onBringToFront();
    void onSendToBack();
    void updateOptionsBar(const QString& toolName);
    void applyNetHighlighting();
    void clearNetHighlighting();
    void onSnippetGenerated(const QString& jsonSnippet);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    QToolBar *m_optionsToolbar;
    QToolBar *m_propertyBar;
    void applyECO(const struct ECOPackage& package);
    void createMenuBar();
    void createToolBar();
    void updatePropertyBar();
    void createDockWidgets();
    void createStatusBar();
    void setupCanvas();
    void invalidateCachedSceneItems(bool refreshComponents = false);
    void updateGrid();
    void updateLayerLabel();
    void updateSelectionQuickInfo(const QList<PCBItem*>& items);
    QString selectionQuickInfoText(PCBItem* item) const;
    QWidget* createStatusSeparator();
    QIcon createPCBIcon(const QString& name);
    QIcon getThemeIcon(const QString& path);
    void ensureRightBottomDockTabs();
    void ensureGeminiPanelInitialized();
    void refreshDesignExplorer();

    // UI Components
    QGraphicsScene *m_scene;
    PCBView *m_view;

    // ECO processing guard
    bool m_isProcessingECO = false;

    // Dock widgets
    QDockWidget *m_layerDock;
    QDockWidget *m_propertiesDock;
    QDockWidget *m_libraryDock;
    QDockWidget *m_drcDock;
    QDockWidget *m_rulesDock = nullptr;
    QDockWidget *m_explorerDock = nullptr;
    class QTreeWidget *m_explorerNetsTree = nullptr;
    class QTreeWidget *m_explorerPartsTree = nullptr;
    class QLineEdit *m_explorerNetsSearch = nullptr;
    class QLineEdit *m_explorerPartsSearch = nullptr;
    QLabel *m_explorerSummaryLabel = nullptr;
    class QTimer *m_explorerRefreshTimer = nullptr;
    
    // Panels
    PCBLayerPanel *m_layerPanel = nullptr;
    PCBDRCPanel *m_drcPanel = nullptr;
    class PCB3DWindow *m_3dWindow = nullptr;
    Flux::PCBPropertyEditor *m_propertyEditor = nullptr;
    Flux::PCBDesignRulesEditor *m_rulesEditor = nullptr;
    class PCBComponentsWidget *m_componentsPanel = nullptr;

    QDockWidget *m_geminiDock = nullptr;
    class GeminiPanel* m_geminiPanel = nullptr;
    class SelectionFilterWidget* m_selectionFilter = nullptr;

    // Toolbar actions
    QMap<QString, QAction*> m_toolActions;
    QAction *m_highContrastAction = nullptr;

    // Component tool reference
    PCBComponentTool* m_componentTool;

    // Status bar
    QLabel *m_coordLabel;
    QComboBox *m_gridCombo;
    QComboBox *m_layerCombo;
    QLabel *m_layerLabel;
    QLabel *m_selectionInfoLabel = nullptr;
    QLabel *m_ratsnestLabel = nullptr;
    class QPushButton *m_unitsBtn = nullptr;

    // Undo Stack
    QUndoStack *m_undoStack;
    QAction *m_undoAction;
    QAction *m_redoAction;
    class PCBAPI *m_api;

    // File state
    QString m_currentFilePath;

    // Project context
    QString m_projectName;
    QString m_projectDir;

    // Visual net focus
    bool m_netHighlightEnabled = false;
    QString m_highlightedNet;
};

#endif // MAINWINDOW_H
