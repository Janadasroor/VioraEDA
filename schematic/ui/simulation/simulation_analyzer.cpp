/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "simulation_analyzer.h"
#include "../../items/schematic_item.h"
#include "../../analysis/net_manager.h"

#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QSet>
#include <QLineF>
#include <QPointF>
#include <QDebug>
#include <algorithm>
#include <cmath>

QString SimulationAnalyzer::canonicalWaveformNetName(const QString& rawName) {
    const QString trimmed = rawName.trimmed();
    if (trimmed.startsWith("V(", Qt::CaseInsensitive) && trimmed.endsWith(')')) {
        return trimmed.mid(2, trimmed.size() - 3).trimmed();
    }
    return trimmed;
}

QStringList SimulationAnalyzer::waveformNetAliases(const QString& netName) {
    const QString trimmed = netName.trimmed();
    if (trimmed.isEmpty()) return {};

    QStringList aliases{trimmed};
    
    if (trimmed.startsWith("I(", Qt::CaseInsensitive) && trimmed.endsWith(")")) {
        QString comp = trimmed.mid(2, trimmed.size() - 3).trimmed();
        aliases << QString("@%1[i]").arg(comp) << QString("@%1[I]").arg(comp);
        aliases << QString("%1#branch").arg(comp) << QString("%1#BRANCH").arg(comp);
        
        aliases << QString("I(%1(C))").arg(comp) << QString("I(%1(B))").arg(comp) << QString("I(%1(E))").arg(comp);
        aliases << QString("I(%1(D))").arg(comp) << QString("I(%1(G))").arg(comp) << QString("I(%1(S))").arg(comp);
        aliases << QString("I(%1:C)").arg(comp) << QString("I(%1:B)").arg(comp) << QString("I(%1:E)").arg(comp);
        aliases << QString("I(%1:D)").arg(comp) << QString("I(%1:G)").arg(comp) << QString("I(%1:S)").arg(comp);
        
        aliases << QString("@%1[ic]").arg(comp) << QString("@%1[ib]").arg(comp) << QString("@%1[ie]").arg(comp);
        aliases << QString("@%1[id]").arg(comp) << QString("@%1[ig]").arg(comp) << QString("@%1[is]").arg(comp);

        aliases << QString("I(V(%1))").arg(comp);
        aliases << comp;
    } else if (trimmed.startsWith("P(", Qt::CaseInsensitive) && trimmed.endsWith(")")) {
        QString comp = trimmed.mid(2, trimmed.size() - 3).trimmed();
        aliases << QString("@%1[p]").arg(comp) << QString("@%1[P]").arg(comp);
    } else {
        aliases << QString("V(%1)").arg(trimmed);
        if (trimmed.startsWith("V(", Qt::CaseInsensitive) && trimmed.endsWith(")")) {
            aliases << trimmed.mid(2, trimmed.size() - 3).trimmed();
        }
    }

    const QString upper = trimmed.toUpper();
    if (upper == "GND" || trimmed == "0") {
        aliases << "0" << "GND" << "V(0)" << "V(GND)";
    }
    aliases.removeDuplicates();
    return aliases;
}

const SimWaveform* SimulationAnalyzer::findWaveByNetAliases(const std::vector<SimWaveform>& waveforms, const QString& netName) {
    const QStringList aliases = waveformNetAliases(netName);
    for (const auto& wave : waveforms) {
        const QString waveName = QString::fromStdString(wave.name).trimmed();
        const QString canonicalWaveName = canonicalWaveformNetName(waveName);
        for (const QString& alias : aliases) {
            if (waveName.compare(alias, Qt::CaseInsensitive) == 0 ||
                canonicalWaveName.compare(alias, Qt::CaseInsensitive) == 0) {
                return &wave;
            }
        }
    }
    return nullptr;
}

