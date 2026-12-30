/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SCHEMATICEDITOR_H
#define SCHEMATICEDITOR_H

#include <QMainWindow>
#include <QGraphicsScene>
#include <QToolBar>
#include <QDockWidget>
#include <QListWidget>
#include <QTableWidget>
#include <QLabel>
#include <QStatusBar>
#include <QMap>
#include <QStringList>
#include <QSet>
#include <QUndoStack>
#include <QAction>
#include <QPointer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QTemporaryFile>
#include "schematic_view.h"
#include "../tools/schematic_tool.h"
#include "../ui/simulation/simulation_setup_dialog.h"
#include "../ui/schematic_components_widget.h"
#include "../ui/project_explorer_widget.h"
#include "../ui/image_preview_panel.h"
#include "net_manager.h"
#include "ws_server.h"
#include "schematic_layout_optimizer.h"
#include "../analysis/schematic_erc_rules.h"
#include "../items/schematic_page_item.h"
#include "../ui/oscilloscope_window.h"
#include "../ui/virtual_terminal_window.h"
#include "../items/oscilloscope_item.h"
#include "../items/virtual_terminal_item.h"
#include "schematic_autosave.h"
class SchematicView;
class SchematicPageItem;
class SimResults;
class SchematicSpiceDirectiveItem;
class SymbolEditor;
class SpiceModelArchitect;
class SourceControlPanel;
class QMenu;
#include "../core/design_rules/design_rule.h"

#include "../../symbols/models/symbol_definition.h"
using Flux::Model::SymbolDefinition;

class SchematicEditor : public QMainWindow {
    Q_OBJECT
    friend class SchematicMenuRegistry;

public:
    SchematicEditor(QWidget* parent = nullptr);
    ~SchematicEditor();

    bool openFile(const QString& filePath);
    void loadSimulationResults(const QString& rawPath);
    // A netlist-editor tab started a run: reset the dock views so they cannot
    // keep displaying the previous (schematic) tab's waveforms.
    void onNetlistRunStarted(const QString& source);
    // Single-active-run policy: true when the engine is idle, otherwise asks
    // whether the active run may be discarded. Call before starting any run.
    bool confirmReplaceActiveRun();
    QString runStatusText(const QString& base) const;
    void setProjectContext(const QString& projectName, const QString& projectDir, const QStringList& workspaceFolders = QStringList());

    void showSimulationResults(const class SimResults& results);
    class NetManager* netManager() const { return m_netManager; }

    // Placement mode (after paste/duplicate)
    bool isPlacementModeActive() const { return m_mouseFollowPlacementActive; }
    void cancelPlacementMode();

    // Workspace Tab Management
    void addSchematicTab(const QString& name = "Untitled.sch");
    void addScriptTab(const QString& filePath = QString());
    void openSymbolEditorWindow(const QString& name = "New Symbol",
                                const SymbolDefinition& preBuiltDef = SymbolDefinition());
    void addSimulationTab(const QString& name = "Simulation Results");
    void addModelArchitectTab();
    void addImageTab(const QString& filePath);

    // Session restore accessors
    int tabCount() const { return m_workspaceTabs ? m_workspaceTabs->count() : 0; }
    QString tabFilePath(int index) const { return m_workspaceTabs ? m_workspaceTabs->widget(index)->property("filePath").toString() : QString(); }
    int currentTabIndex() const { return m_workspaceTabs ? m_workspaceTabs->currentIndex() : 0; }
    void openOscilloscopeWindow(class SchematicItem* item);
    void openVirtualTerminalWindow(class SchematicItem* item);
    void closeTab(int index);

    /** Called when VioCode remotely updates this file's content. */
    void onRemoteFileUpdated(const QString& filePath, const QString& content);

    class SimulationPanel* getSimulationPanel() const { return m_simulationPanel; }

    // Single-active-run ownership: the workspace tab that started the current
    // run. Resume always switches back to it first so live batches land in
    // the owning tab's views; Stop works globally from any tab.
    // Returns false when the owner is gone (run discarded, caller aborts).
    bool switchToActiveRunTab();

    void onClearSimulationOverlays();
    void onClearAllProbeMarkers();
    void removeProbeMarkerBySignalName(const QString& signalName);
    
    void runSimulationConfig(const SimulationSetupDialog::Config& config);

public:
    void onPlaceSymbolInSchematic(const class SymbolDefinition& symbol);
    void focusComponentSearch();
    void onZoomFit();

private Q_SLOTS:
    void onZoomAllComponents();
    void onZoomSelection();
    void onZoomArea();
    void updatePropertyBar();

