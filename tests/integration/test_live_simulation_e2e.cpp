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

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QSignalSpy>
#include <QTimer>

#include "simulation_manager.h"
#include "simulator/bridge/sim_manager.h"
#include "simulator/core/sim_results.h"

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
    QCoreApplication app(argc, argv);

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
