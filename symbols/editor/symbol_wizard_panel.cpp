/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "symbol_wizard_panel.h"
#include "symbol_canvas.h"
#include "../models/symbol_primitive.h"
#include "theme_manager.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QRegularExpression>
#include <QMessageBox>
#include <QInputDialog>
#include <QGraphicsItem>
#include <QPainter>
#include <QDate>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QScrollArea>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QEvent>

using Flux::Model::SymbolPrimitive;

namespace {

struct WizardTemplateDef {
    QString id;
    QString name;
    QString description;
    QString kind; // "ic_dual", "ic_quad", "logic", "symbol"
    QString defaultCategory;
    QString defaultPrefix;
    QString defaultSymbolName;
    int pins = 0;
    qreal pitch = 10.0;
    qreal width = 50.0;
    QString gate; // and, nand, or, nor, xor, xnor, not, buf
    QJsonObject symbolJson; // used when kind == "symbol"
};

const QList<WizardTemplateDef>& builtinWizardTemplateDefs() {
    auto addDigitalBlockText = [](SymbolDefinition& def, const QString& textValue, const QPointF& pos,
                                  int size, const QString& hAlign = "center", const QString& vAlign = "center") {
        SymbolPrimitive text = SymbolPrimitive::createText(textValue, pos, size, QColor());
        text.data["hAlign"] = hAlign;
        text.data["vAlign"] = vAlign;
        def.addPrimitive(text);
    };

    auto addDigitalMarker = [](SymbolDefinition& def, const QString& pinName, const QPointF& anchor) {
        const QString upper = pinName.trimmed().toUpper();
        if (upper == "CLK" || upper == "CLOCK" || upper == "CK" || upper == "C") {
            def.addPrimitive(SymbolPrimitive::createLine(anchor + QPointF(-8, -6), anchor + QPointF(0, 0)));
            def.addPrimitive(SymbolPrimitive::createLine(anchor + QPointF(-8, 6), anchor + QPointF(0, 0)));
        } else if (upper == "EN" || upper == "G" || upper == "GATE") {
            def.addPrimitive(SymbolPrimitive::createLine(anchor + QPointF(-8, -6), anchor + QPointF(0, -6)));
            def.addPrimitive(SymbolPrimitive::createLine(anchor + QPointF(-8, 6), anchor + QPointF(0, 6)));
            def.addPrimitive(SymbolPrimitive::createLine(anchor + QPointF(0, -6), anchor + QPointF(0, 6)));
        }
    };

    auto buildDigitalBlockDef = [&](const QString& symbolName,
                                    const QString& description,
                                    const QString& spiceModel,
                                    const QString& label,
                                    const QList<SymbolPrimitive>& pins,
                                    qreal bodyHeight,
                                    bool invertPrimaryOutput = false,
                                    bool invertSecondaryOutput = false) {
        SymbolDefinition def(symbolName);
        def.setDescription(description);
        def.setCategory("Logic");
        def.setReferencePrefix("U");
        def.setSpiceModelName(spiceModel);

        const qreal halfHeight = bodyHeight / 2.0;
        const qreal bodyLeft = -45.0;
        const qreal bodyWidth = 90.0;
        def.addPrimitive(SymbolPrimitive::createRect(QRectF(bodyLeft, -halfHeight, bodyWidth, bodyHeight), false));
        def.addPrimitive(SymbolPrimitive::createLine(QPointF(bodyLeft, -halfHeight + 15.0), QPointF(bodyLeft + bodyWidth, -halfHeight + 15.0)));
        addDigitalBlockText(def, spiceModel, QPointF(0, -halfHeight + 7.5), 8);
        addDigitalBlockText(def, label, QPointF(0, 6.0), 10);

        int outputIndex = 0;
        for (const SymbolPrimitive& pin : pins) {
            def.addPrimitive(pin);
            const QString direction = pin.data.value("signalDirection").toString();
            const QString pinName = pin.data.value("name").toString();
            const QPointF pinPos(pin.data.value("x").toDouble(), pin.data.value("y").toDouble());
            if (direction == "input") {
                addDigitalMarker(def, pinName, QPointF(bodyLeft, pinPos.y()));
            } else if (direction == "output") {
                const bool invertThis = (outputIndex == 0) ? invertPrimaryOutput : invertSecondaryOutput;
                if (invertThis) {
                    def.addPrimitive(SymbolPrimitive::createCircle(QPointF(bodyLeft + bodyWidth + 4.0, pinPos.y()), 3.0, false));
                }
                ++outputIndex;
            }
        }

        return def;
    };

    auto makeDigitalPin = [](const QPointF& pos, int number, const QString& name,
                             const QString& orientation, const QString& direction) {
        SymbolPrimitive pin = SymbolPrimitive::createPin(pos, number, name, orientation, 15.0);
        pin.data["signalDomain"] = "digital_event";
        pin.data["signalDirection"] = direction;
        return pin;
    };

    static const QList<WizardTemplateDef> defs = {
        {"ic_8pins", "IC 8 Pins (DIP/SOIC)", "Dual-inline 8-pin IC frame", "ic_dual", "IC", "U", "IC8", 8, 10.0, 50.0, ""},
        {"ic_14pins", "IC 14 Pins (DIP/SOIC)", "Dual-inline 14-pin IC frame", "ic_dual", "IC", "U", "IC14", 14, 10.0, 60.0, ""},
        {"ic_16pins", "IC 16 Pins (DIP/SOIC)", "Dual-inline 16-pin IC frame", "ic_dual", "IC", "U", "IC16", 16, 10.0, 65.0, ""},
        {"ic_20pins", "IC 20 Pins (DIP/SOIC)", "Dual-inline 20-pin IC frame", "ic_dual", "IC", "U", "IC20", 20, 10.0, 70.0, ""},
        {"ic_28pins", "IC 28 Pins (DIP/SOIC)", "Dual-inline 28-pin IC frame", "ic_dual", "IC", "U", "IC28", 28, 10.0, 80.0, ""},
        {"ic_40pins", "IC 40 Pins (DIP/SOIC)", "Dual-inline 40-pin IC frame", "ic_dual", "IC", "U", "IC40", 40, 10.0, 95.0, ""},
        {"ic_qfn_32", "IC 32 Pins (QFP/QFN)", "Quad package 32-pin IC frame", "ic_quad", "IC", "U", "IC32", 32, 10.0, 80.0, ""},
        {"and_2", "AND Gate (2-input)", "Digital 2-input AND gate", "logic", "Digital", "U", "AND2", 3, 10.0, 0.0, "and"},
        {"nand_2", "NAND Gate (2-input)", "Digital 2-input NAND gate", "logic", "Digital", "U", "NAND2", 3, 10.0, 0.0, "nand"},
        {"or_2", "OR Gate (2-input)", "Digital 2-input OR gate", "logic", "Digital", "U", "OR2", 3, 10.0, 0.0, "or"},
        {"nor_2", "NOR Gate (2-input)", "Digital 2-input NOR gate", "logic", "Digital", "U", "NOR2", 3, 10.0, 0.0, "nor"},
        {"xor_2", "XOR Gate (2-input)", "Digital 2-input XOR gate", "logic", "Digital", "U", "XOR2", 3, 10.0, 0.0, "xor"},
        {"xnor_2", "XNOR Gate (2-input)", "Digital 2-input XNOR gate", "logic", "Digital", "U", "XNOR2", 3, 10.0, 0.0, "xnor"},
        {"not_1", "NOT Gate (Inverter)", "Digital inverter", "logic", "Digital", "U", "NOT", 2, 10.0, 0.0, "not"},
        {"buf_1", "Buffer Gate", "Digital non-inverting buffer", "logic", "Digital", "U", "BUF", 2, 10.0, 0.0, "buf"},
        {"d_flipflop", "D Flip-Flop", "Edge-triggered D flip-flop with set/reset and Q/QN outputs", "symbol", "Logic", "U", "D_FlipFlop", 6, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "D_FlipFlop",
                "Edge-triggered D flip-flop with asynchronous set/reset and complementary outputs",
                "DFF",
                "D FF",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "D", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "CLK", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 3, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 4, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 5, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 6, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"jk_flipflop", "JK Flip-Flop", "Edge-triggered JK flip-flop with set/reset and Q/QN outputs", "symbol", "Logic", "U", "JK_FlipFlop", 7, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "JK_FlipFlop",
                "Edge-triggered JK flip-flop with asynchronous set/reset and complementary outputs",
                "JKFF",
                "JK FF",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "J", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "K", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 0.0), 3, "CLK", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 4, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 5, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 6, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 7, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"t_flipflop", "T Flip-Flop", "Edge-triggered toggle flip-flop with set/reset and Q/QN outputs", "symbol", "Logic", "U", "T_FlipFlop", 6, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "T_FlipFlop",
                "Edge-triggered toggle flip-flop with asynchronous set/reset and complementary outputs",
                "TFF",
                "T FF",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "T", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "CLK", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 3, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 4, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 5, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 6, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"sr_flipflop", "SR Flip-Flop", "Edge-triggered set-reset flip-flop with set/reset and Q/QN outputs", "symbol", "Logic", "U", "SR_FlipFlop", 7, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "SR_FlipFlop",
                "Edge-triggered set-reset flip-flop with asynchronous set/reset and complementary outputs",
                "SRFF",
                "SR FF",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "S", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "R", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 0.0), 3, "CLK", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 4, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 5, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 6, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 7, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"d_latch", "D Latch", "Level-sensitive D latch with enable, set/reset, and Q/QN outputs", "symbol", "Logic", "U", "D_Latch", 6, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "D_Latch",
                "Level-sensitive D latch with asynchronous set/reset and complementary outputs",
                "DLATCH",
                "D LAT",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "D", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "EN", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 3, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 4, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 5, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 6, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"sr_latch", "SR Latch", "Level-sensitive SR latch with enable, set/reset, and Q/QN outputs", "symbol", "Logic", "U", "SR_Latch", 7, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "SR_Latch",
                "Level-sensitive set-reset latch with enable, asynchronous set/reset, and complementary outputs",
                "SRLATCH",
                "SR LAT",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "S", "Right", "input"),
                    makeDigitalPin(QPointF(-60, -15.0), 2, "R", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 0.0), 3, "EN", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 15.0), 4, "SET", "Right", "input"),
                    makeDigitalPin(QPointF(-60, 30.0), 5, "RESET", "Right", "input"),
                    makeDigitalPin(QPointF(60, 0.0), 6, "Q", "Left", "output"),
                    makeDigitalPin(QPointF(60, 15.0), 7, "QN", "Left", "output"),
                },
                90.0, false, true).toJson()},
        {"opamp_5", "Op-Amp (5-Pin Single)", "Single operational amplifier with supply rails", "symbol", "Amplifiers", "U", "OPAMP", 5, 10.0, 0.0, "",
            [&]() {
                SymbolDefinition def("OPAMP");
                def.setDescription("Single operational amplifier with +/- supply pins");
                def.setCategory("Amplifiers");
                def.setReferencePrefix("U");
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-30, -35), QPointF(-30, 35)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-30, -35), QPointF(35, 0)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-30, 35), QPointF(35, 0)));
                addDigitalBlockText(def, "+", QPointF(-22, -14), 10);
                addDigitalBlockText(def, "-", QPointF(-22, 16), 10);
                auto pInP = SymbolPrimitive::createPin(QPointF(-50, -15), 3, "IN+", "Right", 20.0);
                pInP.data["electricalType"] = "Input";
                auto pInN = SymbolPrimitive::createPin(QPointF(-50, 15), 2, "IN-", "Right", 20.0);
                pInN.data["electricalType"] = "Input";
                auto pOut = SymbolPrimitive::createPin(QPointF(55, 0), 6, "OUT", "Left", 20.0);
                pOut.data["electricalType"] = "Output";
                auto pVp  = SymbolPrimitive::createPin(QPointF(0, -45), 7, "V+", "Down", 25.0);
                pVp.data["electricalType"] = "Power Input";
                auto pVn  = SymbolPrimitive::createPin(QPointF(0, 45), 4, "V-", "Up", 25.0);
                pVn.data["electricalType"] = "Power Input";
                def.addPrimitive(pInP); def.addPrimitive(pInN); def.addPrimitive(pOut);
                def.addPrimitive(pVp);  def.addPrimitive(pVn);
                return def.toJson();
            }()},
        {"nmos_3", "N-MOSFET (3-Pin Power)", "Enhancement-mode N-channel power MOSFET", "symbol", "Semiconductors", "Q", "NMOS", 3, 10.0, 0.0, "",
            [&]() {
                SymbolDefinition def("NMOS");
                def.setDescription("Enhancement-mode N-channel power MOSFET");
                def.setCategory("Semiconductors");
                def.setReferencePrefix("Q");
                def.addPrimitive(SymbolPrimitive::createCircle(QPointF(5, 0), 26.0, false));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-10, -16), QPointF(-10, 16)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, -18), QPointF(-3, -7)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, -4),  QPointF(-3, 4)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, 7),   QPointF(-3, 18)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, -12), QPointF(15, -12)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, 0),   QPointF(15, 0)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(-3, 12),  QPointF(15, 12)));
                def.addPrimitive(SymbolPrimitive::createLine(QPointF(15, 0),   QPointF(15, 12)));
                auto pG = SymbolPrimitive::createPin(QPointF(-30, 0),   1, "G", "Right", 20.0);
                pG.data["electricalType"] = "Input";
                auto pD = SymbolPrimitive::createPin(QPointF(15, -35),  2, "D", "Down",  23.0);
                pD.data["electricalType"] = "Passive";
                auto pS = SymbolPrimitive::createPin(QPointF(15, 35),   3, "S", "Up",    23.0);
                pS.data["electricalType"] = "Passive";
                def.addPrimitive(pG); def.addPrimitive(pD); def.addPrimitive(pS);
                return def.toJson();
            }()},
        {"half_bridge_8", "Half-Bridge Driver (8-Pin)", "High/low-side gate driver IC (IR2110/UCC27211 style)", "symbol", "Power", "U", "GATE_DRV", 8, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "GATE_DRV",
                "High/low-side half-bridge MOSFET/IGBT gate driver",
                "HB_DRV",
                "HB DRV",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "VCC", "Right", "power"),
                    makeDigitalPin(QPointF(-60, -10.0), 2, "HIN", "Right", "input"),
                    makeDigitalPin(QPointF(-60,  10.0), 3, "LIN", "Right", "input"),
                    makeDigitalPin(QPointF(-60,  30.0), 4, "COM", "Right", "power"),
                    makeDigitalPin(QPointF( 60, -30.0), 8, "VB",  "Left",  "power"),
                    makeDigitalPin(QPointF( 60, -10.0), 7, "HO",  "Left",  "output"),
                    makeDigitalPin(QPointF( 60,  10.0), 6, "VS",  "Left",  "passive"),
                    makeDigitalPin(QPointF( 60,  30.0), 5, "LO",  "Left",  "output"),
                },
                90.0, false, false).toJson()},
        {"buck_ctrl_8", "Buck Controller (8-Pin)", "Synchronous step-down DC-DC converter IC", "symbol", "Power", "U", "BUCK_IC", 8, 10.0, 0.0, "",
            buildDigitalBlockDef(
                "BUCK_IC",
                "Synchronous buck DC-DC switching regulator",
                "BUCK",
                "BUCK",
                {
                    makeDigitalPin(QPointF(-60, -30.0), 1, "VIN",  "Right", "power"),
                    makeDigitalPin(QPointF(-60, -10.0), 2, "EN",   "Right", "input"),
                    makeDigitalPin(QPointF(-60,  10.0), 3, "FB",   "Right", "input"),
                    makeDigitalPin(QPointF(-60,  30.0), 4, "GND",  "Right", "power"),
                    makeDigitalPin(QPointF( 60, -30.0), 8, "BOOT", "Left",  "passive"),
                    makeDigitalPin(QPointF( 60, -10.0), 7, "SW",   "Left",  "output"),
                    makeDigitalPin(QPointF( 60,  10.0), 6, "VCC",  "Left",  "power"),
                    makeDigitalPin(QPointF( 60,  30.0), 5, "COMP", "Left",  "passive"),
                },
                90.0, false, false).toJson()},
    };
    return defs;
}

