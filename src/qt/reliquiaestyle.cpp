// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/reliquiaestyle.h>
#include <qt/guiutil.h>

#include <config/bitcoin-config.h>

#include <algorithm>

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFontDatabase>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef Q_OS_MAC
bool IncreaseContrast();
#endif

namespace Reliquiae {
namespace {
struct Colors {
    QString canvas, surface, subtle, line, edge, field, ink, muted, accent, tint,
            primary, on_primary, success, mint, attention, sand, focus, veil;
};
const Colors LIGHT{"#f4f5f9", "#ffffff", "#f7f8fb", "#dfe2eb", "#c9cdd9", "#747c92", "#1c2033",
                   "#5e667c", "#5940c9", "#efecff", "#6045d6", "#ffffff", "#107458", "#e2f5ee",
                   "#925500", "#fff4db", "#6347eb", "rgba(26,29,53,71)"};
const Colors DARK{"#12141d", "#1c1f2c", "#232735", "#343848", "#464c60", "#747e96", "#f2f3fc",
                  "#aeb6ce", "#bcacff", "#332c53", "#b29aff", "#1e113f", "#66dcba", "#193b36",
                  "#f2be6f", "#3a3123", "#c6b5ff", "rgba(4,6,13,148)"};
const Colors* colors{&LIGHT};

QString sheet(const Colors& c)
{
    QFile file(":/styles/reliquiae");
    if (!file.open(QIODevice::ReadOnly)) return {};
    QString qss = QString::fromUtf8(file.readAll());
    qss.replace("@veil", c.veil);
    return qss.replace("@canvas", c.canvas).replace("@surface", c.surface).replace("@subtle", c.subtle)
        .replace("@line", c.line).replace("@edge", c.edge).replace("@field", c.field)
        .replace("@ink", c.ink).replace("@muted", c.muted).replace("@accent", c.accent)
        .replace("@tint", c.tint).replace("@primary", c.primary).replace("@onPrimary", c.on_primary)
        .replace("@success", c.success).replace("@mint", c.mint).replace("@attention", c.attention)
        .replace("@sand", c.sand).replace("@focus", c.focus);
}

QPalette paletteFor(const Colors& c)
{
    QPalette p;
    p.setColor(QPalette::Window, c.canvas);
    p.setColor(QPalette::Base, c.surface);
    p.setColor(QPalette::Button, c.surface);
    p.setColor(QPalette::AlternateBase, c.subtle);
    p.setColor(QPalette::ToolTipBase, c.surface);
    p.setColor(QPalette::ToolTipText, c.ink);
    p.setColor(QPalette::Link, c.accent);
    p.setColor(QPalette::LinkVisited, c.accent);
    p.setColor(QPalette::Highlight, c.tint);
    p.setColor(QPalette::HighlightedText, c.accent);
    p.setColor(QPalette::PlaceholderText, c.muted);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        p.setColor(role, c.ink);
        p.setColor(QPalette::Disabled, role, c.muted);
    }
    return p;
}

void repolish(QWidget* widget)
{
    widget->style()->unpolish(widget);
    widget->style()->polish(widget);
    widget->update();
}

bool needsPalette(QWidget* widget)
{
    return widget->isWindow() || qobject_cast<QAbstractItemView*>(widget) || qobject_cast<QLineEdit*>(widget);
}

class WindowFilter final : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        // Return activates focused toolbar and page actions. Let modal dialogs
        // handle their own default button (especially Cancel during review).
        if (e->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(e);
            auto* button = qobject_cast<QAbstractButton*>(obj);
            if (button && button->hasFocus() && !qobject_cast<QDialog*>(button->window()) &&
                (qobject_cast<QToolButton*>(button) || qobject_cast<QPushButton*>(button)) &&
                (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
                if (!key->isAutoRepeat()) button->click();
                return true;
            }
        }
        if (e->type() == QEvent::Polish) {
            auto* widget = qobject_cast<QWidget*>(obj);
            if (widget && needsPalette(widget)) widget->setPalette(paletteFor(*colors));
        }
        if (e->type() == QEvent::Show || e->type() == QEvent::WindowTitleChange) {
            auto* dialog = qobject_cast<QDialog*>(obj);
            if (dialog && dialog->isWindow() && !dialog->windowTitle().endsWith(SUFFIX)) {
                dialog->setWindowTitle(title(dialog->windowTitle()));
            }
        }
        return false;
    }
};

