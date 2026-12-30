/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "manufacturing_exporter.h"

#include "../gerber/gerber_exporter.h"
#include "../gerber/nc_drill_exporter.h"
#include "../items/component_item.h"
#include "../items/pad_item.h"
#include "../items/pcb_item.h"
#include "../items/trace_item.h"
#include "../items/via_item.h"
#include "../layers/pcb_layer.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QProcess>
#include <QTemporaryDir>
#include <QTextStream>
#include <cmath>

namespace {
QString xmlEscape(QString s) {
    s.replace('&', "&amp;");
    s.replace('<', "&lt;");
    s.replace('>', "&gt;");
    s.replace('"', "&quot;");
    s.replace(QChar('\''), "&apos;");
    return s;
}
}

bool ManufacturingExporter::exportIPC2581(QGraphicsScene* scene, const QString& filePath, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene.";
        return false;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Cannot open IPC-2581 output file.";
        return false;
    }

    QTextStream out(&file);
    const QRectF bb = scene->itemsBoundingRect();
    const QString ts = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    out << "<IPC-2581 revision=\"C\" xmlns=\"http://webstds.ipc.org/2581\">\n";
    out << "  <Header>\n";
    out << "    <Source software=\"Viora EDA\" version=\"0.2\"/>\n";
    out << "    <Date>" << ts << "</Date>\n";
    out << "    <Units>MM</Units>\n";
    out << "    <Spec revision=\"C\"/>\n";
    out << "  </Header>\n";

    // Layer Stackup & Dielectrics
    out << "  <Content>\n";
    out << "    <LayerStackup name=\"PRIMARY_STACKUP\">\n";
    const auto stackup = PCBLayerManager::instance().stackup();
    for (const auto& layer : stackup.stack) {
        out << "      <Layer name=\"" << xmlEscape(layer.name) << "\" type=\"" << xmlEscape(layer.type)
            << "\" thicknessMm=\"" << QString::number(layer.thickness, 'f', 4) << "\" material=\"" << xmlEscape(layer.material)
            << "\" er=\"" << QString::number(layer.dielectricConstant, 'f', 2) << "\" copperWeightOz=\"" << layer.copperWeightOz
            << "\"/>\n";
    }
    out << "    </LayerStackup>\n";
    out << "  </Content>\n";

    // BOM Assembly Information
    out << "  <Bom name=\"BOM_PRIMARY\">\n";
    for (QGraphicsItem* g : scene->items()) {
        if (ComponentItem* comp = dynamic_cast<ComponentItem*>(g)) {
            out << "    <BomItem refDes=\"" << xmlEscape(comp->name())
                << "\" package=\"" << xmlEscape(comp->componentType())
                << "\" val=\"" << xmlEscape(comp->value())
                << "\"/>\n";
        }
    }
    out << "  </Bom>\n";

    // ECAD Geometry & Layout Features
    out << "  <Ecad name=\"ECAD_PRIMARY\">\n";
    out << "    <CadHeader>\n";
    out << "      <Units>MM</Units>\n";
    out << "      <BoundingBox minX=\"" << QString::number(bb.left(), 'f', 4)
        << "\" minY=\"" << QString::number(-bb.bottom(), 'f', 4)
        << "\" maxX=\"" << QString::number(bb.right(), 'f', 4)
        << "\" maxY=\"" << QString::number(-bb.top(), 'f', 4) << "\"/>\n";
    out << "    </CadHeader>\n";
    out << "    <CadData>\n";
    out << "      <Step name=\"BOARD\">\n";

    // Components Placement
    out << "        <Components>\n";
    for (QGraphicsItem* g : scene->items()) {
        if (ComponentItem* comp = dynamic_cast<ComponentItem*>(g)) {
            const PCBLayer* l = PCBLayerManager::instance().layer(comp->layer());
            const bool isTop = (!l || l->side() != PCBLayer::Bottom);
            const QPointF sp = comp->scenePos();
            double ipcRot = std::fmod(360.0 - std::fmod(comp->rotation(), 360.0), 360.0);
            if (ipcRot < 0.0) ipcRot += 360.0;
            out << "          <Component refDes=\"" << xmlEscape(comp->name())
                << "\" pkg=\"" << xmlEscape(comp->componentType())
                << "\" x=\"" << QString::number(sp.x(), 'f', 4)
                << "\" y=\"" << QString::number(-sp.y(), 'f', 4)
                << "\" rotation=\"" << QString::number(ipcRot, 'f', 2)
                << "\" layer=\"" << (isTop ? "TOP" : "BOTTOM")
                << "\"/>\n";
        }
    }
    out << "        </Components>\n";

    // Copper Traces, Vias & Pads Features
    out << "        <LayerFeatures>\n";
    for (QGraphicsItem* g : scene->items()) {
        if (TraceItem* tr = dynamic_cast<TraceItem*>(g)) {
            const QPointF s = tr->mapToScene(tr->startPoint());
            const QPointF e = tr->mapToScene(tr->endPoint());
            out << "          <Polyline net=\"" << xmlEscape(tr->netName())
                << "\" layer=\"" << tr->layer()
                << "\" width=\"" << QString::number(tr->width(), 'f', 4)
                << "\" startX=\"" << QString::number(s.x(), 'f', 4)
                << "\" startY=\"" << QString::number(-s.y(), 'f', 4)
                << "\" endX=\"" << QString::number(e.x(), 'f', 4)
                << "\" endY=\"" << QString::number(-e.y(), 'f', 4)
                << "\"/>\n";
        } else if (ViaItem* via = dynamic_cast<ViaItem*>(g)) {
            const QPointF sp = via->scenePos();
            out << "          <Via net=\"" << xmlEscape(via->netName())
                << "\" x=\"" << QString::number(sp.x(), 'f', 4)
                << "\" y=\"" << QString::number(-sp.y(), 'f', 4)
                << "\" diameter=\"" << QString::number(via->diameter(), 'f', 4)
                << "\" drill=\"" << QString::number(via->drillSize(), 'f', 4)
                << "\" startLayer=\"" << via->startLayer()
                << "\" endLayer=\"" << via->endLayer()
                << "\"/>\n";
        } else if (PadItem* pad = dynamic_cast<PadItem*>(g)) {
            const QPointF sp = pad->scenePos();
            out << "          <Pad net=\"" << xmlEscape(pad->netName())
                << "\" x=\"" << QString::number(sp.x(), 'f', 4)
                << "\" y=\"" << QString::number(-sp.y(), 'f', 4)
                << "\" sizeX=\"" << QString::number(pad->size().width(), 'f', 4)
                << "\" sizeY=\"" << QString::number(pad->size().height(), 'f', 4)
                << "\" layer=\"" << pad->layer()
                << "\"/>\n";
        }
    }
    out << "        </LayerFeatures>\n";

    out << "      </Step>\n";
    out << "    </CadData>\n";
    out << "  </Ecad>\n";
    out << "</IPC-2581>\n";
    return true;
}

