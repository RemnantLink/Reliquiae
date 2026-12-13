// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/reliquiaestyle.h>
#include <qt/overviewpage.h>
#include <qt/forms/ui_overviewpage.h>

#include <qt/bitcoinunits.h>
#include <qt/clientmodel.h>
#include <qt/guiconstants.h>
#include <qt/guiutil.h>
#include <qt/optionsmodel.h>
#include <qt/platformstyle.h>
#include <qt/transactionfilterproxy.h>
#include <qt/transactionrecord.h>
#include <chainparams.h>
#include <QTimer>
#include <qt/transactionoverviewwidget.h>
#include <qt/transactiontablemodel.h>
#include <qt/walletmodel.h>

#include <policy/policy.h>

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QDateTime>
#include <QPainter>
#include <QStatusTipEvent>

#include <algorithm>
#include <map>

#define DECORATION_SIZE 54
#define NUM_ITEMS 5

Q_DECLARE_METATYPE(interfaces::WalletBalances)

class ProtectionPanel final : public QFrame
{
    QLabel *spends, *blocks, *connections, *identities;

public:
    explicit ProtectionPanel(OverviewPage* page)
    {
        using namespace Reliquiae;
        setObjectName("protectionPanel");
        setAccessibleName(tr("Protection"));
        setAccessibleDescription(tr("Spending and block signing policies, connection security and peer identities."));
        setProperty("card", true);
        auto* body = new QVBoxLayout(this);
        body->setSpacing(8);
        auto* heading = new QHBoxLayout;
        auto* shield = new QLabel;
        shield->setPixmap(icon(Symbol::Shield, accent()).pixmap(21));
        heading->addWidget(shield);
        heading->addWidget(label(tr("Protection"), "heading"), 1);
        auto* details = new QPushButton(tr("Details  ›"));
        details->setProperty("link", true);
        details->setAccessibleName(tr("Protection details"));
        connect(details, &QPushButton::clicked, page, &OverviewPage::detailsRequested);
        heading->addWidget(details);
        body->addLayout(heading);
        body->addWidget(divider());
        auto row = [body](Symbol symbol, const QString& name, const char* id) {
            auto* layout = new QHBoxLayout;
            auto* glyph = new QLabel;
            glyph->setPixmap(Reliquiae::icon(symbol).pixmap(16));
            layout->addWidget(glyph);
            layout->addWidget(label(name, "muted"), 1);
            auto* value = label(tr("Unknown"), "strong");
            value->setObjectName(id);
            value->setAccessibleName(name);
            layout->addWidget(value);
            body->addLayout(layout, 1);
            return value;
        };
        spends = row(Symbol::Pen, tr("Spends"), "spendPolicy");
        blocks = row(Symbol::Block, tr("Block signing"), "blockPolicy");
        connections = row(Symbol::Network, tr("Connections"), "transport");
        identities = row(Symbol::People, tr("Peer identities"), "identities");
        connections->setToolTip(tr("Classical peers are refused. X-Wing alone does not verify identity."));
    }

    void refresh(WalletModel* wallet, ClientModel* client)
    {
        const auto& policy = Params().GetConsensus().block_federation;
        blocks->setText(policy ? tr("Hybrid · %1 of %2").arg(policy->threshold).arg(policy->signers.size()) : tr("Unknown"));
        spends->setText(wallet && wallet->wallet().hybridEnabled() ? tr("Post-quantum hybrid") : tr("Unavailable"));
        const auto stats = client ? client->peerProtection() : std::nullopt;
        if (!stats || !stats->peers) {
            connections->setText(stats ? tr("No connections") : tr("Unknown"));
            identities->setText(stats ? tr("No peers") : tr("Unknown"));
        } else {
            connections->setText(stats->pending ? tr("%1 PQ · %2 pending").arg(stats->pq).arg(stats->pending) :
                                 stats->pq == stats->peers ? tr("X-Wing (post-quantum)") : tr("%1 of %2 PQ").arg(stats->pq).arg(stats->peers));
            identities->setText(stats->pending == stats->peers ? tr("Pending") : tr("%1 of %2 verified").arg(stats->verified).arg(stats->peers));
        }
        for (auto* value : {spends, blocks, connections, identities}) value->setAccessibleDescription(value->text());
    }
};

