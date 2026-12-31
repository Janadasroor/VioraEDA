/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "simulation_panel.h"
#include "simulation_design_explorer_panel.h"
#include "simulation_panel_helpers.h"
#include "../../items/voltage_source_item.h"
#include "../../items/schematic_spice_directive_item.h"
#include "../../items/schematic_page_item.h"
#include "../../items/simulation_net_table_item.h"
#include "../../items/wire_item.h"
#include "../../../simulator/core/sim_value_parser.h"
#include "simulator/core/raw_data_parser.h"
#include "waveform_viewer.h"
#include "simulation_log_dialog.h"
#include "../../../simulator/bridge/sim_audio_engine.h"
#include "theme_manager.h"
#include "config_manager.h"
#include "simulation_manager.h"
#include "../../io/netlist_generator.h"
#include "../../items/schematic_item.h"
#include "../../analysis/spice_netlist_generator.h"
#include "../../io/schematic_file_io.h"
#include "../../analysis/sim_schematic_bridge.h"
#include "../../analysis/net_manager.h"
#include "../../editor/schematic_editor.h"
#include "../../dialogs/spice_step_dialog.h"
#include "../../dialogs/pre_simulation_validation_dialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QDebug>
#include <QDateTime>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QTemporaryFile>
#include <QTextStream>
#include <QTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QChart>
#include <QChartView>
#include <QLineSeries>
#include <QValueAxis>
#include <QLogValueAxis>
#include <QCategoryAxis>
#include <QListWidget>
#include <QSplitter>
#include <QGraphicsView>
#include <QCheckBox>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QToolBar>
#include <QTabWidget>
#include <QScrollArea>
#include <QFileDialog>
#include <QMenu>
#include <QColorDialog>
#include <QInputDialog>
#include <QApplication>
#include <QClipboard>
#include <QtConcurrent>
#include <QFutureWatcher>
#include <QShortcut>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QTableWidget>
#include <QSet>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include "../virtual_instruments.h"
#include "si_formatter.h"
#include "../../../simulator/core/sim_math.h"


