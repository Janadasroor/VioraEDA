/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "instrument_probe_item.h"
#include "theme_manager.h"
#include <QPainter>
#include <QPainterPath>
#include <QLinearGradient>
#include <QJsonObject>
#include <QRegularExpression>
#include <cmath>

namespace {

struct InstrumentPalette {
    QColor chassisTop;
    QColor chassisBottom;
    QColor chassisBorder;
    QColor headerBg;
    QColor headerText;
    QColor mutedText;
    QColor shadow;
    QColor screenBg;
    QColor screenBorder;
    QColor gridLine;
    QColor gridCenter;
    QColor pinLead;
    QColor bncOuter;
    QColor divider;
};

InstrumentPalette resolvePalette() {
    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const bool isEngineering = theme && theme->type() == PCBTheme::Engineering;

    if (isLight) {
        return {
            QColor("#ffffff"),          // chassisTop
            QColor("#f1f5f9"),          // chassisBottom
            QColor("#94a3b8"),          // chassisBorder
            QColor("#e2e8f0"),          // headerBg
            QColor("#0f172a"),          // headerText
            QColor("#475569"),          // mutedText
            QColor(15, 23, 42, 34),     // shadow
            QColor("#0f172a"),          // screenBg (recessed OLED)
            QColor("#64748b"),          // screenBorder
            QColor(148, 163, 184, 34),  // gridLine
            QColor(148, 163, 184, 65),  // gridCenter
            QColor("#475569"),          // pinLead
            QColor("#64748b"),          // bncOuter
            QColor("#cbd5e1")           // divider
        };
    }

    if (isEngineering) {
        return {
            QColor("#0d1e36"),          // chassisTop
            QColor("#081426"),          // chassisBottom
            QColor("#1e4976"),          // chassisBorder
            QColor("#112847"),          // headerBg
            QColor("#e0f2fe"),          // headerText
            QColor("#7dd3fc"),          // mutedText
            QColor(0, 0, 0, 95),        // shadow
            QColor("#040b16"),          // screenBg
            QColor("#1e3a5f"),          // screenBorder
            QColor(56, 189, 248, 32),   // gridLine
            QColor(56, 189, 248, 62),   // gridCenter
            QColor("#64748b"),          // pinLead
            QColor("#475569"),          // bncOuter
            QColor("#163559")           // divider
        };
    }

    // Default Dark Studio
    return {
        QColor("#1d222e"),              // chassisTop
        QColor("#141821"),              // chassisBottom
        QColor("#334155"),              // chassisBorder
        QColor("#232938"),              // headerBg
        QColor("#e2e8f0"),              // headerText
        QColor("#94a3b8"),              // mutedText
        QColor(0, 0, 0, 90),            // shadow
        QColor("#0a0e16"),              // screenBg
        QColor("#283244"),              // screenBorder
        QColor(148, 163, 184, 28),      // gridLine
        QColor(148, 163, 184, 56),      // gridCenter
        QColor("#94a3b8"),              // pinLead
        QColor("#64748b"),              // bncOuter
        QColor("#283142")               // divider
    };
}

QColor accentForKind(InstrumentProbeItem::Kind kind) {
    switch (kind) {
        case InstrumentProbeItem::Kind::Voltmeter:        return QColor("#ef4444");
        case InstrumentProbeItem::Kind::Ammeter:          return QColor("#f59e0b");
        case InstrumentProbeItem::Kind::Wattmeter:        return QColor("#a855f7");
        case InstrumentProbeItem::Kind::FrequencyCounter: return QColor("#3b82f6");
        case InstrumentProbeItem::Kind::LogicProbe:       return QColor("#10b981");
        case InstrumentProbeItem::Kind::Oscilloscope:     return QColor("#06b6d4");
    }
    return QColor("#38bdf8");
}

QColor readoutColorForKind(InstrumentProbeItem::Kind kind) {
    switch (kind) {
        case InstrumentProbeItem::Kind::Voltmeter:        return QColor("#f87171");
        case InstrumentProbeItem::Kind::Ammeter:          return QColor("#fbbf24");
        case InstrumentProbeItem::Kind::Wattmeter:        return QColor("#c084fc");
        case InstrumentProbeItem::Kind::FrequencyCounter: return QColor("#60a5fa");
        case InstrumentProbeItem::Kind::LogicProbe:       return QColor("#34d399");
        case InstrumentProbeItem::Kind::Oscilloscope:     return QColor("#22d3ee");
    }
    return QColor("#38bdf8");
}

QString defaultUnitForKind(InstrumentProbeItem::Kind kind) {
    switch (kind) {
        case InstrumentProbeItem::Kind::Voltmeter:        return QStringLiteral("V");
        case InstrumentProbeItem::Kind::Ammeter:          return QStringLiteral("A");
        case InstrumentProbeItem::Kind::Wattmeter:        return QStringLiteral("W");
        case InstrumentProbeItem::Kind::FrequencyCounter: return QStringLiteral("Hz");
        case InstrumentProbeItem::Kind::LogicProbe:       return QStringLiteral("LOG");
        case InstrumentProbeItem::Kind::Oscilloscope:     return QStringLiteral("V");
    }
    return QString();
}

void splitValueAndUnit(const QString& raw, const QString& fallbackUnit, QString& numOut, QString& unitOut) {
    const QString trimmed = raw.trimmed();
    if (trimmed.isEmpty()) {
        numOut = QStringLiteral("0.00");
        unitOut = fallbackUnit;
        return;
    }

    static const QRegularExpression re(QStringLiteral("^([+-]?\\d+(?:\\.\\d+)?)\\s*([a-zA-ZµΩ%]*)$"));
    const QRegularExpressionMatch m = re.match(trimmed);
    if (m.hasMatch()) {
        numOut = m.captured(1);
        unitOut = m.captured(2).isEmpty() ? fallbackUnit : m.captured(2);
    } else {
        numOut = trimmed;
        unitOut = QString();
    }
}

} // namespace

