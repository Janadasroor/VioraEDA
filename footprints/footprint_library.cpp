/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "footprint_library.h"
#include "../core/project/library_index.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QDebug>
#include <QStandardPaths>
#include <QPainterPath>
#include <QRegularExpression>
#include <QCoreApplication>
#include <QEventLoop>


using Flux::Model::FootprintDefinition;

namespace {
QString buildFootprintTags(const FootprintDefinition& def) {
    QStringList tags;
    tags << def.name() << def.category() << def.description() << def.classification();
    tags << def.keywords();
    for (QString& tag : tags) tag = tag.trimmed();
    tags.removeAll(QString());
    tags.removeDuplicates();
    return tags.join(" ");
}

void indexLibraryFootprints(FootprintLibrary* lib) {
    if (!lib) return;
    if (LibraryIndex::instance().hasLibrary(lib->name(), "Footprint")) {
        return;
    }
    LibraryIndex::instance().beginTransaction();
    for (const QString& name : lib->getFootprintNames()) {
        const FootprintDefinition def = lib->getFootprint(name);
        LibraryIndex::instance().addFootprint(name, lib->name(), def.category(), buildFootprintTags(def));
    }
    LibraryIndex::instance().commitTransaction();
}
} // namespace

// ================= FootprintLibrary =================

FootprintLibrary::FootprintLibrary(const QString& name, const QString& path, bool builtIn)
    : m_name(name), m_path(path), m_builtIn(builtIn), m_loaded(false) {
}

bool FootprintLibrary::isSafeFootprintName(const QString& name) {
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) {
        return false;
    }
    if (name.contains(QChar('\0')) || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\')) || name.contains(QStringLiteral(".."))) {
        return false;
    }
    return true;
}

QString FootprintLibrary::safeFootprintFilePath(const QString& name) const {
    if (!isSafeFootprintName(name) || m_path.isEmpty()) {
        return QString();
    }
    const QString baseDir = QDir::cleanPath(QFileInfo(m_path).absoluteFilePath());
    const QString target = QDir::cleanPath(QDir(baseDir).filePath(name + QStringLiteral(".json")));
    if (!target.startsWith(baseDir + QLatin1Char('/'))) {
        return QString();
    }
    return target;
}

void FootprintLibrary::ensureLoaded() const {
    {
        QReadLocker locker(&m_lock);
        if (m_loaded) return;
    }
    const_cast<FootprintLibrary*>(this)->load();
}

void FootprintLibrary::load() {
    QWriteLocker locker(&m_lock);
    loadLocked();
}

void FootprintLibrary::loadLocked() {
    if (m_loaded) return;
    if (m_path.endsWith(".fplib", Qt::CaseInsensitive)) {
        // Load from a single library file
        QFile file(m_path);
        if (file.open(QIODevice::ReadOnly)) {
            QJsonParseError err;
            QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
            if (err.error != QJsonParseError::NoError) {
                qWarning() << "FootprintLibrary: failed to parse" << m_path << ":" << err.errorString();
            } else if (!doc.isNull() && doc.isObject()) {
                QJsonObject root = doc.object();
                QJsonArray fpArray = root["footprints"].toArray();
                for (const QJsonValue& val : fpArray) {
                    FootprintDefinition def = FootprintDefinition::fromJson(val.toObject());
                    if (def.isValid()) {
                        m_footprints[def.name()] = def;
                    }
                }
            }
            file.close();
        }
        m_loaded = true;
        return;
    }

    QDir dir(m_path);
    if (!dir.exists()) {
        dir.mkpath(".");
    }

    QStringList filters;
    filters << "*.json";
    dir.setNameFilters(filters);

    QFileInfoList files = dir.entryInfoList();
    for (const QFileInfo& fileInfo : files) {
        QFile file(fileInfo.absoluteFilePath());
        if (file.open(QIODevice::ReadOnly)) {
            QJsonParseError err;
            QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
            if (err.error != QJsonParseError::NoError) {
                qWarning() << "FootprintLibrary: failed to parse" << fileInfo.absoluteFilePath() << ":" << err.errorString();
            } else if (!doc.isNull() && doc.isObject()) {
                FootprintDefinition def = FootprintDefinition::fromJson(doc.object());
                if (def.isValid()) {
                    m_footprints[def.name()] = def;
                }
            }
            file.close();
        }
    }
    m_loaded = true;
}

