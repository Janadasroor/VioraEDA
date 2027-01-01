/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "via_item.h"
#include "theme_manager.h"
#include "../layers/pcb_layer.h"
#include <QPainter>
#include <QStyleOptionGraphicsItem>
#include <QJsonObject>
#include <QDebug>
#include <algorithm>

using namespace Flux::Model;

namespace {
int copperLayerOrderIndex(int layerId) {
    if (layerId == PCBLayerManager::TopCopper) return 0;
    if (layerId == PCBLayerManager::BottomCopper) return 1000;
    if (layerId >= 101 && layerId <= 130) return layerId - 100; // 101->1 (In1.Cu)..130->30 (In30.Cu)
    return -1; // Non-copper layer
}
}

ViaItem::ViaItem(QPointF pos, double diameter, QGraphicsItem *parent)
    : PCBItem(parent)
    , m_model(new ViaModel())
    , m_ownsModel(true) {
    
    m_model->setPos(pos);
    m_model->setDiameter(diameter);
    m_model->setStartLayer(PCBLayerManager::TopCopper);
    m_model->setEndLayer(PCBLayerManager::BottomCopper);
    
    PCBTheme* theme = ThemeManager::theme();
    m_brush = QBrush(theme ? theme->viaFill() : QColor(200, 180, 100));
    m_pen = QPen(theme ? theme->viaStroke() : QColor(120, 100, 40), 2);
    m_pen.setCosmetic(true);
    setPos(pos);
    setCacheMode(QGraphicsItem::DeviceCoordinateCache);
}

ViaItem::ViaItem(ViaModel* model, QGraphicsItem *parent)
    : PCBItem(parent)
    , m_model(model)
    , m_ownsModel(false) {
    
    PCBTheme* theme = ThemeManager::theme();
    m_brush = QBrush(theme ? theme->viaFill() : QColor(200, 180, 100));
    m_pen = QPen(theme ? theme->viaStroke() : QColor(120, 100, 40), 2);
    m_pen.setCosmetic(true);
    setPos(model->pos());
    setLayer(model->startLayer());
    setId(model->id());
    setNetName(model->netName());
    setCacheMode(QGraphicsItem::DeviceCoordinateCache);
}

ViaItem::~ViaItem() {
    if (m_ownsModel) {
        delete m_model;
    }
}

void ViaItem::setDrillSize(double size) {
    if (m_model->drillSize() != size) {
        m_model->setDrillSize(size);
        update();
    }
}

void ViaItem::setDiameter(double diameter) {
    if (m_model->diameter() != diameter) {
        prepareGeometryChange();
        m_model->setDiameter(diameter);
        update();
    }
}

void ViaItem::setLayer(int layer) {
    if (m_layer != layer) {
        m_layer = layer;
        m_model->setStartLayer(layer);
        update();
    }
}

void ViaItem::setStartLayer(int l) {
    if (m_model->startLayer() == l) return;
    m_model->setStartLayer(l);
    if (layer() != l) {
        setLayer(l);
    }
    update();
}

void ViaItem::setEndLayer(int layer) {
    if (m_model->endLayer() == layer) return;
    m_model->setEndLayer(layer);
    update();
}

void ViaItem::setNetName(const QString& net) {
    PCBItem::setNetName(net);
    if (m_model) {
        m_model->setNetName(net);
    }
}

bool ViaItem::spansLayer(int layerId) const {
    const int a = copperLayerOrderIndex(m_model->startLayer());
    const int b = copperLayerOrderIndex(m_model->endLayer());
    const int x = copperLayerOrderIndex(layerId);
    if (a < 0 || b < 0 || x < 0) return false;
    const int lo = std::min(a, b);
    const int hi = std::max(a, b);
    return x >= lo && x <= hi;
}

QString ViaItem::viaType() const {
    if (m_model->isMicrovia()) return "Microvia";
    const bool touchesTop = spansLayer(PCBLayerManager::TopCopper);
    const bool touchesBottom = spansLayer(PCBLayerManager::BottomCopper);
    if (touchesTop && touchesBottom) return "Through";
    if (touchesTop || touchesBottom) return "Blind";
    return "Buried";
}

void ViaItem::setMicrovia(bool microvia) {
    if (m_model->isMicrovia() == microvia) return;
    m_model->setMicrovia(microvia);
    update();
}

QRectF ViaItem::boundingRect() const {
    double radius = m_model->diameter() / 2.0;
    double penWidth = m_pen.widthF();
    return QRectF(-radius - penWidth/2, -radius - penWidth/2,
                  m_model->diameter() + penWidth, m_model->diameter() + penWidth);
}

