/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PYTHON_SCRIPT_MANAGER_H
#define PYTHON_SCRIPT_MANAGER_H

#include <QObject>
#include <QString>
#include <QProcess>
#include <QVariantMap>

/**
 * @brief Manages Python script execution for the VioraEDA plugin system.
 */
class PythonScriptManager : public QObject {
    Q_OBJECT
public:
    explicit PythonScriptManager(QObject* parent = nullptr);
    static PythonScriptManager& instance();

    // New JSON-based signature
    Q_INVOKABLE void runScript(const QString& scriptName, const QVariantMap& args);
    
    // Legacy/Convenience signature
    Q_INVOKABLE void runScript(const QString& scriptName, const QStringList& args = {});

    static QString getPythonExecutable();
    static QString getPythonRoot();
    static QProcessEnvironment getConfiguredEnvironment();
    static QString getScriptsDir();

Q_SIGNALS:
    // New Signal Names
    void outputReceived(const QString& output);
    void errorOccurred(const QString& error);
    void finished(int exitCode);

    // Legacy Aliases for compatibility
    void scriptOutput(const QString& output);
    void scriptError(const QString& error);
    void scriptFinished(int exitCode);
};

#endif // PYTHON_SCRIPT_MANAGER_H
