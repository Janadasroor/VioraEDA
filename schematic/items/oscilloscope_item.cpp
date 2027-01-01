/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "oscilloscope_item.h"
#include "net_manager.h"
#include "theme_manager.h"
#include <QPainter>
#include <QPainterPath>
#include <QLinearGradient>
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <cmath>

static const QColor s_defaultColors[8] = {
    QColor("#facc15"), QColor("#22d3ee"), QColor("#e879f9"), QColor("#34d399"),
    QColor("#fb923c"), QColor("#a78bfa"), QColor("#f472b6"), QColor("#38bdf8")
};

OscilloscopeItem::OscilloscopeItem(QPointF pos, QGraphicsItem *parent) : SchematicItem(parent) {
    setExcludeFromPcb(true); // Instruments are excluded from PCB by default
    setPos(pos);
    setFlags(QGraphicsItem::ItemIsSelectable | QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemSendsGeometryChanges);
    setReference("OSC1");
    setValue("Oscilloscope");
}

void OscilloscopeItem::setConfig(const Config& cfg) {
    prepareGeometryChange();
    m_config = cfg;
    if (m_config.channelCount < 1) m_config.channelCount = 1;
    if (m_config.channelCount > 8) m_config.channelCount = 8;
    if (m_config.channels.size() < m_config.channelCount) {
        int oldSize = m_config.channels.size();
        m_config.channels.resize(m_config.channelCount);
        for (int i = oldSize; i < m_config.channelCount; ++i) {
            m_config.channels[i].enabled = true;
            m_config.channels[i].scale = 1.0;
            m_config.channels[i].offset = 0.0;
            m_config.channels[i].color = s_defaultColors[i % 8];
            m_config.channels[i].floatingGround = false;
        }
    }
    Q_EMIT configChanged();
    update();
}

void OscilloscopeItem::setChannelCount(int count) {
    count = std::clamp(count, 1, 8);
    if (m_config.channelCount == count) return;
    m_config.channelCount = count;
    setConfig(m_config);
}

QRectF OscilloscopeItem::boundingRect() const {
    int count = m_config.channelCount;
    qreal height = 75 + count * 22 + 25;
    return QRectF(-65, -75, 130, height);
}