// Apply geometry to existing layouts, including pages shown after a resize.
class LayoutFilter final : public QObject
{
public:
    using QObject::QObject;

    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() != QEvent::Resize && e->type() != QEvent::Show) return false;
        auto* widget = static_cast<QWidget*>(obj);
        const auto m = metrics(widget->window()->size());
        auto* layout = widget->layout();
        if (auto* tabs = qobject_cast<QTabWidget*>(widget)) {
            const bool compact = m.control == 36;
            if (tabs->property("compact") != QVariant(compact)) {
                tabs->setProperty("compact", compact);
                repolish(tabs);
                repolish(tabs->tabBar());
            }
            // Native corner widgets follow the platform's shorter tab height.
            // Center the wallet action on the same baseline as the custom tabs.
            if (auto* back = tabs->findChild<QPushButton*>("backToWallet", Qt::FindDirectChildrenOnly)) {
                const int width = back->sizeHint().width();
                const int x = tabs->width() - m.side - width;
                back->setVisible(x > tabs->tabBar()->sizeHint().width() + m.gap);
                back->setGeometry(x, (m.navigation - m.control) / 2, width, m.control);
                back->raise();
            }
        } else if (auto* toolbar = qobject_cast<QToolBar*>(widget)) {
            const bool compact = m.control == 36;
            if (toolbar->property("compact") != QVariant(compact)) {
                toolbar->setProperty("compact", compact);
                repolish(toolbar);
                for (auto* button : toolbar->findChildren<QToolButton*>()) repolish(button);
            }
            for (auto* spacer : toolbar->findChildren<QWidget*>("navMargin")) {
                spacer->setFixedWidth(m.side - (compact ? 5 : 12));
            }
            toolbar->setMinimumHeight(m.navigation);
            for (auto* button : toolbar->findChildren<QToolButton*>()) {
                if (button->defaultAction()) button->setMinimumHeight(m.navigation - 1);
            }
        } else if (widget->objectName() == "brandBar" || widget->objectName() == "networkStatus") {
            layout->setContentsMargins(m.side, 0, m.side, 0);
            widget->setMinimumHeight(widget->objectName() == "brandBar" ? 53 : m.footer);
        } else {
            if (widget->property("widePage") != QVariant(m.control == 40)) {
                widget->setProperty("widePage", m.control == 40);
                for (auto* control : widget->findChildren<QWidget*>()) {
                    if (qobject_cast<QScrollArea*>(control) || control->objectName() == "labelBalance" || qobject_cast<QLineEdit*>(control) || qobject_cast<QComboBox*>(control) || qobject_cast<QAbstractSpinBox*>(control)) {
                        repolish(control);
                    }
                }
            }
            layout->setContentsMargins(m.side, m.padding, m.side, m.padding);
            layout->setSpacing(m.gap);
            if (widget->objectName() == "OverviewPage") {
                if (auto* grid = widget->findChild<QHBoxLayout*>("horizontalLayout")) {
                    grid->setSpacing(m.gap);
                    if (auto* left = widget->findChild<QVBoxLayout*>("verticalLayout_2")) left->setSpacing(m.gap);
                    grid->setStretch(0, m.control == 36 ? 43 : 42);
                    grid->setStretch(1, m.control == 36 ? 57 : 58);
                }
            }
            if (widget->objectName() == "SendCoinsDialog") {
                if (auto* area = widget->findChild<QScrollArea*>("scrollArea")) {
                    const int inset = m.padding - 4;
                    area->widget()->layout()->setContentsMargins(inset, inset, inset, inset);
                }
                if (auto* grid = widget->findChild<QVBoxLayout*>("entries")) {
                    for (int i = 0; i < grid->count(); ++i) {
                        auto* fields = grid->itemAt(i)->widget()->findChild<QGridLayout*>("gridLayout");
                        if (fields) fields->setVerticalSpacing(m.control == 36 ? 12 : 18);
                    }
                }
            }
            for (auto* frame : widget->findChildren<QFrame*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (frame->property("card").toBool() && frame->layout() && !frame->property("flush").toBool()) {
                    frame->layout()->setContentsMargins(m.padding, m.padding, m.padding, frame->objectName() == "frame_2" ? 8 : m.padding);
                }
            }
            for (auto* button : widget->findChildren<QPushButton*>()) {
                if (!button->property("link").toBool() && !button->property("flat").toBool() && !button->text().isEmpty() && button->maximumHeight() >= m.control) button->setMinimumHeight(m.control);
            }
        }
        return false;
    }
};