bool FootprintLibrary::hasFootprint(const QString& name) const {
    {
        QReadLocker locker(&m_lock);
        if (m_loaded) {
            return m_footprints.contains(name);
        }
    }
    if (!m_path.endsWith(".fplib", Qt::CaseInsensitive)) {
        const QString fpPath = safeFootprintFilePath(name);
        if (fpPath.isEmpty()) return false;
        return QFile::exists(fpPath);
    }
    ensureLoaded();
    QReadLocker locker(&m_lock);
    return m_footprints.contains(name);
}

FootprintDefinition FootprintLibrary::getFootprint(const QString& name) const {
    bool loaded = false;
    {
        QReadLocker locker(&m_lock);
        loaded = m_loaded;
        if (loaded) {
            return m_footprints.value(name);
        }
    }
    if (!loaded && !m_path.endsWith(".fplib", Qt::CaseInsensitive)) {
        const QString fpPath = safeFootprintFilePath(name);
        if (!fpPath.isEmpty()) {
            QFile file(fpPath);
            if (file.open(QIODevice::ReadOnly)) {
                QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
                if (!doc.isNull() && doc.isObject()) {
                    FootprintDefinition def = FootprintDefinition::fromJson(doc.object());
                    if (def.isValid()) {
                        return def;
                    }
                }
            }
        }
    }
    ensureLoaded();
    QReadLocker locker(&m_lock);
    return m_footprints.value(name);
}

QStringList FootprintLibrary::getFootprintNames() const {
    {
        QReadLocker locker(&m_lock);
        if (m_loaded) {
            return m_footprints.keys();
        }
    }
    if (!m_path.endsWith(".fplib", Qt::CaseInsensitive)) {
        QDir dir(m_path);
        QStringList names = dir.entryList(QStringList() << "*.json", QDir::Files);
        for (QString& n : names) {
            if (n.endsWith(".json", Qt::CaseInsensitive)) {
                n.chop(5);
            }
        }
        return names;
    }
    ensureLoaded();
    QReadLocker locker(&m_lock);
    return m_footprints.keys();
}

void FootprintLibrary::addFootprint(const FootprintDefinition& footprint) {
    QWriteLocker locker(&m_lock);
    loadLocked();
    if (footprint.isValid() && !footprint.name().isEmpty()) {
        m_footprints[footprint.name()] = footprint;
    }
}

bool FootprintLibrary::saveFootprint(const FootprintDefinition& footprint) {
    if (m_builtIn || m_path.endsWith(".fplib", Qt::CaseInsensitive)) return false;
    if (!footprint.isValid() || !isSafeFootprintName(footprint.name())) return false;
    QWriteLocker locker(&m_lock);
    loadLocked();

    const QString filename = safeFootprintFilePath(footprint.name());
    if (filename.isEmpty()) return false;

    // Ensure directory exists
    QDir dir(m_path);
    if (!dir.exists() && !dir.mkpath(".")) return false;

    // Atomic write via QSaveFile
    QSaveFile file(filename);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QJsonDocument doc(footprint.toJson());
    const QByteArray payload = doc.toJson();
    if (file.write(payload) != payload.size() || !file.commit()) {
        file.cancelWriting();
        return false;
    }

    // Mutate in-memory map only after commit succeeds
    m_footprints[footprint.name()] = footprint;
    const QString libName = m_name;
    locker.unlock();

    LibraryIndex::instance().addFootprint(
        footprint.name(), libName, footprint.category(), buildFootprintTags(footprint));
    return true;
}

// ================= FootprintLibraryManager =================

FootprintLibraryManager& FootprintLibraryManager::instance() {
    static FootprintLibraryManager instance;
    return instance;
}

FootprintLibraryManager::FootprintLibraryManager(QObject* parent) : QObject(parent) {
    initialize();
}

FootprintLibraryManager::~FootprintLibraryManager() {
    qDeleteAll(m_libraries);
}

