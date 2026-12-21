/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

// Internal helpers shared between simulation_panel.cpp and simulation_panel_plot.cpp.

#include "simulation_panel.h"
#include "../../../simulator/core/sim_value_parser.h"
#include "../../../simulator/core/sim_math.h"
#include "si_formatter.h"

#include <QColor>
#include <QListWidget>
#include <QPointF>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>

namespace {
struct SimBuildResult {
    bool ok = false;
    QString error;
    SimNetlist netlist;
    QStringList diagnostics;
    QString netlistText;
};

struct WaveformStats {
    double average = 0.0;
    double rms = 0.0;
    double minimum = 0.0;
    double maximum = 0.0;
    bool valid = false;
};
}

namespace {
QVector<QColor> transientNetPalette() {
    return {
        QColor("#38bdf8"),
        QColor("#f59e0b"),
        QColor("#ef4444"),
        QColor("#22c55e"),
        QColor("#a855f7"),
        QColor("#f97316"),
        QColor("#14b8a6"),
        QColor("#eab308"),
        QColor("#ec4899"),
        QColor("#6366f1"),
        QColor("#84cc16"),
        QColor("#06b6d4")
    };
}

// Note: trace colors come from WaveformViewer::stableSignalColor, the single
// source of truth also used for viewer list items and traces.

QString canonicalWaveformNetName(const QString& rawName) {
    const QString trimmed = rawName.trimmed();
    if (trimmed.startsWith("V(", Qt::CaseInsensitive) && trimmed.endsWith(')')) {
        return trimmed.mid(2, trimmed.size() - 3).trimmed();
    }
    return trimmed;
}

QStringList waveformNetAliases(const QString& netName) {
    const QString trimmed = netName.trimmed();
    if (trimmed.isEmpty()) return {};

    QStringList aliases{trimmed};
    
    // Add alias mappings for Current and Power
    if (trimmed.startsWith("I(", Qt::CaseInsensitive) && trimmed.endsWith(")")) {
        QString comp = trimmed.mid(2, trimmed.size() - 3).trimmed();
        aliases << QString("@%1[i]").arg(comp) << QString("@%1[I]").arg(comp);
        aliases << QString("%1#branch").arg(comp) << QString("%1#BRANCH").arg(comp);
        
        // Handle transistor terminals (C, B, E, D, G, S) with both parentheses and colons
        aliases << QString("I(%1(C))").arg(comp) << QString("I(%1(B))").arg(comp) << QString("I(%1(E))").arg(comp);
        aliases << QString("I(%1(D))").arg(comp) << QString("I(%1(G))").arg(comp) << QString("I(%1(S))").arg(comp);
        aliases << QString("I(%1:C)").arg(comp) << QString("I(%1:B)").arg(comp) << QString("I(%1:E)").arg(comp);
        aliases << QString("I(%1:D)").arg(comp) << QString("I(%1:G)").arg(comp) << QString("I(%1:S)").arg(comp);
        
        aliases << QString("@%1[ic]").arg(comp) << QString("@%1[ib]").arg(comp) << QString("@%1[ie]").arg(comp);
        aliases << QString("@%1[id]").arg(comp) << QString("@%1[ig]").arg(comp) << QString("@%1[is]").arg(comp);

        // Handle nested internal probes like I(V(MN1))
        aliases << QString("I(V(%1))").arg(comp);
        
        // Match base name if user probes "V1" but simulator returns "I(V1)"
        aliases << comp;
    } else if (trimmed.startsWith("P(", Qt::CaseInsensitive) && trimmed.endsWith(")")) {
        QString comp = trimmed.mid(2, trimmed.size() - 3).trimmed();
        aliases << QString("@%1[p]").arg(comp) << QString("@%1[P]").arg(comp);
    } else {
        aliases << QString("V(%1)").arg(trimmed);
        
        // Check V(net) <-> net equivalence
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

const SimWaveform* findWaveByNetAliases(const std::vector<SimWaveform>& waveforms, const QString& netName) {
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

WaveformStats computeWaveformStats(const SimWaveform& wave, SimAnalysisType mode) {
    WaveformStats stats;
    if (wave.yData.empty()) return stats;

    stats.minimum = wave.yData.front();
    stats.maximum = wave.yData.front();
    double sum = 0.0;
    double energy = 0.0;

    if (mode == SimAnalysisType::AC || mode == SimAnalysisType::SParameter) {
        // For AC: average = magnitude at final frequency, rms = phase (if available)
        stats.average = wave.yData.back();
        stats.rms = wave.yPhase.empty() ? 0.0 : std::abs(wave.yPhase.back());
        for (double v : wave.yData) {
            stats.minimum = std::min(stats.minimum, v);
            stats.maximum = std::max(stats.maximum, v);
        }
    } else if (mode == SimAnalysisType::DC) {
        // For DC Sweep: average = value at final point, rms = N/A
        stats.average = wave.yData.back();
        for (double v : wave.yData) {
            stats.minimum = std::min(stats.minimum, v);
            stats.maximum = std::max(stats.maximum, v);
        }
    } else {
        // Transient/RealTime: time-domain avg and rms
        for (double value : wave.yData) {
            sum += value;
            energy += value * value;
            stats.minimum = std::min(stats.minimum, value);
            stats.maximum = std::max(stats.maximum, value);
        }
        const double count = static_cast<double>(wave.yData.size());
        stats.average = sum / count;
        stats.rms = std::sqrt(energy / count);
    }
    stats.valid = true;
    return stats;
}

QString axisLabelFromSchema(const std::string& axisName) {
    if (axisName == "time_s") return "Time (s)";
    if (axisName == "frequency_hz") return "Frequency (Hz)";
    if (axisName == "run") return "Run Number";
    if (axisName == "component") return "Component";
    if (axisName == "sweep_point") return "Sweep Point";
    if (axisName == "magnitude") return "Magnitude";
    if (axisName == "sensitivity") return "Sensitivity";
    if (axisName == "index") return "Index";
    if (axisName == "value") return "Value";
    return QString::fromStdString(axisName);
}

QVector<QPointF> makePoints(const std::vector<double>& x, const std::vector<double>& y) {
    const size_t n = std::min(x.size(), y.size());
    QVector<QPointF> points;
    points.reserve(static_cast<int>(n));
    for (size_t i = 0; i < n; ++i) {
        points.append(QPointF(x[i], y[i]));
    }
    return points;
}

QVector<QPointF> decimateMinMaxBuckets(const std::vector<double>& x, const std::vector<double>& y, int maxPoints) {
    const size_t n = std::min(x.size(), y.size());
    if (n == 0) return {};
    if (maxPoints < 8) maxPoints = 8;
    if (static_cast<int>(n) <= maxPoints) return makePoints(x, y);

    QVector<QPointF> out;
    out.reserve(maxPoints + 2);
    out.append(QPointF(x.front(), y.front()));

    const size_t interiorStart = 1;
    const size_t interiorEnd = n - 1;
    const size_t interiorCount = interiorEnd - interiorStart;
    const int buckets = std::max(1, maxPoints / 2 - 1);
    const double bucketSpan = static_cast<double>(interiorCount) / static_cast<double>(buckets);

    for (int b = 0; b < buckets; ++b) {
        const size_t begin = interiorStart + static_cast<size_t>(std::floor(b * bucketSpan));
        size_t end = interiorStart + static_cast<size_t>(std::floor((b + 1) * bucketSpan));
        if (b == buckets - 1 || end > interiorEnd) end = interiorEnd;
        if (begin >= end) continue;

        size_t minIdx = begin;
        size_t maxIdx = begin;
        for (size_t i = begin + 1; i < end; ++i) {
            if (y[i] < y[minIdx]) minIdx = i;
            if (y[i] > y[maxIdx]) maxIdx = i;
        }

        if (minIdx == maxIdx) {
            out.append(QPointF(x[minIdx], y[minIdx]));
        } else if (minIdx < maxIdx) {
            out.append(QPointF(x[minIdx], y[minIdx]));
            out.append(QPointF(x[maxIdx], y[maxIdx]));
        } else {
            out.append(QPointF(x[maxIdx], y[maxIdx]));
            out.append(QPointF(x[minIdx], y[minIdx]));
        }
    }

    out.append(QPointF(x.back(), y.back()));
    return out;
}

int sampleStride(size_t pointCount, int targetPoints) {
    if (targetPoints <= 0 || pointCount <= static_cast<size_t>(targetPoints)) return 1;
    return static_cast<int>(std::ceil(static_cast<double>(pointCount) / static_cast<double>(targetPoints)));
}

std::string measAnalysisToken(SimAnalysisType type) {
    switch (type) {
    case SimAnalysisType::Transient: return "tran";
    case SimAnalysisType::AC: return "ac";
    case SimAnalysisType::DC: return "dc";
    case SimAnalysisType::OP: return "op";
    case SimAnalysisType::Noise: return "noise";
    default: return "";
    }
}

QString inferredMeasurementUnit(const QString& name) {
    const QString lower = name.trimmed().toLower();
    if (lower.contains("db")) return "dB";
    if (lower.contains("freq") || lower == "bw" || lower.endsWith("_bw") || lower.contains("bandwidth")) return "Hz";
    if (lower.contains("time") || lower.contains("delay") || lower.contains("period") ||
        lower.contains("rise") || lower.contains("fall") || lower.contains("when") ||
        lower.contains("cross") || lower.contains("trig") || lower.contains("targ") ||
        lower.contains("width") || lower.contains("span")) {
        return "s";
    }
    return QString();
}

struct MeasurementDisplayEntry {
    QString fullName;
    QString baseName;
    QString stepLabel;
    double value = 0.0;
};

MeasurementDisplayEntry makeMeasurementDisplayEntry(const std::string& name, double value) {
    MeasurementDisplayEntry entry;
    entry.fullName = QString::fromStdString(name);
    entry.baseName = entry.fullName;
    entry.value = value;

    const int bracketPos = entry.fullName.lastIndexOf(" [");
    if (bracketPos > 0 && entry.fullName.endsWith(']')) {
        entry.baseName = entry.fullName.left(bracketPos).trimmed();
        entry.stepLabel = entry.fullName.mid(bracketPos + 2, entry.fullName.length() - bracketPos - 3).trimmed();
    }
    return entry;
}

QList<MeasurementDisplayEntry> buildMeasurementDisplayEntries(const std::map<std::string, double>& measurements) {
    QList<MeasurementDisplayEntry> entries;
    for (const auto& [name, value] : measurements) entries.append(makeMeasurementDisplayEntry(name, value));
    return entries;
}

QMap<QString, QList<MeasurementDisplayEntry>> groupSteppedMeasurementEntries(const std::map<std::string, double>& measurements) {
    QMap<QString, QList<MeasurementDisplayEntry>> grouped;
    for (const MeasurementDisplayEntry& entry : buildMeasurementDisplayEntries(measurements)) {
        if (entry.stepLabel.isEmpty()) continue;
        grouped[entry.baseName].append(entry);
    }
    return grouped;
}

bool hasPlottableSteppedMeasurements(const std::map<std::string, double>& measurements) {
    const auto grouped = groupSteppedMeasurementEntries(measurements);
    for (auto it = grouped.cbegin(); it != grouped.cend(); ++it) {
        if (it.value().size() >= 2) return true;
    }
    return false;
}

bool parseSweepCoordinate(const QString& stepLabel, double& outX, QString& outAxisLabel) {
    const QString trimmed = stepLabel.trimmed();
    if (trimmed.isEmpty()) return false;

    const QStringList parts = trimmed.split(',', Qt::SkipEmptyParts);
    const QString firstPart = parts.isEmpty() ? trimmed : parts.first().trimmed();
    const int eqPos = firstPart.indexOf('=');
    const QString key = (eqPos > 0) ? firstPart.left(eqPos).trimmed() : QString();
    const QString valueText = (eqPos >= 0) ? firstPart.mid(eqPos + 1).trimmed() : firstPart;

    double parsed = 0.0;
    if (!SimValueParser::parseSpiceNumber(valueText, parsed)) return false;
    outX = parsed;
    outAxisLabel = key.isEmpty() ? QString("Sweep Value") : key;
    return true;
}

QList<QPair<QString, double>> parseSweepAssignments(const QString& stepLabel) {
    QList<QPair<QString, double>> assignments;
    const QStringList parts = stepLabel.split(',', Qt::SkipEmptyParts);
    for (const QString& rawPart : parts) {
        const QString part = rawPart.trimmed();
        if (part.isEmpty()) continue;
        const int eqPos = part.indexOf('=');
        const QString key = (eqPos > 0) ? part.left(eqPos).trimmed() : QString();
        const QString valueText = (eqPos >= 0) ? part.mid(eqPos + 1).trimmed() : part;
        double parsed = 0.0;
        if (!SimValueParser::parseSpiceNumber(valueText, parsed)) continue;
        assignments.append({key.isEmpty() ? QString("Sweep Value") : key, parsed});
    }
    return assignments;
}

struct SweepAxisSelection {
    bool valid = false;
    QString axisLabel = "Sweep Point";
    QMap<QString, double> valuesByStepLabel;
};

SweepAxisSelection chooseSweepAxis(const QList<MeasurementDisplayEntry>& entries) {
    struct CandidateData {
        QMap<QString, double> valuesByStepLabel;
        QSet<QString> distinctStepLabels;
        QSet<QString> distinctValues;
        bool conflict = false;
    };

    QMap<QString, CandidateData> candidates;
    for (const MeasurementDisplayEntry& entry : entries) {
        if (entry.stepLabel.isEmpty()) continue;
        for (const auto& assignment : parseSweepAssignments(entry.stepLabel)) {
            CandidateData& data = candidates[assignment.first];
            data.distinctStepLabels.insert(entry.stepLabel);
            data.distinctValues.insert(QString::number(assignment.second, 'g', 12));
            if (data.valuesByStepLabel.contains(entry.stepLabel) &&
                !qFuzzyCompare(data.valuesByStepLabel.value(entry.stepLabel) + 1.0, assignment.second + 1.0)) {
                data.conflict = true;
            } else {
                data.valuesByStepLabel[entry.stepLabel] = assignment.second;
            }
        }
    }

    QString bestKey;
    int bestCoverage = -1;
    int bestDistinct = -1;
    for (auto it = candidates.cbegin(); it != candidates.cend(); ++it) {
        if (it.value().conflict) continue;
        const int coverage = it.value().distinctStepLabels.size();
        const int distinct = it.value().distinctValues.size();
        if (coverage < 2 || distinct < 2) continue;
        if (coverage > bestCoverage || (coverage == bestCoverage && distinct > bestDistinct)) {
            bestKey = it.key();
            bestCoverage = coverage;
            bestDistinct = distinct;
        }
    }

    SweepAxisSelection selection;
    if (bestKey.isEmpty()) return selection;
    selection.valid = true;
    selection.axisLabel = bestKey;
    selection.valuesByStepLabel = candidates.value(bestKey).valuesByStepLabel;
    return selection;
}

QStringList availableSweepAxes(const QList<MeasurementDisplayEntry>& entries) {
    QStringList axes;
    for (const MeasurementDisplayEntry& entry : entries) {
        for (const auto& assignment : parseSweepAssignments(entry.stepLabel)) {
            if (!axes.contains(assignment.first)) axes.append(assignment.first);
        }
    }
    return axes;
}

QMap<QString, double> sweepAxisValues(const QList<MeasurementDisplayEntry>& entries, const QString& axisName) {
    QMap<QString, double> values;
    for (const MeasurementDisplayEntry& entry : entries) {
        for (const auto& assignment : parseSweepAssignments(entry.stepLabel)) {
            if (assignment.first.compare(axisName, Qt::CaseInsensitive) == 0) {
                values[entry.stepLabel] = assignment.second;
                break;
            }
        }
    }
    return values;
}

QString formatMeasuredNumber(const QString& name, double value) {
    const QString unit = inferredMeasurementUnit(name);
    if (!unit.isEmpty()) return SiFormatter::format(value, unit);
    return QString::number(value, 'g', 12);
}

QString formatMeasuredNumber(const SimResults& results, const QString& fullName, const QString& baseName, double value) {
    const auto it = results.measurementMetadata.find(fullName.toStdString());
    if (it != results.measurementMetadata.end() && !it->second.displayUnit.empty()) {
        return SiFormatter::format(value, QString::fromStdString(it->second.displayUnit));
    }
    return formatMeasuredNumber(baseName, value);
}

QString measurementYAxisTitle(const SimResults& results, const QString& fullName) {
    const auto it = results.measurementMetadata.find(fullName.toStdString());
    if (it == results.measurementMetadata.end()) return "Measurement Value";
    const QString label = QString::fromStdString(it->second.quantityLabel);
    const QString unit = QString::fromStdString(it->second.displayUnit);
    if (label.isEmpty() && unit.isEmpty()) return "Measurement Value";
    if (unit.isEmpty()) return label;
    if (label.isEmpty()) return QString("Measurement Value (%1)").arg(unit);
    return QString("%1 (%2)").arg(label, unit);
}

void appendMeasurementLogBlock(QTextEdit* logOutput, const SimResults& results) {
    const auto& measurements = results.measurements;
    if (!logOutput || measurements.empty()) return;
    logOutput->append("\n--- Measurements (.meas/.mean) ---");
    for (const MeasurementDisplayEntry& entry : buildMeasurementDisplayEntries(measurements)) {
        if (entry.stepLabel.isEmpty()) {
            logOutput->append(QString("%1 = %2")
                .arg(entry.baseName, formatMeasuredNumber(results, entry.fullName, entry.baseName, entry.value)));
        } else {
            logOutput->append(QString("%1 [%2] = %3")
                .arg(entry.baseName, entry.stepLabel, formatMeasuredNumber(results, entry.fullName, entry.baseName, entry.value)));
        }
    }
}
}

namespace {
bool isSignalInSet(const QSet<QString>& set, const QString& signalName) {
    if (set.contains(signalName)) return true;
    for (const QString& s : set) {
        if (s.compare(signalName, Qt::CaseInsensitive) == 0) return true;
    }
    return false;
}

QString findMatchingSignalName(const QSet<QString>& set, const QString& signalName) {
    if (set.contains(signalName)) return signalName;
    for (const QString& s : set) {
        if (s.compare(signalName, Qt::CaseInsensitive) == 0) return s;
    }
    return QString();
}

bool signalMatches(const QString& itemText, const QString& signalName) {
    const QStringList aliases = waveformNetAliases(signalName);
    
    // Check against all possible aliases of the requested signal
    for (const QString& alias : aliases) {
        if (itemText.compare(alias, Qt::CaseInsensitive) == 0) {
            return true;
        }
    }

    // Check for step param suffix: "V(out) [R1=1k]" matches "V(out)"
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

QString resolveLiveSignalName(const QListWidget* signalList, const QString& signalName) {
    if (!signalList || signalName.isEmpty()) return signalName;

    const QString lowerSignal = signalName.toLower();

    // Pass 1: Exact or simple alias match
    for (int i = 0; i < signalList->count(); ++i) {
        const QListWidgetItem* item = signalList->item(i);
        if (!item) continue;
        const QString itemText = item->text();
        if (signalMatches(itemText, signalName) || itemText.toLower() == lowerSignal) {
            return itemText;
        }
    }

    // Pass 2: Handle suffixed engine names (e.g. "net1 [step=1]")
    int bracketIdx = signalName.indexOf(" [");
    if (bracketIdx > 0) {
        QString baseName = signalName.left(bracketIdx).trimmed();
        const QString lowerBase = baseName.toLower();
        for (int i = 0; i < signalList->count(); ++i) {
            const QListWidgetItem* item = signalList->item(i);
            if (!item) continue;
            const QString itemText = item->text();
            if (signalMatches(itemText, baseName) || itemText.toLower() == lowerBase) {
                return itemText;
            }
        }
    }

    return signalName;
}

bool isEffectivelyEmptyResults(const SimResults& results) {
    return results.waveforms.empty()
        && results.nodeVoltages.empty()
        && results.branchCurrents.empty()
        && results.sensitivities.empty()
        && results.measurements.empty()
        && results.measurementMetadata.empty()
        && results.sParameterResults.empty()
        && results.diagnostics.empty()
        && results.fixSuggestions.empty();
}
} // namespace
