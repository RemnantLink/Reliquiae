// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/rpcconsole.h>
#include <qt/forms/ui_debugwindow.h>

#include <qt/clientmodel.h>
#include <qt/federationtab.h>
#include <qt/reliquiaestyle.h>

#include <version.h>
#include <util/system.h>

#include <algorithm>

#include <QApplication>
#include <QClipboard>
#include <QHeaderView>
#include <QTabBar>

namespace {
using namespace Reliquiae;

// Reuse the form's widgets, actions and signal connections on pqtest.
QVBoxLayout* page(QWidget* widget)
{
    delete widget->layout();
    for (auto* child : widget->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) child->hide();
    return new QVBoxLayout(widget);
}

QVBoxLayout* card(QLayout* layout)
{
    auto* frame = new QFrame;
    frame->setProperty("card", true);
    layout->addWidget(frame);
    return new QVBoxLayout(frame);
}

QLabel* field(QVBoxLayout* box, const QString& caption, QLabel* value = nullptr)
{
    auto* row = new QHBoxLayout;
    row->addWidget(label(caption, "muted"));
    row->addStretch();
    if (!value) value = label(QObject::tr("Unknown"));
    value->setIndent(0);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    value->setProperty("strong", true);
    value->setTextFormat(Qt::PlainText);
    value->setAccessibleName(caption);
    row->addWidget(value);
    box->addLayout(row, 1);
    value->show();
    return value;
}
} // namespace

