/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "model_library_manager.h"
#include "../core/sim_model_parser.h"
#include "config_manager.h"
#include <QDir>
#include <QFile>
#include <QTextStream>
#include <QDirIterator>
#include <QDebug>
#include <QHash>
#include <QVector>
#include <QRegularExpression>
#include <QCoreApplication>

namespace {
QString decodeSpiceTextInLibrary(const QByteArray& raw) {
    if (raw.isEmpty()) return QString();

    auto decodeUtf16Le = [](const QByteArray& bytes, int start) {
        QVector<char16_t> u16;
        u16.reserve((bytes.size() - start) / 2);
        for (int i = start; i + 1 < bytes.size(); i += 2) {
            const char16_t ch = static_cast<char16_t>(static_cast<unsigned char>(bytes[i])) |
                                (static_cast<char16_t>(static_cast<unsigned char>(bytes[i + 1])) << 8);
            u16.push_back(ch);
        }
        return QString::fromUtf16(u16.constData(), u16.size());
    };

    auto decodeUtf16Be = [](const QByteArray& bytes, int start) {
        QVector<char16_t> u16;
        u16.reserve((bytes.size() - start) / 2);
        for (int i = start; i + 1 < bytes.size(); i += 2) {
            const char16_t ch = (static_cast<char16_t>(static_cast<unsigned char>(bytes[i])) << 8) |
                                 static_cast<char16_t>(static_cast<unsigned char>(bytes[i + 1]));
            u16.push_back(ch);
        }
        return QString::fromUtf16(u16.constData(), u16.size());
    };

    if (raw.size() >= 2) {
        const unsigned char b0 = static_cast<unsigned char>(raw[0]);
        const unsigned char b1 = static_cast<unsigned char>(raw[1]);
        if (b0 == 0xFF && b1 == 0xFE) return decodeUtf16Le(raw, 2);
        if (b0 == 0xFE && b1 == 0xFF) return decodeUtf16Be(raw, 2);
    }

    int oddZeros = 0;
    int evenZeros = 0;
    const int n = raw.size();
    for (int i = 0; i < n; ++i) {
        if (raw[i] == '\0') {
            if (i % 2 == 0) ++evenZeros;
            else ++oddZeros;
        }
    }
    if (oddZeros > n / 8) return decodeUtf16Le(raw, 0);
    if (evenZeros > n / 8) return decodeUtf16Be(raw, 0);

    return QString::fromUtf8(raw);
}

QString typeToString(SimComponentType type) {
    switch (type) {
        case SimComponentType::Diode: return "Diode";
        case SimComponentType::BJT_NPN: return "NPN";
        case SimComponentType::BJT_PNP: return "PNP";
        case SimComponentType::MOSFET_NMOS: return "NMOS";
        case SimComponentType::MOSFET_PMOS: return "PMOS";
        case SimComponentType::JFET_NJF: return "NJF";
        case SimComponentType::JFET_PJF: return "PJF";
        case SimComponentType::SubcircuitInstance: return "Subcircuit";
        default: return "Model";
    }
}

bool isKicadModelPath(const QString& p) {
    const QString n = QDir::cleanPath(QDir::fromNativeSeparators(p)).toLower();
    return n.contains("/kicad/") || n.endsWith("/kicad");
}
}

ModelLibraryManager& ModelLibraryManager::instance() {
    static ModelLibraryManager instance;
    return instance;
}

ModelLibraryManager::ModelLibraryManager() {
    reload();
}

ModelLibraryManager::~ModelLibraryManager() {}

void ModelLibraryManager::reload() {
    QWriteLocker locker(&m_lock);
    m_modelIndex.clear();
    m_masterNetlist = SimNetlist();
    m_loadedFiles.clear();
    locker.unlock();
    
    QStringList paths = ConfigManager::instance().modelPaths();
    bool skipKicad = ConfigManager::instance().kicadDisabled();
    
    for (const QString& path : paths) {
        if (skipKicad && path.contains("kicad", Qt::CaseInsensitive)) continue;
        if (isKicadModelPath(path)) continue;
        
        if (QFileInfo(path).isDir()) {
            scanDirectory(path);
        } else if (QFileInfo(path).isFile()) {
            loadLibraryFile(path);
        }
    }
    
    Q_EMIT libraryReloaded();
}

void ModelLibraryManager::scanDirectory(const QString& path) {
    scanDirectoryAsync(path);
}

