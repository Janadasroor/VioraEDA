/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "mcp_command.h"
#include "common.h"
#include "../command_registry.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

QJsonObject propStr(const QString& desc) {
    return QJsonObject{{"type", "string"}, {"description", desc}};
}

QJsonObject propNum(const QString& desc) {
    return QJsonObject{{"type", "number"}, {"description", desc}};
}

QJsonObject propBool(const QString& desc) {
    return QJsonObject{{"type", "boolean"}, {"description", desc}};
}

QJsonObject propObj(const QString& desc) {
    return QJsonObject{{"type", "object"}, {"description", desc}};
}

QJsonObject makeTool(const QString& name, const QString& desc,
                     const QJsonObject& properties, const QStringList& required = {}) {
    QJsonObject schema;
    schema["type"] = "object";
    schema["properties"] = properties;
    if (!required.isEmpty()) {
        QJsonArray reqArr;
        for (const QString& r : required) reqArr.append(r);
        schema["required"] = reqArr;
    }
    return QJsonObject{
        {"name", name},
        {"description", desc},
        {"inputSchema", schema}
    };
}

QJsonArray buildMcpToolsList() {
    QJsonArray tools;
    tools.append(makeTool(
        "schematic_parts",
        "List or search available VioraEDA schematic component types, pins, and default values.",
        QJsonObject{{"search", propStr("Optional case-insensitive filter (e.g. resistor, transistor, voltage)")}}));

    tools.append(makeTool(
        "schematic_new",
        "Create a new empty VioraEDA schematic (.flxsch) file with title block metadata.",
        QJsonObject{
            {"file", propStr("Output .flxsch file path")},
            {"title", propStr("Project/sheet title")},
            {"author", propStr("Designer name")},
            {"page", propStr("Page size: A4, A3, or Letter")}
        },
        {"file"}));

    tools.append(makeTool(
        "schematic_add",
        "Add a component to an existing schematic file.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"type", propStr("Component type or alias (e.g. resistor, capacitor, vdc, vsine, npn, nmos, avr)")},
            {"ref", propStr("Reference designator (e.g. R1, U1)")},
            {"value", propStr("Component value (e.g. 10k, 5V, 100nF)")},
            {"at", propStr("Position as 'x,y' (auto-placed if omitted)")},
            {"rot", propNum("Rotation in degrees (0, 90, 180, 270)")},
            {"footprint", propStr("Optional PCB footprint name")},
            {"model", propStr("Optional SPICE model name")}
        },
        {"file", "type"}));

    tools.append(makeTool(
        "schematic_connect",
        "Connect two component pins with an orthogonal wire and optional net label.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"from", propStr("Source pin endpoint 'REF.PIN' (e.g. V1.1)")},
            {"to", propStr("Target pin endpoint 'REF.PIN' (e.g. R1.1)")},
            {"style", propStr("Routing style: auto (A* obstacle-avoiding, default), ortho-h, ortho-v, or direct")},
            {"net", propStr("Optional net name to label the wire")}
        },
        {"file", "from", "to"}));

    tools.append(makeTool(
        "schematic_label",
        "Attach a named net label or power symbol (e.g. GND, VCC, VOUT) to a component pin.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"pin", propStr("Pin endpoint 'REF.PIN' (e.g. V1.2)")},
            {"net", propStr("Net or power name (e.g. GND, VCC, VOUT)")},
            {"power", propBool("Force PowerItem symbol when supported (auto for GND)")}
        },
        {"file", "pin", "net"}));

    tools.append(makeTool(
        "schematic_edit",
        "Modify value, reference, position, rotation, footprint, or SPICE model of an existing component.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"ref", propStr("Existing component reference (e.g. R1)")},
            {"value", propStr("New component value")},
            {"rename", propStr("New reference designator")},
            {"move", propStr("New position 'x,y'")},
            {"rot", propNum("New rotation in degrees")},
            {"footprint", propStr("New PCB footprint")},
            {"model", propStr("New SPICE model")}
        },
        {"file", "ref"}));

    tools.append(makeTool(
        "schematic_rm",
        "Remove a component from a schematic by reference designator.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"ref", propStr("Component reference to remove")}
        },
        {"file", "ref"}));

    tools.append(makeTool(
        "schematic_build",
        "Build a complete schematic from a declarative JSON circuit-as-code spec object with A* obstacle-avoiding wiring, MST multi-pin net wiring, signal-flow auto-layout, and optional ERC, PNG render, SPICE netlist, and simulation.",
        QJsonObject{
            {"spec", propObj("Circuit spec object with title, components[], wires[], nets{}, directives[], optional wireNets/autoLayout")},
            {"out", propStr("Output .flxsch file path")},
            {"wire_nets", propBool("Route real A* orthogonal wires + junction dots across all pins in each non-power net")},
            {"auto_layout", propBool("Auto-place components left-to-right by signal flow with routing channels")},
            {"erc", propBool("Run ERC after building")},
            {"render", propStr("Optional output PNG path (returned as base64 image)")},
            {"netlist", propStr("Optional output SPICE .cir path")},
            {"simulate", propBool("Run SPICE simulation after building and return stats")},
            {"analysis", propStr("Analysis type for simulate: op, tran, or ac")},
            {"step", propStr("Transient step size (e.g. 10u)")},
            {"stop", propStr("Transient stop time (e.g. 5m)")}
        },
        {"spec", "out"}));

    tools.append(makeTool(
        "schematic_template",
        "Generate a parametric circuit schematic from a built-in engineering template (voltage-divider, rc-lowpass, rlc-bandpass, bjt-led, opamp-inv, avr-minimal, buck-converter, hbridge-spwm, classd-amp) or list available templates.",
        QJsonObject{
            {"list", propBool("If true, list all available templates and defaults")},
            {"template", propStr("Template name (e.g. voltage-divider, rc-lowpass, opamp-inv, buck-converter)")},
            {"out", propStr("Output .flxsch file path")},
            {"params", propObj("Key/value template parameters (e.g. {\"vin\": \"12\", \"vout\": \"3.3\"})")},
            {"erc", propBool("Run ERC after generating")},
            {"render", propStr("Optional output PNG path (returned as base64 image)")},
            {"simulate", propBool("Run SPICE simulation after generating")},
            {"analysis", propStr("Analysis type for simulate: op, tran, or ac")}
        }));

    tools.append(makeTool(
        "schematic_query",
        "Query components, pins, and electrical nets in a .flxsch schematic.",
        QJsonObject{{"file", propStr("Path to .flxsch file")}},
        {"file"}));

    tools.append(makeTool(
        "schematic_erc",
        "Run Electrical Rules Check (ERC) on a .flxsch schematic.",
        QJsonObject{{"file", propStr("Path to .flxsch file")}},
        {"file"}));

    tools.append(makeTool(
        "schematic_netlist",
        "Generate SPICE (.cir) or FluxJSON netlist from a .flxsch schematic.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"format", propStr("Output format: spice or json")},
            {"analysis", propStr("Analysis type: op, tran, or ac")},
            {"out", propStr("Optional output file path")}
        },
        {"file"}));

    tools.append(makeTool(
        "schematic_render",
        "Render a .flxsch schematic to a PNG image and return it inline as an MCP image.",
        QJsonObject{
            {"file", propStr("Path to .flxsch file")},
            {"out", propStr("Output PNG file path")},
            {"scale", propNum("Render scale factor (default 4)")}
        },
        {"file", "out"}));

    tools.append(makeTool(
        "schematic_bom",
        "Generate a Bill of Materials (BOM) from a .flxsch schematic.",
        QJsonObject{{"file", propStr("Path to .flxsch file")}},
        {"file"}));

    tools.append(makeTool(
        "simulate",
        "Run headless VioMATRIXC SPICE simulation on a .flxsch schematic or .cir netlist and return signal statistics.",
        QJsonObject{
            {"file", propStr("Path to .flxsch or .cir file")},
            {"analysis", propStr("Analysis type: op, tran, or ac (default op)")},
            {"step", propStr("Transient step size (e.g. 10u)")},
            {"stop", propStr("Transient stop time (e.g. 5m)")}
        },
        {"file"}));

    tools.append(makeTool(
        "pcb_init",
        "Initialize a .pcb layout from a .flxsch schematic.",
        QJsonObject{
            {"out", propStr("Output .pcb file path")},
            {"schematic", propStr("Source .flxsch file path")},
            {"width", propNum("Board width in mm (default 60)")},
            {"height", propNum("Board height in mm (default 40)")},
            {"layers", propNum("Copper layer count (default 2)")}
        },
        {"out", "schematic"}));

    tools.append(makeTool(
        "pcb_render",
        "Render a .pcb layout to a PNG image and return it inline as an MCP image.",
        QJsonObject{
            {"file", propStr("Path to .pcb file")},
            {"out", propStr("Output PNG file path")}
        },
        {"file", "out"}));

    tools.append(makeTool(
        "eda_flow",
        "Run the complete end-to-end VioraEDA pipeline: Schematic -> Render -> BOM -> ERC -> SPICE Simulation -> PCB Init -> Autoroute -> DRC -> Manufacturing Export.",
        QJsonObject{
            {"schematic", propStr("Existing .flxsch file path (mutually exclusive with template/spec)")},
            {"template", propStr("Parametric template name")},
            {"params", propObj("Key/value template parameters")},
            {"spec", propStr("Path to declarative JSON circuit spec file")},
            {"out", propStr("Output directory for all generated artifacts")},
            {"analysis", propStr("SPICE analysis type: op, tran, or ac")},
            {"board_size", propStr("PCB size 'WxH' in mm (default 60x40)")},
            {"export_format", propStr("Export format: gerber, pdf, step, or pos")},
            {"skip_pcb", propBool("Skip PCB stages")},
            {"skip_sim", propBool("Skip SPICE simulation")}
        },
        {"out"}));

    return tools;
}