void FootprintLibraryManager::initialize() {
    {
        QWriteLocker locker(&m_lock);
        if (m_initialized) return;
        m_initialized = true;
    }

    LibraryIndex::instance().initialize();
    
    // 1. Load Built-in from Resources
    {
        QWriteLocker locker(&m_lock);
        FootprintLibrary* builtin = new FootprintLibrary("Built-in Standard", ":/library/builtin.fplib", true);
        m_libraries.append(builtin);
    }
    
    // 2. Ensure root directory exists for user libs
    QString baseDir = QDir::homePath() + "/ViospiceLib/footprints";
    QDir().mkpath(baseDir);

    // Seed a richer default library set in user space on first run.
    createDefaultBuiltInLibrary();

    // 3. Scan for footprint libraries in user footprint root (including nested folders)
    QDir userDir(baseDir);
    const QFileInfoList subdirs = userDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& dirInfo : subdirs) {
        addLibrary(dirInfo.absoluteFilePath());
    }

    // 4. Scan for standalone .fplib libraries dropped into user footprint root.
    const QFileInfoList fplibFiles = userDir.entryInfoList(QStringList() << "*.fplib", QDir::Files);
    for (const QFileInfo& fileInfo : fplibFiles) {
        addLibrary(fileInfo.absoluteFilePath());
    }
}

void FootprintLibraryManager::loadBuiltInLibrary() {
    // Logic moved to initialize()
}