QString projectWizardTemplatesPath(const QString& projectKey) {
    const QString trimmed = projectKey.trimmed();
    if (trimmed.isEmpty()) return QString();

    QFileInfo info(trimmed);
    QString projectDir = trimmed;
    if (!info.isDir()) {
        projectDir = info.absolutePath();
    }
    if (projectDir.isEmpty()) return QString();

    return QDir(projectDir).filePath(".viospice/symbol_wizard_templates.json");
}

QString legacyGlobalWizardTemplatesPath() {
    return QDir::home().filePath(".viospice/symbol_wizard_templates.json");
}

QJsonObject wizardTemplateToJson(const WizardTemplateDef& tpl) {
    QJsonObject obj;
    obj["id"] = tpl.id;
    obj["name"] = tpl.name;
    obj["description"] = tpl.description;
    obj["kind"] = tpl.kind;
    obj["defaultCategory"] = tpl.defaultCategory;
    obj["defaultPrefix"] = tpl.defaultPrefix;
    obj["defaultSymbolName"] = tpl.defaultSymbolName;
    obj["pins"] = tpl.pins;
    obj["pitch"] = tpl.pitch;
    obj["width"] = tpl.width;
    obj["gate"] = tpl.gate;
    if (tpl.kind == "symbol" && !tpl.symbolJson.isEmpty()) {
        obj["symbol"] = tpl.symbolJson;
    }
    return obj;
}

