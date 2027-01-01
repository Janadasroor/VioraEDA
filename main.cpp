/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "ui/splash_screen.h"
#include "theme_manager.h"
#include "recent_projects.h"
#include "ws_server.h"
#include "schematic/editor/schematic_editor.h"
#include "schematic/ui/netlist_editor.h"
#include "ui/csv_viewer.h"
#include "ui/project_manager.h"
#include "ui/app_command_server.h"
#include "config_manager.h"
#include "symbols/symbol_editor.h"
#include "schematic/factories/schematic_item_registry.h"
#include "schematic/tools/schematic_tool_registry_builtin.h"
#include "symbols/symbol_library.h"
#include "simulator/bridge/model_library_manager.h"
#include "pcb/editor/mainwindow.h"
#include "viora_ide/viora_ide_window.h"
#include "pcb/factories/pcb_item_registry.h"
#include "pcb/tools/pcb_tool_registry_builtin.h"
#include "footprints/footprint_library.h"
#include "core/settings_dialog.h"
#include "core/pcb_sync_dialog.h"
#include "simulator/bridge/sim_manager.h"
#include "schematic/analysis/sim_schematic_bridge.h"
#include "schematic/dialogs/spice_subcircuit_import_dialog.h"
#include "schematic/dialogs/subcircuit_picker_dialog.h"
#include "schematic/items/avr_microcontroller_item.h"
#include "footprints/footprint_editor.h"
#include "pcb/ui/pcb_3d_window.h"
#include "pcb/items/component_item.h"

#include "core/update_checker.h"

#include <QIcon>
#include <QApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QLocalServer>

#include <QLocalSocket>
#include <QFileInfo>
#include <QFile>
#include <QTextStream>
#include <QtConcurrent/QtConcurrent>
#include <QTimer>
#include <QFuture>
#include <QMessageBox>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSocketNotifier>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOffscreenSurface>
#include <QSurfaceFormat>
#include <csignal>

#ifndef _WIN32
#include <unistd.h>
#include <fcntl.h>
#include <cerrno>
#else
#include <windows.h>
#include <shlobj.h>
#include <QSettings>
#endif

extern void initEmbeddedPython();
extern void shutdownEmbeddedPython();

#ifndef _WIN32
static int sigFd[2] = {-1, -1};

static void sigIntHandler(int) {
    const int savedErrno = errno;
    const char c = 1;
    if (sigFd[1] != -1) {
        ssize_t written = ::write(sigFd[1], &c, sizeof(c));
        (void)written;
    }
    errno = savedErrno;
}
#else
static QApplication* g_app = nullptr;
static BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    if (ctrlType == CTRL_C_EVENT && g_app) {
        QMetaObject::invokeMethod(g_app, "quit", Qt::QueuedConnection);
        return TRUE;
    }
    return FALSE;
}

