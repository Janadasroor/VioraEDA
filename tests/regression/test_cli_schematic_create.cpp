/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>

namespace {

struct CmdResult {
    int exitCode = -1;
    QString stdOut;
    QString stdErr;
};

CmdResult runViora(const QStringList& args, const QByteArray& stdIn = QByteArray()) {
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("VIORA_NO_DAEMON", "1");
    env.insert("QT_QPA_PLATFORM", "offscreen");
    proc.setProcessEnvironment(env);
    proc.start(QStringLiteral(VIO_CMD_PATH), args);
    if (!proc.waitForStarted(10000)) {
        return {-1, QString(), "Failed to start viora"};
    }
    if (!stdIn.isEmpty()) {
        proc.write(stdIn);
    }
    proc.closeWriteChannel();
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        return {-1, QString(), "Timed out waiting for viora"};
    }
    return {
        proc.exitCode(),
        QString::fromUtf8(proc.readAllStandardOutput()),
        QString::fromUtf8(proc.readAllStandardError())
    };
}

QJsonObject parseLastJsonObject(const QString& text) {
    const QStringList lines = text.split('\n', Qt::SkipEmptyParts);
    for (int i = lines.size() - 1; i >= 0; --i) {
        const QString trimmed = lines[i].trimmed();
        if (trimmed.startsWith('{') && trimmed.endsWith('}')) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                return doc.object();
            }
        }
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8(), &err);
    return (err.error == QJsonParseError::NoError && doc.isObject()) ? doc.object() : QJsonObject();
}

bool findStatAvg(const QJsonObject& rawStatsObj, const QString& signalName, double& avgOut) {
    const QJsonArray stats = rawStatsObj.value("stats").toArray();
    for (const QJsonValue& v : stats) {
        const QJsonObject o = v.toObject();
        if (o.value("name").toString().compare(signalName, Qt::CaseInsensitive) == 0) {
            avgOut = o.value("avg").toDouble();
            return true;
        }
    }
    return false;
}

