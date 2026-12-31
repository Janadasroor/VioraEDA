/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PROPERTY_EDITOR_H
#define PROPERTY_EDITOR_H

#include <QWidget>
#include <QTableWidget>
#include <QStackedWidget>
#include <QLabel>
#include <QVariant>
#include <QMap>


class PropertyEditor : public QWidget {
    Q_OBJECT

public:
    explicit PropertyEditor(QWidget *parent = nullptr);
    ~PropertyEditor();

    // Clear the editor
    void clear();

    // specific helper 
    void addProperty(const QString& name, const QVariant& value, const QString& type = "string");
    void addSectionHeader(const QString& title);
    void beginUpdate();
    void endUpdate();
    void applyTheme();
    void setCustomEmptyWidget(QWidget* widget);
    void setEmptyStateText(const QString& hint, const QString& shortcuts = QString());

Q_SIGNALS:
    // Emitted when a property changes. 
    // For SchematicItems, the editor might apply changes directly or emit this 
    // for the parent editor to create an UndoCommand.
    void propertyChanged(const QString& name, const QVariant& value);

private Q_SLOTS:
    void onCellChanged(int row, int column);

private:
    void setupUi();
    void updateEmptyState();
    
    // Helpers to create specific editors in the table
    void addStringProperty(int row, const QString& value);
    void addBoolProperty(int row, bool value);
    void addDoubleProperty(int row, double value);
    void addColorProperty(int row, const QString& colorName);
    void addEnumProperty(int row, const QStringList& options, const QString& current);
    void addFileProperty(int row, const QString& value, const QString& filter);

    QStackedWidget* m_stack = nullptr;
    QWidget* m_emptyState = nullptr;
    QLabel* m_emptyBadge = nullptr;
    QLabel* m_emptyTitle = nullptr;
    QLabel* m_emptyHint = nullptr;
    QLabel* m_emptyShortcuts = nullptr;
    QTableWidget* m_table = nullptr;
    bool m_blockSignals = false;
};

#endif // PROPERTY_EDITOR_H