void SimulationPanel::plotBuiltinResults(const SimResults& results) {
    m_liveNameCache.clear();
    m_schematicNets.clear();
    if (m_netManager) {
        const QStringList nets = m_netManager->netNames();
        for (const QString& n : nets) {
            m_schematicNets.insert(n);
            m_schematicNets.insert(n.toLower());
        }
    }

    const bool buildStandardChart = shouldBuildStandardChart();
    const bool buildSpectrumChart = shouldBuildSpectrumChart();
    const int currentAnalysisIndex = m_analysisType ? m_analysisType->currentIndex() : -1;
    // index 1 is Transient, 9 is Real-time
    const bool restoreRealTimeStream = (currentAnalysisIndex == 1 || currentAnalysisIndex == 9);
    const QList<WaveformViewer::SignalExport> previousWaveformSignals =
        m_waveformViewer ? m_waveformViewer->exportSignals() : QList<WaveformViewer::SignalExport>();
    int previousPaneCount = 0;
    int previousFocusedPaneIndex = -1;
    for (const auto& sig : previousWaveformSignals) {
        if (sig.paneIndex >= 0) {
            previousPaneCount = std::max(previousPaneCount, sig.paneIndex + 1);
        }
        if (previousFocusedPaneIndex < 0 && sig.selected) {
            previousFocusedPaneIndex = sig.paneIndex;
        }
    }
    const QString previousSelectedSignal = m_waveformViewer ? m_waveformViewer->currentSignalName() : QString();

    auto findPreviousSignalState = [&](const QString& waveName) -> const WaveformViewer::SignalExport* {
        auto matches = [&](const QString& lhs, const QString& rhs) {
            return lhs.compare(rhs, Qt::CaseInsensitive) == 0;
        };
        auto normalizedCore = [](const QString& name) {
            if ((name.startsWith("V(", Qt::CaseInsensitive) || name.startsWith("I(", Qt::CaseInsensitive))
                    && name.endsWith(')')) {
                return name.mid(2, name.length() - 3);
            }
            return name;
        };

        for (const auto& state : previousWaveformSignals) {
            if (matches(state.name, waveName)) {
                return &state;
            }
        }

        const QString waveCore = normalizedCore(waveName);
        for (const auto& state : previousWaveformSignals) {
            if (matches(normalizedCore(state.name), waveCore)) {
                return &state;
            }
        }

        return nullptr;
    };

    // Disable real-time data while clearing to avoid race conditions
    m_acceptRealTimeStream = false;
    m_rebuildActive = true;
    if (m_signalList) {
        for (int i = 0; i < m_signalList->count(); ++i) {
            auto* item = m_signalList->item(i);
            if (!item) continue;
            if (item->checkState() == Qt::Checked) {
                m_persistentCheckedSignals.insert(item->text());
            } else {
                m_persistentCheckedSignals.remove(item->text());
            }
        }
    }
    bool hadChecks = !m_persistentCheckedSignals.isEmpty();

    for (auto* s : m_realTimeSeries) delete s;
    m_realTimeSeries.clear();

    bool waveformBatchStarted = false;
    if (m_waveformViewer) {
        m_waveformViewer->beginBatchUpdate();
        waveformBatchStarted = true;
        m_waveformViewer->clear();
        m_waveformViewer->ensurePaneCount(previousPaneCount);
        m_waveformViewer->setFocusedPaneIndex(previousFocusedPaneIndex);
    }
    // Legacy virtual instruments cleared.

    int logicCh = 0;


    QSet<QString> currentWaveNames;
    
    // Safer clearing of series and axes
    if (m_chart && buildStandardChart) {
        const auto seriesList = m_chart->series();
        for (auto* series : seriesList) {
            m_chart->removeSeries(series);
            series->deleteLater();
        }
        
        const auto axesList = m_chart->axes();
        for (auto* axis : axesList) {
            m_chart->removeAxis(axis);
            axis->deleteLater();
        }
    }
    
    if (m_spectrumChart && buildSpectrumChart) {
        const auto specSeriesList = m_spectrumChart->series();
        for (auto* series : specSeriesList) {
            m_spectrumChart->removeSeries(series);
            series->deleteLater();
        }
        
        const auto specAxesList = m_spectrumChart->axes();
        for (auto* axis : specAxesList) {
            m_spectrumChart->removeAxis(axis);
            axis->deleteLater();
        }
    }

    m_signalList->blockSignals(true);
    m_signalList->clear();
    if (m_measurementsTable) m_measurementsTable->setRowCount(0);

    if (results.waveforms.empty()) {
        if (m_designExplorerPanel) m_designExplorerPanel->updateResults(results);
        if (!results.sensitivities.empty()) {
            m_logOutput->append("\n--- Sensitivity Analysis ---");
            for (const auto& [name, val] : results.sensitivities) {
                m_logOutput->append(QString("dTarget/d(%1) = %2").arg(QString::fromStdString(name)).arg(val));
            }
        } else {
            m_logOutput->append("\n--- DC Operating Point ---");
            for (const auto& [name, val] : results.nodeVoltages) {
                m_logOutput->append(QString("V(%1) = %2 V").arg(QString::fromStdString(name)).arg(val));
            }
        }
        m_signalList->blockSignals(false);
        if (waveformBatchStarted && m_waveformViewer) {
            m_waveformViewer->endBatchUpdate();
        }
        drainStrandedLiveBatches(restoreRealTimeStream);
        m_acceptRealTimeStream = restoreRealTimeStream;
        return;
    }

    if (buildStandardChart) {
        m_chart->legend()->hide();
    }

    if (m_waveformViewer) {
        m_waveformViewer->setAcMode(results.analysisType == SimAnalysisType::AC);
    }
    QAbstractAxis* axisX = nullptr;
    QAbstractAxis* axisYBase = nullptr;
    QValueAxis* axisYPhase = nullptr;

    auto formatValueSI = [](double val, const QString& unit = "") {
        const double absVal = std::abs(val);
        if (absVal < 1e-18) return QString("0") + unit;
        static const struct { double mult; const char* sym; } suffixes[] = {
            {1e12, "T"}, {1e9, "G"}, {1e6, "Meg"}, {1e3, "k"},
            {1.0, ""},
            {1e-3, "m"}, {1e-6, "u"}, {1e-9, "n"}, {1e-12, "p"}, {1e-15, "f"}
        };
        for (const auto& s : suffixes) {
            if (absVal >= s.mult * 0.999) {
                QString num = QString::number(val / s.mult, 'f', 2).remove(QRegularExpression("\\.?0+$"));
                return num + s.sym + unit;
            }
        }
        return QString::number(val, 'g', 4) + unit;
    };

    auto detectYUnit = [&]() {
        for (const auto& w : results.waveforms) {
            const QString n = QString::fromStdString(w.name).trimmed();
            if (n.startsWith("I(", Qt::CaseInsensitive)) return QString("a");
            if (n.startsWith("V(", Qt::CaseInsensitive)) return QString("v");
        }
        return QString("v");
    };

    auto buildSIAxis = [&](double minVal, double maxVal, const QString& title, const QString& unit) -> QCategoryAxis* {
        auto* axis = new QCategoryAxis();
        axis->setTitleText(title);
        if (minVal == maxVal) {
            // DC flat signal: use 10% of its magnitude, or 1e-6 as absolute floor
            double halfSpan = std::max(std::abs(minVal) * 0.1, 1e-6);
            minVal -= halfSpan;
            maxVal += halfSpan;
        }
        axis->setRange(minVal, maxVal);

        const int ticks = 6;
        const double step = (maxVal - minVal) / (ticks - 1);
        for (int i = 0; i < ticks; ++i) {
            const double v = minVal + step * i;
            axis->append(formatValueSI(v, unit), v);
        }
        axis->setLabelsPosition(QCategoryAxis::AxisLabelsPositionOnValue);
        return axis;
    };
    
    if (buildStandardChart && results.analysisType == SimAnalysisType::AC) { // AC Sweep / Bode Plot
        auto* logX = new QLogValueAxis();
        logX->setTitleText("Frequency (Hz)");
        logX->setBase(10.0);
        logX->setLabelFormat("%.0e");
        axisX = logX;

        axisYPhase = new QValueAxis();
        axisYPhase->setTitleText("Phase (Deg)");
        axisYPhase->setRange(-180, 180);
        axisYPhase->setLabelFormat("%d");
        axisYPhase->setGridLineVisible(false);
        m_chart->addAxis(axisYPhase, Qt::AlignRight);
    } else if (buildStandardChart) {
        if (results.analysisType == SimAnalysisType::SParameter) {
            auto* valX = new QValueAxis();
            valX->setTitleText("Run Number");
            axisX = valX;
        } else {
            double minX = 0.0, maxX = 0.0;
            bool firstX = true;
            for (const auto& w : results.waveforms) {
                if (w.xData.empty()) continue;
                const double lo = *std::min_element(w.xData.begin(), w.xData.end());
                const double hi = *std::max_element(w.xData.begin(), w.xData.end());
                if (firstX) { minX = lo; maxX = hi; firstX = false; }
                else { minX = std::min(minX, lo); maxX = std::max(maxX, hi); }
            }
            axisX = buildSIAxis(minX, maxX, axisLabelFromSchema(results.xAxisName), (results.analysisType == SimAnalysisType::AC) ? "hz" : "s");
        }
    }
    
    if (buildStandardChart && axisX) {
        axisX->setGridLinePen(QPen(QColor("#d0d0d0"), 1, Qt::DotLine));
        m_chart->addAxis(axisX, Qt::AlignBottom);
    }

    if (buildStandardChart && results.analysisType == SimAnalysisType::AC) {
        QValueAxis* axisY = new QValueAxis();
        axisY->setTitleText("Magnitude (dB)");
        axisY->setGridLinePen(QPen(QColor("#d0d0d0"), 1, Qt::DotLine));
        m_chart->addAxis(axisY, Qt::AlignLeft);
        axisYBase = axisY;
    } else if (buildStandardChart) {
        double minY = 0.0, maxY = 0.0;
        bool firstY = true;
        for (const auto& w : results.waveforms) {
            if (w.yData.empty()) continue;
            const double lo = *std::min_element(w.yData.begin(), w.yData.end());
            const double hi = *std::max_element(w.yData.begin(), w.yData.end());
            if (firstY) { minY = lo; maxY = hi; firstY = false; }
            else { minY = std::min(minY, lo); maxY = std::max(maxY, hi); }
        }
        const QString unit = detectYUnit();
        const QString title = (results.analysisType == SimAnalysisType::SParameter) ? axisLabelFromSchema(results.yAxisName)
                                                 : axisLabelFromSchema(results.yAxisName) + " (" + unit + ")";
        auto* axisY = buildSIAxis(minY, maxY, title, unit);
        axisY->setGridLinePen(QPen(QColor("#d0d0d0"), 1, Qt::DotLine));
        m_chart->addAxis(axisY, Qt::AlignLeft);
        axisYBase = axisY;
    }

    const bool showSteppedMeasurementPlot = hasPlottableSteppedMeasurements(results.measurements);

    for (const auto& wave : results.waveforms) {
        const QString rawWaveName = QString::fromStdString(wave.name);
        const QString waveName = resolveLiveSignalName(m_signalList, rawWaveName);
        // User-customized color wins; otherwise the name-stable color.
        const auto* prevState = findPreviousSignalState(waveName);
        const QColor waveColor = (prevState && prevState->customColor.isValid())
            ? prevState->customColor
            : WaveformViewer::stableSignalColor(waveName);

        QLineSeries* series = new QLineSeries();
        series->setUseOpenGL(shouldUseOpenGLRendering());
        series->setName(waveName);
        series->setPen(QPen(waveColor, 1.5));
        
        QLineSeries* phaseSeries = nullptr;
        if (results.analysisType == SimAnalysisType::AC && !wave.yPhase.empty()) {
            phaseSeries = new QLineSeries();
            phaseSeries->setUseOpenGL(shouldUseOpenGLRendering());
            phaseSeries->setName(series->name() + " (Phase)");
            QPen phasePen = series->pen();
            phasePen.setStyle(Qt::DashLine);
            phasePen.setWidthF(1.0);
            phaseSeries->setPen(phasePen);
        }

        const int targetPoints = standardChartPointBudget();
        
        if (results.analysisType == SimAnalysisType::AC) {
            // AC Magnitude in dB
            std::vector<double> dbData;
            dbData.reserve(wave.yData.size());
            for (double v : wave.yData) dbData.push_back(20.0 * std::log10(std::max(v, 1e-15)));
            series->replace(decimateMinMaxBuckets(wave.xData, dbData, targetPoints));
            
            if (phaseSeries) {
                phaseSeries->replace(decimateMinMaxBuckets(wave.xData, wave.yPhase, targetPoints));
            }
        } else {
            series->replace(decimateMinMaxBuckets(wave.xData, wave.yData, targetPoints));
        }

        if (buildStandardChart) {
            m_chart->addSeries(series);
            series->attachAxis(axisX);
            series->attachAxis(axisYBase);
        } else {
            delete series;
            series = nullptr;
        }

        if (m_waveformViewer) {
            // Both branches must register under the resolved waveName: the
            // pane index, checked state and list item below all key on it, so
            // a raw wave.name here would leave AC traces unplottable whenever
            // resolution renames the signal (e.g. #branch -> I()).
            if (results.analysisType == SimAnalysisType::AC && !wave.yPhase.empty()) {
                m_waveformViewer->addSignal(waveName,
                                            QVector<double>(wave.xData.begin(), wave.xData.end()),
                                            QVector<double>(wave.yData.begin(), wave.yData.end()),
                                            QVector<double>(wave.yPhase.begin(), wave.yPhase.end()));
            } else {
                m_waveformViewer->addSignal(waveName,
                                            QVector<double>(wave.xData.begin(), wave.xData.end()),
                                            QVector<double>(wave.yData.begin(), wave.yData.end()));
            }

            if (const auto* previousState = findPreviousSignalState(waveName)) {
                m_waveformViewer->setSignalPaneIndex(waveName, previousState->paneIndex);
            }
            
            // Restore checked state using the same canonical matching used by probing/live data.
            bool shouldCheck = false;
            for (const QString& s : m_persistentCheckedSignals) {
                if (signalMatches(s, waveName) || signalMatches(waveName, s)) {
                    shouldCheck = true;
                    break;
                }
            }

            // Optional: check "OUT" by default only if NEVER ANY signals were probed in this session
            if (!shouldCheck && !hadChecks && (waveName.compare("V(OUT)", Qt::CaseInsensitive) == 0 || waveName.compare("OUT", Qt::CaseInsensitive) == 0)) {
                shouldCheck = true;
            }
            
            if (shouldCheck) {
                if (series) {
                    series->show();
                }
                m_waveformViewer->setSignalChecked(waveName, true);
            }

            // Update Signal List Widget
            QListWidgetItem* item = new QListWidgetItem(waveName);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable);
            item->setCheckState(shouldCheck ? Qt::Checked : Qt::Unchecked);
            item->setForeground(waveColor);
            m_signalList->addItem(item);

            if (!previousSelectedSignal.isEmpty()
                    && item->text().compare(previousSelectedSignal, Qt::CaseInsensitive) == 0) {
                m_signalList->setCurrentItem(item);
            }
        }
        


        if (buildStandardChart && phaseSeries) {
            m_chart->addSeries(phaseSeries);
            phaseSeries->attachAxis(axisX);
            phaseSeries->attachAxis(axisYPhase);
        } else if (phaseSeries) {
            delete phaseSeries;
        }

        currentWaveNames.insert(waveName);

        double minVal = 0.0, maxVal = 0.0, avgVal = 0.0;
        if (!wave.yData.empty()) {
            auto [minIt, maxIt] = std::minmax_element(wave.yData.begin(), wave.yData.end());
            minVal = *minIt;
            maxVal = *maxIt;
            double sum = 0.0;
            for (double v : wave.yData) sum += v;
            avgVal = sum / static_cast<double>(wave.yData.size());
        }




        if (m_measurementsTable) {
            addMeasurementTableRow(waveName, waveColor, wave, results.analysisType,
                                   minVal, maxVal, avgVal);
        }
    }

    // Overlay previous run traces onto WaveformViewer when enabled
    if (m_overlayPreviousRun && m_overlayPreviousRun->isChecked() && m_hasPreviousResults && m_waveformViewer) {
        for (const auto& wave : m_previousResults.waveforms) {
            const QString rawPrev = QString::fromStdString(wave.name);
            const QString prevName = resolveLiveSignalName(m_signalList, rawPrev);
            bool isCheckedNow = false;
            for (const QString& s : m_persistentCheckedSignals) {
                if (signalMatches(s, prevName) || signalMatches(prevName, s)) {
                    isCheckedNow = true;
                    break;
                }
            }
            if (!isCheckedNow) continue;
            const QString label = "Prev: " + prevName;
            m_waveformViewer->addSignal(label,
                                        QVector<double>(wave.xData.begin(), wave.xData.end()),
                                        QVector<double>(wave.yData.begin(), wave.yData.end()),
                                        QColor("#94a3b8"));
            m_waveformViewer->setSignalChecked(label, true);
        }
    }

    // Finalize the waveform viewer AFTER all waves have been added
    if (waveformBatchStarted && m_waveformViewer) {
        if (!previousSelectedSignal.isEmpty()) {
            m_waveformViewer->setCurrentSignal(previousSelectedSignal);
        }
        m_waveformViewer->setFocusedPaneIndex(previousFocusedPaneIndex);
        m_waveformViewer->endBatchUpdate();
    }

    if (m_signalFilterEdit && !m_signalFilterEdit->text().isEmpty()) {
        filterSignalList(m_signalFilterEdit->text());
    }

    if (m_designExplorerPanel) m_designExplorerPanel->updateResults(results);
    m_spectrumDirty = true;
    if (buildSpectrumChart && !showSteppedMeasurementPlot) {
        rebuildSpectrumChart(results);
    }

    if (m_measurementsTable && !results.measurements.empty()) {
        const QList<MeasurementDisplayEntry> entries = buildMeasurementDisplayEntries(results.measurements);
        const int separatorRow = m_measurementsTable->rowCount();
        m_measurementsTable->insertRow(separatorRow);
        for (int col = 0; col < m_measurementsTable->columnCount(); ++col) {
            auto* item = new QTableWidgetItem(col == 0 ? ".meas results" : QString());
            item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
            item->setForeground(QColor("#fbbf24"));
            m_measurementsTable->setItem(separatorRow, col, item);
        }

        for (const MeasurementDisplayEntry& entry : entries) {
            const int row = m_measurementsTable->rowCount();
            m_measurementsTable->insertRow(row);
            m_measurementsTable->setItem(row, 0, new QTableWidgetItem(entry.baseName));
            m_measurementsTable->setItem(row, 1, new QTableWidgetItem(formatMeasuredNumber(results, entry.fullName, entry.baseName, entry.value)));
            m_measurementsTable->setItem(row, 2, new QTableWidgetItem("-"));
            m_measurementsTable->setItem(row, 3, new QTableWidgetItem("-"));
            m_measurementsTable->setItem(row, 4, new QTableWidgetItem("-"));
            m_measurementsTable->setItem(row, 5, new QTableWidgetItem(entry.stepLabel.isEmpty() ? "-" : entry.stepLabel));
            m_measurementsTable->setItem(row, 6, new QTableWidgetItem("-"));
        }
    }

    if (m_waveformViewer) {
        m_waveformViewer->zoomFit();
    }


    updateVirtualMeters(results);
    Q_EMIT resultsReady(results);

    m_signalList->blockSignals(false);
    drainStrandedLiveBatches(restoreRealTimeStream);
    m_acceptRealTimeStream = restoreRealTimeStream;
    m_isSimInitiator = false; // Just in case, though onSimResultsReady handles it
    for (auto* s : m_realTimeSeries) delete s;
    m_realTimeSeries.clear();
}