bool wizardTemplateFromJson(const QJsonObject& obj, WizardTemplateDef& out) {
    const QString id = obj.value("id").toString().trimmed();
    const QString name = obj.value("name").toString().trimmed();
    const QString kind = obj.value("kind").toString().trimmed().toLower();
    if (id.isEmpty() || name.isEmpty() || kind.isEmpty()) return false;

    out.id = id;
    out.name = name;
    out.description = obj.value("description").toString();
    out.kind = kind;
    out.defaultCategory = obj.value("defaultCategory").toString("IC");
    out.defaultPrefix = obj.value("defaultPrefix").toString("U");
    out.defaultSymbolName = obj.value("defaultSymbolName").toString(name);
    out.pins = qMax(0, obj.value("pins").toInt(0));
    out.pitch = obj.value("pitch").toDouble(10.0);
    out.width = obj.value("width").toDouble(50.0);
    out.gate = obj.value("gate").toString().toLower();
    out.symbolJson = obj.value("symbol").toObject();
    return true;
}

void ensureProjectWizardTemplatesFile(const QString& projectKey) {
    const QString path = projectWizardTemplatesPath(projectKey);
    if (path.isEmpty() || QFileInfo::exists(path)) return;

    const QFileInfo outInfo(path);
    QDir().mkpath(outInfo.absolutePath());

    QJsonArray arr;
    const QList<WizardTemplateDef>& defaults = builtinWizardTemplateDefs();
    for (const WizardTemplateDef& tpl : defaults) {
        arr.append(wizardTemplateToJson(tpl));
    }

    QJsonObject root;
    root["version"] = 1;
    root["templates"] = arr;

    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(payload) != payload.size()) {
        out.cancelWriting();
        return;
    }
    out.commit();
}

QList<WizardTemplateDef> wizardTemplateDefsForProject(const QString& projectKey) {
    QList<WizardTemplateDef> defs = builtinWizardTemplateDefs();
    const QString path = projectWizardTemplatesPath(projectKey);
    if (path.isEmpty()) return defs;

    ensureProjectWizardTemplatesFile(projectKey);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return defs;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    file.close();
    if (!doc.isObject()) return defs;

    const QJsonArray arr = doc.object().value("templates").toArray();
    if (arr.isEmpty()) return defs;

    QMap<QString, int> byId;
    for (int i = 0; i < defs.size(); ++i) byId[defs[i].id] = i;

    for (const QJsonValue& v : arr) {
        if (!v.isObject()) continue;
        WizardTemplateDef parsed;
        if (!wizardTemplateFromJson(v.toObject(), parsed)) continue;
        if (byId.contains(parsed.id)) {
            defs[byId.value(parsed.id)] = parsed;
        } else {
            byId[parsed.id] = defs.size();
            defs.append(parsed);
        }
    }

    return defs;
}

const WizardTemplateDef* findWizardTemplate(const QString& id, const QList<WizardTemplateDef>& defs) {
    if (id.trimmed().isEmpty()) return nullptr;
    for (const WizardTemplateDef& def : defs) {
        if (def.id == id) return &def;
    }
    return nullptr;
}

QString sanitizeWizardTemplateId(const QString& text) {
    QString id = text.trimmed().toLower();
    id.replace(QRegularExpression("[^a-z0-9]+"), "_");
    while (id.contains("__")) id.replace("__", "_");
    if (id.startsWith('_')) id.remove(0, 1);
    if (id.endsWith('_')) id.chop(1);
    if (id.isEmpty()) id = "custom_symbol";
    if (!id.startsWith("custom_")) id = "custom_" + id;
    return id;
}

