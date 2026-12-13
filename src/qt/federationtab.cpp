// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/federationtab.h>
#include <qt/reliquiaestyle.h>

#include <QHeaderView>
#include <QLabel>
#include <QTableView>
#include <QVBoxLayout>

namespace {
// Wallet connections and past signatures are not a live member RPC monitor.
class MemberModel final : public QAbstractTableModel
{
public:
    using QAbstractTableModel::QAbstractTableModel;
    int rowCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : 4; }
    int columnCount(const QModelIndex& parent) const override { return parent.isValid() ? 0 : 2; }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid()) return {};
        if (role == Qt::TextAlignmentRole) return int(Qt::AlignVCenter | (index.column() ? Qt::AlignRight : Qt::AlignLeft));
        if (role == Qt::DisplayRole) return index.column() ? tr("Unknown") : tr("Slot %1").arg(index.row());
        return {};
    }
};

QTableView* table(QAbstractItemModel* model, const QString& name)
{
    auto* view = new QTableView;
    view->setAccessibleName(name);
    view->setModel(model);
    view->setTabKeyNavigation(false);
    view->setProperty("ledger", true);
    view->setShowGrid(false);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    view->verticalHeader()->hide();
    view->verticalHeader()->setMinimumSectionSize(26);
    view->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    return view;
}
} // namespace

int FederationBlockModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_blocks.size();
}

int FederationBlockModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : 5;
}

bool FederationBlockModel::replace(const uint256& tip, const interfaces::FederationSnapshot& snapshot)
{
    if (!snapshot.blocks.empty() && snapshot.blocks.front().hash != tip) return false;
    beginResetModel();
    m_blocks = snapshot.blocks;
    endResetModel();
    return true;
}

QVariant FederationBlockModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= rowCount()) return {};
    if (role == Qt::TextAlignmentRole) return int(Qt::AlignCenter);
    const auto& block = m_blocks[index.row()];
    const int column = index.column();
    const bool signed_slot = column && block.certificate && (block.certificate->bitmap & (1 << (column - 1)));
    if (role == Qt::ForegroundRole && signed_slot) return Reliquiae::success();
    if (role != Qt::AccessibleTextRole && role != Qt::ToolTipRole && role != Qt::DisplayRole) return {};
    if (!column) return QLocale().toString(block.height);
    if (!block.height) return tr("Genesis");
    if (!block.certificate) return tr("Unknown");
    if (role == Qt::DisplayRole) return signed_slot ? QString("✓") : QString("—");
    return signed_slot ? tr("Signed") : tr("Skipped");
}

QVariant FederationBlockModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole) return section ? tr("Slot %1").arg(section - 1) : tr("Block");
    return {};
}

FederationTab::FederationTab(QWidget* parent) : QWidget(parent), m_blocks(new FederationBlockModel(this))
{
    using namespace Reliquiae;
    setObjectName("tab_federation");
    auto* root = new QVBoxLayout(this);
    m_threshold = label(tr("Unknown"), "strong");
    pageHeading(this, tr("Federation"))->addWidget(m_threshold);

    auto* row = new QHBoxLayout;
    root->addLayout(row, 1);
    auto* members = new QFrame;
    members->setProperty("card", true);
    row->addWidget(members, 27);
    auto* left = new QVBoxLayout(members);
    left->setSpacing(12);
    left->addWidget(label(tr("Members"), "heading"));
    auto* reachability = table(new MemberModel(this), tr("Member RPC reachability"));
    reachability->setAccessibleDescription(tr("Reachability by member slot. Unknown without a local RPC monitor."));
    reachability->horizontalHeader()->hide();
    reachability->setObjectName("memberTable");
    left->addWidget(reachability, 1);
    left->addWidget(divider());
    left->addWidget(label(tr("Roster commitment"), "muted"));
    m_roster = label(tr("Unknown"), "identifier");
    left->addWidget(m_roster);
    left->addWidget(divider());
    auto* explanation = label(tr("Each signer supplies both a Schnorr and an ML-DSA-65 signature."));
    explanation->setWordWrap(true);
    left->addWidget(explanation);
    auto* warning = label(tr("These test keys are public. Anyone can sign a competing history."), "warning");
    warning->setWordWrap(true);
    left->addWidget(warning);

    auto* blocks = new QFrame;
    blocks->setProperty("card", true);
    blocks->setProperty("flush", true);
    row->addWidget(blocks, 71);
    auto* right = new QVBoxLayout(blocks);
    right->setContentsMargins(2, 0, 2, 0);
    right->setSpacing(0);
    auto* title = new QHBoxLayout;
    title->setContentsMargins(24, 16, 24, 16);
    title->addWidget(label(tr("Last 20 blocks"), "heading"));
    title->addStretch();
    title->addWidget(label(tr("✓   Signed      —   Skipped")));
    right->addLayout(title);
    auto* views = new QHBoxLayout;
    views->setSpacing(1);
    for (int i = 0; i < 2; ++i) {
        auto* view = table(m_blocks, i ? tr("Previous ten blocks") : tr("Latest ten blocks"));
        view->setAccessibleDescription(tr("Block height and certificate status for signer slots 0 through 3. Use arrow keys to inspect cells."));
        view->setAlternatingRowColors(true);
        view->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
        view->setColumnWidth(0, 90);
        m_views[i] = view;
        views->addWidget(view);
    }
    right->addLayout(views, 1);
    setTabOrder(reachability, m_views[0]);
    setTabOrder(m_views[0], m_views[1]);
    auto* note = label(tr("Signatures reflect each block certificate. Reachability is unknown without a local RPC monitor."), "muted");
    note->setContentsMargins(20, 12, 20, 12);
    note->setWordWrap(true);
    right->addWidget(note);
}

void FederationTab::focusBlocks()
{
    m_views[0]->setFocus();
}

bool FederationTab::updateSnapshot(const uint256& tip, const interfaces::FederationSnapshot& snapshot)
{
    if (!m_blocks->replace(tip, snapshot)) return false;
    const auto roster = QString::fromStdString(snapshot.roster);
    m_roster->setText(roster.isEmpty() ? tr("Unknown") : Reliquiae::abbreviated(roster));
    m_roster->setToolTip(roster);
    m_roster->setAccessibleName(tr("Roster commitment"));
    m_roster->setAccessibleDescription(roster);
    m_threshold->setText(snapshot.members ? tr("%1 of %2 signers required").arg(snapshot.threshold).arg(snapshot.members) : tr("Unknown"));
    for (int i = 0; i < m_blocks->rowCount(); ++i) {
        for (int side = 0; side < 2; ++side) m_views[side]->setRowHidden(i, side != i / 10);
    }
    return true;
}
