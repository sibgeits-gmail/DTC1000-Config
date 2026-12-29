#include "dtc1000.h"
#include <QEventLoop>
#include <QDebug>
#include <QSet>

dtc1000::dtc1000(QObject *parent)
    : QObject{parent}
{
    m_modbus = new QModbusRtuSerialClient(this);
    m_serial = new QSerialPort(this);
    m_socket = new QTcpSocket(this);
    m_tmr = new QTimer(this);
    m_tcpTimer = new QTimer(this);
    m_tcpTimer->setSingleShot(true);
    connect(m_tcpTimer, &QTimer::timeout, this, &dtc1000::tcpTimeout);
    connect(m_socket, &QTcpSocket::disconnected, this, [this] {
        resetTcp();
        emit infoMessage("TCP-соединение закрыто");
    });

    m_tmr->setInterval(2000);
    m_tmr->setSingleShot(false);
    m_tmr->setTimerType(Qt::CoarseTimer);

    connect(m_tmr, &QTimer::timeout, this, &dtc1000::requestUpdate);
    connect(m_socket, &QTcpSocket::connected, this, &dtc1000::onTcpConnected);
    connect(m_socket, &QTcpSocket::readyRead, this, &dtc1000::onReadyRead);
    connect(m_socket, QOverload<QAbstractSocket::SocketError>::of(&QTcpSocket::errorOccurred), this, &dtc1000::onError);
}