QString uniqueWizardTemplateId(const QString& projectKey, const QString& preferredId) {
    const QList<WizardTemplateDef> defs = wizardTemplateDefsForProject(projectKey);
    QSet<QString> usedIds;
    for (const WizardTemplateDef& tpl : defs) usedIds.insert(tpl.id);

    if (!usedIds.contains(preferredId)) return preferredId;
    for (int i = 2; i < 100000; ++i) {
        const QString candidate = QString("%1_%2").arg(preferredId).arg(i);
        if (!usedIds.contains(candidate)) return candidate;
    }
    return preferredId + "_" + QString::number(QDateTime::currentSecsSinceEpoch());
}

bool upsertWizardTemplate(const QString& projectKey, const WizardTemplateDef& tpl, QString* errorOut = nullptr) {
    const QString path = projectWizardTemplatesPath(projectKey);
    if (path.isEmpty()) {
        if (errorOut) *errorOut = "Wizard template path is empty.";
        return false;
    }

    ensureProjectWizardTemplatesFile(projectKey);

    QJsonObject root;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        file.close();
        if (doc.isObject()) root = doc.object();
    }

    root["version"] = 1;
    QJsonArray arr = root.value("templates").toArray();
    bool replaced = false;
    for (int i = 0; i < arr.size(); ++i) {
        const QJsonObject obj = arr[i].toObject();
        if (obj.value("id").toString() == tpl.id) {
            arr[i] = wizardTemplateToJson(tpl);
            replaced = true;
            break;
        }
    }
    if (!replaced) arr.append(wizardTemplateToJson(tpl));
    root["templates"] = arr;

    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (errorOut) *errorOut = QString("Failed to write template file:\n%1").arg(path);
        return false;
    }
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(payload) != payload.size()) {
        out.cancelWriting();
        if (errorOut) *errorOut = QString("Failed to write complete template file:\n%1").arg(path);
        return false;
    }
    if (!out.commit()) {
        if (errorOut) *errorOut = QString("Failed to commit template file:\n%1").arg(path);
        return false;
    }
    return true;
}

SymbolDefinition buildLogicTemplateSymbol(const WizardTemplateDef& tpl,
                                          const QString& symbolName,
                                          const QString& prefix,
                                          const QString& category) {
    SymbolDefinition def;
    def.setName(symbolName);
    def.setReferencePrefix(prefix);
    def.setCategory(category);
    def.setDescription(tpl.description);

    const QString gate = tpl.gate.toLower();
    const bool unary = (gate == "not" || gate == "buf");
    const bool inverted = (gate == "nand" || gate == "nor" || gate == "xnor" || gate == "not");
    const QString displayLabel = gate.toUpper();
    const QString modelLabel = (gate == "buf") ? QString("BUF") : (gate == "not" ? QString("NOT") : displayLabel);
    const qreal bodyHeight = unary ? 60.0 : 60.0;
    const qreal halfHeight = bodyHeight / 2.0;
    const qreal bodyLeft = -45.0;
    const qreal bodyWidth = 90.0;

    auto makeLogicPin = [](const QPointF& pos, int number, const QString& name,
                           const QString& orientation, const QString& direction, qreal length = 15.0) {
        SymbolPrimitive pin = SymbolPrimitive::createPin(pos, number, name, orientation, length);
        pin.data["signalDomain"] = "digital_event";
        pin.data["signalDirection"] = direction;
        return pin;
    };

    def.addPrimitive(SymbolPrimitive::createRect(QRectF(bodyLeft, -halfHeight, bodyWidth, bodyHeight), false));
    def.addPrimitive(SymbolPrimitive::createLine(QPointF(bodyLeft, -halfHeight + 15.0), QPointF(bodyLeft + bodyWidth, -halfHeight + 15.0)));

    SymbolPrimitive modelText = SymbolPrimitive::createText(modelLabel, QPointF(0, -halfHeight + 7.5), 8, QColor(Qt::black));
    modelText.data["hAlign"] = "center";
    modelText.data["vAlign"] = "center";
    def.addPrimitive(modelText);

    SymbolPrimitive labelText = SymbolPrimitive::createText(displayLabel, QPointF(0, 6.0), 10, QColor(Qt::black));
    labelText.data["hAlign"] = "center";
    labelText.data["vAlign"] = "center";
    def.addPrimitive(labelText);

    if (unary) {
        def.addPrimitive(makeLogicPin(QPointF(-60, 0.0), 1, "A", "Right", "input"));
        def.addPrimitive(makeLogicPin(QPointF(60, 0.0), 2, "Y", "Left", "output", inverted ? 17.0 : 15.0));
    } else {
        def.addPrimitive(makeLogicPin(QPointF(-60, -15.0), 1, "A", "Right", "input"));
        def.addPrimitive(makeLogicPin(QPointF(-60, 15.0), 2, "B", "Right", "input"));
        def.addPrimitive(makeLogicPin(QPointF(60, 0.0), 3, "Y", "Left", "output", inverted ? 17.0 : 15.0));
    }

    if (inverted) {
        def.addPrimitive(SymbolPrimitive::createCircle(QPointF(bodyLeft + bodyWidth + 4.0, 0.0), 3.0, false));
    }

    return def;
}

SymbolDefinition buildIcTemplateSymbol(const WizardTemplateDef& tpl,
                                       const QString& symbolName,
                                       const QString& prefix,
                                       const QString& category) {
    SymbolDefinition def;
    def.setName(symbolName);
    def.setReferencePrefix(prefix);
    def.setCategory(category);
    def.setDescription(tpl.description);

    const bool quad = (tpl.kind == "ic_quad");
    const int pins = qMax(quad ? 4 : 2, tpl.pins);
    const qreal pitch = tpl.pitch > 0.0 ? tpl.pitch : 10.0;
    const qreal width = tpl.width > 0.0 ? tpl.width : 50.0;

    if (!quad) {
        const int leftCount = (pins + 1) / 2;
        const int rightCount = pins / 2;
        const qreal bodyHeight = qMax(2.0 * pitch, leftCount * pitch + pitch);
        def.addPrimitive(SymbolPrimitive::createRect(QRectF(-width / 2.0, -bodyHeight / 2.0, width, bodyHeight), false));

        for (int i = 0; i < leftCount; ++i) {
            const qreal y = -bodyHeight / 2.0 + pitch + i * pitch;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(-width / 2.0 - 15.0, y), i + 1, QString::number(i + 1), "Right", 15.0));
        }
        for (int i = 0; i < rightCount; ++i) {
            const qreal y = bodyHeight / 2.0 - pitch - i * pitch;
            const int n = leftCount + i + 1;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(width / 2.0 + 15.0, y), n, QString::number(n), "Left", 15.0));
        }
    } else {
        const int base = pins / 4;
        const int rem = pins % 4;
        const int sideCounts[4] = {
            base + (rem > 0 ? 1 : 0),
            base + (rem > 1 ? 1 : 0),
            base + (rem > 2 ? 1 : 0),
            base
        };
        const int maxSide = qMax(1, qMax(qMax(sideCounts[0], sideCounts[1]), qMax(sideCounts[2], sideCounts[3])));
        const qreal side = qMax(2.0 * pitch, maxSide * pitch + pitch);
        def.addPrimitive(SymbolPrimitive::createRect(QRectF(-side / 2.0, -side / 2.0, side, side), false));

        int pinNum = 1;
        for (int i = 0; i < sideCounts[0]; ++i) {
            const qreal y = -side / 2.0 + pitch + i * pitch;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(-side / 2.0 - 15.0, y), pinNum, QString::number(pinNum), "Right", 15.0));
            ++pinNum;
        }
        for (int i = 0; i < sideCounts[1]; ++i) {
            const qreal x = -side / 2.0 + pitch + i * pitch;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(x, side / 2.0 + 15.0), pinNum, QString::number(pinNum), "Up", 15.0));
            ++pinNum;
        }
        for (int i = 0; i < sideCounts[2]; ++i) {
            const qreal y = side / 2.0 - pitch - i * pitch;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(side / 2.0 + 15.0, y), pinNum, QString::number(pinNum), "Left", 15.0));
            ++pinNum;
        }
        for (int i = 0; i < sideCounts[3]; ++i) {
            const qreal x = side / 2.0 - pitch - i * pitch;
            def.addPrimitive(SymbolPrimitive::createPin(QPointF(x, -side / 2.0 - 15.0), pinNum, QString::number(pinNum), "Down", 15.0));
            ++pinNum;
        }
    }

    return def;
}

} // namespace