void ModelLibraryManager::scanDirectoryAsync(const QString& path) {
    if (isKicadModelPath(path)) return;

    QStringList filters;
    filters << "*.lib" << "*.mod" << "*.sub" << "*.sp" << "*.inc" << "*.cmp" << "*.jft" << "*.bjt" << "*.mos";
    
    bool skipKicad = ConfigManager::instance().kicadDisabled();
    
    // Collect files first (fast)
    QStringList files;
    QDirIterator it(path, filters, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QString f = it.next();
        if (skipKicad && f.contains("kicad", Qt::CaseInsensitive)) continue;
        if (isKicadModelPath(f)) continue;
        files.append(f);
    }
    
    int total = files.size();
    int current = 0;
    
    // Index files, yielding to event loop periodically
    for (const QString& f : files) {
        current++;
        if (current % 5 == 0 || current == total) {
            QCoreApplication::processEvents();
            Q_EMIT progressUpdated(QString("Indexing SPICE Model: %1 (%2/%3)").arg(QFileInfo(f).fileName()).arg(current).arg(total), current, total);
        }
        indexLibraryFile(f);
    }

}

QVector<SpiceModelInfo> ModelLibraryManager::allModels() const {
    QReadLocker locker(&m_lock);
    return m_modelIndex;
}

QVector<SpiceModelInfo> ModelLibraryManager::search(const QString& query) const {
    QReadLocker locker(&m_lock);
    if (query.isEmpty()) return m_modelIndex;
    
    QVector<SpiceModelInfo> results;
    for (const auto& info : m_modelIndex) {
        if (info.name.contains(query, Qt::CaseInsensitive) || 
            info.type.contains(query, Qt::CaseInsensitive) ||
            info.modelLevel.contains(query, Qt::CaseInsensitive)) {
            results.append(info);
        }
    }
    return results;
}

const SimModel* ModelLibraryManager::findModel(const QString& name) const {
    {
        QReadLocker locker(&m_lock);
        const SimModel* m = m_masterNetlist.findModel(name.toStdString());
        if (m) return m;
    }

    // Not found in memory, try to load from indexed library
    QString libPath = findLibraryPath(name);
    if (!libPath.isEmpty()) {
        const_cast<ModelLibraryManager*>(this)->loadLibraryFile(libPath);
        QReadLocker locker(&m_lock);
        return m_masterNetlist.findModel(name.toStdString());
    }
    return nullptr;
}

const SimSubcircuit* ModelLibraryManager::findSubcircuit(const QString& name) const {
    {
        QReadLocker locker(&m_lock);
        const SimSubcircuit* s = m_masterNetlist.findSubcircuit(name.toStdString());
        if (s) return s;
    }

    // Not found in memory, try to load from indexed library
    QString libPath = findLibraryPath(name);
    if (!libPath.isEmpty()) {
        const_cast<ModelLibraryManager*>(this)->loadLibraryFile(libPath);
        QReadLocker locker(&m_lock);
        return m_masterNetlist.findSubcircuit(name.toStdString());
    }
    return nullptr;
}

const SimSubcircuit* ModelLibraryManager::findSubcircuitInFile(const QString& filePath, const QString& name) const {
    static QHash<QString, std::shared_ptr<SimNetlist>> parseCache;
    static QReadWriteLock cacheLock;

    std::shared_ptr<SimNetlist> parsed;
    {
        QReadLocker rl(&cacheLock);
        auto it = parseCache.constFind(filePath);
        if (it != parseCache.constEnd()) {
            parsed = it.value();
        }
    }

    if (!parsed) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return nullptr;
        const QString content = decodeSpiceTextInLibrary(file.readAll());
        file.close();

        const QString trimmed = content.trimmed();
        if (trimmed.startsWith("CSI SCH LIB", Qt::CaseInsensitive) ||
            trimmed.startsWith("V2.0", Qt::CaseInsensitive) ||
            trimmed.startsWith("[")) {
            return nullptr;
        }

        auto tmp = std::make_shared<SimNetlist>();
        SimModelParseOptions options;
        options.sourceName = filePath.toStdString();
        std::vector<SimParseDiagnostic> diagnostics;
        if (!SimModelParser::parseLibrary(*tmp, content.toStdString(), options, &diagnostics)) {
            return nullptr;
        }
        {
            QWriteLocker wl(&cacheLock);
            auto it = parseCache.constFind(filePath);
            if (it == parseCache.constEnd()) {
                parseCache.insert(filePath, tmp);
                parsed = tmp;
            } else {
                parsed = it.value();
            }
        }
    }

    return parsed ? parsed->findSubcircuit(name.toStdString()) : nullptr;
}