double SimulationPanel::parseValue(const QString& text, double defaultVal) const {
    double parsed = 0.0;
    if (SimValueParser::parseSpiceNumber(text, parsed)) return parsed;
    return defaultVal;
}

double SimulationPanel::sampleAtX(const SimWaveform& wave, double x) const {
    if (wave.xData.empty() || wave.yData.empty()) return 0.0;
    const size_t n = std::min(wave.xData.size(), wave.yData.size());
    if (n == 1 || x <= wave.xData.front()) return wave.yData.front();
    if (x >= wave.xData[n - 1]) return wave.yData[n - 1];
    auto it = std::lower_bound(wave.xData.begin(), wave.xData.begin() + static_cast<long>(n), x);
    const size_t i1 = static_cast<size_t>(std::distance(wave.xData.begin(), it));
    const size_t i0 = i1 - 1;
    const double x0 = wave.xData[i0], x1 = wave.xData[i1], y0 = wave.yData[i0], y1 = wave.yData[i1];
    if (std::abs(x1 - x0) < 1e-18) return y0;
    return y0 + (x - x0) / (x1 - x0) * (y1 - y0);
}

double SimulationPanel::estimateFrequency(const SimWaveform& wave) const {
    const size_t n = std::min(wave.xData.size(), wave.yData.size());
    if (n < 4) return 0.0;
    int crossings = 0;
    for (size_t i = 1; i < n; ++i) {
        if ((wave.yData[i-1] <= 0.0 && wave.yData[i] > 0.0) || (wave.yData[i-1] >= 0.0 && wave.yData[i] < 0.0)) crossings++;
    }
    const double dt = wave.xData[n - 1] - wave.xData[0];
    if (dt <= 0.0 || crossings < 2) return 0.0;
    return (crossings * 0.5) / dt;
}

