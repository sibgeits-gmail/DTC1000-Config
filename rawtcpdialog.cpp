#include "rawtcpdialog.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QLabel>
#include <QDateTime>
#include <QRegularExpression>
#include <QMessageBox>
#include <QCheckBox>
#include <QFontDatabase>

RawTcpDialog::RawTcpDialog(const QString &host, int port, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Raw TCP terminal"));
    resize(730, 520);
    socket = new QTcpSocket(this);
    connectTimer = new QTimer(this);
    connectTimer->setSingleShot(true);
    connectTimer->setInterval(5000);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    hostEdit = new QLineEdit(host, this);
    portEdit = new QSpinBox(this);
    portEdit->setRange(1, 65535);
    portEdit->setValue(port >= 1 && port <= 65535 ? port : 4001);
    form->addRow(tr("Host:"), hostEdit);
    form->addRow(tr("Port:"), portEdit);
    layout->addLayout(form);
    auto *connection = new QHBoxLayout;
    connectButton = new QPushButton(tr("Connect"), this);
    disconnectButton = new QPushButton(tr("Disconnect"), this);
    connection->addWidget(connectButton);
    connection->addWidget(disconnectButton);
    layout->addLayout(connection);
    format = new QComboBox(this);
    format->addItems({"HEX", "ASCII"});
    layout->addWidget(format);
    payload = new QPlainTextEdit(this);
    payload->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    payload->setMaximumHeight(90);
    payload->setPlaceholderText(tr("HEX: 55 AA 55 ... | ASCII: literal text, \\r and \\n supported"));
    layout->addWidget(payload);
    auto *buttons = new QHBoxLayout;
    sendButton = new QPushButton(tr("Send"), this);
    auto *clear = new QPushButton(tr("Clear log"), this);
    buttons->addWidget(sendButton);
    buttons->addWidget(clear);
    layout->addLayout(buttons);
    layout->addWidget(new QLabel(tr("TX / RX (HEX and escaped ASCII; RX entries are TCP chunks)"), this));
    log = new QPlainTextEdit(this);
    log->setReadOnly(true);
    log->setMaximumBlockCount(3000);
    log->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(log, 1);
    connect(clear, &QPushButton::clicked, log, &QPlainTextEdit::clear);
    connect(connectButton, &QPushButton::clicked, this, [this] {
        if (socket->state() != QAbstractSocket::UnconnectedState || hostEdit->text().trimmed().isEmpty())
            return;
        appendLog(tr("Connecting to %1:%2").arg(hostEdit->text().trimmed()).arg(portEdit->value()));
        connectTimer->start();
        socket->connectToHost(hostEdit->text().trimmed(), quint16(portEdit->value()));
        updateControls();
    });
    connect(disconnectButton, &QPushButton::clicked, this, [this] {
        connectTimer->stop();
        socket->abort();
        updateControls();
    });
    connect(connectTimer, &QTimer::timeout, this, [this] {
        appendLog(tr("Connection timeout"));
        socket->abort();
        updateControls();
    });
    connect(socket, &QTcpSocket::connected, this, [this] {
        connectTimer->stop();
        appendLog(tr("Connected (TCP only)"));
    });
    connect(socket, &QTcpSocket::disconnected, this, [this] {
        appendLog(tr("Disconnected"));
    });
    connect(socket, &QTcpSocket::stateChanged, this, [this](QAbstractSocket::SocketState state) {
        if (state == QAbstractSocket::UnconnectedState) connectTimer->stop();
        updateControls();
    });
    connect(socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        appendLog(tr("Socket error: %1").arg(socket->errorString()));
    });
    connect(socket, &QTcpSocket::readyRead, this, [this] {
        const QByteArray bytes = socket->readAll();
        if (!bytes.isEmpty()) logBytes("RX", bytes);
    });
    connect(sendButton, &QPushButton::clicked, this, &RawTcpDialog::send);
    updateControls();
}

RawTcpDialog::~RawTcpDialog()
{
    connectTimer->stop();
    socket->disconnect(this);
    socket->abort();
}

void RawTcpDialog::updateControls()
{
    const bool idle = socket->state() == QAbstractSocket::UnconnectedState;
    hostEdit->setEnabled(idle);
    portEdit->setEnabled(idle);
    connectButton->setEnabled(idle);
    disconnectButton->setEnabled(!idle);
    sendButton->setEnabled(socket->state() == QAbstractSocket::ConnectedState);
}

void RawTcpDialog::appendLog(const QString &text)
{
    log->appendPlainText(QDateTime::currentDateTime().toString("HH:mm:ss.zzz ") + text);
}

void RawTcpDialog::logBytes(const QString &direction, const QByteArray &bytes)
{
    QString ascii;
    for (unsigned char c : bytes) {
        if (c == '\r') ascii += "\\r";
        else if (c == '\n') ascii += "\\n";
        else if (c == '\\') ascii += "\\\\";
        else if (c >= 32 && c <= 126) ascii += QChar(ushort(c));
        else ascii += QString("\\x%1").arg(c, 2, 16, QChar('0')).toUpper();
    }
    appendLog(QString("%1 [%2 bytes] %3 | %4")
                  .arg(direction).arg(bytes.size())
                  .arg(QString::fromLatin1(bytes.toHex(' ').toUpper()), ascii));
}

void RawTcpDialog::send()
{
    if (socket->state() != QAbstractSocket::ConnectedState) return;
    QString text = payload->toPlainText();
    QByteArray bytes;
    if (format->currentIndex() == 0) {
        text.remove(QRegularExpression("\\s+"));
        static const QRegularExpression valid("^[0-9A-Fa-f]+$");
        if (text.isEmpty() || text.size() % 2 || !valid.match(text).hasMatch()) {
            QMessageBox::warning(this, tr("Invalid HEX"), tr("Enter complete HEX bytes, optionally separated by spaces."));
            return;
        }
        bytes = QByteArray::fromHex(text.toLatin1());
    } else {
        for (qsizetype i = 0; i < text.size(); ++i) {
            const auto c = text.at(i);
            if (c == QChar('\\') && i + 1 < text.size()) {
                const auto next = text.at(i + 1);
                if (next == QChar('r') || next == QChar('n') || next == QChar('\\')) {
                    bytes.append(next == QChar('r') ? '\r' : next == QChar('n') ? '\n' : '\\');
                    ++i;
                    continue;
                }
            }
            if (c.unicode() > 127) {
                QMessageBox::warning(this, tr("Invalid ASCII"), tr("Only ASCII characters are supported."));
                return;
            }
            bytes.append(char(c.unicode()));
        }
    }
    if (bytes.isEmpty()) return;
    const qint64 accepted = socket->write(bytes);
    if (accepted > 0) logBytes("TX queued", bytes.left(accepted));
    if (accepted != bytes.size()) appendLog(tr("Incomplete write: %1 / %2 bytes accepted").arg(accepted).arg(bytes.size()));
}
