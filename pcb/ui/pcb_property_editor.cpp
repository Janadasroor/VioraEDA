/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_property_editor.h"
#include "theme_manager.h"
#include "../items/pcb_item.h"
#include "../items/trace_item.h"
#include "../items/component_item.h"
#include "../items/pad_item.h"
#include "../items/via_item.h"
#include "../items/copper_pour_item.h"
#include "../items/shape_item.h"
#include "../items/image_item.h"
#include "../layers/pcb_layer.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGraphicsScene>
#include <QPainter>
#include <QStyleOption>
#include <QSet>
#include <QAction>
#include <QScopedValueRollback>

namespace Flux {

// --- PreviewWidget ---

PreviewWidget::PreviewWidget(QWidget* parent) : QWidget(parent) {
    setFixedHeight(120);
    setObjectName("PropPreviewWidget");
}

void PreviewWidget::setItem(PCBItem* item) {
    m_item = item;
    update();
}

void PreviewWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    PCBTheme* theme = ThemeManager::theme();
    painter.fillRect(rect(), theme ? theme->panelBackground() : QColor(24, 24, 27));
    painter.setPen(theme ? theme->panelBorder() : QColor(39, 39, 42));
    painter.drawLine(0, height() - 1, width(), height() - 1);

    if (!m_item) {
        painter.setPen(theme ? theme->textSecondary() : QColor(113, 113, 122));
        painter.drawText(rect(), Qt::AlignCenter, "No selection");
        return;
    }

    painter.translate(width() / 2, height() / 2);
    
    // Scale to fit
    painter.scale(2.0, 2.0);

    const QColor accent = theme ? theme->accentColor() : QColor(59, 130, 246);
    QColor accentFill = accent;
    accentFill.setAlpha(40);
    QPen p(accent, 2);
    painter.setPen(p);
    painter.setBrush(accentFill);

    if (dynamic_cast<TraceItem*>(m_item.data())) {
        painter.drawLine(QPointF(-20, 0), QPointF(20, 0));
    } else if (dynamic_cast<ViaItem*>(m_item.data())) {
        painter.drawEllipse(QPointF(0, 0), 10, 10);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(0, 0), 5, 5);
    } else {
        painter.drawRect(-15, -15, 30, 30);
    }
}

// --- PropertyRow ---

PropertyRow::PropertyRow(const QString& label, QWidget* editor, QWidget* parent)
    : QWidget(parent), m_label(label) {
    QHBoxLayout* layout = new QHBoxLayout(this);
    layout->setContentsMargins(16, 4, 16, 4);
    layout->setSpacing(8);

    QLabel* labelWidget = new QLabel(label);
    labelWidget->setObjectName("PropRowLabel");
    labelWidget->setFixedWidth(120);
    
    layout->addWidget(labelWidget);
    layout->addWidget(editor, 1);
    
    setFixedHeight(36);
}

void PropertyRow::setVisible(bool visible) {
    QWidget::setVisible(visible);
}

// --- PropertySection ---

PropertySection::PropertySection(const QString& title, QWidget* parent)
    : QWidget(parent), m_title(title) {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto tintedChevron = [](bool expanded) {
        QPixmap pix = QIcon(expanded ? ":/icons/chevron_down.svg" : ":/icons/chevron_right.svg").pixmap(QSize(24, 24));
        if (!pix.isNull()) {
            QPainter p(&pix);
            p.setCompositionMode(QPainter::CompositionMode_SourceIn);
            p.fillRect(pix.rect(), ThemeManager::theme() ? ThemeManager::theme()->textSecondary() : QColor("#a1a1aa"));
            p.end();
            pix.setDevicePixelRatio(2.0);
            return QIcon(pix);
        }
        return QIcon();
    };

    m_headerBtn = new QPushButton(title.toUpper());
    m_headerBtn->setCheckable(true);
    m_headerBtn->setChecked(true);
    m_headerBtn->setObjectName("PropSectionHeader");
    m_headerBtn->setIcon(tintedChevron(true));
    m_headerBtn->setIconSize(QSize(12, 12));

    m_container = new QWidget();
    m_rowsLayout = new QVBoxLayout(m_container);
    m_rowsLayout->setContentsMargins(0, 4, 0, 8);
    m_rowsLayout->setSpacing(0);

    layout->addWidget(m_headerBtn);
    layout->addWidget(m_container);

    connect(m_headerBtn, &QPushButton::toggled, this, [this, tintedChevron](bool checked) {
        m_container->setVisible(checked);
        m_headerBtn->setIcon(tintedChevron(checked));
    });
}