double SimulationPanel::estimateFftPeakHz(const SimWaveform& wave) const {
    const size_t n = std::min(wave.xData.size(), wave.yData.size());
    if (n < 64) return 0.0;
    const int nfft = 1024;
    std::vector<double> resampled = SimMath::resample(wave.xData, wave.yData, nfft);
    std::vector<std::complex<double>> complexIn(nfft);
    for (int i = 0; i < nfft; ++i) complexIn[i] = resampled[i];
    auto out = SimMath::fft(complexIn);
    const double totalT = wave.xData[n - 1] - wave.xData.front();
    if (totalT <= 0.0) return 0.0;
    const double sampleRate = static_cast<double>(nfft - 1) / totalT;
    int bestBin = -1; double bestMag = 0.0;
    for (int i = 1; i < nfft / 2; ++i) {
        if (std::abs(out[i]) > bestMag) { bestMag = std::abs(out[i]); bestBin = i; }
    }
    return bestBin <= 0 ? 0.0 : bestBin * sampleRate / nfft;
}

bool SimulationPanel::exportResultsCsvFile(const QString& path) const {
    if (!m_hasLastResults) return false;
    QFile f(path); if (!f.open(QIODevice::WriteOnly)) return false;
    QTextStream out(&f); out << "index";
    for (const auto& w : m_lastResults.waveforms) out << "," << QString::fromStdString(w.name) << "_x," << QString::fromStdString(w.name) << "_y";
    out << "\n";
    size_t max = 0; for (const auto& w : m_lastResults.waveforms) max = std::max(max, w.xData.size());
    for (size_t i = 0; i < max; ++i) {
        out << static_cast<qulonglong>(i);
        for (const auto& w : m_lastResults.waveforms) {
            // Gate each axis on its own length: emit empty cells past the
            // shorter end so ragged waves stay column-aligned, never OOB.
            if (i < w.xData.size()) {
                out << "," << w.xData[i] << ",";
                if (i < w.yData.size()) out << w.yData[i];
            } else out << ",,";
        }
        out << "\n";
    }
    return true;
}