class RecentTransactions final : public TransactionFilterProxy
{
protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override
    {
        const auto index = sourceModel()->index(row, 0, parent);
        return index.data(TransactionTableModel::ActivityAmountRole).isValid() && TransactionFilterProxy::filterAcceptsRow(row, parent);
    }
};

class TxViewDelegate : public QAbstractItemDelegate
{
    Q_OBJECT
public:
    explicit TxViewDelegate(const PlatformStyle *_platformStyle, QObject *parent=nullptr):
        QAbstractItemDelegate(parent), unit(BitcoinUnits::BTC),
        platformStyle(_platformStyle)
    {
        connect(this, &TxViewDelegate::width_changed, this, &TxViewDelegate::sizeHintChanged);
    }

    inline void paint(QPainter *painter, const QStyleOptionViewItem &option,
                      const QModelIndex &index ) const override
    {
        painter->save();

        if (Reliquiae::active()) {
            paintActivity(*painter, option, index);
            painter->restore();
            return;
        }

        QIcon icon = qvariant_cast<QIcon>(index.data(TransactionTableModel::RawDecorationRole));
        QRect mainRect = option.rect;
        QRect decorationRect(mainRect.topLeft(), QSize(DECORATION_SIZE, DECORATION_SIZE));
        int xspace = DECORATION_SIZE + 8;
        int ypad = 6;
        int halfheight = (mainRect.height() - 2*ypad)/2;
        QRect amountRect(mainRect.left() + xspace, mainRect.top()+ypad, mainRect.width() - xspace, halfheight);
        QRect addressRect(mainRect.left() + xspace, mainRect.top()+ypad+halfheight, mainRect.width() - xspace, halfheight);
        icon = platformStyle->SingleColorIcon(icon);
        icon.paint(painter, decorationRect);

        QDateTime date = index.data(TransactionTableModel::DateRole).toDateTime();
        QString address = index.data(Qt::DisplayRole).toString();
        qint64 amount = index.data(TransactionTableModel::AmountRole).toLongLong();
        bool confirmed = index.data(TransactionTableModel::ConfirmedRole).toBool();
        QVariant value = index.data(Qt::ForegroundRole);
        QColor foreground = option.palette.color(QPalette::Text);
        if(value.canConvert<QBrush>())
        {
            QBrush brush = qvariant_cast<QBrush>(value);
            foreground = brush.color();
        }

        if (index.data(TransactionTableModel::WatchonlyRole).toBool()) {
            QIcon iconWatchonly = qvariant_cast<QIcon>(index.data(TransactionTableModel::WatchonlyDecorationRole));
            QRect watchonlyRect(addressRect.left(), addressRect.top(), 16, addressRect.height());
            iconWatchonly = platformStyle->TextColorIcon(iconWatchonly);
            iconWatchonly.paint(painter, watchonlyRect);
            addressRect.setLeft(addressRect.left() + watchonlyRect.width() + 5);
        }

        painter->setPen(foreground);
        QRect boundingRect;
        painter->drawText(addressRect, Qt::AlignLeft | Qt::AlignVCenter, address, &boundingRect);

        if(amount < 0)
        {
            foreground = COLOR_NEGATIVE;
        }
        else if(!confirmed)
        {
            foreground = COLOR_UNCONFIRMED;
        }
        else
        {
            foreground = option.palette.color(QPalette::Text);
        }
        painter->setPen(foreground);
        QString amountText = index.sibling(index.row(), TransactionTableModel::Amount).data(Qt::DisplayRole).toString();

        QRect amount_bounding_rect;
        painter->drawText(amountRect, Qt::AlignRight | Qt::AlignVCenter, amountText, &amount_bounding_rect);

        painter->setPen(option.palette.color(QPalette::Text));
        QRect date_bounding_rect;
        painter->drawText(amountRect, Qt::AlignLeft | Qt::AlignVCenter, GUIUtil::dateTimeStr(date), &date_bounding_rect);

        // 0.4*date_bounding_rect.width() is used to visually distinguish a date from an amount.
        const int minimum_width = 1.4 * date_bounding_rect.width() + amount_bounding_rect.width();
        const auto search = m_minimum_width.find(index.row());
        if (search == m_minimum_width.end() || search->second != minimum_width) {
            m_minimum_width[index.row()] = minimum_width;
            Q_EMIT width_changed(index);
        }

        painter->restore();
    }

