// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_RELIQUIAESTYLE_H
#define BITCOIN_QT_RELIQUIAESTYLE_H

#include <QFrame>
#include <QIcon>

class QDialog;
class QHBoxLayout;
class QLabel;
class QVBoxLayout;
class QMenuBar;
class QTabWidget;
class QPushButton;
class QToolButton;

namespace Reliquiae {
constexpr auto SUFFIX = "reliquiae-pqtest · Test network · No real value";

bool active();
QColor surface();
QIcon applicationIcon();
QIcon brandIcon();
QPixmap wordmark(int width, qreal scale);
void setInvalid(QWidget* field, bool invalid);
QColor accent();
QColor success();
QColor attention();
QColor muted();
QString abbreviated(const QString& value);
QString signerSlots(int bitmap);
QString productName();
void install();
void applyAppearance();
QString title(const QString& text);

struct Metrics {
    int side, padding, gap, control, navigation, footer;
};
Metrics metrics(const QSize& size);
void setupTabs(QTabWidget* tabs);
void trackLayout(QWidget* widget);
void stylePage(QWidget* page, const QString& heading);

QHBoxLayout* pageHeading(QWidget* page, const QString& heading);
QLabel* label(const QString& text, const char* role = nullptr);
QFrame* divider();
QVBoxLayout* paymentSheet(QDialog* dialog, const QString& heading, bool receive);
QFrame* addressBox(QLabel* address, const QString& caption);
QColor line();
QColor tint(bool incoming);

enum class Symbol { Shield, Eye, People, Pen, Overview, Send, Receive, Transactions, Flask, Network, Block, Synced, Clock, Connections, Locked, Open, Folder, Warning, Info };
QIcon icon(Symbol symbol, const QColor& color = {});

QVBoxLayout* dialogSheet(QDialog* dialog, const QString& heading, Symbol symbol, int minimum_height);
QHBoxLayout* sheetHeading(const QString& heading, Symbol symbol, QPushButton*& close);
QFrame* notice(const QString& message, bool warning = false);
QWidget* header(bool node, QMenuBar* menu = nullptr);

class Status : public QFrame
{
public:
    explicit Status(bool wallet);
    QToolButton *network, *block, *sync, *connections, *encryption;
    void setTip(int height, bool synced, double progress, const QString& tooltip);
    void setConnections(int count, bool enabled);

protected:
    void changeEvent(QEvent* event) override;

private:
    void updateIcons();
    bool m_synced{false};
};
} // namespace Reliquiae
#endif // BITCOIN_QT_RELIQUIAESTYLE_H
