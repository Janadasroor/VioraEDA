/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCBLAYERPANEL_H
#define PCBLAYERPANEL_H

#include <QWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QCheckBox>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QColorDialog>
#include <QMenu>
#include <QLineEdit>
#include <QIcon>

class PCBLayerPanel : public QWidget {
    Q_OBJECT

public:
    explicit PCBLayerPanel(QWidget* parent = nullptr);

signals:
    void activeLayerChanged(int layerId);
    void layerVisibilityChanged(int layerId, bool visible);

public slots:
    void refreshLayers();
    void selectLayer(int layerId);
    void applyTheme();

private slots:
    void onLayerItemClicked(QTreeWidgetItem* item, int column);
    void onLayerItemDoubleClicked(QTreeWidgetItem* item, int column);
    void onLayerContextMenu(const QPoint& pos);
    void onShowAllLayers();
    void onHideAllLayers();
    void onToggleTopLayers();
    void onToggleBottomLayers();

private:
    void setupUI();
    void createLayerItem(int layerId, const QString& name, const QColor& color, bool visible, bool active);
    void setExclusiveVisibleLayer(int layerId);
    static QIcon createColorSwatchIcon(const QColor& color);

    QTreeWidget* m_layerTree;
    QLineEdit* m_searchEdit;
    QPushButton* m_showAllBtn;
    QPushButton* m_hideAllBtn;
    QPushButton* m_unusedToggleBtn = nullptr;
    QLabel* m_activeLayerLabel;
    bool m_showUnusedInner = false;
};

#endif // PCBLAYERPANEL_H