QPainterPath ViaItem::shape() const {
    QPainterPath path;
    double radius = m_model->diameter() / 2.0;
    path.addEllipse(-radius, -radius, m_model->diameter(), m_model->diameter());
    return path;
}

void ViaItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option, QWidget *widget) {
    Q_UNUSED(option)
    Q_UNUSED(widget)

    PCBTheme* theme = ThemeManager::theme();
    PCBLayerManager& layerMgr = PCBLayerManager::instance();
    const bool touchesActive = spansLayer(layerMgr.activeLayerId());
    const double effOpacity = (layerMgr.dimInactiveLayers() && !touchesActive)
        ? layerMgr.inactiveLayerOpacity()
        : 1.0;

    const double radius = m_model->diameter() / 2.0;
    const QRectF ellipseRect(-radius, -radius, m_model->diameter(), m_model->diameter());

    const bool isThrough = spansLayer(PCBLayerManager::TopCopper) && spansLayer(PCBLayerManager::BottomCopper);
    QColor strokeCol = theme ? theme->viaStroke() : QColor(130, 130, 140);
    strokeCol.setAlphaF(strokeCol.alphaF() * effOpacity);
    QPen ringPen(strokeCol, 1.2);
    ringPen.setCosmetic(true);

    if (isThrough && !m_model->isMicrovia()) {
        QColor fillCol = theme ? theme->viaFill() : QColor(160, 160, 170);
        fillCol.setAlphaF(fillCol.alphaF() * effOpacity);
        painter->setPen(ringPen);
        painter->setBrush(QBrush(fillCol));
        painter->drawEllipse(ellipseRect);
    } else {
        // Blind / buried / microvia: split annular ring showing startLayer (top half) & endLayer (bottom half)
        PCBLayer* lStart = layerMgr.layer(m_model->startLayer());
        PCBLayer* lEnd = layerMgr.layer(m_model->endLayer());
        QColor topHalf = lStart ? lStart->color() : (theme ? theme->viaFill() : QColor(160, 160, 170));
        QColor botHalf = lEnd ? lEnd->color() : (theme ? theme->viaFill() : QColor(160, 160, 170));
        topHalf.setAlphaF(topHalf.alphaF() * effOpacity);
        botHalf.setAlphaF(botHalf.alphaF() * effOpacity);

        painter->setPen(Qt::NoPen);
        painter->setBrush(QBrush(topHalf));
        painter->drawPie(ellipseRect, 0, 180 * 16);
        painter->setBrush(QBrush(botHalf));
        painter->drawPie(ellipseRect, 180 * 16, 180 * 16);

        painter->setPen(ringPen);
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(ellipseRect);
    }

    // Draw center drill bore matching PadItem (canvas cutout + drill rim)
    const double holeRadius = m_model->drillSize() / 2.0;
    const QRectF holeRect(-holeRadius, -holeRadius, m_model->drillSize(), m_model->drillSize());
    QColor boreCol = theme ? theme->canvasBackground() : QColor(10, 10, 12);
    QColor rimCol = theme ? theme->drillHoles() : QColor(120, 120, 130);
    rimCol.setAlphaF(rimCol.alphaF() * effOpacity);
    painter->setPen(QPen(rimCol, 0));
    painter->setBrush(QBrush(boreCol));
    painter->drawEllipse(holeRect);

    drawSelectionGlow(painter);
}

QJsonObject ViaItem::toJson() const {
    QJsonObject json = m_model->toJson();
    json["type"] = itemTypeName();
    json["name"] = name();
    json["layer"] = layer(); // Keep for compatibility
    writeBaseMetadataToJson(json);
    return json;
}

bool ViaItem::fromJson(const QJsonObject& json) {
    if (json["type"].toString() != itemTypeName()) {
        return false;
    }

    prepareGeometryChange();
    PCBItem::fromJson(json);
    m_model->fromJson(json);

    setId(m_model->id());
    setName(json["name"].toString());
    setLayer(m_model->startLayer());
    setPos(m_model->pos());

    update();
    return true;
}

PCBItem* ViaItem::clone() const {
    ViaModel* newModel = m_model->clone();
    QUuid newId = QUuid::createUuid();
    newModel->setId(newId);

    ViaItem* newItem = new ViaItem(newModel, parentItem());
    newItem->m_ownsModel = true;
    newItem->setId(newId);
    newItem->setName(name());
    newItem->setLayer(layer());
    copyBaseMetadataTo(newItem);
    newItem->m_brush = m_brush;
    newItem->m_pen = m_pen;
    return newItem;
}