bool ManufacturingExporter::exportODBppPackage(QGraphicsScene* scene, const QString& outputDirectory, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene.";
        return false;
    }
    if (outputDirectory.isEmpty()) {
        if (error) *error = "Output directory is empty.";
        return false;
    }

    QDir root(outputDirectory);
    if (!root.exists() && !root.mkpath(".")) {
        if (error) *error = "Cannot create output directory.";
        return false;
    }

    const QString jobDir = root.filePath("odbpp_job");
    QDir().mkpath(jobDir + "/steps/pcb/layers");
    QDir().mkpath(jobDir + "/steps/pcb/drill");

    QFile matrix(jobDir + "/matrix");
    if (!matrix.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Cannot write ODB++ matrix file.";
        return false;
    }
    QTextStream m(&matrix);
    m << "# ODB++ matrix generated by Viora EDA\n";
    m << "# name,type,side\n";

    GerberExportSettings settings;
    settings.outputDirectory = jobDir + "/steps/pcb/layers";

    for (const PCBLayer& l : PCBLayerManager::instance().layers()) {
        if (l.type() != PCBLayer::Copper &&
            l.type() != PCBLayer::Silkscreen &&
            l.type() != PCBLayer::Soldermask &&
            l.type() != PCBLayer::Paste &&
            l.type() != PCBLayer::EdgeCuts &&
            l.type() != PCBLayer::Mechanical) {
            continue;
        }
        const QString safe = QString(l.name()).replace(" ", "_");
        const QString layerFile = jobDir + "/steps/pcb/layers/" + safe + ".gbr";
        if (GerberExporter::exportLayer(scene, l.id(), layerFile, settings)) {
            m << safe << "," << l.typeString() << "," << l.sideString() << "\n";
        }
    }

    GerberExporter::generateDrillFile(scene, jobDir + "/steps/pcb/drill/drills.drl");

    QFile info(jobDir + "/README.txt");
    if (info.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream i(&info);
        i << "Viora EDA ODB++ package (folder form)\n";
        i << "Generated: " << QDateTime::currentDateTimeUtc().toString(Qt::ISODate) << "\n";
    }

    return true;
}

