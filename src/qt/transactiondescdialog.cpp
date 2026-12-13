// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/transactiondescdialog.h>
#include <qt/forms/ui_transactiondescdialog.h>

#include <qt/guiutil.h>
#include <qt/reliquiaestyle.h>
#include <qt/transactiondesc.h>
#include <qt/transactionrecord.h>
#include <qt/transactiontablemodel.h>

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QLabel>
#include <QModelIndex>
#include <QPushButton>
#include <QScrollArea>
#include <QTableView>
#include <QVBoxLayout>

TransactionDescDialog::TransactionDescDialog(const QModelIndex &idx, QWidget *parent) :
    QDialog(parent, GUIUtil::dialog_flags),
    ui(new Ui::TransactionDescDialog)
{
    GUIUtil::handleCloseWindowShortcut(this);
    if (Reliquiae::active()) {
        setupDetails(idx);
        return;
    }
    ui->setupUi(this);
    setWindowTitle(tr("Details for %1").arg(idx.data(TransactionTableModel::TxHashRole).toString()));
    QString desc = idx.data(TransactionTableModel::LongDescriptionRole).toString();
    ui->detailText->setHtml(desc);
}

TransactionDescDialog::~TransactionDescDialog()
{
    delete ui;
}

void TransactionDescDialog::setupDetails(const QModelIndex& idx)
{
    using namespace Reliquiae;
    using M = TransactionTableModel;
    setObjectName("transactionDetail");
    auto* body = paymentSheet(this, tr("Transaction details"), false);
    const QPersistentModelIndex row(idx);
    const auto id = idx.data(M::TxHashRole).toString();
    const auto* table = parentWidget() ? parentWidget()->findChild<QTableView*>("transactionView") : nullptr;
    const bool masked = table && table->isColumnHidden(M::Amount);
    auto* area = new QScrollArea;
    auto* content = new QWidget;
    content->setObjectName("reviewRecipients");
    auto* fields = new QVBoxLayout(content);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setSpacing(15);
    auto add = [](QVBoxLayout* layout, const QString& caption, const QString& text = {}) {
        auto* line = new QHBoxLayout;
        line->addWidget(label(caption, "muted"));
        auto* value = label(text, "strong");
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        value->setAccessibleName(caption);
        value->setAccessibleDescription(text);
        line->addWidget(value, 1);
        layout->addLayout(line);
        return value;
    };
    auto* summary = new QHBoxLayout;
    auto* name = label(idx.sibling(idx.row(), M::ToAddress).data().toString(), "heading");
    name->setToolTip(name->text());
    name->setText(name->fontMetrics().elidedText(name->text(), Qt::ElideMiddle, 241));
    summary->addWidget(name, 1);
    const auto amount = idx.data(M::HistoryTextRole).toString();
    auto* total = label(masked ? "••••" : amount, "heading");
    total->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    summary->addWidget(total);
    fields->addLayout(summary);
    fields->addSpacing(6);
    add(fields, tr("Date"), idx.data(M::DateRole).toDateTime().toUTC().toString("dd MMM yyyy · HH:mm 'UTC'"));
    auto* confirmations = add(fields, tr("Confirmations"));
    confirmations->setObjectName("confirmationCount");
    add(fields, tr("Transaction ID"), abbreviated(id))->setToolTip(id);
    auto* type = add(fields, tr("Input type"));
    auto* witness = add(fields, tr("Input witness"));
    auto* inputs = label({}, "muted");
    fields->addWidget(inputs);
    if (!masked && idx.data(M::AmountRole).toLongLong() < 0 && idx.data(M::TypeRole).toInt() != TransactionRecord::Fee) {
        auto sent = idx.data(M::FormattedAmountRole).toString();
        if (sent.startsWith('-')) sent.remove(0, 1);
        add(fields, tr("Amount sent"), sent);
    }
    auto* fee = add(fields, tr("Network fee"));
    fields->addSpacing(8);
    auto* box = new QFrame;
    box->setObjectName("certificate");
    auto* certificate = new QVBoxLayout(box);
    certificate->setContentsMargins(16, 16, 16, 16);
    certificate->setSpacing(12);
    certificate->addWidget(label(tr("Federation certificate"), "heading"));
    auto* height = add(certificate, tr("Signing block"));
    auto* signers = add(certificate, tr("Signers"));
    auto* pair = add(certificate, tr("Per signer"));
    fields->addWidget(box);
    fields->addStretch();
    auto refresh = [=] {
        if (!row.isValid() || row.data(M::TxHashRole).toString() != id) {
            reject();
            return;
        }
        const auto facts = row.data(M::FactsRole).value<TransactionDesc::Facts>();
        const QModelIndex current = row;
        const bool confirmed = row.data(M::DepthRole).toLongLong() > 0;
        confirmations->setText((confirmed ? "✓  " : "") + current.sibling(row.row(), M::Confirmations).data().toString());
        confirmations->setStyleSheet(QString("color: %1").arg((confirmed ? success() : attention()).name()));
        type->setText(facts.type == TransactionDesc::Input::Hybrid ? tr("Hybrid (Schnorr + ML-DSA-65)") : TransactionDesc::inputName(facts.type));
        const auto unavailable = tr("Unavailable");
        witness->setText(facts.witness ? tr("%1 bytes · %2-byte stack").arg(QLocale().toString(*facts.witness), QLocale().toString(facts.stack)) : unavailable);
        inputs->setVisible(facts.inputs.size() > 1);
        QStringList lines;
        for (int i = 0; i < facts.inputs.size(); ++i) lines << tr("Input %1    %2").arg(i + 1).arg(facts.inputs[i]);
        inputs->setText(lines.join("\n"));
        fee->setText(masked ? "••••" : facts.fee.isEmpty() ? unavailable : facts.fee);
        fee->setWordWrap(true);
        const auto missing = current.sibling(row.row(), M::Signers).data().toString();
        height->setToolTip(row.data(M::BlockHashRole).toString());
        height->setText(facts.height >= 0 ? QLocale().toString(facts.height) : missing);
        signers->setText(facts.bitmap ? tr("3 of 4 · slots %1").arg(signerSlots(facts.bitmap)) : missing);
        pair->setText(facts.bitmap ? tr("Schnorr + ML-DSA-65 · both verified") : missing);
        for (auto* value : {confirmations, type, witness, fee, height, signers, pair}) {
            value->setAccessibleDescription(value->text());
        }
    };
    connect(idx.model(), &QAbstractItemModel::dataChanged, this, refresh);
    connect(idx.model(), &QAbstractItemModel::rowsRemoved, this, refresh);
    connect(idx.model(), &QAbstractItemModel::modelReset, this, &QDialog::reject);
    refresh();
    area->setWidget(content);
    area->setWidgetResizable(true);
    body->addWidget(area, 1);
    body->addWidget(divider());
    auto* buttons = new QHBoxLayout;
    buttons->addStretch();
    auto* close = new QPushButton(tr("Close"));
    close->setDefault(true);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(close);
    auto* copy = new QPushButton(tr("Copy transaction ID"));
    copy->setProperty("primary", true);
    connect(copy, &QPushButton::clicked, this, [id] { QApplication::clipboard()->setText(id); });
    buttons->addWidget(copy);
    body->addLayout(buttons);
    resize(630, 624);
}
