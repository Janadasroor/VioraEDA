/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_layer_panel.h"
#include "pcb_layer.h"
#include "theme_manager.h"
#include <QHeaderView>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QColorDialog>
#include <QPainter>
#include <QSignalBlocker>
#include <QAction>

PCBLayerPanel::PCBLayerPanel(QWidget* parent)
    : QWidget(parent)
{
    setupUI();
    applyTheme();
    refreshLayers();

    // Connect to layer manager signals
    connect(&PCBLayerManager::instance(), &PCBLayerManager::activeLayerChanged,
            this, [this](int layerId) {
                refreshLayers();
                emit activeLayerChanged(layerId);
            });

    connect(&PCBLayerManager::instance(), &PCBLayerManager::layerVisibilityChanged,
            this, [this](int layerId, bool visible) {
                emit layerVisibilityChanged(layerId, visible);
            });

    connect(&PCBLayerManager::instance(), &PCBLayerManager::layerListChanged,
            this, &PCBLayerPanel::refreshLayers);

    connect(&PCBLayerManager::instance(), &PCBLayerManager::layerLockedChanged,
            this, [this](int, bool) {
                refreshLayers();
            });
}

void PCBLayerPanel::setupUI() {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Search and Filter area
    QWidget* filterArea = new QWidget(this);
    filterArea->setObjectName("LayerFilterArea");
    QVBoxLayout* filterLayout = new QVBoxLayout(filterArea);
    filterLayout->setContentsMargins(10, 10, 10, 10);
    filterLayout->setSpacing(8);

    m_searchEdit = new QLineEdit();
    m_searchEdit->setPlaceholderText("Filter layers...");
    m_searchEdit->setObjectName("LayerSearchEdit");
    m_searchEdit->setClearButtonEnabled(true);
    QAction* layerSearchIcon = m_searchEdit->addAction(QIcon(":/icons/tool_search.svg"), QLineEdit::LeadingPosition);
    layerSearchIcon->setObjectName("LayerSearchIconAction");
    filterLayout->addWidget(m_searchEdit);

    layout->addWidget(filterArea);

    // Active layer indicator (integrated into tree area or separate)
    m_activeLayerLabel = new QLabel("Active: Top Copper");
    m_activeLayerLabel->setObjectName("ActiveLayerLabel");

    layout->addWidget(m_activeLayerLabel);

    // Layer tree
    m_layerTree = new QTreeWidget();
    m_layerTree->setHeaderLabels({"", "Layer", ""});
    m_layerTree->setColumnWidth(0, 34);  // Visibility checkbox
    m_layerTree->setColumnWidth(2, 34);  // Color swatch
    m_layerTree->header()->setStretchLastSection(false);
    m_layerTree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_layerTree->setRootIsDecorated(false);
    m_layerTree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_layerTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_layerTree->setFrameShape(QFrame::NoFrame);
    m_layerTree->setObjectName("LayerTree");

    connect(m_layerTree, &QTreeWidget::itemClicked, this, &PCBLayerPanel::onLayerItemClicked);
    connect(m_layerTree, &QTreeWidget::itemDoubleClicked, this, &PCBLayerPanel::onLayerItemDoubleClicked);
    connect(m_layerTree, &QTreeWidget::customContextMenuRequested, this, &PCBLayerPanel::onLayerContextMenu);

    layout->addWidget(m_layerTree, 1);

    // Quick action buttons
    QWidget* footer = new QWidget(this);
    footer->setObjectName("LayerFooter");
    QHBoxLayout* buttonLayout = new QHBoxLayout(footer);
    buttonLayout->setContentsMargins(8, 8, 8, 8);
    buttonLayout->setSpacing(6);

    m_showAllBtn = new QPushButton("Show All");
    m_showAllBtn->setObjectName("LayerActionBtn");
    connect(m_showAllBtn, &QPushButton::clicked, this, &PCBLayerPanel::onShowAllLayers);

    m_hideAllBtn = new QPushButton("Hide All");
    m_hideAllBtn->setObjectName("LayerActionBtn");
    connect(m_hideAllBtn, &QPushButton::clicked, this, &PCBLayerPanel::onHideAllLayers);

    m_unusedToggleBtn = new QPushButton("+ Unused");
    m_unusedToggleBtn->setObjectName("LayerActionBtn");
    m_unusedToggleBtn->setCheckable(true);
    m_unusedToggleBtn->setChecked(false);
    m_unusedToggleBtn->setToolTip("Show unused inner copper layers beyond the active stackup");
    connect(m_unusedToggleBtn, &QPushButton::toggled, this, [this](bool checked) {
        m_showUnusedInner = checked;
        refreshLayers();
    });

    buttonLayout->addWidget(m_showAllBtn);
    buttonLayout->addWidget(m_hideAllBtn);
    buttonLayout->addStretch();
    buttonLayout->addWidget(m_unusedToggleBtn);

    layout->addWidget(footer);

    // Connect search
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < m_layerTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* item = m_layerTree->topLevelItem(i);
            bool match = item->text(1).contains(text, Qt::CaseInsensitive);
            item->setHidden(!match);
        }
    });
}

