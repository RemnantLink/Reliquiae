// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include <config/bitcoin-config.h>
#endif

#include <qt/sendcoinsentry.h>
#include <qt/forms/ui_sendcoinsentry.h>

#include <qt/addressbookpage.h>
#include <qt/addresstablemodel.h>
#include <qt/guiutil.h>
#include <qt/optionsmodel.h>
#include <qt/reliquiaestyle.h>
#include <qt/platformstyle.h>
#include <qt/walletmodel.h>

#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>

#include <policy/policy.h>
#include <chainparams.h>

SendCoinsEntry::SendCoinsEntry(const PlatformStyle *_platformStyle, QWidget *parent) :
    QStackedWidget(parent),
    ui(new Ui::SendCoinsEntry),
    model(nullptr),
    platformStyle(_platformStyle)
{
    ui->setupUi(this);

    ui->addressBookButton->setIcon(platformStyle->SingleColorIcon(":/icons/address-book"));
    ui->pasteButton->setIcon(platformStyle->SingleColorIcon(":/icons/editpaste"));
    ui->deleteButton->setIcon(platformStyle->SingleColorIcon(":/icons/remove"));
    ui->deleteButton_is->setIcon(platformStyle->SingleColorIcon(":/icons/remove"));
    ui->deleteButton_s->setIcon(platformStyle->SingleColorIcon(":/icons/remove"));

    setCurrentWidget(ui->SendCoins);

    if (platformStyle->getUseExtraSpacing())
        ui->payToLayout->setSpacing(4);

    // normal bitcoin address field
    GUIUtil::setupAddressWidget(ui->payTo, this);
    // just a label for displaying bitcoin address(es)
    ui->payTo_is->setFont(GUIUtil::fixedPitchFont());

    if (Reliquiae::active()) {
        ui->payTo->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        ui->payTo->setToolTip(tr("The recipient’s address on this test network"));
        ui->payToLabel->setText(tr("Pay &to"));
        ui->labellLabel->setText(tr("&Label"));
        ui->amountLabel->setText(tr("A&mount"));
        for (auto* caption : {ui->payToLabel, ui->labellLabel, ui->amountLabel}) {
            caption->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        }
        ui->gridLayout->setColumnMinimumWidth(0, 146);
        ui->gridLayout->setContentsMargins(0, 0, 0, 0);
        ui->gridLayout->setVerticalSpacing(13);
        ui->payToLayout->setSpacing(10);
        ui->addressBookButton->setText(tr("Address book"));
        ui->addressBookButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        setFocusProxy(ui->payTo);
        ui->payTo->setAccessibleName(tr("Recipient address"));
        ui->addAsLabel->setAccessibleName(tr("Recipient label"));
        ui->pasteButton->setAccessibleName(tr("Paste address"));
        ui->deleteButton->setAccessibleName(tr("Remove recipient"));
        ui->useAvailableBalanceButton->setText(tr("Use available"));
        ui->useAvailableBalanceButton->setProperty("link", true);
        ui->checkboxSubtractFeeFromAmount->setToolTip(tr("Split the network fee between the selected recipients."));
        ui->line->hide();
        m_error = Reliquiae::label({});
        m_error->setObjectName("errorMessage");
        m_error->setWordWrap(true);
        m_error->hide();
        ui->gridLayout->addWidget(m_error, 5, 1);
        connect(ui->payTo, &QLineEdit::textChanged, m_error, &QWidget::hide);
        connect(ui->payAmount, &BitcoinAmountField::valueChanged, m_error, &QWidget::hide);
        actions = new QHBoxLayout;
        ui->gridLayout->addLayout(actions, 4, 1);
        actions->addWidget(ui->checkboxSubtractFeeFromAmount);
        actions->setSpacing(20);
        actions->addStretch();
        ui->horizontalLayoutAmount->addStretch();
        ui->horizontalLayoutAmount->setStretch(1, 0);
        ui->payAmount->setMinimumWidth(310);
    }

    // Connect signals
    connect(ui->payAmount, &BitcoinAmountField::valueChanged, this, &SendCoinsEntry::payAmountChanged);
    connect(ui->checkboxSubtractFeeFromAmount, &QCheckBox::toggled, this, &SendCoinsEntry::subtractFeeFromAmountChanged);
    connect(ui->payAmount, &BitcoinAmountField::valueChanged, this, &SendCoinsEntry::payAmountChangedInternal);
    connect(ui->deleteButton, &QPushButton::clicked, this, &SendCoinsEntry::deleteClicked);
    connect(ui->deleteButton_is, &QPushButton::clicked, this, &SendCoinsEntry::deleteClicked);
    connect(ui->deleteButton_s, &QPushButton::clicked, this, &SendCoinsEntry::deleteClicked);
    connect(ui->useAvailableBalanceButton, &QPushButton::clicked, this, &SendCoinsEntry::useAvailableBalanceClicked);
}