// ============================================================================
// Pick-and-Place / Centroid Export
// ============================================================================

bool ManufacturingExporter::exportPickPlace(QGraphicsScene* scene, const QString& filePath,
                                             const PickPlaceOptions& options, QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene.";
        return false;
    }
    if (filePath.isEmpty()) {
        if (error) *error = "Output file path is empty.";
        return false;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = "Cannot open output file: " + filePath;
        return false;
    }

    QString content = generatePickPlaceContent(scene, options, error);
    if (content.isEmpty() && error && !error->isEmpty()) {
        return false;
    }

    QTextStream out(&file);
    out << content;
    return true;
}

QString ManufacturingExporter::generatePickPlaceContent(QGraphicsScene* scene,
                                                         const PickPlaceOptions& options,
                                                         QString* error) {
    if (!scene) {
        if (error) *error = "Invalid scene.";
        return QString();
    }

    const char sep = (options.format == CSV) ? ',' : '\t';
    const double unitFactor = options.useMillimeters ? 1.0 : 0.0393701; // mm to inches
    const QString unit = options.useMillimeters ? "mm" : "in";

    QStringList lines;

    // Header comment
    lines << "# Pick and Place file generated by Viora EDA";
    lines << "# Date: " + QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    lines << "# Units: " + unit;
    lines << "";

    // Column header
    QStringList header = {"Designator", "Mid X", "Mid Y", "Layer", "Rotation"};
    if (options.includeFootprint) header << "Footprint";
    if (options.includeValue) header << "Value";
    lines << header.join(QString(sep));

    // Component data
    int topCount = 0, bottomCount = 0;

    for (QGraphicsItem* g : scene->items()) {
        auto* comp = dynamic_cast<ComponentItem*>(g);
        if (!comp) continue;

        // Filter by side
        int layerId = comp->layer();
        PCBLayer* layer = PCBLayerManager::instance().layer(layerId);
        if (!layer) continue;

        bool isTop = layer->side() == PCBLayer::Top;
        bool isBottom = layer->side() == PCBLayer::Bottom;

        if (isTop && !options.includeTopSide) continue;
        if (isBottom && !options.includeBottomSide) continue;

        // Skip fiducials (typically named "FID" or similar)
        QString ref = comp->name();
        if (!options.includeFiducials && ref.startsWith("FID", Qt::CaseInsensitive)) continue;

        // Skip test points
        if (!options.includeTestPoints && ref.startsWith("TP", Qt::CaseInsensitive)) continue;

        // Position in selected units (Y negated to align Qt Y-down with Gerber/CPL Y-up)
        const QPointF sp = comp->scenePos();
        double x = sp.x() * unitFactor;
        double y = -sp.y() * unitFactor;
        double rot = std::fmod(360.0 - std::fmod(comp->rotation(), 360.0), 360.0);
        if (rot < 0.0) rot += 360.0;

        // Layer string (Top/Bottom)
        QString sideStr = isTop ? "Top" : "Bottom";

        // For bottom-side components, mirror X and adjust rotation
        if (isBottom) {
            x = -x;
            rot = std::fmod(360.0 - rot, 360.0);
            if (rot < 0.0) rot += 360.0;
        }

        auto escapeField = [sep](QString field) -> QString {
            if (field.contains(sep) || field.contains('"') || field.contains('\n') || field.contains('\r')) {
                field.replace('"', "\"\"");
                return "\"" + field + "\"";
            }
            return field;
        };

        // Build row
        QStringList row;
        row << escapeField(ref);
        row << QString::number(x, 'f', 4);
        row << QString::number(y, 'f', 4);
        row << sideStr;
        row << QString::number(rot, 'f', 2);
        if (options.includeFootprint) row << escapeField(comp->componentType());
        if (options.includeValue) row << escapeField(comp->value());

        lines << row.join(QString(sep));

        if (isTop) topCount++;
        else if (isBottom) bottomCount++;
    }

    return lines.join("\n") + "\n";
}