QPixmap draw(Symbol symbol, const QColor& color)
{
    QPixmap pm(48, 48);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2, 2);
    p.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (symbol) {
    case Symbol::Folder:
        p.drawPolygon(QPolygon({{2, 5}, {9, 5}, {12, 8}, {22, 8}, {22, 20}, {2, 20}}));
        break;
    case Symbol::Warning:
        p.drawPolygon(QPolygon({{12, 2}, {23, 21}, {1, 21}}));
        p.drawLine(12, 9, 12, 14);
        p.drawPoint(12, 17);
        break;
    case Symbol::Info:
        p.drawEllipse(2, 2, 20, 20);
        p.drawPoint(12, 7);
        p.drawLine(12, 10, 12, 17);
        break;
    case Symbol::Shield:
        p.drawPolygon(QPolygon({{12, 2}, {21, 6}, {20, 15}, {17, 19}, {12, 22}, {7, 19}, {4, 15}, {3, 6}}));
        p.drawPolyline(QPolygon({{8, 12}, {11, 15}, {16, 9}}));
        break;
    case Symbol::Eye:
        p.drawPolygon(QPolygon({{1, 12}, {7, 6}, {12, 5}, {17, 6}, {23, 12}, {17, 18}, {12, 19}, {7, 18}}));
        p.drawEllipse(QPoint(12, 12), 3, 3);
        break;
    case Symbol::People:
        p.drawEllipse(QPoint(9, 7), 4, 4);
        p.drawArc(2, 14, 14, 14, 0, 180*16);
        p.drawArc(14, 4, 6, 6, -80*16, 160*16);
        p.drawArc(12, 14, 10, 10, 0, 80*16);
        break;
    case Symbol::Pen:
        p.drawPolygon(QPolygon({{2, 21}, {3, 16}, {17, 2}, {22, 7}, {8, 21}}));
        p.drawLine(13, 6, 18, 11);
        p.drawLine(13, 21, 22, 21);
        break;
    case Symbol::Overview:
        for (int x : {3, 14}) {
            for (int y : {3, 14}) p.drawRect(x, y, 7, 7);
        }
        break;
    case Symbol::Receive:
        p.translate(24, 24);
        p.rotate(180);
        [[fallthrough]];
    case Symbol::Send:
        p.drawLine(5, 19, 19, 5);
        p.drawPolyline(QPolygon({{6, 5}, {19, 5}, {19, 18}}));
        break;
    case Symbol::Transactions:
        p.drawPolyline(QPolygon({{3, 7}, {20, 7}, {16, 3}}));
        p.drawPolyline(QPolygon({{21, 17}, {4, 17}, {8, 21}}));
        break;
    case Symbol::Flask:
        p.drawLine(9, 3, 15, 3);
        p.drawPolyline(QPolygon({{10, 3}, {10, 9}, {4, 21}, {20, 21}, {14, 9}, {14, 3}}));
        p.drawLine(8, 13, 16, 13);
        break;
    case Symbol::Network:
        for (QPoint pt : {QPoint(12, 5), QPoint(5, 18), QPoint(19, 18)}) p.drawEllipse(pt, 3, 3);
        p.drawLine(8, 18, 16, 18);
        p.drawLine(6, 15, 10, 8);
        p.drawLine(18, 15, 14, 8);
        break;
    case Symbol::Block:
        p.drawPolygon(QPolygon({{12, 2}, {3, 7}, {3, 17}, {12, 22}, {21, 17}, {21, 7}}));
        p.drawPolyline(QPolygon({{3, 7}, {12, 12}, {21, 7}}));
        p.drawLine(12, 12, 12, 22);
        break;
    case Symbol::Synced:
    case Symbol::Clock:
        p.drawEllipse(2, 2, 20, 20);
        if (symbol == Symbol::Synced) p.drawPolyline(QPolygon({{7, 12}, {10, 15}, {16, 9}}));
        else p.drawPolyline(QPolygon({{12, 6}, {12, 12}, {16, 14}}));
        break;
    case Symbol::Connections:
        for (int i = 0; i < 4; ++i) p.drawLine(4 + 5*i, 20, 4 + 5*i, 17 - 4*i);
        break;
    case Symbol::Locked:
    case Symbol::Open:
        p.drawRect(5, 10, 14, 11);
        p.drawLine(8, 10, 8, 7);
        p.drawArc(8, 3, 8, 8, 0, 180*16);
        if (symbol == Symbol::Locked) p.drawLine(16, 7, 16, 10);
        p.drawLine(12, 15, 12, 17);
        break;
    }
    return pm;
}
} // namespace