    inline QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (Reliquiae::active()) {
            const int height = option.widget ? option.widget->height() : 0;
            return {1, std::max(59, height / 6)};
        }
        const auto search = m_minimum_width.find(index.row());
        const int minimum_text_width = search == m_minimum_width.end() ? 0 : search->second;
        return {DECORATION_SIZE + 8 + minimum_text_width, DECORATION_SIZE};
    }

    bool masked{false};
    int unit;

Q_SIGNALS:
    //! An intermediate signal for emitting from the `paint() const` member function.
    void width_changed(const QModelIndex& index) const;

private:
    void paintActivity(QPainter& p, const QStyleOptionViewItem& option, const QModelIndex& idx) const
    {
        using namespace Reliquiae;
        using Model = TransactionTableModel;
        const auto r = option.rect;
        const bool incoming = idx.data(Model::ActivityAmountRole).toLongLong() > 0;
        const auto ink = option.palette.color(QPalette::Text);
        const auto direction = incoming ? success() : accent();
        if (option.state & (QStyle::State_Selected | QStyle::State_MouseOver)) p.fillRect(r, tint(false));
        p.setPen(line());
        p.drawLine(r.topLeft(), r.topRight());
        p.setRenderHint(QPainter::Antialiasing);
        const QRect circle(r.x(), r.center().y() - 20, 40, 40);
        p.setPen(Qt::NoPen);
        p.setBrush(tint(incoming));
        p.drawEllipse(circle);
        icon(incoming ? Symbol::Receive : Symbol::Send, direction).paint(&p, circle.adjusted(9, 9, -9, -9));

        QString text = idx.data(Model::LabelRole).toString();
        if (text.isEmpty()) text = idx.data(Model::AddressRole).toString();
        if (text.isEmpty()) text = idx.sibling(idx.row(), Model::Type).data().toString();
        if (idx.data(Model::ActivityOutputsRole).toInt() > 1) text = tr("Multiple outputs");
        if (idx.data(Model::WatchonlyRole).toBool()) text = tr("Watch-only · %1").arg(text);
        const auto money = masked ? QStringLiteral("••••••") :
            (incoming ? "+" : "") + idx.data(Model::ActivityTextRole).toString();
        QString status;
        switch (idx.data(Model::StatusRole).toInt()) {
        case TransactionStatus::Confirmed:
        case TransactionStatus::Confirming: status = tr("Confirmed"); break;
        case TransactionStatus::Unconfirmed: status = tr("Pending"); break;
        case TransactionStatus::Immature: status = tr("Immature"); break;
        case TransactionStatus::Abandoned: status = tr("Abandoned"); break;
        case TransactionStatus::Conflicted: status = tr("Conflicted"); break;
        case TransactionStatus::NotAccepted: status = tr("Not accepted"); break;
        default: status = tr("Unknown");
        }
        auto font = option.font;
        font.setWeight(QFont::DemiBold);
        font.setPixelSize(16);
        p.setFont(font);
        QRect top(r.x() + 54, r.center().y() - 22, r.width() - 54, 22);
        p.setPen(incoming ? success() : ink);
        const int width = p.fontMetrics().horizontalAdvance(money);
        p.drawText(top, Qt::AlignRight | Qt::AlignVCenter, money);
        p.setPen(ink);
        font.setPixelSize(15);
        p.setFont(font);
        p.drawText(top, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(text, Qt::ElideMiddle, top.width() - width - 12));
        font.setPixelSize(13);
        font.setWeight(QFont::Normal);
        p.setFont(font);
        QRect bottom = top.translated(0, 23);
        p.setPen(muted());
        p.drawText(bottom, Qt::AlignLeft | Qt::AlignVCenter, idx.data(Model::DateRole).toDateTime().toString(tr("d MMM yyyy · HH:mm")));
        const bool done = idx.data(Model::ConfirmedRole).toBool();
        p.setPen(done ? success() : attention());
        p.drawText(bottom, Qt::AlignRight | Qt::AlignVCenter, status);
        icon(done ? Symbol::Synced : Symbol::Clock, p.pen().color()).paint(&p,
            QRect(bottom.right() - p.fontMetrics().horizontalAdvance(status) - 19, bottom.center().y() - 7, 14, 14));
    }

    const PlatformStyle* platformStyle;
    mutable std::map<int, int> m_minimum_width;
};

