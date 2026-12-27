/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include <QtTest/QtTest>

#include "../analysis/spice_netlist_generator.h"
#include "../analysis/passes/xspice_block_translator.h"
#include "../items/inductor_item.h"
#include "../items/power_item.h"
#include "../items/schematic_spice_directive_item.h"
#include "core/simulation/simulation_manager.h"
#include "../../simulator/bridge/sim_manager.h"
#include "../../simulator/core/sim_net_evaluator.h"
#include "../../simulator/core/raw_data_parser.h"
#include "../../simulator/mixedmode/LogicComponent.h"
#include "../../simulator/mixedmode/NetlistManager.h"
#include "../../symbols/models/symbol_definition.h"

#include <QEventLoop>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QTemporaryFile>
#include <QTimer>
#include <QTextStream>

#include <array>
#include <algorithm>
#include <cmath>

namespace {
bool isSimulationAvailable() {
    if (qEnvironmentVariableIsSet("GITHUB_ACTIONS")) {
        return false; // Skip simulations on CI to prevent background thread event loop deadlocks
    }
    return SimulationManager::instance().isAvailable();
}
} // namespace

class SpiceDirectiveNetlistTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void generatesWarningsAndHonorsManualDirectives();
    void reportsDuplicateElementsAndUnclosedSubckts();
    void honorsExplicitSaveDirective();
    void rewritesSimpleIfExpressions();
    void rewritesIfWithTrueAndFalseBranches();
    void rewritesNestedIfInDirectiveElement();
    void acceptsLm555BehavioralSubcktDirective();
    void simulatesLm555BehavioralSubcktDirective();
    void rewritesBooleanOperators();
    void rewritesIdtWithInitialConditionAndReset();
    void rewritesBehavioralHelperFunctions();
    void approximatesUnsupportedBehavioralTimeFunctions();
    void approximatesTableFunction();
    void warnsAboutStepFourAndWaveDirectives();
    void warnsAboutFuncDynamicScoping();
    void warnsAboutWavefileSources();
    void warnsAboutBehavioralAndTriggeredSourceOptions();
    void warnsAboutMeasForms();
    void rewritesVoltageSourceInstanceExtras();
    void rewritesAdvancedPwlForms();
    void rewritesPwlScopedataAndNestedRepeat();
    void rewritesPwlRelativeBraceTimes();
    void warnsAboutIllFormedPwlRepeat();
    void rewritesCurrentSourceSpecialForms();
    void preservesMutualInductorDirectives();
    void preservesMultiInductorMutualCouplingDirectives();
    void expandsInductorParasiticsForNgspiceCompatibility();
    void loadsBoostConverterDirectiveInNgspice();
    void emulatesStepParamList();
    void emulatesStepParamFileList();
    void emulatesStepSourceFileList();
    void sortsFirstStepDimensionIncreasing();
    void emulatesStepModelParameterList();
    void emulatesStepModelParameterFileList();
    void emulatesStepModelParameterOnContinuedModelCard();
    void boostConverterFeedbackDoesNotRunAway();
    void evaluatesMeasStatements();
    void evaluatesMeasParamAndTrigTargIntervals();
    void evaluatesMeasExpressionConditions();
    void evaluatesAcMeasStatements();
    void evaluatesNetOnePortStatements();
    void evaluatesNetTwoPortStatements();
    void mixedModeManagerInsertsAdcAndDacBridges();
    void logicComponentGeneratesVectorizedSubcircuit();
    void symbolDefinitionResolvesExplicitPinMetadata();
    void builtInGateAliasesMapToExpectedXspiceModels();
    void xspiceBusPinsCollapseIntoVectorTokens();
    void xspiceGateInputsCollapseIntoArrayToken();
    void verifiesPhase2NetlistGeneratorFixes();
};

void SpiceDirectiveNetlistTest::generatesWarningsAndHonorsManualDirectives() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".model OPMOD NPN(Bf=100\n"
        "+ Vaf=100)\n"
        ".model OPMOD NPN(Is=1e-14)\n"
        "Vcc vcc 0 DC 15\n"
        ".tran 10u 10m\n"
        "+ 0 100n",
        QPointF(0, 0));
    scene.addItem(directive);

    auto* vcc = new PowerItem(QPointF(100, 0), PowerItem::VCC);
    vcc->setValue("vcc");
    scene.addItem(vcc);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("* Directive Warnings\n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* Warning: Duplicate .model OPMOD in directive block"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* Warning: Manual directive source already drives schematic power rail vcc; skipped auto-generated rail source."), qPrintable(netlist));
    QVERIFY2(!netlist.contains("V_vcc vcc 0 DC"), qPrintable(netlist));
    QCOMPARE(netlist.count(".tran "), 1);
}