void PropertySection::addRow(PropertyRow* row) {
    m_rowsLayout->addWidget(row);
}

void PropertySection::clear() {
    QLayoutItem* item;
    while ((item = m_rowsLayout->takeAt(0)) != nullptr) {
        if (item->widget()) delete item->widget();
        delete item;
    }
}

void PropertySection::setTitle(const QString& title) {
    m_headerBtn->setText(title.toUpper());
}

void PropertySection::filterRows(const QString& filter) {
    bool anyVisible = false;
    for (int i = 0; i < m_rowsLayout->count(); ++i) {
        QWidget* w = m_rowsLayout->itemAt(i)->widget();
        if (auto* row = qobject_cast<PropertyRow*>(w)) {
            bool match = row->label().contains(filter, Qt::CaseInsensitive);
            row->setVisible(match);
            if (match) anyVisible = true;
        }
    }
    setVisible(anyVisible || filter.isEmpty());
}

// --- PCBPropertyEditor ---

PCBPropertyEditor::PCBPropertyEditor(QWidget* parent)
    : QWidget(parent) {
    setupUi();
    applyTheme();
}

void PCBPropertyEditor::setupUi() {
    QVBoxLayout* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    setObjectName("PCBPropertyEditor");

    // Header with Search
    QWidget* header = new QWidget();
    header->setFixedHeight(70);
    header->setObjectName("PropHeader");
    QVBoxLayout* headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(12, 10, 12, 10);
    headerLayout->setSpacing(6);
    
    QLabel* title = new QLabel("PROPERTIES");
    title->setObjectName("PropTitle");
    
    m_searchEdit = new QLineEdit();
    m_searchEdit->setPlaceholderText("Search properties...");
    m_searchEdit->setObjectName("PropSearchEdit");
    m_searchEdit->setClearButtonEnabled(true);
    QAction* propSearchIcon = m_searchEdit->addAction(QIcon(":/icons/tool_search.svg"), QLineEdit::LeadingPosition);
    propSearchIcon->setObjectName("PropSearchIconAction");
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PCBPropertyEditor::onSearchChanged);

    headerLayout->addWidget(title);
    headerLayout->addWidget(m_searchEdit);
    layout->addWidget(header);

    // Mini Preview Widget (hidden when nothing is selected)
    m_previewWidget = new PreviewWidget();
    m_previewWidget->setVisible(false);
    layout->addWidget(m_previewWidget);

    // Scroll Area
    m_scrollArea = new QScrollArea();
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setStyleSheet("background: transparent;");
    
    m_contentWidget = new QWidget();
    m_contentLayout = new QVBoxLayout(m_contentWidget);
    m_contentLayout->setContentsMargins(0, 0, 0, 0);
    m_contentLayout->setSpacing(0);
    m_contentLayout->addStretch();
    
    m_scrollArea->setWidget(m_contentWidget);
    layout->addWidget(m_scrollArea, 1);
}

void PCBPropertyEditor::setPCBItems(const QList<PCBItem*>& items) {
    if (m_blockSignals) return;

    m_items.clear();
    m_items.reserve(items.size());
    for (PCBItem* item : items) {
        if (item) {
            m_items.append(item);
        }
    }
    clear();

    if (m_items.isEmpty()) return;

    if (m_previewWidget) m_previewWidget->setVisible(true);
    populateProperties();
}