struct ExecOut {
    int exitCode = -1;
    QString stdOut;
    QString stdErr;
};

ExecOut execVioraCli(const QStringList& args, const QByteArray& stdIn = QByteArray(), int timeoutMs = 120000) {
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("VIORA_NO_DAEMON", "1");
    env.insert("QT_QPA_PLATFORM", "offscreen");
    proc.setProcessEnvironment(env);
    proc.start(QCoreApplication::applicationFilePath(), args);
    if (!proc.waitForStarted(10000)) {
        return {-1, QString(), "Failed to start viora subprocess"};
    }
    if (!stdIn.isEmpty()) {
        proc.write(stdIn);
    }
    proc.closeWriteChannel();
    if (!proc.waitForFinished(timeoutMs)) {
        proc.kill();
        proc.waitForFinished(3000);
        return {-1, QString::fromUtf8(proc.readAllStandardOutput()), "Timed out waiting for viora subprocess"};
    }
    return {
        proc.exitCode(),
        QString::fromUtf8(proc.readAllStandardOutput()),
        QString::fromUtf8(proc.readAllStandardError())
    };
}

QJsonObject extractLastJsonLine(const QString& text) {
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
    return QJsonObject();
}

QJsonObject mcpError(const QString& msg) {
    return QJsonObject{
        {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", msg}}}},
        {"isError", true}
    };
}

bool isSafeCliToken(const QString& v) {
    return !v.isEmpty() && !v.startsWith('-') && !v.contains(QChar('\0'));
}

// Resolve a user-supplied path and verify it stays within an allowed root
// (workspace cwd, optional VIORA_MCP_ROOT, or system temp dir).
bool resolveConfinedPath(const QString& raw, QString& outPath, QString& errOut) {
    if (raw.isEmpty() || raw.startsWith('-') || raw.contains(QChar('\0'))) {
        errOut = "Invalid path argument: " + raw;
        return false;
    }
    const QString abs = QDir::isAbsolutePath(raw)
        ? QDir::cleanPath(raw)
        : QDir::cleanPath(QDir::current().absoluteFilePath(raw));
    // Walk up to the nearest existing ancestor to resolve symlinks safely.
    QFileInfo probe(abs);
    QString suffix;
    while (!probe.exists() && probe.absoluteFilePath() != probe.absolutePath()) {
        suffix = suffix.isEmpty() ? probe.fileName() : (probe.fileName() + "/" + suffix);
        probe.setFile(probe.absolutePath());
    }
    const QString baseCanon = probe.exists() ? probe.canonicalFilePath() : probe.absoluteFilePath();
    const QString resolved = suffix.isEmpty() ? baseCanon : QDir::cleanPath(baseCanon + "/" + suffix);

    auto isWithinRoot = [&](const QString& rootPath) -> bool {
        if (rootPath.isEmpty()) return false;
        const QString canon = QDir(rootPath).canonicalPath();
        if (canon.isEmpty()) return false;
        const QString prefix = canon.endsWith('/') ? canon : (canon + '/');
        return resolved == canon || resolved.startsWith(prefix);
    };

    const QString envRoot = qEnvironmentVariable("VIORA_MCP_ROOT");
    const bool allowed = (!envRoot.isEmpty() && isWithinRoot(envRoot)) ||
                         isWithinRoot(QDir::currentPath()) ||
                         isWithinRoot(QDir::tempPath());
    if (!allowed) {
        errOut = "Path escapes allowed workspace root: " + raw;
        return false;
    }
    outPath = resolved;
    return true;
}

QJsonObject handleToolCall(const QString& toolName, const QJsonObject& args) {
    QStringList cliArgs;
    QByteArray stdIn;
    QString imagePath;
    QString err;

    auto requirePath = [&](const QString& key, QString& dst) -> bool {
        if (!resolveConfinedPath(args.value(key).toString(), dst, err)) {
            return false;
        }
        return true;
    };
    auto addOptStr = [&](const QString& flag, const QString& key) -> bool {
        if (args.contains(key) && !args.value(key).toString().isEmpty()) {
            const QString val = args.value(key).toString();
            if (val.contains(QChar('\0'))) {
                err = "Invalid NUL byte in option: " + key;
                return false;
            }
            cliArgs << flag << val;
        }
        return true;
    };
    auto addOptPath = [&](const QString& flag, const QString& key) -> bool {
        if (args.contains(key) && !args.value(key).toString().isEmpty()) {
            QString safePath;
            if (!resolveConfinedPath(args.value(key).toString(), safePath, err)) {
                return false;
            }
            cliArgs << flag << safePath;
        }
        return true;
    };
    auto addOptNum = [&](const QString& flag, const QString& key) {
        if (args.contains(key) && !args.value(key).isNull()) {
            cliArgs << flag << QString::number(args.value(key).toDouble());
        }
    };
    auto addOptBool = [&](const QString& flag, const QString& key) {
        if (args.value(key).toBool(false)) {
            cliArgs << flag;
        }
    };

    if (toolName == "schematic_parts") {
        cliArgs << "schematic-parts";
        if (args.contains("search") && !args.value("search").toString().isEmpty()) {
            const QString q = args.value("search").toString();
            if (!isSafeCliToken(q)) return mcpError("Invalid search argument");
            cliArgs << "--" << q;
        }
        cliArgs << "--json";
    } else if (toolName == "schematic_new") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        cliArgs << "schematic-new" << file;
        if (!addOptStr("--title", "title") || !addOptStr("--author", "author") || !addOptStr("--page", "page"))
            return mcpError(err);
        cliArgs << "--json";
    } else if (toolName == "schematic_add") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString type = args.value("type").toString();
        if (!isSafeCliToken(type)) return mcpError("Invalid component type");
        cliArgs << "schematic-add" << file << type;
        if (!addOptStr("--ref", "ref") || !addOptStr("--value", "value") || !addOptStr("--at", "at") ||
            !addOptStr("--footprint", "footprint") || !addOptStr("--model", "model"))
            return mcpError(err);
        addOptNum("--rot", "rot");
        cliArgs << "--json";
    } else if (toolName == "schematic_connect") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString from = args.value("from").toString();
        const QString to = args.value("to").toString();
        if (!isSafeCliToken(from) || !isSafeCliToken(to)) return mcpError("Invalid pin identifier");
        cliArgs << "schematic-connect" << file << from << to;
        if (!addOptStr("--style", "style") || !addOptStr("--net", "net")) return mcpError(err);
        cliArgs << "--json";
    } else if (toolName == "schematic_label") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString pin = args.value("pin").toString();
        const QString net = args.value("net").toString();
        if (!isSafeCliToken(pin) || !isSafeCliToken(net)) return mcpError("Invalid pin/net identifier");
        cliArgs << "schematic-label" << file << pin << net;
        addOptBool("--power", "power");
        cliArgs << "--json";
    } else if (toolName == "schematic_edit") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString ref = args.value("ref").toString();
        if (!isSafeCliToken(ref)) return mcpError("Invalid component ref");
        cliArgs << "schematic-edit" << file << ref;
        if (!addOptStr("--value", "value") || !addOptStr("--rename", "rename") || !addOptStr("--move", "move") ||
            !addOptStr("--footprint", "footprint") || !addOptStr("--model", "model"))
            return mcpError(err);
        addOptNum("--rot", "rot");
        cliArgs << "--json";
    } else if (toolName == "schematic_rm") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString ref = args.value("ref").toString();
        if (!isSafeCliToken(ref)) return mcpError("Invalid component ref");
        cliArgs << "schematic-rm" << file << ref << "--json";
    } else if (toolName == "schematic_build") {
        QString out;
        if (!requirePath("out", out)) return mcpError(err);
        cliArgs << "schematic-build" << "-" << "-o" << out;
        addOptBool("--wire-nets", "wire_nets");
        addOptBool("--auto-layout", "auto_layout");
        addOptBool("--erc", "erc");
        if (args.contains("render") && !args.value("render").toString().isEmpty()) {
            if (!requirePath("render", imagePath)) return mcpError(err);
            cliArgs << "--render" << imagePath;
        }
        if (!addOptPath("--netlist", "netlist")) return mcpError(err);
        addOptBool("--simulate", "simulate");
        if (!addOptStr("-a", "analysis") || !addOptStr("--step", "step") || !addOptStr("--stop", "stop"))
            return mcpError(err);
        cliArgs << "--json";
        stdIn = QJsonDocument(args.value("spec").toObject()).toJson(QJsonDocument::Compact);
    } else if (toolName == "schematic_template") {
        cliArgs << "schematic-template";
        if (args.value("list").toBool(false)) {
            cliArgs << "--list" << "--json";
        } else {
            const QString tmpl = args.value("template").toString();
            if (!isSafeCliToken(tmpl)) return mcpError("Invalid template name");
            QString out;
            if (!requirePath("out", out)) return mcpError(err);
            cliArgs << tmpl << "-o" << out;
            const QJsonObject params = args.value("params").toObject();
            for (auto it = params.begin(); it != params.end(); ++it) {
                cliArgs << "--param" << (it.key() + "=" + it.value().toVariant().toString());
            }
            addOptBool("--erc", "erc");
            if (args.contains("render") && !args.value("render").toString().isEmpty()) {
                if (!requirePath("render", imagePath)) return mcpError(err);
                cliArgs << "--render" << imagePath;
            }
            addOptBool("--simulate", "simulate");
            if (!addOptStr("-a", "analysis")) return mcpError(err);
            cliArgs << "--json";
        }
    } else if (toolName == "schematic_query") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        cliArgs << "schematic-query" << file;
    } else if (toolName == "schematic_erc") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        cliArgs << "erc" << file << "--json";
    } else if (toolName == "schematic_netlist") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        cliArgs << "schematic-netlist" << file;
        if (!addOptStr("-f", "format") || !addOptStr("-a", "analysis") || !addOptPath("--out", "out"))
            return mcpError(err);
    } else if (toolName == "schematic_render") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        if (!requirePath("out", imagePath)) return mcpError(err);
        cliArgs << "schematic-render" << file << imagePath;
        addOptNum("--scale", "scale");
        cliArgs << "--json";
    } else if (toolName == "schematic_bom") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        cliArgs << "schematic-bom" << file << "--json";
    } else if (toolName == "simulate") {
        QString file;
        if (!requirePath("file", file)) return mcpError(err);
        const QString an = args.value("analysis").toString("op").trimmed().toLower();
        cliArgs << "netlist-run" << file << "-a" << an;
        if (an == "tran") {
            if (!addOptStr("-s", "step") || !addOptStr("-t", "stop")) return mcpError(err);
        }
        cliArgs << "--json";
        const ExecOut simOut = execVioraCli(cliArgs);
        QJsonObject simObj = extractLastJsonLine(simOut.stdOut);
        const bool ok = (simOut.exitCode == 0) && simObj.value("ok").toBool(false);
        if (ok && !simObj.value("rawPath").toString().isEmpty()) {
            const ExecOut stOut = execVioraCli({"raw-stats", simObj.value("rawPath").toString(), "--json"});
            if (stOut.exitCode == 0) {
                simObj["stats"] = extractLastJsonLine(stOut.stdOut).value("stats").toArray();
            }
        }
        const QString txt = simObj.isEmpty()
            ? (simOut.stdOut + "\n" + simOut.stdErr).trimmed()
            : QString::fromUtf8(QJsonDocument(simObj).toJson(QJsonDocument::Compact));
        return QJsonObject{
            {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", txt}}}},
            {"isError", !ok}
        };
    } else if (toolName == "pcb_init") {
        QString out, schematic;
        if (!requirePath("out", out) || !requirePath("schematic", schematic)) return mcpError(err);
        cliArgs << "pcb-init" << out << "--schematic" << schematic;
        addOptNum("--width", "width");
        addOptNum("--height", "height");
        addOptNum("--layers", "layers");
        cliArgs << "--json";
    } else if (toolName == "pcb_render") {
        QString file;
        if (!requirePath("file", file) || !requirePath("out", imagePath)) return mcpError(err);
        cliArgs << "pcb-render" << file << imagePath << "--json";
    } else if (toolName == "eda_flow") {
        cliArgs << "flow";
        if (args.contains("schematic") && !args.value("schematic").toString().isEmpty()) {
            QString sch;
            if (!requirePath("schematic", sch)) return mcpError(err);
            cliArgs << sch;
        }
        if (!addOptStr("--template", "template")) return mcpError(err);
        const QJsonObject params = args.value("params").toObject();
        for (auto it = params.begin(); it != params.end(); ++it) {
            cliArgs << "--param" << (it.key() + "=" + it.value().toVariant().toString());
        }
        if (!addOptPath("--spec", "spec") || !addOptPath("-o", "out") || !addOptStr("-a", "analysis") ||
            !addOptStr("--board-size", "board_size") || !addOptStr("--export-format", "export_format"))
            return mcpError(err);
        addOptBool("--skip-pcb", "skip_pcb");
        addOptBool("--skip-sim", "skip_sim");
        cliArgs << "--json";
    } else {
        return mcpError("Unknown MCP tool: " + toolName);
    }

    const ExecOut res = execVioraCli(cliArgs, stdIn);
    QJsonArray content;
    const QString outText = !res.stdOut.trimmed().isEmpty() ? res.stdOut.trimmed() : res.stdErr.trimmed();
    content.append(QJsonObject{{"type", "text"}, {"text", outText}});

    constexpr qint64 kMaxImageBytes = 16LL * 1024 * 1024;
    if (res.exitCode == 0 && !imagePath.isEmpty() && QFileInfo::exists(imagePath)) {
        const QFileInfo imgInfo(imagePath);
        if (imgInfo.isFile() && !imgInfo.isSymLink() && imgInfo.size() > 0 && imgInfo.size() <= kMaxImageBytes) {
            QFile imgFile(imagePath);
            if (imgFile.open(QIODevice::ReadOnly)) {
                content.append(QJsonObject{
                    {"type", "image"},
                    {"data", QString::fromLatin1(imgFile.read(kMaxImageBytes).toBase64())},
                    {"mimeType", "image/png"}
                });
            }
        }
    }

    return QJsonObject{
        {"content", content},
        {"isError", res.exitCode != 0}
    };
}

