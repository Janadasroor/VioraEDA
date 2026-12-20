/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef JIT_CONTEXT_MANAGER_H
#define JIT_CONTEXT_MANAGER_H

#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <mutex>
#include <vector>

class SimResults;

namespace Flux {

/**
 * @brief Lightweight callback registry for ngspice's viospice_jit code model.
 *
 * Historically wrapped the LLVM-backed FluxScript JIT; now stores only
 * interpreter/trampoline function pointers registered by SlangManager and
 * TrampolineManager without requiring LLVM or FluxScript.
 */
class JITContextManager : public QObject {
    Q_OBJECT
public:
    static JITContextManager& instance();

    /**
     * @brief Kept for API compatibility; FluxScript compilation has been removed.
     * Always returns false and populates errors[0] with migration guidance.
     */
    bool compileAndLoad(const QString& id, const QString& source, QMap<int, QString>& errors);

    /**
     * @brief Executes a registered callback by ID.
     */
    double runUpdate(const QString& id, double time, const std::vector<double>& inputs);

    /**
     * @brief Returns the raw function pointer for a registered callback ID.
     */
    void* getFunctionAddress(const QString& id);

    /**
     * @brief Registers a behavioral/RTL callback function pointer by ID.
     * Used by the SlangManager/TrampolineManager pipeline for viospice_jit.
     */
    void registerInterpreterFunc(const QString& id, void* func);

    /**
     * @brief Alias lookup kept for API compatibility (delegates to getFunctionAddress).
     */
    void* findSymbol(const QString& name);

    /**
     * @brief Clears all registered callbacks and pin mappings.
     */
    void reset();

    void setPinMapping(const QMap<QString, QString>& mapping);
    void setInputPinMapping(const QString& id, const QStringList& pins);
    QStringList getInputPinMapping(const QString& id);

    void logMessage(const QString& msg);

    static double getVoltage(double namePtr);
    static double getCurrent(double namePtr);
    static void setSimulationData(const std::vector<double>& values);

    void setSimulationResults(const SimResults* results);
    const SimResults* getSimulationResults() const;

Q_SIGNALS:
    void compilationFinished(bool success, QString message);
    void scriptOutput(const QString& message);

private:
    JITContextManager() = default;
    ~JITContextManager() override = default;

    QMap<QString, void*> m_interpreterFunctions;
    QMap<QString, QStringList> m_blockInputs;
    QMap<QString, QString> m_currentPinMap;
    const SimResults* m_lastResults = nullptr;
    std::mutex m_mutex;
};

} // namespace Flux

#endif // JIT_CONTEXT_MANAGER_H