static void ensureWindowsFileAssociations(bool force = false) {
    QString appExe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    if (appExe.isEmpty() || !QFile::exists(appExe)) return;
    QString appDir = QFileInfo(appExe).absolutePath();

    QSettings checkReg("HKEY_CURRENT_USER\\Software\\Classes\\.flxsch\\PersistentHandler", QSettings::NativeFormat);
    QString currentHandler = checkReg.value(".").toString();
    if (!force && currentHandler == "{5e941d80-bf96-11cd-b579-08002b30bfeb}") {
        return; // Already registered
    }

    struct FileTypeAssoc {
        const char* ext;
        const char* progId;
        const char* desc;
        const char* contentType;
    };

    const FileTypeAssoc assocs[] = {
        { ".flxsch",    "VioraEDA.Schematic.1",  "VioraEDA Schematic Document", "application/x-viora-schematic" },
        { ".fluxsch",   "VioraEDA.Schematic.1",  "VioraEDA Schematic Document", "application/x-viora-schematic" },
        { ".flxpcb",    "VioraEDA.PCB.1",        "VioraEDA PCB Layout Document", "application/x-viora-pcb" },
        { ".cir",       "VioraEDA.Netlist.1",    "SPICE Netlist Document",       "text/plain" },
        { ".sp",        "VioraEDA.Netlist.1",    "SPICE Netlist Document",       "text/plain" },
        { ".asc",       "VioraEDA.Schematic.1",  "Schematic Document",           "text/plain" },
        { ".kicad_sch", "VioraEDA.Schematic.1",  "Schematic Document",           "text/plain" },
        { ".kicad_pcb", "VioraEDA.PCB.1",        "PCB Layout Document",          "text/plain" },
    };

    QString openCmd = QString("\"%1\" \"%2\"").arg(appExe, "%1");

    for (const auto& a : assocs) {
        QString progKey = QString("HKEY_CURRENT_USER\\Software\\Classes\\%1").arg(a.progId);
        QSettings regProg(progKey, QSettings::NativeFormat);
        regProg.setValue(".", a.desc);
        regProg.setValue("FriendlyTypeName", a.desc);
        regProg.setValue("DefaultIcon/.", QString("%1,0").arg(appExe));
        regProg.setValue("shell/open/command/.", openCmd);
        regProg.setValue("shell/open/FriendlyAppName", "VioraEDA Suite");

        QString extKey = QString("HKEY_CURRENT_USER\\Software\\Classes\\%1").arg(a.ext);
        QSettings regExt(extKey, QSettings::NativeFormat);
        regExt.setValue(".", a.progId);
        regExt.setValue("Content Type", a.contentType);
        regExt.setValue("PerceivedType", "document");
        regExt.setValue(QString("OpenWithProgids/%1").arg(a.progId), "");
        regExt.setValue("PersistentHandler/.", "{5e941d80-bf96-11cd-b579-08002b30bfeb}");
    }

    QSettings regApp("HKEY_CURRENT_USER\\Software\\Classes\\Applications\\VioraEDA.exe", QSettings::NativeFormat);
    regApp.setValue("FriendlyAppName", "VioraEDA Suite");
    regApp.setValue("shell/open/command/.", openCmd);
    for (const auto& a : assocs) {
        regApp.setValue(QString("SupportedTypes/%1").arg(a.ext), "");
    }

    QSettings regAppPath("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\VioraEDA.exe", QSettings::NativeFormat);
    regAppPath.setValue(".", appExe);
    regAppPath.setValue("Path", QString("%1").arg(appDir));

    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSHNOWAIT, nullptr, nullptr);
}
#endif

extern "C" {
#include "ui/python_hooks.h"
}

#include <iostream>
#include <QStandardPaths>

// Probe the actual OpenGL renderer. Under remote-desktop / headless sessions Qt
// falls back to a software OpenGL implementation (e.g. "GDI Generic",
// "llvmpipe", "Microsoft Basic Render Driver"). The QtQuick scene graph
// (Gemini panel's QQuickWidget) crashes under that software GL, so it must be
// switched to the software scene-graph backend instead of forcing OpenGL.
static bool isSoftwareOpenGl() {
    QOpenGLContext ctx;
    QSurfaceFormat fmt;
    fmt.setVersion(2, 1);
    ctx.setFormat(fmt);
    if (!ctx.create()) {
        // No GL context at all -> treat as software so we fall back gracefully.
        return true;
    }
    QOffscreenSurface surf;
    surf.setFormat(fmt);
    surf.create();
    if (!ctx.makeCurrent(&surf)) {
        return true;
    }
    const GLubyte* raw = ctx.functions()->glGetString(GL_RENDERER);
    bool software = true;
    if (raw) {
        const QString renderer = QString::fromLatin1(reinterpret_cast<const char*>(raw));
        const QString lower = renderer.toLower();
        // Explicitly known software renderers (GDI Generic / llvmpipe /
        // swiftshader / basic render driver / softpipe / virgl).
        software = lower.contains("gdi generic") ||
                   lower.contains("llvmpipe") ||
                   lower.contains("swiftshader") ||
                   lower.contains("basic render") ||
                   lower.contains("softpipe") ||
                   lower.contains("virgl") ||
                   lower.contains("software");
    }
    ctx.doneCurrent();
    return software;
}

