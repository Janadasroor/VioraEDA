#include "extension_runner.h"
#include <QApplication>
#include <QDebug>
#include <QMetaObject>

namespace IDE {

static ExtensionRunner* s_runnerInstance = nullptr;
static QtMessageHandler s_originalHandler = nullptr;

static void ideMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& msg) {
    if (s_originalHandler) s_originalHandler(type, context, msg);

    if (s_runnerInstance && (type == QtDebugMsg || type == QtWarningMsg)) {
        QMetaObject::invokeMethod(s_runnerInstance, "outputReceived", Qt::QueuedConnection,
            Q_ARG(QString, msg));
    }
}

ExtensionRunner::ExtensionRunner(QObject* parent)
    : QObject(parent) {
    if (!s_runnerInstance) {
        s_originalHandler = qInstallMessageHandler(ideMessageHandler);
        s_runnerInstance = this;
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