bool SimulationPanel::exportResultsJsonFile(const QString& path) const {
    if (!m_hasLastResults) return false;
    QJsonObject root; root["schema"] = m_lastResults.schemaVersion;
    QJsonArray waves;
    for (const auto& w : m_lastResults.waveforms) {
        QJsonObject o; o["name"] = QString::fromStdString(w.name);
        QJsonArray x, y; for(double v : w.xData) x.append(v); for(double v : w.yData) y.append(v);
        o["x"] = x; o["y"] = y; waves.append(o);
    }
    root["waveforms"] = waves;
    QJsonObject measurements;
    for (const auto& [name, value] : m_lastResults.measurements) {
        measurements[QString::fromStdString(name)] = value;
    }
    root["measurements"] = measurements;
    QJsonObject measurementMetadata;
    for (const auto& [name, meta] : m_lastResults.measurementMetadata) {
        QJsonObject item;
        item["quantityLabel"] = QString::fromStdString(meta.quantityLabel);
        item["displayUnit"] = QString::fromStdString(meta.displayUnit);
        measurementMetadata[QString::fromStdString(name)] = item;
    }
    root["measurementMetadata"] = measurementMetadata;
    QJsonArray diagnostics;
    for (const auto& diag : m_lastResults.diagnostics) {
        diagnostics.append(QString::fromStdString(diag));
    }
    root["diagnostics"] = diagnostics;
    QFile f(path); if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(root).toJson()); return true;
}