SymbolWizardPanel::SymbolWizardPanel(SymbolCanvas* canvas, QWidget* parent)
    : QWidget(parent)
    , m_canvas(canvas) {
    setupUI();
    refreshWizardTemplateList();
    if (m_wizardTemplateCombo->count() > 0) {
        m_wizardTemplateCombo->setCurrentIndex(0);
    }
    onWizardApplyTemplate();
    updateWizardTemplatePreview();
}

void SymbolWizardPanel::setupUI() {
    auto* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);

    auto* scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* content = new QWidget(scrollArea);
    auto* mainLayout = new QVBoxLayout(content);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    auto makeCard = [&](const QString& headerTitle, QWidget* parentW) -> std::pair<QFrame*, QVBoxLayout*> {
        auto* card = new QFrame(parentW);
        card->setObjectName("cadSection");
        auto* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(10, 8, 10, 9);
        cardLayout->setSpacing(5);
        auto* hdr = new QLabel(headerTitle.toUpper(), card);
        hdr->setObjectName("cadSectionHeader");
        cardLayout->addWidget(hdr);
        return {card, cardLayout};
    };

    // 1. Template Browser Card
    auto [browseCard, browseLayout] = makeCard("Template Browser", content);

    // Quick-preset chips
    auto* chipRow = new QHBoxLayout();
    chipRow->setContentsMargins(0, 0, 0, 0);
    chipRow->setSpacing(4);
    const QList<QPair<QString, QString>> quickPresets = {
        {"DIP-8", "ic_8pins"},
        {"QFP-32", "ic_qfn_32"},
        {"Op-Amp", "opamp_5"},
        {"MOSFET", "nmos_3"},
        {"D-FF", "d_flipflop"}
    };
    for (const auto& preset : quickPresets) {
        auto* chip = new QPushButton(preset.first, browseCard);
        chip->setObjectName("wizardChipBtn");
        chip->setCursor(Qt::PointingHandCursor);
        chip->setToolTip(QString("Jump to %1 template").arg(preset.first));
        connect(chip, &QPushButton::clicked, this, [this, id = preset.second]() {
            selectTemplateById(id);
        });
        chipRow->addWidget(chip);
    }
    browseLayout->addLayout(chipRow);

    auto* browseForm = new QFormLayout();
    browseForm->setSpacing(4);
    browseForm->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_wizardTemplateSearchEdit = new QLineEdit(browseCard);
    m_wizardTemplateSearchEdit->setPlaceholderText("Filter templates...");
    m_wizardTemplateSearchEdit->setClearButtonEnabled(true);

    m_wizardTemplateCombo = new QComboBox(browseCard);
    m_wizardTemplateCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_wizardTemplateCombo->setMinimumContentsLength(10);

    browseForm->addRow("Search:", m_wizardTemplateSearchEdit);
    browseForm->addRow("Template:", m_wizardTemplateCombo);
    browseLayout->addLayout(browseForm);

    m_wizardTemplateInfoLabel = new QLabel("No template selected", browseCard);
    m_wizardTemplateInfoLabel->setObjectName("wizardInfoTitle");
    browseLayout->addWidget(m_wizardTemplateInfoLabel);

    m_wizardTemplateDescLabel = new QLabel(browseCard);
    m_wizardTemplateDescLabel->setObjectName("wizardInfoDesc");
    m_wizardTemplateDescLabel->setWordWrap(true);
    m_wizardTemplateDescLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    browseLayout->addWidget(m_wizardTemplateDescLabel);

    m_wizardPreviewScene = new QGraphicsScene(this);
    m_wizardPreviewView = new QGraphicsView(m_wizardPreviewScene, browseCard);
    m_wizardPreviewView->setMinimumHeight(132);
    m_wizardPreviewView->setMaximumHeight(144);
    m_wizardPreviewView->setRenderHint(QPainter::Antialiasing, true);
    m_wizardPreviewView->setFrameShape(QFrame::NoFrame);
    m_wizardPreviewView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_wizardPreviewView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_wizardPreviewView->setDragMode(QGraphicsView::NoDrag);
    m_wizardPreviewView->installEventFilter(this);
    browseLayout->addWidget(m_wizardPreviewView);

    auto* applyTplBtn = new QPushButton("Apply Template to Settings", browseCard);
    applyTplBtn->setObjectName("secondaryAccentBtn");
    applyTplBtn->setCursor(Qt::PointingHandCursor);
    connect(applyTplBtn, &QPushButton::clicked, this, &SymbolWizardPanel::onWizardApplyTemplate);
    browseLayout->addWidget(applyTplBtn);

    mainLayout->addWidget(browseCard);

    // 2. Manual Generator Settings Card
    auto [genCard, genLayout] = makeCard("Generator Settings", content);
    auto* genForm = new QFormLayout();
    genForm->setSpacing(4);

    m_wizardStyleCombo = new QComboBox(genCard);
    m_wizardStyleCombo->addItems({"Dual (DIP/SOIC)", "Quad (QFP/QFN)"});
    genForm->addRow("Package:", m_wizardStyleCombo);

    m_pinCountSpin = new QSpinBox(genCard);
    m_pinCountSpin->setRange(2, 512);
    m_pinCountSpin->setValue(8);
    genForm->addRow("Pins:", m_pinCountSpin);

    m_pinSpacingSpin = new QDoubleSpinBox(genCard);
    m_pinSpacingSpin->setRange(1, 50);
    m_pinSpacingSpin->setSingleStep(2.54);
    m_pinSpacingSpin->setValue(10.0);
    m_pinSpacingSpin->setSuffix(" u");
    genForm->addRow("Pitch:", m_pinSpacingSpin);

    m_bodyWidthSpin = new QDoubleSpinBox(genCard);
    m_bodyWidthSpin->setRange(5, 500);
    m_bodyWidthSpin->setValue(50.0);
    m_bodyWidthSpin->setSuffix(" u");
    genForm->addRow("Width:", m_bodyWidthSpin);

    genLayout->addLayout(genForm);

    auto* wizBtn = new QPushButton("Generate Symbol", genCard);
    wizBtn->setObjectName("primaryBtn");
    wizBtn->setCursor(Qt::PointingHandCursor);
    wizBtn->setMinimumHeight(26);
    connect(wizBtn, &QPushButton::clicked, this, &SymbolWizardPanel::onWizardGenerate);
    genLayout->addWidget(wizBtn);

    mainLayout->addWidget(genCard);

    // 3. Import & Library Actions Card (compact 2x2 grid)
    auto [actCard, actLayout] = makeCard("Import & Templates", content);
    auto* actGrid = new QGridLayout();
    actGrid->setSpacing(4);

    auto* importSubcktBtn2 = new QPushButton("SPICE .subckt", actCard);
    importSubcktBtn2->setCursor(Qt::PointingHandCursor);
    connect(importSubcktBtn2, &QPushButton::clicked, this, &SymbolWizardPanel::importSpiceSubcircuitRequested);

    auto* importBtn = new QPushButton("KiCad .sym", actCard);
    importBtn->setCursor(Qt::PointingHandCursor);
    connect(importBtn, &QPushButton::clicked, this, &SymbolWizardPanel::importKicadSymbolRequested);

    auto* importLtBtn = new QPushButton("SPICE .asy", actCard);
    importLtBtn->setCursor(Qt::PointingHandCursor);
    connect(importLtBtn, &QPushButton::clicked, this, &SymbolWizardPanel::importLtspiceSymbolRequested);

    auto* saveTplBtn = new QPushButton("Save Template", actCard);
    saveTplBtn->setCursor(Qt::PointingHandCursor);
    connect(saveTplBtn, &QPushButton::clicked, this, &SymbolWizardPanel::onWizardSaveTemplate);

    actGrid->addWidget(importSubcktBtn2, 0, 0);
    actGrid->addWidget(importBtn,        0, 1);
    actGrid->addWidget(importLtBtn,      1, 0);
    actGrid->addWidget(saveTplBtn,       1, 1);
    actLayout->addLayout(actGrid);

    mainLayout->addWidget(actCard);
    mainLayout->addStretch();

    // Connections
    connect(m_wizardTemplateSearchEdit, &QLineEdit::textChanged,
            this, &SymbolWizardPanel::onWizardTemplateSearchChanged);
    scrollArea->setWidget(content);
    outerLayout->addWidget(scrollArea);

    connect(m_wizardTemplateCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { onWizardApplyTemplate(); });
    connect(m_wizardStyleCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, [this](int) { updateWizardTemplatePreview(); });
    connect(m_pinCountSpin, qOverload<int>(&QSpinBox::valueChanged),
            this, [this](int) { updateWizardTemplatePreview(); });
    connect(m_pinSpacingSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](double) { updateWizardTemplatePreview(); });
    connect(m_bodyWidthSpin, qOverload<double>(&QDoubleSpinBox::valueChanged),
            this, [this](double) { updateWizardTemplatePreview(); });

    applyTheme();
}