void PCBLayerPanel::refreshLayers() {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    int activeId = mgr.activeLayerId();
    PCBLayer* activeLayer = mgr.activeLayer();

    QSignalBlocker blocker(m_layerTree);
    m_layerTree->clear();

    const int maxInnerUsed = qMax(0, mgr.copperLayerCount() - 2);
    for (const PCBLayer& layer : mgr.layers()) {
        if (!m_showUnusedInner && layer.id() != activeId && layer.id() > 100 && layer.id() <= 130) {
            const int innerIdx = layer.id() - 100;
            if (innerIdx > maxInnerUsed) {
                continue;
            }
        }
        createLayerItem(layer.id(), layer.name(), layer.color(), 
                        layer.isVisible(), layer.id() == activeId);
    }

    // Update active layer label
    if (activeLayer) {
        m_activeLayerLabel->setText(QString("Active Layer: %1").arg(activeLayer->name()));
        
        // Crisp left accent bar in the active layer color (no emoji)
        m_activeLayerLabel->setStyleSheet(QString(R"(
            QLabel#ActiveLayerLabel {
                background-color: rgba(%1, %2, %3, 36);
                border: 1px solid rgba(%1, %2, %3, 72);
                border-left: 4px solid rgb(%1, %2, %3);
                border-radius: 0px;
                padding: 8px 12px;
                font-weight: 600;
                font-size: 12px;
                color: %4;
            }
        )").arg(activeLayer->color().red()).arg(activeLayer->color().green()).arg(activeLayer->color().blue()).arg(ThemeManager::theme() ? ThemeManager::theme()->textColor().name() : "#d8d8dc"));
    }
}

void PCBLayerPanel::createLayerItem(int layerId, const QString& name, 
                                     const QColor& color, bool visible, bool active) {
    QTreeWidgetItem* item = new QTreeWidgetItem();
    item->setData(0, Qt::UserRole, layerId);
    item->setText(1, name);
    
    // Visibility checkbox column
    item->setCheckState(0, visible ? Qt::Checked : Qt::Unchecked);
    
    // Active layer highlighting
    if (active) {
        item->setBackground(1, QBrush(QColor(99, 102, 241, 50)));
        QFont font = item->font(1);
        font.setBold(true);
        item->setFont(1, font);
    }

    // Color indicator
    item->setIcon(2, createColorSwatchIcon(color));
    item->setText(2, "");
    item->setTextAlignment(2, Qt::AlignCenter);

    m_layerTree->addTopLevelItem(item);
}

void PCBLayerPanel::selectLayer(int layerId) {
    PCBLayerManager::instance().setActiveLayer(layerId);
}