QString ManufacturingExporter::generateBOMCSV(QGraphicsScene* scene) {
    if (!scene) return QString();

    struct GroupedComp {
        QString comment;
        QString footprint;
        QStringList designators;
        QString lcscPartNumber;
    };
    QMap<QString, GroupedComp> groups;

    for (QGraphicsItem* item : scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            QString ref = comp->name();
            if (ref.startsWith("FID", Qt::CaseInsensitive) || ref.startsWith("TP", Qt::CaseInsensitive)) continue;

            auto csvEscape = [](QString s) {
                return s.replace("\"", "\"\"");
            };
            QString val = comp->value().trimmed();
            QString fp = comp->componentType().trimmed();
            if (fp.isEmpty()) fp = "SMD";
            QString key = val + "___" + fp;

            if (!groups.contains(key)) {
                groups[key] = {val, fp, {ref}, ""};
            } else {
                groups[key].designators.append(ref);
            }
        }
    }

    auto csvEscape = [](QString s) {
        return s.replace("\"", "\"\"");
    };

    QStringList csvLines;
    csvLines << "Comment/Value,Designator,Footprint,Quantity,LCSC Part #";

    for (auto it = groups.begin(); it != groups.end(); ++it) {
        it.value().designators.sort(Qt::CaseInsensitive);
        QString desList = "\"" + csvEscape(it.value().designators.join(",")) + "\"";
        csvLines << QString("\"%1\",%2,\"%3\",%4,\"\"")
                       .arg(csvEscape(it.value().comment))
                       .arg(desList)
                       .arg(csvEscape(it.value().footprint))
                       .arg(it.value().designators.size());
    }

    return csvLines.join("\n") + "\n";
}

QString ManufacturingExporter::generateCPLCSV(QGraphicsScene* scene, FabricatorPreset preset) {
    if (!scene) return QString();

    QStringList csvLines;

    if (preset == PCBWay) {
        csvLines << "Designator,Footprint,Mid X,Mid Y,Layer,Rotation,Comment";
    } else if (preset == Eurocircuits) {
        csvLines << "Designator,Center X(mm),Center Y(mm),Layer,Rotation,Package,Value";
    } else {
        // Default JLCPCB Format
        csvLines << "Designator,Val,Package,Mid X,Mid Y,Rotation,Layer";
    }

    for (QGraphicsItem* item : scene->items()) {
        if (auto* comp = dynamic_cast<ComponentItem*>(item)) {
            QString ref = comp->name();
            if (ref.isEmpty() || ref.startsWith("FID", Qt::CaseInsensitive) || ref.startsWith("TP", Qt::CaseInsensitive)) continue;

            const PCBLayer* layer = PCBLayerManager::instance().layer(comp->layer());
            bool isTop = (!layer || layer->side() != PCBLayer::Bottom);
            QString sideStr = isTop ? "Top" : "Bottom";

            const QPointF sp = comp->scenePos();
            double x = sp.x();
            double y = -sp.y();
            double rot = std::fmod(360.0 - std::fmod(comp->rotation(), 360.0), 360.0);
            if (rot < 0.0) rot += 360.0;

            if (!isTop) {
                x = -x;
                rot = std::fmod(360.0 - rot, 360.0);
                if (rot < 0.0) rot += 360.0;
            }

            auto csvEscape = [](QString s) {
                return s.replace("\"", "\"\"");
            };
            QString val = comp->value().trimmed();
            QString pkg = comp->componentType().trimmed();
            if (pkg.isEmpty()) pkg = "Component";

            if (preset == PCBWay) {
                csvLines << QString("%1,\"%2\",%3,%4,%5,%6,\"%7\"")
                               .arg(csvEscape(ref)).arg(csvEscape(pkg))
                               .arg(x, 0, 'f', 4).arg(y, 0, 'f', 4)
                               .arg(sideStr).arg(rot, 0, 'f', 2).arg(csvEscape(val));
            } else if (preset == Eurocircuits) {
                csvLines << QString("%1,%2,%3,%4,%5,\"%6\",\"%7\"")
                               .arg(csvEscape(ref))
                               .arg(x, 0, 'f', 4).arg(y, 0, 'f', 4)
                               .arg(sideStr).arg(rot, 0, 'f', 2).arg(csvEscape(pkg)).arg(csvEscape(val));
            } else {
                // JLCPCB Standard
                csvLines << QString("%1,\"%2\",\"%3\",%4,%5,%6,%7")
                               .arg(csvEscape(ref)).arg(csvEscape(val)).arg(csvEscape(pkg))
                               .arg(x, 0, 'f', 4).arg(y, 0, 'f', 4)
                               .arg(rot, 0, 'f', 2).arg(sideStr);
            }
        }
    }

    return csvLines.join("\n") + "\n";
}