void dtc1000::setModbusEnabled()
{
    if (!m_modbus) return;
    if (!m_modbus->connectDevice()) {
        qDebug() << "Не удалось открыть Modbus устройство";
    }
    else{
        qDebug() << "Modbus устройство открыто";
    }

    QModbusDataUnit req(QModbusDataUnit::HoldingRegisters, 0x1000, 1);
    m_modbus_reply = m_modbus->sendReadRequest(req, slaveID);   // При подключении пытаемся обратиться к регистру
    if (!m_modbus_reply) return;   /// Зачем эта строчка?
    QEventLoop loop;
    connect(m_modbus_reply, &QModbusReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(100, &loop, &QEventLoop::quit);
    loop.exec();    // Дождаться ответа от устройства или таймаута
    if (m_modbus_reply->isFinished() && m_modbus_reply->error() == QModbusDevice::NoError) {
        m_tmr->start();
        emit infoMessage("✔ Cоединение установлено");
    } else {
        emit infoMessage("❌ Устройство не отвечает");
        setModbusDisabled();    // закрыть устройство, чтобы можно было подключиться
    }
    m_modbus_reply->deleteLater();
    m_modbus_reply = nullptr;

}

void dtc1000::setTcpEnabled(const QString &host, int port, TcpFormat format)
{
    if (isTcpActive() || isModbusEnabled()) return;
    if (host.trimmed().isEmpty() || port < 1 || port > 65535 || slaveID < 1 || slaveID > 247) {
        emit infoMessage("Некорректный адрес, порт или Slave ID");
        return;
    }
    setSerialDisabled();
    resetTcp();
    m_tcpRequested = format;
    m_tcpFormat = format == TcpFormat::Ascii ? TcpFormat::Ascii : TcpFormat::Rtu;
    m_tcpTimer->start(5000);
    m_socket->connectToHost(host.trimmed(), quint16(port));
}

void dtc1000::resetTcp()
{
    m_tcpTimer->stop();
    if (!isModbusEnabled()) m_tmr->stop();
    m_tcpReady = false;
    m_tcpBusy = false;
    m_tcpQueue.clear();
    m_tcpRx.clear();
    m_tcpPayload.clear();
}

void dtc1000::setTcpDisabled()
{
    resetTcp();
    m_socket->abort();
}

bool dtc1000::isTcpActive() const
{
    return m_socket->state() != QAbstractSocket::UnconnectedState;
}

bool dtc1000::isTcpEnabled() const
{
    return m_tcpReady && m_socket->state() == QAbstractSocket::ConnectedState;
}

void dtc1000::onTcpConnected()
{
    emit infoMessage("TCP-сокет подключен; проверяем DTC1000");
    sendTcpRequest({3, 0x1000, 1});
}

void dtc1000::onError(QAbstractSocket::SocketError err)
{
    Q_UNUSED(err);
    failTcp(m_socket->errorString());
}

void dtc1000::failTcp(const QString &message)
{
    emit infoMessage("Ошибка TCP: " + message);
    setTcpDisabled();
}

void dtc1000::setModbusDisabled()
{
    m_requestQueue.clear();
    m_tmr->stop();
    if (isModbusEnabled()) {
        m_modbus->disconnectDevice();
        qDebug() << "Modbus устройство зыкрыто";
    }
}

bool dtc1000::isModbusEnabled() const
{
    return m_modbus->state() == QModbusRtuSerialClient::ConnectedState;
}

bool dtc1000::isSerialEnabled() const
{
    return m_serial->isOpen();
}

void dtc1000::setSerialEnabled()
{
    setModbusDisabled();
    if (m_serial->open(QIODevice::ReadWrite)){
        qDebug() << "Serial устройство открыто";
    }
}

void dtc1000::setSerialDisabled()
{
    if (isSerialEnabled()){
        m_serial->close();
        qDebug() << "Serial устройство закрыто";
    }
}

void dtc1000::requestUpdate()   // Выбираем какие регистры хотим прочитать по Serial
{
    if (isTcpEnabled()) {
        if (m_tcpBusy || !m_tcpQueue.isEmpty()) return;
        QSet<quint16> seen;
        for (const QString &entry : registers) {
            bool ok = false;
            const quint16 addr = entry.left(4).toUShort(&ok, 16);
            if (ok && (entry.size() == 4 || entry.contains("bit")) && !seen.contains(addr)) {
                seen.insert(addr);
                m_tcpQueue.append({3, addr, 1});
            }
        }
        processNextTcpRequest();
        return;
    }
    if (!isModbusEnabled()) return;
    if (m_modbus_reply || !m_requestQueue.isEmpty()) return;
    QSet<quint16> seen;
    for (const QString &entry : registers) {
        bool ok = false;
        const quint16 addr = entry.left(4).toUShort(&ok, 16);
        if (ok && (entry.size() == 4 || entry.contains("bit")) && !seen.contains(addr)) {
            seen.insert(addr);
            m_requestQueue.append({3, addr, 1});
        }
    }
    processNextRequest();
}

quint16 dtc1000::modifiedBit(quint16 raw, int bit, bool value)
{
    const quint16 mask = quint16(1u << bit);
    return value ? quint16(raw | mask) : quint16(raw & ~mask);
}

void dtc1000::processNextRequest()
{
    if (!isModbusEnabled() || m_modbus_reply || m_requestQueue.isEmpty()) return;
    m_serialPending = m_requestQueue.takeFirst();
    const auto req = m_serialPending;
    QModbusDataUnit unit(QModbusDataUnit::HoldingRegisters, req.address, 1);
    if (req.function == 6) unit.setValue(0, req.value);
    auto *reply = req.function == 6 ? m_modbus->sendWriteRequest(unit, slaveID)
                                    : m_modbus->sendReadRequest(unit, slaveID);
    if (!reply) {
        emit infoMessage("Ошибка отправки Serial: " + m_modbus->errorString());
        setModbusDisabled();
        return;
    }
    m_modbus_reply = reply;
    if (reply->isFinished()) {
        replyCaptured(reply);
    } else {
        connect(reply, &QModbusReply::finished, this, [this, reply] { replyCaptured(reply); });
    }
}

void dtc1000::replyCaptured(QModbusReply *reply)
{
    if (reply != m_modbus_reply) { reply->deleteLater(); return; }
    const auto completed = m_serialPending;
    const auto error = reply->error();
    const QString errorText = reply->errorString();
    const auto unit = reply->result();
    m_modbus_reply = nullptr;
    reply->deleteLater();
    if (!isModbusEnabled()) return;
    if (error != QModbusDevice::NoError ||
        (completed.function == 3 && (!unit.isValid() || unit.valueCount() != 1))) {
        emit infoMessage("Ошибка Serial: " + errorText);
        setModbusDisabled();
        return;
    }
    const quint16 raw = completed.function == 3 ? unit.value(0) : completed.value;
    if (completed.bit >= 0) {
        const quint16 next = modifiedBit(raw, completed.bit, completed.value != 0);
        if (next != raw) {
            m_requestQueue.prepend({6, completed.address, next});
        } else {
            emit dataReceived(QString("%1").arg(completed.address, 4, 16, QChar('0')).toUpper(), qint16(raw));
        }
    } else {
        emit dataReceived(QString("%1").arg(completed.address, 4, 16, QChar('0')).toUpper(), qint16(raw));
        if (completed.function == 6) emit infoMessage("Запись подтверждена");
    }
    QTimer::singleShot(0, this, &dtc1000::processNextRequest);
}

void dtc1000::enqueueSerialWrite(RegisterRequest request)
{
    if (!isModbusEnabled()) { emit infoMessage("Нет Serial-соединения"); return; }
    qsizetype i = 0;
    while (i < m_requestQueue.size() && (m_requestQueue[i].function == 6 || m_requestQueue[i].bit >= 0)) ++i;
    m_requestQueue.insert(i, request);
    processNextRequest();
}

void dtc1000::writeReg(uint16_t reg, int16_t data)
{
    if (reg == 0x1000 || reg == 0x102A) { emit infoMessage("Регистр или бит только для чтения"); return; }
    enqueueSerialWrite({6, reg, quint16(data)});
}

void dtc1000::writeBit(quint16 reg, int bit, bool value)
{
    if (reg == 0x1000 || (reg == 0x102A && (bit == 5 || bit == 6))) { emit infoMessage("Регистр или бит только для чтения"); return; }
    if (bit < 0 || bit > 15) return;
    enqueueSerialWrite({3, reg, quint16(value), bit});
}

QByteArray dtc1000::rtu_crc(const QByteArray &payload)  // Для отправки по RTU over TCP нужно самому формировать пакет
{
    uint16_t crc = 0xffff;
    for (uchar b : payload)
    {
        crc ^= b;
        for (int j = 0; j < 8; j++)
        {
            if(crc & 0x01)
                crc = (crc >> 1) ^ 0xA001;
            else
                crc = crc >> 1;
        }
    }
    qDebug() << QString::number(crc, 16).toUpper();
    // Формируем массив из двух байтов (младший, потом старший)
    QByteArray result;
    result.append(static_cast<char>(crc & 0xFF));   // младший байт
    result.append(static_cast<char>((crc >> 8) & 0xFF));   // старший байт
    return result;
}

// Общий PDU с адресом устройства, без CRC/LRC.
QByteArray dtc1000::requestPayload(quint8 id, quint8 function, quint16 reg, quint16 value)
{
    QByteArray result;
    result.append(char(id));
    result.append(char(function));
    result.append(char(reg >> 8));
    result.append(char(reg & 0xff));
    result.append(char(value >> 8));
    result.append(char(value & 0xff));
    return result;
}

QByteArray dtc1000::asciiFrame(const QByteArray &payload)
{
    quint8 sum = 0;
    for (uchar b : payload) sum = quint8(sum + b);
    QByteArray bytes = payload;
    bytes.append(char(quint8(0 - sum)));
    return QByteArray(":") + bytes.toHex().toUpper() + "\r\n";
}

void dtc1000::readRegTcp(uint16_t reg)
{
    if (!isTcpEnabled()) return;
    m_tcpQueue.append({3, reg, 1});
    processNextTcpRequest();
}

void dtc1000::writeRegTcp(uint16_t reg, int16_t data)
{
    if (reg == 0x1000 || reg == 0x102A) { emit infoMessage("Регистр или бит только для чтения"); return; }
    enqueueTcpWrite({6, reg, quint16(data)});
}

void dtc1000::writeBitTcp(quint16 reg, int bit, bool value)
{
    if (reg == 0x1000 || (reg == 0x102A && (bit == 5 || bit == 6))) { emit infoMessage("Регистр или бит только для чтения"); return; }
    if (bit < 0 || bit > 15) return;
    enqueueTcpWrite({3, reg, quint16(value), bit});
}

void dtc1000::enqueueTcpWrite(RegisterRequest request)
{
    if (!isTcpEnabled()) {
        emit infoMessage("Нет подтвержденного TCP-соединения с устройством");
        return;
    }
    qsizetype i = 0;
    while (i < m_tcpQueue.size() && (m_tcpQueue[i].function == 6 || m_tcpQueue[i].bit >= 0)) ++i;
    m_tcpQueue.insert(i, request);
    processNextTcpRequest();
}

void dtc1000::processNextTcpRequest()
{
    if (!isTcpEnabled() || m_tcpBusy || m_tcpQueue.isEmpty()) return;
    sendTcpRequest(m_tcpQueue.takeFirst());
}

void dtc1000::sendTcpRequest(RegisterRequest request)
{
    m_tcpPending = request;
    m_tcpBusy = true;
    m_tcpRx.clear();
    m_tcpPayload = requestPayload(slaveID, request.function, request.address, request.bit >= 0 ? quint16(1) : request.value);
    const QByteArray frame = m_tcpFormat == TcpFormat::Ascii
        ? asciiFrame(m_tcpPayload) : m_tcpPayload + rtu_crc(m_tcpPayload);
    m_tcpTimer->start(1500);
    qDebug() << "TCP TX:" << frame.toHex(' ');
    if (m_socket->write(frame) != frame.size()) failTcp("Не удалось отправить запрос");
}

void dtc1000::tcpTimeout()
{
    // Автоопределение не пишет в регистры устройства.
    if (m_tcpBusy && !m_tcpReady && m_tcpRequested == TcpFormat::Auto
        && m_tcpFormat == TcpFormat::Rtu && m_socket->state() == QAbstractSocket::ConnectedState) {
        m_tcpFormat = TcpFormat::Ascii;
        emit infoMessage("RTU не ответил; проверяем ASCII");
        sendTcpRequest({3, 0x1000, 1});
        return;
    }
    failTcp(m_tcpBusy && m_tcpPending.function == 6
        ? "Таймаут записи; результат неизвестен, повторите чтение после подключения"
        : "Таймаут ответа устройства или подключения");
}

void dtc1000::onReadyRead()
{
    const QByteArray chunk = m_socket->readAll();
    if (!m_tcpBusy) return;
    m_tcpRx += chunk;
    if (m_tcpRx.size() > 4096) { failTcp("Переполнение буфера приема"); return; }
    while (m_tcpBusy && !m_tcpRx.isEmpty()) {
        QByteArray payload;
        if (m_tcpFormat == TcpFormat::Ascii) {
            const qsizetype start = m_tcpRx.indexOf(':');
            if (start < 0) { m_tcpRx.clear(); return; }
            if (start > 0) m_tcpRx.remove(0, start);
            const qsizetype end = m_tcpRx.indexOf("\r\n");
            const qsizetype next = m_tcpRx.indexOf(':', 1);
            if (next >= 0 && (end < 0 || next < end)) { m_tcpRx.remove(0, next); continue; }
            if (end < 0) return;
            const QByteArray hex = m_tcpRx.mid(1, end - 1);
            m_tcpRx.remove(0, end + 2);
            if (hex.size() < 8 || hex.size() % 2) continue;
            bool valid = true;
            for (char c : hex) if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'))) { valid = false; break; }
            if (!valid) continue;
            QByteArray bytes = QByteArray::fromHex(hex);
            quint8 sum = 0;
            for (uchar b : bytes) sum = quint8(sum + b);
            if (sum != 0) continue;
            bytes.chop(1);
            payload = bytes;
        } else {
            if (m_tcpRx.size() < 2) return;
            if (quint8(m_tcpRx[0]) != quint8(m_tcpPayload[0])) { m_tcpRx.remove(0, 1); continue; }
            const quint8 fn = quint8(m_tcpRx[1]);
            int size = 0;
            if (fn == (m_tcpPending.function | 0x80)) size = 5;
            else if (fn == 3 && m_tcpPending.function == 3) {
                if (m_tcpRx.size() < 3) return;
                if (quint8(m_tcpRx[2]) != 2) { m_tcpRx.remove(0, 1); continue; }
                size = 7;
            } else if (fn == 6 && m_tcpPending.function == 6) size = 8;
            else { m_tcpRx.remove(0, 1); continue; }
            if (m_tcpRx.size() < size) return;
            payload = m_tcpRx.left(size - 2);
            if (rtu_crc(payload) != m_tcpRx.mid(size - 2, 2)) { m_tcpRx.remove(0, 1); continue; }
            m_tcpRx.remove(0, size);
        }
        if (payload.size() < 2 || quint8(payload[0]) != quint8(m_tcpPayload[0])) continue;
        const quint8 fn = quint8(payload[1]);
        if (fn == (m_tcpPending.function | 0x80) && payload.size() == 3) {
            failTcp(QString("Modbus exception 0x%1").arg(quint8(payload[2]), 2, 16, QChar('0')));
            return;
        }
        if (m_tcpPending.function == 3 && fn == 3 && payload.size() == 5 && quint8(payload[2]) == 2) {
            handleTcpFrame(payload); return;
        }
        if (m_tcpPending.function == 6 && payload == m_tcpPayload) {
            handleTcpFrame(payload); return;
        }
    }
}

void dtc1000::handleTcpFrame(const QByteArray &payload)
{
    m_tcpTimer->stop();
    const RegisterRequest completed = m_tcpPending;
    const int offset = completed.function == 3 ? 3 : 4;
    const quint16 raw = (quint16(quint8(payload[offset])) << 8) | quint8(payload[offset + 1]);
    m_tcpBusy = false;
    m_tcpRx.clear();
    if (!m_tcpReady) {
        m_tcpReady = true;
        emit infoMessage(m_tcpFormat == TcpFormat::Ascii ? "DTC1000: ASCII over TCP" : "DTC1000: RTU over TCP");
        m_tmr->start();
    }
    if (completed.bit >= 0) {
        const quint16 next = modifiedBit(raw, completed.bit, completed.value != 0);
        if (next != raw) {
            // Write must precede any subsequent queued read or write.
            m_tcpQueue.prepend({6, completed.address, next});
        } else {
            emit dataReceived(QString("%1").arg(completed.address, 4, 16, QChar('0')).toUpper(), qint16(raw));
        }
    } else {
        emit dataReceived(QString("%1").arg(completed.address, 4, 16, QChar('0')).toUpper(), qint16(raw));
        if (completed.function == 6) emit infoMessage("Запись подтверждена");
    }
    // Отправка следующего запроса после выхода из обработчика readyRead.
    QTimer::singleShot(0, this, &dtc1000::processNextTcpRequest);
}

void dtc1000::setSerialConnectionOptions(const QString &portName,
                                         QSerialPort::BaudRate baudRate,
                                         QSerialPort::Parity parity,
                                         QSerialPort::DataBits dataBits,
                                         QSerialPort::StopBits stopBits)
{
    m_serial->setPortName(portName);    // m_serial для ascii
    m_serial->setBaudRate(baudRate);
    m_serial->setDataBits(dataBits);
    m_serial->setParity(parity);
    m_serial->setStopBits(stopBits);

    m_modbus->setConnectionParameter(QModbusDevice::SerialPortNameParameter, portName); // m_modbus для rtu
    m_modbus->setConnectionParameter(QModbusDevice::SerialBaudRateParameter, baudRate);
    m_modbus->setConnectionParameter(QModbusDevice::SerialParityParameter, parity);
    m_modbus->setConnectionParameter(QModbusDevice::SerialDataBitsParameter, dataBits);
    m_modbus->setConnectionParameter(QModbusDevice::SerialStopBitsParameter, stopBits);

    m_modbus->setTimeout(1000);
    m_modbus->setNumberOfRetries(2);
}

void dtc1000::changeToRtu() // Используем QSerialBus чтобы отправить ASCII сообщение
{
    setSerialEnabled();
    QByteArray payload = asciiFrame(requestPayload(slaveID, 6, 0x1072, 1)); // Записать 1 в регистр 0х1072
    if (!isSerialEnabled()) return;
    m_serial->write(payload);
    m_serial->waitForBytesWritten(100);

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);

    connect(m_serial, &QSerialPort::readyRead, &loop, &QEventLoop::quit);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);

    timer.start(100);
    loop.exec();

    if (timer.isActive()){  // Если таймер ещё работает, значит уже пришёл ответ
        QByteArray data = m_serial->readAll();
        if (!data.isEmpty()){
            if (data.contains(payload))
                emit infoMessage("ASCII: запись режима RTU подтверждена");
            setSerialDisabled();
        }
        else
            setSerialDisabled();
    }
    else{
        setSerialDisabled();
    }
}
