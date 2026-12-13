// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#if defined(HAVE_CONFIG_H)
#include <config/bitcoin-config.h>
#endif

#include <qt/reliquiaestyle.h>
#include <qt/optionsdialog.h>
#include <qt/forms/ui_optionsdialog.h>

#include <qt/bitcoinunits.h>
#include <qt/guiconstants.h>
#include <qt/guiutil.h>
#include <qt/optionsmodel.h>

#include <interfaces/node.h>
#include <validation.h> // for DEFAULT_SCRIPTCHECK_THREADS and MAX_SCRIPTCHECK_THREADS
#include <netbase.h>
#include <txdb.h> // for -dbcache defaults

#include <chrono>

#include <QDataWidgetMapper>
#include <QDir>
#include <QIntValidator>
#include <QLocale>
#include <QMessageBox>
#include <QSettings>
#include <QScrollArea>
#include <QMenu>
#include <QTabBar>
#include <QSystemTrayIcon>
#include <QTimer>

OptionsDialog::OptionsDialog(QWidget *parent, bool enableWallet, bool hybrid, bool external_signer) :
    QDialog(parent, GUIUtil::dialog_flags),
    ui(new Ui::OptionsDialog),
    model(nullptr),
    mapper(nullptr)
{
    ui->setupUi(this);
    ui->coinControlFeatures->setEnabled(Reliquiae::active());

    /* Main elements init */
    ui->databaseCache->setMinimum(nMinDbCache);
    ui->databaseCache->setMaximum(nMaxDbCache);
    ui->threadsScriptVerif->setMinimum(-GetNumCores());
    ui->threadsScriptVerif->setMaximum(MAX_SCRIPTCHECK_THREADS);
    ui->pruneWarning->setVisible(false);
    if (!Reliquiae::active()) ui->pruneWarning->setStyleSheet("QLabel { color: red; }");

    ui->pruneSize->setEnabled(false);
    connect(ui->prune, &QCheckBox::toggled, ui->pruneSize, &QWidget::setEnabled);

    /* Network elements init */
#ifndef USE_UPNP
    ui->mapPortUpnp->setEnabled(false);
#endif
#ifndef USE_NATPMP
    ui->mapPortNatpmp->setEnabled(false);
#endif
    connect(this, &QDialog::accepted, [this](){
        QSettings settings;
        model->node().mapPort(settings.value("fUseUPnP").toBool(), settings.value("fUseNatpmp").toBool());
    });

    ui->proxyIp->setEnabled(false);
    ui->proxyPort->setEnabled(false);
    ui->proxyPort->setValidator(new QIntValidator(1, 65535, this));

    ui->proxyIpTor->setEnabled(false);
    ui->proxyPortTor->setEnabled(false);
    ui->proxyPortTor->setValidator(new QIntValidator(1, 65535, this));

    connect(ui->connectSocks, &QCheckBox::toggled, ui->proxyIp, &QWidget::setEnabled);
    connect(ui->connectSocks, &QCheckBox::toggled, ui->proxyPort, &QWidget::setEnabled);
    connect(ui->connectSocks, &QCheckBox::toggled, this, &OptionsDialog::updateProxyValidationState);

    connect(ui->connectSocksTor, &QCheckBox::toggled, ui->proxyIpTor, &QWidget::setEnabled);
    connect(ui->connectSocksTor, &QCheckBox::toggled, ui->proxyPortTor, &QWidget::setEnabled);
    connect(ui->connectSocksTor, &QCheckBox::toggled, this, &OptionsDialog::updateProxyValidationState);

    /* Window elements init */
#ifdef Q_OS_MAC
    /* remove Window tab on Mac */
    ui->tabWidget->removeTab(ui->tabWidget->indexOf(ui->tabWindow));
    /* hide launch at startup option on macOS */
    if (Reliquiae::active()) {
        ui->bitcoinAtStartup->setEnabled(false);
    } else {
        ui->bitcoinAtStartup->setVisible(false);
        ui->verticalLayout_Main->removeWidget(ui->bitcoinAtStartup);
        ui->verticalLayout_Main->removeItem(ui->horizontalSpacer_0_Main);
    }
#endif

    /* remove Wallet tab and 3rd party-URL textbox in case of -disablewallet */
    if (!enableWallet) {
        ui->tabWidget->removeTab(ui->tabWidget->indexOf(ui->tabWallet));
        ui->thirdPartyTxUrlsLabel->setVisible(false);
        ui->thirdPartyTxUrls->setVisible(false);
    }

#ifndef ENABLE_EXTERNAL_SIGNER
    //: "External signing" means using devices such as hardware wallets.
    ui->externalSignerPath->setToolTip(tr("Compiled without external signing support (required for external signing)"));
    ui->externalSignerPath->setEnabled(false);
#endif
    /* Display elements init */
    QDir translations(":translations");

    ui->bitcoinAtStartup->setToolTip(ui->bitcoinAtStartup->toolTip().arg(Reliquiae::productName()));
    ui->bitcoinAtStartup->setText(ui->bitcoinAtStartup->text().arg(Reliquiae::productName()));

    ui->openBitcoinConfButton->setToolTip(ui->openBitcoinConfButton->toolTip().arg(Reliquiae::productName()));

    ui->lang->setToolTip(ui->lang->toolTip().arg(Reliquiae::productName()));
    ui->lang->addItem(QString("(") + tr("default") + QString(")"), QVariant(""));
    for (const QString &langStr : translations.entryList())
    {
        QLocale locale(langStr);

        /** check if the locale name consists of 2 parts (language_country) */
        if(langStr.contains("_"))
        {
            /** display language strings as "native language - native country (locale name)", e.g. "Deutsch - Deutschland (de)" */
            ui->lang->addItem(locale.nativeLanguageName() + QString(" - ") + locale.nativeCountryName() + QString(" (") + langStr + QString(")"), QVariant(langStr));
        }
        else
        {
            /** display language strings as "native language (locale name)", e.g. "Deutsch (de)" */
            ui->lang->addItem(locale.nativeLanguageName() + QString(" (") + langStr + QString(")"), QVariant(langStr));
        }
    }
    ui->unit->setModel(new BitcoinUnits(this));

    /* Widget-to-option mapper */
    mapper = new QDataWidgetMapper(this);
    mapper->setSubmitPolicy(QDataWidgetMapper::ManualSubmit);
    mapper->setOrientation(Qt::Vertical);

    GUIUtil::ItemDelegate* delegate = new GUIUtil::ItemDelegate(mapper);
    connect(delegate, &GUIUtil::ItemDelegate::keyEscapePressed, this, &OptionsDialog::reject);
    mapper->setItemDelegate(delegate);

    /* setup/change UI elements when proxy IPs are invalid/valid */
    m_proxy_validator = new ProxyAddressValidator(this);
    ui->proxyIp->setCheckValidator(m_proxy_validator);
    ui->proxyIpTor->setCheckValidator(m_proxy_validator);
    connect(ui->proxyIp, &QLineEdit::textChanged, this, &OptionsDialog::updateProxyValidationState);
    connect(ui->proxyIpTor, &QLineEdit::textChanged, this, &OptionsDialog::updateProxyValidationState);
    connect(ui->proxyPort, &QLineEdit::textChanged, this, &OptionsDialog::updateProxyValidationState);
    connect(ui->proxyPortTor, &QLineEdit::textChanged, this, &OptionsDialog::updateProxyValidationState);

    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        ui->showTrayIcon->setChecked(false);
        ui->showTrayIcon->setEnabled(false);
        ui->minimizeToTray->setChecked(false);
        ui->minimizeToTray->setEnabled(false);
    }

    QFont embedded_font{GUIUtil::fixedPitchFont(true)};
    ui->embeddedFont_radioButton->setText(ui->embeddedFont_radioButton->text().arg(QFontInfo(embedded_font).family()));
    embedded_font.setWeight(QFont::Bold);
    ui->embeddedFont_label_1->setFont(embedded_font);
    ui->embeddedFont_label_9->setFont(embedded_font);

    QFont system_font{GUIUtil::fixedPitchFont(false)};
    ui->systemFont_radioButton->setText(ui->systemFont_radioButton->text().arg(QFontInfo(system_font).family()));
    system_font.setWeight(QFont::Bold);
    ui->systemFont_label_1->setFont(system_font);
    ui->systemFont_label_9->setFont(system_font);
    // Checking the embeddedFont_radioButton automatically unchecks the systemFont_radioButton.
    ui->systemFont_radioButton->setChecked(true);

    if (Reliquiae::active()) setupOptions(hybrid, external_signer);
    GUIUtil::handleCloseWindowShortcut(this);
}