// Cyan and teal reach 8.99:1 and 7.11:1 on the dark surface, but only
// 1.82:1 and 2.31:1 on white. Keep the approved navy tile in light mode.
static bool useNavyTile()
{
    return surface().lightness() >= 128;
}

QIcon applicationIcon()
{
    static const QIcon tile = [] {
        QIcon icon(":/icons/reliquiae-app");
        // Use the same pixel-aligned small rendition as the platform icons.
        icon.addFile(":/icons/reliquiae-16", QSize(16, 16));
        return icon;
    }();
    return tile;
}

QIcon brandIcon()
{
    static const QIcon symbol(":/icons/reliquiae");
    return useNavyTile() ? applicationIcon() : symbol;
}

QPixmap wordmark(int width, qreal scale)
{
    QPixmap artwork(useNavyTile() ? ":/icons/reliquiae-wordmark-light" : ":/icons/reliquiae-wordmark");
    auto result = artwork.scaledToWidth(qRound(width * scale), Qt::SmoothTransformation);
    result.setDevicePixelRatio(scale);
    return result;
}

static void updateBrand(QWidget* bar)
{
    auto* mark = bar->findChild<QLabel*>("brandMark");
    mark->setPixmap(brandIcon().pixmap(mark->size()));
    auto* flask = bar->findChild<QLabel*>("testFlask");
    flask->setPixmap(icon(Symbol::Flask, colors->accent).pixmap(16));
}

QColor line() { return colors->line; }
QColor tint(bool incoming) { return incoming ? colors->mint : colors->tint; }
QColor surface() { return colors->surface; }
QColor accent() { return colors->accent; }
QColor success() { return colors->success; }
QColor attention() { return colors->attention; }
QColor muted() { return colors->muted; }

bool active()
{
    return QCoreApplication::applicationName() == "Reliquiae";
}

QString abbreviated(const QString& value)
{
    return value.size() > 25 ? QString(value.left(12) + "…" + value.right(10)) : value;
}

QString signerSlots(int bitmap)
{
    QStringList numbers;
    for (int i = 0; i < 4; ++i) {
        if (bitmap & (1 << i)) numbers << QString::number(i);
    }
    return numbers.join(", ");
}

QString productName()
{
    return active() ? "Reliquiae" : PACKAGE_NAME;
}

QString title(const QString& text)
{
    if (text.endsWith(SUFFIX)) return text;
    return (text.isEmpty() ? QString("Reliquiae") : text) + " · " + SUFFIX;
}

static QFont interfaceFont()
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (QFontInfo(font).pixelSize() <= 17) font.setPointSizeF(15.0 * 72 / qApp->primaryScreen()->logicalDotsPerInch());
    return font;
}

void install()
{
    qApp->installEventFilter(new WindowFilter(qApp));
    qApp->setFont(interfaceFont());
    // Keep Qt's system palette intact so Cocoa can notify us about appearance changes.
    QObject::connect(qApp, &QGuiApplication::paletteChanged, qApp, [] { applyAppearance(); }, Qt::QueuedConnection);
    applyAppearance();
}

static const Colors* theme(QString choice)
{
    const bool dark = choice == "dark" || (choice == "system" && qApp->palette().window().color().lightness() < 128);
    const auto* palette = dark ? &DARK : &LIGHT;
#ifdef Q_OS_MAC
    if (qApp->platformName() == "cocoa" && IncreaseContrast()) {
        // Preserve the chosen theme and strengthen secondary text, controls
        // and separators when macOS Increase Contrast is enabled.
        static Colors contrast;
        contrast = *palette;
        contrast.muted = contrast.ink;
        contrast.field = contrast.ink;
        contrast.line = contrast.edge = palette->muted;
        return &contrast;
    }
#endif
    return palette;
}

