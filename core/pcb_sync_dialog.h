/*
 * Copyright 2026 Janada Sroor
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef PCB_SYNC_DIALOG_H
#define PCB_SYNC_DIALOG_H

#include <QDialog>
#include <QTableWidget>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <functional>
#include "eco_types.h"

/**
 * @brief Dialog to review and confirm schematic to PCB synchronization
 */
class PCBSyncDialog : public QDialog {
    Q_OBJECT

public:
    explicit PCBSyncDialog(const ECOPackage& pkg, QWidget* parent = nullptr);
    ~PCBSyncDialog();

    ECOPackage package() const { return m_package; }

    // Returns pad count >= 0 if footprint exists, or -1 if not found.
    static void setFootprintPadCountCallback(std::function<int(const QString&)> callback);

protected:
    void accept() override;

private:
    void setupUI();
    void populateTable();
    void validatePackage();
    void onExcludeToggled(int row, bool checked);
    void loadSavedExcludes();
    void saveExcludes();

    ECOPackage m_package;
    QTableWidget* m_table;
    QLabel* m_summaryLabel;
    QPushButton* m_applyBtn;
    QPushButton* m_cancelBtn;
};

#endif // PCB_SYNC_DIALOG_H