QString ModelLibraryManager::findLibraryPath(const QString& name) const {
    QReadLocker locker(&m_lock);
    for (const auto& info : m_modelIndex) {
        if (info.name.compare(name, Qt::CaseInsensitive) == 0) {
            return info.libraryPath;
        }
    }
    return QString();
}

void ModelLibraryManager::indexLibraryFile(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return;
    const QByteArray content = file.readAll();
    file.close();

    if (content.isEmpty()) return;

    static const QRegularExpression whitespaceRe("\\s+");
    static const QRegularExpression levelRe("LEVEL\\s*=\\s*(\\d+)", QRegularExpression::CaseInsensitiveOption);

    QVector<SpiceModelInfo> localModels;
    QSet<QString> localSeen;

    const char* ptr = content.constData();
    const char* end = ptr + content.size();

    while (ptr < end) {
        while (ptr < end && (*ptr == ' ' || *ptr == '\t' || *ptr == '\r' || *ptr == '\n')) {
            ptr++;
        }
        if (ptr >= end) break;

        const char* lineStart = ptr;
        while (ptr < end && *ptr != '\n' && *ptr != '\r') {
            ptr++;
        }
        const char* lineEnd = ptr;

        int len = static_cast<int>(lineEnd - lineStart);
        if (len >= 6 && lineStart[0] == '.') {
            if (len >= 7 && (lineStart[1] == 'm' || lineStart[1] == 'M') &&
                (lineStart[2] == 'o' || lineStart[2] == 'O') &&
                (lineStart[3] == 'd' || lineStart[3] == 'D') &&
                (lineStart[4] == 'e' || lineStart[4] == 'E') &&
                (lineStart[5] == 'l' || lineStart[5] == 'L') &&
                (lineStart[6] == ' ' || lineStart[6] == '\t')) {
                
                QString line = QString::fromUtf8(lineStart, len).trimmed();
                QStringList parts = line.split(whitespaceRe, Qt::SkipEmptyParts);
                if (parts.size() >= 3) {
                    QString name = parts[1];
                    QString nameLower = name.toLower();
                    if (!localSeen.contains(nameLower)) {
                        localSeen.insert(nameLower);

                        QString type = parts[2];
                        if (type.contains('(')) type = type.section('(', 0, 0);
                        
                        QString modelLevel;
                        QString typeUpper = type.toUpper();
                        if (typeUpper == "BSIM4" || typeUpper == "BSIM3" ||
                            typeUpper == "BSIMSOI" || typeUpper == "BSIM3SOI" ||
                            typeUpper == "HISIM2" || typeUpper == "HISIM_HV" ||
                            typeUpper == "VDMOS" || typeUpper == "SOI3") {
                            modelLevel = typeUpper;
                        } else {
                            auto levelMatch = levelRe.match(line);
                            if (levelMatch.hasMatch()) {
                                int lv = levelMatch.captured(1).toInt();
                                switch (lv) {
                                    case 1: modelLevel = "MOS1"; break;
                                    case 2: modelLevel = "MOS2"; break;
                                    case 3: modelLevel = "MOS3"; break;
                                    case 4: modelLevel = "BSIM1"; break;
                                    case 5: modelLevel = "BSIM2"; break;
                                    case 6: modelLevel = "MOS6"; break;
                                    case 8: modelLevel = "BSIM3"; break;
                                    case 9: modelLevel = "MOS9"; break;
                                    case 10: modelLevel = "BSIM3SOI"; break;
                                    case 14: modelLevel = "BSIM4"; break;
                                    case 20: modelLevel = "BSIMSOI"; break;
                                    case 53: modelLevel = "HISIM2"; break;
                                    case 55: modelLevel = "HISIM_HV"; break;
                                    case 56: modelLevel = "HISIM_HV"; break;
                                    default: break;
                                }
                            }
                        }
                        
                        SpiceModelInfo info;
                        info.name = name;
                        info.type = typeUpper;
                        info.modelLevel = modelLevel;
                        info.libraryPath = path;
                        localModels.append(info);
                    }
                }
            } else if (len >= 8 && (lineStart[1] == 's' || lineStart[1] == 'S') &&
                       (lineStart[2] == 'u' || lineStart[2] == 'U') &&
                       (lineStart[3] == 'b' || lineStart[3] == 'B') &&
                       (lineStart[4] == 'c' || lineStart[4] == 'C') &&
                       (lineStart[5] == 'k' || lineStart[5] == 'K') &&
                       (lineStart[6] == 't' || lineStart[6] == 'T') &&
                       (lineStart[7] == ' ' || lineStart[7] == '\t')) {
                QString line = QString::fromUtf8(lineStart, len).trimmed();
                QStringList parts = line.split(whitespaceRe, Qt::SkipEmptyParts);
                if (parts.size() >= 2) {
                    QString name = parts[1];
                    QString nameLower = name.toLower();
                    if (!localSeen.contains(nameLower)) {
                        localSeen.insert(nameLower);
                        SpiceModelInfo info;
                        info.name = name;
                        info.type = "Subcircuit";
                        info.libraryPath = path;
                        localModels.append(info);
                    }
                }
            }
        }
    }

    if (!localModels.isEmpty()) {
        QWriteLocker locker(&m_lock);
        m_modelIndex.append(localModels);
    }
}