void FootprintLibraryManager::createDefaultBuiltInLibrary() {
    QString baseDir = QDir::homePath() + "/ViospiceLib/footprints";
    QDir dir(baseDir);
    if (dir.exists() && !dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) {
        return; // Already seeded on disk
    }
    QMap<QString, FootprintLibrary*> catLibs;

    auto addFootprintToCat = [&](const FootprintDefinition& fpt) {
        QString cat = fpt.category();
        if (cat.isEmpty()) cat = "Uncategorized";
        if (!catLibs.contains(cat)) {
            QString libDir = baseDir + "/" + cat;
            QDir().mkpath(libDir);
            catLibs[cat] = new FootprintLibrary(cat, libDir);
        }
        catLibs[cat]->saveFootprint(fpt);
    };

    auto addSMDResCap = [&](const QString& name, qreal w, qreal h, qreal padW, qreal padH) {
        FootprintDefinition def(name);
        def.setCategory("Passives");
        qreal x = (w / 2.0) - (padW / 2.0);
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-x, 0), "1", "Rect", QSizeF(padW, padH)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(x, 0), "2", "Rect", QSizeF(padW, padH)));

        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-w/2 - 0.1, -h/2 - 0.1, w + 0.2, h + 0.2));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);

        qreal silkY = h / 2.0 + 0.2;
        qreal silkX = w / 2.0 + 0.2;
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-silkX, -silkY), QPointF(silkX, -silkY)));
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-silkX, silkY), QPointF(silkX, silkY)));
        addFootprintToCat(def);
    };

    // === Through-Hole Passives ===
    auto addTHResistor = [&](const QString& name, qreal pitch, qreal bodyL, qreal bodyD) {
        FootprintDefinition def(name);
        def.setCategory("Passives");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-pitch/2, 0), "1", "Round", QSizeF(1.6, 1.6)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(pitch/2, 0), "2", "Round", QSizeF(1.6, 1.6)));
        def.primitives()[0].data["drill_size"] = 0.8;
        def.primitives()[1].data["drill_size"] = 0.8;
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-bodyL/2, -bodyD/2, bodyL, bodyD));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);
        addFootprintToCat(def);
    };
    addTHResistor("Resistor_THT_P7.62mm_Horizontal", 7.62, 6.3, 2.5);
    addTHResistor("Resistor_THT_P10.16mm_Horizontal", 10.16, 6.3, 2.5);

    auto addTHCapRadial = [&](const QString& name, qreal pitch, qreal bodyD) {
        FootprintDefinition def(name);
        def.setCategory("Passives");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-pitch/2, 0), "1", "Round", QSizeF(1.6, 1.6)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(pitch/2, 0), "2", "Round", QSizeF(1.6, 1.6)));
        def.primitives()[0].data["drill_size"] = 0.8;
        def.primitives()[1].data["drill_size"] = 0.8;
        FootprintPrimitive fabCircle = FootprintPrimitive::createCircle(QPointF(0, 0), bodyD/2);
        fabCircle.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabCircle);
        addFootprintToCat(def);
    };
    addTHCapRadial("C_Radial_D5.0mm_P2.00mm", 2.0, 5.0);
    addTHCapRadial("C_Radial_D6.3mm_P2.50mm", 2.5, 6.3);
    addTHCapRadial("C_Radial_D8.0mm_P3.50mm", 3.5, 8.0);

    auto addTHDiode = [&](const QString& name, qreal pitch, qreal bodyL, qreal bodyD) {
        FootprintDefinition def(name);
        def.setCategory("Passives");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-pitch/2, 0), "1", "Round", QSizeF(1.8, 1.8)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(pitch/2, 0), "2", "Round", QSizeF(1.8, 1.8)));
        def.primitives()[0].data["drill_size"] = 0.9;
        def.primitives()[1].data["drill_size"] = 0.9;
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-bodyL/2, -bodyD/2, bodyL, bodyD));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);
        addFootprintToCat(def);
    };
    addTHDiode("D_THT_P7.62mm_Horizontal", 7.62, 3.2, 2.0); 
    addTHDiode("D_THT_P10.16mm_Horizontal", 10.16, 5.0, 3.3);

    // === Crystals ===
    auto addTHCrystal = [&](const QString& name, qreal pitch, qreal bodyW, qreal bodyH) {
        FootprintDefinition def(name);
        def.setCategory("Crystals");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-pitch/2, 0), "1", "Round", QSizeF(1.2, 1.2)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(pitch/2, 0), "2", "Round", QSizeF(1.2, 1.2)));
        def.primitives()[0].data["drill_size"] = 0.6;
        def.primitives()[1].data["drill_size"] = 0.6;
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-bodyW/2, -bodyH/2, bodyW, bodyH));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);
        addFootprintToCat(def);
    };
    addTHCrystal("Crystal_HC49-U_Vertical", 4.88, 10.5, 4.5);

    // === Connectors / Headers ===
    auto addHeader = [&](int pins) {
        FootprintDefinition def(QString("Header_1x%1_P2.54mm").arg(pins));
        def.setCategory("Connectors");
        qreal startX = -((pins - 1) * 2.54) / 2.0;
        for (int i = 0; i < pins; ++i) {
            def.addPrimitive(FootprintPrimitive::createPad(QPointF(startX + i*2.54, 0), QString::number(i+1), 
                             (i == 0 ? "Rect" : "Round"), QSizeF(1.7, 1.7)));
            def.primitives().last().data["drill_size"] = 1.0;
        }
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(startX - 1.27, -1.27, pins * 2.54, 2.54));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);

        qreal edgeY = 1.4;
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(startX - 1.27, -edgeY), QPointF(startX + (pins-1)*2.54 + 1.27, -edgeY)));
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(startX - 1.27, edgeY), QPointF(startX + (pins-1)*2.54 + 1.27, edgeY)));
        addFootprintToCat(def);
    };
    for (int p : {2, 3, 4, 6, 8, 10}) addHeader(p);

    // === Potentiometers ===
    auto addPot = [&]() {
        FootprintDefinition def("Potentiometer_Bourns_3296W_Vertical");
        def.setCategory("Passives");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-2.54, 0), "1", "Round", QSizeF(1.5, 1.5)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "2", "Round", QSizeF(1.5, 1.5)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(2.54, 0), "3", "Round", QSizeF(1.5, 1.5)));
        for(int i=0; i<3; i++) def.primitives()[i].data["drill_size"] = 0.7;
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-4.8, -2.4, 9.6, 4.8));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);
        addFootprintToCat(def);
    };
    addPot();

    // === SMD Passives ===
    // Pads must not overlap: padW must be < body width
    addSMDResCap("R_0402", 1.0, 0.5, 0.4, 0.5);
    addSMDResCap("R_0603", 1.6, 0.8, 0.6, 0.7);
    addSMDResCap("R_0805", 2.0, 1.25, 0.8, 1.0);
    addSMDResCap("R_1206", 3.2, 1.6, 1.0, 1.5);

    addSMDResCap("C_0402", 1.0, 0.5, 0.4, 0.5);
    addSMDResCap("C_0603", 1.6, 0.8, 0.6, 0.7);
    addSMDResCap("C_0805", 2.0, 1.25, 0.8, 1.0);
    addSMDResCap("C_1206", 3.2, 1.6, 1.0, 1.5);

    // === LEDs ===
    auto addSMDLED = [&](const QString& name, qreal w, qreal h, qreal padW, qreal padH) {
        FootprintDefinition def(name);
        def.setCategory("LEDs");
        qreal x = (w / 2.0) - (padW / 2.0);
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-x, 0), "K", "Rect", QSizeF(padW, padH)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(x, 0), "A", "Rect", QSizeF(padW, padH)));
        
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-w/2 - 0.1, -h/2 - 0.1, w + 0.2, h + 0.2));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);

        qreal silkY = h / 2.0 + 0.2;
        qreal silkX = w / 2.0 + 0.2;
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-silkX, -silkY), QPointF(silkX, -silkY)));
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-silkX, silkY), QPointF(silkX, silkY)));
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-silkX, -silkY), QPointF(-silkX, silkY)));
        addFootprintToCat(def);
    };
    addSMDLED("LED_0402", 1.0, 0.5, 0.4, 0.5);
    addSMDLED("LED_0603", 1.6, 0.8, 0.6, 0.7);
    addSMDLED("LED_0805", 2.0, 1.25, 0.8, 1.0);
    addSMDLED("LED_1206", 3.2, 1.6, 1.0, 1.5);

    // === Connectors ===
    // USB Type-C (simplified 16-pin SMD)
    FootprintDefinition usbC("USB_C");
    usbC.setCategory("Connectors");
    // Main signal pins (simplified)
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, -3.1), "GND", "Rect", QSizeF(1.0, 0.6)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, -2.1), "TX1+", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, -1.5), "TX1-", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, -0.5), "CC1", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, 0.5), "D+", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, 1.5), "D-", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, 2.1), "SBU1", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.25, 3.1), "VBUS", "Rect", QSizeF(1.0, 0.6)));
    // Right side pins
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, -3.1), "GND", "Rect", QSizeF(1.0, 0.6)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, -2.1), "RX2+", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, -1.5), "RX2-", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, -0.5), "CC2", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, 0.5), "D+", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, 1.5), "D-", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, 2.1), "SBU2", "Rect", QSizeF(0.6, 0.4)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(3.25, 3.1), "VBUS", "Rect", QSizeF(1.0, 0.6)));
    // Shield pads
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-4.0, -3.5), "SH", "Round", QSizeF(1.0, 1.0)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(4.0, -3.5), "SH", "Round", QSizeF(1.0, 1.0)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(-4.0, 3.5), "SH", "Round", QSizeF(1.0, 1.0)));
    usbC.addPrimitive(FootprintPrimitive::createPad(QPointF(4.0, 3.5), "SH", "Round", QSizeF(1.0, 1.0)));
    // Body outline
    usbC.addPrimitive(FootprintPrimitive::createRect(QRectF(-4.5, -4.0, 9.0, 8.0)));
    addFootprintToCat(usbC);

    // USB Type-A (4-pin through-hole)
    FootprintDefinition usbA("USB_A");
    usbA.setCategory("Connectors");
    usbA.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.5, 0), "VBUS", "Rect", QSizeF(2.0, 1.5)));
    usbA.addPrimitive(FootprintPrimitive::createPad(QPointF(-1.2, 0), "D-", "Rect", QSizeF(1.5, 1.5)));
    usbA.addPrimitive(FootprintPrimitive::createPad(QPointF(1.2, 0), "D+", "Rect", QSizeF(1.5, 1.5)));
    usbA.addPrimitive(FootprintPrimitive::createPad(QPointF(3.5, 0), "GND", "Rect", QSizeF(2.0, 1.5)));
    for(int i=0; i<4; ++i) usbA.primitives()[i].data["drill_size"] = 1.0;
    usbA.addPrimitive(FootprintPrimitive::createRect(QRectF(-5.0, -3.5, 10.0, 7.0)));
    addFootprintToCat(usbA);

    // Barrel Jack (3-pin)
    FootprintDefinition barrelJack("Barrel_Jack");
    barrelJack.setCategory("Connectors");
    barrelJack.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.81, 0), "1", "Round", QSizeF(2.0, 2.0)));
    barrelJack.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "2", "Round", QSizeF(1.5, 1.5)));
    barrelJack.addPrimitive(FootprintPrimitive::createPad(QPointF(3.81, 0), "3", "Round", QSizeF(2.0, 2.0)));
    for(int i=0; i<3; ++i) barrelJack.primitives()[i].data["drill_size"] = 1.2;
    barrelJack.addPrimitive(FootprintPrimitive::createCircle(QPointF(0, 0), 5.0));
    addFootprintToCat(barrelJack);

    // === Transistors ===
    FootprintDefinition sot23("SOT-23");
    sot23.setCategory("Transistors");
    sot23.addPrimitive(FootprintPrimitive::createPad(QPointF(-0.95, 1.0), "1", "Rect", QSizeF(0.8, 0.9)));
    sot23.addPrimitive(FootprintPrimitive::createPad(QPointF(0.95, 1.0), "2", "Rect", QSizeF(0.8, 0.9)));
    sot23.addPrimitive(FootprintPrimitive::createPad(QPointF(0, -1.0), "3", "Rect", QSizeF(0.8, 0.9)));
    sot23.addPrimitive(FootprintPrimitive::createRect(QRectF(-1.5, -0.7, 3.0, 1.4)));
    addFootprintToCat(sot23);

    // === ICs ===
    auto addDIP = [&](int pins, qreal length) {
        QString name = QString("DIP-%1_W7.62mm").arg(pins);
        FootprintDefinition def(name);
        def.setCategory("ICs");
        int pinsPerSide = pins / 2;
        qreal startY = -((pinsPerSide - 1) * 2.54) / 2.0;
        for (int i = 0; i < pinsPerSide; ++i) {
            def.addPrimitive(FootprintPrimitive::createPad(QPointF(-3.81, startY + i*2.54), QString::number(i+1), "Oblong", QSizeF(1.6, 1.1)));
            def.addPrimitive(FootprintPrimitive::createPad(QPointF(3.81, startY + (pinsPerSide-1-i)*2.54), QString::number(pinsPerSide+i+1), "Oblong", QSizeF(1.6, 1.1)));
            def.primitives().last().data["drill_size"] = 0.8;
            def.primitives()[def.primitives().size()-2].data["drill_size"] = 0.8;
        }
        FootprintPrimitive fabRect = FootprintPrimitive::createRect(QRectF(-3.0, -length/2, 6.0, length));
        fabRect.layer = FootprintPrimitive::Top_Fabrication;
        def.addPrimitive(fabRect);

        qreal topY = -length/2 - 0.2;
        qreal botY = length/2 + 0.2;
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-2.5, topY), QPointF(2.5, topY)));
        def.addPrimitive(FootprintPrimitive::createLine(QPointF(-2.5, botY), QPointF(2.5, botY)));
        def.addPrimitive(FootprintPrimitive::createCircle(QPointF(-1.8, topY + 0.8), 0.25)); // Pin 1 mark
        addFootprintToCat(def);
    };
    addDIP(8, 10.16);
    addDIP(14, 17.78);
    addDIP(16, 20.32);

    auto addTO92 = [&]() {
        FootprintDefinition def("TO-92_Inline");
        def.setCategory("Transistors");
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(-1.27, 0), "1", "Round", QSizeF(1.2, 1.2)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(0, 0), "2", "Round", QSizeF(1.2, 1.2)));
        def.addPrimitive(FootprintPrimitive::createPad(QPointF(1.27, 0), "3", "Round", QSizeF(1.2, 1.2)));
        for(int i=0; i<3; ++i) def.primitives()[i].data["drill_size"] = 0.6;
        def.addPrimitive(FootprintPrimitive::createRect(QRectF(-2.5, -1.5, 5.0, 3.0)));
        addFootprintToCat(def);
    };
    addTO92();

    // Clean up
    qDeleteAll(catLibs);
}