InstrumentProbeItem::InstrumentProbeItem(Kind kind, QPointF pos, QGraphicsItem* parent)
    : SchematicItem(parent)
    , m_kind(kind) {
    setExcludeFromPcb(true);
    setPos(pos);
    setFlags(QGraphicsItem::ItemIsSelectable | QGraphicsItem::ItemIsMovable | QGraphicsItem::ItemSendsGeometryChanges);
    
    switch (m_kind) {
        case Kind::Voltmeter: setReference("V_MET1"); setValue("0.00 V"); break;
        case Kind::Ammeter: setReference("A_MET1"); setValue("0.00 A"); break;
        case Kind::Wattmeter: setReference("W_MET1"); setValue("0.00 W"); break;
        case Kind::Oscilloscope: setReference("OSC1"); break;
        default: setReference("P1"); break;
    }
}

QString InstrumentProbeItem::itemTypeName() const {
    switch (m_kind) {
        case Kind::Voltmeter: return "Voltmeter (DC)";
        case Kind::Ammeter: return "Ammeter (DC)";
        case Kind::Wattmeter: return "Wattmeter";
        case Kind::Oscilloscope: return "Oscilloscope Instrument";
        default: return "InstrumentProbe";
    }
}

QRectF InstrumentProbeItem::boundingRect() const {
    if (m_kind == Kind::Oscilloscope) {
        return QRectF(-60, -75, 105, 175);
    }
    // Standard 2-terminal instrument
    return QRectF(-60, -30, 120, 80);
}

QList<QPointF> InstrumentProbeItem::connectionPoints() const {
    if (m_kind == Kind::Oscilloscope) {
        return {
            QPointF(-50, 20), // CH1
            QPointF(-50, 40), // CH2
            QPointF(-50, 60), // CH3
            QPointF(-50, 80)  // CH4
        };
    }

    // Two-terminal instrument symbol.
    return {
        QPointF(-50, 20),  // pin 1
        QPointF(50, 20)    // pin 2
    };
}

