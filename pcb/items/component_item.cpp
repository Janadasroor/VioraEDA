/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "component_item.h"
#include "pad_item.h"
#include "theme_manager.h"
#include "../layers/pcb_layer.h"
#include "../../footprints/footprint_library.h"
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QJsonObject>
#include <QJsonArray>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QRegularExpression>
#endif
#include <QGraphicsPathItem>
#include <QPainterPath>
#include <QGraphicsLineItem>
#include <QGraphicsEllipseItem>
#include <QDebug>

using namespace Flux::Model;

namespace {
constexpr int kFootprintPrimitiveLayerKey = 0x46504C59; // "FPLY"

QColor footprintLayerColor(Flux::Model::FootprintPrimitive::Layer layer, PCBTheme* theme) {
    auto fromMgr = [&](int layerId, const QColor& fallback) -> QColor {
        if (PCBLayer* l = PCBLayerManager::instance().layer(layerId)) {
            return l->color();
        }
        return fallback;
    };

    switch (layer) {
    case Flux::Model::FootprintPrimitive::Top_Copper:
        return fromMgr(PCBLayerManager::TopCopper, theme ? theme->topCopper() : QColor(220, 40, 40));
    case Flux::Model::FootprintPrimitive::Bottom_Copper:
        return fromMgr(PCBLayerManager::BottomCopper, theme ? theme->bottomCopper() : QColor(59, 130, 246));
    case Flux::Model::FootprintPrimitive::Top_Silkscreen:
        return fromMgr(PCBLayerManager::TopSilkscreen, theme ? theme->topSilkscreen() : QColor(240, 240, 240));
    case Flux::Model::FootprintPrimitive::Bottom_Silkscreen:
        return fromMgr(PCBLayerManager::BottomSilkscreen, theme ? theme->bottomSilkscreen() : QColor(200, 200, 200));
    case Flux::Model::FootprintPrimitive::Top_SolderMask:
        return fromMgr(PCBLayerManager::TopSoldermask, theme ? theme->topSoldermask() : QColor(20, 100, 40, 140));
    case Flux::Model::FootprintPrimitive::Bottom_SolderMask:
        return fromMgr(PCBLayerManager::BottomSoldermask, theme ? theme->bottomSoldermask() : QColor(20, 40, 100, 140));
    case Flux::Model::FootprintPrimitive::Top_Courtyard:
        return fromMgr(PCBLayerManager::TopCourtyard, theme ? theme->edgeCuts() : QColor(200, 200, 160));
    case Flux::Model::FootprintPrimitive::Bottom_Courtyard:
        return fromMgr(PCBLayerManager::BottomCourtyard, theme ? theme->edgeCuts().darker(115) : QColor(128, 128, 96));
    case Flux::Model::FootprintPrimitive::Top_Fabrication:
        return fromMgr(PCBLayerManager::TopFabrication, theme ? theme->componentOutline() : QColor(144, 160, 176));
    case Flux::Model::FootprintPrimitive::Bottom_Fabrication:
        return fromMgr(PCBLayerManager::BottomFabrication, theme ? theme->componentOutline().darker(120) : QColor(160, 144, 128));
    case Flux::Model::FootprintPrimitive::Top_SolderPaste:
        return fromMgr(PCBLayerManager::TopPaste, theme ? theme->padFill().lighter(125) : QColor(128, 200, 255));
    case Flux::Model::FootprintPrimitive::Bottom_SolderPaste:
        return fromMgr(PCBLayerManager::BottomPaste, theme ? theme->padFill().darker(105) : QColor(64, 128, 200));
    case Flux::Model::FootprintPrimitive::Top_Adhesive:
        return fromMgr(PCBLayerManager::TopAdhesive, QColor(168, 85, 247));
    case Flux::Model::FootprintPrimitive::Bottom_Adhesive:
        return fromMgr(PCBLayerManager::BottomAdhesive, QColor(217, 70, 239));
    case Flux::Model::FootprintPrimitive::Inner_Copper_1:
        return fromMgr(101, QColor(200, 200, 50));
    case Flux::Model::FootprintPrimitive::Inner_Copper_2:
        return fromMgr(102, QColor(200, 50, 200));
    case Flux::Model::FootprintPrimitive::Inner_Copper_3:
        return fromMgr(103, QColor(50, 200, 200));
    case Flux::Model::FootprintPrimitive::Inner_Copper_4:
        return fromMgr(104, QColor(200, 100, 50));
    default:
        return theme ? theme->multiLayer() : QColor(255, 255, 100);
    }
}
}

