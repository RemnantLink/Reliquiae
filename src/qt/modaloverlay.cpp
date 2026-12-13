// Copyright (c) 2016-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/modaloverlay.h>
#include <qt/reliquiaestyle.h>
#include <qt/forms/ui_modaloverlay.h>

#include <chainparams.h>
#include <qt/guiutil.h>

#include <QApplication>
#include <QEasingCurve>
#include <QProgressBar>
#include <QPropertyAnimation>
#include <QResizeEvent>

ModalOverlay::ModalOverlay(bool enable_wallet, QWidget *parent) :
QWidget(parent),
ui(new Ui::ModalOverlay),
bestHeaderHeight(0),
bestHeaderDate(QDateTime()),
layerIsVisible(false),
userClosed(false)
{
    ui->setupUi(this);
    if (Reliquiae::active()) setupProgress(enable_wallet);
    m_sample_clock.start();
    connect(ui->closeButton, &QPushButton::clicked, this, &ModalOverlay::closeClicked);
    if (parent) {
        parent->installEventFilter(this);
        raise();
    }

    blockProcessTime.clear();
    setVisible(false);
    if (!enable_wallet && !m_progress) {
        ui->infoText->setVisible(false);
        ui->infoTextStrong->setText(tr("%1 is currently syncing.  It will download headers and blocks from peers and validate them until reaching the tip of the block chain.").arg(Reliquiae::productName()));
    }

    m_animation.setTargetObject(this);
    m_animation.setPropertyName("pos");
    m_animation.setDuration(300 /* ms */);
    m_animation.setEasingCurve(QEasingCurve::OutQuad);
}

void ModalOverlay::setupProgress(bool enable_wallet)
{
    ui->bgWidget->setStyleSheet({});
    ui->contentWidget->setStyleSheet({});
    ui->verticalLayoutMain->setContentsMargins(0, 0, 0, 0);
    ui->verticalLayoutMain->setAlignment(ui->contentWidget, Qt::AlignCenter);
    ui->contentWidget->setMinimumSize(630, 470);
    delete ui->verticalLayoutSub;
    ui->warningIcon->hide();
    ui->infoText->hide();
    ui->infoTextStrong->hide();
    auto* body = new QVBoxLayout(ui->contentWidget);
    body->setContentsMargins(26, 26, 26, 26);
    body->setSpacing(20);
    QPushButton* close;
    body->addLayout(Reliquiae::sheetHeading(tr("Synchronizing with the network"), Reliquiae::Symbol::Clock, close));
    close->setObjectName("dismissOverlay");
    connect(close, &QPushButton::clicked, this, &ModalOverlay::closeClicked);
    body->addWidget(Reliquiae::notice(enable_wallet ?
        tr("Balances and recent transactions may be incomplete until the wallet catches up.") :
        tr("The node is downloading and checking blocks from peers."), true));
    auto* progress = new QHBoxLayout;
    ui->labelSyncDone->setText(tr("Checking blocks"));
    ui->percentageProgress->setProperty("heading", true);
    progress->addWidget(ui->labelSyncDone);
    progress->addStretch();
    progress->addWidget(ui->percentageProgress);
    body->addLayout(progress);
    m_progress = new QProgressBar;
    m_progress->setRange(0, 1000);
    m_progress->setAccessibleName(ui->labelSyncDone->text());
    m_progress->setFixedHeight(6);
    m_progress->setTextVisible(false);
    body->addWidget(m_progress);

    auto* grid = new QGridLayout;
    grid->setVerticalSpacing(12);
    auto field = [grid](int row, QLabel* caption, QLabel* value, const QString& text) {
        caption->setFont(qApp->font());
        caption->setText(text);
        caption->setProperty("muted", true);
        value->setProperty("strong", true);
        value->setText(tr("Unknown"));
        value->setAccessibleName(text);
        value->setAccessibleDescription(value->text());
        grid->addWidget(caption, row, 0);
        grid->addWidget(value, row, 1, Qt::AlignRight);
    };
    field(0, ui->labelNumberOfBlocksLeft, ui->numberOfBlocksLeft, tr("Blocks left"));
    field(1, ui->labelLastBlockTime, ui->newestBlockDate, tr("Last block time"));
    field(2, ui->labelProgressIncrease, ui->progressIncreasePerH, tr("Progress per hour"));
    field(3, ui->labelEstimatedTimeLeft, ui->expectedTimeLeft, tr("Estimated time left"));
    body->addLayout(grid, 1);
    body->addWidget(Reliquiae::divider());
    ui->closeButton->setText(tr("Hide progress"));
    ui->closeButton->setShortcut(Qt::Key_Escape);
    ui->closeButton->setAccessibleDescription(tr("Synchronization continues in the background."));
    ui->closeButton->setProperty("primary", true);
    ui->closeButton->setMinimumHeight(40);
    body->addWidget(ui->closeButton, 0, Qt::AlignRight);
}