    void onTabChanged(int index);
    void onTabCloseRequested(int index);
    void onToolSelected();
    void onNewSchematic();
    void onOpenSchematic();
    void onImportAscFile();
    void onSaveSchematic();
    void onSaveSchematicAs();
    void onZoomIn();
    void onZoomOut();
    void onPageSizeChanged(const QString& size);
    void onUndo();
    void onRedo();
    void onUndoStackIndexChanged();
    void onDuplicate();
    void onDelete();
    void onCut();
    void onCopy();
    void onPaste();
    void onSelectAll();

private Q_SLOTS:
    // Layout optimization slots
    void onOptimizeLayout();
    void onApplyOrthogonalRouting();
    void onMinimizeCrossings();
    void onSwitchToEngineeringTheme();
    void onApplyAIStyleTransfer(const QString& stylePreset, const QString& customInstructions = QString());
    void updateCoordinates(QPointF pos);
    void onSelectionChanged();
    void onItemDoubleClicked(SchematicItem* item);
    void onComponentTextLabelDoubleClicked(class GenericComponentItem* component, bool isReferenceLabel);
    void onItemPlaced(SchematicItem* item);
    void onSelectionDoubleClicked(const QList<SchematicItem*>& items);
    void openItemProperties(SchematicItem* item);
    void onPropertyChanged(const QString& name, const QVariant& value);
    void onAssignModel(const QString& modelName);
    void onRunERC();
    void onAnnotate();
    void onResetAnnotations();
    void onGenerateNetlist();
    void onOpenBOM();
    void onOpenSymbolEditor();
    void onCreateSymbolFromSchematic();
    void onOpenSymbolFieldEditor();
    void onExportPDF();
    void onExportSVG();
    void onExportImage();
    void onExportAISchematic();
    void onSettings();
    void onAbout();
    void onRunSimulation();
    // Runs the active workspace tab's netlist content through the shared
    // engine (used when a .cir/.sp text tab or NetlistEditor tab is active;
    // the schematic path below would otherwise simulate the wrong circuit).
    void runNetlistTabContent(const QString& content, const QString& sourceName);
    void updateWaveformsDockTitle(const QString& source);
    void onOpenSimulationSetup();
    void onEditSimulationFromDirective(const QString& currentCommand);
    void onPauseSimulation();
    void onOpenNetlistEditor();
    void onSendToPCB();
    void onSwitchToPCBEditor();
    void onOpenGeminiAI();
    void onShowHelp();
    void onShowShortcuts();
    void onShowDeveloperHelp();
    void onProjectAudit();
    void onOpenCommandPalette();
    void onOpenComponentBrowser();
    void onOpenFindReplace();
    void onOpenModelArchitect();
    void onImportSpiceSubcircuit();
    void onImportSpiceSubcircuitFile(const QString& filePath);
    void onCheckpointRequested();
    void onRewindRequested();
    void onOpenPowerNetsManager();
    void onOpenBusAliasesManager();
    void onOpenERCRulesConfig();
    void onOpenDesignRuleEditor();
    void onIgnoreSelectedErc();
    void onClearErcExclusions();
    void onLeaveSheet();
    void refreshHierarchyPanel();
    void onEditTitleBlock();
    void onSimulationResultsReady(const class SimResults& results);
    void onOscilloscopeWindowClosing(const QUuid& id);
    void onVirtualTerminalWindowClosing(const QUuid& id);
    void onVirtualTerminalConfigChanged(const QUuid& id, const VirtualTerminalItem::Config& cfg);
    void onVirtualTerminalTxDataReady(const QUuid& id, const QVector<QPair<double, double>>& waveform);
    void onVirtualTerminalPropertiesRequested(const QUuid& id);
    void onOscilloscopeConfigChanged(const QUuid& id, const OscilloscopeItem::Config& cfg);
    void onOscilloscopePropertiesRequested(const QUuid& id);
    void onSimulationPaused(bool paused);
    void onTimeTravelSnapshot(double t, const QMap<QString, double>& nodeVoltages, const QMap<QString, double>& currents);
    void onOverlayVisibilityChanged(bool showVoltage, bool showCurrent);
    void onRealTimeDataBatchReceived(const std::vector<double>& times, const std::vector<std::vector<double>>& values, const QStringList& names);
    
