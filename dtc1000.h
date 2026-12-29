#pragma once

#include <QObject>
#include <QModbusClient>
#include <QModbusReply>
#include <QModbusRtuSerialClient>
#include <QModbusDataUnit>
#include <QRegularExpression>
#include <QSerialPort>
#include <QVariant>
#include <QTcpSocket>
#include <QtEndian>
#include <QTimer>

class dtc1000 : public QObject
{
    Q_OBJECT

public:

    dtc1000(QObject *parent = nullptr);
    ~dtc1000() = default;


    void setSerialConnectionOptions(const QString &portName,
                                    QSerialPort::BaudRate baudRate,
                                    QSerialPort::Parity parity,
                                    QSerialPort::DataBits dataBits,
                                    QSerialPort::StopBits stopBits);

    void setModbusEnabled();    // Не умеет работать с ASCII
    void setModbusDisabled();
    bool isModbusEnabled() const;

    enum class TcpFormat { Auto, Rtu, Ascii };
    void setTcpEnabled(const QString &host, int port, TcpFormat format = TcpFormat::Auto);
    bool isTcpActive() const;
    void setTcpDisabled();
    bool isTcpEnabled() const;

    void setSerialEnabled();    // Для работы с ASCII
    void setSerialDisabled();
    bool isSerialEnabled() const;

    void requestUpdate();

    void readRegTcp(uint16_t reg);

    void writeReg(uint16_t reg, int16_t data);
    void writeRegTcp(uint16_t reg, int16_t data);
    void writeBit(quint16 reg, int bit, bool value);
    void writeBitTcp(quint16 reg, int bit, bool value);

    void changeToRtu();

    uint8_t slaveID = 1;
    QList<QString> registers;
    uint8_t rx_counter = 0, tx_counter = 0;


private:
    void processNextRequest();

private slots:
    void onTcpConnected();
    void onError(QAbstractSocket::SocketError err);
    void onReadyRead(); // Данные пришли в сокет
    void replyCaptured(QModbusReply *reply);

private:
    QModbusClient *m_modbus;    // Для отправки RTU
    QTcpSocket *m_socket;  // Для отправки RTU
    QSerialPort *m_serial;  // Для отправки ASCII
    QModbusReply *m_modbus_reply = nullptr;
    QTimer* m_tmr;
    QByteArray rtu_crc(const QByteArray &payload);
    static QByteArray asciiFrame(const QByteArray &payload);
    static QByteArray requestPayload(quint8 id, quint8 function, quint16 reg, quint16 value);
    struct RegisterRequest {
        quint8 function;
        quint16 address;
        quint16 value;
        int bit = -1; // >= 0: read-modify-write, value is 0 or 1
    };
    QList<RegisterRequest> m_requestQueue;
    RegisterRequest m_serialPending{};
    void enqueueSerialWrite(RegisterRequest request);
    void enqueueTcpWrite(RegisterRequest request);
    static quint16 modifiedBit(quint16 raw, int bit, bool value);
    QList<RegisterRequest> m_tcpQueue;
    QByteArray m_tcpRx;
    QByteArray m_tcpPayload;
    QTimer *m_tcpTimer;
    TcpFormat m_tcpRequested = TcpFormat::Auto;
    TcpFormat m_tcpFormat = TcpFormat::Rtu;
    RegisterRequest m_tcpPending{};
    bool m_tcpBusy = false;
    bool m_tcpReady = false;
    void processNextTcpRequest();
    void sendTcpRequest(RegisterRequest request);
    void tcpTimeout();
    void resetTcp();
    void handleTcpFrame(const QByteArray &payload);
    void failTcp(const QString &message);

signals:
    void dataReceived(const QString &addr, int val);
    void infoMessage(const QString &str); // Передача информации в терминал UI
};