// Read one JSON-RPC message from stdin (supports newline-delimited JSON or Content-Length framing).
bool readJsonRpcMessage(QByteArray& payloadOut) {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;

        if (line.rfind("Content-Length:", 0) == 0 || line.rfind("content-length:", 0) == 0) {
            constexpr long long kMaxMcpMessageBytes = 32LL * 1024 * 1024;
            const std::string valStr = line.substr(15);
            char* endPtr = nullptr;
            const long long parsedLen = std::strtoll(valStr.c_str(), &endPtr, 10);
            bool validLen = (endPtr != valStr.c_str());
            if (validLen && endPtr) {
                while (*endPtr == ' ' || *endPtr == '\t') ++endPtr;
                if (*endPtr != '\0') validLen = false;
            }
            // Skip remaining headers until empty line
            while (std::getline(std::cin, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) break;
            }
            if (!validLen || parsedLen <= 0 || parsedLen > kMaxMcpMessageBytes) {
                return false;
            }
            const size_t len = static_cast<size_t>(parsedLen);
            std::string body(len, '\0');
            size_t totalGot = 0;
            while (totalGot < len) {
                std::cin.read(body.data() + totalGot, static_cast<std::streamsize>(len - totalGot));
                const std::streamsize got = std::cin.gcount();
                if (got <= 0) return false;
                totalGot += static_cast<size_t>(got);
            }
            payloadOut = QByteArray(body.data(), static_cast<int>(totalGot));
            return !payloadOut.isEmpty();
        }

        payloadOut = QByteArray(line.data(), static_cast<int>(line.size()));
        return true;
    }
    return false;
}