void PCBPropertyEditor::clear() {
    if (m_previewWidget) {
        m_previewWidget->setItem(nullptr);
        m_previewWidget->setVisible(false);
    }
    for (auto* section : m_sections) {
        section->deleteLater();
    }
    m_sections.clear();
    
    // Reset layout
    QLayoutItem* item;
    while ((item = m_contentLayout->takeAt(0)) != nullptr) {
        if (item->widget()) item->widget()->hide();
        delete item;
    }
    m_contentLayout->addStretch();
}

void PCBPropertyEditor::populateProperties() {
    auto addSection = [&](const QString& title) {
        auto* section = new PropertySection(title);
        m_contentLayout->insertWidget(m_contentLayout->count() - 1, section);
        m_sections.append(section);
        return section;
    };

    auto createDoubleSpin = [&](double val, const QString& name) {
        auto* spin = new QDoubleSpinBox();
        spin->setRange(-10000, 10000);
        spin->setDecimals(3);
        spin->setValue(val);
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), [this, name](double v) {
            if (!m_blockSignals) emit propertyChanged(name, v);
        });
        return spin;
    };

    auto createEdit = [&](const QString& val, const QString& name) {
        auto* edit = new QLineEdit(val);
        QPointer<QLineEdit> safeEdit(edit);
        connect(edit, &QLineEdit::editingFinished, this, [this, safeEdit, name]() {
            if (!m_blockSignals && safeEdit) emit propertyChanged(name, safeEdit->text());
        });
        return edit;
    };

    auto createBoolCheckBox = [&](bool val, const QString& name) {
        auto* check = new QCheckBox();
        check->setChecked(val);
        connect(check, &QCheckBox::toggled, [this, name](bool v) {
            if (!m_blockSignals) emit propertyChanged(name, v);
        });
        return check;
    };

    auto createEnumCombo = [&](const QStringList& options, const QString& current, const QString& name) {
        auto* combo = new QComboBox();
        combo->addItems(options);
        combo->setCurrentText(current);
        connect(combo, &QComboBox::currentTextChanged, [this, name](const QString& v) {
            if (!m_blockSignals) emit propertyChanged(name, v);
        });
        return combo;
    };

    auto createNetCombo = [&](const QString& current, const QString& propertyName = QString("Net")) {
        auto* combo = new QComboBox();
        combo->setEditable(true);
        combo->setInsertPolicy(QComboBox::NoInsert);

        QSet<QString> netSet;
        QSet<QGraphicsScene*> visitedScenes;
        for (const QPointer<PCBItem>& pcbItem : m_items) {
            if (!pcbItem || !pcbItem->scene()) {
                continue;
            }
            QGraphicsScene* scene = pcbItem->scene();
            if (visitedScenes.contains(scene)) {
                continue;
            }
            visitedScenes.insert(scene);
            const QList<QGraphicsItem*> sceneItems = scene->items();
            for (QGraphicsItem* gItem : sceneItems) {
                if (auto* other = dynamic_cast<PCBItem*>(gItem)) {
                    const QString net = other->netName().trimmed();
                    if (!net.isEmpty()) {
                        netSet.insert(net);
                    }
                }
            }
        }

        QStringList nets = netSet.values();
        nets.sort(Qt::CaseInsensitive);
        if (!nets.contains("No Net")) {
            nets.prepend("No Net");
        }
        combo->addItems(nets);
        combo->setCurrentText(current.isEmpty() ? "No Net" : current);

        connect(combo, &QComboBox::currentTextChanged, [this, propertyName](const QString& v) {
            if (!m_blockSignals) {
                emit propertyChanged(propertyName, v == "No Net" ? QString() : v);
            }
        });
        return combo;
    };

    PCBItem* item = nullptr;
    for (const QPointer<PCBItem>& candidate : m_items) {
        if (candidate) { item = candidate.data(); break; }
    }
    if (!item) return;
    m_previewWidget->setItem(item);

    QScopedValueRollback<bool> signalGuard(m_blockSignals, true);

    auto createLayerCombo = [&](int currentLayer, const QString& name) {
        auto* combo = new QComboBox();
        QStringList layerNames;
        QList<int> layerIds;

        auto addL = [&](int id, const QString& label) {
            layerNames.append(label);
            layerIds.append(id);
        };

        const int activeInnerCount = qMax(0, PCBLayerManager::instance().copperLayerCount() - 2);
        for (const PCBLayer& l : PCBLayerManager::instance().layers()) {
            if (l.id() >= 101 && l.id() <= 130 && (l.id() - 100) > activeInnerCount && l.id() != currentLayer) {
                continue;
            }
            if (!layerIds.contains(l.id())) {
                addL(l.id(), l.name());
            }
        }
        if (!layerIds.contains(currentLayer)) {
            addL(currentLayer, QString("Layer %1").arg(currentLayer));
        }

        combo->addItems(layerNames);

        int selectedIdx = layerIds.indexOf(currentLayer);
        if (selectedIdx >= 0) combo->setCurrentIndex(selectedIdx);
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), [this, name, layerIds](int idx) {
            if (!m_blockSignals && idx >= 0 && idx < layerIds.size()) {
                emit propertyChanged(name, layerIds[idx]);
            }
        });
        return combo;
    };

    // Identification
    auto* idSection = addSection("Identification");
    idSection->addRow(new PropertyRow("Name", createEdit(item->name(), "Name")));
    idSection->addRow(new PropertyRow("Layer", createLayerCombo(item->layer(), "Layer")));
    idSection->addRow(new PropertyRow("Locked", createBoolCheckBox(item->isLocked(), "Locked")));

    // Geometry
    auto* geoSection = addSection("Geometry");
    geoSection->addRow(new PropertyRow("Pos X (mm)", createDoubleSpin(item->pos().x(), "Position X (mm)")));
    geoSection->addRow(new PropertyRow("Pos Y (mm)", createDoubleSpin(item->pos().y(), "Position Y (mm)")));
    geoSection->addRow(new PropertyRow("Rotation", createDoubleSpin(item->rotation(), "Rotation (deg)")));

    // Type Specific
    if (m_items.size() == 1) {
        if (auto* trace = dynamic_cast<TraceItem*>(item)) {
            auto* traceSection = addSection("Trace Parameters");
            traceSection->addRow(new PropertyRow("Net", createNetCombo(trace->netName())));
            traceSection->addRow(new PropertyRow("Width (mm)", createDoubleSpin(trace->width(), "Width (mm)")));
            traceSection->addRow(new PropertyRow("Start X", createDoubleSpin(trace->startPoint().x(), "Start X (mm)")));
            traceSection->addRow(new PropertyRow("Start Y", createDoubleSpin(trace->startPoint().y(), "Start Y (mm)")));
            traceSection->addRow(new PropertyRow("End X", createDoubleSpin(trace->endPoint().x(), "End X (mm)")));
            traceSection->addRow(new PropertyRow("End Y", createDoubleSpin(trace->endPoint().y(), "End Y (mm)")));
        } else if (auto* via = dynamic_cast<ViaItem*>(item)) {
            auto* viaElectricalSection = addSection("Electrical Properties");
            viaElectricalSection->addRow(new PropertyRow("Net", createNetCombo(via->netName())));

            auto* viaSection = addSection("Via Parameters");
            viaSection->addRow(new PropertyRow("Diameter (mm)", createDoubleSpin(via->diameter(), "Diameter (mm)")));
            viaSection->addRow(new PropertyRow("Drill (mm)", createDoubleSpin(via->drillSize(), "Drill Size (mm)")));
            viaSection->addRow(new PropertyRow("Microvia", createBoolCheckBox(via->isMicrovia(), "Microvia")));
            viaSection->addRow(new PropertyRow("Start Layer", createLayerCombo(via->startLayer(), "Via Start Layer")));
            viaSection->addRow(new PropertyRow("End Layer", createLayerCombo(via->endLayer(), "Via End Layer")));
        } else if (auto* pad = dynamic_cast<PadItem*>(item)) {
            auto* padElectricalSection = addSection("Electrical Properties");
            padElectricalSection->addRow(new PropertyRow("Net", createNetCombo(pad->netName())));

            auto* padSection = addSection("Pad Parameters");
            QString padNum = (pad->model() && !pad->model()->number().isEmpty()) ? pad->model()->number() : "1";
            padSection->addRow(new PropertyRow("Pad Number", createEdit(padNum, "Pad Number")));
            padSection->addRow(new PropertyRow("Shape", createEnumCombo({"Round", "Rect", "Oblong"}, pad->padShape(), "Pad Shape")));
            padSection->addRow(new PropertyRow("Size X (mm)", createDoubleSpin(pad->size().width(), "Size X (mm)")));
            padSection->addRow(new PropertyRow("Size Y (mm)", createDoubleSpin(pad->size().height(), "Size Y (mm)")));
            padSection->addRow(new PropertyRow("Drill (mm)", createDoubleSpin(pad->drillSize(), "Drill Size (mm)")));
        } else if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            auto* compSection = addSection("Component Info");
            compSection->addRow(new PropertyRow("Footprint", createEdit(comp->componentType(), "Component Type")));
            compSection->addRow(new PropertyRow("Value", createEdit(comp->value(), "Value")));
            compSection->addRow(new PropertyRow("Height (mm)", createDoubleSpin(comp->height(), "Height (mm)")));
            compSection->addRow(new PropertyRow("3D Model", createEdit(comp->modelPath(), "3D Model Path")));
            compSection->addRow(new PropertyRow("3D Scale", createDoubleSpin(comp->modelScale(), "3D Model Scale")));

            QList<PadItem*> pads;
            for (QGraphicsItem* child : comp->childItems()) {
                if (auto* pad = dynamic_cast<PadItem*>(child)) {
                    pads.append(pad);
                }
            }
            if (pads.size() == 1) {
                auto* compElectricalSection = addSection("Electrical Properties");
                compElectricalSection->addRow(new PropertyRow("Net", createNetCombo(pads.first()->netName(), "Component Net")));
            }
        } else if (auto* image = dynamic_cast<PCBImageItem*>(item)) {
            auto* imageSection = addSection("Image");
            imageSection->addRow(new PropertyRow("Width (mm)", createDoubleSpin(image->sizeMm().width(), "Image Width (mm)")));
            imageSection->addRow(new PropertyRow("Height (mm)", createDoubleSpin(image->sizeMm().height(), "Image Height (mm)")));
        } else if (auto* shape = dynamic_cast<PCBShapeItem*>(item)) {
            auto* shapeSection = addSection("Shape");
            shapeSection->addRow(new PropertyRow("Type", createEdit(shape->shapeKindName(), "Shape Type")));
            shapeSection->addRow(new PropertyRow("Width (mm)", createDoubleSpin(shape->sizeMm().width(), "Shape Width (mm)")));
            shapeSection->addRow(new PropertyRow("Height (mm)", createDoubleSpin(shape->sizeMm().height(), "Shape Height (mm)")));
            shapeSection->addRow(new PropertyRow("Stroke (mm)", createDoubleSpin(shape->strokeWidth(), "Shape Stroke Width (mm)")));
            if (shape->shapeKind() == PCBShapeItem::ShapeKind::Arc) {
                shapeSection->addRow(new PropertyRow("Start Angle", createDoubleSpin(shape->startAngleDeg(), "Arc Start Angle (deg)")));
                shapeSection->addRow(new PropertyRow("Span Angle", createDoubleSpin(shape->spanAngleDeg(), "Arc Span Angle (deg)")));
            }
        } else if (auto* pour = dynamic_cast<CopperPourItem*>(item)) {
            const QRectF bounds = pour->polygon().boundingRect();
            auto* zoneGeoSection = addSection("Zone Geometry");
            zoneGeoSection->addRow(new PropertyRow("Width (mm)", createDoubleSpin(bounds.width(), "Shape Width (mm)")));
            zoneGeoSection->addRow(new PropertyRow("Height (mm)", createDoubleSpin(bounds.height(), "Shape Height (mm)")));

            auto* electricalSection = addSection("Electrical Properties");
            electricalSection->addRow(new PropertyRow("Net", createNetCombo(pour->netName())));
            electricalSection->addRow(new PropertyRow("Clearance (mm)", createDoubleSpin(pour->clearance(), "Clearance (mm)")));
            electricalSection->addRow(new PropertyRow("Min Width (mm)", createDoubleSpin(pour->minWidth(), "Min Width (mm)")));
            electricalSection->addRow(new PropertyRow("Priority", createDoubleSpin(pour->priority(), "Priority")));

            auto* fillSection = addSection("Fill Properties");
            fillSection->addRow(new PropertyRow("Filled", createBoolCheckBox(pour->filled(), "Filled")));
            fillSection->addRow(new PropertyRow(
                "Pour Type",
                createEnumCombo({"Solid", "Hatch"}, pour->pourType() == CopperPourItem::PourType::SolidPour ? "Solid" : "Hatch", "Pour Type")));
            fillSection->addRow(new PropertyRow("Remove Islands", createBoolCheckBox(pour->removeIslands(), "Remove Islands")));

            auto* thermalSection = addSection("Thermal Relief");
            thermalSection->addRow(new PropertyRow("Use Thermals", createBoolCheckBox(pour->useThermalReliefs(), "Use Thermal Reliefs")));
            thermalSection->addRow(new PropertyRow("Spoke Width (mm)", createDoubleSpin(pour->thermalSpokeWidth(), "Thermal Spoke Width (mm)")));
            thermalSection->addRow(new PropertyRow("Spoke Count", createDoubleSpin(pour->thermalSpokeCount(), "Thermal Spoke Count")));
            thermalSection->addRow(new PropertyRow("Spoke Angle (deg)", createDoubleSpin(pour->thermalSpokeAngleDeg(), "Thermal Angle (deg)")));
        }
    } else {
        // Multi-selection Batch Editing
        bool allTraces = std::all_of(m_items.begin(), m_items.end(), [](PCBItem* i){ return dynamic_cast<TraceItem*>(i) != nullptr; });
        bool allVias = std::all_of(m_items.begin(), m_items.end(), [](PCBItem* i){ return dynamic_cast<ViaItem*>(i) != nullptr; });
        bool allPads = std::all_of(m_items.begin(), m_items.end(), [](PCBItem* i){ return dynamic_cast<PadItem*>(i) != nullptr; });

        if (allTraces) {
            auto* batchSection = addSection(QString("Batch Trace Parameters (%1 items)").arg(m_items.size()));
            TraceItem* firstTrace = dynamic_cast<TraceItem*>(item);
            batchSection->addRow(new PropertyRow("Net", createNetCombo(firstTrace->netName())));
            batchSection->addRow(new PropertyRow("Width (mm)", createDoubleSpin(firstTrace->width(), "Width (mm)")));
        } else if (allVias) {
            auto* batchSection = addSection(QString("Batch Via Parameters (%1 items)").arg(m_items.size()));
            ViaItem* firstVia = dynamic_cast<ViaItem*>(item);
            batchSection->addRow(new PropertyRow("Net", createNetCombo(firstVia->netName())));
            batchSection->addRow(new PropertyRow("Diameter (mm)", createDoubleSpin(firstVia->diameter(), "Diameter (mm)")));
            batchSection->addRow(new PropertyRow("Drill (mm)", createDoubleSpin(firstVia->drillSize(), "Drill Size (mm)")));
        } else if (allPads) {
            auto* batchSection = addSection(QString("Batch Pad Parameters (%1 items)").arg(m_items.size()));
            PadItem* firstPad = dynamic_cast<PadItem*>(item);
            batchSection->addRow(new PropertyRow("Net", createNetCombo(firstPad->netName())));
            batchSection->addRow(new PropertyRow("Size X (mm)", createDoubleSpin(firstPad->size().width(), "Size X (mm)")));
            batchSection->addRow(new PropertyRow("Size Y (mm)", createDoubleSpin(firstPad->size().height(), "Size Y (mm)")));
            batchSection->addRow(new PropertyRow("Drill (mm)", createDoubleSpin(firstPad->drillSize(), "Drill Size (mm)")));
        }
    }
}

