/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "python_script_manager.h"
#include <QCoreApplication>
#include <QDir>
#include "../../../core/project/config_manager.h"
#include <QFile>
#include <QProcess>
#include <QDebug>
#include <QStandardPaths>
#include <QJsonDocument>
#include <QJsonObject>

PythonScriptManager::PythonScriptManager(QObject *parent) : QObject(parent) {}

PythonScriptManager& PythonScriptManager::instance() {
    static PythonScriptManager inst;
    return inst;
}

QString PythonScriptManager::getScriptsDir() {
    QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates = {
        QDir(appDir).absoluteFilePath("../python/scripts"),
        QDir(appDir).absoluteFilePath("../../python/scripts"),
        QDir::current().absoluteFilePath("python/scripts")
    };

    for (const QString& cand : candidates) {
        if (QDir(cand).exists()) {
            return QDir(cand).absolutePath();
        }
    }
    return QDir(appDir).absoluteFilePath("python/scripts");
}

QString PythonScriptManager::getPythonExecutable() {
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList candidates;
    
#ifdef Q_OS_WIN
    candidates << QDir(appDir).absoluteFilePath("../python/qml/venv/Scripts/python.exe");
    candidates << QDir(appDir).absoluteFilePath("python/qml/venv/Scripts/python.exe");
    candidates << QStringLiteral("python.exe");
    candidates << QStringLiteral("python");
#else
    candidates << QDir(appDir).absoluteFilePath("../python/qml/venv/bin/python");
    candidates << QDir(appDir).absoluteFilePath("python/qml/venv/bin/python");
    candidates << QStringLiteral("python3");
    candidates << QStringLiteral("python");
#endif

    for (const QString& candidate : candidates) {
        if (!candidate.contains(QDir::separator())) {
            // It's a command name, not a path
            return candidate;
        }
        if (QFile::exists(candidate)) {
            return candidate;
        }
    }
#ifdef Q_OS_WIN
    return QStringLiteral("python.exe");
#else
    return QStringLiteral("python3");
#endif
}

QString PythonScriptManager::getPythonRoot() {
    return QDir(getScriptsDir()).absoluteFilePath("..");
}

QProcessEnvironment PythonScriptManager::getConfiguredEnvironment() {
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QString pyRoot = getPythonRoot();
    QString currentPath = env.value("PYTHONPATH");
    if (currentPath.isEmpty()) {
        env.insert("PYTHONPATH", pyRoot);
    } else {
        env.insert("PYTHONPATH", pyRoot + QDir::listSeparator() + currentPath);
    }
    
    QString sitePkgs = QDir(pyRoot).absoluteFilePath("site-packages");
    if (QDir(sitePkgs).exists()) {
        QString path = env.value("PYTHONPATH");
        env.insert("PYTHONPATH", sitePkgs + QDir::listSeparator() + path);
    }

    QString apiKey = ConfigManager::instance().geminiApiKey();
    if (!apiKey.isEmpty()) {
        env.insert("GEMINI_API_KEY", apiKey);
    }
    return env;
}

void PythonScriptManager::runScript(const QString &scriptName, const QVariantMap &args) {
    QString scriptPath = QDir(getScriptsDir()).absoluteFilePath(scriptName);
    if (!QFile::exists(scriptPath)) {
        emit errorOccurred(QString("Script not found: %1").arg(scriptPath));
        emit scriptError(QString("Script not found: %1").arg(scriptPath));
        return;
    }

    QStringList processArgs;
    processArgs << scriptPath;
    
    if (!args.isEmpty()) {
        QJsonDocument doc = QJsonDocument::fromVariant(args);
        processArgs << QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
    }

    QProcess *process = new QProcess(this);
    process->setProcessEnvironment(getConfiguredEnvironment());
    
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process]() {
        QString out = QString::fromUtf8(process->readAllStandardOutput());
        emit outputReceived(out);
        emit scriptOutput(out);
    });

    connect(process, &QProcess::readyReadStandardError, this, [this, process]() {
        QString err = QString::fromUtf8(process->readAllStandardError());
        emit errorOccurred(err);
        emit scriptError(err);
    });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        if (exitStatus == QProcess::CrashExit) {
            emit errorOccurred("Process crashed");
            emit scriptError("Process crashed");
        }
        emit finished(exitCode);
        emit scriptFinished(exitCode);
        process->deleteLater();
    });

    process->start(getPythonExecutable(), processArgs);
}

void PythonScriptManager::runScript(const QString &scriptName, const QStringList &args) {
    QString scriptPath = QDir(getScriptsDir()).absoluteFilePath(scriptName);
    if (!QFile::exists(scriptPath)) {
        emit errorOccurred(QString("Script not found: %1").arg(scriptPath));
        emit scriptError(QString("Script not found: %1").arg(scriptPath));
        return;
    }

    QStringList processArgs;
    processArgs << scriptPath << args;

    QProcess *process = new QProcess(this);
    process->setProcessEnvironment(getConfiguredEnvironment());
    
    connect(process, &QProcess::readyReadStandardOutput, this, [this, process]() {
        QString out = QString::fromUtf8(process->readAllStandardOutput());
        emit outputReceived(out);
        emit scriptOutput(out);
    });

    connect(process, &QProcess::readyReadStandardError, this, [this, process]() {
        QString err = QString::fromUtf8(process->readAllStandardError());
        emit errorOccurred(err);
        emit scriptError(err);
    });

    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
        if (exitStatus == QProcess::CrashExit) {
            emit errorOccurred("Process crashed");
            emit scriptError("Process crashed");
        }
        emit finished(exitCode);
        emit scriptFinished(exitCode);
        process->deleteLater();
    });

    process->start(getPythonExecutable(), processArgs);
}
