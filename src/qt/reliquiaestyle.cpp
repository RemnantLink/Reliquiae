// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/reliquiaestyle.h>

#include <config/bitcoin-config.h>

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QFontDatabase>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QStyle>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace Reliquiae {
namespace {
struct Colors {
    QString canvas, surface, subtle, line, edge, field, ink, muted, accent, tint,
            primary, on_primary, success, mint, attention, sand, focus, veil;
};
const Colors LIGHT{"#f4f5f9", "#ffffff", "#f7f8fb", "#dfe2eb", "#c9cdd9", "#878ea2", "#1c2033",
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
                    if (qobject_cast<QLineEdit*>(control) || qobject_cast<QComboBox*>(control) || qobject_cast<QAbstractSpinBox*>(control)) {
                        repolish(control);
                    }
                }
            }
            layout->setContentsMargins(m.side, m.padding, m.side, m.padding);
            layout->setSpacing(m.gap);
            if (widget->objectName() == "OverviewPage") {
                if (auto* grid = widget->findChild<QHBoxLayout*>("horizontalLayout")) {
                    grid->setSpacing(m.gap);
                    grid->setStretch(0, m.control == 36 ? 43 : 42);
                    grid->setStretch(1, m.control == 36 ? 57 : 58);
                }
            }
            for (auto* frame : widget->findChildren<QFrame*>(QString(), Qt::FindDirectChildrenOnly)) {
                if (frame->property("card").toBool() && frame->layout()) {
                    frame->layout()->setContentsMargins(m.padding, m.padding, m.padding, m.padding);
                }
            }
            for (auto* button : widget->findChildren<QPushButton*>()) {
                if (!button->text().isEmpty() && button->maximumHeight() >= m.control) button->setMinimumHeight(m.control);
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

static void updateBrand(QWidget* bar)
{
    QPixmap logo(":/icons/reliquiae");
    QPainter painter(&logo);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(logo.rect(), colors->accent);
    painter.end();
    bar->findChild<QLabel*>("brandMark")->setPixmap(logo);
    auto* flask = bar->findChild<QLabel*>("testFlask");
    flask->setPixmap(draw(Symbol::Flask, colors->accent).scaled(16, 16, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

QColor surface() { return colors->surface; }
QColor accent() { return colors->accent; }
QColor success() { return colors->success; }
QColor attention() { return colors->attention; }
QColor muted() { return colors->muted; }

bool active()
{
    return QCoreApplication::applicationName() == "Reliquiae";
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

void install()
{
    qApp->installEventFilter(new WindowFilter(qApp));
    QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    if (QFontInfo(font).pixelSize() <= 17) font.setPointSizeF(15.0 * 72 / qApp->primaryScreen()->logicalDotsPerInch());
    qApp->setFont(font);
    // Keep Qt's system palette intact so Cocoa can notify us about appearance changes.
    QObject::connect(qApp, &QGuiApplication::paletteChanged, qApp, [] { applyAppearance(); }, Qt::QueuedConnection);
    applyAppearance();
}

void applyAppearance()
{
    QString choice = QSettings().value("appearance", "system").toString();
    if (qApp->platformName() == "offscreen" && !qEnvironmentVariableIsEmpty("RELIQUIAE_QT_THEME")) {
        choice = qEnvironmentVariable("RELIQUIAE_QT_THEME");
    }
    const bool dark = choice == "dark" || (choice == "system" && qApp->palette().window().color().lightness() < 128);
    colors = dark ? &DARK : &LIGHT;
    qApp->setStyleSheet(sheet(*colors));
    const auto palette = paletteFor(*colors);
    for (auto* widget : qApp->allWidgets()) {
        if (needsPalette(widget)) widget->setPalette(palette);
        if (widget->objectName() == "brandBar") updateBrand(widget);
    }
}

Metrics metrics(const QSize& size)
{
    return size.width() <= 1150 || size.height() <= 760 ? Metrics{28, 20, 15, 36, 55, 40} : Metrics{49, 26, 20, 40, 63, 44};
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

QIcon icon(Symbol symbol)
{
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
    mark->setScaledContents(true);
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
    encryption->setVisible(wallet);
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
    block->setToolTip(tooltip);
    sync->setText(synced ? tr("Synced") : tr("Syncing · %1%").arg(progress * 100, 0, 'f', 1));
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
}
} // namespace Reliquiae