void PCBPropertyEditor::onSearchChanged(const QString& text) {
    for (auto* section : m_sections) {
        section->filterRows(text);
    }
}


void PCBPropertyEditor::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QString winBg = theme ? theme->windowBackground().name() : "#141417";
    const QString panelBg = theme ? theme->panelBackground().name() : "#18181b";
    const QString border = theme ? theme->panelBorder().name() : "#27272a";
    const QString text = theme ? theme->textColor().name() : "#f4f4f5";
    const QString textSec = theme ? theme->textSecondary().name() : "#a1a1aa";
    const QString accent = theme ? theme->accentColor().name() : "#2563eb";
    const QString inputBg = isLight ? "#ffffff" : panelBg;
    const QString hoverBg = isLight ? "#f1f5f9" : (theme ? theme->panelBorder().lighter(115).name() : "#27272a");

    setStyleSheet(QString(
        "QWidget#PCBPropertyEditor { background: %1; border-left: 1px solid %3; }"
        "QWidget#PropHeader { background-color: %2; border-bottom: 1px solid %3; }"
        "QLabel#PropTitle { color: %5; font-weight: 800; font-size: 10px; letter-spacing: 1.2px; background: transparent; }"
        "QLineEdit#PropSearchEdit { background: %7; color: %4; border: 1px solid %3; border-radius: 4px; padding: 5px 10px; font-size: 11px; }"
        "QLineEdit#PropSearchEdit:focus { border-color: %6; }"
        "QPushButton#PropSectionHeader { background: %2; color: %5; border: none; border-top: 1px solid %3; border-bottom: 1px solid %3; text-align: left; padding: 8px 12px; font-size: 9px; font-weight: 700; letter-spacing: 0.8px; }"
        "QPushButton#PropSectionHeader:hover { background: %8; color: %4; }"
        "QPushButton#PropSectionHeader:checked { color: %6; }"
        "QLabel#PropRowLabel { color: %5; font-size: 12px; background: transparent; }"
        "QWidget#PCBPropertyEditor QDoubleSpinBox, QWidget#PCBPropertyEditor QLineEdit, QWidget#PCBPropertyEditor QComboBox { background: %7; color: %4; border: 1px solid %3; border-radius: 4px; padding: 3px 6px; font-size: 11px; }"
        "QWidget#PCBPropertyEditor QDoubleSpinBox:focus, QWidget#PCBPropertyEditor QLineEdit:focus, QWidget#PCBPropertyEditor QComboBox:focus { border-color: %6; }"
        "QWidget#PCBPropertyEditor QCheckBox { spacing: 8px; }"
        "QWidget#PCBPropertyEditor QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid %3; border-radius: 3px; background: %7; }"
        "QWidget#PCBPropertyEditor QCheckBox::indicator:hover { border-color: %6; }"
        "QWidget#PCBPropertyEditor QCheckBox::indicator:checked { background: %6; border-color: %6; image: url(:/icons/check.svg); }"
        "QWidget#PCBPropertyEditor QCheckBox::indicator:indeterminate { background: %6; border-color: %6; }"
        "QWidget#PCBPropertyEditor QCheckBox::indicator:disabled { background: %2; border-color: %3; }"
    ).arg(winBg, panelBg, border, text, textSec, accent, inputBg, hoverBg));

    if (auto* act = m_searchEdit ? m_searchEdit->findChild<QAction*>("PropSearchIconAction") : nullptr) {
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
    if (m_previewWidget) m_previewWidget->update();
}

} // namespace Flux