void InstrumentProbeItem::paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) {
    painter->setRenderHint(QPainter::Antialiasing, true);

    const InstrumentPalette pal = resolvePalette();
    const QColor accent = accentForKind(m_kind);
    const QColor readoutColor = readoutColorForKind(m_kind);
    const bool selected = isSelected();

    const QRectF body = (m_kind == Kind::Oscilloscope)
        ? QRectF(-43, -73, 86, 171)
        : QRectF(-43, -28, 86, 76);

    // 1. Terminal leads (drawn beneath chassis so collars sit cleanly on the edge)
    const QPen leadPen(pal.pinLead, 1.75, Qt::SolidLine, Qt::RoundCap);
    painter->setPen(leadPen);
    if (m_kind == Kind::Oscilloscope) {
        static const QColor chColors[4] = {
            QColor("#f59e0b"), QColor("#38bdf8"), QColor("#a855f7"), QColor("#10b981")
        };
        for (int i = 0; i < 4; ++i) {
            const qreal py = 20.0 + i * 20.0;
            painter->setPen(leadPen);
            painter->drawLine(QPointF(-50, py), QPointF(body.left(), py));
            // Crisp pin tip
            painter->setPen(Qt::NoPen);
            painter->setBrush(chColors[i]);
            painter->drawEllipse(QPointF(-50, py), 2.1, 2.1);
        }
    } else {
        painter->drawLine(QPointF(-50, 20), QPointF(body.left(), 20));
        painter->drawLine(QPointF(body.right(), 20), QPointF(50, 20));
        // Polarized terminal pin tips
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor("#ef4444"));
        painter->drawEllipse(QPointF(-50, 20), 2.1, 2.1);
        painter->setBrush(QColor("#38bdf8"));
        painter->drawEllipse(QPointF(50, 20), 2.1, 2.1);
    }

    // 2. Subtle elevation shadow
    painter->setPen(Qt::NoPen);
    painter->setBrush(pal.shadow);
    painter->drawRoundedRect(body.translated(0, 1.5), 6.0, 6.0);

    // 3. Selection focus halo
    if (selected) {
        QColor halo = accent;
        halo.setAlpha(65);
        painter->setPen(QPen(halo, 3.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(body.adjusted(-1.5, -1.5, 1.5, 1.5), 7.5, 7.5);
    }

    // 4. Chassis body with subtle studio gradient
    QPainterPath bodyPath;
    bodyPath.addRoundedRect(body, 6.0, 6.0);

    QLinearGradient chassisGrad(body.topLeft(), body.bottomLeft());
    chassisGrad.setColorAt(0.0, pal.chassisTop);
    chassisGrad.setColorAt(1.0, pal.chassisBottom);
    painter->fillPath(bodyPath, chassisGrad);

    // 5. Clipped header band + semantic top accent stripe
    painter->save();
    painter->setClipPath(bodyPath);

    const qreal headerH = 18.0;
    const QRectF headerRect(body.left(), body.top(), body.width(), headerH);
    painter->fillRect(headerRect, pal.headerBg);
    painter->fillRect(QRectF(body.left(), body.top(), body.width(), 2.5), accent);
    painter->setPen(QPen(pal.divider, 0.8));
    painter->drawLine(QPointF(body.left(), body.top() + headerH), QPointF(body.right(), body.top() + headerH));

    // Status LED dot in header
    painter->setPen(Qt::NoPen);
    painter->setBrush(accent);
    painter->drawEllipse(QPointF(body.left() + 8.0, body.top() + 10.5), 2.0, 2.0);

    // Crisp non-overflowing title
    painter->setPen(pal.headerText);
    QFont titleFont(QStringLiteral("Inter"));
    titleFont.setBold(true);
    titleFont.setPointSizeF(m_kind == Kind::Oscilloscope ? 5.8 : 6.4);
    titleFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
    painter->setFont(titleFont);
    const QRectF titleTextRect(body.left() + 13.0, body.top() + 2.5, body.width() - 17.0, headerH - 2.5);
    painter->drawText(titleTextRect, Qt::AlignVCenter | Qt::AlignLeft, displayName().toUpper());

    painter->restore();

    // 6. Chassis outline
    painter->setPen(QPen(selected ? accent : pal.chassisBorder, selected ? 1.5 : 1.15));
    painter->setBrush(Qt::NoBrush);
    painter->drawPath(bodyPath);

    // 7. Interior instrument face
    if (m_kind == Kind::Oscilloscope) {
        // Recessed OLED/CRT waveform display
        const QRectF screenRect(-36, -49, 72, 52);
        QPainterPath screenPath;
        screenPath.addRoundedRect(screenRect, 4.0, 4.0);
        painter->fillPath(screenPath, pal.screenBg);

        painter->save();
        painter->setClipPath(screenPath);

        // Graticule grid (8x4 divisions)
        painter->setPen(QPen(pal.gridLine, 0.6));
        for (int gx = 1; gx < 8; ++gx) {
            const qreal x = screenRect.left() + screenRect.width() * gx / 8.0;
            painter->drawLine(QPointF(x, screenRect.top()), QPointF(x, screenRect.bottom()));
        }
        for (int gy = 1; gy < 4; ++gy) {
            const qreal y = screenRect.top() + screenRect.height() * gy / 4.0;
            painter->drawLine(QPointF(screenRect.left(), y), QPointF(screenRect.right(), y));
        }

        // Center axes
        painter->setPen(QPen(pal.gridCenter, 0.8));
        painter->drawLine(QPointF(screenRect.left(), screenRect.center().y()),
                          QPointF(screenRect.right(), screenRect.center().y()));
        painter->drawLine(QPointF(screenRect.center().x(), screenRect.top()),
                          QPointF(screenRect.center().x(), screenRect.bottom()));

        // CH1 preview trace: crisp amber sine wave
        QPainterPath ch1Path;
        const int steps = 48;
        const qreal cy1 = screenRect.top() + screenRect.height() * 0.34;
        const qreal amp1 = screenRect.height() * 0.20;
        for (int i = 0; i <= steps; ++i) {
            const qreal t = static_cast<qreal>(i) / steps;
            const qreal x = screenRect.left() + 3.0 + t * (screenRect.width() - 6.0);
            const qreal y = cy1 - std::sin(t * 4.0 * M_PI) * amp1;
            if (i == 0) ch1Path.moveTo(x, y);
            else ch1Path.lineTo(x, y);
        }
        painter->setPen(QPen(QColor("#f59e0b"), 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(ch1Path);

        // CH2 preview trace: crisp cyan square/PWM wave
        QPainterPath ch2Path;
        const qreal yHigh = screenRect.top() + screenRect.height() * 0.62;
        const qreal yLow  = screenRect.top() + screenRect.height() * 0.84;
        const qreal x0 = screenRect.left() + 3.0;
        const qreal w = screenRect.width() - 6.0;
        ch2Path.moveTo(x0, yLow);
        for (int c = 0; c < 2; ++c) {
            const qreal seg = w / 2.0;
            const qreal sx = x0 + c * seg;
            ch2Path.lineTo(sx + seg * 0.15, yLow);
            ch2Path.lineTo(sx + seg * 0.15, yHigh);
            ch2Path.lineTo(sx + seg * 0.60, yHigh);
            ch2Path.lineTo(sx + seg * 0.60, yLow);
            ch2Path.lineTo(sx + seg, yLow);
        }
        painter->setPen(QPen(QColor("#38bdf8"), 1.15, Qt::SolidLine, Qt::RoundCap, Qt::MiterJoin));
        painter->drawPath(ch2Path);

        painter->restore();

        // Screen bezel outline
        painter->setPen(QPen(pal.screenBorder, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(screenPath);

        // Micro status row below screen
        painter->setPen(pal.mutedText);
        QFont microFont(QStringLiteral("Monospace"));
        microFont.setPointSizeF(5.2);
        painter->setFont(microFont);
        painter->drawText(QRectF(-36, 4, 36, 10), Qt::AlignLeft | Qt::AlignVCenter, reference());
        painter->drawText(QRectF(0, 4, 36, 10), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("4CH·DC"));

        // Subtle divider above channel jacks
        painter->setPen(QPen(pal.divider, 0.7));
        painter->drawLine(QPointF(-36, 14), QPointF(36, 14));

        // 4 Color-coded BNC channel rows
        static const QColor chColors[4] = {
            QColor("#f59e0b"), QColor("#38bdf8"), QColor("#a855f7"), QColor("#10b981")
        };
        static const char* chLabels[4] = { "CH1", "CH2", "CH3", "CH4" };

        QFont chFont(QStringLiteral("Inter"));
        chFont.setBold(true);
        chFont.setPointSizeF(6.2);

        for (int i = 0; i < 4; ++i) {
            const qreal py = 20.0 + i * 20.0;
            const QPointF bncCenter(-32.0, py);

            // BNC outer metallic shell
            painter->setPen(QPen(pal.bncOuter, 1.0));
            painter->setBrush(pal.screenBg);
            painter->drawEllipse(bncCenter, 4.4, 4.4);

            // BNC colored channel ring
            painter->setPen(QPen(chColors[i], 1.2));
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(bncCenter, 2.7, 2.7);

            // BNC center contact
            painter->setPen(Qt::NoPen);
            painter->setBrush(chColors[i]);
            painter->drawEllipse(bncCenter, 1.0, 1.0);

            // Channel label
            painter->setFont(chFont);
            painter->setPen(pal.headerText);
            painter->drawText(QRectF(-24, py - 6, 32, 12), Qt::AlignLeft | Qt::AlignVCenter, QString::fromLatin1(chLabels[i]));

            // Colored active dot on right
            painter->setFont(microFont);
            painter->setPen(chColors[i]);
            painter->drawText(QRectF(8, py - 6, 28, 12), Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("1MΩ"));
        }
    } else {
        // 2-Terminal Digital Bench Meter
        const QRectF oledRect(-36, -6, 72, 34);
        QPainterPath oledPath;
        oledPath.addRoundedRect(oledRect, 4.0, 4.0);
        painter->fillPath(oledPath, pal.screenBg);

        // Subtle OLED frame
        painter->setPen(QPen(pal.screenBorder, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(oledPath);

        // Parse live value() into numeric readout + unit
        QString numStr;
        QString unitStr;
        splitValueAndUnit(value(), defaultUnitForKind(m_kind), numStr, unitStr);

        // Numeric readout
        QFont valFont(QStringLiteral("Monospace"));
        valFont.setBold(true);
        valFont.setPointSizeF(numStr.length() > 6 ? 7.8 : 9.2);
        painter->setFont(valFont);
        painter->setPen(readoutColor);

        if (unitStr.isEmpty()) {
            painter->drawText(oledRect.adjusted(3, 0, -3, 0), Qt::AlignCenter, numStr);
        } else {
            const QRectF numRect(oledRect.left() + 4, oledRect.top(), oledRect.width() - 22, oledRect.height());
            painter->drawText(numRect, Qt::AlignRight | Qt::AlignVCenter, numStr);

            QFont unitFont(QStringLiteral("Inter"));
            unitFont.setBold(true);
            unitFont.setPointSizeF(6.2);
            painter->setFont(unitFont);
            QColor unitCol = readoutColor;
            unitCol.setAlpha(200);
            painter->setPen(unitCol);
            const QRectF unitRect(oledRect.right() - 17, oledRect.top() + 3, 14, oledRect.height() - 3);
            painter->drawText(unitRect, Qt::AlignLeft | Qt::AlignVCenter, unitStr);
        }

        // Bottom strip: polarized '+' / '-' badges + centered reference designator
        QFont polFont(QStringLiteral("Inter"));
        polFont.setBold(true);
        polFont.setPointSizeF(7.2);
        painter->setFont(polFont);

        painter->setPen(QColor("#ef4444"));
        painter->drawText(QRectF(-37, 30, 12, 14), Qt::AlignCenter, QStringLiteral("+"));

        painter->setPen(QColor("#38bdf8"));
        painter->drawText(QRectF(25, 30, 12, 14), Qt::AlignCenter, QStringLiteral("−"));

        QFont refFont(QStringLiteral("Monospace"));
        refFont.setPointSizeF(5.5);
        painter->setFont(refFont);
        painter->setPen(pal.mutedText);
        painter->drawText(QRectF(-24, 30, 48, 14), Qt::AlignCenter, reference());
    }

    drawConnectionPointHighlights(painter);
}

QJsonObject InstrumentProbeItem::toJson() const {
    QJsonObject j;
    if (m_kind == Kind::Oscilloscope) j["type"] = "Oscilloscope Instrument";
    else if (m_kind == Kind::Voltmeter) j["type"] = "Voltmeter (DC)";
    else if (m_kind == Kind::Ammeter) j["type"] = "Ammeter (DC)";
    else if (m_kind == Kind::Wattmeter) j["type"] = "Wattmeter";
    else if (m_kind == Kind::FrequencyCounter) j["type"] = "Frequency Counter";
    else j["type"] = "Logic Probe";
    j["x"] = pos().x();
    j["y"] = pos().y();
    j["id"] = id().toString();
    j["reference"] = reference();
    return j;
}

bool InstrumentProbeItem::fromJson(const QJsonObject& json) {
    SchematicItem::fromJson(json);
    return true;
}

SchematicItem* InstrumentProbeItem::clone() const {
    auto* item = new InstrumentProbeItem(m_kind, pos(), parentItem());
    const QUuid freshId = item->id();
    item->fromJson(toJson());
    item->setId(freshId);
    return item;
}

QString InstrumentProbeItem::referencePrefix() const {
    switch (m_kind) {
        case Kind::Voltmeter: return "V_MET";
        case Kind::Ammeter: return "A_MET";
        case Kind::Wattmeter: return "W_MET";
        case Kind::Oscilloscope: return "OSC";
        default: return "P";
    }
}

QString InstrumentProbeItem::displayName() const {
    switch (m_kind) {
        case Kind::Voltmeter: return "Voltmeter";
        case Kind::Ammeter: return "Ammeter";
        case Kind::Wattmeter: return "Wattmeter";
        case Kind::FrequencyCounter: return "Frequency";
        case Kind::LogicProbe: return "Logic";
        case Kind::Oscilloscope: return "Oscilloscope";
    }
    return "Probe";
}