void RPCConsole::setupNodeTabs()
{
    using namespace Reliquiae;
    auto* info = page(ui->tab_info);
    ui->openDebugLogfileButton->setText(tr("Open debug log"));
    ui->openDebugLogfileButton->show();
    pageHeading(ui->tab_info, tr("Information"))->addWidget(ui->openDebugLogfileButton);

    auto* grid = new QGridLayout;
    info->addLayout(grid, 1);
    auto section = [grid](int pos, Symbol symbol, const QString& caption) {
        auto* frame = new QFrame;
        frame->setProperty("card", true);
        grid->addWidget(frame, pos / 2, pos % 2);
        auto* box = new QVBoxLayout(frame);
        box->setSpacing(6);
        auto* title = new QHBoxLayout;
        auto* glyph = label({});
        glyph->setPixmap(icon(symbol, accent()).pixmap(21));
        title->addWidget(glyph);
        title->addWidget(label(caption, "heading"), 1);
        box->addLayout(title);
        box->addSpacing(7);
        box->addWidget(divider());
        box->addSpacing(4);
        return box;
    };
    auto* chain = section(0, Symbol::Block, tr("Blockchain"));
    field(chain, tr("Chain"), ui->networkName);
    field(chain, tr("Blocks"), ui->numberOfBlocks);
    field(chain, tr("Last block"), ui->lastBlockTime);
    m_sync = field(chain, tr("Synchronization"));
    auto* network = section(1, Symbol::Network, tr("Network"));
    field(network, tr("Connections"), ui->numberOfConnections);
    m_pq = field(network, tr("Post-quantum"));
    m_verified = field(network, tr("Identity verified"));
    field(network, tr("Protocol version"))->setText(QString::number(PROTOCOL_VERSION));
    auto* federation = section(2, Symbol::Shield, tr("Federation"));
    m_threshold = field(federation, tr("Threshold"));
    m_tip_signers = field(federation, tr("Tip signers"));
    m_roster = field(federation, tr("Roster commitment"));
    m_roster->setProperty("identifier", true);
    m_certificate = field(federation, tr("Certificate"));
    auto* client = section(3, Symbol::Clock, tr("Client"));
    field(client, tr("Version"), ui->clientVersion);
    field(client, tr("Started"), ui->startupTime);
    field(client, tr("Data directory"), ui->dataDir);
    field(client, tr("Memory pool"), ui->mempoolSize);

    auto* console = page(ui->tab_console);
    auto* tools = pageHeading(ui->tab_console, tr("Console"));
    tools->addWidget(ui->WalletSelector);
    for (auto* button : {ui->fontSmallerButton, ui->fontBiggerButton, ui->clearButton}) {
        tools->addWidget(button);
        button->show();
    }
    ui->WalletSelector->setAccessibleName(tr("Console wallet"));
    ui->fontSmallerButton->setAccessibleName(tr("Decrease console font size"));
    ui->fontBiggerButton->setAccessibleName(tr("Increase console font size"));
    ui->clearButton->setText(tr("Clear"));
    ui->clearButton->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_L));
    ui->clearButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto* shell = card(console);
    shell->setSpacing(16);
    auto* warning = label(tr("Only run commands you understand. A command can expose wallet data or send funds."), "warning");
    warning->setWordWrap(true);
    shell->addWidget(warning);
    shell->addWidget(ui->messagesWidget, 1);
    ui->messagesWidget->show();
    auto* prompt = new QHBoxLayout;
    prompt->addWidget(label("›_"));
    ui->lineEdit->setPlaceholderText(tr("Enter a command"));
    ui->lineEdit->show();
    prompt->addWidget(ui->lineEdit, 1);
    auto* run = new QPushButton(tr("Run"));
    run->setProperty("primary", true);
    connect(run, &QPushButton::clicked, this, &RPCConsole::on_lineEdit_returnPressed);
    prompt->addWidget(run);
    shell->addLayout(prompt);
    setTabOrder(ui->WalletSelector, ui->fontSmallerButton);
    setTabOrder(ui->fontSmallerButton, ui->fontBiggerButton);
    setTabOrder(ui->fontBiggerButton, ui->clearButton);
    setTabOrder(ui->clearButton, ui->messagesWidget);
    setTabOrder(ui->messagesWidget, ui->lineEdit);
    setTabOrder(ui->lineEdit, run);

    auto* traffic = page(ui->tab_nettraffic);
    auto* range = pageHeading(ui->tab_nettraffic, tr("Network Traffic"));
    range->addWidget(label(tr("Range"), "muted"));
    auto* duration = new QComboBox;
    duration->setAccessibleName(tr("Graph range"));
    for (int i = 1; i <= ui->sldGraphRange->maximum(); ++i) {
        duration->addItem(GUIUtil::formatDurationStr(std::chrono::minutes{5*i}));
    }
    duration->setCurrentIndex(ui->sldGraphRange->value() - 1);
    connect(duration, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) { ui->sldGraphRange->setValue(i + 1); });
    range->addWidget(duration);
    ui->btnClearTrafficGraph->setText(tr("Clear"));
    range->addWidget(ui->btnClearTrafficGraph);
    ui->btnClearTrafficGraph->show();
    ui->tab_nettraffic->setFocusProxy(duration);
    setTabOrder(duration, ui->btnClearTrafficGraph);
    auto* graph = card(traffic);
    auto* legend = new QHBoxLayout;
    legend->addWidget(label(tr("Transfer rate"), "heading"));
    legend->addWidget(label(tr("kB/s"), "muted"));
    legend->addStretch();
    legend->addWidget(label(tr("━━  Received"), "received"));
    ui->lblBytesIn->setProperty("received", true);
    legend->addWidget(ui->lblBytesIn);
    legend->addSpacing(16);
    legend->addWidget(label(tr("┄┄  Sent"), "sent"));
    ui->lblBytesOut->setProperty("sent", true);
    legend->addWidget(ui->lblBytesOut);
    graph->addLayout(legend);
    graph->addWidget(ui->trafficGraph, 1);
    ui->trafficGraph->setAccessibleName(tr("Transfer rate in kB/s, received solid, sent dashed"));
    ui->trafficGraph->show();
    field(graph, tr("Totals since startup"))->setText(QDateTime::fromSecsSinceEpoch(GetStartupTime(), Qt::UTC).toString("dd MMM yyyy · HH:mm 'UTC'"));
    graph->setStretch(1, 10);

    setupPeers();
    m_federation = new FederationTab(ui->tabWidget);
    ui->tabWidget->addTab(m_federation, tr("&Federation"));
    const Symbol symbols[]{Symbol::Block, Symbol::Transactions, Symbol::Connections, Symbol::People, Symbol::Shield};
    for (int i = 0; i < ui->tabWidget->count(); ++i) ui->tabWidget->setTabIcon(i, icon(symbols[i]));
}

