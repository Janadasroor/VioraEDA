/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "schematic_file_io.h"
#include "schematic_migrations.h"
#include "ltspice_asc_importer.h"
#include "net_manager.h"
#include "diagnostics/runtime_diagnostics.h"
#include "schematic_item.h"
#include "schematic_item_factory.h"
#include "wire_item.h"
#include "resistor_item.h"
#include "capacitor_item.h"
#include "inductor_item.h"
#include "diode_item.h"
#include "transistor_item.h"
#include "transformer_item.h"
#include "ic_item.h"
#include "power_item.h"
#include "net_label_item.h"
#include "no_connect_item.h"
#include "bus_item.h"
#include "schematic_sheet_item.h"
#include "hierarchical_port_item.h"
#include "../items/voltage_source_item.h"
#include "../items/tuning_slider_symbol_item.h"
#include "../items/generic_component_item.h"

#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDateTime>
#include <QFileInfo>
#include <QLineF>
#include <QDir>
#include <QSet>
#include <QDebug>

namespace {

const QSet<QString>& schematicPathLeafKeys() {
    static const QSet<QString> keys = {
        "firmwarePath", "svFilePath", "osdiPath", "scriptFile", "scriptPath",
        "pwlFile", "waveFile", "fileName", "modelPath"
    };
    return keys;
}

const QSet<QString>& schematicPathParamKeys() {
    static const QSet<QString> keys = {
        "firmwarePath", "systemVerilogFile", "osdi_path",
        "file_name", "lut_file", "init_file", "state_file", "process_file", "simulation"
    };
    return keys;
}

QString normalizePortablePath(const QString& raw, const QString& baseDir, bool forStore) {
    if (raw.isEmpty()) return raw;
    QString p = QDir::cleanPath(raw.trimmed().replace('\\', '/'));
    if (!forStore) return p;
    if (!baseDir.isEmpty() && QFileInfo(p).isAbsolute()) {
        const QString base = QDir::cleanPath(QFileInfo(baseDir).absoluteFilePath());
        if (p == base) return p;
        if (p.startsWith(base + "/")) {
            const QString rel = QDir(base).relativeFilePath(p);
            if (!rel.isEmpty()) return rel;
        }
    }
    return p;
}

void normalizePathValue(QJsonValue& value, const QString& baseDir, bool forStore) {
    if (value.isString()) {
        value = QJsonValue(normalizePortablePath(value.toString(), baseDir, forStore));
    }
}

void normalizeSchematicPaths(QJsonValue& value, const QString& baseDir, bool forStore) {
    if (value.isArray()) {
        QJsonArray arr = value.toArray();
        for (int i = 0; i < arr.size(); ++i) {
            QJsonValue elem = arr.at(i);
            normalizeSchematicPaths(elem, baseDir, forStore);
            arr[i] = elem;
        }
        value = arr;
    } else if (value.isObject()) {
        QJsonObject obj = value.toObject();
        const QStringList keys = obj.keys();
        for (const QString& k : keys) {
            QJsonValue v = obj.value(k);
            if (schematicPathLeafKeys().contains(k)) {
                normalizePathValue(v, baseDir, forStore);
            } else if (k == "paramExpressions" || k == "xspiceParams") {
                if (v.isObject()) {
                    QJsonObject m = v.toObject();
                    const QStringList mKeys = m.keys();
                    for (const QString& mk : mKeys) {
                        if (schematicPathParamKeys().contains(mk)) {
                            QJsonValue mv = m.value(mk);
                            normalizePathValue(mv, baseDir, forStore);
                            m[mk] = mv;
                        }
                    }
                    v = m;
                }
            } else if (k == "symbolDef" || k == "symbol") {
                if (v.isObject()) {
                    QJsonValue sub = v;
                    normalizeSchematicPaths(sub, baseDir, forStore);
                    v = sub;
                }
            }
            obj[k] = v;
        }
        value = obj;
    }
}

} // namespace

namespace {
QString& threadLocalLastError() {
    thread_local QString err;
    return err;
}
} // namespace