#include <qt/overviewpage.moc>

OverviewPage::OverviewPage(const PlatformStyle *platformStyle, QWidget *parent) :
    QWidget(parent),
    ui(new Ui::OverviewPage),
    clientModel(nullptr),
    walletModel(nullptr),
    m_platform_style{platformStyle},
    txdelegate(new TxViewDelegate(platformStyle, this))
{
    ui->setupUi(this);
    if (Reliquiae::active()) setupOverview();

    m_balances.balance[::policyAsset] = -1;

    // use a SingleColorIcon for the "out of sync warning" icon
    QIcon icon = m_platform_style->SingleColorIcon(QStringLiteral(":/icons/warning"));
    ui->labelTransactionsStatus->setIcon(icon);
    ui->labelWalletStatus->setIcon(icon);

    // Recent transactions
    ui->listTransactions->setItemDelegate(txdelegate);
    ui->listTransactions->setIconSize(QSize(DECORATION_SIZE, DECORATION_SIZE));
    ui->listTransactions->setMinimumHeight(NUM_ITEMS * (DECORATION_SIZE + 2));
    ui->listTransactions->setAttribute(Qt::WA_MacShowFocusRect, false);

    connect(ui->listTransactions, &TransactionOverviewWidget::clicked, this, &OverviewPage::handleTransactionClicked);

    // start with displaying the "out of sync" warnings
    showOutOfSyncWarning(true);
    connect(ui->labelWalletStatus, &QPushButton::clicked, this, &OverviewPage::outOfSyncWarningClicked);
    connect(ui->labelTransactionsStatus, &QPushButton::clicked, this, &OverviewPage::outOfSyncWarningClicked);
}