ModalOverlay::~ModalOverlay()
{
    delete ui;
}

bool ModalOverlay::eventFilter(QObject * obj, QEvent * ev) {
    if (obj == parent()) {
        if (ev->type() == QEvent::Resize) {
            QResizeEvent * rev = static_cast<QResizeEvent*>(ev);
            resize(rev->size());
            if (!layerIsVisible)
                setGeometry(0, height(), width(), height());

            if (m_animation.endValue().toPoint().y() > 0) {
                m_animation.setEndValue(QPoint(0, height()));
            }
        }
        else if (ev->type() == QEvent::ChildAdded) {
            raise();
        }
    }
    return QWidget::eventFilter(obj, ev);
}

bool ModalOverlay::focusNextPrevChild(bool next)
{
    if (!m_progress || !layerIsVisible) return QWidget::focusNextPrevChild(next);
    // The overlay shares a window with the wallet. Keep Tab inside its two
    // controls instead of moving focus to the obscured payment form.
    auto* close = ui->contentWidget->findChild<QPushButton*>("dismissOverlay");
    auto* target = window()->focusWidget() == ui->closeButton ? close : ui->closeButton;
    target->setFocus(next ? Qt::TabFocusReason : Qt::BacktabFocusReason);
    return true;
}

//! Tracks parent widget changes
bool ModalOverlay::event(QEvent* ev) {
    if (ev->type() == QEvent::ParentAboutToChange) {
        if (parent()) parent()->removeEventFilter(this);
    }
    else if (ev->type() == QEvent::ParentChange) {
        if (parent()) {
            parent()->installEventFilter(this);
            raise();
        }
    }
    return QWidget::event(ev);
}

void ModalOverlay::setKnownBestHeight(int count, const QDateTime& blockDate)
{
    if (count > bestHeaderHeight) {
        bestHeaderHeight = count;
        bestHeaderDate = blockDate;
        UpdateHeaderSyncLabel();
    }
}