void SendCoinsEntry::setRecipientActions(QPushButton* add, bool removable)
{
    if (!actions) return;
    if (add && actions->indexOf(add) < 0) actions->insertWidget(1, add);
    ui->deleteButton->setVisible(removable);
}

SendCoinsEntry::~SendCoinsEntry()
{
    delete ui;
}

void SendCoinsEntry::on_pasteButton_clicked()
{
    // Paste text from clipboard into recipient field
    ui->payTo->setText(QApplication::clipboard()->text());
}

void SendCoinsEntry::on_addressBookButton_clicked()
{
    if(!model)
        return;
    AddressBookPage dlg(platformStyle, AddressBookPage::ForSelection, AddressBookPage::SendingTab, this);
    dlg.setModel(model->getAddressTableModel());
    if(dlg.exec())
    {
        ui->payTo->setText(dlg.getReturnValue());
        ui->payAmount->setFocus();
    }
}

void SendCoinsEntry::on_payTo_textChanged(const QString &address)
{
    updateLabel(address);
    Q_EMIT addressChanged();
}

void SendCoinsEntry::setModel(WalletModel *_model)
{
    this->model = _model;

    if (_model && _model->getOptionsModel()) {
        if (Reliquiae::active()) {
            auto set_font = [this](bool embedded) { ui->payTo->setFont(GUIUtil::fixedPitchFont(embedded)); };
            set_font(_model->getOptionsModel()->getUseEmbeddedMonospacedFont());
            connect(_model->getOptionsModel(), &OptionsModel::useEmbeddedMonospacedFontChanged, this, set_font);
        }
        connect(_model->getOptionsModel(), &OptionsModel::displayUnitChanged, this, &SendCoinsEntry::updateDisplayUnit);
        connect(_model, &WalletModel::assetTypesChanged, this, &SendCoinsEntry::updateAssetTypes);
    }

    clear();
}

void SendCoinsEntry::clear()
{
    // clear UI elements for normal payment
    ui->payTo->clear();
    ui->addAsLabel->clear();
    ui->payAmount->clear();
    if (model && model->getOptionsModel()) {
        ui->checkboxSubtractFeeFromAmount->setChecked(model->getOptionsModel()->getSubFeeFromAmount());
    }
    ui->messageTextLabel->clear();
    ui->messageTextLabel->hide();
    ui->messageLabel->hide();
    // clear UI elements for unauthenticated payment request
    ui->payTo_is->clear();
    ui->memoTextLabel_is->clear();
    ui->payAmount_is->clear();
    // clear UI elements for authenticated payment request
    ui->payTo_s->clear();
    ui->memoTextLabel_s->clear();
    ui->payAmount_s->clear();

    // update the display unit, to not use the default ("BTC")
    updateAssetTypes();
    updateDisplayUnit();
}

void SendCoinsEntry::payAmountChangedInternal()
{
    const auto send_assets = ui->payAmount->fullValue();
    if (send_assets.first == Params().GetConsensus().pegged_asset) {
        ui->checkboxSubtractFeeFromAmount->setEnabled(true);
    } else {
        ui->checkboxSubtractFeeFromAmount->setCheckState(Qt::Unchecked);
        ui->checkboxSubtractFeeFromAmount->setEnabled(false);
    }
}

void SendCoinsEntry::checkSubtractFeeFromAmount()
{
    ui->checkboxSubtractFeeFromAmount->setChecked(true);
}

void SendCoinsEntry::deleteClicked()
{
    Q_EMIT removeEntry(this);
}

void SendCoinsEntry::useAvailableBalanceClicked()
{
    Q_EMIT useAvailableBalance(this);
}

bool SendCoinsEntry::validate(interfaces::Node& node)
{
    if (!model)
        return false;

    // Check input validity
    bool retval = true;

    const bool valid_address = model->validateAddress(ui->payTo->text());
    if (!valid_address)
    {
        ui->payTo->setValid(false);
        retval = false;
    }

    if (!ui->payAmount->validate())
    {
        retval = false;
    }

    // Sending a zero amount is invalid
    const auto send_assets = ui->payAmount->fullValue(nullptr);
    if (send_assets.second <= 0)
    {
        ui->payAmount->setValid(false);
        retval = false;
    }

    // Reject dust outputs:
    if (retval && send_assets.first == ::policyAsset && GUIUtil::isDust(node, ui->payTo->text(), ui->payAmount->value())) {
        ui->payAmount->setValid(false);
        retval = false;
    }

    if (m_error && !retval) {
        const auto error = !valid_address ?
            tr("Enter a valid recipient address for this network.") : tr("Enter a valid amount above the dust limit.");
        m_error->setText(error);
        m_error->show();
    }
    return retval;
}