void applyAppearance()
{
    // Cocoa can otherwise skip buttons and checkboxes when tabbing. Keep
    // this local to the pqtest application, without changing OS settings.
    qApp->styleHints()->setTabFocusBehavior(Qt::TabFocusAllControls);
    colors = theme(QSettings().value("appearance", "system").toString());
    qApp->setStyleSheet(sheet(*colors));
    const auto palette = paletteFor(*colors);
    for (auto* widget : qApp->allWidgets()) {
        if (needsPalette(widget)) widget->setPalette(palette);
        if (widget->objectName() == "brandBar") updateBrand(widget);
        if (widget->objectName() == "aboutLogo" && !widget->isHidden()) {
            auto* logo = qobject_cast<QLabel*>(widget);
            if (logo) logo->setPixmap(wordmark(logo->width(), logo->devicePixelRatioF()));
        }
    }
}

Metrics metrics(const QSize& size)
{
    return size.width() <= 1150 || size.height() <= 760 ? Metrics{28, 20, 15, 36, 55, 40} : Metrics{49, 26, 20, 40, 63, 44};
}

void setInvalid(QWidget* field, bool invalid)
{
    if (field->property("invalid").toBool() == invalid) return;
    field->setProperty("invalid", invalid);
    repolish(field);
}

void setupTabs(QTabWidget* tabs)
{
    auto* bar = tabs->tabBar();
    bar->setExpanding(false);
    bar->setDrawBase(false);
    bar->setElideMode(Qt::ElideNone);
    bar->setUsesScrollButtons(true);
    bar->setFocusPolicy(Qt::StrongFocus);
}

void trackLayout(QWidget* widget)
{
    widget->installEventFilter(new LayoutFilter(widget));
}

void stylePage(QWidget* page, const QString& heading)
{
    trackLayout(page);
    if (!heading.isEmpty()) {
        auto* label = new QLabel(heading, page);
        label->setObjectName("pageHeading");
        static_cast<QVBoxLayout*>(page->layout())->insertWidget(0, label);
    }
}

QLabel* label(const QString& text, const char* role)
{
    auto* result = new QLabel;
    result->setTextFormat(Qt::PlainText);
    result->setText(text);
    if (role) result->setProperty(role, true);
    return result;
}

QFrame* divider()
{
    auto* frame = new QFrame;
    frame->setObjectName("divider");
    frame->setFixedHeight(1);
    return frame;
}

QHBoxLayout* pageHeading(QWidget* page, const QString& heading)
{
    trackLayout(page);
    auto* row = new QHBoxLayout;
    auto* title = label(heading);
    title->setMinimumHeight(36);
    title->setObjectName("pageHeading");
    row->addWidget(title);
    row->addStretch();
    static_cast<QVBoxLayout*>(page->layout())->insertLayout(0, row);
    return row;
}

QHBoxLayout* sheetHeading(const QString& heading, Symbol symbol, QPushButton*& close)
{
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* arrow = new QLabel;
    arrow->setPixmap(icon(symbol, accent()).pixmap(22));
    arrow->setFixedWidth(22);
    row->addWidget(arrow);
    row->addWidget(label(heading, "dialogTitle"), 1);
    close = new QPushButton("×");
    close->setProperty("flat", true);
    close->setAccessibleName(QObject::tr("Close"));
    close->setAutoDefault(false);
    row->addWidget(close);
    return row;
}

QFrame* notice(const QString& message, bool warning)
{
    auto* box = new QFrame;
    box->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    box->setProperty(warning ? "warning" : "information", true);
    auto* row = new QHBoxLayout(box);
    row->setContentsMargins(16, 16, 16, 16);
    row->setSpacing(10);
    auto* mark = new QLabel;
    mark->setPixmap(icon(warning ? Symbol::Warning : Symbol::Info, warning ? attention() : accent()).pixmap(18));
    row->addWidget(mark, 0, Qt::AlignTop);
    auto* text = label(message);
    text->setObjectName("noticeText");
    text->setWordWrap(true);
    row->addWidget(text, 1);
    return box;
}

QVBoxLayout* paymentSheet(QDialog* dialog, const QString& heading, bool receive)
{
    const auto symbol = dialog->objectName() == "transactionDetail" ? Symbol::Transactions : receive ? Symbol::Receive : Symbol::Send;
    return dialogSheet(dialog, heading, symbol, receive ? 518 : 576);
}