ComponentItem::ComponentItem(QPointF pos, QString type, QGraphicsItem *parent)
    : PCBItem(parent)
    , m_model(new ComponentModel())
    , m_ownsModel(true)
    , m_body(nullptr)
    , m_label(nullptr) {

    m_model->setPos(pos);
    m_model->setComponentType(type);
    m_model->setSize(QSizeF(5.0, 5.0)); // Default fallback size

    setPos(pos);
    setFiltersChildEvents(false); // Allow children to receive mouse events directly
    createBody();
    createLabel();
    createPads(); // This will populate model from library if available
}

ComponentItem::ComponentItem(ComponentModel* model, QGraphicsItem *parent)
    : PCBItem(parent)
    , m_model(model)
    , m_ownsModel(false)
    , m_body(nullptr)
    , m_label(nullptr) {

    setPos(model->pos());
    setRotation(model->rotation());
    setName(model->name());
    setLayer(model->layer());
    setId(model->id());
    setFiltersChildEvents(false); // Allow children to receive mouse events directly
    createBody();
    createLabel();
    createPads(); // This will create UI items for existing PadModels
}

ComponentItem::~ComponentItem() {
    if (m_ownsModel) {
        delete m_model;
    }
}

QVariant ComponentItem::itemChange(GraphicsItemChange change, const QVariant &value) {
    if (m_model) {
        if (change == ItemPositionHasChanged) {
            m_model->setPos(value.toPointF());
        } else if (change == ItemRotationHasChanged) {
            m_model->setRotation(value.toDouble());
        }
    }
    return PCBItem::itemChange(change, value);
}

void ComponentItem::setComponentType(const QString& type) {
    if (m_model->componentType() != type) {
        m_model->setComponentType(type);
        if (m_label) {
            m_label->setText(type);
            qreal targetHeight = 1.5;
            QRectF br = m_label->boundingRect();
            if (br.height() > 0) {
                m_label->setScale(targetHeight / br.height());
            }
            qreal s = m_label->scale();
            m_label->setPos(-br.width() * s / 2.0, -br.height() * s / 2.0);
        }
        
        m_model->clearPads(); // Reset model pads so they are regenerated
        createPads(); 
        updateBody();
        update();
    }
}

void ComponentItem::setName(const QString& name) {
    PCBItem::setName(name);
    if (m_model) {
        m_model->setName(name);
    }
    if (m_label && !name.isEmpty()) {
        m_label->setText(name);
        const qreal targetHeight = 1.0;
        const QRectF br = m_label->boundingRect();
        if (br.height() > 0.0) {
            m_label->setScale(targetHeight / br.height());
        }
        const qreal s = m_label->scale();
        m_label->setPos(-br.width() * s / 2.0, -br.height() * s / 2.0);
    }
}

void ComponentItem::setValue(const QString& value) {
    if (m_model) {
        m_model->setValue(value);
    }
}

void ComponentItem::setSize(const QSizeF& size) {
    if (m_model->size() != size) {
        prepareGeometryChange();
        m_model->setSize(size);
        updateBody();
        update();
    }
}

void ComponentItem::setLayer(int layer) {
    if (m_layer != layer) {
        m_layer = layer;
        m_model->setLayer(layer);
        // Cascade to pads
        for (auto* child : childItems()) {
            if (PadItem* pad = dynamic_cast<PadItem*>(child)) {
                pad->setLayer(layer);
            }
        }
        update();
    }
}

QRectF ComponentItem::boundingRect() const {
    if (FootprintLibraryManager::instance().hasFootprint(m_model->componentType())) {
        FootprintDefinition def = FootprintLibraryManager::instance().findFootprint(m_model->componentType());
        return def.boundingRect().adjusted(-1, -1, 1, 1);
    }

    QSizeF size = m_model->size();
    return QRectF(-size.width()/2 - 2, -size.height()/2 - 2,
                  size.width() + 4, size.height() + 4);
}

QPainterPath ComponentItem::shape() const {
    QPainterPath path;
    
    // Add the body/footprint bounding rectangle so clicking anywhere inside selects the component
    if (FootprintLibraryManager::instance().hasFootprint(m_model->componentType())) {
        FootprintDefinition def = FootprintLibraryManager::instance().findFootprint(m_model->componentType());
        path.addRect(def.boundingRect());
    } else {
        QSizeF size = m_model->size();
        if (size.width() <= 0) size.setWidth(2.0);
        if (size.height() <= 0) size.setHeight(2.0);
        path.addRect(-size.width()/2, -size.height()/2, size.width(), size.height());
    }

    for (QGraphicsItem* child : childItems()) {
        if (child->isVisible() && (dynamic_cast<PadItem*>(child))) {
            path.addPath(child->mapToParent(child->shape()));
        }
    }

    return path.simplified();
}

void ComponentItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) {
    Q_UNUSED(option)
    Q_UNUSED(widget)
    drawSelectionGlow(painter);
}

void ComponentItem::refreshTheme() {
    PCBTheme* theme = ThemeManager::theme();
    const QColor outlineCol = theme ? theme->componentOutline() : QColor(52, 211, 153);
    if (m_body) {
        m_body->setPen(QPen(outlineCol, 0.15));
    }
    if (m_label) {
        m_label->setBrush(QBrush(outlineCol));
    }
    for (QGraphicsItem* item : m_footprintItems) {
        if (!item) continue;
        const QVariant layerVar = item->data(kFootprintPrimitiveLayerKey);
        if (!layerVar.isValid()) continue;
        const auto primLayer = static_cast<Flux::Model::FootprintPrimitive::Layer>(layerVar.toInt());
        QPen pen(footprintLayerColor(primLayer, theme), 0.15);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        if (auto* li = dynamic_cast<QGraphicsLineItem*>(item)) {
            li->setPen(pen);
        } else if (auto* si = dynamic_cast<QAbstractGraphicsShapeItem*>(item)) {
            si->setPen(pen);
        }
    }
    update();
}

void ComponentItem::createBody() {
    if (m_body) delete m_body;
    QSizeF size = m_model->size();
    m_body = new QGraphicsRectItem(-size.width()/2, -size.height()/2,
                                   size.width(), size.height(), this);
    PCBTheme* theme = ThemeManager::theme();
    m_body->setBrush(Qt::NoBrush);
    m_body->setPen(QPen(theme ? theme->componentOutline() : QColor(220, 220, 220), 0.15));
}

void ComponentItem::createLabel() {
    if (m_label) delete m_label;
    QString labelText = (m_model && !m_model->name().isEmpty()) ? m_model->name() : m_model->componentType();
    m_label = new QGraphicsSimpleTextItem(labelText, this);
    
    PCBTheme* theme = ThemeManager::theme();
    m_label->setBrush(QBrush(theme ? theme->componentOutline() : QColor(220, 220, 220)));
    m_label->setPen(Qt::NoPen);
    
    qreal targetHeight = 1.5;
    QRectF br = m_label->boundingRect();
    if (br.height() > 0) {
        m_label->setScale(targetHeight / br.height());
    }
    
    qreal s = m_label->scale();
    m_label->setPos(-br.width() * s / 2.0, -br.height() * s / 2.0);
}