    // Manipulation slots
    void onRotateCW();
    void onRotateCCW();
    void onFlipHorizontal();
    void onFlipVertical();
    void onBringToFront();
    void onSendToBack();
    void onBatchEdit();
    
    // UI Phase 2 slots
    void onToggleMiniMap(bool visible);
    void onAlignLeft();
    void onAlignRight();
    void onAlignTop();
    void onAlignBottom();
    void onAlignCenterX();
    void onAlignCenterY();
    void onDistributeH();
    void onDistributeV();
    void onCrossProbeReceived(const QString& refDes, const QString& netName);
    void handleIncomingECO();
    bool findAndSelectInScene(QGraphicsScene* scene, const QString& refDes);
    void navigateAndSelectHierarchical(const QString& refDes);
    void openLogicEditor(class SmartSignalItem* item);
    
    // Panel toggling slots
    void onToggleLeftSidebar();
    void onToggleBottomPanel();
    void onToggleRightSidebar();

    // Autosave / crash recovery
    void writeAutosaveSnapshot();
    void checkForRecovery();

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    bool m_updatingProperties;
    QToolButton *m_agentStatusBtn = nullptr;

    void syncWsState();
    void openTextLabelPropertiesDialog(class SchematicTextItem* labelItem);

    void setupCanvas();
    void createMenuBar();
    void createToolBar();
    void createDrawingToolbar();
    void createDockWidgets();
    void ensureProbeToolConnected();
    void createStatusBar();
    QIcon getThemeIcon(const QString& path);
    QIcon createComponentIcon(const QString& name);
    QIcon createItemPreviewIcon(class SchematicItem* item);
    void applyTheme();
    void updateGrid();
    void updatePageFrame();
    void setupCanvasHud();
    void repositionCanvasHud();
    void updateCanvasHudInfo();
    void updateZoomHud();
    void updateAlignHudState();
    void attachCanvasHudToActiveView();
    void buildHierarchyTree(QTreeWidgetItem* parent, const QString& filePath, int depth);
    void clearSimulationOverlays();
    void connectSimulationSignals();
    void updateSimulationUiState(bool running, const QString& statusMessage = QString());
    void updateAgentStatus();
    void updateSimulationOverlays(const QMap<QString, double>& nodeVoltages, const QMap<QString, double>& currents);
    void refreshOscilloscopeDockContent();
    void runLiveERC(const QList<class SchematicItem*>& items);
    void updateVirtualTerminals(const class SimResults& results, const QMap<QUuid, QStringList>* vtNets = nullptr);
    QStringList resolveConnectedInstrumentNets(class SchematicItem* instrument) const;
    void appendSimulationIssue(const QString& message);
    void navigateToSimulationTarget(const QString& targetType, const QString& targetId);
    void onIssueItemDoubleClicked(QListWidgetItem* item);
    void updateGeminiProjectEffect();
    void onItemsHighlighted(const QStringList& references);
    void onSnippetGenerated(const QString& jsonSnippet, const QPointF& pos = QPointF());
    QList<ERCViolation> getErcViolations() const;
    void syncSimConfigFromSchematic();
    void updateCurrentTabTitleFromFilePath(const QString& filePath);
    SymbolDefinition buildSymbolFromSelection() const;
    void applyDirectiveText(SchematicSpiceDirectiveItem* item, const QString& newText);
    SchematicSpiceDirectiveItem* resolveDirectiveItemForEdit(const QString& currentCommand) const;
    bool editDirectiveWithSimulationSetup(const QString& currentCommand, SchematicSpiceDirectiveItem* directiveItem);
    bool editDirectiveWithMeanDialog(const QString& currentCommand, SchematicSpiceDirectiveItem* directiveItem);
    bool editDirectiveWithStepDialog(const QString& currentCommand, SchematicSpiceDirectiveItem* directiveItem);
    bool editDirectiveWithGenericDialog(const QString& currentCommand, SchematicSpiceDirectiveItem* directiveItem);
    void beginMouseFollowPlacement(const QList<SchematicItem*>& items, const QString& actionLabel);
    void endMouseFollowPlacement(bool cancel);
    void ensureGeminiPanelInitialized();
    QList<SchematicItem*> selectedSchematicItems() const;
    QSet<QString> collectUsedModels() const;
    void updateUsedModels();
    bool handleTransformAction(SchematicTool::TransformAction action);
    bool applyMouseFollowTransformAction(SchematicTool::TransformAction action, QString* statusMessage = nullptr);
    bool applyCurrentToolTransformAction(SchematicTool::TransformAction action);
    bool applySelectedItemsTransformAction(SchematicTool::TransformAction action, QString* statusMessage = nullptr);
    bool handlePlacementModeEvent(QObject* watched, QEvent* event);
    void saveActionShortcuts(const QList<QAction*>& actions, QMap<QAction*, QKeySequence>& storage);
    void saveMatchingActionShortcuts(const QList<QAction*>& actions,
                                     const QSet<QKeySequence>& shortcuts,
                                     QMap<QAction*, QKeySequence>& storage);
    void restoreActionShortcuts(QMap<QAction*, QKeySequence>& storage);
    void updateComponentToolShortcutState();