void FootprintLibraryManager::addLibrary(const QString& path) {
    QWriteLocker locker(&m_lock);
    addLibraryLocked(path);
}

void FootprintLibraryManager::addLibraryLocked(const QString& path) {
    QFileInfo info(path);
    if (!info.exists()) return;
    const QString cleanTarget = QDir::cleanPath(info.absoluteFilePath());

    if (info.isFile()) {
        QString name = info.completeBaseName();
        for (auto* lib : m_libraries) {
            if (QDir::cleanPath(QFileInfo(lib->path()).absoluteFilePath()) == cleanTarget) return;
        }
        FootprintLibrary* lib = new FootprintLibrary(name, cleanTarget);
        m_libraries.append(lib);
        indexLibraryFootprints(lib);
        return;
    }

    QDir dir(cleanTarget);
    const QStringList jsonOrFpFiles = dir.entryList(QStringList() << "*.json" << "*.fplib", QDir::Files);
    if (!jsonOrFpFiles.isEmpty()) {
        QString baseDir = QDir::cleanPath(QDir::homePath() + "/ViospiceLib/footprints");
        QString name;
        if (cleanTarget.startsWith(baseDir + QLatin1Char('/'))) {
            name = cleanTarget.mid(baseDir.length() + 1);
        } else if (cleanTarget != baseDir) {
            name = dir.dirName();
        }
        if (name.isEmpty()) name = "User Library";

        bool exists = false;
        for (auto* lib : m_libraries) {
            if (QDir::cleanPath(QFileInfo(lib->path()).absoluteFilePath()) == cleanTarget) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            FootprintLibrary* lib = new FootprintLibrary(name, cleanTarget);
            m_libraries.append(lib);
            indexLibraryFootprints(lib);
        }
    }

    // Recursively scan subdirectories
    const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& sub : subdirs) {
        addLibraryLocked(sub.absoluteFilePath());
    }
}