void OscilloscopeItem::paint(QPainter *painter, const QStyleOptionGraphicsItem*, QWidget*) {
    painter->setRenderHint(QPainter::Antialiasing, true);

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEngineering = theme && theme->type() == PCBTheme::Engineering;

    const QColor chassisTop    = isLight ? QColor("#ffffff") : (isEngineering ? QColor("#0d1e36") : QColor("#1d222e"));
    const QColor chassisBottom = isLight ? QColor("#f1f5f9") : (isEngineering ? QColor("#081426") : QColor("#141821"));
    const QColor chassisBorder = isLight ? QColor("#94a3b8") : (isEngineering ? QColor("#1e4976") : QColor("#334155"));
    const QColor headerBg      = isLight ? QColor("#e2e8f0") : (isEngineering ? QColor("#112847") : QColor("#232938"));
    const QColor headerText    = isLight ? QColor("#0f172a") : (isEngineering ? QColor("#e0f2fe") : QColor("#e2e8f0"));
    const QColor mutedText     = isLight ? QColor("#475569") : (isEngineering ? QColor("#7dd3fc") : QColor("#94a3b8"));
    const QColor shadowColor   = isLight ? QColor(15, 23, 42, 32) : QColor(0, 0, 0, 90);
    const QColor screenBg      = isEngineering ? QColor("#040b16") : QColor("#080c14");
    const QColor screenBorder  = isLight ? QColor("#64748b") : (isEngineering ? QColor("#1e3a5f") : QColor("#283244"));
    const QColor gridLine      = isEngineering ? QColor(56, 189, 248, 32) : QColor(148, 163, 184, 28);
    const QColor gridCenter    = isEngineering ? QColor(56, 189, 248, 62) : QColor(148, 163, 184, 56);
    const QColor dividerCol    = isLight ? QColor("#cbd5e1") : (isEngineering ? QColor("#163559") : QColor("#283142"));
    const QColor negLeadCol    = isLight ? QColor("#64748b") : QColor("#94a3b8");
    const QColor accent("#06b6d4");

    const int count = m_config.channelCount;
    const qreal bodyHeight = 70 + count * 22 + 15;
    const QRectF body(-48, -73, 96, bodyHeight - 4);
    const bool selected = isSelected();

    // 1. Differential pin leads (CH+ left, CH- right)
    for (int i = 0; i < count; ++i) {
        const qreal y = 10.0 + i * 22.0;
        const QColor chColor = (i < m_config.channels.size()) ? m_config.channels[i].color : s_defaultColors[i % 8];

        painter->setPen(QPen(chColor, 1.75, Qt::SolidLine, Qt::RoundCap));
        painter->drawLine(QPointF(-58, y), QPointF(body.left(), y));
        painter->setPen(Qt::NoPen);
        painter->setBrush(chColor);
        painter->drawEllipse(QPointF(-58, y), 2.1, 2.1);

        painter->setPen(QPen(negLeadCol, 1.5, Qt::SolidLine, Qt::RoundCap));
        painter->drawLine(QPointF(body.right(), y), QPointF(58, y));
        painter->setPen(Qt::NoPen);
        painter->setBrush(negLeadCol);
        painter->drawEllipse(QPointF(58, y), 1.9, 1.9);
    }

    // 2. Shadow & selection halo
    painter->setPen(Qt::NoPen);
    painter->setBrush(shadowColor);
    painter->drawRoundedRect(body.translated(0, 1.5), 6.0, 6.0);

    if (selected) {
        QColor halo = accent;
        halo.setAlpha(65);
        painter->setPen(QPen(halo, 3.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(body.adjusted(-1.5, -1.5, 1.5, 1.5), 7.5, 7.5);
    }

    // 3. Chassis body
    QPainterPath bodyPath;
    bodyPath.addRoundedRect(body, 6.0, 6.0);
    QLinearGradient grad(body.topLeft(), body.bottomLeft());
    grad.setColorAt(0.0, chassisTop);
    grad.setColorAt(1.0, chassisBottom);
    painter->fillPath(bodyPath, grad);

    // 4. Clipped Header Band
    painter->save();
    painter->setClipPath(bodyPath);
    const qreal headerH = 18.0;
    painter->fillRect(QRectF(body.left(), body.top(), body.width(), headerH), headerBg);
    painter->fillRect(QRectF(body.left(), body.top(), body.width(), 2.5), accent);
    painter->setPen(QPen(dividerCol, 0.8));
    painter->drawLine(QPointF(body.left(), body.top() + headerH), QPointF(body.right(), body.top() + headerH));

    painter->setPen(Qt::NoPen);
    painter->setBrush(accent);
    painter->drawEllipse(QPointF(body.left() + 8.0, body.top() + 10.5), 2.0, 2.0);

    painter->setPen(headerText);
    QFont titleFont(QStringLiteral("Inter"));
    titleFont.setBold(true);
    titleFont.setPointSizeF(6.0);
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
    painter->setFont(titleFont);
    painter->drawText(QRectF(body.left() + 13.0, body.top() + 2.5, body.width() - 16.0, headerH - 2.5),
                      Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("OSCILLOSCOPE"));
    painter->restore();

    // Chassis outline
    painter->setPen(QPen(selected ? accent : chassisBorder, selected ? 1.5 : 1.15));
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(bodyPath);

    // 5. Recessed OLED Graticule Screen with Dual-Channel Preview Traces
    const QRectF screenRect(-40, -50, 80, 44);
    QPainterPath screenPath;
    screenPath.addRoundedRect(screenRect, 4.0, 4.0);
    painter->fillPath(screenPath, screenBg);

    painter->save();
    painter->setClipPath(screenPath);
    painter->setPen(QPen(gridLine, 0.6));
    for (int gx = 1; gx < 8; ++gx) {
        const qreal x = screenRect.left() + screenRect.width() * gx / 8.0;
        painter->drawLine(QPointF(x, screenRect.top()), QPointF(x, screenRect.bottom()));
    }
    for (int gy = 1; gy < 4; ++gy) {
        const qreal y = screenRect.top() + screenRect.height() * gy / 4.0;
        painter->drawLine(QPointF(screenRect.left(), y), QPointF(screenRect.right(), y));
    }
    painter->setPen(QPen(gridCenter, 0.8));
    painter->drawLine(QPointF(screenRect.left(), screenRect.center().y()), QPointF(screenRect.right(), screenRect.center().y()));
    painter->drawLine(QPointF(screenRect.center().x(), screenRect.top()), QPointF(screenRect.center().x(), screenRect.bottom()));

    // Preview CH1 sine
    QPainterPath ch1Path;
    const qreal cy1 = screenRect.top() + screenRect.height() * 0.34;
    const qreal amp1 = screenRect.height() * 0.20;
    for (int i = 0; i <= 40; ++i) {
        const qreal t = static_cast<qreal>(i) / 40.0;
        const qreal x = screenRect.left() + 3.0 + t * (screenRect.width() - 6.0);
        const qreal y = cy1 - std::sin(t * 4.0 * M_PI) * amp1;
        if (i == 0) ch1Path.moveTo(x, y); else ch1Path.lineTo(x, y);
    }
    const QColor c1 = (!m_config.channels.isEmpty()) ? m_config.channels[0].color : s_defaultColors[0];
    painter->setPen(QPen(c1, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawPath(ch1Path);

    // Preview CH2 PWM
    if (count >= 2) {
        QPainterPath ch2Path;
        const qreal yHi = screenRect.top() + screenRect.height() * 0.62;
        const qreal yLo = screenRect.top() + screenRect.height() * 0.84;
        const qreal x0 = screenRect.left() + 3.0;
        const qreal w = screenRect.width() - 6.0;
        ch2Path.moveTo(x0, yLo);
        for (int c = 0; c < 2; ++c) {
            const qreal seg = w / 2.0;
            const qreal sx = x0 + c * seg;
            ch2Path.lineTo(sx + seg * 0.15, yLo);
            ch2Path.lineTo(sx + seg * 0.15, yHi);
            ch2Path.lineTo(sx + seg * 0.60, yHi);
            ch2Path.lineTo(sx + seg * 0.60, yLo);
            ch2Path.lineTo(sx + seg, yLo);
        }
        const QColor c2 = (m_config.channels.size() > 1) ? m_config.channels[1].color : s_defaultColors[1];
        painter->setPen(QPen(c2, 1.1, Qt::SolidLine, Qt::RoundCap, Qt::MiterJoin));
        painter->drawPath(ch2Path);
    }
    painter->restore();

    painter->setPen(QPen(screenBorder, 1.0));
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(screenPath);

    // Micro status row (OSC1 | 4CH·DIFF)
    QFont microFont(QStringLiteral("Monospace"));
    microFont.setPointSizeF(5.2);
    painter->setFont(microFont);
    painter->setPen(mutedText);
    painter->drawText(QRectF(-40, -5, 40, 10), Qt::AlignLeft | Qt::AlignVCenter, reference());
    painter->drawText(QRectF(0, -5, 40, 10), Qt::AlignRight | Qt::AlignVCenter, QString("%1CH·DIFF").arg(count));

    // 6. Channel Rows (BNC + label on left, - ref label on right)
    QFont chFont(QStringLiteral("Inter"));
    chFont.setBold(true);
    chFont.setPointSizeF(6.0);

    for (int i = 0; i < count; ++i) {
        const qreal y = 10.0 + i * 22.0;
        const QColor chColor = (i < m_config.channels.size()) ? m_config.channels[i].color : s_defaultColors[i % 8];

        // Miniature BNC ring for CH+
        const QPointF bnc(-39.0, y);
        painter->setPen(QPen(negLeadCol, 0.9));
        painter->setBrush(screenBg);
        painter->drawEllipse(bnc, 3.8, 3.8);
        painter->setPen(QPen(chColor, 1.1));
        painter->setBrush(Qt::NoBrush);
        painter->drawEllipse(bnc, 2.2, 2.2);

        painter->setFont(chFont);
        painter->setPen(isLight ? headerText : chColor);
        painter->drawText(QRectF(-33, y - 6, 32, 12), Qt::AlignLeft | Qt::AlignVCenter, QString("CH%1+").arg(i + 1));

        painter->setPen(mutedText);
        painter->drawText(QRectF(4, y - 6, 38, 12), Qt::AlignRight | Qt::AlignVCenter, QString("CH%1−").arg(i + 1));
    }

    drawConnectionPointHighlights(painter);
}

QList<QPointF> OscilloscopeItem::connectionPoints() const {
    QList<QPointF> pts;
    int count = m_config.channelCount;
    // Left side: Positive Pins
    for (int i = 0; i < count; ++i) {
        pts.append(QPointF(-58, 10 + i * 22));
    }
    // Right side: Negative/Floating Ground Pins
    for (int i = 0; i < count; ++i) {
        pts.append(QPointF(58, 10 + i * 22));
    }
    return pts;
}

QJsonObject OscilloscopeItem::toJson() const {
    QJsonObject j;
    j["type"] = itemTypeName();
    j["id"] = id().toString();
    j["x"] = pos().x();
    j["y"] = pos().y();
    j["reference"] = reference();
    j["channelCount"] = m_config.channelCount;
    
    QJsonArray chs;
    for (int i = 0; i < m_config.channels.size(); ++i) {
        QJsonObject c;
        c["enabled"] = m_config.channels[i].enabled;
        c["scale"] = m_config.channels[i].scale;
        c["offset"] = m_config.channels[i].offset;
        c["color"] = m_config.channels[i].color.name();
        c["floatingGround"] = m_config.channels[i].floatingGround;
        chs.append(c);
    }
    j["channels"] = chs;
    j["timebase"] = m_config.timebase;
    j["triggerSource"] = m_config.triggerSource;
    j["triggerLevel"] = m_config.triggerLevel;
    
    return j;
}

bool OscilloscopeItem::fromJson(const QJsonObject& j) {
    const QString type = j["type"].toString();
    if (type != itemTypeName() && type != "Oscilloscope" && type != "Oscilloscope Instrument") {
        return false;
    }
    
    setId(QUuid::fromString(j["id"].toString()));
    setPos(j["x"].toDouble(), j["y"].toDouble());
    setReference(j["reference"].toString());

    if (j.contains("channelCount")) {
        m_config.channelCount = std::clamp(j["channelCount"].toInt(), 1, 8);
    } else {
        m_config.channelCount = 4;
    }
    
    m_config.channels.resize(m_config.channelCount);
    if (j.contains("channels")) {
        QJsonArray chs = j["channels"].toArray();
        for (int i = 0; i < m_config.channelCount && i < chs.size(); ++i) {
            QJsonObject c = chs[i].toObject();
            m_config.channels[i].enabled = c.value("enabled").toBool(true);
            m_config.channels[i].scale = c.value("scale").toDouble(1.0);
            m_config.channels[i].offset = c.value("offset").toDouble(0.0);
            if (c.contains("color")) m_config.channels[i].color = QColor(c["color"].toString());
            m_config.channels[i].floatingGround = c.value("floatingGround").toBool(false);
        }
    }
    
    if (j.contains("timebase")) m_config.timebase = j["timebase"].toDouble(1e-3);
    if (j.contains("triggerSource")) m_config.triggerSource = j["triggerSource"].toString("CH1");
    if (j.contains("triggerLevel")) m_config.triggerLevel = j["triggerLevel"].toDouble(0.0);
    
    prepareGeometryChange();
    update();
    return true;
}

SchematicItem* OscilloscopeItem::clone() const {
    auto* osc = new OscilloscopeItem(pos());
    osc->setConfig(m_config);
    return osc;
}

QString OscilloscopeItem::channelNet(int chIdx) const {
    if (chIdx < 0 || chIdx >= m_config.channelCount) return QString();
    return QString("Node_%1_%2_P").arg(reference()).arg(chIdx + 1);
}

QString OscilloscopeItem::channelNegNet(int chIdx) const {
    if (chIdx < 0 || chIdx >= m_config.channelCount) return QString();
    return QString("Node_%1_%2_N").arg(reference()).arg(chIdx + 1);
}

void OscilloscopeItem::configChanged() {}
