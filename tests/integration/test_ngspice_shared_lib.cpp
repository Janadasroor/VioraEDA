/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QTimer>
#include <QSignalSpy>

#include "simulation_manager.h"

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);

    auto& sim = SimulationManager::instance();
    
    if (!sim.isAvailable()) {
        qCritical() << "Ngspice not available (HAVE_NGSPICE not defined)";
        return 1;
    }

    qDebug() << "Initializing Ngspice...";
    sim.initialize();

    // Create a simple netlist with .cir suffix so engine raw-file replacement matches reliably
    QTemporaryFile netlistFile(QDir::tempPath() + "/viora_ngspice_test_XXXXXX.cir");
    if (!netlistFile.open()) {
        qCritical() << "Failed to create temporary netlist file";
        return 1;
    }

    QString netlistContent = 
        "Test RC circuit\n"
        "V1 1 0 10\n"
        "R1 1 2 1k\n"
        "C1 2 0 1u\n"
        ".tran 50u 10m\n"
        ".end\n";

    if (netlistFile.write(netlistContent.toUtf8()) <= 0) {
        qCritical() << "Failed to write temporary netlist file";
        return 1;
    }
    netlistFile.flush();
    QString netlistPath = netlistFile.fileName();
    netlistFile.close();

    qDebug() << "Running simulation with netlist:" << netlistPath;
    
    QSignalSpy startedSpy(&sim, &SimulationManager::simulationStarted);
    QSignalSpy finishedSpy(&sim, qOverload<>(&SimulationManager::simulationFinished));
    QSignalSpy outputSpy(&sim, &SimulationManager::outputReceived);

    sim.runSimulation(netlistPath);

    // Wait for simulation to finish (with timeout)
    QTimer timer;
    timer.setSingleShot(true);
    QEventLoop loop;
    QObject::connect(&sim, qOverload<>(&SimulationManager::simulationFinished), &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(60000); // 60 seconds timeout
    loop.exec();

    if (startedSpy.count() == 0) {
        qCritical() << "Simulation never emitted simulationStarted!";
        return 1;
    }
    if (finishedSpy.count() == 0) {
        qCritical() << "Simulation timed out!";
        return 1;
    }
    if (outputSpy.count() == 0) {
        qCritical() << "Simulation produced no output messages!";
        return 1;
    }

    qDebug() << "Simulation finished successfully!";
    qDebug() << "Received" << outputSpy.count() << "output messages.";

    // Check if raw file was created and is non-empty
    QString rawPath = netlistPath;
    if (rawPath.endsWith(".cir", Qt::CaseInsensitive)) {
        rawPath.chop(4);
        rawPath += ".raw";
    } else {
        rawPath += ".raw";
    }

    QFileInfo rawInfo(rawPath);
    if (!rawInfo.exists() || rawInfo.size() == 0) {
        qCritical() << "Raw output file missing or empty at expected path:" << rawPath;
        return 1;
    }
    qDebug() << "Raw output file created:" << rawPath << "(" << rawInfo.size() << "bytes)";
    QFile::remove(rawPath);

    return 0;
}