FootprintLibrary* FootprintLibraryManager::createLibrary(const QString& name) {
    QString basePath = QDir::homePath() + "/ViospiceLib/footprints";
    QDir().mkpath(basePath);

    QString safeName = name.trimmed();
    if (safeName.isEmpty()) safeName = "User Library";
    safeName.replace(QRegularExpression("[\\\\/:*?\"<>|]"), "_");

    QString libPath = basePath + "/" + safeName;
    QDir dir(libPath);
    if (!dir.exists()) dir.mkpath(".");
    
    addLibrary(libPath);
    if (FootprintLibrary* existing = findLibrary(safeName)) {
        return existing;
    }
    const QString cleanTarget = QDir::cleanPath(QFileInfo(libPath).absoluteFilePath());
    {
        QWriteLocker locker(&m_lock);
        FootprintLibrary* lib = new FootprintLibrary(safeName, cleanTarget);
        m_libraries.append(lib);
        return lib;
    }
}

FootprintLibrary* FootprintLibraryManager::findLibrary(const QString& name) {
    QReadLocker locker(&m_lock);
    for (auto* lib : m_libraries) {
        if (lib->name() == name) return lib;
    }
    return nullptr;
}

FootprintDefinition FootprintLibraryManager::findFootprint(const QString& name) const {
    QReadLocker locker(&m_lock);
    // 1. Try exact lookup
    for (auto* lib : m_libraries) {
        if (lib->hasFootprint(name)) return lib->getFootprint(name);
    }
    
    // 2. Try library/footprint path lookup (e.g. "kicad/Diode_SMD/D_SOD-123" or "kicad/Diode_SMD/D_SOD-123.json")
    QString cleanName = name;
    if (cleanName.endsWith(".json", Qt::CaseInsensitive)) {
        cleanName = cleanName.left(cleanName.length() - 5);
    }
    
    int lastSlash = cleanName.lastIndexOf('/');
    if (lastSlash == -1) {
        lastSlash = cleanName.lastIndexOf('\\');
    }
    
    if (lastSlash != -1) {
        QString libPart = QDir::fromNativeSeparators(cleanName.left(lastSlash));
        QString fpPart = cleanName.mid(lastSlash + 1);
        
        for (auto* lib : m_libraries) {
            QString libName = QDir::fromNativeSeparators(lib->name());
            QString libPath = QDir::fromNativeSeparators(QDir::cleanPath(lib->path()));
            const bool nameMatch = (libName.compare(libPart, Qt::CaseInsensitive) == 0) ||
                libName.endsWith(QLatin1Char('/') + libPart, Qt::CaseInsensitive);
            const bool pathMatch = (libPath.compare(libPart, Qt::CaseInsensitive) == 0) ||
                libPath.endsWith(QLatin1Char('/') + libPart, Qt::CaseInsensitive);
            if (nameMatch || pathMatch) {
                if (lib->hasFootprint(fpPart)) {
                    return lib->getFootprint(fpPart);
                }
            }
        }
    }
    
    // 3. Fallback to base name lookup in all libraries
    QString baseName = name;
    int lastSlashFallback = baseName.lastIndexOf('/');
    if (lastSlashFallback == -1) lastSlashFallback = baseName.lastIndexOf('\\');
    if (lastSlashFallback != -1) baseName = baseName.mid(lastSlashFallback + 1);
    if (baseName.endsWith(".json", Qt::CaseInsensitive)) baseName = baseName.left(baseName.length() - 5);
    
    for (auto* lib : m_libraries) {
        if (lib->hasFootprint(baseName)) return lib->getFootprint(baseName);
    }
    
    return FootprintDefinition();
}