bool SimulationPanel::exportResultsReportFile(const QString& path) const {
    if (!m_hasLastResults) return false;
    QFile f(path); if (!f.open(QIODevice::WriteOnly)) return false;
    QTextStream out(&f); out << "# Simulation Report\n\n";
    for (const auto& w : m_lastResults.waveforms) out << "- " << QString::fromStdString(w.name) << ": " << w.xData.size() << " points\n";
    if (!m_lastResults.measurements.empty()) {
        out << "\n## Measurements\n\n";
        for (const MeasurementDisplayEntry& entry : buildMeasurementDisplayEntries(m_lastResults.measurements)) {
            out << "- " << entry.baseName;
            if (!entry.stepLabel.isEmpty()) out << " [" << entry.stepLabel << "]";
            out << ": " << formatMeasuredNumber(m_lastResults, entry.fullName, entry.baseName, entry.value) << "\n";
        }
    }
    if (!m_lastResults.diagnostics.empty()) {
        out << "\n## Diagnostics\n\n";
        for (const auto& diag : m_lastResults.diagnostics) {
            out << "- " << QString::fromStdString(diag) << "\n";
        }
    }
    return true;
}

void SimulationPanel::updateVirtualMeters(const SimResults& results) {
    // Legacy virtual instruments (Wattmeter, Ammeter, etc.) have been removed.
    // Future high-density diagnostics can be added here.
}