QVBoxLayout* dialogSheet(QDialog* dialog, const QString& heading, Symbol symbol, int minimum_height)
{
    dialog->setWindowTitle(title(heading));
    dialog->setWindowModality(Qt::WindowModal);
    const bool intro = symbol == Symbol::Folder;
    if (intro) {
        // Intro precedes network selection from the config file. Scope the
        // early stylesheet to this window in case the final chain changes.
        if (!active()) {
            const auto previous = qApp->styleHints()->tabFocusBehavior();
            qApp->styleHints()->setTabFocusBehavior(Qt::TabFocusAllControls);
            QObject::connect(dialog, &QObject::destroyed, qApp, [previous] {
                qApp->styleHints()->setTabFocusBehavior(previous);
            });
            // QSettings uses the organization domain on Apple platforms.
#ifdef Q_OS_MAC
            const auto org = qApp->organizationDomain();
#else
            const auto org = qApp->organizationName();
#endif
            QSettings settings(QSettings::defaultFormat(), QSettings::UserScope, org, "Reliquiae");
            colors = theme(settings.value("appearance", "system").toString());
            dialog->setFont(interfaceFont());
            dialog->setPalette(paletteFor(*colors));
            dialog->setStyleSheet(sheet(*colors));
        }
    } else {
        dialog->setWindowFlag(Qt::FramelessWindowHint);
        dialog->setAttribute(Qt::WA_TranslucentBackground);
    }
    auto* root = new QVBoxLayout(dialog);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    auto* card = new QFrame;
    card->setObjectName("paymentSheet");
    if (intro) {
        root->addWidget(header(false));
        root->addStretch();
        root->addWidget(card, 0, Qt::AlignHCenter);
        root->addStretch();
    } else {
        root->addWidget(card);
    }
    auto* body = new QVBoxLayout(card);
    body->setContentsMargins(26, 26, 26, 26);
    body->setSpacing(20);
    card->setMinimumSize(630, minimum_height);
    QPushButton* close;
    body->addLayout(sheetHeading(heading, symbol, close));
    QObject::connect(close, &QPushButton::clicked, dialog, &QDialog::reject);

    if (dialog->parentWidget()) {
        auto* window = dialog->parentWidget()->window();
        if (auto* opener = window->focusWidget()) {
            QObject::connect(dialog, &QDialog::finished, opener, [opener] {
                if (opener->isVisible() && opener->isEnabled()) opener->setFocus();
            });
        }
        auto* scrim = new QFrame(window);
        scrim->setObjectName("bgWidget");
        auto bounds = window->rect();
        if (auto* bar = window->findChild<QFrame*>("brandBar", Qt::FindDirectChildrenOnly)) bounds.setTop(bar->geometry().bottom() + 1);
        scrim->setGeometry(bounds);
        scrim->show();
        QObject::connect(dialog, &QDialog::finished, scrim, &QWidget::hide);
        QObject::connect(dialog, &QObject::destroyed, scrim, &QObject::deleteLater);
    }
    return body;
}

QFrame* addressBox(QLabel* address, const QString& caption)
{
    auto* box = new QFrame;
    box->setObjectName("addressBox");
    box->setMinimumHeight(78);
    auto* layout = new QVBoxLayout(box);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(9);
    layout->addWidget(label(caption, "muted"));
    if (address->objectName().isEmpty()) address->setObjectName("reviewAddress");
    address->setTextFormat(Qt::PlainText);
    address->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    auto font = GUIUtil::fixedPitchFont(QSettings().value("UseEmbeddedMonospacedFont", true).toBool());
    font.setPixelSize(13);
    address->setFont(font);
    address->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
    address->setAccessibleName(caption);
    address->setAccessibleDescription(address->text());
    address->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    address->setMinimumHeight(std::max(20, address->fontMetrics().height()));
    layout->addWidget(address);
    return box;
}

QIcon icon(Symbol symbol, const QColor& color)
{
    if (color.isValid()) return QIcon(draw(symbol, color));
    QIcon result;
    result.addPixmap(draw(symbol, colors->muted));
    result.addPixmap(draw(symbol, colors->accent), QIcon::Normal, QIcon::On);
    result.addPixmap(draw(symbol, colors->accent), QIcon::Active, QIcon::On);
    return result;
}