static void saveCurrentSession(void* excluding) {
    QStringList openFiles;
    QString activePcbFile;
    SchematicEditor* lastSch = nullptr;
    MainWindow* lastPcb = nullptr;

    QWidget* excludingWidget = static_cast<QWidget*>(excluding);

    for (auto w : QApplication::topLevelWidgets()) {
        if (w == excludingWidget) continue;
        if (w->isVisible()) {
            if (auto* sch = qobject_cast<SchematicEditor*>(w)) {
                lastSch = sch;
                for (int i = 0; i < sch->tabCount(); ++i) {
                    QString path = sch->tabFilePath(i);
                    if (!path.isEmpty()) openFiles.append(path);
                }
            }
            if (auto* pcb = qobject_cast<MainWindow*>(w)) {
                lastPcb = pcb;
                activePcbFile = pcb->currentFilePath();
            }
        }
    }

    // If no other schematic editor is open, fall back to the one being closed so
    // its session (open tabs) is still restored on the next launch.
    if (!lastSch && excludingWidget) {
        if (auto* sch = qobject_cast<SchematicEditor*>(excludingWidget)) {
            lastSch = sch;
            for (int i = 0; i < sch->tabCount(); ++i) {
                QString path = sch->tabFilePath(i);
                if (!path.isEmpty()) openFiles.append(path);
            }
        }
    }

    ConfigManager::instance().setToolProperty("SchematicEditor", "openFiles", openFiles);
    ConfigManager::instance().setToolProperty("SchematicEditor", "windowOpen", lastSch != nullptr);
    if (lastSch) {
        ConfigManager::instance().setToolProperty("SchematicEditor", "activeTabIndex", lastSch->currentTabIndex());
        ConfigManager::instance().saveWindowState("SchematicEditor", lastSch->saveGeometry(), lastSch->saveState());
    } else {
        ConfigManager::instance().setToolProperty("SchematicEditor", "openFiles", QStringList());
    }

    ConfigManager::instance().setToolProperty("PCBEditor", "openFile", activePcbFile);
    ConfigManager::instance().setToolProperty("PCBEditor", "windowOpen", lastPcb != nullptr);
    if (lastPcb) {
        ConfigManager::instance().saveWindowState("PCBEditor", lastPcb->saveGeometry(), lastPcb->saveState());
    }
}

static QElapsedTimer s_bootTimer;
static void logMilestone(const char* name) {
    fprintf(stderr, "[Startup Profile] %s: %lld ms\n", name, s_bootTimer.elapsed());
    fflush(stderr);
    qDebug("[Startup Profile] %s: %lld ms", name, s_bootTimer.elapsed());
}

int main(int argc, char *argv[])
{
    s_bootTimer.start();
    // Early exit for --help and --version to avoid QApplication + ngspice/Python init
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--help" || a == "-h") {
            std::cout << "VioraEDA - Electronic Design Automation Suite" << std::endl;
            std::cout << "Usage: VioraEDA [options] [file]" << std::endl;
            std::cout << "Options:" << std::endl;
            std::cout << "  --help, -h     Show this help" << std::endl;
            std::cout << "  --version, -V  Show version" << std::endl;
            std::cout << std::endl;
            std::cout << "If a .flxsch or .pcb file is specified, it is opened on startup." << std::endl;
            std::cout.flush();
            std::_Exit(0);
        }
        if (a == "--version" || a == "-V") {
            std::cout << "VioraEDA 0.2.0-beta" << std::endl;
            std::cout.flush();
            std::_Exit(0);
        }
        if (a == "--register-associations") {
#if defined(_WIN32) || defined(_WIN64)
            ensureWindowsFileAssociations(true);
            std::cout << "VioraEDA Windows file associations registered successfully." << std::endl;
            std::cout.flush();
            std::_Exit(0);
#endif
        }
    }

    // Do not force ASAN_OPTIONS in production startup; honor caller environment.

#if defined(_WIN32) || defined(_WIN64)
    if (GetSystemMetrics(SM_REMOTESESSION) != 0) {
        qputenv("QT_OPENGL", "software");
        qputenv("QT_RHI_BACKEND", "software");
        qputenv("QSG_RHI_BACKEND", "software");
        QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    } else {
        qputenv("QT_OPENGL", "desktop");
        qputenv("QT_RHI_BACKEND", "opengl");
        qputenv("QSG_RHI_BACKEND", "opengl");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    }
#endif

    // High-DPI Display Scaling Attributes
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling, true);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps, true);
#endif

    QApplication a(argc, argv);
    QApplication::setApplicationName("VioraEDA");
    QApplication::setApplicationVersion("0.2.0-beta");

#if defined(_WIN32) || defined(_WIN64)
    ensureWindowsFileAssociations();