    // UI Components
    QTabWidget *m_workspaceTabs;
    // Temp file backing the last .cir/.sp text-tab run (cleaned on next run).
    QTemporaryFile *m_activeNetlistTempFile = nullptr;
    QGraphicsScene *m_scene;
    SchematicView *m_view;
    QFrame* m_canvasHudTop = nullptr;
    QLabel* m_hudSchTitle = nullptr;
    QLabel* m_hudSchMeta = nullptr;
    QLabel* m_hudErcBadge = nullptr;
    QFrame* m_canvasHudBottom = nullptr;
    QPushButton* m_hudZoomBtn = nullptr;
    QFrame* m_canvasHudAlign = nullptr;
    QLabel* m_hudSelBadge = nullptr;
    QToolButton* m_hudAlignLeftBtn = nullptr;
    QToolButton* m_hudAlignRightBtn = nullptr;
    QToolButton* m_hudAlignTopBtn = nullptr;
    QToolButton* m_hudAlignBottomBtn = nullptr;
    QToolButton* m_hudDistributeHBtn = nullptr;
    QToolButton* m_hudDistributeVBtn = nullptr;
    NetManager *m_netManager;
    SchematicLayoutOptimizer *m_layoutOptimizer;

    class SchematicPageItem* m_pageFrame;
    QString m_currentPageSize;

    // Dock widgets
    QDockWidget *m_componentDock;
    QDockWidget *m_projectExplorerDock;
    QDockWidget *m_libraryDock;
    QDockWidget *m_hierarchyDock;

    // Panels
    class SchematicComponentsWidget *m_componentsPanel;
    class ProjectExplorerWidget *m_projectExplorer;
    QListWidget *m_libraryList;
    class SchematicHierarchyPanel *m_hierarchyPanel;
    class QTreeWidget *m_hierarchyTree;
    
    QDockWidget *m_ercDock;
    class ERCDiagnosticsPanel *m_ercPanel;
    class QListWidget *m_ercList;

    class SimulationPanel* m_simulationPanel = nullptr;
    SimulationSetupDialog::Config m_simConfig;
    bool m_simConfigured = false; // Tracks whether user has explicitly configured simulation
    bool m_mouseFollowPlacementActive = false;
    QList<SchematicItem*> m_mouseFollowItems;
    QList<QPointF> m_mouseFollowOriginalPositions;
    QList<qreal> m_mouseFollowOriginalRotations;
    QPointF m_mouseFollowAnchor;
    bool m_mouseFollowFlippedH = false;
    bool m_mouseFollowFlippedV = false;
    qreal m_mouseFollowRotation = 0;
    void applyPlacementTransforms();
    QAction *m_toggleHeatmapAction = nullptr;
    QString m_mouseFollowActionLabel;
    QMap<QString, class LogicAnalyzerWindow*> m_laWindows;
    QMap<QUuid, class OscilloscopeWindow*> m_oscilloscopeWindows;
    QMap<QUuid, class VirtualTerminalWindow*> m_terminalWindows;
    SimResults* m_lastSimResults = nullptr;
    QDockWidget *m_geminiDock;
    class GeminiPanel* m_geminiPanel = nullptr;
    bool m_allowGeminiDockInit = false;

#ifdef HAVE_PYTHON
    class LogicEditorPanel *m_logicEditorPanel;
#endif

    QDockWidget *m_sourceControlDock;
    SourceControlPanel *m_sourceControlPanel;

    QDockWidget *m_oscilloscopeDock;

    // Title block metadata
    TitleBlockData m_titleBlock;
    QMap<QString, QList<QString>> m_busAliases;
    QSet<QString> m_ercExclusions;
    SchematicERCRules m_ercRules;
    Flux::Core::DesignRuleSet* m_customRulesSet;

