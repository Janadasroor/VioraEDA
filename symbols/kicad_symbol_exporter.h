/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef KICAD_SYMBOL_EXPORTER_H
#define KICAD_SYMBOL_EXPORTER_H

#include "models/symbol_definition.h"
#include <QList>
#include <QString>

class KicadSymbolExporter {
public:
    static QString toSExpr(const Flux::Model::SymbolDefinition& symbol);
    static bool exportSymbol(const Flux::Model::SymbolDefinition& symbol, const QString& filePath, QString* error = nullptr);
    static bool exportLibrary(const QList<Flux::Model::SymbolDefinition>& symbols, const QString& filePath, QString* error = nullptr);
};

#endif // KICAD_SYMBOL_EXPORTER_H