bool SymbolWizardPanel::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_wizardPreviewView &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        if (m_wizardPreviewScene && !m_wizardPreviewScene->sceneRect().isEmpty()) {
            m_wizardPreviewView->fitInView(m_wizardPreviewScene->sceneRect(), Qt::KeepAspectRatio);
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SymbolWizardPanel::selectTemplateById(const QString& templateId) {
    if (!m_wizardTemplateCombo) return;
    if (m_wizardTemplateSearchEdit && !m_wizardTemplateSearchEdit->text().isEmpty()) {
        m_wizardTemplateSearchEdit->clear();
    }
    const int idx = m_wizardTemplateCombo->findData(templateId, Qt::UserRole);
    if (idx >= 0) {
        m_wizardTemplateCombo->setCurrentIndex(idx);
    }
}

void SymbolWizardPanel::applyTheme() {
    PCBTheme* theme = ThemeManager::theme();
    if (!theme) return;

    const bool isLight = (theme->type() == PCBTheme::Light);
    const bool isEng = (theme->type() == PCBTheme::Engineering);
    const QString bg = theme->panelBackground().name();
    const QString cardBg = isLight ? "#f8fafc" : (isEng ? "#0f1a2e" : "#1c1f26");
    const QString previewBg = isLight ? "#ffffff" : (isEng ? "#060b16" : "#111318");
    const QString border = isLight ? "#cbd5e1" : (isEng ? "#1e3a5f" : "#2e3340");
    const QString fg = theme->textColor().name();
    const QString muted = theme->textSecondary().name();
    const QString accent = isEng ? "#06b6d4" : (isLight ? "#2563eb" : "#3b82f6");
    const QString accentHover = isEng ? "#0891b2" : (isLight ? "#1d4ed8" : "#2563eb");
    const QString chipBg = isLight ? "#e2e8f0" : (isEng ? "#172554" : "#252a36");
    const QString chipHover = isLight ? "#dbeafe" : (isEng ? "#0e7490" : "#323a4c");
    const QString secBtnBg = isLight ? "#eff6ff" : (isEng ? "#0c2d48" : "#1e293b");

    setStyleSheet(QString(
        "SymbolWizardPanel { background-color: %1; }"
        "QFrame#cadSection {"
        "  background: transparent;"
        "  border: none;"
        "  border-bottom: 1px solid %2;"
        "  border-radius: 0px;"
        "}"
        "QLabel#cadSectionHeader {"
        "  background: transparent;"
        "  color: %5;"
        "  font-size: 9px;"
        "  font-weight: 700;"
        "  letter-spacing: 0.9px;"
        "}"
        "QLabel#wizardInfoTitle {"
        "  background: transparent;"
        "  color: %4;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"
        "QLabel#wizardInfoDesc {"
        "  background: transparent;"
        "  color: %5;"
        "  font-size: 10px;"
        "}"
        "QPushButton#wizardChipBtn {"
        "  background-color: %6;"
        "  color: %4;"
        "  border: 1px solid %2;"
        "  border-radius: 3px;"
        "  padding: 2px 4px;"
        "  font-size: 9px;"
        "  font-weight: 600;"
        "}"
        "QPushButton#wizardChipBtn:hover {"
        "  background-color: %7;"
        "  border-color: %3;"
        "}"
        "QPushButton#primaryBtn {"
        "  background-color: %3;"
        "  color: #ffffff;"
        "  border: none;"
        "  border-radius: 4px;"
        "  padding: 4px 10px;"
        "  font-size: 11px;"
        "  font-weight: 700;"
        "}"
        "QPushButton#primaryBtn:hover {"
        "  background-color: %8;"
        "}"
        "QPushButton#secondaryAccentBtn {"
        "  background-color: %6;"
        "  color: %4;"
        "  border: 1px solid %2;"
        "  border-radius: 3px;"
        "  padding: 3px 8px;"
        "  font-size: 10px;"
        "  font-weight: 600;"
        "}"
        "QPushButton#secondaryAccentBtn:hover {"
        "  background-color: %7;"
        "  border-color: %3;"
        "}"
        "QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { padding: 2px 6px; font-size: 11px; border-radius: 3px; }"
        "QPushButton { padding: 3px 6px; font-size: 10px; border-radius: 3px; }"
    ).arg(bg, border, accent, fg, muted, chipBg, chipHover, accentHover));

    if (m_wizardPreviewView) {
        m_wizardPreviewView->setBackgroundBrush(QBrush(QColor(previewBg)));
        m_wizardPreviewView->setStyleSheet(
            QString("QGraphicsView { background-color: %1; border: 1px solid %2; border-radius: 6px; }")
                .arg(previewBg, border));
    }
    updateWizardTemplatePreview();
}

void SymbolWizardPanel::setProjectKey(const QString& key) {
    m_projectKey = key.trimmed();
    if (!m_projectKey.isEmpty()) {
        const QString projectTpl = projectWizardTemplatesPath(m_projectKey);
        const QString legacyTpl = legacyGlobalWizardTemplatesPath();
        if (!projectTpl.isEmpty() && !QFileInfo::exists(projectTpl) && QFileInfo::exists(legacyTpl)) {
            QDir().mkpath(QFileInfo(projectTpl).absolutePath());
            QFile::copy(legacyTpl, projectTpl);
        }
        ensureProjectWizardTemplatesFile(m_projectKey);
    }
    refreshWizardTemplateList(m_wizardTemplateSearchEdit ? m_wizardTemplateSearchEdit->text() : QString());
    onWizardApplyTemplate();
}

void SymbolWizardPanel::refreshWizardTemplateList(const QString& query) {
    if (!m_wizardTemplateCombo) return;

    const QString selectedId = m_wizardTemplateCombo->currentData(Qt::UserRole).toString();
    const QString q = query.trimmed().toLower();
    m_wizardTemplateCombo->clear();

    const QList<WizardTemplateDef> defs = wizardTemplateDefsForProject(m_projectKey);
    for (const WizardTemplateDef& tpl : defs) {
        const QString haystack = (tpl.name + " " + tpl.id + " " + tpl.description + " " + tpl.defaultCategory).toLower();
        if (!q.isEmpty() && !haystack.contains(q)) continue;
        m_wizardTemplateCombo->addItem(QString("%1  [%2]").arg(tpl.name, tpl.defaultCategory), tpl.id);
    }

    if (m_wizardTemplateCombo->count() == 0) {
        if (m_wizardTemplateInfoLabel) m_wizardTemplateInfoLabel->setText("No templates match search.");
        if (m_wizardTemplateDescLabel) m_wizardTemplateDescLabel->clear();
        updateWizardTemplatePreview();
        return;
    }
    const int restoreIdx = m_wizardTemplateCombo->findData(selectedId, Qt::UserRole);
    m_wizardTemplateCombo->setCurrentIndex(restoreIdx >= 0 ? restoreIdx : 0);
    updateWizardTemplatePreview();
}

void SymbolWizardPanel::onWizardTemplateSearchChanged(const QString& text) {
    refreshWizardTemplateList(text);
}

void SymbolWizardPanel::onWizardApplyTemplate() {
    if (!m_wizardTemplateCombo || m_wizardTemplateCombo->count() == 0) return;
    const QList<WizardTemplateDef> defs = wizardTemplateDefsForProject(m_projectKey);
    const QString id = m_wizardTemplateCombo->currentData(Qt::UserRole).toString();
    const WizardTemplateDef* tpl = findWizardTemplate(id, defs);
    if (!tpl) return;

    if (tpl->kind == "ic_dual") {
        m_wizardStyleCombo->setCurrentText("Dual (DIP/SOIC)");
        m_pinCountSpin->setValue(qMax(2, tpl->pins));
        m_pinSpacingSpin->setValue(tpl->pitch);
        m_bodyWidthSpin->setValue(tpl->width);
    } else if (tpl->kind == "ic_quad") {
        m_wizardStyleCombo->setCurrentText("Quad (QFP/QFN)");
        m_pinCountSpin->setValue(qMax(4, tpl->pins));
        m_pinSpacingSpin->setValue(tpl->pitch);
        m_bodyWidthSpin->setValue(tpl->width);
    }

    if (m_wizardTemplateInfoLabel) {
        m_wizardTemplateInfoLabel->setText(
            QString("%1  |  %2  |  %3 pins")
                .arg(tpl->name, tpl->defaultCategory, QString::number(qMax(0, tpl->pins))));
    }
    if (m_wizardTemplateDescLabel) {
        m_wizardTemplateDescLabel->setText(tpl->description.trimmed().isEmpty()
            ? QString("Template ID: %1").arg(tpl->id)
            : QString("%1\nID: %2").arg(tpl->description, tpl->id));
    }

    Q_EMIT templateApplied(tpl->defaultSymbolName, tpl->defaultPrefix, tpl->defaultCategory);

    updateWizardTemplatePreview();
}

void SymbolWizardPanel::updateWizardTemplatePreview() {
    if (!m_wizardPreviewScene || !m_wizardPreviewView) return;
    m_wizardPreviewScene->clear();

    if (!m_wizardTemplateCombo || m_wizardTemplateCombo->count() == 0) {
        return;
    }

    const QString id = m_wizardTemplateCombo->currentData(Qt::UserRole).toString();
    const QList<WizardTemplateDef> defs = wizardTemplateDefsForProject(m_projectKey);
    const WizardTemplateDef* tpl = findWizardTemplate(id, defs);
    if (!tpl) return;

    SymbolDefinition previewDef;
    if (tpl->kind == "logic") {
        previewDef = buildLogicTemplateSymbol(*tpl,
                                             tpl->defaultSymbolName.isEmpty() ? tpl->name : tpl->defaultSymbolName,
                                             tpl->defaultPrefix.isEmpty() ? "U" : tpl->defaultPrefix,
                                             tpl->defaultCategory.isEmpty() ? "Digital" : tpl->defaultCategory);
    } else if (tpl->kind == "symbol" && !tpl->symbolJson.isEmpty()) {
        previewDef = SymbolDefinition::fromJson(tpl->symbolJson);
    } else {
        WizardTemplateDef previewTpl = *tpl;
        if (m_wizardStyleCombo) {
            previewTpl.kind = m_wizardStyleCombo->currentText().startsWith("Quad") ? "ic_quad" : "ic_dual";
        }
        if (m_pinCountSpin) previewTpl.pins = m_pinCountSpin->value();
        if (m_pinSpacingSpin) previewTpl.pitch = m_pinSpacingSpin->value();
        if (m_bodyWidthSpin) previewTpl.width = m_bodyWidthSpin->value();
        if (previewTpl.pitch < 20.0) previewTpl.pitch = 20.0;
        if (previewTpl.width < 68.0) previewTpl.width = 68.0;
        previewDef = buildIcTemplateSymbol(previewTpl,
                                           tpl->defaultSymbolName.isEmpty() ? tpl->name : tpl->defaultSymbolName,
                                           tpl->defaultPrefix.isEmpty() ? "U" : tpl->defaultPrefix,
                                           tpl->defaultCategory.isEmpty() ? "IC" : tpl->defaultCategory);
    }

    if (m_canvas) {
        for (const SymbolPrimitive& prim : previewDef.primitives()) {
            if (QGraphicsItem* item = m_canvas->buildVisual(prim, -1)) {
                item->setFlag(QGraphicsItem::ItemIsSelectable, false);
                item->setFlag(QGraphicsItem::ItemIsMovable, false);
                m_wizardPreviewScene->addItem(item);
            }
        }
    }

    QRectF bounds = m_wizardPreviewScene->itemsBoundingRect();
    if (!bounds.isValid() || bounds.isEmpty()) {
        bounds = QRectF(-40, -30, 80, 60);
    }
    bounds = bounds.adjusted(-12, -12, 12, 12);
    m_wizardPreviewScene->setSceneRect(bounds);
    m_wizardPreviewView->fitInView(bounds, Qt::KeepAspectRatio);
}

void SymbolWizardPanel::onWizardGenerate() {
    const QString templateId = m_wizardTemplateCombo
        ? m_wizardTemplateCombo->currentData(Qt::UserRole).toString()
        : QString();
    const QList<WizardTemplateDef> defs = wizardTemplateDefsForProject(m_projectKey);
    const WizardTemplateDef* tpl = findWizardTemplate(templateId, defs);

    SymbolDefinition newDef;

    if (tpl && tpl->kind == "symbol" && !tpl->symbolJson.isEmpty()) {
        newDef = SymbolDefinition::fromJson(tpl->symbolJson);
        Q_EMIT symbolGenerated(newDef);
        return;
    }

    if (tpl && tpl->kind == "logic") {
        newDef = buildLogicTemplateSymbol(*tpl, tpl->defaultSymbolName, tpl->defaultPrefix, tpl->defaultCategory);
        Q_EMIT symbolGenerated(newDef);
        return;
    }

    const int    pins  = m_pinCountSpin->value();
    const qreal  pitch = m_pinSpacingSpin->value();
    const qreal  bW    = m_bodyWidthSpin->value();
    const QString style = m_wizardStyleCombo->currentText();

    if (style.startsWith("Dual")) {
        const int   leftCount  = (pins + 1) / 2;
        const int   rightCount = pins / 2;
        const qreal bHeight    = qMax(2.0 * pitch, leftCount * pitch + pitch);

        newDef.addPrimitive(SymbolPrimitive::createRect(
            QRectF(-bW/2, -bHeight/2, bW, bHeight), false));

        for (int i = 0; i < leftCount; ++i) {
            qreal y = -bHeight/2 + pitch + i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(-bW/2 - 15, y), i + 1, QString::number(i + 1), "Right", 15));
        }
        for (int i = 0; i < rightCount; ++i) {
            qreal y = bHeight/2 - pitch - i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(bW/2 + 15, y), leftCount + i + 1,
                QString::number(leftCount + i + 1), "Left", 15));
        }
    } else {
        // Quad: distribute remainder pins across sides instead of dropping pins % 4
        const int base = pins / 4;
        const int rem  = pins % 4;
        const int sideCounts[4] = {
            base + (rem > 0 ? 1 : 0),
            base + (rem > 1 ? 1 : 0),
            base + (rem > 2 ? 1 : 0),
            base
        };
        const int   maxSide = qMax(1, qMax(qMax(sideCounts[0], sideCounts[1]), qMax(sideCounts[2], sideCounts[3])));
        const qreal side    = qMax(2.0 * pitch, maxSide * pitch + pitch);

        newDef.addPrimitive(SymbolPrimitive::createRect(
            QRectF(-side/2, -side/2, side, side), false));

        int pinNum = 1;
        // Left
        for (int i = 0; i < sideCounts[0]; ++i) {
            qreal y = -side/2 + pitch + i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(-side/2 - 15, y), pinNum, QString::number(pinNum), "Right", 15));
            ++pinNum;
        }
        // Bottom
        for (int i = 0; i < sideCounts[1]; ++i) {
            qreal x = -side/2 + pitch + i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(x, side/2 + 15), pinNum, QString::number(pinNum), "Up", 15));
            ++pinNum;
        }
        // Right
        for (int i = 0; i < sideCounts[2]; ++i) {
            qreal y = side/2 - pitch - i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(side/2 + 15, y), pinNum, QString::number(pinNum), "Left", 15));
            ++pinNum;
        }
        // Top
        for (int i = 0; i < sideCounts[3]; ++i) {
            qreal x = side/2 - pitch - i * pitch;
            newDef.addPrimitive(SymbolPrimitive::createPin(
                QPointF(x, -side/2 - 15), pinNum, QString::number(pinNum), "Down", 15));
            ++pinNum;
        }
    }

    Q_EMIT symbolGenerated(newDef);
}