    // Toolbars
    QToolBar *m_propertyBar;

    // Toolbar actions
    QMap<QString, QAction*> m_toolActions;
    QList<QAction*> m_manipActions;
    QMap<QString, QAction*> m_editActions;

    // Saved shortcuts during placement mode
    QMap<QAction*, QKeySequence> m_savedToolShortcuts;
    QMap<QAction*, QKeySequence> m_savedManipShortcuts;
    // Saved shortcuts disabled during component tool (H/Shift+V) to prevent QAction interception
    QMap<QAction*, QKeySequence> m_componentToolManipShortcuts;
    QMap<QAction*, QKeySequence> m_componentToolToolShortcuts;
    QAction* m_runSimMenuAction;
    QAction* m_stopSimMenuAction;
    QAction* m_runSimToolbarAction;
    QAction* m_pauseSimToolbarAction = nullptr;
    QAction* m_stopSimToolbarAction = nullptr;
    QAction* m_showDetailedLogAction = nullptr;
    QWidget* m_simControlSubGroup = nullptr;

    // Status bar
    QLabel *m_coordLabel;
    QLabel *m_gridLabel;
    QLabel *m_layerLabel;
    QLabel *m_netLabel;
    QLabel *m_remoteLabel;

private Q_SLOTS:
    void onShowAgentList();

private:
    // File state
    QString m_currentFilePath;
    bool m_isModified;
    bool m_isSaving = false;
    bool m_isDestroying = false;
    bool m_isConstructing = true;
    bool m_simulationRunning;
    bool m_simPaused = false;
    // Set when a netlist-tab run starts; consumed when its raw results arrive
    // so schematic shared-engine runs never hijack the dock.
    bool m_expectNetlistResults = false;
    // Human label of the circuit owning the shared engine right now
    // (schematic file or netlist name). Shown in run status messages so
    // Resume/Stop always identify their target.
    QString m_activeRunSource;
    // Workspace tab that started the active run (SchematicView for schematic
    // runs, NetlistEditor/text tab for netlist runs). QPointer auto-nulls if
    // the tab is deleted. Cleared alongside m_activeRunSource.
    QPointer<QWidget> m_activeRunTab = nullptr;
    bool m_showVoltageOverlays;
    bool m_showCurrentOverlays;
    QTimer* m_autosaveTimer = nullptr;
    QStringList m_recoveredFilesToOpen;

    // Project context
    QString m_projectName;
    QString m_projectDir;

    // UI Phase 2 Components
    class SchematicMiniMap* m_miniMap = nullptr;
    QAction* m_toggleMiniMapAction = nullptr;

    // Context and Checkpoints
    QJsonObject m_lastCheckpoint;

    // Undo/Redo
    QUndoStack *m_undoStack;
    class SchematicAPI *m_api;
    
    // Navigation stack for hierarchy
    QStringList m_navigationStack;
    QWidget* m_breadcrumbWidget;
    void updateBreadcrumbs();
    bool canReuseTab(int index) const;
    void showSchematicTabLoadError(const QString& filePath, const QString& error);

    // Tab enhancement features
    void setupTabContextMenu();
    void showTabContextMenu(const QPoint& pos);
    void duplicateTab(int index);
    void closeOtherTabs(int index);
    void closeTabsToTheRight(int index);
    void copyTabPath(int index);
    void revealInExplorer(int index);
    void reopenClosedTab();
    void switchToTab(int offset);
    void updateTabModifiedIndicator(int index, bool modified);
    void setupTabShortcuts();
    void setupTabBarSignals();

    // Extensions menu
    QMenu* m_extensionsMenu = nullptr;
    void setupExtensionsMenu(QMenu* toolsMenu);

    // Quick Open dialog (Ctrl+P)
    void showQuickOpenDialog();
    void onQuickOpenFileSelected(const QString& filePath);
    class QuickOpenDialog* m_quickOpenDialog;
    class LibraryBrowserDialog* m_libraryBrowser = nullptr;

    // Closed tabs history for "Reopen Closed Tab"
    struct ClosedTabInfo {
        QString filePath;
        int scrollX;
        int scrollY;
        double zoomLevel;
    };
    QList<ClosedTabInfo> m_closedTabsHistory;
    static constexpr int MAX_CLOSED_TABS_HISTORY = 10;
};

#endif // SCHEMATICEDITOR_H