QWidget* header(bool node, QMenuBar* menu)
{
    auto* bar = new QFrame;
    bar->setObjectName("brandBar");
    auto* row = new QHBoxLayout(bar);
    row->setSpacing(7);
    auto* mark = new QLabel;
    mark->setFixedSize(31, 31);
    mark->setAlignment(Qt::AlignCenter);
    mark->setObjectName("brandMark");
    row->addWidget(mark);
    auto* brand = new QLabel(node ? QObject::tr("Reliquiae Node") : "Reliquiae");
    brand->setObjectName("brand");
    row->addWidget(brand);
    if (menu && !menu->isNativeMenuBar()) {
        row->addSpacing(13);
        row->addWidget(menu, 0, Qt::AlignVCenter);
    }
    row->addStretch();
    auto* flask = new QLabel;
    flask->setObjectName("testFlask");
    row->addWidget(flask);
    auto* test = new QLabel(SUFFIX);
    test->setObjectName("testNetwork");
    row->addWidget(test);
    updateBrand(bar);
    trackLayout(bar);
    return bar;
}

Status::Status(bool wallet)
{
    setObjectName("networkStatus");
    setAccessibleName(tr("Network status"));
    setAccessibleDescription(tr("Network, block height, synchronization and connections"));
    auto* row = new QHBoxLayout(this);
    row->setSpacing(13);
    auto add = [row](const QString& name, const QString& text, bool divider) {
        if (divider) {
            auto* line = new QFrame;
            line->setObjectName("separator");
            line->setFixedSize(1, 15);
            row->addWidget(line);
        }
        auto* button = new QToolButton;
        button->setObjectName(name);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setText(text);
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        row->addWidget(button);
        return button;
    };
    network = add("network", tr("Test network"), false);
    block = add("block", {}, true);
    row->addStretch();
    sync = add("syncing", tr("Syncing"), false);
    connections = add("connections", {}, true);
    encryption = add("encryption", {}, false);
    network->setAccessibleName(network->text());
    network->setAccessibleDescription(tr("Open test network information"));
    block->setAccessibleDescription(tr("Current block height. Open node information."));
    connections->setAccessibleDescription(tr("Open network controls and peer information"));
    encryption->setAccessibleName(tr("Wallet encryption"));
    encryption->setAccessibleDescription(tr("Open wallet settings"));
    encryption->setVisible(wallet);
    block->setAccessibleName(tr("Block height unknown"));
    sync->setAccessibleName(sync->text());
    sync->setAccessibleDescription(tr("Show synchronization progress"));
    connections->setAccessibleName(tr("Connection count unknown"));
    updateIcons();
    trackLayout(this);
}

void Status::updateIcons()
{
    network->setIcon(QIcon(draw(Symbol::Network, colors->accent)));
    block->setIcon(icon(Symbol::Block));
    sync->setIcon(QIcon(m_synced ? draw(Symbol::Synced, colors->success) : draw(Symbol::Clock, colors->attention)));
    connections->setIcon(icon(Symbol::Connections));
    encryption->setIcon(icon(encryption->property("locked").toBool() ? Symbol::Locked : Symbol::Open));
}

void Status::changeEvent(QEvent* event)
{
    QFrame::changeEvent(event);
    if (event->type() == QEvent::PaletteChange) updateIcons();
}

void Status::setTip(int height, bool synced, double progress, const QString& tooltip)
{
    block->setText(tr("Block %1").arg(QLocale().toString(height)));
    block->setAccessibleName(block->text());
    block->setToolTip(tooltip);
    sync->setText(synced ? tr("Synced") : tr("Syncing · %1%").arg(progress * 100, 0, 'f', 1));
    sync->setAccessibleName(sync->text());
    sync->setAccessibleDescription(synced ? tr("Open node information") : tr("Show synchronization progress"));
    sync->setToolTip(tooltip);
    if (m_synced != synced) {
        m_synced = synced;
        sync->setObjectName(synced ? "synced" : "syncing");
        repolish(sync);
        updateIcons();
    }
}

void Status::setConnections(int count, bool enabled)
{
    connections->setText(enabled ? (count == 1 ? tr("1 connection") : tr("%1 connections").arg(count)) : tr("Network disabled"));
    connections->setAccessibleName(connections->text());
}
} // namespace Reliquiae
