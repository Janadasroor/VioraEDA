/* Copyright 2026 Janada Sroor
 SPDX-License-Identifier: Apache-2.0
 http://www.apache.org/licenses/LICENSE-2.0
 Licensed under the Apache License, Version 2.0 (the "License");
 you may not use this file except in compliance with the License.
 You may obtain a copy of the License at
     http://www.apache.org/licenses/LICENSE-2.0
 Unless required by applicable law or agreed to in writing, software
 distributed under the License is distributed on an "AS IS" BASIS,
 WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 See the License for the specific language governing permissions and
 limitations under the License. */

#include "jit_context_manager.h"
#include <QDebug>

namespace Flux {

static QString cleanId(const QString& id) {
    QString s = id.trimmed();
    bool changed = true;
    while (changed) {
        changed = false;
        if (s.startsWith('"') && s.endsWith('"')) {
            s = s.mid(1, s.length() - 2).trimmed();
            changed = true;
        } else if (s.startsWith('\'') && s.endsWith('\'')) {
            s = s.mid(1, s.length() - 2).trimmed();
            changed = true;
        }
    }
    return s;
}

static std::vector<double> g_simValues;
static std::mutex g_simMutex;

JITContextManager& JITContextManager::instance() {
    static JITContextManager inst;
    return inst;
}

bool JITContextManager::compileAndLoad(const QString& id, const QString& source, QMap<int, QString>& errors) {
    Q_UNUSED(id);
    Q_UNUSED(source);
    errors[0] = "FluxScript has been removed from VioraEDA; use native SPICE B-sources or SystemVerilog (.sv) blocks.";
    Q_EMIT compilationFinished(false, errors[0]);
    return false;
}

void JITContextManager::reset() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_interpreterFunctions.clear();
    m_blockInputs.clear();
    m_currentPinMap.clear();
    m_lastResults = nullptr;
}

void JITContextManager::setPinMapping(const QMap<QString, QString>& mapping) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_currentPinMap = mapping;
}

void JITContextManager::setInputPinMapping(const QString& id, const QStringList& pins) {
    std::lock_guard<std::mutex> lock(m_mutex);
    QStringList cleaned;
    for (const auto& p : pins) cleaned << cleanId(p);
    m_blockInputs[cleanId(id)] = cleaned;
}

QStringList JITContextManager::getInputPinMapping(const QString& id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_blockInputs.value(cleanId(id));
}

void JITContextManager::setSimulationResults(const SimResults* results) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_lastResults = results;
}

const SimResults* JITContextManager::getSimulationResults() const {
    return m_lastResults;
}

void JITContextManager::logMessage(const QString& msg) {
    qDebug() << "[BehavioralRegistry] logMessage:" << msg;
    Q_EMIT scriptOutput(msg);
}

void* JITContextManager::getFunctionAddress(const QString& id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_interpreterFunctions.find(id);
    if (it != m_interpreterFunctions.end()) return it.value();
    const QString cleaned = cleanId(id);
    for (auto i = m_interpreterFunctions.begin(); i != m_interpreterFunctions.end(); ++i) {
        if (i.key().compare(id, Qt::CaseInsensitive) == 0 ||
            cleanId(i.key()).compare(cleaned, Qt::CaseInsensitive) == 0) {
            return i.value();
        }
    }
    return nullptr;
}

void JITContextManager::registerInterpreterFunc(const QString& id, void* func) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_interpreterFunctions[id] = func;
}

void* JITContextManager::findSymbol(const QString& name) {
    return getFunctionAddress(name);
}

double JITContextManager::getVoltage(double namePtr) {
    Q_UNUSED(namePtr);
    return 0.0;
}

double JITContextManager::getCurrent(double namePtr) {
    Q_UNUSED(namePtr);
    return 0.0;
}

double JITContextManager::runUpdate(const QString& id, double time, const std::vector<double>& inputs) {
    void* func = getFunctionAddress(id);
    if (func) {
        using UpdateFunc = double (*)(double, const double*);
        return reinterpret_cast<UpdateFunc>(func)(time, inputs.data());
    }
    return 0.0;
}

void JITContextManager::setSimulationData(const std::vector<double>& values) {
    std::lock_guard<std::mutex> lock(g_simMutex);
    g_simValues = values;
}

} // namespace Flux
