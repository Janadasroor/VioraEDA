/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 *
 * End-to-end regression tests for live simulation audit fixes:
 *  1. Live switch/parameter alter while running (including with registered FluxScript targets)
 *     halts cleanly, alters, and resumes without ngspice errors.
 *  2. Live parameter alter while user-paused preserves Halted state (does not silently unpause).
 *  3. Streaming realTimeDataBatchReceived rows stay aligned with names, and getVectorValue()
 *     is safe under active streaming.
 *  4. SimManager::stopAll() while paused emits simulationPaused(false).
 */

#include <QApplication>
#include <QGraphicsScene>
#include <QTemporaryDir>
#include <cmath>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QSignalSpy>
#include <QTimer>

#include "simulation_manager.h"
#include "simulator/bridge/sim_manager.h"
#include "simulator/core/sim_results.h"
#include "schematic/ui/simulation/simulation_panel.h"
#include "schematic/analysis/net_manager.h"
#include "ui/waveform_viewer.h"

static void pumpMs(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static bool waitState(SimulationManager& sim, SimulationState want, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (sim.state() == want) return true;
        pumpMs(25);
    }
    return sim.state() == want;
}

static bool waitUntil(const std::function<bool()>& pred, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (pred()) return true;
        pumpMs(25);
    }
    return pred();
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    auto& sim = SimulationManager::instance();
    if (!sim.isAvailable()) {
        fprintf(stderr, "Ngspice not available\n");
        return 1;
    }
    sim.initialize();

    const QString deckPath = QDir::tempPath() + "/live_sim_e2e.cir";
    {
        QFile f(deckPath);
        if (!f.open(QIODevice::WriteOnly)) {
            fprintf(stderr, "Failed to write deck\n");
            return 1;
        }
        // Long transient with a resistor and voltage source we can live-alter.
        f.write("Live simulation E2E\n"
                "V1 1 0 DC 10\n"
                "R1 1 2 1k\n"
                "R2 2 0 1k\n"
                "C1 2 0 10u\n"
                ".tran 1u 500m\n"
                ".end\n");
        f.close();
    }

    QSignalSpy errorSpy(&sim, &SimulationManager::errorOccurred);
    QStringList outputLogs;
    QObject::connect(&sim, &SimulationManager::outputReceived, &app, [&](const QString& text) {
        outputLogs << text;
    });

    int batchCount = 0;
    bool allRowsAligned = true;
    QObject::connect(&sim, &SimulationManager::realTimeDataBatchReceived, &app,
                     [&](const std::vector<double>& times,
                         const std::vector<std::vector<double>>& values,
                         const QStringList& names) {
                         if (times.empty() || values.empty() || names.empty()) return;
                         ++batchCount;
                         if (times.size() != values.size()) allRowsAligned = false;
                         for (const auto& row : values) {
                             if (static_cast<int>(row.size()) != names.size()) {
                                 allRowsAligned = false;
                                 break;
                             }
                         }
                     });

    bool ok = true;
    SimControl streamControl;

    // 1. Register a dummy FluxScript target and verify plain SPICE `alter` still halts/resumes cleanly.
    QMap<QString, Flux::FluxScriptTarget> dummyTargets;
    Flux::FluxScriptTarget tgt;
    dummyTargets.insert("U_SMART1", tgt);
    sim.setFluxScriptTargets(dummyTargets);

    sim.runSimulation(deckPath, &streamControl);
    if (!waitState(sim, SimulationState::Running, 15000)) {
        fprintf(stderr, "PHASE-1: failed to enter Running (state=%d)\n", static_cast<int>(sim.state()));
        ok = false;
    } else {
        // Wait for at least one live batch and exercise thread-safe getVectorValue/snapshots.
        if (!waitUntil([&]() { return batchCount > 0; }, 10000)) {
            fprintf(stderr, "PHASE-1: no live batches received\n");
            ok = false;
        }
        const auto vecSnap = sim.vectorMapSnapshot();
        const double tVal = sim.getVectorValue("time");
        fprintf(stderr, "PHASE-1: batches=%d vecs=%zu aligned=%d time=%g\n",
                batchCount, vecSnap.size(), allRowsAligned ? 1 : 0, tVal);
        if (!allRowsAligned || vecSnap.empty()) ok = false;

        // Live alter while running (must halt -> alter -> resume even with FluxScript target registered).
        sim.queueParameterUpdate("R1", 2000.0);
        pumpMs(400);
        if (!waitState(sim, SimulationState::Running, 10000)) {
            fprintf(stderr, "PHASE-1: did not return to Running after live alter (state=%d)\n",
                    static_cast<int>(sim.state()));
            ok = false;
        }

        // Check ngspice did NOT reject alter with "type bg_halt first".
        for (const QString& line : outputLogs) {
            if (line.contains("type bg_halt first", Qt::CaseInsensitive)) {
                fprintf(stderr, "PHASE-1: ngspice rejected live alter: %s\n", line.toUtf8().constData());
                ok = false;
            }
        }

        // 2. Pause the engine, then alter a parameter — must STAY Halted (not silently resume!).
        sim.sendInternalCommand("bg_halt");
        if (!waitState(sim, SimulationState::Halted, 10000)) {
            fprintf(stderr, "PHASE-2: failed to pause to Halted (state=%d)\n", static_cast<int>(sim.state()));
            ok = false;
        } else {
            sim.queueParameterUpdate("R1", 500.0);
            pumpMs(400);
            if (sim.state() != SimulationState::Halted) {
                fprintf(stderr, "PHASE-2: alter while paused silently resumed engine (state=%d)\n",
                        static_cast<int>(sim.state()));
                ok = false;
            }
        }

        sim.stopSimulation();
        if (!waitUntil([&]() { return !sim.isRunning(); }, 10000)) {
            fprintf(stderr, "PHASE-2: stopSimulation() while Halted left engine running (state=%d)\n",
                    static_cast<int>(sim.state()));
            ok = false;
        }
    }

    sim.clearFluxScriptTargets();

    // 3. SimManager::stopAll() while paused must emit simulationPaused(false).
    auto& bridge = SimManager::instance();
    QSignalSpy pausedSpy(&bridge, &SimManager::simulationPaused);
    SimAnalysisConfig cfg;
    cfg.type = SimAnalysisType::Transient;
    cfg.tStep = 1e-6;
    cfg.tStop = 500e-3;
    const QString netlistText =
        "Bridge pause-stop test\n"
        "V1 1 0 DC 10\n"
        "R1 1 2 1k\n"
        "C1 2 0 10u\n"
        ".tran 1u 500m\n"
        ".end\n";
    bridge.runNgspiceSimulation(netlistText, cfg);
    if (!waitState(sim, SimulationState::Running, 15000)) {
        fprintf(stderr, "PHASE-3: bridge run failed to enter Running\n");
        ok = false;
    } else {
        pumpMs(200);
        bridge.pauseSimulation(true);
        if (!waitState(sim, SimulationState::Halted, 10000)) {
            fprintf(stderr, "PHASE-3: bridge pauseSimulation(true) did not halt engine\n");
            ok = false;
        }
        const int pausedSignalsBeforeStop = pausedSpy.count();
        bridge.stopAll();
        pumpMs(200);
        bool sawUnpaused = false;
        for (int i = pausedSignalsBeforeStop; i < pausedSpy.count(); ++i) {
            if (!pausedSpy.at(i).at(0).toBool()) sawUnpaused = true;
        }
        if (!sawUnpaused || bridge.isPaused()) {
            fprintf(stderr, "PHASE-3: stopAll() on paused run failed to emit simulationPaused(false) (saw=%d isPaused=%d)\n",
                    sawUnpaused ? 1 : 0, bridge.isPaused() ? 1 : 0);
            ok = false;
        }
        if (!waitUntil([&]() { return !bridge.isRunning(); }, 10000)) {
            fprintf(stderr, "PHASE-3: bridge.stopAll() while Halted left bridge running\n");
            ok = false;
        }
    }

    // 4. Full Real-Time (SimAnalysisType::RealTime) E2E through SimManager -> SimulationPanel -> WaveformViewer:
    //    - Streams live dual-unit probes V(2) (V) and I(V1) (A) into WaveformViewer
    //    - Live-alters R1 from 1k -> 2k mid-stream and verifies V(2) shifts from ~5.0V to ~3.33V
    //    - Verifies rtMaxTime auto-pause triggers cleanly and clearResults() + rapid re-run is crash-free
    {
        QTemporaryDir tmpDir;
        QGraphicsScene rtScene;
        NetManager rtNetMgr;
        SimulationPanel panel(&rtScene, &rtNetMgr, tmpDir.path());
        panel.show();
        pumpMs(100);
        panel.addProbe("V(2)");
        panel.addProbe("I(V1)");

        auto* viewer = panel.findChild<WaveformViewer*>();
        if (!viewer) {
            fprintf(stderr, "PHASE-4: missing WaveformViewer child in SimulationPanel\n");
            ok = false;
        } else {
            double v2BeforeAlter = -1.0;
            double v2AfterAlter = -1.0;
            bool altered = false;
            int rtBatches = 0;

            auto rtConn = QObject::connect(
                &bridge, &SimManager::realTimeDataBatchReceived, &app,
                [&](const std::vector<double>& times,
                    const std::vector<std::vector<double>>& values,
                    const QStringList& names) {
                    if (times.empty() || values.empty()) return;
                    ++rtBatches;
                    int v2Idx = -1;
                    for (int i = 0; i < names.size(); ++i) {
                        const QString n = names.at(i).trimmed().toLower();
                        if (n == "v(2)" || n == "2") { v2Idx = i; break; }
                    }
                    if (v2Idx >= 0 && v2Idx < static_cast<int>(values.back().size())) {
                        const double vNow = values.back()[static_cast<size_t>(v2Idx)];
                        if (!altered && times.back() >= 0.002) {
                            v2BeforeAlter = vNow;
                        } else if (altered) {
                            v2AfterAlter = vNow;
                        }
                    }
                });

            SimAnalysisConfig rtCfg;
            rtCfg.type = SimAnalysisType::RealTime;
            rtCfg.tStep = 5e-6;
            rtCfg.tStop = 100e-3;
            rtCfg.rtMaxTime = 0.015; // 15ms auto-pause (~3000 steps -> ~3s)
            const QString rtNetlist =
                "RealTime divider E2E\n"
                "V1 1 0 DC 10\n"
                "R1 1 2 1k\n"
                "R2 2 0 1k\n"
                "C1 2 0 0.1u\n"
                ".tran 5u 100m\n"
                ".end\n";

            bridge.runNgspiceSimulation(rtNetlist, rtCfg);
            if (!waitState(sim, SimulationState::Running, 10000)) {
                fprintf(stderr, "PHASE-4: RealTime run failed to enter Running\n");
                ok = false;
            } else {
                // Wait for steady-state ~5.0V before live alter
                waitUntil([&]() { return v2BeforeAlter > 0.0; }, 5000);
                // Live-alter R1 to 2k -> steady-state V(2) = 10 * 1k/(2k+1k) = 3.333V
                altered = true;
                sim.queueParameterUpdate("R1", 2000.0);
                // Wait for rtMaxTime (0.04s) auto-pause to stop the run automatically
                if (!waitUntil([&]() { return !bridge.isRunning(); }, 10000)) {
                    fprintf(stderr, "PHASE-4: rtMaxTime auto-pause did not stop RealTime run\n");
                    bridge.stopAll();
                    ok = false;
                }
                pumpMs(150);

                const auto exported = viewer->exportSignals();
                int v2Pts = 0, iV1Pts = 0;
                for (const auto& s : exported) {
                    if (s.name.compare("V(2)", Qt::CaseInsensitive) == 0) v2Pts = s.time.size();
                    if (s.name.compare("I(V1)", Qt::CaseInsensitive) == 0) iV1Pts = s.time.size();
                }
                fprintf(stderr, "PHASE-4: rtBatches=%d v2Before=%.3fV v2After=%.3fV viewerPts(V2=%d, IV1=%d)\n",
                        rtBatches, v2BeforeAlter, v2AfterAlter, v2Pts, iV1Pts);

                if (rtBatches < 1 || v2Pts < 5) {
                    fprintf(stderr, "PHASE-4: WaveformViewer did not receive live points\n");
                    ok = false;
                }
                if (std::fabs(v2BeforeAlter - 5.0) > 0.25) {
                    fprintf(stderr, "PHASE-4: expected V(2) ~5.0V before alter, got %.3fV\n", v2BeforeAlter);
                    ok = false;
                }
                if (std::fabs(v2AfterAlter - 3.333) > 0.25) {
                    fprintf(stderr, "PHASE-4: expected V(2) ~3.333V after live R1=2k alter, got %.3fV\n", v2AfterAlter);
                    ok = false;
                }

                // Stress clearResults() + immediate second RealTime run + stopAll()
                panel.clearResults();
                bridge.runNgspiceSimulation(rtNetlist, rtCfg);
                if (!waitState(sim, SimulationState::Running, 10000)) {
                    fprintf(stderr, "PHASE-4: second RealTime run after clearResults() failed to start\n");
                    ok = false;
                } else {
                    pumpMs(150);
                    bridge.stopAll();
                    if (!waitUntil([&]() { return !bridge.isRunning(); }, 10000)) {
                        fprintf(stderr, "PHASE-4: stopAll() on second RealTime run failed\n");
                        ok = false;
                    }
                }
            }
            QObject::disconnect(rtConn);
        }
    }

    if (errorSpy.count() > 0) {
        for (int i = 0; i < errorSpy.count(); ++i) {
            fprintf(stderr, "ERROR[%d]=%s\n", i, errorSpy.at(i).at(0).toString().toUtf8().constData());
        }
        ok = false;
    }

    QFile::remove(deckPath);
    QFile::remove(QDir::tempPath() + "/live_sim_e2e.raw");
    fprintf(stderr, "LIVE_SIM_E2E ok=%d\n", ok ? 1 : 0);
    return ok ? 0 : 2;
}