// Keep the Designer controls and their existing mapper, validation and shortcuts.
// A scrollable body keeps the tabs and action row accessible at larger font sizes.
static QVBoxLayout* OptionFields(QWidget* tab)
{
    delete tab->layout();
    auto* layout = new QVBoxLayout(tab);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    layout->addWidget(area);
    auto* fields = new QWidget;
    fields->setObjectName("optionFields");
    auto* rows = new QVBoxLayout(fields);
    rows->setContentsMargins(0, 20, 0, 0);
    rows->setSpacing(14);
    area->setWidget(fields);
    return rows;
}

void OptionsDialog::setupOptions(bool hybrid, bool external_signer)
{
    delete ui->verticalLayout;
    auto* body = Reliquiae::dialogSheet(this, tr("Options"), Reliquiae::Symbol::Overview, 572);
    body->addWidget(ui->tabWidget, 1);
    ui->tabWidget->setMinimumHeight(344);
    Reliquiae::setupTabs(ui->tabWidget);
    ui->tabWidget->tabBar()->setAccessibleName(tr("Options categories"));

    auto* main = OptionFields(ui->tabMain);
#ifdef Q_OS_MAC
    ui->bitcoinAtStartup->setToolTip(tr("Manage login items in macOS System Settings."));
#endif
    main->addWidget(ui->bitcoinAtStartup);
    auto* prune = new QHBoxLayout;
    prune->addWidget(ui->prune);
    prune->addWidget(ui->pruneSize);
    prune->addWidget(ui->pruneSizeUnitLabel);
    prune->addStretch();
    ui->pruneSize->setAccessibleName(tr("Pruning target in GB"));
    main->addLayout(prune);
    ui->pruneWarning->setWordWrap(true);
    main->addWidget(ui->pruneWarning);
    for (auto* spin : {ui->pruneSize, ui->databaseCache, ui->threadsScriptVerif}) {
        spin->setFixedWidth(106);
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    }
    auto option = [](QVBoxLayout* rows, QLabel* caption, const QString& text, QWidget* value, QLabel* unit = nullptr) {
        auto* row = new QHBoxLayout;
        caption->setText(text);
        caption->setBuddy(value);
        caption->setProperty("muted", true);
        row->addWidget(caption);
        row->addStretch();
        row->addWidget(value);
        if (unit) row->addWidget(unit);
        rows->addLayout(row);
    };
    option(main, ui->databaseCacheLabel, tr("&Database cache"), ui->databaseCache, ui->databaseCacheUnitLabel);
    auto* automatic = new QLabel(tr("Auto"));
    option(main, ui->threadsScriptVerifLabel, tr("Script &verification threads"), ui->threadsScriptVerif, automatic);
    connect(ui->threadsScriptVerif, qOverload<int>(&QSpinBox::valueChanged), this, [automatic](int value) {
        automatic->setVisible(value == 0);
    });
    main->addWidget(ui->enableServer);
    setTabOrder(ui->bitcoinAtStartup, ui->prune);
    setTabOrder(ui->prune, ui->pruneSize);
    setTabOrder(ui->pruneSize, ui->databaseCache);
    setTabOrder(ui->databaseCache, ui->threadsScriptVerif);
    setTabOrder(ui->threadsScriptVerif, ui->enableServer);

    auto* wallet = OptionFields(ui->tabWallet);
    wallet->setSpacing(28);
    ui->groupBox->hide();
    ui->coinControlFeatures->setText(tr("Show &coin control features"));
    ui->m_enable_psbt_controls->setText(tr("Show &partially signed transaction controls"));
    wallet->addWidget(ui->subFeeFromAmount);
    wallet->addWidget(ui->coinControlFeatures);
    wallet->addWidget(ui->spendZeroConfChange);
    wallet->addWidget(ui->m_enable_psbt_controls);
    setTabOrder(ui->subFeeFromAmount, ui->coinControlFeatures);
    setTabOrder(ui->coinControlFeatures, ui->spendZeroConfChange);
    setTabOrder(ui->spendZeroConfChange, ui->m_enable_psbt_controls);
    if (hybrid) {
        wallet->addWidget(Reliquiae::notice(tr("This wallet uses hybrid v3 addresses. A locked wallet can use cached addresses. Unlock to extend the range or sign.")));
    }
    ui->groupBoxHww->setVisible(external_signer && ui->externalSignerPath->isEnabled());
    wallet->addWidget(ui->groupBoxHww);

    auto* network = OptionFields(ui->tabNetwork);
    network->setSpacing(12);
    network->addWidget(ui->allowIncoming);
    m_require_auth = new QCheckBox(tr("Require identity-verified peers"));
    m_require_auth->setObjectName("requirePeerAuth");
    network->addWidget(m_require_auth);
    const auto policy = tr("After restart, require one of the four public test identities. If you set pins, only pinned peers qualify. X-Wing is always required.");
    m_require_auth->setAccessibleDescription(policy);
    auto* auth_note = Reliquiae::notice(policy);
    m_peer_policy = auth_note->findChild<QLabel*>("noticeText");
    network->addWidget(auth_note);
    ui->connectSocks->setText(tr("Use a &SOCKS5 proxy"));
    ui->connectSocks->setToolTip(tr("Connect to the test network through a SOCKS5 proxy."));
    network->addWidget(ui->connectSocks);
    auto* proxy = new QGridLayout;
    proxy->setColumnStretch(0, 1);
    proxy->setVerticalSpacing(6);
    ui->proxyIpLabel->setText(tr("Proxy &address"));
    ui->proxyPortLabel->setText(tr("&Port"));
    ui->proxyIp->setMaximumWidth(QWIDGETSIZE_MAX);
    ui->proxyPort->setFixedWidth(120);
    proxy->addWidget(ui->proxyIpLabel, 0, 0);
    proxy->addWidget(ui->proxyPortLabel, 0, 1);
    proxy->addWidget(ui->proxyIp, 1, 0);
    proxy->addWidget(ui->proxyPort, 1, 1);
    network->addLayout(proxy);

    auto* more = new QPushButton(tr("Advanced network settings…"));
    more->setProperty("link", true);
    more->setCheckable(true);
    more->setAutoDefault(false);
    network->addWidget(more, 0, Qt::AlignLeft);
    auto* advanced = new QWidget;
    auto* extra = new QVBoxLayout(advanced);
    auto* reach = new QHBoxLayout;
    reach->addWidget(ui->proxyActiveNets);
    reach->addWidget(ui->proxyReachIPv4);
    reach->addWidget(ui->proxyReachIPv4Label);
    reach->addWidget(ui->proxyReachIPv6);
    reach->addWidget(ui->proxyReachIPv6Label);
    reach->addWidget(ui->proxyReachTor);
    reach->addWidget(ui->proxyReachTorLabel);
    extra->addLayout(reach);
    ui->connectSocksTor->setToolTip(tr("Use a separate proxy for Tor onion services."));
    extra->addWidget(ui->connectSocksTor);
    auto* tor = new QHBoxLayout;
    tor->addWidget(ui->proxyIpTorLabel);
    tor->addWidget(ui->proxyIpTor);
    tor->addWidget(ui->proxyPortTorLabel);
    tor->addWidget(ui->proxyPortTor);
    extra->addLayout(tor);
    ui->mapPortUpnp->setToolTip(tr("Automatically open the node port using UPnP."));
    ui->mapPortNatpmp->setToolTip(tr("Automatically open the node port using NAT-PMP."));
    extra->addWidget(ui->mapPortUpnp);
    extra->addWidget(ui->mapPortNatpmp);
    network->addWidget(advanced);
    advanced->hide();
    connect(more, &QPushButton::toggled, advanced, &QWidget::setVisible);
    auto* area = ui->tabNetwork->findChild<QScrollArea*>();
    connect(more, &QPushButton::toggled, this, [advanced, area](bool visible) {
        if (visible) QTimer::singleShot(0, advanced, [advanced, area] { area->ensureWidgetVisible(advanced); });
    });
    setTabOrder(ui->allowIncoming, m_require_auth);
    setTabOrder(m_require_auth, ui->connectSocks);
    setTabOrder(ui->proxyPort, more);

    auto* display = OptionFields(ui->tabDisplay);
    ui->lang->setItemText(0, tr("System default"));
    ui->font_groupBox->hide();
    auto* appearance = new QComboBox;
    appearance->setObjectName("appearance");
    appearance->addItem(tr("System default"), "system");
    appearance->addItem(tr("Light"), "light");
    appearance->addItem(tr("Dark"), "dark");
    appearance->setCurrentIndex(qMax(0, appearance->findData(QSettings().value("appearance", "system"))));
    connect(this, &QDialog::accepted, this, [appearance] {
        QSettings().setValue("appearance", appearance->currentData());
        Reliquiae::applyAppearance();
    });
    m_address_font = new QValueComboBox;
    m_address_font->setObjectName("addressFont");
    m_address_font->addItem(tr("System monospace"), false);
    m_address_font->addItem(tr("Roboto Mono"), true);
    for (auto* combo : QList<QComboBox*>{ui->lang, ui->unit, appearance, m_address_font}) combo->setFixedWidth(215);
    option(display, ui->langLabel, tr("&Language"), ui->lang);
    option(display, ui->unitLabel, tr("Display &unit"), ui->unit);
    option(display, new QLabel, tr("&Appearance"), appearance);
    option(display, new QLabel, tr("Address &font"), m_address_font);
    auto* links = new QHBoxLayout;
    ui->thirdPartyTxUrlsLabel->setText(tr("&Transaction link template"));
    ui->thirdPartyTxUrlsLabel->setWordWrap(true);
    ui->thirdPartyTxUrlsLabel->setFixedWidth(150);
    ui->thirdPartyTxUrls->setPlaceholderText(tr("Optional"));
    links->addWidget(ui->thirdPartyTxUrlsLabel);
    links->addWidget(ui->thirdPartyTxUrls, 1);
    display->addLayout(links);
    setTabOrder(ui->lang, ui->unit);
    setTabOrder(ui->unit, appearance);
    setTabOrder(appearance, m_address_font);
    setTabOrder(m_address_font, ui->thirdPartyTxUrls);

    ui->frame->hide();
    ui->overriddenByCommandLineLabel->setTextFormat(Qt::PlainText);
    ui->overriddenByCommandLineLabel->setProperty("muted", true);
    body->addWidget(ui->overriddenByCommandLineLabel);
    body->addWidget(Reliquiae::divider());
    auto* actions = new QHBoxLayout;
    auto* settings = new QPushButton(tr("More…"));
    settings->setAutoDefault(false);
    auto* menu = new QMenu(settings);
    menu->addAction(ui->openBitcoinConfButton->text(), this, &OptionsDialog::on_openBitcoinConfButton_clicked);
    menu->addAction(ui->resetButton->text(), this, &OptionsDialog::on_resetButton_clicked);
    settings->setMenu(menu);
    ui->resetButton->hide();
    ui->openBitcoinConfButton->hide();
    actions->addWidget(settings);
    actions->addWidget(ui->statusLabel, 1);
    actions->addWidget(ui->cancelButton);
    ui->okButton->setText(tr("&Apply"));
    ui->okButton->setProperty("primary", true);
    ui->okButton->setDefault(true);
    actions->addWidget(ui->okButton);
    body->addLayout(actions);
    setTabOrder(settings, ui->cancelButton);
    setTabOrder(ui->cancelButton, ui->okButton);
    ui->tabWidget->tabBar()->setFocus();
}

