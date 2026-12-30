// File: pcb/ui/pcb_3d_window.h
// ============================================================================
/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */
#ifndef PCB_3D_WINDOW_H
#define PCB_3D_WINDOW_H

#include <QMainWindow>
#include <QGraphicsScene>
#include <QUuid>
#include "pcb_3d_view.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class QTreeWidget;

class PCB3DWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit PCB3DWindow(QGraphicsScene* scene, QWidget* parent = nullptr);
    ~PCB3DWindow() override;

    void updateView();
    void applyTheme();
    void setSubstrateAlpha(float alpha);
    void setComponentAlpha(float alpha);
    void setShowCopper(bool enabled);
    void setShowBottomCopper(bool enabled);

signals:
    void componentPicked(const QUuid& id);

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void refreshNetList();
    void refreshComponentList();
    void filterComponentTree(const QString& text);
    void syncMaterialSwatches();

    PCB3DView* m_view = nullptr;
    QGraphicsScene* m_scene = nullptr;
    QComboBox* m_netCombo = nullptr;
    QComboBox* m_finishCombo = nullptr;
    QComboBox* m_envCombo = nullptr;
    QTreeWidget* m_compTree = nullptr;
    QLineEdit* m_compSearch = nullptr;
    QLabel* m_compCountLabel = nullptr;
    QLabel* m_collisionLabel = nullptr;
    QLabel* m_measureLabel = nullptr;
    QPushButton* m_maskColorBtn = nullptr;
    QPushButton* m_silkColorBtn = nullptr;
    QPushButton* m_cuTopColorBtn = nullptr;
    QPushButton* m_cuBotColorBtn = nullptr;
    QPushButton* m_compColorBtn = nullptr;
    QTimer* m_sceneRefreshTimer = nullptr;
    bool m_userPickedEnv = false;
};

#endif // PCB_3D_WINDOW_H

// ============================================================================