void PCBLayerPanel::onLayerItemClicked(QTreeWidgetItem* item, int column) {
    int layerId = item->data(0, Qt::UserRole).toInt();

    if (column == 0) {
        bool visible = item->checkState(0) == Qt::Checked;
        PCBLayerManager::instance().setLayerVisible(layerId, visible);
        refreshLayers();
        emit layerVisibilityChanged(layerId, visible);
    } else {
        // Select as active layer
        PCBLayerManager::instance().setActiveLayer(layerId);
        refreshLayers();
        emit activeLayerChanged(layerId);
    }
}

void PCBLayerPanel::onLayerItemDoubleClicked(QTreeWidgetItem* item, int column) {
    int layerId = item->data(0, Qt::UserRole).toInt();

    if (column == 2) {
        // Change color
        PCBLayer* layer = PCBLayerManager::instance().layer(layerId);
        if (layer) {
            QColor newColor = QColorDialog::getColor(layer->color(), this, 
                QString("Select color for %1").arg(layer->name()));
            if (newColor.isValid()) {
                layer->setColor(newColor);
                refreshLayers();
            }
        }
    }
}

void PCBLayerPanel::onLayerContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_layerTree->itemAt(pos);
    if (!item) return;

    int layerId = item->data(0, Qt::UserRole).toInt();
    PCBLayer* layer = PCBLayerManager::instance().layer(layerId);
    if (!layer) return;

    QMenu menu(this);
    if (ThemeManager::theme()) {
        menu.setStyleSheet(ThemeManager::theme()->widgetStylesheet());
    }

    QAction* setActiveAction = menu.addAction("Set as Active Layer");
    connect(setActiveAction, &QAction::triggered, this, [this, layerId]() {
        selectLayer(layerId);
    });

    QAction* soloAction = menu.addAction("Solo Layer (Show Only This)");
    connect(soloAction, &QAction::triggered, this, [this, layerId]() {
        setExclusiveVisibleLayer(layerId);
    });

    menu.addSeparator();

    QAction* toggleVisibleAction = menu.addAction(layer->isVisible() ? "Hide Layer" : "Show Layer");
    connect(toggleVisibleAction, &QAction::triggered, this, [this, layerId]() {
        PCBLayer* l = PCBLayerManager::instance().layer(layerId);
        if (l) {
            PCBLayerManager::instance().setLayerVisible(layerId, !l->isVisible());
            refreshLayers();
        }
    });

    QAction* lockAction = menu.addAction(layer->isLocked() ? "Unlock Layer" : "Lock Layer");
    connect(lockAction, &QAction::triggered, this, [layerId]() {
        PCBLayer* l = PCBLayerManager::instance().layer(layerId);
        if (l) {
            PCBLayerManager::instance().setLayerLocked(layerId, !l->isLocked());
        }
    });

    menu.addSeparator();

    QAction* changeColorAction = menu.addAction("Change Color...");
    connect(changeColorAction, &QAction::triggered, this, [this, layerId]() {
        PCBLayer* l = PCBLayerManager::instance().layer(layerId);
        if (l) {
            QColor newColor = QColorDialog::getColor(l->color(), this);
            if (newColor.isValid()) {
                l->setColor(newColor);
                refreshLayers();
            }
        }
    });

    menu.exec(m_layerTree->mapToGlobal(pos));
}

void PCBLayerPanel::onShowAllLayers() {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    for (const PCBLayer& layer : mgr.layers()) {
        mgr.setLayerVisible(layer.id(), true);
    }
    refreshLayers();
}

void PCBLayerPanel::onHideAllLayers() {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    for (const PCBLayer& layer : mgr.layers()) {
        mgr.setLayerVisible(layer.id(), false);
    }
    refreshLayers();
}

void PCBLayerPanel::onToggleTopLayers() {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    for (const PCBLayer& layer : mgr.layers()) {
        if (layer.side() == PCBLayer::Top) {
            mgr.toggleLayerVisibility(layer.id());
        }
    }
    refreshLayers();
}

void PCBLayerPanel::onToggleBottomLayers() {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    for (const PCBLayer& layer : mgr.layers()) {
        if (layer.side() == PCBLayer::Bottom) {
            mgr.toggleLayerVisibility(layer.id());
        }
    }
    refreshLayers();
}