void writeJsonRpcResponse(const QJsonObject& obj) {
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
    std::cout.write(bytes.constData(), bytes.size());
    std::cout << "\n" << std::flush;
}

class McpCommand : public CLICommand {
public:
    QString name() const override { return "mcp"; }
    QString description() const override {
        return "Run a Model Context Protocol (MCP) JSON-RPC 2.0 stdio server exposing VioraEDA schematic, simulation, and PCB tools to AI agents.";
    }
    bool requiresGuiApp() const override { return false; }

    void setupParser(QCommandLineParser& parser) override {
        parser.addOption(QCommandLineOption("list-tools", "Print the MCP tools/list JSON schema and exit"));
    }

    QJsonObject inputSchema() const override {
        return QJsonObject{{"options", QJsonObject{{"list-tools", "bool"}}}};
    }

    QJsonObject outputSchema() const override {
        return QJsonObject{{"protocol", "MCP JSON-RPC 2.0 over stdio"}};
    }

    int execute(const QStringList&, const QCommandLineParser& parser) override {
        const QJsonArray tools = buildMcpToolsList();
        if (parser.isSet("list-tools")) {
            printJsonValue(QJsonObject{{"tools", tools}});
            return 0;
        }

        QByteArray rawMsg;
        while (readJsonRpcMessage(rawMsg)) {
            QJsonParseError parseErr;
            const QJsonDocument doc = QJsonDocument::fromJson(rawMsg, &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", QJsonValue::Null},
                    {"error", QJsonObject{{"code", -32700}, {"message", "Parse error"}}}
                });
                continue;
            }

