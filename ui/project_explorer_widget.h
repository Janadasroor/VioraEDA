/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PROJECT_EXPLORER_WIDGET_H
#define PROJECT_EXPLORER_WIDGET_H

#include <QWidget>
#include <QTreeView>
#include <QFileSystemModel>
#include <QVBoxLayout>
#include <QLineEdit>
#include <QLabel>
#include <QStack>
#include <QHash>
#include <QTemporaryDir>

#include "source_control_manager.h"

struct DeletedEntry {
    QString originalPath;
    QString trashPath;
    bool isDir;
};

class ProjectExplorerWidget : public QWidget {
    Q_OBJECT

public:
    explicit ProjectExplorerWidget(QWidget *parent = nullptr);
    ~ProjectExplorerWidget() override;
    void setRootPath(const QString& path);
    void setWorkspaceFolders(const QStringList& folders);

Q_SIGNALS:
    void fileDoubleClicked(const QString& filePath);

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private Q_SLOTS:
    void onDoubleClicked(const QModelIndex& index);
    void onFilterChanged(const QString& text);
    void onContextMenuRequested(const QPoint& pos);
    void onRefreshRequested();
    void onCollapseAllRequested();
    void onGitStatusUpdated();

private:
    void setupUi();
    Q_INVOKABLE void applyTheme();
    void deleteItem(const QString& path, bool isDir);
    void createNewFile(const QString& dirPath, const QString& extension);
    void createNewFolder(const QString& dirPath);
    void duplicateItem(const QString& path);
    void undoLastDelete();
    void startInlineRename(const QModelIndex& proxyIndex);
    QString trashDir() const;

    QTreeView* m_treeView;
    QFileSystemModel* m_model;
    class FileFilterProxyModel* m_proxyModel;
    QLineEdit* m_searchBox;
    QLabel* m_titleLabel;
    QToolButton* m_undoBtn;
    QString m_rootPath;
    QStringList m_workspaceFolders;
    QStack<DeletedEntry> m_deleteHistory;
    QHash<QString, QString> m_gitStatusMap;
    QTemporaryDir m_tempDir;
};

#endif // PROJECT_EXPLORER_WIDGET_H