bool SimulationAnalyzer::signalMatches(const QString& itemText, const QString& signalName) {
    const QStringList aliases = waveformNetAliases(signalName);
    for (const QString& alias : aliases) {
        if (itemText.compare(alias, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    QString textNoSuffix = itemText;
    int bracketIdx = textNoSuffix.indexOf(" [");
    if (bracketIdx > 0) {
        textNoSuffix = textNoSuffix.left(bracketIdx).trimmed();
        for (const QString& alias : aliases) {
            if (textNoSuffix.compare(alias, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }
    return false;
}

QStringList SimulationAnalyzer::connectedNetsForItem(SchematicItem* item, QGraphicsScene* scene, NetManager* netManager, bool updateNets) {
    QStringList nets;
    if (!item || !netManager) return nets;
    if (updateNets && scene) netManager->updateNets(scene);

    QSet<QString> seen;
    const qreal pinTolerance = 2.0;

    const QList<QPointF> pins = item->connectionPoints();
    for (int i = 0; i < pins.size(); ++i) {
        const QPointF pinScene = item->mapToScene(pins[i]);
        QString net = netManager->findNetAtPoint(pinScene).trimmed();

        if (net.isEmpty()) {
            net = item->pinNet(i).trimmed();
        }
        if (net.isEmpty()) continue;

        const QList<NetConnection> conns = netManager->getConnections(net);
        bool pinBelongsToItem = false;
        for (const auto& conn : conns) {
            if (conn.item != item) continue;
            if (QLineF(conn.connectionPoint, pinScene).length() <= pinTolerance) {
                pinBelongsToItem = true;
                break;
            }
        }
        if (!pinBelongsToItem && !net.isEmpty()) {
            pinBelongsToItem = true;
        }

        if (!pinBelongsToItem) continue;

        const QString canonicalNet = net.toUpper();
        if (seen.contains(canonicalNet)) continue;
        seen.insert(canonicalNet);
        nets.append(net);
    }
    return nets;
}

namespace {

bool isGroundNetName(const QString& netName) {
    const QString u = netName.trimmed().toUpper();
    return u == "0" || u == "GND" || u == "V(0)" || u == "V(GND)";
}

double parseResistanceOhms(const QString& rawVal) {
    QString s = rawVal.trimmed();
    if (s.isEmpty()) return 0.0;
    s.remove(QChar(0x03A9)); // Ω
    s.remove("ohm", Qt::CaseInsensitive);
    s = s.trimmed();

    int idx = 0;
    while (idx < s.size() && (s[idx].isDigit() || s[idx] == '.' || s[idx] == '+' || s[idx] == '-' || s[idx] == 'e' || s[idx] == 'E')) {
        ++idx;
    }
    bool ok = false;
    const double base = s.left(idx).toDouble(&ok);
    if (!ok || base <= 0.0) return 0.0;

    const QString suffix = s.mid(idx).trimmed().toLower();
    double mult = 1.0;
    if (suffix.startsWith("meg")) mult = 1e6;
    else if (suffix.startsWith("k")) mult = 1e3;
    else if (suffix.startsWith("g")) mult = 1e9;
    else if (suffix.startsWith("t")) mult = 1e12;
    else if (suffix.startsWith("m")) mult = 1e-3;
    else if (suffix.startsWith("u") || suffix.startsWith(QChar(0x00B5)) || suffix.startsWith(QChar(0x03BC))) mult = 1e-6;
    else if (suffix.startsWith("n")) mult = 1e-9;
    else if (suffix.startsWith("p")) mult = 1e-12;
    else if (suffix.startsWith("f")) mult = 1e-15;
    return base * mult;
}

} // namespace

bool SimulationAnalyzer::buildDerivedPowerWaveform(
    const QString& signalName, 
    QVector<double>& time, 
    QVector<double>& values,
    QGraphicsScene* scene,
    NetManager* netManager,
    const std::vector<SimWaveform>& waveforms) 
{
    if (!signalName.startsWith("P(", Qt::CaseInsensitive) || !signalName.endsWith(")")) return false;

    // 1. Check if the simulator already emitted P(ref) or @ref[p] directly
    if (const SimWaveform* direct = findWaveByNetAliases(waveforms, signalName)) {
        const size_t n = std::min(direct->xData.size(), direct->yData.size());
        if (n > 0) {
            time.reserve(static_cast<int>(n));
            values.reserve(static_cast<int>(n));
            for (size_t i = 0; i < n; ++i) {
                time.append(direct->xData[i]);
                values.append(direct->yData[i]);
            }
            return true;
        }
    }

    if (!scene) { qWarning() << "buildDerivedPowerWaveform: no scene"; return false; }

    const QString ref = signalName.mid(2, signalName.length() - 3).trimmed();
    if (ref.isEmpty()) return false;

    SchematicItem* targetItem = nullptr;
    for (QGraphicsItem* gi : scene->items()) {
        auto* item = dynamic_cast<SchematicItem*>(gi);
        if (!item) continue;
        if (item->reference().compare(ref, Qt::CaseInsensitive) == 0) {
            targetItem = item;
            break;
        }
    }
    if (!targetItem) { qWarning() << "buildDerivedPowerWaveform: no item with ref" << ref; return false; }

    QStringList nets = connectedNetsForItem(targetItem, scene, netManager, false);
    if (nets.size() < 2 && netManager) {
        nets = connectedNetsForItem(targetItem, scene, netManager, true);
    }
    if (nets.size() < 2) { qWarning() << "buildDerivedPowerWaveform:" << ref << "has" << nets.size() << "nets, need >= 2"; return false; }

    const QString currentName = QString("I(%1)").arg(ref);
    const SimWaveform* currentWave = findWaveByNetAliases(waveforms, currentName);

    const bool posIsGnd = isGroundNetName(nets.value(0));
    const bool negIsGnd = isGroundNetName(nets.value(1));
    const SimWaveform* posWave = posIsGnd ? nullptr : findWaveByNetAliases(waveforms, nets.value(0));
    const SimWaveform* negWave = negIsGnd ? nullptr : findWaveByNetAliases(waveforms, nets.value(1));

    const bool posOk = posIsGnd || (posWave != nullptr);
    const bool negOk = negIsGnd || (negWave != nullptr);

    if (currentWave && posOk && negOk) {
        size_t count = std::min(currentWave->xData.size(), currentWave->yData.size());
        if (posWave) count = std::min(count, posWave->yData.size());
        if (negWave) count = std::min(count, negWave->yData.size());
        if (count == 0) return false;

        time.reserve(static_cast<int>(count));
        values.reserve(static_cast<int>(count));
        for (size_t i = 0; i < count; ++i) {
            const double vPos = posWave ? posWave->yData[i] : 0.0;
            const double vNeg = negWave ? negWave->yData[i] : 0.0;
            time.append(currentWave->xData[i]);
            values.append((vPos - vNeg) * currentWave->yData[i]);
        }
        return true;
    }

    // Fallback for resistors when no I(R) branch current vector was saved: P(R) = (Vpos - Vneg)^2 / R
    if (!currentWave && posOk && negOk && (posWave || negWave) && ref.startsWith('R', Qt::CaseInsensitive)) {
        const double rOhms = parseResistanceOhms(targetItem->value());
        if (rOhms > 0.0) {
            const SimWaveform* timeRef = posWave ? posWave : negWave;
            size_t count = std::min(timeRef->xData.size(), timeRef->yData.size());
            if (posWave) count = std::min(count, posWave->yData.size());
            if (negWave) count = std::min(count, negWave->yData.size());
            if (count > 0) {
                time.reserve(static_cast<int>(count));
                values.reserve(static_cast<int>(count));
                for (size_t i = 0; i < count; ++i) {
                    const double vPos = posWave ? posWave->yData[i] : 0.0;
                    const double vNeg = negWave ? negWave->yData[i] : 0.0;
                    const double dv = vPos - vNeg;
                    time.append(timeRef->xData[i]);
                    values.append((dv * dv) / rOhms);
                }
                return true;
            }
        }
    }

    qWarning() << "buildDerivedPowerWaveform:" << ref
               << "current=" << (currentWave ? "OK" : "MISSING")
               << "pos=" << (posOk ? (posIsGnd ? "GND" : "OK") : "MISSING") << "(" << nets.value(0) << ")"
               << "neg=" << (negOk ? (negIsGnd ? "GND" : "OK") : "MISSING") << "(" << nets.value(1) << ")";
    return false;
}

void SimulationAnalyzer::appendDerivedPowerWaveforms(SimResults& results, QGraphicsScene* scene, NetManager* netManager) {
    if (!scene || !netManager) return;
    netManager->updateNets(scene);

    QSet<QString> existing;
    for (const auto& w : results.waveforms) {
        existing.insert(QString::fromStdString(w.name).toUpper());
    }

    std::vector<SimWaveform> powerWaves;
    for (QGraphicsItem* gi : scene->items()) {
        auto* item = dynamic_cast<SchematicItem*>(gi);
        if (!item) continue;

        const QString ref = item->reference().trimmed();
        if (ref.isEmpty()) continue;

        const QStringList nets = connectedNetsForItem(item, scene, netManager, false);
        if (nets.size() < 2) continue;

        const bool posIsGnd = isGroundNetName(nets[0]);
        const bool negIsGnd = isGroundNetName(nets[1]);

        const QString baseCurrentName = QString("I(%1)").arg(ref);
        const QString basePowerName = QString("P(%1)").arg(ref);

        bool emittedAnyForItem = false;
        for (const auto& w : results.waveforms) {
            QString wName = QString::fromStdString(w.name);
            if (!signalMatches(wName, baseCurrentName)) continue;

            QString stepSuffix;
            int bracketIdx = wName.indexOf(" [");
            if (bracketIdx > 0) {
                stepSuffix = wName.mid(bracketIdx);
            }

            const QString powerName = basePowerName + stepSuffix;
            if (existing.contains(powerName.toUpper())) {
                emittedAnyForItem = true;
                continue;
            }

            const SimWaveform* posWave = nullptr;
            const SimWaveform* negWave = nullptr;

            for (const auto& vw : results.waveforms) {
                QString vwName = QString::fromStdString(vw.name);
                int vBracketIdx = vwName.indexOf(" [");
                QString vSuffix = (vBracketIdx > 0) ? vwName.mid(vBracketIdx) : "";
                if (vSuffix != stepSuffix) continue;

                if (!posIsGnd && !posWave && signalMatches(vwName, nets[0])) {
                    posWave = &vw;
                }
                if (!negIsGnd && !negWave && signalMatches(vwName, nets[1])) {
                    negWave = &vw;
                }
            }

            if ((!posWave && !posIsGnd) || (!negWave && !negIsGnd)) continue;

            size_t count = std::min(w.xData.size(), w.yData.size());
            if (posWave) count = std::min(count, posWave->yData.size());
            if (negWave) count = std::min(count, negWave->yData.size());
            if (count == 0) continue;

            SimWaveform pWave;
            pWave.name = powerName.toStdString();
            pWave.xData.reserve(count);
            pWave.yData.reserve(count);
            for (size_t i = 0; i < count; ++i) {
                const double vPos = posWave ? posWave->yData[i] : 0.0;
                const double vNeg = negWave ? negWave->yData[i] : 0.0;
                pWave.xData.push_back(w.xData[i]);
                pWave.yData.push_back((vPos - vNeg) * w.yData[i]);
            }
            existing.insert(powerName.toUpper());
            powerWaves.push_back(std::move(pWave));
            emittedAnyForItem = true;
        }

        // Resistor fallback: P(R) = (Vpos - Vneg)^2 / R when I(R) was not saved by SPICE
        if (!emittedAnyForItem && ref.startsWith('R', Qt::CaseInsensitive)) {
            const double rOhms = parseResistanceOhms(item->value());
            if (rOhms > 0.0 && !(posIsGnd && negIsGnd)) {
                const QString& anchorNet = posIsGnd ? nets[1] : nets[0];
                for (const auto& anchorW : results.waveforms) {
                    QString aName = QString::fromStdString(anchorW.name);
                    if (!signalMatches(aName, anchorNet)) continue;

                    int aBracketIdx = aName.indexOf(" [");
                    QString stepSuffix = (aBracketIdx > 0) ? aName.mid(aBracketIdx) : "";
                    const QString powerName = basePowerName + stepSuffix;
                    if (existing.contains(powerName.toUpper())) continue;

                    const SimWaveform* posWave = posIsGnd ? nullptr : &anchorW;
                    const SimWaveform* negWave = negIsGnd ? nullptr : (posIsGnd ? &anchorW : nullptr);

                    if (!posIsGnd && !negIsGnd) {
                        for (const auto& vw : results.waveforms) {
                            QString vwName = QString::fromStdString(vw.name);
                            int vBracketIdx = vwName.indexOf(" [");
                            QString vSuffix = (vBracketIdx > 0) ? vwName.mid(vBracketIdx) : "";
                            if (vSuffix == stepSuffix && signalMatches(vwName, nets[1])) {
                                negWave = &vw;
                                break;
                            }
                        }
                        if (!negWave) continue;
                    }

                    size_t count = std::min(anchorW.xData.size(), anchorW.yData.size());
                    if (posWave) count = std::min(count, posWave->yData.size());
                    if (negWave) count = std::min(count, negWave->yData.size());
                    if (count == 0) continue;

                    SimWaveform pWave;
                    pWave.name = powerName.toStdString();
                    pWave.xData.reserve(count);
                    pWave.yData.reserve(count);
                    for (size_t i = 0; i < count; ++i) {
                        const double vPos = posWave ? posWave->yData[i] : 0.0;
                        const double vNeg = negWave ? negWave->yData[i] : 0.0;
                        const double dv = vPos - vNeg;
                        pWave.xData.push_back(anchorW.xData[i]);
                        pWave.yData.push_back((dv * dv) / rOhms);
                    }
                    existing.insert(powerName.toUpper());
                    powerWaves.push_back(std::move(pWave));
                }
            }
        }
    }
    
    if (!powerWaves.empty()) {
        results.waveforms.insert(results.waveforms.end(), 
                                 std::make_move_iterator(powerWaves.begin()), 
                                 std::make_move_iterator(powerWaves.end()));
    }
}

void SimulationAnalyzer::appendEfficiencySummary(SimResults& results, QGraphicsScene* scene, NetManager* netManager) {
    if (!scene || !netManager || results.analysisType != SimAnalysisType::Transient) return;

    auto findWave = [&](const QString& name) -> const SimWaveform* {
        for (const auto& wave : results.waveforms) {
            if (QString::fromStdString(wave.name).compare(name, Qt::CaseInsensitive) == 0) {
                return &wave;
            }
        }
        return nullptr;
    };

    auto averageTail = [](const SimWaveform* wave) -> double {
        if (!wave || wave->yData.empty()) return 0.0;
        const size_t count = wave->yData.size();
        const size_t begin = (count > 10) ? (count * 9) / 10 : 0;
        double sum = 0.0;
        size_t used = 0;
        for (size_t i = begin; i < count; ++i) {
            sum += wave->yData[i];
            ++used;
        }
        return used ? (sum / static_cast<double>(used)) : 0.0;
    };

    QStringList voltageSources;
    QStringList loadRefs;
    for (QGraphicsItem* gi : scene->items()) {
        auto* item = dynamic_cast<SchematicItem*>(gi);
        if (!item) continue;
        const QString ref = item->reference().trimmed();
        if (ref.isEmpty()) continue;
        if (ref.startsWith('V', Qt::CaseInsensitive)) {
            if (findWave(QString("P(%1)").arg(ref))) voltageSources.append(ref);
        } else if (ref.compare("RLOAD", Qt::CaseInsensitive) == 0 ||
                   ref.startsWith('I', Qt::CaseInsensitive)) {
            if (findWave(QString("P(%1)").arg(ref))) loadRefs.append(ref);
        }
    }

    if (voltageSources.size() != 1 || loadRefs.size() != 1) return;

    const QString inputRef = voltageSources.first();
    const QString outputRef = loadRefs.first();
    const SimWaveform* inputWave = findWave(QString("P(%1)").arg(inputRef));
    const SimWaveform* outputWave = findWave(QString("P(%1)").arg(outputRef));
    if (!inputWave || !outputWave) return;

    const double inputAvgRaw = averageTail(inputWave);
    const double outputAvgRaw = averageTail(outputWave);
    const double inputPower = std::abs(inputAvgRaw);
    const double outputPower = std::abs(outputAvgRaw);
    if (inputPower <= 0.0 || outputPower <= 0.0) return;

    const double efficiencyPct = (outputPower / inputPower) * 100.0;
    results.measurements["eff_input_power_w"] = inputPower;
    results.measurements["eff_output_power_w"] = outputPower;
    results.measurements["efficiency_pct"] = efficiencyPct;

    results.measurementMetadata["eff_input_power_w"] = {"Input Power", "W"};
    results.measurementMetadata["eff_output_power_w"] = {"Output Power", "W"};
    results.measurementMetadata["efficiency_pct"] = {"Efficiency", "%"};
    results.diagnostics.push_back(
        QString("Efficiency summary: input=%1 W, output=%2 W, eta=%3 % using %4 as source and %5 as load.")
            .arg(inputPower, 0, 'g', 6)
            .arg(outputPower, 0, 'g', 6)
            .arg(efficiencyPct, 0, 'g', 5)
            .arg(inputRef)
            .arg(outputRef)
            .toStdString()
    );
}
