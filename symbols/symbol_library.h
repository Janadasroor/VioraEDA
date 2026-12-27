/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SYMBOL_LIBRARY_H
#define SYMBOL_LIBRARY_H

#include "models/symbol_definition.h"
#include "models/symbol_primitive.h"
#include <QObject>
#include <QJsonObject>
#include <QReadWriteLock>

using Flux::Model::SymbolDefinition;
using Flux::Model::SymbolPrimitive;

class KicadSymbolImporter;

/**
 * @brief A library containing multiple symbol definitions
 */
class SymbolLibrary {
    Q_DISABLE_COPY(SymbolLibrary)
public:
    struct SymbolInfo {
        QString name;
        QString category;
        QString description;
        QString tags;
        QString library;
        QString libraryPath;
        bool builtIn = false;
        bool stub = false;
    };

    SymbolLibrary();
    SymbolLibrary(const QString& name, bool builtIn = false);
    
    // Properties
    QString name() const { return m_name; }
    void setName(const QString& name) { m_name = name; }
    
    QString path() const { return m_path; }
    void setPath(const QString& path) { m_path = path; }
    
    bool isBuiltIn() const { return m_builtIn; }
    void setBuiltIn(bool builtIn) { m_builtIn = builtIn; }
    
    // Symbol management
    void addSymbol(const SymbolDefinition& symbol);
    void removeSymbol(const QString& name);
    SymbolDefinition* findSymbol(const QString& name);
    const SymbolDefinition* findSymbol(const QString& name) const;
    QStringList symbolNames() const;
    QList<SymbolInfo> symbolInfos() const;
    int symbolCount() const { QReadLocker locker(&m_lock); return m_symbols.size(); }
    QList<SymbolDefinition> allSymbols() const;
    
    // Categories
    QStringList categories() const;
    void ensureLoaded() const;
    QList<SymbolDefinition*> symbolsInCategory(const QString& category);
    
    // File I/O
    bool load(const QString& filePath);
    bool save(const QString& filePath = QString());
    
    // Serialization
    QJsonObject toJson() const;
    static SymbolLibrary* fromJson(const QJsonObject& json);
    
private:
    mutable QReadWriteLock m_lock;
    QString m_name;
    QString m_path;
    bool m_builtIn;
    mutable QMap<QString, SymbolDefinition> m_symbols;
};

/**
 * @brief Singleton manager for all symbol libraries
 */
class SymbolLibraryManager : public QObject {
    Q_OBJECT
public:
    static SymbolLibraryManager& instance();
    
    // Library management
    void addLibrary(SymbolLibrary* library);
    void removeLibrary(const QString& name);
    SymbolLibrary* findLibrary(const QString& name);
    QList<SymbolLibrary*> libraries() const;
    
    // Symbol lookup across all libraries
    SymbolDefinition* findSymbol(const QString& name);
    SymbolDefinition* findSymbol(const QString& name, const QString& libraryName);
    QList<SymbolDefinition*> search(const QString& query);
    QList<SymbolLibrary::SymbolInfo> searchMetadata(const QString& query) const;
    
    // Loading
    void loadBuiltInLibrary();
    void loadUserLibraries(const QString& userLibPath, bool asyncColdIndexing = false);
    void reloadUserLibraries(bool asyncColdIndexing = false);
    
    // Categories across all libraries
    QStringList allCategories() const;
    
Q_SIGNALS:
    void progressUpdated(const QString& status, int progress, int total);
    void librariesChanged();
    void loadingFinished();
    
private:
    SymbolLibraryManager();
    ~SymbolLibraryManager();
    SymbolLibraryManager(const SymbolLibraryManager&) = delete;
    SymbolLibraryManager& operator=(const SymbolLibraryManager&) = delete;
    
    void createDefaultBuiltInLibrary();
    bool isLoadGenerationCurrent(quint64 generation) const;
    
    mutable QReadWriteLock m_lock;
    QList<SymbolLibrary*> m_libraries;
    quint64 m_loadGeneration = 0;
};

#endif // SYMBOL_LIBRARY_H
