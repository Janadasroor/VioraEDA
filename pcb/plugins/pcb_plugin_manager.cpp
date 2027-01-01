/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#include "pcb_plugin_manager.h"
#include "../factories/pcb_item_factory.h"
#include "../tools/pcb_tool_registry.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QSet>

PCBPluginManager& PCBPluginManager::instance() {
    static PCBPluginManager instance;
    return instance;
}

PCBPluginManager::PCBPluginManager(QObject* parent)
    : QObject(parent) {
    // Add default plugin directories (avoid untrusted CWD)
    if (!QCoreApplication::applicationDirPath().isEmpty()) {
        addPluginDirectory(QCoreApplication::applicationDirPath() + "/plugins");
    }
    addPluginDirectory(QDir::homePath() + "/ViospiceLib/plugins");
}

PCBPluginManager::~PCBPluginManager() {
    unloadAllPlugins();
}

bool PCBPluginManager::loadPlugin(const QString& pluginPath) {
    const QFileInfo fi(pluginPath);
    const QString canonicalPath = fi.canonicalFilePath();
    if (canonicalPath.isEmpty() || !fi.isFile()) {
        const QString err = QStringLiteral("Plugin path does not resolve to an existing file");
        qWarning() << "Failed to load plugin" << pluginPath << ":" << err;
        emit pluginError(pluginPath, err);
        return false;
    }

    QPluginLoader* loader = new QPluginLoader(canonicalPath, this);

    if (!loader->load()) {
        qWarning() << "Failed to load plugin" << canonicalPath << ":" << loader->errorString();
        emit pluginError(canonicalPath, loader->errorString());
        delete loader;
        return false;
    }

    PCBPlugin* plugin = qobject_cast<PCBPlugin*>(loader->instance());
    if (!plugin) {
        const QString err = QStringLiteral("Plugin does not implement PCBPlugin interface");
        qWarning() << "Plugin" << canonicalPath << ":" << err;
        emit pluginError(canonicalPath, err);
        loader->unload();
        delete loader;
        return false;
    }

    const QString pluginName = plugin->name();
    if (m_plugins.contains(pluginName)) {
        const QString err = QStringLiteral("Plugin is already loaded");
        qWarning() << "Plugin" << pluginName << "is already loaded; skipping duplicate.";
        emit pluginError(pluginName, err);
        loader->unload();
        delete loader;
        return false;
    }

    // Snapshot registries BEFORE initialize() so items/tools added during initialize() are tracked
    const QStringList itemsBefore = PCBItemFactory::instance().registeredTypes();
    const QStringList toolsBefore = PCBToolRegistry::instance().registeredTools();

    // Initialize plugin
    if (!plugin->initialize()) {
        const QSet<QString> prevItems(itemsBefore.begin(), itemsBefore.end());
        const QSet<QString> prevTools(toolsBefore.begin(), toolsBefore.end());
        for (const QString& t : PCBItemFactory::instance().registeredTypes()) {
            if (!prevItems.contains(t)) PCBItemFactory::instance().unregisterItemType(t);
        }
        for (const QString& t : PCBToolRegistry::instance().registeredTools()) {
            if (!prevTools.contains(t)) PCBToolRegistry::instance().unregisterTool(t);
        }
        const QString err = QStringLiteral("Plugin initialization failed");
        qWarning() << "Failed to initialize plugin" << pluginName;
        emit pluginError(pluginName, err);
        loader->unload();
        delete loader;
        return false;
    }

    // Register plugin items and tools
    plugin->registerItems();
    plugin->registerTools();

    const QSet<QString> prevItems(itemsBefore.begin(), itemsBefore.end());
    const QSet<QString> prevTools(toolsBefore.begin(), toolsBefore.end());
    QStringList addedItems;
    for (const QString& t : PCBItemFactory::instance().registeredTypes()) {
        if (!prevItems.contains(t)) addedItems.append(t);
    }
    QStringList addedTools;
    for (const QString& t : PCBToolRegistry::instance().registeredTools()) {
        if (!prevTools.contains(t)) addedTools.append(t);
    }

    m_plugins[pluginName] = plugin;
    m_loaders[pluginName] = loader;
    m_pluginItems[pluginName] = addedItems;
    m_pluginTools[pluginName] = addedTools;

    qDebug() << "Loaded plugin:" << pluginName << "v" << plugin->version();
    emit pluginLoaded(pluginName);

    return true;
}

bool PCBPluginManager::unloadPlugin(const QString& pluginName) {
    if (!m_plugins.contains(pluginName)) {
        return false;
    }

    PCBPlugin* plugin = m_plugins[pluginName];
    QPluginLoader* loader = m_loaders[pluginName];

    // Unregister plugin items and tools before unloading library code
    for (const QString& itemType : m_pluginItems.take(pluginName)) {
        PCBItemFactory::instance().unregisterItemType(itemType);
    }
    for (const QString& toolName : m_pluginTools.take(pluginName)) {
        PCBToolRegistry::instance().unregisterTool(toolName);
    }

    // Shutdown plugin
    if (!plugin->shutdown()) {
        qWarning() << "Plugin" << pluginName << "failed to shutdown cleanly";
    }

    // Unload and cleanup
    loader->unload();
    delete loader;

    m_plugins.remove(pluginName);
    m_loaders.remove(pluginName);

    qDebug() << "Unloaded plugin:" << pluginName;
    emit pluginUnloaded(pluginName);

    return true;
}

void PCBPluginManager::unloadAllPlugins() {
    QStringList pluginNames = m_plugins.keys();
    for (const QString& pluginName : pluginNames) {
        unloadPlugin(pluginName);
    }
}

QStringList PCBPluginManager::loadedPlugins() const {
    return m_plugins.keys();
}

PCBPlugin* PCBPluginManager::getPlugin(const QString& pluginName) const {
    return m_plugins.value(pluginName, nullptr);
}

void PCBPluginManager::addPluginDirectory(const QString& directory) {
    if (!m_pluginDirectories.contains(directory)) {
        m_pluginDirectories.append(directory);
        qDebug() << "Added plugin directory:" << directory;
    }
}

QStringList PCBPluginManager::pluginDirectories() const {
    return m_pluginDirectories;
}
