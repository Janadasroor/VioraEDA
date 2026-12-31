/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_engine.h"
#include <QMap>
#include <QPair>
#include <QSet>
#include <QLineF>

namespace Flux {
namespace Analysis {

namespace {
QString pinNumberKey(const Model::SymbolPrimitive& prim) {
    const QJsonValue numVal = prim.data.value("number");
    if (numVal.isString() && !numVal.toString().trimmed().isEmpty()) {
        return numVal.toString().trimmed();
    }
    const QString alt = prim.data.value("num").toString().trimmed();
    if (!alt.isEmpty()) return alt;
    return QString::number(numVal.toInt());
}
} // namespace

QList<SymbolViolation> SymbolEngine::checkSymbol(const Model::SymbolDefinition& symbol) {
    QList<SymbolViolation> violations;
    checkMetadata(symbol, violations);
    checkConnectivity(symbol, violations);
    checkPhysicalRules(symbol, violations);
    checkUnitConsistency(symbol, violations);
    return violations;
}

void SymbolEngine::checkMetadata(const Model::SymbolDefinition& symbol, QList<SymbolViolation>& violations) {
    if (symbol.referencePrefix().isEmpty()) {
        violations.append({SymbolViolation::Warning, "Reference prefix is empty (e.g. 'U', 'R').", -1});
    }
    if (symbol.name().isEmpty()) {
        violations.append({SymbolViolation::Error, "Symbol name is empty.", -1});
    }

    if (symbol.effectivePrimitives().isEmpty()) {
        violations.append({SymbolViolation::Critical, "Symbol contains no primitives.", -1});
    }
}

void SymbolEngine::checkConnectivity(const Model::SymbolDefinition& symbol, QList<SymbolViolation>& violations) {
    const QList<Model::SymbolPrimitive> prims = symbol.effectivePrimitives();

    struct PinEntry {
        QPointF pos;
        int index;
        int unit;
        int bodyStyle;
    };

    QMap<QPair<int, int>, QSet<QString>> seenPinNumbers;
    QList<PinEntry> pinEntries;

    for (int i = 0; i < prims.size(); ++i) {
        const auto& prim = prims[i];
        if (prim.type != Model::SymbolPrimitive::Pin) continue;

        const QString num = pinNumberKey(prim);
        const QString name = prim.data.value("name").toString();
        const QString type = prim.data.value("electricalType").toString("Passive");
        const QPointF pos(prim.data.value("x").toDouble(), prim.data.value("y").toDouble());
        const int unit = prim.unit();
        const int bodyStyle = prim.bodyStyle();
        const QPair<int, int> scopeKey{unit, bodyStyle};

        if (type != "Power" && type != "Power Input" && type != "Power Output") {
            if (seenPinNumbers[scopeKey].contains(num)) {
                violations.append({SymbolViolation::Error,
                    QString("Duplicate Pin Number '%1' detected in unit %2.").arg(num).arg(unit), i, pos});
            }
        }
        seenPinNumbers[scopeKey].insert(num);

        if (name.trimmed().isEmpty()) {
            violations.append({SymbolViolation::Warning, QString("Pin %1 has no name.").arg(num), i, pos});
        }

        for (const PinEntry& other : pinEntries) {
            const bool sameUnit = (unit == 0 || other.unit == 0 || unit == other.unit);
            const bool sameStyle = (bodyStyle == 0 || other.bodyStyle == 0 || bodyStyle == other.bodyStyle);
            if (sameUnit && sameStyle && QLineF(pos, other.pos).length() < 0.1) {
                violations.append({SymbolViolation::Error,
                    QString("Pin %1 overlaps another pin at (%2, %3)")
                        .arg(num)
                        .arg(QString::number(pos.x()))
                        .arg(QString::number(pos.y())), i, pos});
            }
        }
        pinEntries.append({pos, i, unit, bodyStyle});
    }
}

void SymbolEngine::checkPhysicalRules(const Model::SymbolDefinition& symbol, QList<SymbolViolation>& violations) {
    QRectF bounds = symbol.boundingRect();
    if (bounds.width() > 1000 || bounds.height() > 1000) {
        violations.append({SymbolViolation::Warning, "Symbol dimensions are extremely large (>1000 units). Check scaling.", -1});
    }
}

void SymbolEngine::checkUnitConsistency(const Model::SymbolDefinition& symbol, QList<SymbolViolation>& violations) {
    if (symbol.unitCount() <= 1) return;

    const QList<Model::SymbolPrimitive> prims = symbol.effectivePrimitives();
    QMap<QString, QString> unitPinTypes;

    for (int i = 0; i < prims.size(); ++i) {
        const auto& prim = prims[i];
        if (prim.type == Model::SymbolPrimitive::Pin) {
            const QString num = pinNumberKey(prim);
            const QString type = prim.data.value("electricalType").toString("Passive");

            if (unitPinTypes.contains(num) && unitPinTypes[num] != type) {
                violations.append({SymbolViolation::Error,
                    QString("Pin %1 has inconsistent electrical types across units (%2 vs %3)")
                        .arg(num, type, unitPinTypes[num]), i});
            }
            unitPinTypes[num] = type;
        }
    }
}

} // namespace Analysis
} // namespace Flux
