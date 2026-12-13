// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_RELIQUIAESTYLE_H
#define BITCOIN_QT_RELIQUIAESTYLE_H

#include <QFrame>
#include <QIcon>

class QMenuBar;
class QToolButton;

namespace Reliquiae {
constexpr auto SUFFIX = "reliquiae-pqtest · Test network · No real value";

bool active();
QColor surface();
QColor accent();
QColor success();
QColor attention();
QColor muted();
QString productName();
void install();
void applyAppearance();
QString title(const QString& text);

struct Metrics {
    int side, padding, gap, control, navigation, footer;
};
Metrics metrics(const QSize& size);
void trackLayout(QWidget* widget);
void stylePage(QWidget* page, const QString& heading);

enum class Symbol { Overview, Send, Receive, Transactions, Flask, Network, Block, Synced, Clock, Connections, Locked, Open };
QIcon icon(Symbol symbol);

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