OptionsDialog::~OptionsDialog()
{
    delete ui;
}

void OptionsDialog::setModel(OptionsModel *_model)
{
    this->model = _model;

    if(_model)
    {
        /* check if client restart is needed and show persistent message */
        if (_model->isRestartRequired())
            showRestartWarning(true);

        // Prune values are in GB to be consistent with intro.cpp
        static constexpr uint64_t nMinDiskSpace = (MIN_DISK_SPACE_FOR_BLOCK_FILES + GB_BYTES - 1) / GB_BYTES;
        ui->pruneSize->setRange(nMinDiskSpace, std::numeric_limits<int>::max());

        QString strLabel = _model->getOverriddenByCommandLine();
        if (m_require_auth) {
            m_require_auth->setEnabled(!_model->peerAuthForced());
            if (_model->peerAuthForced()) {
                m_require_auth->setChecked(_model->data(_model->index(OptionsModel::RequirePeerAuth), Qt::EditRole).toBool());
                if (_model->isFederationMember()) {
                    const auto policy = tr("Federation members must verify peer identities. They accept other roster members and pinned peers. X-Wing is always required.");
                    m_peer_policy->setText(policy);
                    m_require_auth->setAccessibleDescription(policy);
                }
                m_require_auth->setToolTip(_model->isFederationMember() ? tr("Federation members must verify peer identities.") : tr("Set by -pqrequireauth at startup."));
            }
            strLabel = tr("Command-line overrides take precedence.") +
                (strLabel.isEmpty() ? QString{} : " " + strLabel.trimmed());
        } else if (strLabel.isEmpty()) {
            strLabel = tr("none");
        }
        ui->overriddenByCommandLineLabel->setText(strLabel);

        mapper->setModel(_model);
        setMapper();
        mapper->toFirst();

        updateDefaultProxyNets();
    }

    /* warn when one of the following settings changes by user action (placed here so init via mapper doesn't trigger them) */

    /* Main */
    connect(ui->prune, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    connect(ui->prune, &QCheckBox::clicked, this, &OptionsDialog::togglePruneWarning);
    connect(ui->pruneSize, qOverload<int>(&QSpinBox::valueChanged), this, &OptionsDialog::showRestartWarning);
    connect(ui->databaseCache, qOverload<int>(&QSpinBox::valueChanged), this, &OptionsDialog::showRestartWarning);
    connect(ui->externalSignerPath, &QLineEdit::textChanged, [this]{ showRestartWarning(); });
    connect(ui->threadsScriptVerif, qOverload<int>(&QSpinBox::valueChanged), this, &OptionsDialog::showRestartWarning);
    /* Wallet */
    connect(ui->spendZeroConfChange, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    /* Network */
    if (m_require_auth) {
        connect(m_require_auth, &QCheckBox::clicked, this, [this] { showRestartWarning(); });
        for (QLineEdit* field : QList<QLineEdit*>{ui->proxyIp, ui->proxyPort, ui->proxyIpTor, ui->proxyPortTor}) {
            connect(field, &QLineEdit::textEdited, this, [this] { showRestartWarning(); });
        }
    }
    connect(ui->allowIncoming, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    connect(ui->enableServer, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    connect(ui->connectSocks, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    connect(ui->connectSocksTor, &QCheckBox::clicked, this, &OptionsDialog::showRestartWarning);
    /* Display */
    connect(ui->lang, qOverload<>(&QValueComboBox::valueChanged), [this]{ showRestartWarning(); });
    connect(ui->thirdPartyTxUrls, &QLineEdit::textChanged, [this]{ showRestartWarning(); });
}

void OptionsDialog::setCurrentTab(OptionsDialog::Tab tab)
{
    QWidget *tab_widget = nullptr;
    if (tab == OptionsDialog::Tab::TAB_NETWORK) tab_widget = ui->tabNetwork;
    if (tab == OptionsDialog::Tab::TAB_MAIN) tab_widget = ui->tabMain;
    if (tab == OptionsDialog::Tab::TAB_WALLET) tab_widget = ui->tabWallet;
    if (tab == OptionsDialog::Tab::TAB_DISPLAY) tab_widget = ui->tabDisplay;
    if (tab_widget && ui->tabWidget->currentWidget() != tab_widget) {
        ui->tabWidget->setCurrentWidget(tab_widget);
    }
}

void OptionsDialog::setMapper()
{
    /* Main */
#ifndef Q_OS_MAC
    mapper->addMapping(ui->bitcoinAtStartup, OptionsModel::StartAtStartup);
#endif
    mapper->addMapping(ui->threadsScriptVerif, OptionsModel::ThreadsScriptVerif);
    mapper->addMapping(ui->databaseCache, OptionsModel::DatabaseCache);
    mapper->addMapping(ui->prune, OptionsModel::Prune);
    mapper->addMapping(ui->pruneSize, OptionsModel::PruneSize);

    /* Wallet */
    mapper->addMapping(ui->spendZeroConfChange, OptionsModel::SpendZeroConfChange);
    mapper->addMapping(ui->coinControlFeatures, OptionsModel::CoinControlFeatures);
    mapper->addMapping(ui->subFeeFromAmount, OptionsModel::SubFeeFromAmount);
    mapper->addMapping(ui->externalSignerPath, OptionsModel::ExternalSignerPath);
    mapper->addMapping(ui->m_enable_psbt_controls, OptionsModel::EnablePSBTControls);

    /* Network */
    if (m_require_auth && !model->peerAuthForced()) mapper->addMapping(m_require_auth, OptionsModel::RequirePeerAuth);
    mapper->addMapping(ui->mapPortUpnp, OptionsModel::MapPortUPnP);
    mapper->addMapping(ui->mapPortNatpmp, OptionsModel::MapPortNatpmp);
    mapper->addMapping(ui->allowIncoming, OptionsModel::Listen);
    mapper->addMapping(ui->enableServer, OptionsModel::Server);

    mapper->addMapping(ui->connectSocks, OptionsModel::ProxyUse);
    mapper->addMapping(ui->proxyIp, OptionsModel::ProxyIP);
    mapper->addMapping(ui->proxyPort, OptionsModel::ProxyPort);

    mapper->addMapping(ui->connectSocksTor, OptionsModel::ProxyUseTor);
    mapper->addMapping(ui->proxyIpTor, OptionsModel::ProxyIPTor);
    mapper->addMapping(ui->proxyPortTor, OptionsModel::ProxyPortTor);

    /* Window */
#ifndef Q_OS_MAC
    if (QSystemTrayIcon::isSystemTrayAvailable()) {
        mapper->addMapping(ui->showTrayIcon, OptionsModel::ShowTrayIcon);
        mapper->addMapping(ui->minimizeToTray, OptionsModel::MinimizeToTray);
    }
    mapper->addMapping(ui->minimizeOnClose, OptionsModel::MinimizeOnClose);
#endif

    /* Display */
    mapper->addMapping(ui->lang, OptionsModel::Language);
    mapper->addMapping(ui->unit, OptionsModel::DisplayUnit);
    mapper->addMapping(ui->thirdPartyTxUrls, OptionsModel::ThirdPartyTxUrls);
    if (m_address_font) {
        mapper->addMapping(m_address_font, OptionsModel::UseEmbeddedMonospacedFont);
    } else {
        mapper->addMapping(ui->embeddedFont_radioButton, OptionsModel::UseEmbeddedMonospacedFont);
    }
}

void OptionsDialog::setOkButtonState(bool fState)
{
    ui->okButton->setEnabled(fState);
}

void OptionsDialog::on_resetButton_clicked()
{
    if(model)
    {
        // confirmation dialog
        QMessageBox::StandardButton btnRetVal = QMessageBox::question(this, tr("Confirm options reset"),
            tr("Client restart required to activate changes.") + "<br><br>" + tr("Client will be shut down. Do you want to proceed?"),
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);

        if(btnRetVal == QMessageBox::Cancel)
            return;

        /* reset all options and close GUI */
        model->Reset();
        close();
        Q_EMIT quitOnReset();
    }
}

void OptionsDialog::on_openBitcoinConfButton_clicked()
{
    QMessageBox config_msgbox(this);
    config_msgbox.setIcon(QMessageBox::Information);
    //: Window title text of pop-up box that allows opening up of configuration file.
    config_msgbox.setWindowTitle(tr("Configuration options"));
    /*: Explanatory text about the priority order of instructions considered by client.
        The order from high to low being: command-line, configuration file, GUI settings. */
    config_msgbox.setText(tr("The configuration file is used to specify advanced user options which override GUI settings. "
                             "Additionally, any command-line options will override this configuration file."));

    QPushButton* open_button = config_msgbox.addButton(tr("Continue"), QMessageBox::ActionRole);
    config_msgbox.addButton(tr("Cancel"), QMessageBox::RejectRole);
    open_button->setDefault(true);

    config_msgbox.exec();

    if (config_msgbox.clickedButton() != open_button) return;

    /* show an error if there was some problem opening the file */
    if (!GUIUtil::openBitcoinConf())
        QMessageBox::critical(this, tr("Error"), tr("The configuration file could not be opened."));
}

void OptionsDialog::on_okButton_clicked()
{
    updateProxyValidationState();
    if (!ui->okButton->isEnabled()) return;
    mapper->submit();
    accept();
    updateDefaultProxyNets();
}

void OptionsDialog::on_cancelButton_clicked()
{
    reject();
}

void OptionsDialog::on_showTrayIcon_stateChanged(int state)
{
    if (state == Qt::Checked) {
        ui->minimizeToTray->setEnabled(true);
    } else {
        ui->minimizeToTray->setChecked(false);
        ui->minimizeToTray->setEnabled(false);
    }
}

void OptionsDialog::togglePruneWarning(bool enabled)
{
    ui->pruneWarning->setVisible(enabled);
}

void OptionsDialog::showRestartWarning(bool fPersistent)
{
    if (m_require_auth) {
        m_restart_pending = true;
        if (ui->okButton->isEnabled()) ui->statusLabel->setText(tr("Restart Reliquiae to apply these changes."));
        return;
    }
    ui->statusLabel->setStyleSheet("QLabel { color: red; }");
    if(fPersistent)
    {
        ui->statusLabel->setText(tr("Client restart required to activate changes."));
    }
    else
    {
        ui->statusLabel->setText(tr("This change would require a client restart."));
        // clear non-persistent status label after 10 seconds
        // Todo: should perhaps be a class attribute, if we extend the use of statusLabel
        QTimer::singleShot(10s, this, &OptionsDialog::clearStatusLabel);
    }
}

void OptionsDialog::clearStatusLabel()
{
    ui->statusLabel->clear();
    if (m_restart_pending || (model && model->isRestartRequired())) {
        showRestartWarning(true);
    }
}

void OptionsDialog::updateProxyValidationState()
{
    auto valid = [this](QValidatedLineEdit* address, QLineEdit* port) {
        if (!port->isEnabled()) return true;
        QString host = address->text();
        int pos = 0;
        return port->hasAcceptableInput() && m_proxy_validator->validate(host, pos) == QValidator::Acceptable;
    };
    if (valid(ui->proxyIp, ui->proxyPort) && valid(ui->proxyIpTor, ui->proxyPortTor))
    {
        setOkButtonState(true);
        clearStatusLabel();
    }
    else
    {
        setOkButtonState(false);
        if (!m_require_auth) ui->statusLabel->setStyleSheet("QLabel { color: red; }");
        ui->statusLabel->setText(tr("The supplied proxy address is invalid."));
    }
}

void OptionsDialog::updateDefaultProxyNets()
{
    Proxy proxy;
    std::string strProxy;
    QString strDefaultProxyGUI;

    model->node().getProxy(NET_IPV4, proxy);
    strProxy = proxy.proxy.ToStringIP() + ":" + proxy.proxy.ToStringPort();
    strDefaultProxyGUI = ui->proxyIp->text() + ":" + ui->proxyPort->text();
    (strProxy == strDefaultProxyGUI.toStdString()) ? ui->proxyReachIPv4->setChecked(true) : ui->proxyReachIPv4->setChecked(false);

    model->node().getProxy(NET_IPV6, proxy);
    strProxy = proxy.proxy.ToStringIP() + ":" + proxy.proxy.ToStringPort();
    strDefaultProxyGUI = ui->proxyIp->text() + ":" + ui->proxyPort->text();
    (strProxy == strDefaultProxyGUI.toStdString()) ? ui->proxyReachIPv6->setChecked(true) : ui->proxyReachIPv6->setChecked(false);

    model->node().getProxy(NET_ONION, proxy);
    strProxy = proxy.proxy.ToStringIP() + ":" + proxy.proxy.ToStringPort();
    strDefaultProxyGUI = ui->proxyIp->text() + ":" + ui->proxyPort->text();
    (strProxy == strDefaultProxyGUI.toStdString()) ? ui->proxyReachTor->setChecked(true) : ui->proxyReachTor->setChecked(false);
}

ProxyAddressValidator::ProxyAddressValidator(QObject *parent) :
QValidator(parent)
{
}

QValidator::State ProxyAddressValidator::validate(QString &input, int &pos) const
{
    Q_UNUSED(pos);
    // Validate the proxy
    CService serv(LookupNumeric(input.toStdString(), DEFAULT_GUI_PROXY_PORT));
    Proxy addrProxy = Proxy(serv, true);
    if (addrProxy.IsValid())
        return QValidator::Acceptable;

    return QValidator::Invalid;
}