bool ManufacturingExporter::exportManufacturingPackage(QGraphicsScene* scene,
                                                       const QString& outputPath,
                                                       const ManufacturingPackageOptions& options,
                                                       QString* error) {
    if (!scene) {
        if (error) *error = "Invalid PCB scene pointer.";
        return false;
    }

    QTemporaryDir tempDir;
    if (!tempDir.isValid()) {
        if (error) *error = "Failed to create temporary export directory.";
        return false;
    }

    QDir tempDirHandle(tempDir.path());

    // 1. Export Gerber Layers (including active inner copper layers for multi-layer boards)
    if (options.includeGerbers) {
        QList<int> exportLayers = {
            PCBLayerManager::TopCopper
        };
        const int copperCount = PCBLayerManager::instance().copperLayerCount();
        for (int idx = 1; idx <= copperCount - 2 && idx <= 30; ++idx) {
            exportLayers.append(100 + idx);
        }
        exportLayers << PCBLayerManager::BottomCopper
                     << PCBLayerManager::TopSilkscreen
                     << PCBLayerManager::BottomSilkscreen
                     << PCBLayerManager::TopSoldermask
                     << PCBLayerManager::BottomSoldermask
                     << PCBLayerManager::TopPaste
                     << PCBLayerManager::BottomPaste
                     << PCBLayerManager::EdgeCuts
                     << PCBLayerManager::Mechanical1
                     << PCBLayerManager::Mechanical2
                     << PCBLayerManager::Mechanical3
                     << PCBLayerManager::Mechanical4;

        for (int layerId : exportLayers) {
            PCBLayer* layer = PCBLayerManager::instance().layer(layerId);
            if (!layer) continue;

            QString ext = ".gbr";
            if (options.preset == PCBWay) {
                if (layerId == PCBLayerManager::TopCopper) ext = ".gtl";
                else if (layerId == PCBLayerManager::BottomCopper) ext = ".gbl";
                else if (layerId >= 101 && layerId <= 130) ext = QString(".g%1l").arg((layerId - 100) + 1);
                else if (layerId == PCBLayerManager::TopSilkscreen) ext = ".gto";
                else if (layerId == PCBLayerManager::BottomSilkscreen) ext = ".gbo";
                else if (layerId == PCBLayerManager::TopSoldermask) ext = ".gts";
                else if (layerId == PCBLayerManager::BottomSoldermask) ext = ".gbs";
                else if (layerId == PCBLayerManager::TopPaste) ext = ".gtp";
                else if (layerId == PCBLayerManager::BottomPaste) ext = ".gbp";
                else if (layerId == PCBLayerManager::EdgeCuts) ext = ".gko";
                else if (layerId == PCBLayerManager::Mechanical1) ext = ".gm1";
                else if (layerId == PCBLayerManager::Mechanical2) ext = ".gm2";
                else if (layerId == PCBLayerManager::Mechanical3) ext = ".gm3";
                else if (layerId == PCBLayerManager::Mechanical4) ext = ".gm4";
            }

            QString fileName = layer->name().replace(" ", "_") + ext;
            QString gbrPath = tempDirHandle.filePath(fileName);
            GerberExporter::exportLayer(scene, layerId, gbrPath, GerberExportSettings());
        }
    }

    // 2. Export NC Drill Files
    if (options.includeDrill) {
        NCDrillExporter::DrillOptions drillOpts;
        NCDrillExporter::exportDrills(scene, tempDir.path(), drillOpts);
    }

    // 3. Export BOM & CPL CSVs
    if (options.includeBOM) {
        QString bomContent = generateBOMCSV(scene);
        QFile bomFile(tempDirHandle.filePath("BOM_JLCPCB.csv"));
        if (bomFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&bomFile);
            out << bomContent;
            bomFile.close();
        }
    }

    if (options.includeCPL) {
        QString cplContent = generateCPLCSV(scene, options.preset);
        QFile cplFile(tempDirHandle.filePath("CPL_JLCPCB.csv"));
        if (cplFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&cplFile);
            out << cplContent;
            cplFile.close();
        }
    }

    // 4. Compress output into ZIP file or Copy to Target Dir
    if (options.zipPackage || outputPath.endsWith(".zip", Qt::CaseInsensitive)) {
        QFileInfo outFi(outputPath);
        QDir().mkpath(outFi.absolutePath());

        bool zipped = false;
#ifdef Q_OS_WIN
        // Prefer a real zip tool if present (Git for Windows, 7-Zip), then fall
        // back to the built-in Windows tar.exe (Win10 1803+) and finally
        // PowerShell Compress-Archive.
        const QStringList tools = { "zip", "7z" };
        for (const QString& tool : tools) {
            QProcess zipProc;
            zipProc.setWorkingDirectory(tempDir.path());
            if (tool == "7z") {
                zipProc.start(tool, QStringList() << "a" << "-tzip" << outputPath << ".");
            } else {
                zipProc.start(tool, QStringList() << "-r" << outputPath << ".");
            }
            zipProc.waitForFinished(10000);
            if (zipProc.exitCode() == 0 && QFile::exists(outputPath)) { zipped = true; break; }
        }

        if (!zipped) {
            QProcess tarProc;
            tarProc.setWorkingDirectory(tempDir.path());
            tarProc.start("tar", QStringList() << "-a" << "-c" << "-f" << outputPath << ".");
            tarProc.waitForFinished(15000);
            zipped = (tarProc.exitCode() == 0 && QFile::exists(outputPath));
        }

        if (!zipped) {
            QProcess psProc;
            psProc.setWorkingDirectory(tempDir.path());
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert("VIORA_ZIP_DEST", outputPath);
            psProc.setProcessEnvironment(env);
            psProc.start("powershell.exe", QStringList()
                << "-NoProfile" << "-NonInteractive" << "-Command"
                << "Compress-Archive -Path * -DestinationPath $env:VIORA_ZIP_DEST -Force");
            psProc.waitForFinished(30000);
            zipped = (psProc.exitCode() == 0 && QFile::exists(outputPath));
        }
#else
        QProcess zipProc;
        zipProc.setWorkingDirectory(tempDir.path());
        zipProc.start("zip", QStringList() << "-r" << outputPath << ".");
        zipProc.waitForFinished(10000);
        zipped = (zipProc.exitCode() == 0 && QFile::exists(outputPath));
#endif

        if (!zipped) {
            if (error) *error = "Failed to create ZIP package. Ensure a zip tool is installed.";
            return false;
        }
    } else {
        QDir targetDir(outputPath);
        QDir().mkpath(outputPath);
        for (const QString& file : tempDirHandle.entryList(QDir::Files)) {
            const QString dst = targetDir.filePath(file);
            QFile::remove(dst);
            QFile::copy(tempDirHandle.filePath(file), dst);
        }
    }

    return true;
}