#endif


    // Register callback for dynamic session saving
    ConfigManager::setSessionSaveCallback(saveCurrentSession);

    // MANDATORY: Setup custom simulation engine environment BEFORE any engine code is loaded
    QString appDataPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (appDataPath.isEmpty()) {
        appDataPath = QDir::homePath() + "/.viospice";
    }
    QDir().mkpath(appDataPath);

    qputenv("SPICE_SCRIPTS", appDataPath.toUtf8());
    qputenv("SPICE_LIB_DIR", appDataPath.toUtf8());

    a.setApplicationName("VioraEDA");
    a.setOrganizationName("VIO");
    a.setWindowIcon(QIcon(":/icons/viora_eda_logo.png"));

    // Apply dark theme and application palette early to prevent white flashes on Windows native windows
    ThemeManager::instance();

    SplashScreen* splash = new SplashScreen();
    splash->show();
    splash->setStatus("Initializing Embedded Python Environment...");
    splash->setProgress(1, 100);
    QCoreApplication::processEvents();

    initEmbeddedPython();

    QString serverName = "VioraEDA_instance_server";
    QString fileToOpen;
    bool openVioraIde = false;
    QString projectPath;
    QString extensionPath;
    for (int i = 1; i < argc; ++i) {
        QString arg = argv[i];
        if (arg == "--ide") {
            openVioraIde = true;
        } else if (arg == "--project" && i + 1 < argc) {
            projectPath = QFileInfo(argv[++i]).absoluteFilePath();
            openVioraIde = true;
        } else if (arg == "--extension" && i + 1 < argc) {
            extensionPath = QFileInfo(argv[++i]).absoluteFilePath();
            openVioraIde = true;
        } else if (!arg.startsWith("-")) {
            fileToOpen = QFileInfo(arg).absoluteFilePath();
        }
    }

    QLocalServer* server = new QLocalServer(&a);
    {
        QLocalSocket probe;
        probe.connectToServer(serverName);
        if (!probe.waitForConnected(150)) {
            QLocalServer::removeServer(serverName);
        } else {
            probe.disconnectFromServer();
        }
    }
    if (!server->listen(serverName)) {
        qWarning() << "[Startup] Failed to listen on local server" << serverName << ":" << server->errorString();
    }

    // Connect Library Progress Signals to Splash Screen
    QObject::connect(&FootprintLibraryManager::instance(), &FootprintLibraryManager::progressUpdated,
                     splash, [splash](const QString& status, int val, int total) {
                         splash->setStatus(status);
                         if (total > 0) splash->setProgress(20 + (val * 30 / total), 100);
                     });

    QObject::connect(&ModelLibraryManager::instance(), &ModelLibraryManager::progressUpdated,
                     splash, [splash](const QString& status, int val, int total) {
                         splash->setStatus(status);
                         if (total > 0) splash->setProgress(50 + (val * 35 / total), 100);
                     });

    splash->setStatus("Registering Built-In Component Registries...");
    splash->setProgress(15, 100);

    SchematicItemRegistry::registerBuiltInItems();
    SchematicToolRegistryBuiltIn::registerBuiltInTools();
    SimSchematicBridge::registerWithSimManager();

    {
        SymbolEditor::HostCallbacks symCallbacks;
        symCallbacks.findSubcircuitPins = [](const QString& modelName) -> QStringList {
            QStringList pins;
            const SimSubcircuit* sub = ModelLibraryManager::instance().findSubcircuit(modelName);
            if (!sub) return pins;
            for (const std::string& pin : sub->pinNames) {
                pins << QString::fromStdString(pin);
            }
            return pins;
        };
        symCallbacks.findLibraryPath = [](const QString& modelName) -> QString {
            return ModelLibraryManager::instance().findLibraryPath(modelName);
        };
        symCallbacks.pickSubcircuit = [](const QString& currentModel, const QStringList& symbolPins,
                                         QWidget* parent, SymbolEditor::PickedSubcircuit& out) -> bool {
            SubcircuitPickerDialog dlg(currentModel, symbolPins, parent);
            if (dlg.exec() != QDialog::Accepted) return false;
            out.modelName = dlg.selectedModel();
            out.subcktPins = dlg.selectedSubcktPins();
            out.suggestedMapping = dlg.selectedSuggestedMapping();
            out.applySmartMap = dlg.applySmartMapRequested();
            out.applyByOrder = dlg.applyByOrderRequested();
            return true;
        };
        symCallbacks.importSubcircuit = [](const QString& projectKey, QWidget* parent,
                                           SymbolEditor::ImportedSubcircuit& out) -> bool {
            SpiceSubcircuitImportDialog dlg(projectKey, QString(), parent);
            if (dlg.exec() != QDialog::Accepted) return false;
            const auto res = dlg.result();
            out.subcktName = res.subcktName;
            out.relativeIncludePath = res.relativeIncludePath;
            out.pins = res.pins;
            out.pinMappings.clear();
            for (const auto& m : res.pinMappings) {
                SymbolEditor::ImportedSubcircuit::PinMapping pm;
                pm.subcktPin = m.subcktPin;
                pm.symbolPinName = m.symbolPinName;
                pm.symbolPinNumber = m.symbolPinNumber;
                out.pinMappings.append(pm);
            }
            return true;
        };
        symCallbacks.placeInSchematic = [](const SymbolDefinition& def) -> bool {
            for (QWidget* widget : QApplication::topLevelWidgets()) {
                if (auto* sch = qobject_cast<SchematicEditor*>(widget)) {
                    sch->onPlaceSymbolInSchematic(def);
                    sch->show();
                    sch->raise();
                    sch->activateWindow();
                    return true;
                }
            }
            return false;
        };
        symCallbacks.avrMcuPreviewPins = [](const QString& mcuModel) -> QList<SymbolEditor::HostCallbacks::AvrPreviewPin> {
            using AvrPinKind = SymbolEditor::HostCallbacks::AvrPreviewPin::Kind;
            QList<SymbolEditor::HostCallbacks::AvrPreviewPin> out;
            const auto& mcuDb = AvrMicrocontrollerItem::mcuDatabase();
            if (!mcuDb.contains(mcuModel)) return out;
            for (const auto& pin : mcuDb[mcuModel].pins) {
                SymbolEditor::HostCallbacks::AvrPreviewPin pp;
                pp.name = pin.name;
                if (pin.dir == AvrPinDef::Power) pp.kind = AvrPinKind::Power;
                else if (pin.dir == AvrPinDef::Ground) pp.kind = AvrPinKind::Ground;
                else if (pin.dir == AvrPinDef::AnalogInOut) pp.kind = AvrPinKind::Analog;
                else pp.kind = AvrPinKind::Digital;
                out.append(pp);
            }
            return out;
        };
        SymbolEditor::setHostCallbacks(std::move(symCallbacks));
    }

    {
        FootprintEditor::Preview3DCallbacks fp3dCallbacks;
        fp3dCallbacks.openOrRefresh = [](FootprintEditor* editor, const QString& previewName,
                                         const QString& displayName, bool showBottomCopper) {
            if (!editor) return;
            QGraphicsScene* scene = editor->preview3DScene();
            if (!scene) {
                scene = new QGraphicsScene(editor);
                editor->setPreview3DScene(scene);
            } else {
                scene->clear();
            }

            auto* comp = new ComponentItem(QPointF(0, 0), previewName);
            comp->setName(previewName);
            comp->setModelPath(QString());
            comp->setModelOffset(QVector3D(0.0f, 0.0f, 0.0f));
            comp->setModelRotation(QVector3D(0.0f, 0.0f, 0.0f));
            comp->setModelScale3D(QVector3D(1.0f, 1.0f, 1.0f));
            comp->setModelScale(1.0);
            scene->addItem(comp);

            auto* win = qobject_cast<PCB3DWindow*>(editor->preview3DWindow().data());
            if (!win) {
                win = new PCB3DWindow(scene, editor);
                win->setAttribute(Qt::WA_DeleteOnClose, false);
                editor->setPreview3DWindow(win);
            }
            win->setWindowTitle(QString("Footprint 3D Preview - %1").arg(displayName));
            win->setSubstrateAlpha(1.0f);
            win->setComponentAlpha(1.0f);
            win->setShowCopper(true);
            win->setShowBottomCopper(showBottomCopper);
            win->updateView();
            win->show();
            win->raise();
            win->activateWindow();
        };
        fp3dCallbacks.setShowBottomCopper = [](FootprintEditor* editor, bool showBottomCopper) {
            if (!editor) return;
            if (auto* win = qobject_cast<PCB3DWindow*>(editor->preview3DWindow().data())) {
                win->setShowBottomCopper(showBottomCopper);
            }
        };
        FootprintEditor::setPreview3DCallbacks(std::move(fp3dCallbacks));
    }

    SettingsDialog::setLibraryReloadCallback([]() {
        SymbolLibraryManager::instance().reloadUserLibraries();
        ModelLibraryManager::instance().reload();
    });
    PCBSyncDialog::setFootprintPadCountCallback([](const QString& name) -> int {
        auto& lib = FootprintLibraryManager::instance();
        if (!lib.hasFootprint(name)) return -1;
        const auto fp = lib.findFootprint(name);
        int padCount = 0;
        for (const auto& prim : fp.primitives()) {
            if (prim.type == Flux::Model::FootprintPrimitive::Pad) {
                ++padCount;
            }
        }
        return padCount;
    });
    PCBItemRegistry::registerBuiltInItems();
    PCBToolRegistryBuiltIn::registerBuiltInTools();

    splash->setStatus("Loading Footprint Libraries...");
    splash->setProgress(20, 100);
    FootprintLibraryManager::instance();

    splash->setStatus("Indexing SPICE Models & Subcircuits...");
    splash->setProgress(50, 100);
    ModelLibraryManager::instance();

    splash->setStatus("Starting UI Services...");
    splash->setProgress(85, 100);
    if (ConfigManager::instance().isFeatureEnabled("ui_command_server", true)) {
        int port = ConfigManager::instance().toolProperty("Connectivity", "Port", 18790).toInt();
        UICommandServer::instance().start(port);
    }
    logMilestone("UI Command Server Ready");

    splash->setStatus("Restoring Workspace Session...");
    splash->setProgress(95, 100);





    QMetaObject::invokeMethod(qApp, [splash, fileToOpen, openVioraIde, projectPath, extensionPath]() {
        if (openVioraIde) {
            auto* ide = new IDE::VioraIdeWindow();
            ide->setAttribute(Qt::WA_DeleteOnClose);
            if (!extensionPath.isEmpty()) {
                ide->openVioraDirectory(extensionPath);
            } else if (!projectPath.isEmpty()) {
                ide->openVioraDirectory(projectPath);
            } else if (!fileToOpen.isEmpty()) {
                ide->openFile(fileToOpen);
            }
            ide->show();
            ThemeManager::applyTitlebarTheme(ide, true);
        } else if (!fileToOpen.isEmpty()) {
            if (fileToOpen.endsWith(".flux", Qt::CaseInsensitive)) {
                // Open .flux files in VioraIDE
                auto* ide = new IDE::VioraIdeWindow();
                ide->setAttribute(Qt::WA_DeleteOnClose);
                ide->openFile(fileToOpen);
                ide->show();
                ThemeManager::applyTitlebarTheme(ide, true);
            } else if (fileToOpen.endsWith(".pcb", Qt::CaseInsensitive) || 
                       fileToOpen.endsWith(".flxpcb", Qt::CaseInsensitive) ||
                       fileToOpen.endsWith(".kicad_pcb", Qt::CaseInsensitive)) {
                // Open .pcb / .flxpcb / .kicad_pcb files in PCB Editor MainWindow
                MainWindow* pcb = new MainWindow();
                pcb->setAttribute(Qt::WA_DeleteOnClose);
                pcb->openFile(fileToOpen);
                pcb->show();
                ThemeManager::applyTitlebarTheme(pcb, true);
            } else {
                SchematicEditor* sch = new SchematicEditor();
                sch->setAttribute(Qt::WA_DeleteOnClose);
                sch->openFile(fileToOpen);
                sch->show();
                ThemeManager::applyTitlebarTheme(sch, true);
            }
        } else {
            ProjectManager* pm = new ProjectManager;
            pm->setAttribute(Qt::WA_DeleteOnClose);
            pm->show();
            ThemeManager::applyTitlebarTheme(pm, true);

            // Process events so ProjectManager window paints its dark UI immediately
            QApplication::processEvents();

            // Defer secondary editor restoration to next event cycle to prevent main event loop starvation
            QTimer::singleShot(20, pm, [pm]() {
                // Restore previously open schematic editor (sets project context too)
                pm->restoreSchematicEditorWindow();

                // Restore previously open PCB editor
                bool pcbOpen = ConfigManager::instance().toolProperty("PCBEditor", "windowOpen", false).toBool();
                if (pcbOpen) {
                    MainWindow* pcb = new MainWindow();
                    pcb->setAttribute(Qt::WA_DeleteOnClose);
                    QString lastPcb = ConfigManager::instance().toolProperty("PCBEditor", "openFile").toString();
                    if (!lastPcb.isEmpty()) {
                        if (QFile::exists(lastPcb)) {
                            pcb->openFile(lastPcb);
                        } else {
                            QFileInfo fi(lastPcb);
                            pcb->setProjectContext(fi.completeBaseName(), fi.absolutePath());
                        }
                    }
                    pcb->show();
                    ThemeManager::applyTitlebarTheme(pcb, true);
                }
            });
        }
        logMilestone("Main Window Visible & Session Restored");
        splash->deleteLater();

        auto *checker = new UpdateChecker("0.1", qApp);
        QObject::connect(checker, &UpdateChecker::updateAvailable,
                         [](const QString &ver, const QString &url) {
            qDebug() << "Update available:" << ver << url;
            if (auto *w = qApp->activeWindow()) {
                if (auto *sb = w->findChild<QStatusBar*>()) {
                    sb->showMessage(
                        QStringLiteral("VioraEDA v%1 is available (you have v0.1) — %2")
                            .arg(ver, url), 15000);
                }
            }
        });
        checker->checkAsync();
    }, Qt::QueuedConnection);

    // Graceful Ctrl+C handling