bool FootprintLibraryManager::hasFootprint(const QString& name) const {
    return findFootprint(name).isValid();
}

void FootprintLibraryManager::loadUserLibraries(const QString& userLibPath) {
    QFileInfo info(userLibPath);
    if (!info.exists()) {
        QDir().mkpath(userLibPath);
        emit progressUpdated("Footprint library created", 1, 1);
        return;
    }

    auto addLibraryIfMissing = [this](const QString& name, const QString& cleanPath) -> FootprintLibrary* {
        FootprintLibrary* lib = nullptr;
        {
            QWriteLocker locker(&m_lock);
            for (FootprintLibrary* existing : m_libraries) {
                if (existing && QDir::cleanPath(existing->path()) == cleanPath) {
                    return nullptr;
                }
            }
            lib = new FootprintLibrary(name, cleanPath);
            m_libraries.append(lib);
        }
        indexLibraryFootprints(lib);
        return lib;
    };

    if (info.isFile() && userLibPath.endsWith(".fplib", Qt::CaseInsensitive)) {
        // Load a single .fplib file
        const QString cleanPath = QDir::cleanPath(info.absoluteFilePath());
        if (FootprintLibrary* lib = addLibraryIfMissing(info.baseName(), cleanPath)) {
            emit progressUpdated(QString("Loaded footprint library: %1").arg(lib->name()), 1, 1);
        }
        return;
    }

    if (info.isDir()) {
        // Scan directory for footprint libraries
        QDir dir(userLibPath);
        const QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        const QFileInfoList fplibFiles = dir.entryInfoList(QStringList() << "*.fplib", QDir::Files);
        const int total = subdirs.size() + fplibFiles.size();
        int count = 0;

        for (const QFileInfo& dirInfo : subdirs) {
            const QString cleanPath = QDir::cleanPath(dirInfo.absoluteFilePath());
            if (FootprintLibrary* lib = addLibraryIfMissing(dirInfo.fileName(), cleanPath)) {
                emit progressUpdated(QString("Loading footprint: %1").arg(lib->name()), ++count, total);
            } else {
                ++count;
            }
        }

        // Also scan for .fplib files in the root
        for (const QFileInfo& fileInfo : fplibFiles) {
            const QString cleanPath = QDir::cleanPath(fileInfo.absoluteFilePath());
            if (FootprintLibrary* lib = addLibraryIfMissing(fileInfo.baseName(), cleanPath)) {
                emit progressUpdated(QString("Loaded footprint library: %1").arg(lib->name()), ++count, total);
            } else {
                ++count;
            }
        }
    }

    emit loadingFinished();
}

void FootprintLibraryManager::reloadUserLibraries() {
    QWriteLocker locker(&m_lock);
    // Remove non-built-in libraries
    for (auto it = m_libraries.begin(); it != m_libraries.end();) {
        if (!(*it)->isBuiltIn()) {
            delete *it;
            it = m_libraries.erase(it);
        } else {
            ++it;
        }
    }

    // Reload from default location
    QString baseDir = QDir::homePath() + "/ViospiceLib/footprints";
    QDir userDir(baseDir);
    if (userDir.exists()) {
        QFileInfoList subdirs = userDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo& dirInfo : subdirs) {
            addLibraryLocked(dirInfo.absoluteFilePath());
        }

        const QFileInfoList fplibFiles = userDir.entryInfoList(QStringList() << "*.fplib", QDir::Files);
        for (const QFileInfo& fileInfo : fplibFiles) {
            addLibraryLocked(fileInfo.absoluteFilePath());
        }
    }
}
