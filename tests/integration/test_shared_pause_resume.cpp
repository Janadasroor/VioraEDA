/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 *
 * Reproduces pause/resume/stop result delivery on the shared engine:
 * run a transient, halt it mid-run, resume to completion (raw must be
 * written, no errors), then run again and stop mid-run (partial raw must
 * still be written, no errors).
 */

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTimer>

#include "simulation_manager.h"

static bool waitState(SimulationManager& sim, SimulationState want, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (sim.state() == want) return true;
        QEventLoop tick;
        QTimer::singleShot(25, &tick, &QEventLoop::quit);
        tick.exec();
    }
    return sim.state() == want;
}

static bool waitFinishSpy(QSignalSpy& spy, int beforeCount, int timeoutMs) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < timeoutMs) {
        if (spy.count() > beforeCount) return true;
        QEventLoop tick;
        QTimer::singleShot(50, &tick, &QEventLoop::quit);
        tick.exec();
    }
    return spy.count() > beforeCount;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    auto& sim = SimulationManager::instance();
    if (!sim.isAvailable()) {
        fprintf(stderr, "Ngspice not available\n");
        return 1;
    }
    sim.initialize();

    const QString deckPath = QDir::tempPath() + "/pause_resume_raw.cir";
    {
        QFile f(deckPath);
        if (f.open(QIODevice::WriteOnly)) {
            // Nonlinear diode + 20k steps so bg_halt/stop always hit mid-run on fast Release CI,
            // while still completing in seconds locally and under sanitizers.
            f.write("Pause resume test\nV1 1 0 SIN(0 10 1k)\nD1 1 2 DMOD\nR1 2 3 1k\nC1 3 0 1u\n.model DMOD D(IS=1e-14 N=1)\n.tran 5u 100m\n.end\n");
            f.close();
        }
    }
    const QString rawPath = QDir::tempPath() + "/pause_resume_raw.raw";
    QFile::remove(rawPath);

    QSignalSpy errorSpy(&sim, &SimulationManager::errorOccurred);
    QSignalSpy rawSpy(&sim, &SimulationManager::rawResultsReady);
    QSignalSpy finishSpy(&sim, qOverload<>(&SimulationManager::simulationFinished));

    bool ok = true;

    // Phase A: run -> halt -> resume -> finish with raw, no errors.
    const int finishBeforeA = finishSpy.count();
    sim.runSimulation(deckPath, nullptr);
    if (!waitState(sim, SimulationState::Running, 15000)) {
        fprintf(stderr, "PHASE-A: never reached Running (state=%d)\n", static_cast<int>(sim.state()));
        ok = false;
    } else {
        // Give the ngspice bg thread a brief window to dispatch bg_run,
        // without sleeping long enough for the transient to finish on Release builds.
        QEventLoop spin;
        QTimer::singleShot(50, &spin, &QEventLoop::quit);
        spin.exec();
        sim.sendInternalCommand("bg_halt");
        if (!waitState(sim, SimulationState::Halted, 10000)) {
            fprintf(stderr, "PHASE-A: bg_halt did not park (state=%d)\n", static_cast<int>(sim.state()));
            ok = false;
        } else {
            sim.sendInternalCommand("bg_resume");
            if (!waitState(sim, SimulationState::Running, 10000)) {
                fprintf(stderr, "PHASE-A: bg_resume did not resume (state=%d)\n", static_cast<int>(sim.state()));
                ok = false;
            }
        }
    }
    const int finishedA = waitFinishSpy(finishSpy, finishBeforeA, 150000) ? 1 : 0;
    const int rawsA = rawSpy.count();
    const qint64 sizeA = QFileInfo(rawPath).exists() ? QFileInfo(rawPath).size() : 0;
    fprintf(stderr, "PHASE-A: finished=%d rawResults=%d rawBytes=%lld errors=%d\n",
            finishedA, rawsA, static_cast<long long>(sizeA), static_cast<int>(errorSpy.count()));
    if (finishedA < 1 || rawsA < 1 || sizeA <= 0) ok = false;

    // Phase B: run -> stop mid-run -> partial raw still written, no errors.
    const int errsBefore = errorSpy.count();
    const int rawsBefore = rawSpy.count();
    const int finishBeforeB = finishSpy.count();
    QFile::remove(rawPath);
    sim.runSimulation(deckPath, nullptr);
    if (!waitState(sim, SimulationState::Running, 15000)) {
        fprintf(stderr, "PHASE-B: never reached Running\n");
        ok = false;
    } else {
        QEventLoop tick;
        QTimer::singleShot(50, &tick, &QEventLoop::quit);
        tick.exec();
        sim.stopSimulation();
    }
    waitFinishSpy(finishSpy, finishBeforeB, 60000);
    const int rawsB = rawSpy.count() - rawsBefore;
    const qint64 sizeB = QFileInfo(rawPath).exists() ? QFileInfo(rawPath).size() : 0;
    fprintf(stderr, "PHASE-B: rawResults=%d rawBytes=%lld errors=%d\n",
            rawsB, static_cast<long long>(sizeB), static_cast<int>(errorSpy.count() - errsBefore));
    if (rawsB < 1 || sizeB <= 0) ok = false;

    const int totalErrs = errorSpy.count();
    for (int i = 0; i < totalErrs; ++i) {
        fprintf(stderr, "ERROR[%d]=%s\n", i, errorSpy.at(i).at(0).toString().toUtf8().constData());
    }
    if (totalErrs > 0) ok = false;

    QFile::remove(deckPath);
    QFile::remove(rawPath);
    fprintf(stderr, "RESULT ok=%d\n", ok ? 1 : 0);
    return ok ? 0 : 2;
}