void RPCConsole::refreshFederation()
{
    if (!clientModel || !m_federation) return;
    const auto tip = clientModel->getBestBlockHash();
    m_tip_signers->setText(ts.unknown);
    m_certificate->setText(ts.unknown);
    m_federation->updateSnapshot(tip, {});
    clientModel->requestSnapshot(this, [this, tip](interfaces::Node& node) {
        auto snapshot = node.getFederation();
        return [this, tip, snapshot = std::move(snapshot)] {
            if (!clientModel || tip != clientModel->getBestBlockHash() || !m_federation->updateSnapshot(tip, snapshot)) return;
            const auto roster = QString::fromStdString(snapshot.roster);
            m_roster->setText(roster.isEmpty() ? ts.unknown : Reliquiae::abbreviated(roster));
            m_roster->setToolTip(roster);
            m_threshold->setText(snapshot.members ? tr("%1 of %2 · hybrid").arg(snapshot.threshold).arg(snapshot.members) : ts.unknown);
            if (snapshot.blocks.empty()) return;
            const auto& block = snapshot.blocks.front();
            if (block.height == 0) {
                m_tip_signers->setText(tr("Genesis"));
                m_certificate->setText(tr("None"));
            } else if (block.certificate) {
                m_tip_signers->setText(tr("Slots %1").arg(Reliquiae::signerSlots(block.certificate->bitmap)));
                m_certificate->setText(tr("%1 bytes").arg(QLocale().toString(qulonglong(block.certificate->bytes))));
            }
        };
    });
}

