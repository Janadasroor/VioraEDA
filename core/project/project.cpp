/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "project.h"
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QDebug>

Project::Project(QObject* parent)
    : QObject(parent)
    , m_id(QUuid::createUuid())
    , m_type(Schematic)
    , m_created(QDateTime::currentDateTime())
    , m_modified(m_created)
    , m_modifiedFlag(false) {
}

Project::Project(const QString& name, const QString& path, QObject* parent)
    : QObject(parent)
    , m_id(QUuid::createUuid())
    , m_name(name)
    , m_path(path)
    , m_type(Schematic)
    , m_created(QDateTime::currentDateTime())
    , m_modified(m_created)
    , m_modifiedFlag(false) {
}

Project::~Project() {
}

void Project::setName(const QString& name) {
    if (m_name != name) {
        m_name = name;
        setModified(true);
    }
}

void Project::setPath(const QString& path) {
    if (m_path != path) {
        m_path = path;
        setModified(true);
    }
}

void Project::setDescription(const QString& description) {
    if (m_description != description) {
        m_description = description;
        setModified(true);
    }
}

void Project::setType(ProjectType type) {
    if (m_type != type) {
        m_type = type;
        setModified(true);
    }
}

void Project::setAuthor(const QString& author) {
    if (m_author != author) {
        m_author = author;
        setModified(true);
    }
}

void Project::updateModified() {
    m_modified = QDateTime::currentDateTime();
    setModified(true);
}

namespace {
QString sanitizeProjectFileStem(const QString& name) {
    QString clean = name.trimmed();
    clean.replace(QLatin1Char('/'), QLatin1Char('_'));
    clean.replace(QLatin1Char('\\'), QLatin1Char('_'));
    clean.replace(QStringLiteral(".."), QStringLiteral("_"));
    clean.remove(QChar('\0'));
    if (clean.isEmpty() || clean == QLatin1String(".") || clean == QLatin1String("..")) {
        clean = QStringLiteral("Untitled");
    }
    return clean;
}
} // namespace

QString Project::projectFilePath() const {
    if (m_path.isEmpty()) return QString();
    const QString stem = sanitizeProjectFileStem(m_name);
    return QDir(m_path).filePath(stem + QStringLiteral(".viospice"));
}

QString Project::schematicFilePath() const {
    if (m_path.isEmpty()) return QString();
    const QString stem = sanitizeProjectFileStem(m_name);
    return QDir(m_path).filePath(stem + QStringLiteral(".flxsch"));
}

QJsonObject Project::toJson() const {
    QJsonObject json;
    json["id"] = m_id.toString();
    json["name"] = m_name;
    json["path"] = m_path;
    json["description"] = m_description;
    json["type"] = static_cast<int>(m_type);
    json["author"] = m_author;
    json["created"] = m_created.toString(Qt::ISODate);
    json["modified"] = m_modified.toString(Qt::ISODate);
    json["schematicFile"] = sanitizeProjectFileStem(m_name) + QStringLiteral(".flxsch");
    return json;
}

bool Project::fromJson(const QJsonObject& json) {
    m_id = QUuid(json["id"].toString());
    m_name = json["name"].toString();
    if (m_path.isEmpty()) {
        m_path = json["path"].toString();
    }
    m_description = json["description"].toString();
    m_type = static_cast<ProjectType>(json["type"].toInt());
    m_author = json["author"].toString();
    m_created = QDateTime::fromString(json["created"].toString(), Qt::ISODate);
    m_modified = QDateTime::fromString(json["modified"].toString(), Qt::ISODate);
    m_modifiedFlag = false;
    return true;
}

bool Project::save() {
    const QString targetPath = projectFilePath();
    if (targetPath.isEmpty()) {
        qWarning() << "Cannot save project with empty path";
        return false;
    }

    QJsonObject json = toJson();
    const QByteArray payload = QJsonDocument(json).toJson();

    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Cannot open project file for writing:" << targetPath;
        return false;
    }

    if (file.write(payload) != payload.size() || !file.commit()) {
        file.cancelWriting();
        qWarning() << "Failed to write/commit project file:" << targetPath;
        return false;
    }

    m_modifiedFlag = false;
    Q_EMIT projectSaved();
    qDebug() << "Project saved:" << targetPath;

    return true;
}

bool Project::load() {
    QFile file(projectFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Cannot open project file for reading:" << projectFilePath();
        return false;
    }

    QByteArray data = file.readAll();
    file.close();

    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull()) {
        qWarning() << "Invalid JSON in project file:" << projectFilePath();
        return false;
    }

    bool success = fromJson(doc.object());
    if (success) {
        qDebug() << "Project loaded:" << projectFilePath();
    }

    return success;
}

bool Project::createNew() {
    // Create project directory if it doesn't exist
    QDir dir(m_path);
    if (!dir.exists()) {
        if (!dir.mkpath(".")) {
            qWarning() << "Cannot create project directory:" << m_path;
            return false;
        }
    }

    // Create initial project file (.viospice)
    updateModified();
    if (!save()) return false;

    // Create empty schematic file if not exists
    QString schFile = schematicFilePath();
    if (!QFile::exists(schFile)) {
        QFile f(schFile);
        if (f.open(QIODevice::WriteOnly)) {
             f.write("{}"); 
             f.close();
        }
    }
    
    return true;
}

void Project::setModified(bool modified) {
    if (m_modifiedFlag != modified) {
        m_modifiedFlag = modified;
        if (modified) {
            Q_EMIT projectModified();
        }
    }
}