void OverviewPage::setupOverview()
{
    using namespace Reliquiae;
    auto* heading = pageHeading(this, tr("Overview"));
    privacyButton = new QPushButton(icon(Symbol::Eye), tr("Hide balances"));
    privacyButton->setProperty("flat", true);
    connect(privacyButton, &QPushButton::clicked, this, &OverviewPage::privacyRequested);
    heading->addWidget(privacyButton);

    ui->labelAlerts->setStyleSheet({});
    ui->labelWalletStatus->setToolTip(tr("The wallet is synchronizing with the Reliquiae test network."));
    ui->labelTransactionsStatus->setToolTip(ui->labelWalletStatus->toolTip());
    ui->frame->setProperty("card", true);
    ui->frame_2->setProperty("card", true);
    ui->horizontalLayout->addLayout(ui->verticalLayout_2->takeAt(1)->layout());
    ui->label_4->setProperty("heading", true);
    ui->verticalLayout->setSpacing(14);
    ui->label_5->setText(tr("Available balance"));
    ui->labelBalance->setAccessibleName(ui->label_5->text());
    ui->labelUnconfirmed->setAccessibleName(tr("Pending balance"));
    ui->labelTotal->setAccessibleName(tr("Total balance"));
    ui->labelImmature->setAccessibleName(tr("Immature balance"));
    ui->label_5->setProperty("muted", true);
    ui->labelBalanceText->hide();
    ui->labelPendingText->setText(tr("Pending"));
    ui->labelTotalText->setText(tr("Total"));
    ui->labelImmatureText->setText(tr("Immature"));
    for (auto* caption : {ui->labelPendingText, ui->labelTotalText, ui->labelImmatureText}) {
        caption->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    }
    for (auto* value : {ui->labelUnconfirmed, ui->labelTotal, ui->labelImmature}) {
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    }
    ui->line->hide();
    ui->gridLayout->removeItem(ui->horizontalSpacer_2);
    delete ui->horizontalSpacer_2;
    ui->gridLayout->setColumnStretch(1, 1);
    ui->gridLayout->addWidget(ui->labelBalance, 1, 0, 1, 2, Qt::AlignLeft);
    ui->gridLayout->setSpacing(7);
    ui->gridLayout->setRowStretch(1, 2);
    ui->gridLayout->setRowStretch(2, 1);
    ui->gridLayout->setRowStretch(5, 1);
    ui->verticalLayout_4->setSpacing(12);
    ui->scrollArea->setMinimumSize(0, 0);
    auto* contents = new QVBoxLayout(ui->scrollAreaWidgetContents);
    contents->setContentsMargins(0, 0, 0, 0);
    contents->addWidget(ui->gridLayout->parentWidget());
    ui->verticalLayout_4->setStretch(1, 1);
    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(12);
    auto* send = new QPushButton(icon(Symbol::Send, surface()), tr("Send"));
    send->setProperty("primary", true);
    auto* receive = new QPushButton(icon(Symbol::Receive), tr("Receive"));
    buttons->addWidget(send, 1);
    buttons->addWidget(receive, 1);
    connect(send, &QPushButton::clicked, this, &OverviewPage::sendRequested);
    connect(receive, &QPushButton::clicked, this, &OverviewPage::receiveRequested);
    ui->verticalLayout_4->addLayout(buttons);
    protection = new ProtectionPanel(this);
    ui->verticalLayout_2->addWidget(protection);
    ui->verticalLayout_2->setStretch(0, 119);
    ui->verticalLayout_2->setStretch(1, 100);
    auto* all = new QPushButton(tr("View all  →"));
    all->setProperty("link", true);
    ui->horizontalLayout_2->addWidget(all);
    connect(all, &QPushButton::clicked, this, &OverviewPage::historyRequested);
    ui->listTransactions->setAccessibleName(tr("Recent transactions"));
    ui->listTransactions->setAccessibleDescription(tr("Press Enter to locate the selected payment in transaction history."));
    setTabOrder(privacyButton, send);
    setTabOrder(send, receive);
    auto* details = protection->findChild<QPushButton*>();
    setTabOrder(receive, details);
    setTabOrder(details, all);
    setTabOrder(all, ui->listTransactions);
    setFocusProxy(privacyButton);
    ui->listTransactions->setResizeMode(QListView::Adjust);
    ui->listTransactions->setMouseTracking(true);
    ui->listTransactions->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    connect(ui->listTransactions, &QListView::activated, this, &OverviewPage::handleTransactionClicked);

    // Handshakes can finish without a connection-count or tip change.
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] { if (isVisible()) refreshProtection(); });
    timer->start(2000);
}

void OverviewPage::refreshProtection()
{
    if (protection) protection->refresh(walletModel, clientModel);
}

void OverviewPage::handleTransactionClicked(const QModelIndex &index)
{
    if(filter)
        Q_EMIT transactionClicked(filter->mapToSource(index));
}

void OverviewPage::setPrivacy(bool privacy)
{
    m_privacy = privacy;
    if (m_balances.balance[::policyAsset] != -1) {
        setBalance(m_balances);
    }

    if (privacyButton) {
        privacyButton->setText(privacy ? tr("Show balances") : tr("Hide balances"));
        txdelegate->masked = privacy;
        ui->listTransactions->viewport()->update();
        return;
    }
    ui->listTransactions->setVisible(!m_privacy);

    const QString status_tip = m_privacy ? tr("Privacy mode activated for the Overview tab. To unmask the values, uncheck Settings->Mask values.") : "";
    setStatusTip(status_tip);
    QStatusTipEvent event(status_tip);
    QApplication::sendEvent(this, &event);
}

OverviewPage::~OverviewPage()
{
    delete ui;
}

