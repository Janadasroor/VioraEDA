/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "recent_projects.h"
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QStandardPaths>
#include <QDebug>

RecentProjects& RecentProjects::instance() {
    static RecentProjects instance;
    return instance;
}

RecentProjects::RecentProjects(QObject* parent)
    : QObject(parent)
    , m_maxProjects(10) {
    load();
}

RecentProjects::~RecentProjects() {
    // Redundant: save() is called after every modification (add, remove, clear).
    // Removing from destructor prevents potential crashes during static teardown 
    // when Qt infrastructure (QStandardPaths) might already be partially destroyed.
}

void RecentProjects::addProject(const QString& projectPath) {
    // Remove if already exists
    m_projects.removeAll(projectPath);

    // Add to front
    m_projects.prepend(projectPath);

    // Trim to max
    trimToMax();

    save();
    Q_EMIT projectsChanged();

    qDebug() << "Added recent project:" << projectPath;
}

void RecentProjects::removeProject(const QString& projectPath) {
    if (m_projects.removeAll(projectPath) > 0) {
        save();
        Q_EMIT projectsChanged();
        qDebug() << "Removed recent project:" << projectPath;
    }
}

void RecentProjects::clear() {
    m_projects.clear();
    save();
    Q_EMIT projectsChanged();
    qDebug() << "Cleared all recent projects";
}

QStringList RecentProjects::projects() const {
    return m_projects;
}

QString RecentProjects::mostRecent() const {
    return m_projects.isEmpty() ? QString() : m_projects.first();
}

void RecentProjects::load() {
    QFile file(settingsFilePath());
    if (!file.open(QIODevice::ReadOnly)) {
        qDebug() << "No recent projects file found, starting fresh";
        return;
    }

    QByteArray data = file.readAll();
    file.close();

    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isNull()) {
        qWarning() << "Invalid JSON in recent projects file";
        return;
    }

    QJsonArray array = doc.array();
    m_projects.clear();

    for (const QJsonValue& value : array) {
        QString path = value.toString();
        if (!path.isEmpty() && QFile::exists(path)) {
            m_projects.append(path);
        }
    }

    trimToMax();
    qDebug() << "Loaded" << m_projects.size() << "recent projects";
}

void RecentProjects::save() {
    QJsonArray array;
    for (const QString& path : m_projects) {
        array.append(path);
    }

    const QByteArray payload = QJsonDocument(array).toJson();
    const QString targetPath = settingsFilePath();

    QSaveFile file(targetPath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Cannot save recent projects file:" << targetPath;
        return;
    }

    if (file.write(payload) != payload.size() || !file.commit()) {
        file.cancelWriting();
        qWarning() << "Failed to write/commit recent projects file:" << targetPath;
        return;
    }

    qDebug() << "Saved" << m_projects.size() << "recent projects";
}

void RecentProjects::setMaxProjects(int max) {
    if (m_maxProjects != max) {
        m_maxProjects = max;
        trimToMax();
        save();
    }
}

QString RecentProjects::settingsFilePath() const {
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir dir(configDir);
    if (!dir.exists()) {
        dir.mkpath(".");
    }
    return configDir + "/recent_projects.json";
}

void RecentProjects::trimToMax() {
    while (m_projects.size() > m_maxProjects) {
        m_projects.removeLast();
    }
}
