#pragma once

#include <QDialog>
#include <QTcpSocket>
#include <QTimer>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QComboBox>
#include <QPushButton>
#include <QSpinBox>

class RawTcpDialog : public QDialog
{
public:
    explicit RawTcpDialog(const QString &host, int port, QWidget *parent = nullptr);
    ~RawTcpDialog() override;

private:
    QTcpSocket *socket;
    QTimer *connectTimer;
    QLineEdit *hostEdit;
    QSpinBox *portEdit;
    QComboBox *format;
    QPlainTextEdit *payload;
    QPlainTextEdit *log;
    QPushButton *connectButton;
    QPushButton *disconnectButton;
    QPushButton *sendButton;
    void updateControls();
    void send();
    void appendLog(const QString &text);
    void logBytes(const QString &direction, const QByteArray &bytes);
};
