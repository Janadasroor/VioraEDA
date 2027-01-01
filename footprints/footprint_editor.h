/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef FOOTPRINT_EDITOR_H
#define FOOTPRINT_EDITOR_H

#include <QDialog>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QToolBar>
#include <QDockWidget>
#include <QTableWidget>
#include <QLineEdit>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QTreeWidget>
#include <QGroupBox>
#include <QFormLayout>
#include <QPointer>
#include <QCheckBox>
#include <QList>
#include <QTabWidget>
#include <QTextEdit>
#include <QListWidget>
#include <QGraphicsItem>
#include <QToolButton>
#include <QSet>
#include "../ui/property_editor.h"
#include "models/footprint_definition.h"

#include "ui/footprint_editor_view.h"
#include "ui/footprint_library_browser_panel.h"
#include "ui/footprint_wizard_panel.h"

using Flux::Model::FootprintDefinition;
using Flux::Model::FootprintPrimitive;
using Flux::Model::Footprint3DModel;

class FootprintEditorView;
class QDragEnterEvent;
class QDropEvent;

/**
 * @brief Dialog for creating and editing PCB footprints
 */
class FootprintModel3DPanel;

class FootprintEditor : public QDialog {
    Q_OBJECT
    friend class FootprintModel3DPanel;
    friend class TestFootprintEditorE2E;

public:
    explicit FootprintEditor(QWidget* parent = nullptr);
    explicit FootprintEditor(const FootprintDefinition& footprint, QWidget* parent = nullptr);
    ~FootprintEditor();
    
    FootprintDefinition footprintDefinition() const;
    void setFootprintDefinition(const FootprintDefinition& def);
    class QUndoStack* undoStack() const { return m_undoStack; }

    struct Preview3DCallbacks {
        std::function<void(FootprintEditor* editor, const QString& previewName,
                           const QString& displayName, bool showBottomCopper)> openOrRefresh;
        std::function<void(FootprintEditor* editor, bool showBottomCopper)> setShowBottomCopper;
    };
    static void setPreview3DCallbacks(Preview3DCallbacks callbacks);
    static const Preview3DCallbacks& preview3DCallbacks();
    QPointer<QWidget> preview3DWindow() const { return m_footprint3DWindow; }
    void setPreview3DWindow(QWidget* window) { m_footprint3DWindow = window; }
    QGraphicsScene* preview3DScene() const { return m_footprint3DScene; }
    void setPreview3DScene(QGraphicsScene* scene) { m_footprint3DScene = scene; }
    
    enum Tool { 
        Select, 
        Pad, 
        Line, 
        Arc, 
        Rect, 
        Circle, 
        Text,
        ZoomArea,
        Measure,
        Anchor
    };
    
signals:
    void footprintSaved(const FootprintDefinition& footprint);

private slots:
    void onToolSelected();
    void onSave();
    void onSaveToLibrary(); // Save to database/file
    void onClear();
    void onUndo();
    void onRedo();
    void onDelete();
    void onSelectionChanged();
    
    // Zoom tools
    void onZoomIn();
    void onZoomOut();
    void onZoomFit();
    void onOpenWizard();
    
    // Alignment tools
    void onAlignLeft();
    void onAlignRight();
    void onAlignTop();
    void onAlignBottom();
    void onAlignCenterH();
    void onAlignCenterV();
    void onDistributeH();
    void onDistributeV();
    void onMatchSpacing();
    void onMoveExactly();
    void onAddPrimitiveExact();
    
    // Flip tools
    void onRotate();
    void onFlipHorizontal();
    void onFlipVertical();
    void onCreateMirroredPair();
    
    // Advanced tools
    void onRunDRC();
    void onArrayTool();
    void onPolarGridTool();
    void onConvertToPad();
    void onImportKicadFootprint();
    void onOpen3DPreview();
    void onSetAnchor(QPointF pos);
    
    // Grid / Measure
    void onGridSizeChanged(const QString& size);
    void onMeasure(QPointF p1, QPointF p2);
    void onWizardGenerate(const FootprintDefinition& def);
    void onContextMenu(QPoint pos);
    void onRectResizeStarted(const QString& corner, QPointF scenePos);
    void onRectResizeUpdated(QPointF scenePos);
    void onRectResizeFinished(QPointF scenePos);
    
private:
    void setupUI();
    void createToolBar();
    void createPropertiesPanel();
    void createInfoPanel();
    void updatePropertiesPanel();
    void updatePreview();
    void drawGrid();
    void updateSceneFromDefinition();
    QGraphicsItem* buildVisual(const FootprintPrimitive& prim, int index);
    enum class SaveTarget { None, CurrentFlow, Library };
    bool ensureFootprintName();
    bool prepareFootprint();
    bool saveFootprintToCurrentFlow(bool closeAfterSave);
    bool saveFootprintToLibrary();
    bool promptForSaveTarget();
    bool importKicadFootprintFromFile(const QString& path);
    QString resolveModelPathForPreview(const QString& rawPath) const;
    bool hasUnsavedChanges() const;
    void applyPadToolbarDefaults(FootprintPrimitive& prim) const;
    void applyPadPresetFromDrill();
    void applyPadToolbarToSelection();
    void openPadSettingsDialog();
    void syncPadToolbarFromSelection();
    bool isLayerVisible(FootprintPrimitive::Layer layer) const;
    void setLayerVisibility(FootprintPrimitive::Layer layer, bool visible);
    void isolateLayer(FootprintPrimitive::Layer layer);
    void restoreAllLayerVisibility();
    void refreshLayerChipStates();
    void generateOutlineFromSelection(FootprintPrimitive::Layer layer, qreal margin, const QString& commandText);
    void renumberPads(const QString& pattern);
    void applyTheme();
    void setupCanvasHud();
    void repositionCanvasHud();
    void updateCanvasHudInfo();
    void updateAlignHudState();
    void updateZoomHud(double percent);
    void setConsoleExpanded(bool expanded);
    