void SchematicFileIO::setLastError(const QString& err) {
    threadLocalLastError() = err;
}

bool SchematicFileIO::saveSchematic(QGraphicsScene* scene, const QString& filePath,
                                    const QString& pageSize, const QString& script,
                                    const TitleBlockData& titleBlock,
                                    const QMap<QString, QList<QString>>& busAliases,
                                    const QSet<QString>& ercExclusions,
                                    const QJsonObject* simulationSetup) {
    if (!scene) {
        setLastError("Invalid scene pointer");
        return false;
    }
    
    QJsonObject root;
    
    // File metadata
    QJsonObject metadata;
    metadata["version"] = FILE_FORMAT_VERSION;
    metadata["application"] = "viospice";
    metadata["createdAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    metadata["modifiedAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    root["metadata"] = metadata;
    
    // Page settings
    QJsonObject pageSettings;
    pageSettings["size"] = pageSize;
    pageSettings["orientation"] = "landscape";
    root["pageSettings"] = pageSettings;

    // Title Block metadata
    root["titleBlock"] = titleBlock.toJson();

    // Embed FluxScript (Hybrid Format) only if explicitly provided
    if (!script.isEmpty()) root["fluxScript"] = script;

    if (!busAliases.isEmpty()) {
        QJsonObject aliasesObj;
        for (auto it = busAliases.begin(); it != busAliases.end(); ++it) {
            aliasesObj[it.key()] = QJsonArray::fromStringList(it.value());
        }
        root["busAliases"] = aliasesObj;
    }
    if (!ercExclusions.isEmpty()) {
        QJsonArray arr;
        for (const QString& v : ercExclusions) arr.append(v);
        root["ercExclusions"] = arr;
    }

    if (simulationSetup && !simulationSetup->isEmpty()) {
        root["simulationSetup"] = *simulationSetup;
    }
    
    // Serialize all items
    root["items"] = serializeItems(scene);
    QJsonValue itemsVal = root["items"];
    normalizeSchematicPaths(itemsVal, QFileInfo(filePath).absolutePath(), true);
    root["items"] = itemsVal;
    
    // Write atomically via QSaveFile (temp file + atomic rename on commit)
    QJsonDocument doc(root);
    const QByteArray payload = doc.toJson(QJsonDocument::Compact);
    QSaveFile file(filePath);

    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        threadLocalLastError() = QString("Failed to open file for writing: %1").arg(file.errorString());
        return false;
    }

    const qint64 bytesWritten = file.write(payload);
    if (bytesWritten != payload.size()) {
        threadLocalLastError() = QString("Failed to write file: %1").arg(file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        threadLocalLastError() = QString("Failed to commit saved file: %1").arg(file.errorString());
        return false;
    }
    
    qDebug() << "Schematic saved successfully to" << filePath 
             << "(" << bytesWritten << "bytes)";
    return true;
}

bool SchematicFileIO::saveSchematicAI(QGraphicsScene* scene, const QString& filePath,
                                      const QString& pageSize, const QString& script,
                                      const TitleBlockData& titleBlock,
                                      const QMap<QString, QList<QString>>& busAliases,
                                      const QSet<QString>& ercExclusions,
                                      const QJsonObject* simulationSetup) {
    if (!scene) {
        threadLocalLastError() = "Invalid scene pointer";
        return false;
    }

    QJsonObject root;

    QJsonObject metadata;
    metadata["version"] = FILE_FORMAT_VERSION;
    metadata["application"] = "viospice";
    metadata["createdAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    metadata["modifiedAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    metadata["aiReadable"] = true;
    root["metadata"] = metadata;

    QJsonObject pageSettings;
    pageSettings["size"] = pageSize;
    pageSettings["orientation"] = "landscape";
    root["pageSettings"] = pageSettings;

    root["titleBlock"] = titleBlock.toJson();

    if (!script.isEmpty()) root["fluxScript"] = script;

    if (!busAliases.isEmpty()) {
        QJsonObject aliasesObj;
        for (auto it = busAliases.begin(); it != busAliases.end(); ++it) {
            aliasesObj[it.key()] = QJsonArray::fromStringList(it.value());
        }
        root["busAliases"] = aliasesObj;
    }
    if (!ercExclusions.isEmpty()) {
        QJsonArray arr;
        for (const QString& v : ercExclusions) arr.append(v);
        root["ercExclusions"] = arr;
    }
    if (simulationSetup && !simulationSetup->isEmpty()) {
        root["simulationSetup"] = *simulationSetup;
    }

    root["items"] = serializeItems(scene);
    {
        QJsonValue itemsVal = root["items"];
        normalizeSchematicPaths(itemsVal, QFileInfo(filePath).absolutePath(), true);
        root["items"] = itemsVal;
    }

    QJsonDocument doc(root);
    const QByteArray payload = doc.toJson(QJsonDocument::Indented);
    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        threadLocalLastError() = QString("Failed to open file for writing: %1").arg(file.errorString());
        return false;
    }
    const qint64 bytesWritten = file.write(payload);
    if (bytesWritten != payload.size()) {
        threadLocalLastError() = QString("Failed to write file: %1").arg(file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        threadLocalLastError() = QString("Failed to commit saved file: %1").arg(file.errorString());
        return false;
    }
    return true;
}

bool SchematicFileIO::loadSchematic(QGraphicsScene* scene, const QString& filePath,
                              QString& pageSize, TitleBlockData& titleBlock, QString* script,
                              QMap<QString, QList<QString>>* busAliases,
                              QSet<QString>* ercExclusions,
                              QJsonObject* simulationSetup) {
    FLUX_DIAG_SCOPE("SchematicFileIO::loadSchematic");
    if (!scene) {
        threadLocalLastError() = "Invalid scene pointer";
        return false;
    }

    if (filePath.endsWith(".kicad_sch", Qt::CaseInsensitive) || 
        filePath.endsWith(".SchDoc", Qt::CaseInsensitive)) {
        threadLocalLastError() = "Importing this file format is not yet supported.";
        return false;
    }

    if (filePath.endsWith(".asc", Qt::CaseInsensitive)) {
        QGraphicsScene tempScene;
        QString importedPageSize;
        if (!LtspiceAscImporter::importFile(&tempScene, filePath, importedPageSize, &threadLocalLastError())) {
            return false;
        }
        scene->clear();
        const QList<QGraphicsItem*> imported = tempScene.items();
        for (QGraphicsItem* gi : imported) {
            if (!gi->parentItem()) {
                tempScene.removeItem(gi);
                scene->addItem(gi);
            }
        }
        pageSize = importedPageSize.isEmpty() ? "A4" : importedPageSize;
        titleBlock = TitleBlockData();
        if (script) *script = QString();
        if (busAliases) busAliases->clear();
        if (ercExclusions) ercExclusions->clear();
        if (simulationSetup) *simulationSetup = QJsonObject();
        return true;
    }
    
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        threadLocalLastError() = QString("Failed to open file: %1").arg(file.errorString());
        return false;
    }
    
    QByteArray data = file.readAll();
    file.close();
    
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    
    if (parseError.error != QJsonParseError::NoError) {
        threadLocalLastError() = QString("JSON parse error at offset %1: %2")
                        .arg(parseError.offset)
                        .arg(parseError.errorString());
        return false;
    }
    
    if (!doc.isObject()) {
        threadLocalLastError() = "Invalid file format: root is not an object";
        return false;
    }
    
    QJsonObject root = doc.object();
    
    // Check file version
    QJsonObject metadata = root["metadata"].toObject();
    int version = metadata["version"].toInt(0);
    if (version > FILE_FORMAT_VERSION) {
        threadLocalLastError() = QString("File version %1 is newer than supported version %2")
                        .arg(version)
                        .arg(FILE_FORMAT_VERSION);
        return false;
    }

    // Upgrade files written by older builds to the current format in place.
    if (version < FILE_FORMAT_VERSION) {
        QString migrationError;
        if (!SchematicMigrations::applyMigrations(root, version, migrationError)) {
            threadLocalLastError() = QString("Failed to migrate file from version %1: %2")
                            .arg(version)
                            .arg(migrationError);
            return false;
        }
    }
    
    // Load page settings
    QJsonObject pageSettings = root["pageSettings"].toObject();
    pageSize = pageSettings["size"].toString("A4");

    // Load Title Block
    if (root.contains("titleBlock")) {
        titleBlock = TitleBlockData::fromJson(root["titleBlock"].toObject());
    }

    // Extract FluxScript if present
    if (script && root.contains("fluxScript")) {
        *script = root["fluxScript"].toString();
    }

    if (busAliases) {
        busAliases->clear();
        const QJsonObject aliasesObj = root.value("busAliases").toObject();
        for (auto it = aliasesObj.begin(); it != aliasesObj.end(); ++it) {
            QStringList members;
            const QJsonArray arr = it.value().toArray();
            for (const QJsonValue& v : arr) {
                const QString member = v.toString().trimmed();
                if (!member.isEmpty()) members.append(member);
            }
            if (!members.isEmpty()) (*busAliases)[it.key()] = members;
        }
    }
    if (ercExclusions) {
        ercExclusions->clear();
        const QJsonArray arr = root.value("ercExclusions").toArray();
        for (const QJsonValue& v : arr) {
            const QString key = v.toString().trimmed();
            if (!key.isEmpty()) ercExclusions->insert(key);
        }
    }

    if (simulationSetup) {
        *simulationSetup = QJsonObject();
        const QJsonValue simVal = root.value("simulationSetup");
        if (simVal.isObject()) {
            *simulationSetup = simVal.toObject();
        }
    }
    
    // Load items into a temporary scene first so failures never wipe the user's open scene
    {
        QJsonValue itemsVal = root["items"];
        normalizeSchematicPaths(itemsVal, QString(), false);
        root["items"] = itemsVal;
    }
    QGraphicsScene tempScene;
    if (!deserializeItems(&tempScene, root["items"].toArray())) {
        return false;
    }
    scene->clear();
    const QList<QGraphicsItem*> loadedItems = tempScene.items();
    for (QGraphicsItem* gi : loadedItems) {
        if (!gi->parentItem()) {
            tempScene.removeItem(gi);
            scene->addItem(gi);
        }
    }

    // Pin state is not serialized: rebuild sheet pins from each child file so
    // loads outside the GUI (CLI ERC/export, tests) see the same hierarchy
    // the editor shows after its own post-load sync. Without this, sheets
    // silently lose their ports here and child blocks disconnect.
    {
        const QString baseDir = QFileInfo(filePath).absolutePath();
        for (QGraphicsItem* gi : scene->items()) {
            if (auto* sheet = dynamic_cast<SchematicSheetItem*>(gi)) {
                sheet->updatePorts(baseDir);
            }
        }
    }

    return true;
}

bool SchematicFileIO::loadSchematicFromJson(QGraphicsScene* scene, const QJsonObject& root, QString* errorOut) {
    if (!scene) {
        if (errorOut) *errorOut = "Missing scene";
        return false;
    }
    if (!root.contains("items") || !root.value("items").isArray()) {
        if (errorOut) *errorOut = "Invalid schematic JSON: missing items array";
        return false;
    }
    scene->clear();
    QJsonValue itemsVal = root.value("items").toArray();
    normalizeSchematicPaths(itemsVal, QString(), false);
    if (!deserializeItems(scene, itemsVal.toArray())) {
        if (errorOut) *errorOut = threadLocalLastError();
        return false;
    }
    return true;
}

QString SchematicFileIO::lastError() {
    return threadLocalLastError();
}

QJsonArray SchematicFileIO::serializeItems(QGraphicsScene* scene) {
    QJsonArray itemsArray;
    
    QList<QGraphicsItem*> items = scene->items();
    for (QGraphicsItem* item : items) {
        if (!item) continue;

        // Skip grid lines and other non-schematic items
        if (item->data(0).toString() == "grid") {
            continue;
        }
        
        // Use qgraphicsitem_cast if possible, or dynamic_cast for our custom interface
        SchematicItem* schematicItem = dynamic_cast<SchematicItem*>(item);
        if (schematicItem && !schematicItem->isSubItem()) {
            QJsonObject itemJson = schematicItem->toJson();
            // Skip degenerate items that return empty JSON (e.g. single-point wires)
            if (!itemJson.isEmpty()) {
                itemsArray.append(itemJson);
            }
        }
    }
    
    qDebug() << "Serialized" << itemsArray.size() << "schematic items";
    return itemsArray;
}

bool SchematicFileIO::deserializeItems(QGraphicsScene* scene, const QJsonArray& itemsArray) {
    int loadedCount = 0;
    int errorCount = 0;
    
    for (const QJsonValue& itemValue : itemsArray) {
        if (!itemValue.isObject()) {
            errorCount++;
            continue;
        }
        
        QJsonObject itemJson = itemValue.toObject();
        if (itemJson.isEmpty()) continue; // Skip blanked-out items
        
        // Skip wire entries that are degenerate (fewer than 2 points)
        if (itemJson["type"].toString() == "Wire") {
            QJsonArray pts = itemJson["points"].toArray();
            if (pts.isEmpty()) {
                qDebug() << "Skipping wire with empty points array";
                continue;
            }
            if (pts.size() < 2) {
                qDebug() << "Skipping degenerate wire with" << pts.size() << "points";
                continue;
            }
            // Check for zero-length (all points identical)
            QJsonObject first = pts[0].toObject();
            bool allSame = true;
            for (int pi = 1; pi < pts.size(); ++pi) {
                QJsonObject p = pts[pi].toObject();
                if (p["x"].toDouble() != first["x"].toDouble() || p["y"].toDouble() != first["y"].toDouble()) {
                    allSame = false; break;
                }
            }
            if (allSame) {
                qDebug() << "Skipping zero-length wire";
                continue;
            }
        }
        SchematicItem* item = createItemFromJson(itemJson);
        
        if (item) {
            // rotation is already restored by each item's own fromJson()
            scene->addItem(item);
            loadedCount++;
        } else {
            qWarning() << "Failed to create item of type:" << itemJson["type"].toString();
            errorCount++;
        }
    }
    
    qDebug() << "Loaded" << loadedCount << "items," << errorCount << "errors";
    
    if (errorCount > 0 && loadedCount == 0) {
        threadLocalLastError() = "Failed to load any items from file";
        return false;
    }
    
    return true;
}

SchematicItem* SchematicFileIO::createItemFromJson(const QJsonObject& json) {
    QString type = json["type"].toString();
    
    if (type.isEmpty()) {
        return nullptr;
    }
    
    // Built-in interactive controls (switches, buttons, …) must instantiate
    // as their real item class even when the JSON carries an inline
    // symbolDef: a GenericComponentItem is not interactive, so its clicks
    // fall into probing and the control can never be toggled. Custom library
    // symbols are unaffected (the factory has no creator for them).
    QPointF pos(json["x"].toDouble(), json["y"].toDouble());
    SchematicItem* factoryCandidate = SchematicItemFactory::instance().createItem(type, pos, json);
    if (factoryCandidate && factoryCandidate->isInteractive()) {
        if (factoryCandidate->fromJson(json)) return factoryCandidate;
        delete factoryCandidate;
        factoryCandidate = nullptr;
    }

    // If the JSON carries an inline symbol definition, create a GenericComponentItem
    // directly from it. This bypasses the factory so that external/user symbols load
    // correctly even when their source library hasn't been indexed yet (e.g. during
    // async cold-start indexing).
    if (json.contains("symbolDef")) {
        QJsonObject symObj = json["symbolDef"].toObject();
        if (!symObj.isEmpty()) {
            SymbolDefinition saved = SymbolDefinition::fromJson(symObj);
            if (!saved.name().isEmpty()) {
                auto* item = new GenericComponentItem(saved);
                if (item->fromJson(json)) {
                    delete factoryCandidate;
                    return item;
                }
                delete item;
                qWarning() << "Inline symbolDef present but fromJson failed for type" << type;
            }
        }
    }
    
    // Reuse the factory-created item if available
    SchematicItem* item = factoryCandidate;
    if (item) {
        // Let the item restore its specific properties from JSON
        if (!item->fromJson(json)) {
            qWarning() << "Item of type" << type << "failed to load its properties from JSON";
            delete item;
            return nullptr;
        }
    } else {
        qWarning() << "Unknown item type:" << type;
    }
    
    return item;
}

QJsonObject SchematicFileIO::serializeSceneToJson(QGraphicsScene* scene, const QString& pageSize) {
    QJsonObject root;
    if (!scene) return root;

    QJsonObject metadata;
    metadata["version"] = FILE_FORMAT_VERSION;
    metadata["application"] = "viospice";
    metadata["exportedAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    root["metadata"] = metadata;

    QJsonObject pageSettings;
    pageSettings["size"] = pageSize;
    root["pageSettings"] = pageSettings;

    root["items"] = serializeItems(scene);
    return root;
}

QString SchematicFileIO::convertToFluxScript(QGraphicsScene* scene, NetManager* netManager) {
    if (!scene) return "";

    QString code = "# FluxScript generated by viospice\n";
    code += QString("# Created: %1\n\n").arg(QDateTime::currentDateTime().toString());

    QMap<SchematicItem*, QString> itemVars;
    int compCount = 0;

    // 1. Export Components
    code += "# Components\n";
    for (QGraphicsItem* item : scene->items()) {
        if (auto* schItem = dynamic_cast<SchematicItem*>(item)) {
            // Skip wires and other non-symbolic items
            if (schItem->itemType() == SchematicItem::WireType || 
                schItem->itemType() == SchematicItem::JunctionType) continue;

            QString varName = schItem->reference();
            if (varName.isEmpty()) varName = QString("U%1").arg(++compCount);
            
            // Clean up variable name
            varName.replace("-", "_").replace(" ", "_");
            itemVars[schItem] = varName;

            auto escapeFs = [](QString s) {
                s.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n").replace('\r', "\\r");
                return s;
            };
            code += QString("%1 = component(\"%2\", \"%3\")\n")
                    .arg(varName, escapeFs(schItem->itemTypeName()), escapeFs(schItem->value()));
        }
    }
    code += "\n";

    // 2. Export Nets
    if (netManager) {
        code += "# Connectivity\n";
        for (const QString& netName : netManager->netNames()) {
            if (netName.startsWith("AutoNet")) continue; // Skip internal nets if simple

            QList<NetConnection> connections = netManager->getConnections(netName);
            if (connections.isEmpty()) continue;

            QStringList pinRefs;
            for (const auto& conn : connections) {
                if (itemVars.contains(conn.item)) {
                    QString varName = itemVars[conn.item];
                    
                    // Determine pin index (p1, p2, ...)
                    int pinIndex = -1;
                    QList<QPointF> points = conn.item->connectionPoints();
                    for (int i = 0; i < points.size(); ++i) {
                        // Compare local points (connectionPoint is usually local to item in newer impl, 
                        // but let's check NetManager's storage)
                        // Note: NetManager store's point is usually the scenePos.
                        QPointF scenePt = conn.item->mapToScene(points[i]);
                        QLineF dist(scenePt, conn.connectionPoint);
                        if (dist.length() < 5.0) {
                            pinIndex = i + 1;
                            break;
                        }
                    }

                    if (pinIndex != -1) {
                        pinRefs.append(QString("%1.p%2").arg(varName).arg(pinIndex));
                    }
                }
            }

            if (!pinRefs.isEmpty()) {
                code += QString("net %1 { %2 }\n").arg(netName, pinRefs.join(", "));
            }
        }
    }

    return code;
}