void ModalOverlay::tipUpdate(int count, const QDateTime& blockDate, double nVerificationProgress)
{
    QDateTime currentDate = QDateTime::currentDateTime();

    // Use a monotonic clock. A rollback starts a new sampling window.
    const auto now = m_sample_clock.elapsed();
    if (!blockProcessTime.empty() && nVerificationProgress < blockProcessTime.front().second) blockProcessTime.clear();
    blockProcessTime.push_front(qMakePair(now, nVerificationProgress));
    while (blockProcessTime.size() > 2 &&
           (blockProcessTime.size() > 5000 || now - blockProcessTime.at(blockProcessTime.size() - 2).first >= 500000)) {
        blockProcessTime.pop_back();
    }
    const auto elapsed = now - blockProcessTime.back().first;
    const auto delta = nVerificationProgress - blockProcessTime.back().second;
    ui->expectedTimeLeft->setText(tr("Unknown"));
    ui->progressIncreasePerH->setText(tr("Unknown"));
    if (elapsed >= 1000 && delta > 0) {
        const double per_second = delta * 1000 / elapsed;
        ui->progressIncreasePerH->setText(QString::number(per_second * 360000, 'f', m_progress ? 1 : 2) + "%");
        if (bestHeaderDate.isValid()) {
            ui->expectedTimeLeft->setText(GUIUtil::formatNiceTimeOffset((1 - nVerificationProgress) / per_second));
        }
    }

    ui->newestBlockDate->setText(m_progress ? QLocale().toString(blockDate.toUTC(), "d MMM yyyy · HH:mm 'UTC'") : blockDate.toString());
    ui->percentageProgress->setText(QString::number(nVerificationProgress * 100, 'f', m_progress ? 1 : 2) + "%");
    if (m_progress) {
        m_progress->setValue(qRound(nVerificationProgress * 1000));
        for (auto* value : {ui->newestBlockDate, ui->progressIncreasePerH, ui->expectedTimeLeft}) {
            value->setAccessibleDescription(value->text());
        }
    }
    if (!bestHeaderDate.isValid()) return;

    // estimate the number of headers left based on nPowTargetSpacing
    // and check if the gui is not aware of the best header (happens rarely)
    int estimateNumHeadersLeft = bestHeaderDate.secsTo(currentDate) / Params().GetConsensus().nPowTargetSpacing;
    bool hasBestHeader = bestHeaderHeight >= count;

    // show remaining number of blocks
    if (estimateNumHeadersLeft < HEADER_HEIGHT_DELTA_SYNC && hasBestHeader) {
        ui->numberOfBlocksLeft->setText(QLocale().toString(bestHeaderHeight - count));
    } else {
        UpdateHeaderSyncLabel();
        if (!m_progress) ui->expectedTimeLeft->setText(tr("Unknown…"));
    }
    if (m_progress) ui->numberOfBlocksLeft->setAccessibleDescription(ui->numberOfBlocksLeft->text());
}

void ModalOverlay::UpdateHeaderSyncLabel() {
    int est_headers_left = bestHeaderDate.secsTo(QDateTime::currentDateTime()) / Params().GetConsensus().nPowTargetSpacing;
    if (m_progress) {
        ui->numberOfBlocksLeft->setText(tr("Checking headers · %1").arg(QLocale().toString(bestHeaderHeight)));
        ui->expectedTimeLeft->setText(tr("Unknown"));
        ui->expectedTimeLeft->setAccessibleDescription(ui->expectedTimeLeft->text());
        ui->numberOfBlocksLeft->setAccessibleDescription(ui->numberOfBlocksLeft->text());
        return;
    }
    ui->numberOfBlocksLeft->setText(tr("Unknown. Syncing Headers (%1, %2%)…").arg(bestHeaderHeight).arg(QString::number(100.0 / (bestHeaderHeight + est_headers_left) * bestHeaderHeight, 'f', 1)));
}

void ModalOverlay::toggleVisibility()
{
    showHide(layerIsVisible, true);
    if (!layerIsVisible)
        userClosed = true;
}

void ModalOverlay::showHide(bool hide, bool userRequested)
{
    if ( (layerIsVisible && !hide) || (!layerIsVisible && hide) || (!hide && userClosed && !userRequested))
        return;

    if (m_progress && !hide) m_previous_focus = QApplication::focusWidget();
    Q_EMIT triggered(hide);

    if (!isVisible() && !hide)
        setVisible(true);

    if (m_progress) {
        if (hide) {
            setVisible(false);
            if (m_previous_focus && m_previous_focus->isVisible()) m_previous_focus->setFocus();
        } else {
            if (parentWidget()) setGeometry(parentWidget()->rect());
            raise();
            ui->closeButton->setFocus();
        }
        layerIsVisible = !hide;
        return;
    }

    m_animation.setStartValue(QPoint(0, hide ? 0 : height()));
    // The eventFilter() updates the endValue if it is required for QEvent::Resize.
    m_animation.setEndValue(QPoint(0, hide ? height() : 0));
    m_animation.start(QAbstractAnimation::KeepWhenStopped);
    layerIsVisible = !hide;
}

void ModalOverlay::closeClicked()
{
    showHide(true);
    userClosed = true;
}