void ComponentItem::createPads() {
    // Clear existing UI items
    QList<QGraphicsItem*> children = childItems();
    for (QGraphicsItem* child : children) {
        if (dynamic_cast<PadItem*>(child)) delete child;
    }
    for (auto* item : m_footprintItems) delete item;
    m_footprintItems.clear();

    QString type = m_model->componentType();
    
    // Check if we need to populate model from library
    bool needsLibraryPopulate = m_model->pads().isEmpty() && FootprintLibraryManager::instance().hasFootprint(type);

    if (needsLibraryPopulate) {
        FootprintDefinition def = FootprintLibraryManager::instance().findFootprint(type);
        for (const auto& prim : def.primitives()) {
            if (prim.type == FootprintPrimitive::Pad) {
                PadModel* pm = new PadModel();
                pm->setPos(QPointF(prim.data["x"].toDouble(), prim.data["y"].toDouble()));
                pm->setSize(QSizeF(prim.data["width"].toDouble(), prim.data["height"].toDouble()));
                pm->setShape(prim.data["shape"].toString());
                pm->setDrillSize(prim.data["drill_size"].toDouble());
                pm->setRotation(prim.data["rotation"].toDouble());
                pm->setLayer(m_model->layer());
                pm->setNetName(""); // Default
                pm->setNumber(prim.data["number"].toString());
                pm->setCustomPrimitives(prim.data["custom_primitives"].toArray());
                m_model->addPad(pm);
            }
        }
        m_model->setSize(def.boundingRect().size());
    }

    // Now create UI wrappers for all PadModels in the model
    for (auto* pm : m_model->pads()) {
        PadItem* pad = new PadItem(pm, this);
        pad->setZValue(1.0);
    }

    // Handle silk primitives (View only for now)
    if (FootprintLibraryManager::instance().hasFootprint(type)) {
        FootprintDefinition def = FootprintLibraryManager::instance().findFootprint(type);
        if (m_body) m_body->hide();
        if (m_label) m_label->hide();
        
        PCBTheme* theme = ThemeManager::theme();
        for (const auto& prim : def.primitives()) {
            if (prim.type == FootprintPrimitive::Pad) continue; // Already handled
            
            QGraphicsItem* item = nullptr;
            QPen primitivePen(footprintLayerColor(prim.layer, theme), 0.15);
            primitivePen.setCapStyle(Qt::RoundCap);
            primitivePen.setJoinStyle(Qt::RoundJoin);
            if (prim.type == FootprintPrimitive::Line) {
                item = new QGraphicsLineItem(prim.data["x1"].toDouble(), prim.data["y1"].toDouble(),
                                             prim.data["x2"].toDouble(), prim.data["y2"].toDouble(), this);
                static_cast<QGraphicsLineItem*>(item)->setPen(primitivePen);
            } else if (prim.type == FootprintPrimitive::Rect) {
                auto* rItem = new QGraphicsRectItem(prim.data["x"].toDouble(), prim.data["y"].toDouble(),
                                             prim.data["width"].toDouble(), prim.data["height"].toDouble(), this);
                rItem->setPen(primitivePen);
                rItem->setBrush(Qt::NoBrush);
                item = rItem;
            } else if (prim.type == FootprintPrimitive::Circle) {
                double r = prim.data["radius"].toDouble();
                auto* eItem = new QGraphicsEllipseItem(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, this);
                eItem->setPen(primitivePen);
                eItem->setBrush(Qt::NoBrush);
                item = eItem;
            } else if (prim.type == FootprintPrimitive::Arc) {
                double r = prim.data["radius"].toDouble();
                double startAngle = prim.data["startAngle"].toDouble();
                double spanAngle = prim.data["spanAngle"].toDouble();
                QPainterPath path;
                path.arcMoveTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle);
                path.arcTo(prim.data["cx"].toDouble()-r, prim.data["cy"].toDouble()-r, r*2, r*2, startAngle, spanAngle);
                auto* pItem = new QGraphicsPathItem(path, this);
                pItem->setPen(primitivePen);
                pItem->setBrush(Qt::NoBrush);
                item = pItem;
            } else if (prim.type == FootprintPrimitive::Polygon) {
                QJsonArray points = prim.data["points"].toArray();
                QPolygonF poly;
                for (const QJsonValue& p : points) {
                    QJsonObject pt = p.toObject();
                    poly << QPointF(pt["x"].toDouble(), pt["y"].toDouble());
                }
                auto* pgItem = new QGraphicsPolygonItem(poly, this);
                pgItem->setPen(primitivePen);
                pgItem->setBrush(Qt::NoBrush);
                item = pgItem;
            }
            
            if (item) {
                item->setZValue(0.1);
                item->setData(kFootprintPrimitiveLayerKey, static_cast<int>(prim.layer));
                m_footprintItems.append(item);
            }
        }
    } else {
        // Fallback fallback: hide body for single-pad footprints (e.g. Mounting Holes, Test Points)
        if (m_body) {
            if (m_model->pads().size() <= 1 || m_model->componentType().contains("MountingHole", Qt::CaseInsensitive)) {
                m_body->hide();
            } else {
                m_body->show();
                updateBody();
            }
        }
        if (m_label) {
            if (m_model->componentType().contains("MountingHole", Qt::CaseInsensitive)) {
                m_label->hide();
            } else {
                m_label->show();
            }
        }
    }
}

void ComponentItem::updateBody() {
    if (m_body) {
        QSizeF size = m_model->size();
        m_body->setRect(-size.width()/2, -size.height()/2,
                        size.width(), size.height());
    }
}

void ComponentItem::updatePads() {
    createPads();
}

QJsonObject ComponentItem::toJson() const {
    QJsonObject json = m_model->toJson();
    json["type"] = itemTypeName();
    writeBaseMetadataToJson(json);
    return json;
}

bool ComponentItem::fromJson(const QJsonObject& json) {
    if (json["type"].toString() != itemTypeName()) return false;

    prepareGeometryChange();
    PCBItem::fromJson(json);
    m_model->fromJson(json);
    setId(m_model->id());
    setName(m_model->name());
    setLayer(m_model->layer());
    setPos(m_model->pos());
    setRotation(m_model->rotation());

    createPads(); // Regenerate UI wrappers from model
    update();
    return true;
}

PCBItem* ComponentItem::clone() const {
    ComponentModel* newModel = m_model->clone();
    QUuid newId = QUuid::createUuid();
    newModel->setId(newId);

    ComponentItem* newItem = new ComponentItem(newModel, parentItem());
    newItem->m_ownsModel = true;
    newItem->setId(newId);
    newItem->setName(name());
    newItem->setLayer(layer());
    copyBaseMetadataTo(newItem);
    return newItem;
}