void PCBLayerPanel::setExclusiveVisibleLayer(int layerId) {
    PCBLayerManager& mgr = PCBLayerManager::instance();
    for (const PCBLayer& layer : mgr.layers()) {
        mgr.setLayerVisible(layer.id(), layer.id() == layerId);
    }
    refreshLayers();
}

QIcon PCBLayerPanel::createColorSwatchIcon(const QColor& color) {
    QPixmap pixmap(24, 24);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor borderCol = isLight ? QColor(15, 23, 42, 70) : QColor(255, 255, 255, 55);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(borderCol, 1.0));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(1.0, 1.0, 10.0, 10.0), 2.5, 2.5);

    return QIcon(pixmap);
}

void PCBLayerPanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString inputBg = isLight ? "#ffffff" : winBg;
    const QString btnBg = isLight ? "#ffffff" : (theme ? theme->panelBackground().lighter(125).name() : "#27272a");
    const QString btnHover = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(120).name() : "#3f3f46");
    const QString itemHover = isLight ? "rgba(15, 23, 42, 0.04)" : "rgba(255, 255, 255, 0.04)";
    const QString itemSel = isLight ? "rgba(37, 99, 235, 0.12)" : "rgba(59, 130, 246, 0.18)";

    setStyleSheet(QString(
        "QWidget#LayerFilterArea { background-color: %1; border-bottom: 1px solid %3; }"
        "QLineEdit#LayerSearchEdit { background: %7; color: %4; border: 1px solid %3; border-radius: 4px; padding: 4px 8px; font-size: 11px; }"
        "QLineEdit#LayerSearchEdit:focus { border-color: %6; }"
        "QLabel#ActiveLayerLabel { background-color: %1; border-bottom: 1px solid %3; padding: 8px 12px; font-weight: 600; font-size: 11px; color: %4; }"
        "QTreeWidget#LayerTree { background: %2; border: none; outline: none; font-family: 'Inter', sans-serif; }"
        "QTreeWidget#LayerTree::item { padding: 6px 4px; border-bottom: 1px solid %3; color: %4; font-size: 11px; }"
        "QTreeWidget#LayerTree::item:selected { background: %11; color: %4; border-left: 2px solid %6; }"
        "QTreeWidget#LayerTree::item:hover:!selected { background: %10; }"
        "QTreeWidget#LayerTree QHeaderView::section { background: %1; color: %5; border: none; border-bottom: 1px solid %3; padding: 4px; font-size: 9px; font-weight: 700; text-transform: uppercase; }"
        "QWidget#LayerFooter { background: %1; border-top: 1px solid %3; }"
        "QPushButton#LayerActionBtn { background: %8; border: 1px solid %3; border-radius: 4px; padding: 4px 10px; color: %4; font-size: 10px; font-weight: 600; }"
        "QPushButton#LayerActionBtn:hover { background: %9; border-color: %6; }"
        "QPushButton#LayerActionBtn:checked { background: %6; border-color: %6; color: %12; }"
    ).arg(panelBg, winBg, border, text, textSec, accent, inputBg, btnBg, btnHover, itemHover, itemSel,
          (theme && theme->type() == PCBTheme::Engineering) ? "#0b1120" : "#ffffff"));

    if (auto* act = m_searchEdit ? m_searchEdit->findChild<QAction*>("LayerSearchIconAction") : nullptr) {
        QPixmap pix = QIcon(":/icons/tool_search.svg").pixmap(QSize(32, 32));
        if (!pix.isNull()) {
            QPainter p(&pix);
            p.setCompositionMode(QPainter::CompositionMode_SourceIn);
            p.fillRect(pix.rect(), theme ? theme->textSecondary() : QColor("#a1a1aa"));
            p.end();
            pix.setDevicePixelRatio(2.0);
            act->setIcon(QIcon(pix));
        }
    }

    refreshLayers();
}
