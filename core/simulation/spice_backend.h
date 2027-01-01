/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SPICE_BACKEND_H
#define SPICE_BACKEND_H

#include <QString>
#include <mutex>

#ifdef HAVE_NGSPICE
#include <ngspice/sharedspice.h>
#endif

namespace Flux {

class SpiceBackend {
public:
    static SpiceBackend& instance();

    bool initialize(SendChar* cbChar, SendStat* cbStat, ControlledExit* cbExit,
                    SendData* cbData, SendInitData* cbInitData, BGThreadRunning* cbRunning,
                    void* userData);
    
    int execute(const QString& command);
    int loadCircuit(char** deck);
    
    bool isPaused() const;
    void* resolveSymbol(const char* name);
    bool isInitialized() const { return m_initialized.load(); }
    void setInitialized(bool val) { m_initialized.store(val); }

private:
    SpiceBackend();
    std::atomic<bool> m_initialized{false};
    mutable std::mutex m_mutex;
    using IsPausedFn = bool (*)();
    mutable std::atomic<IsPausedFn> m_isPausedFn{nullptr};
};

} // namespace Flux

#endif // SPICE_BACKEND_H
