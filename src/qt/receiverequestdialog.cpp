// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/receiverequestdialog.h>
#include <qt/forms/ui_receiverequestdialog.h>

#include <qt/bitcoinunits.h>
#include <qt/guiutil.h>
#include <qt/optionsmodel.h>
#include <qt/qrimagewidget.h>
#include <qt/reliquiaestyle.h>
#include <qt/recentrequeststablemodel.h>
#include <chainparams.h>
#include <qt/walletmodel.h>

#include <QDialog>
#include <QString>

#if defined(HAVE_CONFIG_H)
#include <config/bitcoin-config.h> /* for USE_QRCODE */
#endif

ReceiveRequestDialog::ReceiveRequestDialog(QWidget *parent) :
    QDialog(parent, GUIUtil::dialog_flags),
    ui(new Ui::ReceiveRequestDialog),
    model(nullptr)
{
    ui->setupUi(this);

    ui->btnCopyURI->setVisible(false);

    GUIUtil::handleCloseWindowShortcut(this);
}

ReceiveRequestDialog::~ReceiveRequestDialog()
{
    delete ui;
}

void ReceiveRequestDialog::setModel(WalletModel *_model)
{
    this->model = _model;

    if (_model)
        connect(_model->getOptionsModel(), &OptionsModel::displayUnitChanged, this, &ReceiveRequestDialog::updateDisplayUnit);

    // update the display unit if necessary
    update();
}

void ReceiveRequestDialog::setInfo(const SendCoinsRecipient &_info)
{
    this->info = _info;
    setWindowTitle(tr("Request payment to %1").arg(info.label.isEmpty() ? info.address : info.label));
    const bool pqtest = Params().GetConsensus().hybrid_spends;
    if (pqtest) {
        using namespace Reliquiae;
        const bool hybrid = RecentRequestsTableModel::isHybridAddress(info.address);
        delete ui->gridLayout;
        for (auto* child : findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) child->hide();
        auto* body = paymentSheet(this, tr("Receiving address"), true);
        auto* row = new QHBoxLayout;
        row->setSpacing(24);
        ui->qr_code->setFixedSize(170, 170);
        ui->qr_code->setContentsMargins(3, 3, 3, 3);
        ui->qr_code->setAlignment(Qt::AlignCenter);
        ui->qr_code->setAccessibleName(tr("Receiving address QR code"));
        ui->qr_code->setAccessibleDescription(info.address);
        ui->qr_code->setFocusPolicy(Qt::StrongFocus);
        ui->qr_code->show();
        row->addWidget(ui->qr_code);
        auto* details = new QVBoxLayout;
        details->setSpacing(10);
        details->addStretch();
        ui->label_content->setTextFormat(Qt::PlainText);
        ui->label_content->setProperty("heading", true);
        ui->label_content->setWordWrap(true);
        ui->label_content->show();
        details->addWidget(ui->label_content);
        details->addWidget(label(hybrid ? tr("Hybrid (Schnorr + ML-DSA-65)") : tr("Unknown address type")));
        if (hybrid) details->addWidget(label(tr("pqh · v3 · Bech32m"), "tag"), 0, Qt::AlignLeft);
        details->addStretch();
        row->addLayout(details, 1);
        body->addLayout(row);
        body->addWidget(addressBox(ui->address_content, tr("Receiving address")));
        ui->address_content->show();
        auto* note = label(hybrid ? tr("ⓘ   Use this address only on this test network. A spend needs both signatures.") :
                                    tr("This request is not a native hybrid v3 address on this network."), "notice");
        note->setWordWrap(true);
        body->addWidget(note);
        body->addWidget(divider());
        auto* buttons = new QHBoxLayout;
        buttons->addStretch();
        buttons->addWidget(ui->btnVerify);
        ui->buttonBox->button(QDialogButtonBox::Ok)->setText(tr("Close"));
        buttons->addWidget(ui->buttonBox);
        ui->buttonBox->show();
        ui->btnCopyAddress->setText(tr("Copy &address"));
        ui->btnCopyAddress->setProperty("primary", true);
        buttons->addWidget(ui->btnCopyAddress);
        ui->btnCopyAddress->show();
        body->addLayout(buttons);
    }

#ifdef USE_QRCODE
    if (ui->qr_code->setQR(pqtest ? info.address : GUIUtil::formatBitcoinURI(info), pqtest ? QString() : info.address)) {
        connect(ui->btnSaveAs, &QPushButton::clicked, ui->qr_code, &QRImageWidget::saveImage);
    } else {
        ui->btnSaveAs->setEnabled(false);
    }
#else
    ui->btnSaveAs->hide();
    ui->qr_code->hide();
#endif

    ui->address_content->setText(info.address);
    if (pqtest) ui->address_content->setAccessibleDescription(info.address);

    if (!info.amount) {
        ui->amount_tag->hide();
        ui->amount_content->hide();
    } // Amount is set in updateDisplayUnit() slot.
    updateDisplayUnit();

    if (!info.label.isEmpty()) {
        ui->label_content->setText(info.label);
    } else {
        ui->label_tag->hide();
        ui->label_content->hide();
    }

    if (!info.message.isEmpty()) {
        ui->message_content->setText(info.message);
    } else {
        ui->message_tag->hide();
        ui->message_content->hide();
    }

    if (!model->getWalletName().isEmpty()) {
        ui->wallet_content->setText(model->getWalletName());
    } else {
        ui->wallet_tag->hide();
        ui->wallet_content->hide();
    }

    ui->btnVerify->setVisible(model->wallet().hasExternalSigner());

    connect(ui->btnVerify, &QPushButton::clicked, [this] {
        model->displayAddress(info.address.toStdString());
    });
}

void ReceiveRequestDialog::updateDisplayUnit()
{
    if (!model) return;
    ui->amount_content->setText(BitcoinUnits::formatWithUnit(model->getOptionsModel()->getDisplayUnit(), info.amount));
}

void ReceiveRequestDialog::on_btnCopyURI_clicked()
{
    GUIUtil::setClipboard(GUIUtil::formatBitcoinURI(info));
}

void ReceiveRequestDialog::on_btnCopyAddress_clicked()
{
    GUIUtil::setClipboard(info.address);
}