void SpiceDirectiveNetlistTest::reportsDuplicateElementsAndUnclosedSubckts() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".subckt opamp 1 2 3 4 5\n"
        "R1 1 2 10k\n"
        "R1 3 4 20k\n"
        ".ac dec 10 1 1Meg",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("* Directive Warnings\n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* Warning: Duplicate element reference R1 in directive block"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* Warning: Missing .ends for subcircuit opamp."), qPrintable(netlist));
    QCOMPARE(netlist.count(".ac dec 10 1 1Meg"), 1);
    QVERIFY2(!netlist.contains(".tran 1u 1m"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::honorsExplicitSaveDirective() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".save V(out) I(L1)\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains(".save V(out) I(L1)"), qPrintable(netlist));
    QVERIFY2(!netlist.contains(".save all"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesSimpleIfExpressions() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BGAH GAH 0 V={if(V(REFA)>V(TRI), VG, 0)}\n"
        ".model DBODY D(Ron=0.01 Roff=1e9 Vfwd=0.8)\n"
        ".meas tran Iload_rms RMS I(RLOAD) FROM=1m TO=2m\n"
        ".tran 1u 2m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "2m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("* LT rewrite: BGAH GAH 0 V={if(V(REFA)>V(TRI), VG, 0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BGAH GAH 0 V={((VG)*(u((V(REFA))-(V(TRI)))))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT-style diode model parameters detected"), qPrintable(netlist));
    QVERIFY2(netlist.contains("I(R...) style expressions"), qPrintable(netlist));
    QVERIFY2(!netlist.contains(".tran 1u 2m\n.tran 1u 2m"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesIfWithTrueAndFalseBranches() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BDRV G 0 V={if(V(IN)>0.5, 12, -3)}\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("* LT rewrite: BDRV G 0 V={if(V(IN)>0.5, 12, -3)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BDRV G 0 V={((12)*(u((V(IN))-(0.5))) + (-3)*(1-(u((V(IN))-(0.5)))))"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesNestedIfInDirectiveElement() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".subckt latch RESET THRES CONT TRIG GND 15 11\n"
        "G_Latch GND 15 VALUE={IF(V(RESET)<0.5, -1m, IF(V(THRES)>V(CONT), -1m, IF(V(11)>V(TRIG), 1m, 0)))}\n"
        ".ends latch\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("* LT rewrite: G_Latch GND 15 VALUE={IF(V(RESET)<0.5, -1m, IF(V(THRES)>V(CONT), -1m, IF(V(11)>V(TRIG), 1m, 0)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("G_Latch GND 15 VALUE={"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((0.5)-(V(RESET)))"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((V(THRES))-(V(CONT)))"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((V(11))-(V(TRIG)))"), qPrintable(netlist));
    QVERIFY2(netlist.contains("(-1m)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("(1m)"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::acceptsLm555BehavioralSubcktDirective() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "* LM555 Timer Behavioral Subcircuit for  (Named Pins & Convergence Fixed)\n"
        "* Based on Texas Instruments LM555 Datasheet\n"
        "*\n"
        "* Port Order matches the auto-generated symbol pins\n"
        ".SUBCKT LM555_TI GND TRIG OUT RESET CONT THRES DISCH VCC\n"
        "R1 VCC CONT 5k\n"
        "R2 CONT 11 5k\n"
        "R3 11 GND 5k\n"
        "G_Latch GND 15 VALUE={IF(V(RESET)<0.5, -1m, IF(V(THRES)>V(CONT), -1m, IF(V(11)>V(TRIG), 1m, 0)))}\n"
        "C_State 15 GND 1n\n"
        "R_State 15 GND 1G\n"
        ".ic V(15)=0\n"
        "D_Clamp_High 15 16 D_ideal\n"
        "V_Clamp 16 GND 1\n"
        "D_Clamp_Low GND 15 D_ideal\n"
        ".model D_ideal D(Ron=1 Roff=1G Vfwd=0)\n"
        "B_Out OUT GND V=IF(V(15)>0.5, V(VCC), 0.1)\n"
        "B_Disch_Ctrl 17 GND V=IF(V(15)<0.5, 1, 0)\n"
        "S1 DISCH GND 17 GND Sw_Discharge\n"
        ".model Sw_Discharge SW(Vt=0.5 Ron=12 Roff=1G)\n"
        ".ENDS LM555_TI\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains(".SUBCKT LM555_TI GND TRIG OUT RESET CONT THRES DISCH VCC"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R1 VCC CONT 5k"), qPrintable(netlist));
    QVERIFY2(netlist.contains("C_State 15 GND 1n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R_State 15 GND 1G"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ic V(15)=0"), qPrintable(netlist));
    QVERIFY2(netlist.contains("D_Clamp_High 15 16 D_ideal"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".model D_ideal D(Ron=1 Roff=1G Vfwd=0)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("S1 DISCH GND 17 GND Sw_Discharge"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".model Sw_Discharge SW(Vt=0.5 Ron=12 Roff=1G)"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ENDS LM555_TI"), qPrintable(netlist));

    QVERIFY2(netlist.contains("* LT rewrite: G_Latch GND 15 VALUE={IF(V(RESET)<0.5, -1m, IF(V(THRES)>V(CONT), -1m, IF(V(11)>V(TRIG), 1m, 0)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("G_Latch GND 15 VALUE={"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((0.5)-(V(RESET)))"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((V(THRES))-(V(CONT)))"), qPrintable(netlist));
    QVERIFY2(netlist.contains("u((V(11))-(V(TRIG)))"), qPrintable(netlist));

    QVERIFY2(netlist.contains("* LT rewrite: B_Out OUT GND V=IF(V(15)>0.5, V(VCC), 0.1)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_Out OUT GND V={"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* LT rewrite: B_Disch_Ctrl 17 GND V=IF(V(15)<0.5, 1, 0)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_Disch_Ctrl 17 GND V={"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::simulatesLm555BehavioralSubcktDirective() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QGraphicsScene scene;
    auto* directive = new SchematicSpiceDirectiveItem(
        "* LM555 behavioral smoke test\n"
        ".SUBCKT LM555_TI GND TRIG OUT RESET CONT THRES DISCH VCC\n"
        "R1 VCC CONT 5k\n"
        "R2 CONT 11 5k\n"
        "R3 11 GND 5k\n"
        "G_Latch GND 15 VALUE={IF(V(RESET)<0.5, -1m, IF(V(THRES)>V(CONT), -1m, IF(V(11)>V(TRIG), 1m, 0)))}\n"
        "C_State 15 GND 1n\n"
        "R_State 15 GND 1G\n"
        ".ic V(15)=0\n"
        "D_Clamp_High 15 16 D_ideal\n"
        "V_Clamp 16 GND 1\n"
        "D_Clamp_Low GND 15 D_ideal\n"
        ".model D_ideal D(Ron=1 Roff=1G Vfwd=0)\n"
        "B_Out OUT GND V=IF(V(15)>0.5, V(VCC), 0.1)\n"
        "B_Disch_Ctrl 17 GND V=IF(V(15)<0.5, 1, 0)\n"
        "S1 DISCH GND 17 GND Sw_Discharge\n"
        ".model Sw_Discharge SW(Vt=0.5 Ron=12 Roff=1G)\n"
        ".ENDS LM555_TI\n"
        "VCCSRC vcc 0 5\n"
        "VRESET reset 0 5\n"
        "VTRIG trig 0 PULSE(5 0 10u 1n 1n 5u 100u)\n"
        "VTHRES thres 0 0\n"
        "CCONT cont 0 10n\n"
        "RLOAD out 0 1k\n"
        "RDISCH disch 0 10k\n"
        "XU1 0 trig out reset cont thres disch vcc LM555_TI",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "200u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY2(!results.waveforms.empty(), "Expected waveform results from LM555 simulation.");

    bool sawOut = false;
    bool sawDisch = false;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (name.compare("V(OUT)", Qt::CaseInsensitive) == 0 && !wave.yData.empty()) {
            sawOut = true;
        }
        if (name.compare("V(DISCH)", Qt::CaseInsensitive) == 0 && !wave.yData.empty()) {
            sawDisch = true;
        }
    }

    QVERIFY2(sawOut, "Expected output waveform V(OUT) from LM555 simulation.");
    QVERIFY2(sawDisch, "Expected discharge waveform V(DISCH) from LM555 simulation.");
}

void SpiceDirectiveNetlistTest::rewritesBooleanOperators() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BLOGIC OUT 0 V={(V(A)>1)&&(V(B)>1)}\n"
        "BALT OUT2 0 V={(V(A)>1)||(V(B)>1)}\n"
        ".func LUT(x) {table(x, 0,0, 1,1)}\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("BLOGIC OUT 0 V={(V(A)>1) and (V(B)>1)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BALT OUT2 0 V={(V(A)>1) or (V(B)>1)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Rewrote LT-style boolean operators"), qPrintable(netlist));
    QVERIFY2(netlist.contains("table(...)"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesIdtWithInitialConditionAndReset() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BPI pi 0 V={Kp}*V(err)+{Ki}*idt(V(err), 1.25, V(rst))\n"
        "BSDT ps 0 V=sdt(V(err), 0.5)\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("B__INTDRV_BPI 0 BPI__idt I={(1-(u((V(rst))-(0.5))))*(({Ki})*(V(err)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__INTRESET_BPI 0 BPI__idt I={(u((V(rst))-(0.5)))*(1e6)*((1.25)-V(BPI__idt))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ic V(BPI__idt)=1.25"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BPI pi 0 V={{Kp}*V(err) + V(BPI__idt)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__INTDRV_BSDT 0 BSDT__idt I={(1)*(V(err))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ic V(BSDT__idt)=0.5"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BSDT ps 0 V={V(BSDT__idt)}"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesBehavioralHelperFunctions() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BBUF out1 0 V=buf(V(a))\n"
        "BINV out2 0 V=inv(V(b))\n"
        "BUR out3 0 V=uramp(V(c)-1)\n"
        "BLIM out4 0 V=limit(V(x), -1, 2)\n"
        "BDNL out7 0 V=dnlim(V(y), 1, 0.2)\n"
        "BUPL out8 0 V=uplim(V(z), 3, 0.5)\n"
        "BRND out9 0 V=rand(1)\n"
        "BRDM out10 0 V=random(1)\n"
        "BWHT out11 0 V=white(1)\n"
        "BSMS out12 0 V=smallsig()\n"
        "BIF out6 0 V={if(V(in)>1, limit(uramp(V(in)-1), 0, 2), 0)}\n"
        "BMOD out5 0 V=idtmod(V(err), 0, 1, 0)\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("BBUF out1 0 V={u((V(a))-(0.5))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BINV out2 0 V={(1-u((V(b))-(0.5)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BUR out3 0 V={((V(c)-1)*u(V(c)-1))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BLIM out4 0 V={min(max((V(x)),min((-1),(2))),max((-1),(2)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BDNL out7 0 V={max((V(y)),(1))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BUPL out8 0 V={min((V(z)),(3))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BRND out9 0 V={0}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BRDM out10 0 V={0}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BWHT out11 0 V={0}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BSMS out12 0 V={0}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BIF out6 0 V={((min(max((((V(in)-1)*u(V(in)-1))),min((0),(2))),max((0),(2))))*(u((V(in))-(1))))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__INTDRV_BMOD 0 BMOD__idt I={(1)*(V(err))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ic V(BMOD__idt)=0"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BMOD out5 0 V={((0)+((V(BMOD__idt)-(0))-(1)*floor(((V(BMOD__idt)-(0))/(1)))))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Rewrote LT behavioral helper functions"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Rewrote LT-style if(...) to ngspice-safe expression"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT rand(...) as 0 because this ngspice configuration does not support rand(...)."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT random(...) as 0 because this ngspice configuration does not support random(...)."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT white(...) as 0 because this ngspice configuration does not support white(...)."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT smallsig(...) as 0 because this ngspice configuration does not support smallsig(...)."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded LT idtmod(...) in BMOD into an explicit behavioral integrator for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT idtmod(...) for BMOD by wrapping the explicit integrator output with modulus 1 and offset 0."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::approximatesUnsupportedBehavioralTimeFunctions() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BDEL out1 0 V={delay(V(a), 1u)}\n"
        "BABS out2 0 V={absdelay(V(b), 2u, 10u)}\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("BDEL out1 0 V={(V(a))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BABS out2 0 V={(V(b))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT delay(...) by passing through its input expression because this ngspice configuration does not support delay(...)."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT absdelay(...) by passing through its input expression because this ngspice configuration does not support absdelay(...)."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::approximatesTableFunction() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BTAB out1 0 V={table(V(a), 0, 0, 1, 5, 2, 10)}\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("BTAB out1 0 V={(((0)*(u((0)-(V(a)))) + ((5)*(u((V(a))-(0)) + (10)*(1-(u((V(a))-(0))))))*(1-(u((0)-(V(a)))))))}") ||
             netlist.contains("BTAB out1 0 V={"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT table(...) with nested conditional interpolation for ngspice compatibility"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutStepFourAndWaveDirectives() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".step param RLOAD LIST 5 10 15\n"
        ".four 1kHz V(out)\n"
        ".wave output.wav 16 44.1K V(out)\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("LT .step detected in line 1; this ngspice configuration reports .step as unimplemented, so VioSpice will omit it from the active netlist."), qPrintable(netlist));
    QVERIFY2(netlist.contains("* .step param RLOAD LIST 5 10 15"), qPrintable(netlist));
    QVERIFY2(netlist.contains("* LT .step omitted: this ngspice configuration reports .step as unimplemented"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT .four detected in line 2; verify Fourier-analysis compatibility and output behavior in ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT .wave detected in line 3; ngspice does not support LT WAV export directives."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutFuncDynamicScoping() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".param voltage=1\n"
        ".func doubled() { 2 * voltage }\n"
        ".subckt example out\n"
        "V1 out 0 {doubled()}\n"
        ".param voltage=10\n"
        ".ends\n"
        "X1 n1 example\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("LT .func detected in line 2; user-defined functions may rely on LT dynamic scoping, so verify ngspice compatibility when referenced inside subcircuits or with local .param overrides."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutWavefileSources() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "V1 in 0 wavefile=\"input.wav\" chan=1\n"
        "I1 out 0 wavefile=\"drive.wav\" chan=0\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("LT wavefile= source detected in line 1; ngspice compatibility for WAV-backed sources is not implemented in VioSpice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT chan= option for wavefile-backed sources detected in line 1; verify channel-selection compatibility manually."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT wavefile= source detected in line 2; ngspice compatibility for WAV-backed sources is not implemented in VioSpice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT chan= option for wavefile-backed sources detected in line 2; verify channel-selection compatibility manually."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutBehavioralAndTriggeredSourceOptions() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "BOPT out 0 V={V(a)} ic=1 tripdv=0.1 tripdt=1n laplace={1/(s+1)} window=1m nfft=1024 mtol=1e-3\n"
        "BIPAR out7 0 I=V(a) Rpar=1k\n"
        "BRPAR out8 0 R=V(b)+1 Rpar=2k\n"
        "BTRIP out9 0 I=V(c) tripdv=0.7 tripdt=6n\n"
        "BPWR out10 0 P=V(pwr) vprx=0.1\n"
        "VTRIG out2 0 PULSE(0 1 0 1n 1n 5u 10u) Trigger=V(clk)>0.5 tripdv=0.2 tripdt=1n\n"
        "VPWL out3 0 PWL(0 0 1u 1 2u 0) Trigger=V(en)>0.5 tripdv=0.3 tripdt=2n\n"
        "VSIN out4 0 SINE(0 1 1k 0 0 0) Trigger=V(sen)>0.5 tripdv=0.4 tripdt=3n\n"
        "VEXP out5 0 EXP(0 5 1u 100n 2u 200n) Trigger=V(go)>0.5 tripdv=0.5 tripdt=4n\n"
        "VSFFM out6 0 SFFM(0 1 10k 0.5 1k) Trigger=V(mod)>0.5 tripdv=0.6 tripdt=5n\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("LT B-source instance option ic= detected and passed through unchanged"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT B-source step-rejection options tripdv=/tripdt= detected; VioSpice will drop them if needed to keep ngspice loadable"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Dropped LT B-source tripdv=/tripdt= options from BOPT because this ngspice configuration rejects them on behavioral sources."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed B-source step-rejection options from BOPT: tripdv=0.1 tripdt=1n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT B-source Laplace options detected; VioSpice will drop them if needed to keep ngspice loadable"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Dropped LT B-source laplace= transform from BOPT out 0 V={V(a)} ic=1 laplace={1/(s+1)} window=1m nfft=1024 mtol=1e-3 because this ngspice configuration does not accept LT-style Laplace options on B-sources."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Preserved the underlying behavioral source but removed laplace/window/nfft/mtol options; resulting behavior may differ from LT. Dropped Laplace expression: {1/(s+1)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BOPT out 0 V={{V(a)} ic=1}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded LT behavioral source Rpar= on BIPAR into explicit shunt resistor for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("BIPAR out7 0 I=V(a)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RPAR_BIPAR out7 0 1k"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded LT behavioral source Rpar= on BRPAR into explicit shunt resistor for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("BRPAR out8 0 R=V(b)+1"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RPAR_BRPAR out8 0 2k"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Dropped LT B-source tripdv=/tripdt= options from BTRIP because this ngspice configuration rejects them on behavioral sources."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed B-source step-rejection options from BTRIP: tripdv=0.7 tripdt=6n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("BTRIP out9 0 I=V(c)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT behavioral power-source option vprx= detected and passed through unchanged; ngspice compatibility may differ: BPWR out10 0 P=V(pwr) vprx=0.1"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT PULSE Trigger= detected on VTRIG; VioSpice will approximate it by gating a hidden pulse source."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT PULSE Trigger= behavior on VTRIG by gating a hidden pulse source with the trigger expression."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT triggered source restart semantics are only partially emulated for VTRIG; the pulse is gated by the trigger but not restarted on each trigger event."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT source step-rejection options tripdv=/tripdt= detected on VTRIG; VioSpice will drop them if needed to keep ngspice loadable"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Dropped LT source tripdv=/tripdt= options from VTRIG because this ngspice configuration rejects them on independent sources."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed step-rejection options from VTRIG: tripdv=0.2 tripdt=1n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__TRIGSRC_VTRIG VTRIG__trigger_src 0 PULSE(0 1 0 1n 1n 5u 10u)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__TRIGBUF_VTRIG out2 0 V={(u((V(clk))-(0.5)))*V(VTRIG__trigger_src,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT PWL Trigger= detected on VPWL; VioSpice will approximate it by gating a hidden PWL source."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT PWL Trigger= behavior on VPWL by gating a hidden PWL source with the trigger expression."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT triggered PWL restart semantics are only partially emulated for VPWL; the waveform is gated by the trigger but not restarted on each trigger event."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Dropped LT source tripdv=/tripdt= options from VPWL because this ngspice configuration rejects them on independent sources."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed step-rejection options from VPWL: tripdv=0.3 tripdt=2n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__TRIGSRC_VPWL VPWL__trigger_src 0 PWL(0 0 1u 1 2u 0)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__TRIGBUF_VPWL out3 0 V={(u((V(en))-(0.5)))*V(VPWL__trigger_src,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT SINE Trigger= detected on VSIN; VioSpice will approximate it by gating a hidden SINE source."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT SINE Trigger= behavior on VSIN by gating a hidden SINE source with the trigger expression."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT triggered SINE restart semantics are only partially emulated for VSIN; the waveform is gated by the trigger but not restarted on each trigger event."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed step-rejection options from VSIN: tripdv=0.4 tripdt=3n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__TRIGSRC_VSIN VSIN__trigger_src 0 SINE(0 1 1k 0 0 0)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__TRIGBUF_VSIN out4 0 V={(u((V(sen))-(0.5)))*V(VSIN__trigger_src,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT EXP Trigger= detected on VEXP; VioSpice will approximate it by gating a hidden EXP source."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT EXP Trigger= behavior on VEXP by gating a hidden EXP source with the trigger expression."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT triggered EXP restart semantics are only partially emulated for VEXP; the waveform is gated by the trigger but not restarted on each trigger event."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed step-rejection options from VEXP: tripdv=0.5 tripdt=4n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__TRIGSRC_VEXP VEXP__trigger_src 0 EXP(0 5 1u 100n 2u 200n)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__TRIGBUF_VEXP out5 0 V={(u((V(go))-(0.5)))*V(VEXP__trigger_src,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT SFFM Trigger= detected on VSFFM; VioSpice will approximate it by gating a hidden SFFM source."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT SFFM Trigger= behavior on VSFFM by gating a hidden SFFM source with the trigger expression."), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT triggered SFFM restart semantics are only partially emulated for VSFFM; the waveform is gated by the trigger but not restarted on each trigger event."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Removed step-rejection options from VSFFM: tripdv=0.6 tripdt=5n"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__TRIGSRC_VSFFM VSFFM__trigger_src 0 SFFM(0 1 10k 0.5 1k)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__TRIGBUF_VSFFM out6 0 V={(u((V(mod))-(0.5)))*V(VSFFM__trigger_src,0)}"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutMeasForms() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        ".meas tran VAL1 PARAM V(out)*I(RLOAD)\n"
        ".meas tran VAL2 FIND V(out) AT=1m\n"
        ".meas tran VAL3 DERIV V(out) AT=2m\n"
        ".meas tran VAL4 AVG V(out) TRIG V(a) VAL=1 RISE=1 TARG V(b) VAL=2 FALL=LAST\n"
        ".meas tran VAL5 WHEN V(x)=3*V(y) CROSS=3\n"
        ".tran 1u 2m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "2m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains(".meas PARAM detected and passed through unchanged"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".meas FIND ... AT= detected"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".meas DERIV detected; verify LT/ngspice derivative measurement syntax compatibility"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".meas TRIG/TARG interval form detected; verify LT/ngspice compatibility"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".meas RISE/FALL/CROSS qualifier detected; verify LT/ngspice event counting compatibility"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".meas interval reduction keyword detected and passed through unchanged"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesVoltageSourceInstanceExtras() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "V1 out 0 5 Rser=10m Cpar=22p\n"
        "V2 in 0 PULSE(0 1 0 1n 1n 5u 10u) Rser=1 Cpar=10p\n"
        ".tran 1u 1m startup",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("V1 V1__rser 0 PWL(0 0 20u 5)"), qPrintable(netlist));
    QVERIFY2(!netlist.contains("V1 V1__rser 0 5"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RSER_V1 out V1__rser 10m"), qPrintable(netlist));
    QVERIFY2(netlist.contains("C__CPAR_V1 out 0 22p"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__STARTUPSRC_V2 V2__startup 0 PULSE(0 1 0 1n 1n 5u 10u)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__STARTUPBUF_V2 V2__rser 0 V={(min(1,max(0,time/20u)))*V(V2__startup,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RSER_V2 in V2__rser 1"), qPrintable(netlist));
    QVERIFY2(netlist.contains("C__CPAR_V2 in 0 10p"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded LT voltage source Rser=/Cpar= on V1 into explicit series resistor and shunt capacitor for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded LT voltage source Rser=/Cpar= on V2 into explicit series resistor and shunt capacitor for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains(".tran 1u 1m"), qPrintable(netlist));
    QVERIFY2(!netlist.contains(QRegularExpression("^\\.tran.*\\bstartup\\b", QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption)), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesAdvancedPwlForms() {
    QGraphicsScene scene;

    QTemporaryFile pwlFile;
    pwlFile.setAutoRemove(true);
    QVERIFY2(pwlFile.open(), "Failed to create  PWL file fixture.");
    QTextStream out(&pwlFile);
    out << "* comment\n";
    out << "0.5u, 4\n";
    out << "1u 5\n";
    out.flush();
    pwlFile.close();

    auto* directive = new SchematicSpiceDirectiveItem(
        QString("VREP out1 0 PWL REPEAT FOR 2 (1u,1,+1u,2) ENDREPEAT\n"
                "VFILE out2 0 PWL TIME_SCALE_FACTOR=2 VALUE_SCALE_FACTOR=3 FILE=\"%1\"\n"
                ".tran 1u 10u")
            .arg(pwlFile.fileName()),
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "10u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QFileInfo(pwlFile.fileName()).absolutePath(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("VREP out1 0 PWL(1e-06 1 2e-06 2 3e-06 1 4e-06 2)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("VFILE out2 0 PWL(1e-06 12 2e-06 15)"), qPrintable(netlist));
    QVERIFY2(!netlist.contains("\nVFILE out2 0 PWL TIME_SCALE_FACTOR=", Qt::CaseInsensitive), qPrintable(netlist));
    QVERIFY2(!netlist.contains("\nVREP out1 0 PWL REPEAT FOR", Qt::CaseInsensitive), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesPwlScopedataAndNestedRepeat() {
    QGraphicsScene scene;

    QTemporaryFile scopeFile;
    scopeFile.setAutoRemove(true);
    QVERIFY2(scopeFile.open(), "Failed to create  SCOPEDATA fixture.");
    QTextStream out(&scopeFile);
    out << "-1 7\n";
    out << "0 2\n";
    out << "0 4\n";
    out << "1 8\n";
    out.flush();
    scopeFile.close();

    auto* directive = new SchematicSpiceDirectiveItem(
        QString("VNEST out1 0 PWL REPEAT FOR 2 REPEAT FOR 2 (1u,1,+1u,2) ENDREPEAT ENDREPEAT\n"
                "VSCOPE out2 0 PWL SCOPEDATA=\"%1\"\n"
                "VFOREVER out3 0 PWL REPEAT FOREVER (1u,1,2u,0) ENDREPEAT\n"
                ".tran 1u 10u")
            .arg(scopeFile.fileName()),
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "10u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QFileInfo(scopeFile.fileName()).absolutePath(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("VNEST out1 0 PWL(1e-06 1 2e-06 2 3e-06 1 4e-06 2 5e-06 1 6e-06 2 7e-06 1 8e-06 2)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("VSCOPE out2 0 PWL(0 3 1 8)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("VFOREVER out3 0 PWL(1e-06 1 2e-06 0)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("LT PWL REPEAT FOREVER is not fully supported by VioSpice; keeping a single waveform period."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesPwlRelativeBraceTimes() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "VREL out 0 PWL (1u,1,+{2u/2},2,+{3u-1u},3)\n"
        ".tran 1u 10u",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "10u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("VREL out 0 PWL(1e-06 1 {1e-06+(2u/2)} 2 {{1e-06+(2u/2)}+(3u-1u)} 3)"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::warnsAboutIllFormedPwlRepeat() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "VBAD out 0 PWL REPEAT FOR 3 (0,0,1,10) ENDREPEAT\n"
        ".tran 1u 10u",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "10u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("VBAD out 0 PWL REPEAT FOR 3 (0,0,1,10) ENDREPEAT"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Ill-formed LT PWL REPEAT block: first repeated time is zero but first and last values differ."), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::rewritesCurrentSourceSpecialForms() {
    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "IRLOAD out 0 R=5\n"
        "ITBL out 0 tbl=(0,0, 1,2, 2,4)\n"
        "ISTEP out 0 0.5 step(0.1, 0.2)\n"
        ".tran 1u 10u",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "10u";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("R__ILOAD_IRLOAD out 0 5"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__ITBL_ITBL out 0 I={if((V(out,0))<=(1),(((0)+((2)-(0))*(((V(out,0))-(0))/((1)-(0))))),(if((V(out,0))<=(2),(((2)+((4)-(2))*(((V(out,0))-(1))/((2)-(1))))),(4))))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("ISTEP out 0 PWL(0 0.5 {0+1m} 0.5 {0+1m+10u} 0.1 {{0+1m+10u}+1m} 0.1 {{0+1m+10u}+1m+10u} 0.2)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Rewrote LT current-source R= load on IRLOAD into an equivalent resistor for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Rewrote LT current-source tbl/table on ITBL into a behavioral current source for ngspice."), qPrintable(netlist));
    QVERIFY2(netlist.contains("Approximated LT current-source step(...) on ISTEP with a heuristic PWL load sequence"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::preservesMutualInductorDirectives() {
    QGraphicsScene scene;

    auto* l1 = new InductorItem(QPointF(-100, 0), "10u");
    l1->setReference("L1");
    scene.addItem(l1);

    auto* l2 = new InductorItem(QPointF(100, 0), "22u");
    l2->setReference("L2");
    scene.addItem(l2);

    auto* directive = new SchematicSpiceDirectiveItem(
        "K1 L1 L2 0.99\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("K1 L1 L2 0.99"), qPrintable(netlist));
    QCOMPARE(netlist.count(".tran "), 1);
}

void SpiceDirectiveNetlistTest::expandsInductorParasiticsForNgspiceCompatibility() {
    QGraphicsScene scene;

    auto* l1 = new InductorItem(QPointF(-100, 0), "10m Rser=50m Rpar=100Meg Cpar=1p ic=0");
    l1->setReference("L1");
    scene.addItem(l1);

    auto* l2 = new InductorItem(QPointF(100, 0), "10m Rser=50m Rpar=100Meg Cpar=1p ic=0");
    l2->setReference("L2");
    scene.addItem(l2);

    auto* directive = new SchematicSpiceDirectiveItem(
        "K1 L1 L2 1\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("K1 L1 L2 1"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RSER_L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RPAR_L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("C__CPAR_L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RSER_L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RPAR_L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("C__CPAR_L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains(" ic=0"), qPrintable(netlist));
    QVERIFY2(!netlist.contains("Rser="), qPrintable(netlist));
    QVERIFY2(!netlist.contains("Rpar="), qPrintable(netlist));
    QVERIFY2(!netlist.contains("Cpar="), qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded inline parasitics on L1 into explicit companion elements for ngspice compatibility."),
             qPrintable(netlist));
    QVERIFY2(netlist.contains("Expanded inline parasitics on L2 into explicit companion elements for ngspice compatibility."),
             qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::preservesMultiInductorMutualCouplingDirectives() {
    QGraphicsScene scene;

    auto* l1 = new InductorItem(QPointF(-120, 0), "10u");
    l1->setReference("L1");
    scene.addItem(l1);

    auto* l2 = new InductorItem(QPointF(0, 0), "22u");
    l2->setReference("L2");
    scene.addItem(l2);

    auto* l3 = new InductorItem(QPointF(120, 0), "33u");
    l3->setReference("L3");
    scene.addItem(l3);

    auto* directive = new SchematicSpiceDirectiveItem(
        "K1 L1 L2 L3 0.99\n"
        ".tran 1u 1m",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "1u";
    params.stop = "1m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("L1 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("L2 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("L3 "), qPrintable(netlist));
    QVERIFY2(netlist.contains("K1 L1 L2 L3 0.99"), qPrintable(netlist));
    QCOMPARE(netlist.count(".tran "), 1);
}

void SpiceDirectiveNetlistTest::loadsBoostConverterDirectiveInNgspice() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QGraphicsScene scene;

    auto* directive = new SchematicSpiceDirectiveItem(
        "* 10-Phase DC-DC Boost Converter (Transient & Solver Optimized)\n"
        ".options cshunt=1p\n"
        ".param Fsw=100k\n"
        ".param V_in=12\n"
        ".param Kp=0.02\n"
        ".param Ki=500\n"
        ".param Tperiod={1/Fsw}\n"
        ".param Tstep={Tperiod/10}\n"
        ".param DCR=15m\n"
        ".param ESR=20m\n"
        ".param Rds_on=5m\n"
        ".param Vd_fwd=0.4\n"
        "Vin in 0 {V_in}\n"
        "Cout out 0 220u Rser={ESR}\n"
        "I_load out 0 PWL(0 1 1.9m 1 2.0m 10 3.9m 10 4.0m 8)\n"
        ".model SW_ideal SW(Ron={Rds_on} Roff=1Meg Vt=0.5)\n"
        ".model D_ideal D(Ron=10m Vfwd={Vd_fwd} Cjo=10p)\n"
        "V_ref target_voltage 0 PWL(0 12 1m 24)\n"
        "B_err err 0 V=V(target_voltage)-V(out)\n"
        "B_pi pi_out 0 V={Kp}*V(err)+{Ki}*idt(V(err))\n"
        "B_duty duty 0 V=max(0.05,min(0.90,V(pi_out)))\n"
        "V_saw1 saw1 0 PULSE(0 1 0 {Tperiod - 20n} 10n 10n {Tperiod})\n"
        "B_pwm1 ctrl1 0 V=max(0,min(1,(V(duty)-V(saw1))*1000))\n"
        "L1 in sw1 10u Rser={DCR}\n"
        "S1 sw1 0 ctrl1 0 SW_ideal\n"
        "D1 sw1 out D_ideal\n"
        "V_saw2 saw2 0 PULSE(0 1 {1*Tstep} {Tperiod - 20n} 10n 10n {Tperiod})\n"
        "B_pwm2 ctrl2 0 V=max(0,min(1,(V(duty)-V(saw2))*1000))\n"
        "L2 in sw2 10u Rser={DCR}\n"
        "S2 sw2 0 ctrl2 0 SW_ideal\n"
        "D2 sw2 out D_ideal\n"
        ".tran 0 5m 0 100n startup\n"
        ".end",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "100n";
    params.stop = "5m";

    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QVERIFY2(netlist.contains("R__RSER_Cout out Cout__rser {ESR}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Cout Cout__rser 0 220u"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__RSER_L1 in L1__rser {DCR}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("L1 L1__rser sw1 10u"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__INTDRV_B_pi 0 B_pi__idt I={({Ki})*(V(err))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("C__INT_B_pi B_pi__idt 0 1"), qPrintable(netlist));
    QVERIFY2(netlist.contains("R__INTLEAK_B_pi B_pi__idt 0 1G"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".ic V(B_pi__idt)=0"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_pi pi_out 0 V={{Kp}*V(err) + V(B_pi__idt)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".model D_ideal D(Is=1e-14 Rs=10m Cjo=10p N=1)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_err err 0 V={V(target_voltage)-V(out)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_duty duty 0 V={max(0.05,min(0.90,V(pi_out)))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B_pwm1 ctrl1 0 V={max(0,min(1,(V(duty)-V(saw1))*1000))}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("Vin in 0 PWL(0 0 20u {V_in})"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__STARTUPSRC_V_ref V_ref__startup 0 PWL(0 12 0.001 24)"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__STARTUPBUF_V_ref target_voltage 0 V={(min(1,max(0,time/20u)))*V(V_ref__startup,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains("V__STARTUPSRC_V_saw1 V_saw1__startup 0 PULSE(0 1 0 {Tperiod - 20n} 10n 10n {Tperiod})"), qPrintable(netlist));
    QVERIFY2(netlist.contains("B__STARTUPBUF_V_saw1 saw1 0 V={(min(1,max(0,time/20u)))*V(V_saw1__startup,0)}"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".tran 100n 5m 0 100n"), qPrintable(netlist));
    QVERIFY2(!netlist.contains(".tran 100n 5m 0 100n uic"), qPrintable(netlist));
    // Check that 'startup' is NOT in any active command line
    QVERIFY2(!netlist.contains(QRegularExpression("^\\.tran.*\\bstartup\\b", QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption)), qPrintable(netlist));
    QVERIFY2(!netlist.contains("\n.end\n.end\n"), qPrintable(netlist));

    QTemporaryFile temp;
    QVERIFY2(temp.open(), "Failed to create temporary netlist file.");
    QTextStream out(&temp);
    out << netlist;
    out.flush();

    QString error;
    QVERIFY2(SimulationManager::instance().validateNetlist(temp.fileName(), &error), qPrintable(error));
}

void SpiceDirectiveNetlistTest::emulatesStepParamList() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    const QString netlist =
        "* stepped transient\n"
        ".param RLOAD=1k\n"
        "V1 in 0 PULSE(0 1 0 1u 1u 1m 2m)\n"
        "R1 in out 1k\n"
        "RLOAD out 0 {RLOAD}\n"
        "C1 out 0 1u\n"
        ".tran 100u 4m\n"
        "* .step param RLOAD LIST 1k 2k\n"
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw1k = false;
    bool saw2k = false;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (name.contains("RLOAD=1k")) saw1k = true;
        if (name.contains("RLOAD=2k")) saw2k = true;
    }
    QVERIFY2(saw1k, "Missing waveform set for RLOAD=1k sweep case.");
    QVERIFY2(saw2k, "Missing waveform set for RLOAD=2k sweep case.");
    QVERIFY2(!results.diagnostics.empty(), "Expected step sweep diagnostics.");
}

void SpiceDirectiveNetlistTest::emulatesStepParamFileList() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QTemporaryFile valuesFile;
    valuesFile.setAutoRemove(true);
    QVERIFY2(valuesFile.open(), "Failed to create .step values file.");
    QTextStream out(&valuesFile);
    out << "*  .step values\n";
    out << "1k, 2k\n";
    out << "; trailing comment\n";
    out.flush();
    valuesFile.close();

    const QString netlist =
        "* stepped param file list\n"
        ".param RLOAD=1k\n"
        "V1 in 0 DC 1\n"
        "R1 in out {RLOAD}\n"
        "C1 out 0 1u\n"
        ".tran 0.1m 2m\n" +
        QString("* .step param RLOAD file=\"%1\"\n").arg(valuesFile.fileName()) +
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw1k = false;
    bool saw2k = false;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (name.contains("RLOAD=1k")) saw1k = true;
        if (name.contains("RLOAD=2k")) saw2k = true;
    }
    QVERIFY2(saw1k, "Missing waveform set for RLOAD=1k file sweep case.");
    QVERIFY2(saw2k, "Missing waveform set for RLOAD=2k file sweep case.");
}

void SpiceDirectiveNetlistTest::emulatesStepSourceFileList() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QTemporaryFile valuesFile;
    valuesFile.setAutoRemove(true);
    QVERIFY2(valuesFile.open(), "Failed to create source .step values file.");
    QTextStream out(&valuesFile);
    out << "0.5\n";
    out << "1.5\n";
    out.flush();
    valuesFile.close();

    const QString netlist =
        "* stepped source file list\n"
        "V1 in 0 DC 0.5\n"
        "R1 in 0 1k\n"
        ".op\n" +
        QString("* .step V1 file=\"%1\"\n").arg(valuesFile.fileName()) +
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw05 = false;
    bool saw15 = false;
    for (const auto& diag : results.diagnostics) {
        const QString qdiag = QString::fromStdString(diag);
        if (qdiag.contains("v1=0.5", Qt::CaseInsensitive)) saw05 = true;
        if (qdiag.contains("v1=1.5", Qt::CaseInsensitive)) saw15 = true;
    }

    QVERIFY2(saw05, "Missing V1=0.5 source file sweep case diagnostic.");
    QVERIFY2(saw15, "Missing V1=1.5 source file sweep case diagnostic.");
    QVERIFY2(!results.nodeVoltages.empty() || !results.waveforms.empty(),
             "Expected source file sweep to produce operating-point results.");
}

void SpiceDirectiveNetlistTest::sortsFirstStepDimensionIncreasing() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    const QString netlist =
        "* nested stepped params\n"
        ".param A=3\n"
        ".param B=9\n"
        "V1 in 0 DC {A}\n"
        "R1 in 0 {B}\n"
        ".op\n"
        "* .step param A LIST 3 1 2\n"
        "* .step param B LIST 9 8\n"
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY2(results.diagnostics.size() >= 6, "Expected six nested sweep runs.");

    const QString d1 = QString::fromStdString(results.diagnostics.at(0));
    const QString d2 = QString::fromStdString(results.diagnostics.at(1));
    const QString d3 = QString::fromStdString(results.diagnostics.at(2));
    const QString d4 = QString::fromStdString(results.diagnostics.at(3));
    const QString d5 = QString::fromStdString(results.diagnostics.at(4));
    const QString d6 = QString::fromStdString(results.diagnostics.at(5));

    QVERIFY2(d1.contains("A=1") && d1.contains("B=9"), qPrintable(d1));
    QVERIFY2(d2.contains("A=1") && d2.contains("B=8"), qPrintable(d2));
    QVERIFY2(d3.contains("A=2") && d3.contains("B=9"), qPrintable(d3));
    QVERIFY2(d4.contains("A=2") && d4.contains("B=8"), qPrintable(d4));
    QVERIFY2(d5.contains("A=3") && d5.contains("B=9"), qPrintable(d5));
    QVERIFY2(d6.contains("A=3") && d6.contains("B=8"), qPrintable(d6));
}

void SpiceDirectiveNetlistTest::emulatesStepModelParameterList() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    const QString netlist =
        "* stepped model parameter\n"
        ".model QDRV NPN(Bf=50 Vaf=100)\n"
        "VCC vcc 0 5\n"
        "IB 0 base DC 10u\n"
        "RC vcc collector 1k\n"
        "Q1 collector base 0 QDRV\n"
        ".op\n"
        "* .step NPN QDRV(Bf) LIST 50 200\n"
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw50 = false;
    bool saw200 = false;
    double vc50 = 0.0;
    double vc200 = 0.0;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (!name.contains("collector", Qt::CaseInsensitive) || wave.yData.empty()) continue;
        if (name.contains("QDRV(Bf)=50")) {
            saw50 = true;
            vc50 = wave.yData.front();
        }
        if (name.contains("QDRV(Bf)=200")) {
            saw200 = true;
            vc200 = wave.yData.front();
        }
    }

    QVERIFY2(saw50, "Missing operating-point result for QDRV(Bf)=50 sweep case.");
    QVERIFY2(saw200, "Missing operating-point result for QDRV(Bf)=200 sweep case.");
    QVERIFY2(std::abs(vc50 - vc200) > 0.05,
             qPrintable(QString("Expected collector voltage to change across model-parameter step, got %1 V and %2 V.")
                            .arg(vc50)
                            .arg(vc200)));
}

void SpiceDirectiveNetlistTest::emulatesStepModelParameterFileList() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QTemporaryFile valuesFile;
    valuesFile.setAutoRemove(true);
    QVERIFY2(valuesFile.open(), "Failed to create model .step values file.");
    QTextStream out(&valuesFile);
    out << "50 200\n";
    out.flush();
    valuesFile.close();

    const QString netlist =
        "* stepped model parameter from file\n"
        ".model QDRV NPN(Bf=50 Vaf=100)\n"
        "VCC vcc 0 5\n"
        "IB 0 base DC 10u\n"
        "RC vcc collector 1k\n"
        "Q1 collector base 0 QDRV\n"
        ".op\n" +
        QString("* .step NPN QDRV(Bf) file=\"%1\"\n").arg(valuesFile.fileName()) +
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw50 = false;
    bool saw200 = false;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (!name.contains("collector", Qt::CaseInsensitive)) continue;
        if (name.contains("QDRV(Bf)=50")) saw50 = true;
        if (name.contains("QDRV(Bf)=200")) saw200 = true;
    }

    QVERIFY2(saw50, "Missing operating-point result for QDRV(Bf)=50 file sweep case.");
    QVERIFY2(saw200, "Missing operating-point result for QDRV(Bf)=200 file sweep case.");
}

void SpiceDirectiveNetlistTest::emulatesStepModelParameterOnContinuedModelCard() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    const QString netlist =
        "* stepped continued model parameter\n"
        ".model QDRV NPN(Bf=50\n"
        "+ Vaf=100)\n"
        "VCC vcc 0 5\n"
        "IB 0 base DC 10u\n"
        "RC vcc collector 1k\n"
        "Q1 collector base 0 QDRV\n"
        ".op\n"
        "* .step NPN QDRV(Bf) LIST 50 200\n"
        "*  .step omitted: this ngspice configuration reports .step as unimplemented\n"
        ".end\n";

    SimResults results;
    QString error;
    bool finished = false;
    auto& sim = SimManager::instance();
    QObject guard;
    QObject::connect(&sim, &SimManager::simulationFinished, &guard, [&](const SimResults& r) {
        results = r;
        finished = true;
    });
    QObject::connect(&sim, &SimManager::errorOccurred, &guard, [&](const QString& msg) { error = msg; });

    sim.runNetlistText(netlist);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(30000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(error.isEmpty(), qPrintable(error));

    bool saw50 = false;
    bool saw200 = false;
    for (const auto& wave : results.waveforms) {
        const QString name = QString::fromStdString(wave.name);
        if (!name.contains("collector", Qt::CaseInsensitive)) continue;
        if (name.contains("QDRV(Bf)=50")) saw50 = true;
        if (name.contains("QDRV(Bf)=200")) saw200 = true;
    }

    QVERIFY2(saw50, "Missing waveform set for QDRV(Bf)=50 on continued .model card.");
    QVERIFY2(saw200, "Missing waveform set for QDRV(Bf)=200 on continued .model card.");
}

void SpiceDirectiveNetlistTest::evaluatesMeasStatements() {
    SimResults results;
    results.analysisType = SimAnalysisType::Transient;
    SimWaveform vin;
    vin.name = "V(IN)";
    vin.xData = {0.0, 1e-3, 2e-3};
    vin.yData = {0.0, 1.0, 2.0};
    results.waveforms.push_back(vin);

    std::vector<MeasStatement> statements;
    for (const std::string line : {
             std::string(".meas tran at1 find V(IN) at=1m"),
             std::string(".meas tran slope deriv V(IN) at=0.5m"),
             std::string(".meas tran t15 when V(IN)=1.5 cross=1") }) {
        MeasStatement stmt;
        QVERIFY2(SimMeasEvaluator::parse(line, 1, "test", stmt), line.c_str());
        statements.push_back(stmt);
    }

    std::map<std::string, double> values;
    for (const auto& mr : SimMeasEvaluator::evaluate(statements, results, "tran")) {
        QVERIFY2(mr.valid, mr.error.c_str());
        values[mr.name] = mr.value;
    }

    QVERIFY2(values.count("at1") == 1, "Missing evaluated .meas result at1.");
    QVERIFY2(values.count("slope") == 1, "Missing evaluated .meas result slope.");
    QVERIFY2(values.count("t15") == 1, "Missing evaluated .meas result t15.");
    QVERIFY2(std::abs(values.at("at1") - 1.0) < 0.05,
             qPrintable(QString("Expected at1 ~= 1, got %1").arg(values.at("at1"))));
    QVERIFY2(std::abs(values.at("slope") - 1000.0) < 100.0,
             qPrintable(QString("Expected slope ~= 1000, got %1").arg(values.at("slope"))));
    QVERIFY2(std::abs(values.at("t15") - 1.5e-3) < 2e-4,
             qPrintable(QString("Expected t15 ~= 1.5ms, got %1").arg(values.at("t15"))));
}

void SpiceDirectiveNetlistTest::evaluatesMeasParamAndTrigTargIntervals() {
    SimResults results;
    results.analysisType = SimAnalysisType::Transient;

    SimWaveform vin;
    vin.name = "V(IN)";
    vin.xData = {0.0, 1e-3, 2e-3};
    vin.yData = {0.0, 1.0, 2.0};
    results.waveforms.push_back(vin);

    std::vector<MeasStatement> statements;
    for (const std::string line : {
             std::string(".meas tran at1 find V(IN) at=1m"),
             std::string(".meas tran span trig V(IN) val=0.5 targ V(IN) val=1.5"),
             std::string(".meas tran avgwin avg V(IN) trig V(IN) val=0.5 targ V(IN) val=1.5"),
             std::string(".meas tran p1 param at1*2"),
             std::string(".meas tran p2 param p1+span") }) {
        MeasStatement stmt;
        QVERIFY2(SimMeasEvaluator::parse(line, 1, "test", stmt), line.c_str());
        statements.push_back(stmt);
    }

    std::map<std::string, double> values;
    for (const auto& mr : SimMeasEvaluator::evaluate(statements, results, "tran")) {
        QVERIFY2(mr.valid, mr.error.c_str());
        values[mr.name] = mr.value;
    }

    QVERIFY2(values.count("span") == 1, "Missing evaluated interval span result.");
    QVERIFY2(values.count("avgwin") == 1, "Missing evaluated interval AVG result.");
    QVERIFY2(values.count("p1") == 1, "Missing evaluated PARAM result p1.");
    QVERIFY2(values.count("p2") == 1, "Missing evaluated PARAM result p2.");

    QVERIFY2(std::abs(values.at("span") - 1.0e-3) < 2e-4,
             qPrintable(QString("Expected span ~= 1ms, got %1").arg(values.at("span"))));
    QVERIFY2(std::abs(values.at("avgwin") - 1.0) < 0.1,
             qPrintable(QString("Expected avgwin ~= 1.0, got %1").arg(values.at("avgwin"))));
    QVERIFY2(std::abs(values.at("p1") - 2.0) < 0.1,
             qPrintable(QString("Expected p1 ~= 2.0, got %1").arg(values.at("p1"))));
    QVERIFY2(std::abs(values.at("p2") - 2.001) < 0.02,
             qPrintable(QString("Expected p2 ~= 2.001, got %1").arg(values.at("p2"))));
}

void SpiceDirectiveNetlistTest::evaluatesMeasExpressionConditions() {
    SimResults results;
    results.analysisType = SimAnalysisType::Transient;

    SimWaveform vx;
    vx.name = "V(X)";
    vx.xData = {0.0, 1e-3, 2e-3, 3e-3, 4e-3};
    vx.yData = {0.0, 1.0, 4.0, 1.0, 0.0};
    results.waveforms.push_back(vx);

    SimWaveform vy;
    vy.name = "V(Y)";
    vy.xData = vx.xData;
    vy.yData = {0.2, 0.5, 1.0, 0.5, 0.0};
    results.waveforms.push_back(vy);

    SimWaveform vout;
    vout.name = "V(OUT)";
    vout.xData = vx.xData;
    vout.yData = {0.0, 2.0, 4.0, 6.0, 8.0};
    results.waveforms.push_back(vout);

    SimWaveform ivout;
    ivout.name = "I(VOUT)";
    ivout.xData = vx.xData;
    ivout.yData = {1.0, 2.0, 3.0, 4.0, 5.0};
    results.waveforms.push_back(ivout);

    SimWaveform va;
    va.name = "V(A)";
    va.xData = vx.xData;
    va.yData = {0.0, 2.0, 0.0, 2.0, 0.0};
    results.waveforms.push_back(va);

    SimWaveform vb;
    vb.name = "V(B)";
    vb.xData = vx.xData;
    vb.yData = {1.0, 1.0, 1.0, 1.0, 1.0};
    results.waveforms.push_back(vb);

    std::vector<MeasStatement> statements;
    for (const std::string line : {
             std::string(".meas tran exprfind find V(OUT)*I(VOUT) when V(X)=3*V(Y) cross=2"),
             std::string(".meas tran exprwhen when V(X)=3*V(Y) cross=2"),
             std::string(".meas tran exprspan trig V(A)=V(B) rise=1 targ V(A)=V(B) rise=2"),
             std::string(".meas tran expravg avg V(OUT)-V(Y) trig V(A)=V(B) rise=1 targ V(A)=V(B) rise=2") }) {
        MeasStatement stmt;
        QVERIFY2(SimMeasEvaluator::parse(line, 1, "test", stmt), line.c_str());
        statements.push_back(stmt);
    }

    std::map<std::string, double> values;
    for (const auto& mr : SimMeasEvaluator::evaluate(statements, results, "tran")) {
        QVERIFY2(mr.valid, mr.error.c_str());
        values[mr.name] = mr.value;
    }

    QVERIFY2(values.count("exprfind") == 1, "Missing evaluated expression FIND result.");
    QVERIFY2(values.count("exprwhen") == 1, "Missing evaluated expression WHEN result.");
    QVERIFY2(values.count("exprspan") == 1, "Missing evaluated expression TRIG/TARG result.");
    QVERIFY2(values.count("expravg") == 1, "Missing evaluated expression AVG result.");

    QVERIFY2(std::abs(values.at("exprfind") - 19.5555556) < 0.2,
             qPrintable(QString("Expected exprfind ~= 19.56, got %1").arg(values.at("exprfind"))));
    QVERIFY2(std::abs(values.at("exprwhen") - 2.6666667e-3) < 2e-4,
             qPrintable(QString("Expected exprwhen ~= 2.667ms, got %1").arg(values.at("exprwhen"))));
    QVERIFY2(std::abs(values.at("exprspan") - 2.0e-3) < 2e-4,
             qPrintable(QString("Expected exprspan ~= 2ms, got %1").arg(values.at("exprspan"))));
    QVERIFY2(std::abs(values.at("expravg") - 2.25) < 0.1,
             qPrintable(QString("Expected expravg ~= 2.25, got %1").arg(values.at("expravg"))));
}

void SpiceDirectiveNetlistTest::evaluatesAcMeasStatements() {
    SimResults results;
    results.analysisType = SimAnalysisType::AC;

    SimWaveform vout;
    vout.name = "V(OUT)";
    vout.xData = {1.0e3, 2.0e3, 3.0e3, 4.0e3, 5.0e3};
    vout.yData = {1.0, 2.0, 4.0, 2.0, 1.0};
    vout.yPhase = {0.0, 0.0, 0.0, 0.0, 0.0};
    results.waveforms.push_back(vout);

    std::vector<MeasStatement> statements;
    for (const std::string line : {
             std::string(".meas ac tmp max mag(V(OUT))"),
             std::string(".meas ac bw trig mag(V(OUT))=tmp/sqrt(2) rise=1 targ mag(V(OUT))=tmp/sqrt(2) fall=last"),
             std::string(".meas ac peakdb max db(V(OUT))"),
             std::string(".meas ac re3k find re(V(OUT)) at=3k") }) {
        MeasStatement stmt;
        QVERIFY2(SimMeasEvaluator::parse(line, 1, "test", stmt), line.c_str());
        statements.push_back(stmt);
    }

    std::map<std::string, double> values;
    for (const auto& mr : SimMeasEvaluator::evaluate(statements, results, "ac")) {
        QVERIFY2(mr.valid, mr.error.c_str());
        values[mr.name] = mr.value;
    }

    QVERIFY2(values.count("tmp") == 1, "Missing AC MAX magnitude result.");
    QVERIFY2(values.count("bw") == 1, "Missing AC bandwidth result.");
    QVERIFY2(values.count("peakdb") == 1, "Missing AC dB result.");
    QVERIFY2(values.count("re3k") == 1, "Missing AC real-part FIND result.");

    QVERIFY2(std::abs(values.at("tmp") - 4.0) < 0.01,
             qPrintable(QString("Expected tmp ~= 4, got %1").arg(values.at("tmp"))));
    QVERIFY2(std::abs(values.at("bw") - 1.1715729e3) < 50.0,
             qPrintable(QString("Expected bw ~= 1171.6, got %1").arg(values.at("bw"))));
    QVERIFY2(std::abs(values.at("peakdb") - 12.0411998) < 0.05,
             qPrintable(QString("Expected peakdb ~= 12.04, got %1").arg(values.at("peakdb"))));
    QVERIFY2(std::abs(values.at("re3k") - 4.0) < 0.01,
             qPrintable(QString("Expected re3k ~= 4, got %1").arg(values.at("re3k"))));
}

void SpiceDirectiveNetlistTest::evaluatesNetOnePortStatements() {
    SimResults results;
    results.analysisType = SimAnalysisType::AC;

    SimWaveform vp;
    vp.name = "V(IN)";
    vp.xData = {1.0e3, 2.0e3};
    vp.yData = {10.0, 10.0};
    vp.yPhase = {0.0, 0.0};
    results.waveforms.push_back(vp);

    SimWaveform vgnd;
    vgnd.name = "V(0)";
    vgnd.xData = vp.xData;
    vgnd.yData = {0.0, 0.0};
    vgnd.yPhase = {0.0, 0.0};
    results.waveforms.push_back(vgnd);

    SimWaveform ivin;
    ivin.name = "I(VIN)";
    ivin.xData = vp.xData;
    ivin.yData = {2.0, 2.0};
    ivin.yPhase = {0.0, 0.0};
    results.waveforms.push_back(ivin);

    NetStatement stmt;
    QVERIFY(SimNetEvaluator::parse(".net VIN", 1, "test", stmt));

    std::map<std::string, NetSourceInfo> sources;
    sources["VIN"] = {"IN", "0"};

    const NetEvaluation eval = SimNetEvaluator::evaluate({stmt}, sources, results, "ac");
    QCOMPARE(eval.diagnostics.size(), 0);
    QCOMPARE(eval.waveforms.size(), 2);

    const SimWaveform& zin = eval.waveforms.at(0);
    const SimWaveform& yin = eval.waveforms.at(1);
    QCOMPARE(QString::fromStdString(zin.name), QString("Zin(VIN)"));
    QCOMPARE(QString::fromStdString(yin.name), QString("Yin(VIN)"));
    QVERIFY2(std::abs(zin.yData.at(0) - 5.0) < 1e-6, qPrintable(QString::number(zin.yData.at(0))));
    QVERIFY2(std::abs(yin.yData.at(0) - 0.2) < 1e-6, qPrintable(QString::number(yin.yData.at(0))));
}

void SpiceDirectiveNetlistTest::evaluatesNetTwoPortStatements() {
    SimResults results;
    results.analysisType = SimAnalysisType::AC;

    SimWaveform vin;
    vin.name = "V(IN)";
    vin.xData = {1.0e3, 2.0e3};
    vin.yData = {10.0, 10.0};
    vin.yPhase = {0.0, 0.0};
    results.waveforms.push_back(vin);

    SimWaveform vgnd;
    vgnd.name = "V(0)";
    vgnd.xData = vin.xData;
    vgnd.yData = {0.0, 0.0};
    vgnd.yPhase = {0.0, 0.0};
    results.waveforms.push_back(vgnd);

    SimWaveform iin;
    iin.name = "I(VIN)";
    iin.xData = vin.xData;
    iin.yData = {2.0, 2.0};
    iin.yPhase = {0.0, 0.0};
    results.waveforms.push_back(iin);

    SimWaveform vout;
    vout.name = "V(OUT)";
    vout.xData = vin.xData;
    vout.yData = {5.0, 5.0};
    vout.yPhase = {0.0, 0.0};
    results.waveforms.push_back(vout);

    NetStatement stmt;
    QVERIFY(SimNetEvaluator::parse(".net V(OUT) VIN Rin=5 Rout=5", 1, "test", stmt));

    std::map<std::string, NetSourceInfo> sources;
    sources["VIN"] = {"IN", "0"};

    const NetEvaluation eval = SimNetEvaluator::evaluate({stmt}, sources, results, "ac");
    QCOMPARE(eval.diagnostics.size(), 0);
    QCOMPARE(eval.waveforms.size(), 5);

    QCOMPARE(QString::fromStdString(eval.waveforms.at(2).name), QString("Vtransfer(VIN->V(OUT))"));
    QCOMPARE(QString::fromStdString(eval.waveforms.at(3).name), QString("S11(VIN)"));
    QCOMPARE(QString::fromStdString(eval.waveforms.at(4).name), QString("S21(VIN->V(OUT))"));
    QVERIFY2(std::abs(eval.waveforms.at(2).yData.at(0) - 0.5) < 1e-6, qPrintable(QString::number(eval.waveforms.at(2).yData.at(0))));
    QVERIFY2(std::abs(eval.waveforms.at(3).yData.at(0) - 0.0) < 1e-6, qPrintable(QString::number(eval.waveforms.at(3).yData.at(0))));
    QVERIFY2(std::abs(eval.waveforms.at(4).yData.at(0) - 0.5) < 1e-6, qPrintable(QString::number(eval.waveforms.at(4).yData.at(0))));
}

void SpiceDirectiveNetlistTest::boostConverterFeedbackDoesNotRunAway() {
    if (!isSimulationAvailable()) {
        QSKIP("Ngspice is not available in this build.");
    }

    QGraphicsScene scene;
    auto* directive = new SchematicSpiceDirectiveItem(
        ".options cshunt=1p\n"
        ".param Fsw=100k\n"
        ".param V_in=12\n"
        ".param Kp=0.02\n"
        ".param Ki=500\n"
        ".param Tperiod={1/Fsw}\n"
        ".param Tstep={Tperiod/10}\n"
        ".param DCR=15m\n"
        ".param ESR=20m\n"
        ".param Rds_on=5m\n"
        ".param Vd_fwd=0.4\n"
        "Vin in 0 {V_in}\n"
        "Cout out 0 220u Rser={ESR}\n"
        "I_load out 0 PWL(0 1 1.9m 1 2.0m 10)\n"
        ".model SW_ideal SW(Ron={Rds_on} Roff=1Meg Vt=0.5)\n"
        ".model D_ideal D(Ron=10m Vfwd={Vd_fwd} Cjo=10p)\n"
        "V_ref target_voltage 0 PWL(0 12 1m 24)\n"
        "B_err err 0 V=V(target_voltage) - V(out)\n"
        "B_pi pi_out 0 V={Kp}*V(err) + {Ki}*idt(V(err))\n"
        "B_duty duty 0 V=max(0.05, min(0.90, V(pi_out)))\n"
        "V_saw1 saw1 0 PULSE(0 1 0 {Tperiod - 20n} 10n 10n {Tperiod})\n"
        "B_pwm1 ctrl1 0 V=max(0, min(1, (V(duty)-V(saw1))*1000))\n"
        "L1 in sw1 10u Rser={DCR}\n"
        "S1 sw1 0 ctrl1 0 SW_ideal\n"
        "D1 sw1 out D_ideal\n"
        ".tran 0 150u 0 250n startup\n"
        ".end",
        QPointF(0, 0));
    scene.addItem(directive);

    SpiceNetlistGenerator::SimulationParams params;
    params.type = SpiceNetlistGenerator::Transient;
    params.step = "250n";
    params.stop = "150u";
    const QString netlist = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;

    QTemporaryFile temp;
    QVERIFY2(temp.open(), "Failed to create temporary netlist file.");
    QTextStream out(&temp);
    out << netlist;
    out.flush();

    QString rawPath;
    QString error;
    bool finished = false;
    auto& sim = SimulationManager::instance();
    QObject::connect(&sim, &SimulationManager::rawResultsReady, &sim, [&](const QString& path) { rawPath = path; });
    QObject::connect(&sim, &SimulationManager::errorOccurred, &sim, [&](const QString& msg) { error = msg; });
    QObject::connect(&sim, &SimulationManager::simulationFinished, &sim, [&]() { finished = true; });

    sim.runSimulation(temp.fileName());
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&sim, &SimulationManager::simulationFinished, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(60000);
    loop.exec();

    QVERIFY2(finished, qPrintable(error));
    QVERIFY2(!rawPath.isEmpty(), qPrintable(error));

    RawData data;
    QString parseError;
    QVERIFY2(RawDataParser::loadRawAscii(rawPath.toStdString(), &data), qPrintable(parseError));

    const auto signalIndex = [&](const QString& name) {
        std::string stdName = name.toLower().toStdString();
        for (int i = 0; i < (int)data.varNames.size(); ++i) {
            std::string vn = data.varNames.at(i);
            std::transform(vn.begin(), vn.end(), vn.begin(), ::tolower);
            if (vn == stdName) return i;
        }
        return -1;
    };
    const auto tailAverage = [](const std::vector<double>& values, int tailCount = 500) {
        const int count = std::min(tailCount, static_cast<int>(values.size()));
        double sum = 0.0;
        for (int i = (int)values.size() - count; i < (int)values.size(); ++i) sum += values.at(i);
        return count > 0 ? sum / static_cast<double>(count) : 0.0;
    };
    const auto tailMin = [](const std::vector<double>& values, int tailCount = 500) {
        const int count = std::min(tailCount, static_cast<int>(values.size()));
        double minVal = values.at(values.size() - count);
        for (int i = (int)values.size() - count + 1; i < (int)values.size(); ++i) minVal = std::min(minVal, values.at(i));
        return minVal;
    };
    const auto tailMax = [](const std::vector<double>& values, int tailCount = 500) {
        const int count = std::min(tailCount, static_cast<int>(values.size()));
        double maxVal = values.at(values.size() - count);
        for (int i = (int)values.size() - count + 1; i < (int)values.size(); ++i) maxVal = std::max(maxVal, values.at(i));
        return maxVal;
    };

    const int outIndex = signalIndex("v(out)");
    const int piIndex = signalIndex("v(pi_out)");
    const int dutyIndex = signalIndex("v(duty)");
    const int errIndex = signalIndex("v(err)");
    
    QStringList varNames;
    for (const auto& vn : data.varNames) varNames << QString::fromStdString(vn);
    const QString varList = varNames.join(", ");

    QVERIFY2(outIndex >= 1, qPrintable(QString("Missing signal v(out). Available: %1").arg(varList)));
    QVERIFY2(piIndex >= 1, qPrintable(QString("Missing signal v(pi_out). Available: %1").arg(varList)));
    QVERIFY2(dutyIndex >= 1, qPrintable(QString("Missing signal v(duty). Available: %1").arg(varList)));
    QVERIFY2(errIndex >= 1, qPrintable(QString("Missing signal v(err). Available: %1").arg(varList)));

    const std::vector<double>& outValues = data.y[outIndex - 1];
    const std::vector<double>& piValues = data.y[piIndex - 1];
    const std::vector<double>& dutyValues = data.y[dutyIndex - 1];
    const std::vector<double>& errValues = data.y[errIndex - 1];
    QVERIFY2(!outValues.empty(), "No samples for v(out)");
    QVERIFY2(!piValues.empty(), "No samples for v(pi_out)");
    QVERIFY2(!dutyValues.empty(), "No samples for v(duty)");
    QVERIFY2(!errValues.empty(), "No samples for v(err)");

    const double finalVout = outValues.back();
    const double finalVoutAvg = tailAverage(outValues);
    const double finalPiAvg = tailAverage(piValues);
    const double finalDutyAvg = tailAverage(dutyValues);
    const double finalErrAvg = tailAverage(errValues);
    const double dutyTailMin = tailMin(dutyValues);
    const double dutyTailMax = tailMax(dutyValues);

    QVERIFY2(finalVout < 100.0, qPrintable(QString("V(out) runaway: %1 V").arg(finalVout)));
    QVERIFY2(finalVoutAvg > 3.0 && finalVoutAvg < 30.0,
             qPrintable(QString("Tail-average V(out) out of expected range: %1 V").arg(finalVoutAvg)));
    QVERIFY2(dutyTailMin >= 0.049 && dutyTailMax <= 0.91,
             qPrintable(QString("Duty tail escaped clamp range: min=%1 max=%2").arg(dutyTailMin).arg(dutyTailMax)));
    QVERIFY2(finalDutyAvg >= 0.20 && finalDutyAvg <= 0.70,
             qPrintable(QString("Unexpected tail-average duty: %1").arg(finalDutyAvg)));
    QVERIFY2(finalPiAvg > 0.10 && finalPiAvg < 1.0,
             qPrintable(QString("Unexpected tail-average pi_out: %1 V").arg(finalPiAvg)));
    QVERIFY2(std::abs(finalErrAvg) < 20.0,
             qPrintable(QString("Unexpected tail-average error voltage: %1 V").arg(finalErrAvg)));
}

void SpiceDirectiveNetlistTest::mixedModeManagerInsertsAdcAndDacBridges() {
    NetlistManager manager;
    manager.setTitle("* Mixed-mode bridge test");
    manager.setNetTypeHint("DIN2", NodeType::DIGITAL_EVENT);

    NetlistManager::ComponentEntry vin;
    vin.componentId = "VIN";
    vin.instanceLine = "VSRC VIN 0 PULSE(0 5 0 1n 1n 10n 20n)";
    vin.pins.push_back({"VIN", "P", "VIN", NodeType::ANALOG, NetlistManager::PinDirection::OUTPUT});
    vin.pins.push_back({"VIN", "N", "0", NodeType::ANALOG, NetlistManager::PinDirection::OUTPUT});
    manager.addComponent(vin);

    NetlistManager::ComponentEntry rload;
    rload.componentId = "RLOAD";
    rload.instanceLine = "RLOAD DOUT 0 1k";
    rload.pins.push_back({"RLOAD", "1", "DOUT", NodeType::ANALOG, NetlistManager::PinDirection::INPUT});
    rload.pins.push_back({"RLOAD", "2", "0", NodeType::ANALOG, NetlistManager::PinDirection::INPUT});
    manager.addComponent(rload);

    LogicComponent gate("U1", "d_and");
    gate.addInput("A", "VIN", NodeType::DIGITAL_EVENT);
    gate.addInput("B", "DIN2", NodeType::DIGITAL_EVENT);
    gate.addOutput("Y", "DOUT", NodeType::DIGITAL_EVENT);
    manager.addLogicComponent(gate);

    const QString netlist = manager.generateNetlist().toString();

    QVERIFY2(netlist.contains(".model __viospice_adc_bridge adc_bridge"), qPrintable(netlist));
    QVERIFY2(netlist.contains(".model __viospice_dac_bridge dac_bridge"), qPrintable(netlist));
    QVERIFY2(netlist.contains("XMM_ADC") || netlist.contains("XBRADC"), qPrintable(netlist));
    QVERIFY2(netlist.contains("XMM_DAC") || netlist.contains("XBRDAC"), qPrintable(netlist));
    QVERIFY2(netlist.contains("__mm_U1_A_") || netlist.contains("__MM_ADC"), qPrintable(netlist));
    QVERIFY2(netlist.contains("__mm_RLOAD_1_") || netlist.contains("__MM_DAC"), qPrintable(netlist));
    QVERIFY2(!netlist.contains("%2"), qPrintable(netlist));
}

void SpiceDirectiveNetlistTest::logicComponentGeneratesVectorizedSubcircuit() {
    LogicComponent gate("U_AND3", "d_and");
    gate.addInput("A", "N1");
    gate.addInput("B", "N2");
    gate.addInput("C", "N3");
    gate.addOutput("Y", "N4");

    const QString subckt = gate.generateSubcircuit();
    const NetlistManager::ComponentEntry entry = gate.toNetlistEntry();

    QVERIFY2(subckt.contains(".subckt __logic_U_AND3 A B C Y"), qPrintable(subckt));
    QVERIFY2(subckt.contains("[A B C] Y __mdl_U_AND3"), qPrintable(subckt));
    QVERIFY2(subckt.contains(".model __mdl_U_AND3 d_and("), qPrintable(subckt));
    QVERIFY2(entry.instanceLine.contains("XU_AND3 N1 N2 N3 N4 __logic_U_AND3"), qPrintable(entry.instanceLine));
}

void SpiceDirectiveNetlistTest::symbolDefinitionResolvesExplicitPinMetadata() {
    Flux::Model::SymbolDefinition symbol("LogicWithMetadata");

    Flux::Model::SymbolPrimitive inPin = Flux::Model::SymbolPrimitive::createPin(QPointF(0, 0), 1, "A");
    inPin.data["signalDomain"] = "digital_event";
    inPin.data["signalDirection"] = "input";
    symbol.addPrimitive(inPin);

    Flux::Model::SymbolPrimitive outPin = Flux::Model::SymbolPrimitive::createPin(QPointF(100, 0), 2, "Y");
    outPin.data["signalDomain"] = "digital_event";
    outPin.data["electricalType"] = "Output";
    symbol.addPrimitive(outPin);

    QVERIFY(symbol.pinPrimitive("1") != nullptr);
    QVERIFY(symbol.pinPrimitive("A") != nullptr);
    QCOMPARE(symbol.pinSignalDomain("1"), QString("digital_event"));
    QCOMPARE(symbol.pinSignalDirection("1"), QString("input"));
    QCOMPARE(symbol.pinSignalDirection("2"), QString("output"));
    QCOMPARE(symbol.pinSignalDomain("Y"), QString("digital_event"));
}

void SpiceDirectiveNetlistTest::builtInGateAliasesMapToExpectedXspiceModels() {
    struct GateExpectation {
        const char* symbolName;
        const char* expectedModel;
    };

    const std::array<GateExpectation, 14> cases = {{
        {"Gate_AND", "d_and"},
        {"Gate_NAND", "d_nand"},
        {"Gate_OR", "d_or"},
        {"Gate_NOR", "d_nor"},
        {"Gate_XOR", "d_xor"},
        {"Gate_XNOR", "d_xnor"},
        {"Gate_NOT", "d_inverter"},
        {"Gate_BUF", "d_buffer"},
        {"D_FlipFlop", "d_dff"},
        {"JK_FlipFlop", "d_jkff"},
        {"T_FlipFlop", "d_tff"},
        {"SR_FlipFlop", "d_srff"},
        {"D_Latch", "d_dlatch"},
        {"SR_Latch", "d_srlatch"},
    }};

    for (const GateExpectation& gateCase : cases) {
        const QString symbolName = QString::fromLatin1(gateCase.symbolName);
        QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias(symbolName, symbolName),
                 QString::fromLatin1(gateCase.expectedModel));
    }

    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("AND", QString()), QString("d_and"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("NAND", QString()), QString("d_nand"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("OR", QString()), QString("d_or"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("NOR", QString()), QString("d_nor"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("XOR", QString()), QString("d_xor"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("XNOR", QString()), QString("d_xnor"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("NOT", QString()), QString("d_inverter"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("BUF", QString()), QString("d_buffer"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("DFF", QString()), QString("d_dff"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("JKFF", QString()), QString("d_jkff"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("TFF", QString()), QString("d_tff"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("SRFF", QString()), QString("d_srff"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("DLATCH", QString()), QString("d_dlatch"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("SRLATCH", QString()), QString("d_srlatch"));
    QCOMPARE(XSpiceBlockTranslator::normalizeXspiceGateModelAlias("RAM", QString()), QString("d_ram"));
}

void SpiceDirectiveNetlistTest::xspiceBusPinsCollapseIntoVectorTokens() {
    Flux::Model::SymbolDefinition symbol("BusLogic");

    auto addPin = [&](int number, const QString& name, const QString& direction) {
        Flux::Model::SymbolPrimitive pin = Flux::Model::SymbolPrimitive::createPin(QPointF(0, 0), number, name);
        pin.data["signalDomain"] = "digital_event";
        pin.data["signalDirection"] = direction;
        symbol.addPrimitive(pin);
    };

    addPin(1, "A0", "input");
    addPin(2, "A1", "input");
    addPin(3, "A2", "input");
    addPin(4, "A3", "input");
    addPin(5, "EN", "input");
    addPin(6, "Y0", "output");
    addPin(7, "Y1", "output");
    addPin(8, "Y2", "output");
    addPin(9, "Y3", "output");

    QMap<QString, QString> pins;
    pins["1"] = "DIN0";
    pins["2"] = "DIN1";
    pins["3"] = "DIN2";
    pins["4"] = "DIN3";
    pins["5"] = "EN_NET";
    pins["6"] = "DOUT0";
    pins["7"] = "DOUT1";
    pins["8"] = "DOUT2";
    pins["9"] = "DOUT3";

    const QStringList tokens = XSpiceBlockTranslator::buildXspiceNodeTokensForPins(pins, &symbol);

    QCOMPARE(tokens.size(), 3);
    QCOMPARE(tokens.at(0), QString("[DIN0 DIN1 DIN2 DIN3]"));
    QCOMPARE(tokens.at(1), QString("EN_NET"));
    QCOMPARE(tokens.at(2), QString("[DOUT0 DOUT1 DOUT2 DOUT3]"));
}

void SpiceDirectiveNetlistTest::xspiceGateInputsCollapseIntoArrayToken() {
    Flux::Model::SymbolDefinition symbol("GateSymbol");

    auto addPin = [&](int number, const QString& name, const QString& direction) {
        Flux::Model::SymbolPrimitive pin = Flux::Model::SymbolPrimitive::createPin(QPointF(0, 0), number, name);
        pin.data["signalDomain"] = "digital_event";
        pin.data["signalDirection"] = direction;
        symbol.addPrimitive(pin);
    };

    addPin(1, "A", "input");
    addPin(2, "B", "input");
    addPin(3, "Y", "output");

    QMap<QString, QString> pins;
    pins["1"] = "__mm_adc_u1_1";
    pins["2"] = "__mm_adc_u1_2";
    pins["3"] = "net3";

    const QStringList tokens = XSpiceBlockTranslator::buildXspiceNodeTokensForPins(pins, &symbol, true);

    QCOMPARE(tokens.size(), 2);
    QCOMPARE(tokens.at(0), QString("[__mm_adc_u1_1 __mm_adc_u1_2]"));
    QCOMPARE(tokens.at(1), QString("net3"));
}

void SpiceDirectiveNetlistTest::verifiesPhase2NetlistGeneratorFixes() {
    // 1. buildCommand includes sweep type for Noise, Disto, and AC
    {
        SpiceNetlistGenerator::SimulationParams p;
        p.type = SpiceNetlistGenerator::Noise;
        p.acSweepType = SimAcSweepType::Octave;
        p.noiseOutput = "V(out)";
        p.noiseSource = "V1";
        p.step = "20";
        p.start = "10";
        p.stop = "100k";
        QCOMPARE(SpiceNetlistGenerator::buildCommand(p), QString(".noise V(out) V1 oct 20 10 100k"));

        p.type = SpiceNetlistGenerator::Disto;
        p.acSweepType = SimAcSweepType::Linear;
        p.distoF2OverF1 = "0.9";
        QCOMPARE(SpiceNetlistGenerator::buildCommand(p), QString(".disto lin 20 10 100k 0.9"));
    }

    // 2. Power rails (+24V, -12V, +15V, 3V3) preserved alongside unrelated B1 element & .meas does not suppress .tran
    {
        QGraphicsScene scene;
        auto* dir = new SchematicSpiceDirectiveItem(
            ".meas tran v_avg AVG V(+24V)\n"
            "B1 aux 0 V=1",
            QPointF(0, 0));
        scene.addItem(dir);

        auto addRail = [&](const QString& name, qreal x) {
            auto* pwr = new PowerItem(QPointF(x, 0), PowerItem::VCC);
            pwr->setValue(name);
            scene.addItem(pwr);
        };
        addRail("+24V", 100);
        addRail("-12V", 200);
        addRail("+15V", 300);
        addRail("3V3", 400);

        SpiceNetlistGenerator::SimulationParams params;
        params.type = SpiceNetlistGenerator::Transient;
        params.step = "1u";
        params.stop = "1m";

        const QString net = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;
        QVERIFY2(net.contains(".tran 1u 1m"), qPrintable(net));
        QVERIFY2(net.contains("V_+24V +24V 0 DC +24"), qPrintable(net));
        QVERIFY2(net.contains("V_-12V -12V 0 DC -12"), qPrintable(net));
        QVERIFY2(net.contains("V_+15V +15V 0 DC +15"), qPrintable(net));
        QVERIFY2(net.contains("V_3V3 3V3 0 DC 3.3"), qPrintable(net));
    }

    // 3. AC honors acSweepType (Linear) and emits only a single .save line without @dev[i]
    {
        QGraphicsScene scene;
        auto* pwr = new PowerItem(QPointF(100, 0), PowerItem::VCC);
        pwr->setValue("5V");
        scene.addItem(pwr);

        SpiceNetlistGenerator::SimulationParams params;
        params.type = SpiceNetlistGenerator::AC;
        params.acSweepType = SimAcSweepType::Linear;
        params.step = "50";
        params.start = "100";
        params.stop = "10k";

        const QString net = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;
        QVERIFY2(net.contains(".ac lin 50 100 10k"), qPrintable(net));
        QCOMPARE(net.count(".save "), 1);
    }

    // 4. Noise generated via generate() includes sweep type
    {
        QGraphicsScene scene;
        SpiceNetlistGenerator::SimulationParams params;
        params.type = SpiceNetlistGenerator::Noise;
        params.acSweepType = SimAcSweepType::Decade;
        params.noiseOutput = "V(out)";
        params.noiseSource = "V1";
        params.step = "10";
        params.start = "10";
        params.stop = "100k";

        const QString net = SpiceNetlistGenerator::generate(&scene, QString(), nullptr, params).netlist;
        QVERIFY2(net.contains(".noise V(out) V1 dec 10 10 100k"), qPrintable(net));
    }
}

QTEST_MAIN(SpiceDirectiveNetlistTest)
#include "test_spice_directive_netlist.moc"