void OverviewPage::setBalance(const interfaces::WalletBalances& balances)
{
    int unit = walletModel->getOptionsModel()->getDisplayUnit();
    m_balances = balances;

    if (walletModel->wallet().isLegacy()) {
        if (walletModel->wallet().privateKeysDisabled()) {
            ui->labelBalance->setText(GUIUtil::formatMultiAssetAmount(balances.watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelUnconfirmed->setText(GUIUtil::formatMultiAssetAmount(balances.unconfirmed_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelImmature->setText(GUIUtil::formatMultiAssetAmount(balances.immature_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelTotal->setText(GUIUtil::formatMultiAssetAmount(balances.watch_only_balance + balances.unconfirmed_watch_only_balance + balances.immature_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
        } else {
            ui->labelBalance->setText(GUIUtil::formatMultiAssetAmount(balances.balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelUnconfirmed->setText(GUIUtil::formatMultiAssetAmount(balances.unconfirmed_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelImmature->setText(GUIUtil::formatMultiAssetAmount(balances.immature_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelTotal->setText(GUIUtil::formatMultiAssetAmount(balances.balance + balances.unconfirmed_balance + balances.immature_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelWatchAvailable->setText(GUIUtil::formatMultiAssetAmount(balances.watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelWatchPending->setText(GUIUtil::formatMultiAssetAmount(balances.unconfirmed_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelWatchImmature->setText(GUIUtil::formatMultiAssetAmount(balances.immature_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
            ui->labelWatchTotal->setText(GUIUtil::formatMultiAssetAmount(balances.watch_only_balance + balances.unconfirmed_watch_only_balance + balances.immature_watch_only_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
        }
    } else {
        ui->labelBalance->setText(GUIUtil::formatMultiAssetAmount(balances.balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
        ui->labelUnconfirmed->setText(GUIUtil::formatMultiAssetAmount(balances.unconfirmed_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
        ui->labelImmature->setText(GUIUtil::formatMultiAssetAmount(balances.immature_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
        ui->labelTotal->setText(GUIUtil::formatMultiAssetAmount(balances.balance + balances.unconfirmed_balance + balances.immature_balance, unit, BitcoinUnits::SeparatorStyle::ALWAYS, "\n"));
    }
    // only show immature (newly mined) balance if it's non-zero, so as not to complicate things
    // for the non-mining users
    bool showImmature = !!balances.immature_balance;
    bool showWatchOnlyImmature = !!balances.immature_watch_only_balance;

    // for symmetry reasons also show immature label when the watch-only one is shown
    ui->labelImmature->setVisible(showImmature || showWatchOnlyImmature);
    ui->labelImmatureText->setVisible(showImmature || showWatchOnlyImmature);
    ui->labelWatchImmature->setVisible(!walletModel->wallet().privateKeysDisabled() && showWatchOnlyImmature); // show watch-only immature balance

    if (protection) {
        for (auto* value : {ui->labelBalance, ui->labelUnconfirmed, ui->labelImmature, ui->labelTotal}) {
            value->setAccessibleDescription(m_privacy ? tr("Balance hidden") : value->text());
        }
        if (m_privacy) {
            for (auto* value : {ui->labelBalance, ui->labelUnconfirmed, ui->labelImmature, ui->labelTotal,
                                ui->labelWatchAvailable, ui->labelWatchPending, ui->labelWatchImmature, ui->labelWatchTotal}) {
                value->setText(QStringLiteral("••••••"));
            }
        } else {
            auto parts = ui->labelBalance->text().split('\n');
            const auto first = parts.takeFirst();
            const auto split = first.lastIndexOf(' ');
            QString text = first.left(split).toHtmlEscaped() + " <span style='font-size:20px;color:" + Reliquiae::muted().name() +
                           "'>" + first.mid(split + 1).toHtmlEscaped() + "</span>";
            for (const auto& asset : parts) text += "<br><span style='font-size:14px'>" + asset.toHtmlEscaped() + "</span>";
            ui->labelBalance->setText(text);
        }
    }

    // Resize the QScrollArea content widget
    QSize grid_size = ui->gridLayout->sizeHint();
    ui->scrollAreaWidgetContents->setMinimumSize(grid_size);
}

// show/hide watch-only labels
void OverviewPage::updateWatchOnlyLabels(bool showWatchOnly)
{
    ui->labelSpendable->setVisible(showWatchOnly);      // show spendable label (only when watch-only is active)
    ui->labelWatchonly->setVisible(showWatchOnly);      // show watch-only label
    ui->lineWatchBalance->setVisible(showWatchOnly);    // show watch-only balance separator line
    ui->labelWatchAvailable->setVisible(showWatchOnly); // show watch-only available balance
    ui->labelWatchPending->setVisible(showWatchOnly);   // show watch-only pending balance
    ui->labelWatchTotal->setVisible(showWatchOnly);     // show watch-only total balance

    if (!showWatchOnly)
        ui->labelWatchImmature->hide();
}

void OverviewPage::setClientModel(ClientModel *model)
{
    this->clientModel = model;
    if (protection && model) {
        connect(model, &ClientModel::numConnectionsChanged, this, &OverviewPage::refreshProtection);
        connect(model, &ClientModel::numBlocksChanged, this, &OverviewPage::refreshProtection);
    }
    refreshProtection();
    if (model) {
        // Show warning, for example if this is a prerelease version
        connect(model, &ClientModel::alertsChanged, this, &OverviewPage::updateAlerts);
        updateAlerts(model->getStatusBarWarnings());

        connect(model->getOptionsModel(), &OptionsModel::useEmbeddedMonospacedFontChanged, this, &OverviewPage::setMonospacedFont);
        setMonospacedFont(model->getOptionsModel()->getUseEmbeddedMonospacedFont());
    }
}

void OverviewPage::setWalletModel(WalletModel *model)
{
    this->walletModel = model;
    if (protection && model) connect(model, &WalletModel::canGetAddressesChanged, this, &OverviewPage::refreshProtection);
    refreshProtection();
    if(model && model->getOptionsModel())
    {
        // Set up transaction list
        if (protection) filter = std::make_unique<RecentTransactions>();
        else filter = std::make_unique<TransactionFilterProxy>();
        filter->setSourceModel(model->getTransactionTableModel());
        filter->setLimit(protection ? 6 : NUM_ITEMS);
        filter->setDynamicSortFilter(true);
        filter->setSortRole(Qt::EditRole);
        filter->setShowInactive(false);
        filter->sort(TransactionTableModel::Date, Qt::DescendingOrder);

        ui->listTransactions->setModel(filter.get());
        ui->listTransactions->setModelColumn(TransactionTableModel::ToAddress);

        // Keep up to date with wallet
        interfaces::Wallet& wallet = model->wallet();
        interfaces::WalletBalances balances = wallet.getBalances();
        setBalance(balances);
        connect(model, &WalletModel::balanceChanged, this, &OverviewPage::setBalance);

        connect(model->getOptionsModel(), &OptionsModel::displayUnitChanged, this, &OverviewPage::updateDisplayUnit);

        updateWatchOnlyLabels(wallet.haveWatchOnly() && !model->wallet().privateKeysDisabled());
        connect(model, &WalletModel::notifyWatchonlyChanged, [this](bool showWatchOnly) {
            updateWatchOnlyLabels(showWatchOnly && !walletModel->wallet().privateKeysDisabled());
        });
    }

    // update the display unit, to not use the default ("BTC")
    updateDisplayUnit();
}

void OverviewPage::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::PaletteChange) {
        QIcon icon = m_platform_style->SingleColorIcon(QStringLiteral(":/icons/warning"));
        ui->labelTransactionsStatus->setIcon(icon);
        ui->labelWalletStatus->setIcon(icon);
    }

    QWidget::changeEvent(e);
}

void OverviewPage::updateDisplayUnit()
{
    if(walletModel && walletModel->getOptionsModel())
    {
        if (m_balances.balance[::policyAsset] != -1) {
            setBalance(m_balances);
        }

        // Update txdelegate->unit with the current unit
        txdelegate->unit = walletModel->getOptionsModel()->getDisplayUnit();

        ui->listTransactions->update();
    }
}

void OverviewPage::updateAlerts(const QString &warnings)
{
    this->ui->labelAlerts->setVisible(!warnings.isEmpty());
    this->ui->labelAlerts->setText(warnings);
}

void OverviewPage::showOutOfSyncWarning(bool fShow)
{
    ui->labelWalletStatus->setVisible(fShow);
    ui->labelTransactionsStatus->setVisible(fShow);
}

void OverviewPage::setMonospacedFont(bool use_embedded_font)
{
    if (protection) return;
    QFont f = GUIUtil::fixedPitchFont(use_embedded_font);
    f.setWeight(QFont::Bold);
    ui->labelBalance->setFont(f);
    ui->labelUnconfirmed->setFont(f);
    ui->labelImmature->setFont(f);
    ui->labelTotal->setFont(f);
    ui->labelWatchAvailable->setFont(f);
    ui->labelWatchPending->setFont(f);
    ui->labelWatchImmature->setFont(f);
    ui->labelWatchTotal->setFont(f);
}