void SymbolWizardPanel::onWizardSaveTemplate() {
    Q_EMIT saveCurrentAsTemplateRequested();
}

void SymbolWizardPanel::saveTemplate(const SymbolDefinition& def) {
    if (def.primitives().isEmpty()) {
        QMessageBox::warning(this, "Save Wizard Template", "Current symbol is empty.");
        return;
    }

    const QString defaultName = def.name().trimmed().isEmpty()
        ? QStringLiteral("Custom Symbol")
        : def.name().trimmed();

    bool ok = false;
    const QString templateName = QInputDialog::getText(
        this,
        "Save Wizard Template",
        "Template name:",
        QLineEdit::Normal,
        defaultName,
        &ok).trimmed();
    if (!ok || templateName.isEmpty()) return;

    SymbolDefinition current = def;
    current.setName(templateName);

    int pinCount = 0;
    for (const SymbolPrimitive& prim : current.primitives()) {
        if (prim.type == SymbolPrimitive::Pin) ++pinCount;
    }

    WizardTemplateDef tpl;
    tpl.id = uniqueWizardTemplateId(m_projectKey, sanitizeWizardTemplateId(templateName));
    tpl.name = templateName;
    tpl.description = current.description().trimmed().isEmpty()
        ? QString("Saved template from symbol \"%1\"").arg(current.name())
        : current.description();
    tpl.kind = "symbol";
    tpl.defaultCategory = current.category().trimmed().isEmpty() ? "Custom" : current.category().trimmed();
    tpl.defaultPrefix = current.referencePrefix().trimmed().isEmpty() ? "U" : current.referencePrefix().trimmed();
    tpl.defaultSymbolName = current.name().trimmed().isEmpty() ? templateName : current.name().trimmed();
    tpl.pins = pinCount;
    tpl.symbolJson = current.toJson();

    QString error;
    if (!upsertWizardTemplate(m_projectKey, tpl, &error)) {
        QMessageBox::critical(this, "Save Wizard Template",
                               error.isEmpty() ? "Failed to save template." : error);
        return;
    }

    refreshWizardTemplateList(m_wizardTemplateSearchEdit ? m_wizardTemplateSearchEdit->text() : QString());
    if (m_wizardTemplateCombo) {
        const int idx = m_wizardTemplateCombo->findData(tpl.id, Qt::UserRole);
        if (idx >= 0) m_wizardTemplateCombo->setCurrentIndex(idx);
    }

    Q_EMIT templateSaved(tpl.name, current);
}