QWidget* SimulationPanel::getOscilloscopeContainer() const {
    return m_scopeContainer;
}

void SimulationPanel::detachOscilloscopeContainerForDock() {
    if (!m_scopeContainer || !m_viewTabs) return;
    if (m_waveformViewer) {
        m_waveformViewer->setNodeListVisible(true);
        m_waveformViewer->setSourceLabelVisible(true);
    }
    const int idx = m_viewTabs->indexOf(m_scopeContainer);
    if (idx >= 0) {
        m_viewTabs->removeTab(idx);
    }
}

void SimulationPanel::reclaimOscilloscopeContainer() {
    if (!m_scopeContainer || !m_viewTabs) return;
    if (m_waveformViewer) {
        m_waveformViewer->setNodeListVisible(false);
        m_waveformViewer->setSourceLabelVisible(false);
    }
    if (m_viewTabs->indexOf(m_scopeContainer) >= 0) return;
    m_viewTabs->insertTab(0, m_scopeContainer, QStringLiteral("Waves"));
}

void SimulationPanel::rebuildSpectrumChart(const SimResults& results) {
    m_spectrumDirty = false;
    if (!m_spectrumChart) return;
    if (hasPlottableSteppedMeasurements(results.measurements)) return;

    const auto oldSeries = m_spectrumChart->series();
    for (auto* s : oldSeries) {
        m_spectrumChart->removeSeries(s);
        s->deleteLater();
    }
    const auto oldAxes = m_spectrumChart->axes();
    for (auto* a : oldAxes) {
        m_spectrumChart->removeAxis(a);
        a->deleteLater();
    }

    if (results.analysisType != SimAnalysisType::Transient || results.waveforms.empty()) return;

    PCBTheme* theme = ThemeManager::theme();
    const bool isLight = theme && theme->type() == PCBTheme::Light;
    const QColor axisText = isLight ? QColor("#334155") : QColor("#cbd5e1");
    const QColor gridColor = isLight ? QColor("#e2e8f0") : QColor("#1f2430");

    // Prefer checked signals; fall back to first 4 if none checked
    QVector<const SimWaveform*> selected;
    for (const auto& wave : results.waveforms) {
        const QString wName = QString::fromStdString(wave.name);
        for (const QString& checked : m_persistentCheckedSignals) {
            if (signalMatches(checked, wName) || signalMatches(wName, checked)) {
                selected.append(&wave);
                break;
            }
        }
    }
    if (selected.isEmpty()) {
        for (size_t i = 0; i < std::min<size_t>(4, results.waveforms.size()); ++i) {
            selected.append(&results.waveforms[i]);
        }
    }

    constexpr double kTwoPi = 6.28318530717958647692;
    for (const SimWaveform* wave : selected) {
        const size_t specN = std::min(wave->xData.size(), wave->yData.size());
        if (specN < 64 || wave->xData[specN - 1] <= wave->xData.front()) continue;

        const int nfft = 1024;
        std::vector<double> resampled = SimMath::resample(wave->xData, wave->yData, nfft);
        // Apply Hann window with coherent gain compensation (2.0x) to suppress spectral leakage
        std::vector<std::complex<double>> complexIn(nfft);
        for (int i = 0; i < nfft; ++i) {
            const double w = 0.5 * (1.0 - std::cos(kTwoPi * i / (nfft - 1)));
            complexIn[i] = resampled[i] * w;
        }
        auto complexOut = SimMath::fft(complexIn);

        const QString waveName = QString::fromStdString(wave->name);
        auto* specSeries = new QLineSeries();
        specSeries->setUseOpenGL(shouldUseOpenGLRendering());
        specSeries->setName(waveName);
        specSeries->setPen(QPen(WaveformViewer::stableSignalColor(waveName), 1.6));

        const double sampleRate = static_cast<double>(nfft - 1) / (wave->xData[specN - 1] - wave->xData.front());
        for (int i = 0; i < nfft / 2; ++i) {
            const double freq = i * sampleRate / nfft;
            double mag = 4.0 * std::abs(complexOut[i]) / nfft; // 2x single-sided * 2x Hann gain
            if (i == 0) mag *= 0.5;
            specSeries->append(freq, 20.0 * std::log10(std::max(mag, 1e-9)));
        }
        m_spectrumChart->addSeries(specSeries);
    }

    if (!m_spectrumChart->series().isEmpty()) {
        auto* axisFreq = new QValueAxis();
        axisFreq->setTitleText("Frequency (Hz)");
        axisFreq->setTitleBrush(QBrush(axisText));
        axisFreq->setLabelsColor(axisText);
        axisFreq->setGridLinePen(QPen(gridColor, 1, Qt::DotLine));
        m_spectrumChart->addAxis(axisFreq, Qt::AlignBottom);
        for (auto* s : m_spectrumChart->series()) s->attachAxis(axisFreq);

        auto* axisMag = new QValueAxis();
        axisMag->setTitleText("Magnitude (dB, Hann)");
        axisMag->setTitleBrush(QBrush(axisText));
        axisMag->setLabelsColor(axisText);
        axisMag->setGridLinePen(QPen(gridColor, 1, Qt::DotLine));
        m_spectrumChart->addAxis(axisMag, Qt::AlignLeft);
        for (auto* s : m_spectrumChart->series()) s->attachAxis(axisMag);
    }
}