#define CHECK(cond, msg)                                                                           \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::cerr << "FAIL: " << (msg) << std::endl;                                           \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

} // namespace

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);
    QTemporaryDir tmpDir;
    CHECK(tmpDir.isValid(), "Failed to create temporary directory");

    // 1. schematic-parts
    {
        auto r = runViora({"schematic-parts", "resistor", "--json"});
        CHECK(r.exitCode == 0, "schematic-parts failed: " + r.stdErr.toStdString());
        const QJsonObject obj = parseLastJsonObject(r.stdOut);
        CHECK(obj.value("count").toInt() >= 1, "schematic-parts resistor returned 0 parts");
    }

    // 2. schematic-template --list
    {
        auto r = runViora({"schematic-template", "--list", "--json"});
        CHECK(r.exitCode == 0, "schematic-template --list failed: " + r.stdErr.toStdString());
        const QJsonObject obj = parseLastJsonObject(r.stdOut);
        CHECK(obj.value("templates").toArray().size() >= 6, "Expected >= 6 schematic templates");
    }

    // 3. Dry-run must not write file
    {
        const QString dryPath = tmpDir.filePath("dry.flxsch");
        auto r = runViora({"schematic-new", dryPath, "--dry-run", "--json"});
        CHECK(r.exitCode == 0, "schematic-new --dry-run failed");
        CHECK(!QFileInfo::exists(dryPath), "dry-run unexpectedly created file");
    }

    // 4. Imperative workflow: 10V -> 1k/1k divider -> 5.0V
    {
        const QString sch = tmpDir.filePath("imperative.flxsch");
        CHECK(runViora({"schematic-new", sch, "--title", "ImpTest", "--author", "CI"}).exitCode == 0, "schematic-new failed");
        CHECK(runViora({"schematic-add", sch, "vdc", "--ref", "V1", "--value", "10V", "--at", "100,200"}).exitCode == 0, "add V1 failed");
        CHECK(runViora({"schematic-add", sch, "resistor", "--ref", "R1", "--value", "1k", "--at", "240,140", "--rot", "90"}).exitCode == 0, "add R1 failed");
        CHECK(runViora({"schematic-add", sch, "resistor", "--ref", "R2", "--value", "99k", "--at", "240,260", "--rot", "90"}).exitCode == 0, "add R2 failed");
        CHECK(runViora({"schematic-add", sch, "resistor", "--ref", "RTMP", "--value", "1k", "--auto-place"}).exitCode == 0, "add RTMP failed");
        CHECK(runViora({"schematic-edit", sch, "R2", "--value", "1k"}).exitCode == 0, "edit R2 failed");
        CHECK(runViora({"schematic-rm", sch, "RTMP"}).exitCode == 0, "rm RTMP failed");
        CHECK(runViora({"schematic-connect", sch, "V1.1", "R1.1", "--net", "VIN"}).exitCode == 0, "connect V1-R1 failed");
        CHECK(runViora({"schematic-connect", sch, "R1.2", "R2.1", "--net", "VOUT"}).exitCode == 0, "connect R1-R2 failed");
        CHECK(runViora({"schematic-label", sch, "V1.2", "GND"}).exitCode == 0, "label V1.2 GND failed");
        CHECK(runViora({"schematic-label", sch, "R2.2", "GND"}).exitCode == 0, "label R2.2 GND failed");

        auto sim = runViora({"netlist-run", sch, "-a", "op", "--json"});
        CHECK(sim.exitCode == 0, "imperative netlist-run failed: " + sim.stdErr.toStdString());
        const QString rawPath = parseLastJsonObject(sim.stdOut).value("rawPath").toString();
        CHECK(!rawPath.isEmpty(), "imperative simulation produced no rawPath");

        auto stats = runViora({"raw-stats", rawPath, "--json"});
        CHECK(stats.exitCode == 0, "raw-stats failed: " + stats.stdErr.toStdString());
        const QJsonObject statsObj = parseLastJsonObject(stats.stdOut);
        double iR1 = 0.0;
        CHECK(findStatAvg(statsObj, "I(@R1[I])", iR1), "I(@R1[I]) missing in imperative sim");
        CHECK(std::abs(iR1 - 0.005) < 1e-5, "Expected I(R1)=5mA, got " + std::to_string(iR1));
        double vout = 0.0;
        CHECK(findStatAvg(statsObj, "V(VOUT)", vout), "V(VOUT) missing in imperative sim");
        CHECK(std::abs(vout - 5.0) < 1e-3, "Expected V(VOUT)=5.0V, got " + std::to_string(vout));
    }

    // 5. Declarative schematic-build from stdin + --render + --netlist + --erc
    {
        const QString sch = tmpDir.filePath("stdin_rc.flxsch");
        const QString png = tmpDir.filePath("stdin_rc.png");
        const QString cir = tmpDir.filePath("stdin_rc.cir");
        const QByteArray spec = R"({
            "title": "Stdin RC",
            "components": [
                {"ref": "V1", "type": "vdc", "value": "5V", "x": 100, "y": 200},
                {"ref": "R1", "type": "resistor", "value": "10k", "x": 240, "y": 140},
                {"ref": "C1", "type": "capacitor", "value": "100nF", "x": 360, "y": 220, "rot": 90}
            ],
            "wires": [["V1.1", "R1.1"], ["R1.2", "C1.1"]],
            "nets": {"VIN": ["V1.1"], "VOUT": ["R1.2"], "GND": ["V1.2", "C1.2"]},
            "directives": [".op"]
        })";
        auto r = runViora({"schematic-build", "-", "-o", sch, "--erc", "--render", png, "--netlist", cir, "--json"}, spec);
        CHECK(r.exitCode == 0, "schematic-build from stdin failed: " + r.stdErr.toStdString());
        CHECK(QFileInfo(sch).size() > 100, "built schematic is empty");
        CHECK(QFileInfo(png).size() > 1000, "rendered PNG is empty");
        CHECK(QFileInfo(cir).size() > 50, "exported netlist is empty");
    }

    // 6. Parametric template: voltage-divider (12V -> 3.3V, R1=10k -> I=0.87mA)
    {
        const QString sch = tmpDir.filePath("tmpl_div.flxsch");
        auto r = runViora({"schematic-template", "voltage-divider", "--param", "vin=12", "--param", "vout=3.3", "--param", "r1=10k", "-o", sch, "--json"});
        CHECK(r.exitCode == 0, "voltage-divider template failed: " + r.stdErr.toStdString());
        auto sim = runViora({"netlist-run", sch, "-a", "op", "--json"});
        CHECK(sim.exitCode == 0, "voltage-divider sim failed");
        const QString rawPath = parseLastJsonObject(sim.stdOut).value("rawPath").toString();
        auto stats = runViora({"raw-stats", rawPath, "--json"});
        const QJsonObject statsObj = parseLastJsonObject(stats.stdOut);
        double iR1 = 0.0;
        CHECK(findStatAvg(statsObj, "I(@R1[I])", iR1), "I(@R1[I]) missing in divider sim");
        CHECK(std::abs(iR1 - 0.00087) < 1e-5, "Expected I(R1)=0.87mA, got " + std::to_string(iR1));
        double vout = 0.0;
        CHECK(findStatAvg(statsObj, "V(VOUT)", vout), "V(VOUT) missing in divider sim");
        CHECK(std::abs(vout - 3.3) < 1e-2, "Expected V(VOUT)=3.3V, got " + std::to_string(vout));
    }

    // 7. Parametric template: opamp-inv (gain=-10, Rin=10k, vin=0.1V -> I=10uA, Vout=-1.0V)
    {
        const QString sch = tmpDir.filePath("tmpl_opamp.flxsch");
        auto r = runViora({"schematic-template", "opamp-inv", "--param", "gain=10", "--param", "rin=10k", "--param", "vin=0.1", "-o", sch, "--json"});
        CHECK(r.exitCode == 0, "opamp-inv template failed: " + r.stdErr.toStdString());
        auto sim = runViora({"netlist-run", sch, "-a", "op", "--json"});
        CHECK(sim.exitCode == 0, "opamp-inv sim failed");
        const QString rawPath = parseLastJsonObject(sim.stdOut).value("rawPath").toString();
        auto stats = runViora({"raw-stats", rawPath, "--json"});
        const QJsonObject statsObj = parseLastJsonObject(stats.stdOut);
        double iR2 = 0.0;
        CHECK(findStatAvg(statsObj, "I(@R2[I])", iR2), "I(@R2[I]) missing in opamp sim");
        CHECK(std::abs(iR2 - 1e-5) < 1e-7, "Expected I(R2)=10uA, got " + std::to_string(iR2));
        double vout = 0.0;
        CHECK(findStatAvg(statsObj, "V(VOUT)", vout), "V(VOUT) missing in opamp sim");
        CHECK(std::abs(vout - (-1.0)) < 1e-2, "Expected V(VOUT)=-1.0V, got " + std::to_string(vout));
    }

    // 8. --simulate inline flag + power/mixed-signal templates
    {
        const QString sch = tmpDir.filePath("tmpl_div_sim.flxsch");
        auto r = runViora({"schematic-template", "voltage-divider", "--param", "vin=12", "--param", "vout=3.3",
                           "-o", sch, "--simulate", "--json"});
        CHECK(r.exitCode == 0, "schematic-template --simulate failed: " + r.stdErr.toStdString());
        const QJsonObject obj = parseLastJsonObject(r.stdOut);
        CHECK(obj.value("simulation").toObject().value("ok").toBool(false), "inline --simulate ok=false");

        CHECK(runViora({"schematic-template", "buck-converter", "-o", tmpDir.filePath("buck.flxsch"), "--json"}).exitCode == 0,
              "buck-converter template failed");
        CHECK(runViora({"schematic-template", "hbridge-spwm", "-o", tmpDir.filePath("hbridge.flxsch"), "--json"}).exitCode == 0,
              "hbridge-spwm template failed");
        CHECK(runViora({"schematic-template", "classd-amp", "-o", tmpDir.filePath("classd.flxsch"), "--json"}).exitCode == 0,
              "classd-amp template failed");
    }

    // 9. End-to-end viora flow (Schematic -> Render -> BOM -> ERC -> SPICE -> PCB -> Autoroute -> DRC -> Gerber)
    {
        const QString flowDir = tmpDir.filePath("flow_div");
        auto r = runViora({"flow", "--template", "voltage-divider", "--param", "vin=12", "--param", "vout=3.3",
                           "-o", flowDir, "--json"});
        CHECK(r.exitCode == 0, "viora flow failed: " + r.stdErr.toStdString());
        const QJsonObject obj = parseLastJsonObject(r.stdOut);
        CHECK(obj.value("ok").toBool(false), "viora flow reported ok=false");
        CHECK(QFileInfo(QDir(flowDir).filePath("voltage-divider.flxsch")).size() > 100, "flow .flxsch missing");
        CHECK(QFileInfo(QDir(flowDir).filePath("voltage-divider.pcb")).size() > 100, "flow .pcb missing");
        CHECK(QFileInfo(QDir(flowDir).filePath("voltage-divider_schematic.png")).size() > 1000, "flow schematic PNG missing");
        CHECK(QFileInfo(QDir(flowDir).filePath("voltage-divider_pcb.png")).size() > 500, "flow pcb PNG missing");
        CHECK(QFileInfo(QDir(flowDir).filePath("export_gerber/f.cu.gbr")).size() > 10, "flow gerber f.cu.gbr missing");
    }

    // 10. Live viora mcp JSON-RPC 2.0 stdio session
    {
        const QString mcpSch = tmpDir.filePath("mcp_opamp.flxsch");
        const QString mcpPng = tmpDir.filePath("mcp_opamp.png");
        QByteArray rpcInput;
        rpcInput += R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}})" "\n";
        rpcInput += R"({"jsonrpc":"2.0","method":"notifications/initialized"})" "\n";
        rpcInput += R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})" "\n";
        const QJsonObject callReq{
            {"jsonrpc", "2.0"},
            {"id", 3},
            {"method", "tools/call"},
            {"params", QJsonObject{
                {"name", "schematic_template"},
                {"arguments", QJsonObject{
                    {"template", "opamp-inv"},
                    {"out", mcpSch},
                    {"params", QJsonObject{{"gain", "10"}, {"rin", "10k"}, {"vin", "0.1"}}},
                    {"render", mcpPng},
                    {"simulate", true},
                    {"analysis", "op"}
                }}
            }}
        };
        rpcInput += QJsonDocument(callReq).toJson(QJsonDocument::Compact) + "\n";

        auto r = runViora({"mcp"}, rpcInput);
        CHECK(r.exitCode == 0, "viora mcp exited non-zero: " + r.stdErr.toStdString());
        const QStringList lines = r.stdOut.split('\n', Qt::SkipEmptyParts);
        CHECK(lines.size() == 3, "Expected 3 JSON-RPC responses from mcp, got " + std::to_string(lines.size()));

        const QJsonObject resp1 = QJsonDocument::fromJson(lines[0].toUtf8()).object();
        CHECK(resp1.value("result").toObject().value("serverInfo").toObject().value("name").toString() == "viora-eda",
              "mcp initialize serverInfo mismatch");

        const QJsonObject resp2 = QJsonDocument::fromJson(lines[1].toUtf8()).object();
        CHECK(resp2.value("result").toObject().value("tools").toArray().size() == 18,
              "mcp tools/list did not return 18 tools");

        const QJsonObject resp3 = QJsonDocument::fromJson(lines[2].toUtf8()).object();
        const QJsonObject res3 = resp3.value("result").toObject();
        CHECK(!res3.value("isError").toBool(true), "mcp tools/call returned isError=true");
        const QJsonArray content = res3.value("content").toArray();
        bool hasText = false, hasImage = false;
        for (const QJsonValue& cv : content) {
            const QString t = cv.toObject().value("type").toString();
            if (t == "text") hasText = true;
            if (t == "image" && cv.toObject().value("data").toString().size() > 1000) hasImage = true;
        }
        CHECK(hasText && hasImage, "mcp tools/call missing text or base64 PNG image content");
    }

    // 11. Complex 10-component 2-stage inverting amp + RC filter with ZERO manual coords,
    //     signal-flow --auto-layout, and A* MST --wire-nets
    {
        const QString sch = tmpDir.filePath("twostage_amp.flxsch");
        const QString png = tmpDir.filePath("twostage_amp.png");
        const QByteArray spec = R"({
            "title": "AI 2-Stage Inverting Amp + RC Filter",
            "page": "A3",
            "components": [
                {"ref": "V1",    "type": "vdc",       "value": "0.1V"},
                {"ref": "R1",    "type": "resistor",  "value": "10k"},
                {"ref": "R2",    "type": "resistor",  "value": "100k"},
                {"ref": "E1",    "type": "vcvs",      "value": "1e5"},
                {"ref": "R3",    "type": "resistor",  "value": "1k"},
                {"ref": "C1",    "type": "capacitor", "value": "100nF"},
                {"ref": "R4",    "type": "resistor",  "value": "10k"},
                {"ref": "R5",    "type": "resistor",  "value": "20k"},
                {"ref": "E2",    "type": "vcvs",      "value": "1e5"},
                {"ref": "RLOAD", "type": "resistor",  "value": "10k"}
            ],
            "nets": {
                "VIN":      ["V1.1", "R1.1"],
                "V_INV1":   ["R1.2", "R2.1", "E1.4"],
                "V_STAGE1": ["E1.1", "R2.2", "R3.1"],
                "V_FILT":   ["R3.2", "C1.1", "R4.1"],
                "V_INV2":   ["R4.2", "R5.1", "E2.4"],
                "VOUT":     ["E2.1", "R5.2", "RLOAD.1"],
                "GND":      ["V1.2", "E1.2", "E1.3", "C1.2", "E2.2", "E2.3", "RLOAD.2"]
            },
            "directives": [".op"]
        })";
        auto r = runViora({"schematic-build", "-", "-o", sch, "--wire-nets", "--auto-layout",
                           "--render", png, "--simulate", "-a", "op", "--json"}, spec);
        CHECK(r.exitCode == 0, "2-stage auto-routed schematic-build failed: " + r.stdErr.toStdString());
        const QJsonObject obj = parseLastJsonObject(r.stdOut);
        CHECK(obj.value("wires").toInt() >= 10, "Expected >= 10 real MST wires");
        CHECK(QFileInfo(png).size() > 5000, "2-stage rendered PNG too small");
        const QJsonObject sim = obj.value("simulation").toObject();
        CHECK(sim.value("ok").toBool(false), "2-stage simulation failed");
        double iLoad = 0.0;
        CHECK(findStatAvg(sim, "I(@RLOAD[I])", iLoad), "I(@RLOAD[I]) missing in 2-stage sim");
        CHECK(std::abs(iLoad - 0.0001818) < 2e-6, "Expected I(RLOAD)=181.8uA, got " + std::to_string(iLoad));
    }

    // 12. All 9 built-in templates must produce zero ERC Errors (no false GND Pin Conflicts)
    {
        const QStringList templates = {
            "voltage-divider", "rc-lowpass", "rlc-bandpass",
            "bjt-led", "opamp-inv", "avr-minimal",
            "buck-converter", "hbridge-spwm", "classd-amp"
        };
        for (const QString& tpl : templates) {
            const QString sch = tmpDir.filePath("tpl_" + tpl + ".flxsch");
            auto r = runViora({"schematic-template", tpl, "-o", sch, "--erc", "--json"});
            CHECK(r.exitCode == 0, ("Template ERC failed for " + tpl + ": " + r.stdErr).toStdString());
            const QJsonObject obj = parseLastJsonObject(r.stdOut);
            const QJsonArray erc = obj.value("erc").toArray();
            for (const QJsonValue& ev : erc) {
                const QJsonObject e = ev.toObject();
                CHECK(e.value("severity").toString() != "Error",
                      ("Unexpected ERC Error in template " + tpl + ": " + e.value("message").toString()).toStdString());
            }
        }
    }

    // 13. netlist-to-schematic must ignore .control ... .endc script statements
    {
        const QString cir = tmpDir.filePath("with_control.cir");
        const QString sch = tmpDir.filePath("with_control.flxsch");
        const QString outCir = tmpDir.filePath("with_control_out.cir");
        QFile f(cir);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text), "Failed to write test .cir");
        f.write(
            "* Control block regression test\n"
            "V1 in 0 DC 5\n"
            "R1 in out 1k\n"
            "R2 out 0 1k\n"
            ".tran 1u 10u\n"
            ".control\n"
            "run\n"
            "let v_diff = v(in) - v(out)\n"
            "print v(in) v(out) v_diff\n"
            ".endc\n"
            ".end\n"
        );
        f.close();

        auto rImp = runViora({"netlist-to-schematic", cir, "--out", sch, "--json"});
        CHECK(rImp.exitCode == 0, "netlist-to-schematic failed: " + rImp.stdErr.toStdString());
        const QJsonObject impObj = parseLastJsonObject(rImp.stdOut);
        CHECK(impObj.value("ok").toBool(false), "netlist-to-schematic returned ok=false");
        CHECK(impObj.value("components").toInt() == 3,
              "Expected exactly 3 components (V1, R1, R2), got " + std::to_string(impObj.value("components").toInt()));

        auto rNet = runViora({"schematic-netlist", sch});
        CHECK(rNet.exitCode == 0, "schematic-netlist on imported schematic failed");
        CHECK(!rNet.stdOut.contains("Xprint") && !rNet.stdOut.contains("\nlet "),
              "Exported netlist leaked .control statements as components: " + rNet.stdOut.toStdString());
    }

    // 14. --wire-nets must never silently short distinct nets onto a foreign pin
    {
        const QString sch = tmpDir.filePath("no_short.flxsch");
        const QString cir = tmpDir.filePath("no_short.cir");
        const QByteArray spec = R"({
            "title": "Crossing Nets Short-Protection Test",
            "components": [
                {"ref": "V1", "type": "vdc",      "value": "5V",  "x": 100, "y": 200},
                {"ref": "R1", "type": "resistor", "value": "1k",  "x": 200, "y": 200},
                {"ref": "R2", "type": "resistor", "value": "2k",  "x": 300, "y": 200},
                {"ref": "R3", "type": "resistor", "value": "10k", "x": 200, "y": 260}
            ],
            "nets": {
                "NET_A": ["V1.1", "R2.1"],
                "NET_B": ["R1.1", "R1.2", "R3.1"],
                "GND":   ["V1.2", "R2.2", "R3.2"]
            }
        })";
        auto r = runViora({"schematic-build", "-", "-o", sch, "--wire-nets", "--netlist", cir, "--json"}, spec);
        CHECK(r.exitCode == 0, "no_short schematic-build failed: " + r.stdErr.toStdString());
        QFile nf(cir);
        CHECK(nf.open(QIODevice::ReadOnly | QIODevice::Text), "Failed to read no_short.cir");
        const QString netText = QString::fromUtf8(nf.readAll());
        CHECK(!netText.contains("V1 NET_B") && !netText.contains("R2 NET_B"),
              "NET_A and NET_B were silently shorted by --wire-nets:\n" + netText.toStdString());
    }

    std::cout << "ALL 14 CLI SCHEMATIC, AUTO-ROUTE, ERC, IMPORTER, FLOW & MCP E2E CHECKS PASSED!" << std::endl;
    return 0;
}