SendAssetsRecipient SendCoinsEntry::getValue()
{
    auto result = recipient;
    result.address = ui->payTo->text();
    result.label = ui->addAsLabel->text();
    std::tie(result.asset, result.asset_amount) = ui->payAmount->fullValue();
    result.message = ui->messageTextLabel->text();
    result.fSubtractFeeFromAmount = (ui->checkboxSubtractFeeFromAmount->checkState() == Qt::Checked);

    return result;
}

QWidget *SendCoinsEntry::setupTabChain(QWidget *prev)
{
    if (prev) QWidget::setTabOrder(prev, ui->payTo);
    if (actions) {
        setTabOrder(ui->payTo, ui->addressBookButton);
        setTabOrder(ui->addressBookButton, ui->pasteButton);
        setTabOrder(ui->pasteButton, ui->deleteButton);
        setTabOrder(ui->deleteButton, ui->addAsLabel);
        auto* last = ui->payAmount->setupTabChain(ui->addAsLabel);
        setTabOrder(last, ui->useAvailableBalanceButton);
        setTabOrder(ui->useAvailableBalanceButton, ui->checkboxSubtractFeeFromAmount);
        return ui->checkboxSubtractFeeFromAmount;
    }
    QWidget::setTabOrder(ui->payTo, ui->addAsLabel);
    QWidget *w = ui->payAmount->setupTabChain(ui->addAsLabel);
    QWidget::setTabOrder(w, ui->checkboxSubtractFeeFromAmount);
    QWidget::setTabOrder(ui->checkboxSubtractFeeFromAmount, ui->addressBookButton);
    QWidget::setTabOrder(ui->addressBookButton, ui->pasteButton);
    QWidget::setTabOrder(ui->pasteButton, ui->deleteButton);
    return ui->deleteButton;
}

void SendCoinsEntry::setValue(const SendAssetsRecipient &value)
{
    recipient = value;
    {
        // message
        ui->messageTextLabel->setText(recipient.message);
        ui->messageTextLabel->setVisible(!recipient.message.isEmpty());
        ui->messageLabel->setVisible(!recipient.message.isEmpty());

        ui->addAsLabel->clear();
        ui->payTo->setText(recipient.address); // this may set a label from addressbook
        if (!value.label.isEmpty()) // if a label had been set from the addressbook, don't overwrite with an empty label
            ui->addAsLabel->setText(value.label);
        ui->payAmount->setFullValue(value.asset, value.asset_amount);
    }
}

void SendCoinsEntry::setAddress(const QString &address)
{
    ui->payTo->setText(address);
    ui->payAmount->setFocus();
}

void SendCoinsEntry::setAmount(const CAmount &amount)
{
    ui->payAmount->setValue(amount);
}

bool SendCoinsEntry::isClear()
{
    return ui->payTo->text().isEmpty() && ui->payTo_is->text().isEmpty() && ui->payTo_s->text().isEmpty();
}

void SendCoinsEntry::setFocus()
{
    ui->payTo->setFocus();
}

void SendCoinsEntry::updateAssetTypes()
{
    if (model) {
        ui->payAmount->setAllowedAssets(model->getAssetTypes());
    }
}

void SendCoinsEntry::updateDisplayUnit()
{
    if(model && model->getOptionsModel())
    {
        // Update payAmount with the current unit
        ui->payAmount->setDisplayUnit(model->getOptionsModel()->getDisplayUnit());
        ui->payAmount_is->setDisplayUnit(model->getOptionsModel()->getDisplayUnit());
        ui->payAmount_s->setDisplayUnit(model->getOptionsModel()->getDisplayUnit());
    }
}

void SendCoinsEntry::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::PaletteChange) {
        ui->addressBookButton->setIcon(platformStyle->SingleColorIcon(QStringLiteral(":/icons/address-book")));
        ui->pasteButton->setIcon(platformStyle->SingleColorIcon(QStringLiteral(":/icons/editpaste")));
        ui->deleteButton->setIcon(platformStyle->SingleColorIcon(QStringLiteral(":/icons/remove")));
        ui->deleteButton_is->setIcon(platformStyle->SingleColorIcon(QStringLiteral(":/icons/remove")));
        ui->deleteButton_s->setIcon(platformStyle->SingleColorIcon(QStringLiteral(":/icons/remove")));
    }

    QStackedWidget::changeEvent(e);
}

bool SendCoinsEntry::updateLabel(const QString &address)
{
    if(!model)
        return false;

    // Fill in label from address book, if address has an associated label
    QString associatedLabel = model->getAddressTableModel()->labelForAddress(address);
    if(!associatedLabel.isEmpty())
    {
        ui->addAsLabel->setText(associatedLabel);
        return true;
    }

    return false;
}