void ModelLibraryManager::loadLibraryFile(const QString& path) {
    if (isKicadModelPath(path)) return;

    {
        QReadLocker locker(&m_lock);
        if (m_loadedFiles.contains(path)) return;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Failed to open library file:" << path;
        return;
    }
    
    const QString content = decodeSpiceTextInLibrary(file.readAll());
    file.close();

    // Quick sniff for non-SPICE formats
    const QString trimmed = content.trimmed();
    if (trimmed.startsWith("CSI SCH LIB", Qt::CaseInsensitive) || 
        trimmed.startsWith("V2.0", Qt::CaseInsensitive) ||
        trimmed.startsWith("[")) {
        return; // Skip non-SPICE schematic libraries
    }
    
    SimModelParseOptions options;
    options.sourceName = path.toStdString();
    
    // Use a temporary netlist to see what's in THIS file
    SimNetlist tempNetlist;
    std::vector<SimParseDiagnostic> diagnostics;
    
    if (SimModelParser::parseLibrary(tempNetlist, content.toStdString(), options, &diagnostics)) {
        QWriteLocker locker(&m_lock);
        m_loadedFiles.insert(path);
        
        // Add models to master netlist
        for (const auto& [name, model] : tempNetlist.models()) {
            m_masterNetlist.addModel(model);

            // Update model index with modelLevel from parsed SimModel
            bool found = false;
            for (auto& info : m_modelIndex) {
                if (info.name.compare(QString::fromStdString(name), Qt::CaseInsensitive) == 0) {
                    if (!model.modelLevel.empty()) {
                        info.modelLevel = QString::fromStdString(model.modelLevel);
                    }
                    QStringList paramList;
                    for (const auto& [k, v] : model.params) {
                        paramList.append(QString("%1=%2").arg(QString::fromStdString(k), QString::number(v, 'g', 12)));
                    }
                    info.params = paramList;
                    found = true;
                    break;
                }
            }

            // If not already in the index (loaded via file path, not directory scan), create entry
            if (!found) {
                // Only index MOSFET-related models for the MOS picker/completer
                bool isMosRelated = false;
                QString typeForIndex;
                if (!model.modelLevel.empty()) {
                    const QString ml = QString::fromStdString(model.modelLevel).toUpper();
                    typeForIndex = ml;
                    isMosRelated = (ml == "NMOS" || ml == "PMOS" || ml == "VDMOS" ||
                                    ml == "NMF" || ml == "PMF" || ml == "BSIM4" ||
                                    ml == "BSIM3" || ml == "BSIMSOI" || ml == "BSIM3SOI" ||
                                    ml == "HISIM2" || ml == "HISIM_HV" ||
                                    ml == "MOS1" || ml == "MOS2" || ml == "MOS3" ||
                                    ml == "MOS6" || ml == "MOS9" || ml == "BSIM1" ||
                                    ml == "BSIM2" || ml == "SOI3");
                } else {
                    typeForIndex = (model.type == SimComponentType::MOSFET_NMOS) ? "NMOS" :
                                   (model.type == SimComponentType::MOSFET_PMOS) ? "PMOS" : QString();
                    isMosRelated = (model.type == SimComponentType::MOSFET_NMOS ||
                                    model.type == SimComponentType::MOSFET_PMOS);
                }
                if (isMosRelated) {
                    SpiceModelInfo info;
                    info.name = QString::fromStdString(name);
                    info.type = typeForIndex;
                    info.modelLevel = QString::fromStdString(model.modelLevel);
                    info.libraryPath = path;
                    m_modelIndex.append(info);
                }
            }
        }
        
        // Add subcircuits to master netlist
        for (const auto& [name, sub] : tempNetlist.subcircuits()) {
            m_masterNetlist.addSubcircuit(sub);
        }
    }
}
