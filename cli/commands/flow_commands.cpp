/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "flow_commands.h"
#include "common.h"
#include "../command_registry.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSaveFile>
#include <iostream>

namespace {

struct SubResult {
    int exitCode = -1;
    qint64 elapsedMs = 0;
    QString stdOut;
    QString stdErr;
};

SubResult runSelfViora(const QStringList& args, int timeoutMs = 120000) {
    QElapsedTimer timer;
    timer.start();
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("VIORA_NO_DAEMON", "1");
    env.insert("QT_QPA_PLATFORM", "offscreen");
    proc.setProcessEnvironment(env);
    proc.start(QCoreApplication::applicationFilePath(), args);
    if (!proc.waitForStarted(10000)) {
        return {-1, timer.elapsed(), QString(), "Failed to start viora subprocess"};
    }
    proc.closeWriteChannel();
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(3000);
        return {-1, timer.elapsed(), QString::fromUtf8(proc.readAllStandardOutput()),
                "Timed out waiting for viora subprocess"};
    }
    return {
        proc.exitCode(),
        timer.elapsed(),
        QString::fromUtf8(proc.readAllStandardOutput()),
        QString::fromUtf8(proc.readAllStandardError())
    };
}

QJsonObject extractLastJsonObj(const QString& text) {
    const QStringList lines = text.split('\n', Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString t = lines[i].trimmed();
        if (t.startsWith('{') && t.endsWith('}')) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(t.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                return doc.object();
            }
        }
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    return (err.error == QJsonParseError::NoError && doc.isObject()) ? doc.object() : QJsonObject();
}