            const QJsonObject req = doc.object();
            const QString method = req.value("method").toString();
            const bool hasId = req.contains("id") && !req.value("id").isUndefined();
            const QJsonValue id = req.value("id");
            const QJsonObject params = req.value("params").toObject();

            // Notifications have no id and expect no response.
            if (!hasId || method.startsWith("notifications/")) {
                continue;
            }

            if (method == "initialize") {
                const QString clientProto = params.value("protocolVersion").toString("2024-11-05");
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"result", QJsonObject{
                        {"protocolVersion", clientProto},
                        {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
                        {"serverInfo", QJsonObject{{"name", "viora-eda"}, {"version", "0.3.0-beta"}}}
                    }}
                });
            } else if (method == "ping") {
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"result", QJsonObject()}
                });
            } else if (method == "tools/list") {
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"result", QJsonObject{{"tools", tools}}}
                });
            } else if (method == "tools/call") {
                const QString toolName = params.value("name").toString();
                const QJsonObject toolArgs = params.value("arguments").toObject();
                const QJsonObject callResult = handleToolCall(toolName, toolArgs);
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"result", callResult}
                });
            } else {
                writeJsonRpcResponse(QJsonObject{
                    {"jsonrpc", "2.0"},
                    {"id", id},
                    {"error", QJsonObject{{"code", -32601}, {"message", "Method not found: " + method}}}
                });
            }
        }
        return 0;
    }
};

} // namespace

void registerMcpCommand() {
    CommandRegistry::instance().registerCommand(std::make_unique<McpCommand>());
}
