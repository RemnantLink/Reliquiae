// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_FEDERATIONTAB_H
#define BITCOIN_QT_FEDERATIONTAB_H

#include <interfaces/node.h>

#include <QAbstractTableModel>
#include <QWidget>

class QLabel;
class QTableView;

class FederationBlockModel final : public QAbstractTableModel
{
public:
    using QAbstractTableModel::QAbstractTableModel;
    int rowCount(const QModelIndex& parent = {}) const override;
    int columnCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    bool replace(const uint256& tip, const interfaces::FederationSnapshot& snapshot);

private:
    std::vector<interfaces::FederationBlock> m_blocks;
};

class FederationTab final : public QWidget
{
public:
    explicit FederationTab(QWidget* parent);
    bool updateSnapshot(const uint256& tip, const interfaces::FederationSnapshot& snapshot);
    void focusBlocks();

private:
    FederationBlockModel* m_blocks;
    QTableView* m_views[2];
    QLabel *m_threshold, *m_roster;
};

#endif // BITCOIN_QT_FEDERATIONTAB_H