class FlowCommand : public CLICommand {
public:
    QString name() const override { return "flow"; }
    QString description() const override {
        return "Run an end-to-end EDA pipeline: Schematic -> ERC -> SPICE Simulation -> PCB Init -> Autoroute -> DRC -> Export.";
    }
    bool requiresGuiApp() const override { return false; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption({"o", "out"}, "Output directory for pipeline artifacts", "dir", "./viora_flow_out"));
        parser.addOption(QCommandLineOption("template", "Generate schematic from a parametric template", "name"));
        parser.addOption(QCommandLineOption("param", "Template parameter key=val (repeatable)", "key=val"));
        parser.addOption(QCommandLineOption("spec", "Build schematic from a declarative JSON spec file", "spec.json"));
        parser.addOption(QCommandLineOption({"a", "analysis"}, "SPICE analysis type (op|tran|ac)", "type", "op"));
        parser.addOption(QCommandLineOption("step", "Transient step size (e.g. 10u)", "time", "100u"));
        parser.addOption(QCommandLineOption("stop", "Transient stop time (e.g. 5m)", "time", "10m"));
        parser.addOption(QCommandLineOption("board-size", "PCB board size WxH in mm (default 60x40)", "WxH", "60x40"));
        parser.addOption(QCommandLineOption("layers", "PCB copper layers (default 2)", "n", "2"));
        parser.addOption(QCommandLineOption("export-format", "PCB export format (gerber|pdf|step|pos)", "fmt", "gerber"));
        parser.addOption(QCommandLineOption("skip-erc", "Skip schematic ERC stage"));
        parser.addOption(QCommandLineOption("skip-sim", "Skip SPICE simulation stage"));
        parser.addOption(QCommandLineOption("skip-pcb", "Skip all PCB stages (init, autoroute, DRC, export)"));
        parser.addOption(QCommandLineOption("skip-route", "Skip PCB autoroute stage"));
        parser.addOption(QCommandLineOption("skip-drc", "Skip PCB DRC stage"));
        parser.addOption(QCommandLineOption("skip-export", "Skip PCB manufacturing export stage"));
        parser.addOption(QCommandLineOption("skip-render", "Skip schematic/PCB PNG rendering"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{
            {"args", QJsonArray{"[schematic.flxsch]"}},
            {"options", QJsonObject{
                {"out", "directory"}, {"template", "string"}, {"param", "array[key=val]"},
                {"spec", "spec.json"}, {"analysis", "op|tran|ac"}, {"step", "string"}, {"stop", "string"},
                {"board-size", "WxH"}, {"layers", "int"}, {"export-format", "gerber|pdf|step|pos"},
                {"skip-erc", "bool"}, {"skip-sim", "bool"}, {"skip-pcb", "bool"},
                {"skip-route", "bool"}, {"skip-drc", "bool"}, {"skip-export", "bool"},
                {"skip-render", "bool"}, {"json", "bool"}
            }}
        };
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{
            {"ok", "bool"},
            {"outDir", "string"},
            {"schematic", "string"},
            {"pcb", "string"},
            {"stages", "array[{stage, ok, elapsedMs, details}]"}
        };
    }

    int execute(const QStringList& args, const QCommandLineParser& parser) override {
        const QString outDir = QDir(parser.value("out").trimmed()).absolutePath();
        if (!QDir().mkpath(outDir)) {
            std::cerr << "Error: Failed to create output directory: " << outDir.toStdString() << std::endl;
            return 1;
        }

        const QString tmpl = parser.value("template").trimmed();
        const QString spec = parser.value("spec").trimmed();
        QString schematicPath = args.isEmpty() ? QString() : QFileInfo(args.first()).absoluteFilePath();

        if (tmpl.isEmpty() && spec.isEmpty() && schematicPath.isEmpty()) {
            std::cerr << "Usage: viora flow [schematic.flxsch | --template <name> | --spec <spec.json>] -o <outDir> [options]" << std::endl;
            return 1;
        }

        const QString rawBaseName = !tmpl.isEmpty() ? tmpl
                                  : !spec.isEmpty() ? QFileInfo(spec).completeBaseName()
                                                    : QFileInfo(schematicPath).completeBaseName();
        QString baseName = QFileInfo(rawBaseName).fileName();
        baseName.replace("..", "_");
        baseName.replace('/', '_');
        baseName.replace('\\', '_');
        if (baseName.isEmpty() || baseName == "." || baseName == "_") {
            baseName = "design";
        }

        QJsonArray stages;
        bool allOk = true;
        auto recordStage = [&](const QString& stageName, bool ok, qint64 ms, const QJsonObject& details) {
            QJsonObject s;
            s["stage"] = stageName;
            s["ok"] = ok;
            s["elapsedMs"] = ms;
            s["details"] = details;
            stages.append(s);
            if (!ok) allOk = false;
            if (!parser.isSet("json")) {
                printInfoStd(std::string(ok ? "[PASS] " : "[FAIL] ") + stageName.toStdString() +
                             " (" + std::to_string(ms) + " ms)");
            }
        };

        // Stage 1: Schematic creation (if --template or --spec)
        if (!tmpl.isEmpty()) {
            schematicPath = QDir(outDir).filePath(baseName + ".flxsch");
            QStringList cmd = {"schematic-template", tmpl, "-o", schematicPath, "--json"};
            for (const QString& p : parser.values("param")) {
                cmd << "--param" << p;
            }
            const auto r = runSelfViora(cmd);
            QJsonObject det = extractLastJsonObj(r.stdOut);
            if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
            recordStage("schematic-template", r.exitCode == 0, r.elapsedMs, det);
            if (r.exitCode != 0) goto finish;
        } else if (!spec.isEmpty()) {
            schematicPath = QDir(outDir).filePath(baseName + ".flxsch");
            const auto r = runSelfViora({"schematic-build", spec, "-o", schematicPath, "--json"});
            QJsonObject det = extractLastJsonObj(r.stdOut);
            if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
            recordStage("schematic-build", r.exitCode == 0, r.elapsedMs, det);
            if (r.exitCode != 0) goto finish;
        }

        // Stage 2: Schematic render + BOM + SPICE netlist export
        if (!parser.isSet("skip-render")) {
            const QString schPng = QDir(outDir).filePath(baseName + "_schematic.png");
            const auto r = runSelfViora({"schematic-render", schematicPath, schPng, "--json"});
            QJsonObject det = extractLastJsonObj(r.stdOut);
            if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
            recordStage("schematic-render", r.exitCode == 0, r.elapsedMs, det);
        }

        {
            const QString bomPath = QDir(outDir).filePath(baseName + "_bom.json");
            const auto r = runSelfViora({"schematic-bom", schematicPath, "--json"});
            QJsonObject det;
            bool bomOk = (r.exitCode == 0);
            if (bomOk) {
                QSaveFile f(bomPath);
                const QByteArray bytes = r.stdOut.toUtf8();
                if (!f.open(QIODevice::WriteOnly | QIODevice::Text) ||
                    f.write(bytes) != bytes.size() || !f.commit()) {
                    bomOk = false;
                    det["error"] = "Failed to write BOM file: " + f.errorString();
                } else {
                    det["file"] = bomPath;
                    det["componentCount"] = extractLastJsonObj(r.stdOut).value("components").toArray().size();
                }
            } else {
                det["stderr"] = r.stdErr.trimmed();
            }
            recordStage("schematic-bom", bomOk, r.elapsedMs, det);
        }

        // Stage 3: Schematic ERC
        if (!parser.isSet("skip-erc")) {
            const auto r = runSelfViora({"erc", schematicPath, "--json"});
            QJsonObject det = extractLastJsonObj(r.stdOut);
            det["exitCode"] = r.exitCode;
            recordStage("schematic-erc", r.exitCode == 0, r.elapsedMs, det);
        }

        // Stage 4: SPICE Simulation + Waveform Stats
        if (!parser.isSet("skip-sim")) {
            const QString analysis = parser.value("analysis").trimmed().toLower();
            QStringList simCmd = {"netlist-run", schematicPath, "-a", analysis, "--json"};
            if (analysis == "tran") {
                simCmd << "-s" << parser.value("step") << "-t" << parser.value("stop");
            }
            const auto r = runSelfViora(simCmd);
            QJsonObject simObj = extractLastJsonObj(r.stdOut);
            bool simOk = (r.exitCode == 0) && simObj.value("ok").toBool(false);
            QJsonObject det;
            det["analysis"] = analysis;
            det["netlistFile"] = simObj.value("file").toString();
            det["rawPath"] = simObj.value("rawPath").toString();
            if (simOk && !det["rawPath"].toString().isEmpty()) {
                const auto st = runSelfViora({"raw-stats", det["rawPath"].toString(), "--json"});
                if (st.exitCode == 0) {
                    det["stats"] = extractLastJsonObj(st.stdOut).value("stats").toArray();
                }
            } else {
                det["error"] = simObj.contains("error") ? simObj.value("error").toString() : r.stdErr.trimmed();
            }
            recordStage("spice-simulate", simOk, r.elapsedMs, det);
        }

        // Stage 5-8: PCB Flow (init -> autoroute -> DRC -> render -> export)
        if (!parser.isSet("skip-pcb")) {
            const QString pcbPath = QDir(outDir).filePath(baseName + ".pcb");
            QString width = "60", height = "40";
            const QStringList wh = parser.value("board-size").split('x', Qt::SkipEmptyParts);
            if (wh.size() == 2) {
                width = wh[0].trimmed();
                height = wh[1].trimmed();
            }
            const QString layers = parser.value("layers").trimmed();

            // 5. pcb-init
            {
                const auto r = runSelfViora({
                    "pcb-init", pcbPath,
                    "--schematic", schematicPath,
                    "--width", width,
                    "--height", height,
                    "--layers", layers,
                    "--json"
                });
                QJsonObject det = extractLastJsonObj(r.stdOut);
                det["pcb"] = pcbPath;
                if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
                recordStage("pcb-init", r.exitCode == 0, r.elapsedMs, det);
                if (r.exitCode != 0) goto finish;
            }

            // 6. pcb-autoroute
            if (!parser.isSet("skip-route")) {
                const auto r = runSelfViora({"pcb-autoroute", pcbPath, "-o", pcbPath, "--json"});
                QJsonObject det = extractLastJsonObj(r.stdOut);
                if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
                recordStage("pcb-autoroute", r.exitCode == 0, r.elapsedMs, det);
            }

            // 7. pcb-drc
            if (!parser.isSet("skip-drc")) {
                const auto r = runSelfViora({"pcb-drc", pcbPath, "--json"});
                QJsonObject det = extractLastJsonObj(r.stdOut);
                det["exitCode"] = r.exitCode;
                recordStage("pcb-drc", r.exitCode == 0, r.elapsedMs, det);
            }

            // 8. pcb-render
            if (!parser.isSet("skip-render")) {
                const QString pcbPng = QDir(outDir).filePath(baseName + "_pcb.png");
                const auto r = runSelfViora({"pcb-render", pcbPath, pcbPng, "--json"});
                QJsonObject det = extractLastJsonObj(r.stdOut);
                if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
                recordStage("pcb-render", r.exitCode == 0, r.elapsedMs, det);
            }

            // 9. pcb-export
            if (!parser.isSet("skip-export")) {
                const QString fmt = parser.value("export-format").trimmed().toLower();
                const QString expOut = QDir(outDir).filePath("export_" + fmt);
                if (!QDir().mkpath(expOut)) {
                    recordStage("pcb-export", false, 0, QJsonObject{{"error", "Failed to create export directory: " + expOut}});
                } else {
                    const auto r = runSelfViora({"pcb-export", pcbPath, "-f", fmt, "-o", expOut, "--json"});
                    QJsonObject det = extractLastJsonObj(r.stdOut);
                    det["format"] = fmt;
                    det["output"] = expOut;
                    if (r.exitCode != 0) det["stderr"] = r.stdErr.trimmed();
                    recordStage("pcb-export", r.exitCode == 0, r.elapsedMs, det);
                }
            }
        }

    finish:
        if (parser.isSet("json")) {
            QJsonObject out;
            out["ok"] = allOk;
            out["outDir"] = outDir;
            out["schematic"] = schematicPath;
            if (!parser.isSet("skip-pcb")) {
                out["pcb"] = QDir(outDir).filePath(baseName + ".pcb");
            }
            out["stages"] = stages;
            printJsonValue(out);
        } else {
            printInfoStd(std::string("Flow ") + (allOk ? "SUCCEEDED" : "COMPLETED WITH ERRORS") +
                         " -> " + outDir.toStdString());
        }
        return allOk ? 0 : 1;
    }
};

} // namespace

void registerFlowCommands() {
    CommandRegistry::instance().registerCommand(std::make_unique<FlowCommand>());
}
