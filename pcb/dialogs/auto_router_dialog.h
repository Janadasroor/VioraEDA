/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AUTO_ROUTER_DIALOG_H
#define AUTO_ROUTER_DIALOG_H

#include <QDialog>
#include <QProgressBar>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QTextEdit>
#include <QGroupBox>
#include <QTabWidget>
#include <QMap>
#include <QPointer>
#include "pcb_auto_router.h"

class QGraphicsScene;
class QGridLayout;
class QUndoStack;
class TestPCBSystem;

/**
 * @brief Professional Dialog for configuring and running the PCB multi-layer auto-router.
 */
class AutoRouterDialog : public QDialog {
    Q_OBJECT
    friend class TestPCBSystem;

public:
    explicit AutoRouterDialog(QGraphicsScene* scene, QWidget* parent = nullptr,
                              QUndoStack* undoStack = nullptr);
    ~AutoRouterDialog();

    void setUndoStack(QUndoStack* undoStack) { m_undoStack = undoStack; }

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onStartRouting();
    void onStopRouting();
    void onConnectionRouted(const QString& netName, int current, int total);
    void onConnectionFailed(const QString& netName, int current, int total);
    void onProgressChanged(double progress, const QString& status);
    void onRoutingFinished(const PCBAutoRouter::RouteStats& stats);

private:
    void setupUI();
    void setupOptionsTab();
    void setupProgressTab();
    void setupResultsTab();
    PCBAutoRouter::RouterConfig collectConfig();
    void displayResults(const PCBAutoRouter::RouteStats& stats);

    QPointer<QGraphicsScene> m_scene;
    QUndoStack* m_undoStack = nullptr;
    QTabWidget* m_tabs;

    // Execution & Net Filtering Options
    void applyRoutingPreset(int presetIndex);
    QCheckBox* m_ripUpCheck;
    QComboBox* m_netFilterCombo;
    QComboBox* m_routingPresetCombo = nullptr;
    bool m_applyingPreset = false;

    // Grid & Geometry Options
    QDoubleSpinBox* m_gridSpacingSpin;
    QDoubleSpinBox* m_clearanceSpin;
    QDoubleSpinBox* m_traceWidthSpin = nullptr;
    QDoubleSpinBox* m_heuristicWeightSpin = nullptr;
    QSpinBox* m_maxIterSpin;
    QSpinBox* m_maxRipUpRoundsSpin;
    QSpinBox* m_maxRipUpCountSpin = nullptr;

    // Stackup Layer Controls
    void rebuildLayerCheckboxes();
    QComboBox* m_layerCountCombo = nullptr;
    QGridLayout* m_layerChecksGrid = nullptr;
    QMap<int, QCheckBox*> m_layerChecks;
    QPushButton* m_selectAllLayersBtn;
    QPushButton* m_topBottomOnlyBtn;
    QCheckBox* m_blindBuriedViasCheck = nullptr;
    QCheckBox* m_viaInPadCheck = nullptr;
    QCheckBox* m_negotiatedCongestionCheck = nullptr;

    // Topology & Bias Controls
    QCheckBox* m_directionalBiasCheck;
    QDoubleSpinBox* m_biasPenaltySpin;
    QCheckBox* m_diagonalCheck;
    QCheckBox* m_optimizeLengthCheck;
    QPushButton* m_startBtn;

    // Progress Tab Controls
    QProgressBar* m_progressBar;
    QLabel* m_statusLabel;
    QLabel* m_currentNetLabel;
    QTextEdit* m_logEdit;
    QPushButton* m_stopBtn;

    // Results Tab Controls
    QTextEdit* m_resultsEdit;
    QPushButton* m_closeBtn;

    PCBAutoRouter* m_router = nullptr;
    PCBAutoRouter::RouterConfig m_lastConfig;
    bool m_routingComplete = false;
    bool m_wasCancelled = false;
};

#endif // AUTO_ROUTER_DIALOG_H