void RPCConsole::setupPeers()
{
    using namespace Reliquiae;
    m_sessions = label(tr("Unknown"), "muted");
    pageHeading(ui->tab_peers, tr("Peers"))->addWidget(m_sessions);
    ui->splitter->setHandleWidth(18);
    ui->splitter->setChildrenCollapsible(false);
    ui->splitter->setStretchFactor(0, 1);
    ui->widget_1->setAttribute(Qt::WA_StyledBackground);
    ui->peersTabRightPanel->setAttribute(Qt::WA_StyledBackground);
    ui->verticalLayout_7->setContentsMargins(2, 10, 2, 12);
    auto* policy = label(tr("Classical peers are refused. This network requires X-Wing. A peer can use post-quantum transport without a verified identity."), "notice");
    policy->setWordWrap(true);
    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(18, 8, 18, 8);
    bottom->addWidget(policy);
    ui->verticalLayout_7->addLayout(bottom);
    ui->peerWidget->setShowGrid(false);
    ui->peerWidget->setAlternatingRowColors(false);
    ui->peerWidget->setAccessibleName(tr("Connected peers"));

    auto* panel = ui->verticalLayout_8;
    panel->setContentsMargins(18, 20, 18, 16);
    panel->setSpacing(10);
    panel->removeWidget(ui->peerHeading);
    auto* heading = new QHBoxLayout;
    ui->peerHeading->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui->peerHeading->setProperty("heading", true);
    heading->addWidget(ui->peerHeading, 1);
    m_identity = label({}, "strong");
    heading->addWidget(m_identity);
    panel->insertLayout(0, heading);
    m_endpoint = label({}, "identifier");
    panel->insertWidget(1, m_endpoint);
    panel->insertWidget(2, divider());
    auto* caption = new QHBoxLayout;
    caption->addWidget(label(tr("Identity commitment"), "muted"));
    caption->addStretch();
    m_copy_identity = new QPushButton(tr("Copy"));
    m_copy_identity->setAccessibleName(tr("Copy full identity commitment"));
    m_copy_identity->setProperty("link", true);
    connect(m_copy_identity, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(m_copy_identity->property("commitment").toString());
    });
    caption->addWidget(m_copy_identity);
    panel->insertLayout(3, caption);
    m_commitment = label({}, "identifier");
    panel->insertWidget(4, m_commitment);
    panel->insertWidget(5, divider());
    auto* disconnect = new QPushButton(tr("Disconnect"));
    panel->addWidget(disconnect);
    connect(disconnect, &QPushButton::clicked, this, &RPCConsole::disconnectSelectedNode);

    // Keep all the original fields in the scrollable pane, with the most
    // useful connection and synchronization data at the top.
    auto* grid = ui->gridLayout_2;
    grid->setContentsMargins(0, 0, 4, 0);
    grid->setVerticalSpacing(11);
    const QList<QLabel*> first{ui->peerConnectionType, ui->peerNetwork, ui->peerVersion, ui->peerConnTime,
                               ui->peerPingTime, ui->peerBytesSent, ui->peerBytesRecv, ui->peerCommonHeight};
    QList<QPair<QLabel*, QLabel*>> rows;
    for (int i = 0; i < grid->rowCount(); ++i) {
        auto* key = grid->itemAtPosition(i, 0);
        auto* value = grid->itemAtPosition(i, 1);
        if (!key || !value) continue;
        auto* title = qobject_cast<QLabel*>(key->widget());
        auto* text = qobject_cast<QLabel*>(value->widget());
        if (title && text) rows.append(qMakePair(title, text));
    }
    const auto rank = [&](QLabel* value) {
        const int index = first.indexOf(value);
        return index < 0 ? first.size() : index;
    };
    std::stable_sort(rows.begin(), rows.end(), [&](const auto& a, const auto& b) {
        return rank(a.second) < rank(b.second);
    });
    ui->peerConnectionTypeLabel->setText(tr("Connection"));
    ui->label_22->setText(tr("Connected"));
    ui->label_26->setText(tr("Ping"));
    ui->label_25->setText(tr("Synced"));
    for (int i = 0; i < rows.size(); ++i) {
        auto* key = rows[i].first;
        auto* value = rows[i].second;
        key->setProperty("muted", true);
        value->setProperty("strong", true);
        for (auto* item : {key, value}) {
            item->setMinimumWidth(0);
            item->setWordWrap(true);
            item->setIndent(0);
            item->setTextFormat(Qt::PlainText);
        }
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        grid->addWidget(key, i, 0);
        grid->addWidget(value, i, 1);
    }
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
}

void RPCConsole::updateSession(const CNodeStats& peer)
{
    ui->peerHeading->setText(tr("Peer %1").arg(peer.nodeid));
    const auto address = QString::fromStdString(peer.m_addr_name);
    m_endpoint->setText(Reliquiae::abbreviated(address));
    m_endpoint->setToolTip(address);
    const bool verified = PeerTableModel::ready(peer) && peer.pq_verified;
    m_identity->setText((verified ? "✓  " : "") + PeerTableModel::identity(peer));
    m_identity->setStyleSheet(verified ? QString("color: %1").arg(Reliquiae::success().name()) : QString());
    const auto commitment = QString::fromStdString(peer.pq_identity);
    m_commitment->setText(!PeerTableModel::ready(peer) ? tr("Pending") :
        commitment.isEmpty() ? ts.unknown : Reliquiae::abbreviated(commitment));
    m_copy_identity->setProperty("commitment", commitment);
    m_copy_identity->setEnabled(PeerTableModel::ready(peer) && !commitment.isEmpty());
    if (!PeerTableModel::ready(peer)) ui->peerVersion->setText(tr("Pending"));
    if (peer.cleanSubVer.empty()) ui->peerSubversion->setText(ts.unknown);
}
