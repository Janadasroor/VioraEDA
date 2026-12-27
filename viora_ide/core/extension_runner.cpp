#include "extension_runner.h"
#include <QApplication>
#include <QDebug>
#include <QMetaObject>
#include <mutex>

namespace IDE {

static std::mutex s_runnerMutex;
static ExtensionRunner* s_runnerInstance = nullptr;
static QtMessageHandler s_originalHandler = nullptr;

static void ideMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& msg) {
    QtMessageHandler origHandler = nullptr;
    {
        std::lock_guard<std::mutex> lock(s_runnerMutex);
        origHandler = s_originalHandler;
    }
    if (origHandler) origHandler(type, context, msg);

    if (type == QtDebugMsg || type == QtWarningMsg) {
        std::lock_guard<std::mutex> lock(s_runnerMutex);
        if (s_runnerInstance) {
            QMetaObject::invokeMethod(s_runnerInstance, "outputReceived", Qt::QueuedConnection,
                Q_ARG(QString, msg));
        }
    }
}

ExtensionRunner::ExtensionRunner(QObject* parent)
    : QObject(parent) {
    std::lock_guard<std::mutex> lock(s_runnerMutex);
    if (!s_runnerInstance) {
        s_runnerInstance = this;
        s_originalHandler = qInstallMessageHandler(ideMessageHandler);
    }
}

ExtensionRunner::~ExtensionRunner() {
    std::lock_guard<std::mutex> lock(s_runnerMutex);
    if (s_runnerInstance == this) {
        qInstallMessageHandler(s_originalHandler);
        s_originalHandler = nullptr;
        s_runnerInstance = nullptr;
    }
}

bool ExtensionRunner::runSource(const QString& source, const QString& extensionDir) {
    Q_UNUSED(source);
    Q_UNUSED(extensionDir);
    errorReceived("FluxScript extensions have been removed; migrate extensions to Python (main.py).");
    runFinished(false);
    return false;
}

void ExtensionRunner::stop() {
    if (!m_running) return;
    m_running = false;
    outputReceived("Extension stopped.");
    runFinished(false);
}

void ExtensionRunner::parseAndHighlightErrors(const QString& error) {
    errorReceived(error);
}

} // namespace IDE