    // Current editing state
    // Current editing state
    Tool m_currentTool;
    
    // UI Components
    QGraphicsScene* m_scene = nullptr;
    FootprintEditorView* m_view = nullptr;
    QToolBar* m_toolbar = nullptr;
    QToolBar* m_leftToolbar = nullptr;
    QWidget* m_bottomPanel = nullptr;
    QWidget* m_leftNavigatorPanel = nullptr;
    QWidget* m_rightPanel = nullptr;
    QDockWidget* m_propertiesDock = nullptr;
    PropertyEditor* m_propertyEditor = nullptr;
    QTabWidget* m_leftTabWidget = nullptr;
    QTabWidget* m_rightTabWidget = nullptr;
    QTabWidget* m_bottomTabWidget = nullptr;
    QTextEdit* m_codePreview = nullptr;
    QListWidget* m_ruleList = nullptr;
    
    // Footprint info
    QLineEdit* m_nameEdit = nullptr;
    QLineEdit* m_descriptionEdit = nullptr;
    QComboBox* m_categoryCombo = nullptr;
    QComboBox* m_classificationCombo = nullptr;
    QCheckBox* m_excludeBOMCheck = nullptr;
    QCheckBox* m_excludePosCheck = nullptr;
    QCheckBox* m_dnpCheck = nullptr;
    QCheckBox* m_netTieCheck = nullptr;
    QLineEdit* m_keywordsEdit = nullptr;
    
    // 3D Model Settings
    FootprintModel3DPanel* m_model3DPanel = nullptr;
    
    // Internal state
    FootprintDefinition m_footprint;
    QList<QGraphicsItem*> m_drawnItems;
    QMap<QString, QAction*> m_toolActions;
    SaveTarget m_lastSaveTarget = SaveTarget::None;
    
    // Undo/Redo
    class QUndoStack* m_undoStack = nullptr;
    QAction* m_undoAction = nullptr;
    QAction* m_redoAction = nullptr;
    
    // Drawing state
    bool m_isDrawing = false;
    QPointF m_startPoint;
    QGraphicsItem* m_previewItem = nullptr;
    QList<QPointF> m_polyPoints;
    QList<QGraphicsItem*> m_resizeHandles;
    bool m_rectResizeSessionActive = false;
    int m_rectResizePrimIdx = -1;
    QString m_rectResizeCorner;
    FootprintDefinition m_rectResizeOldDef;
    QPointF m_rectResizeAnchor;
    QPointF m_resizeLineOtherEnd;
    QPointF m_resizeCircleCenter;
    
    // Pad settings
    QString m_currentPadShape;
    void setPadShape(const QString& shape);
    QComboBox* m_padShapeCombo = nullptr;
    QDoubleSpinBox* m_padWidthSpin = nullptr;
    QDoubleSpinBox* m_padHeightSpin = nullptr;
    QDoubleSpinBox* m_padDrillSpin = nullptr;
    QSpinBox* m_padNumberStepSpin = nullptr;
    QToolButton* m_padSettingsButton = nullptr;
    double m_padRotationDefault = 0.0;
    double m_padTrapezoidDeltaX = 0.0;

    // Layer settings
    FootprintPrimitive::Layer m_activeLayer = FootprintPrimitive::Top_Silkscreen;
    QComboBox* m_layerCombo = nullptr;
    QWidget* m_layerChipsBar = nullptr;
    QMap<int, QToolButton*> m_layerChipButtons;
    QSet<int> m_visibleLayers;

    // Panels
    FootprintLibraryBrowserPanel* m_libraryBrowserPanel = nullptr;
    FootprintWizardPanel* m_wizardPanel = nullptr;

    QLabel* m_statusLabel = nullptr; // Status information
    QFrame* m_statusBarFrame = nullptr;
    QPushButton* m_consoleToggleBtn = nullptr;
    QAction* m_bottomToggleAction = nullptr;
    QFrame* m_topSeparator = nullptr;
    QWidget* m_sideWidget = nullptr;
    QLabel* m_chipHintLabel = nullptr;
    QComboBox* m_gridCombo = nullptr;
    QToolButton* m_alignMenuBtn = nullptr;
    QPushButton* m_saveBtn = nullptr;
    QPushButton* m_cloneBtn = nullptr;
    QPushButton* m_closeBtn = nullptr;
    QList<QPair<QAction*, QString>> m_themedActions;
    QList<QPair<QAction*, QString>> m_panelToggleActions;

    // Floating canvas HUDs
    QFrame* m_canvasHudTop = nullptr;
    QLabel* m_hudFpTitle = nullptr;
    QLabel* m_hudFpMeta = nullptr;
    QLabel* m_hudLayerBadge = nullptr;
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

    QPointer<QWidget> m_footprint3DWindow;
    QGraphicsScene* m_footprint3DScene = nullptr;
    QString m_lastImportBaseDir;
    QList<Footprint3DModel> m_models3D;
    QPointF m_lastMouseScenePos;
    
    QString getNextPadNumber() const;
    void clearResizeHandles();
    void updateResizeHandles();
    void populatePropertiesFor(int index);
    
private slots:
    void onLoadFootprint(const FootprintDefinition& def);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
};

#endif // FOOTPRINT_EDITOR_H