#ifndef _WIN32
    // POSIX: non-blocking close-on-exec self-pipe to event loop via QSocketNotifier
    if (pipe(sigFd) == 0) {
        for (int i = 0; i < 2; ++i) {
            int flags = fcntl(sigFd[i], F_GETFL, 0);
            if (flags != -1) fcntl(sigFd[i], F_SETFL, flags | O_NONBLOCK);
            int fdFlags = fcntl(sigFd[i], F_GETFD, 0);
            if (fdFlags != -1) fcntl(sigFd[i], F_SETFD, fdFlags | FD_CLOEXEC);
        }
        auto *sn = new QSocketNotifier(sigFd[0], QSocketNotifier::Read, &a);
        QObject::connect(sn, &QSocketNotifier::activated, &a, [&a, sn]() {
            sn->setEnabled(false);
            char tmp[16];
            while (::read(sigFd[0], tmp, sizeof(tmp)) > 0) {}
            a.quit();
        });
        struct sigaction sa{};
        sa.sa_handler = sigIntHandler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        sigaction(SIGINT, &sa, nullptr);
    }
#else
    // Windows: use SetConsoleCtrlHandler
    g_app = &a;
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#endif

    int exitCode = a.exec();

    // Save session state BEFORE closing windows — only currently open files are saved
    for (auto w : QApplication::topLevelWidgets()) {
        if (auto* sch = qobject_cast<SchematicEditor*>(w)) {
            QStringList openFiles;
            for (int i = 0; i < sch->tabCount(); ++i) {
                QString path = sch->tabFilePath(i);
                if (!path.isEmpty()) openFiles.append(path);
            }
            ConfigManager::instance().setToolProperty("SchematicEditor", "openFiles", openFiles);
            ConfigManager::instance().setToolProperty("SchematicEditor", "activeTabIndex", sch->currentTabIndex());
            ConfigManager::instance().saveWindowState("SchematicEditor", sch->saveGeometry(), sch->saveState());
        }
        if (auto* pcb = qobject_cast<MainWindow*>(w)) {
            ConfigManager::instance().setToolProperty("PCBEditor", "openFile", pcb->currentFilePath());
            ConfigManager::instance().saveWindowState("PCBEditor", pcb->saveGeometry(), pcb->saveState());
        }
    }

    qDebug() << "Closing all windows...";
    for (auto w : QApplication::topLevelWidgets()) {
        w->close();
    }

    // Process events to let deleteLater() run for WA_DeleteOnClose widgets
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();

    SchematicToolRegistryBuiltIn::cleanup();
    shutdownEmbeddedPython();
#ifndef _WIN32
    if (sigFd[0] != -1) { ::close(sigFd[0]); sigFd[0] = -1; }
    if (sigFd[1] != -1) { ::close(sigFd[1]); sigFd[1] = -1; }
#endif
    return exitCode;
}