QString SimulationPanel::formatFrequency(double freq) const {
    if (freq >= 1e9) return QString::number(freq / 1e9, 'g', 4) + " GHz";
    if (freq >= 1e6) return QString::number(freq / 1e6, 'g', 4) + " MHz";
    if (freq >= 1e3) return QString::number(freq / 1e3, 'g', 4) + " kHz";
    return QString::number(freq, 'g', 4) + " Hz";
}

QString SimulationPanel::formatSIWithUnit(double val, const QString& unit) const {
    if (!std::isfinite(val)) return QString("-");
    const double a = std::abs(val);
    if (a < 1e-18) return QString("0") + (unit.isEmpty() ? QString() : " " + unit);
    static const struct { double scale; const char* sym; } kUnits[] = {
        {1e12, "T"}, {1e9, "G"}, {1e6, "M"}, {1e3, "k"},
        {1.0, ""},
        {1e-3, "m"}, {1e-6, "µ"}, {1e-9, "n"}, {1e-12, "p"}, {1e-15, "f"}
    };
    for (const auto& u : kUnits) {
        if (a >= u.scale * 0.999) {
            QString num = QString::number(val / u.scale, 'g', 4);
            return num + " " + QString::fromUtf8(u.sym) + unit;
        }
    }
    return QString::number(val, 'g', 3) + (unit.isEmpty() ? QString() : " " + unit);
}
