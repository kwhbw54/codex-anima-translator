#pragma once

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

namespace cact::test {

class LocalTranslationServer {
public:
    struct Request {
        QByteArray requestLine;
        QJsonObject body;
        QPointer<QTcpSocket> socket;
        QByteArray headers;
    };

    LocalTranslationServer()
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QObject::connect(socket, &QTcpSocket::readyRead, socket,
                             [this, socket, wire = QByteArray{}, recorded = false]() mutable {
                wire.append(socket->readAll());
                const auto end = wire.indexOf("\r\n\r\n");
                if (end < 0 || recorded) {
                    return;
                }
                const auto start = end + 4;
                for (const auto &header : wire.first(end).split('\n')) {
                    if (header.toLower().startsWith("content-length:")) {
                        const auto size = header.sliced(15).trimmed().toInt();
                        if (wire.size() - start >= size) {
                            const auto document = QJsonDocument::fromJson(wire.mid(start, size));
                            QVERIFY(document.isObject());
                            requests.append({wire.first(wire.indexOf("\r\n")), document.object(), socket,
                                             wire.first(end)});
                            recorded = true;
                        }
                        return;
                    }
                }
            });
        });
    }

    void respond(int index, const QByteArray &body, const QByteArray &status = "200 OK",
                 const QByteArray &headers = {})
    {
        auto *socket = requests.at(index).socket.data();
        QVERIFY(socket);
        socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n" + headers + "\r\n" + body);
        socket->disconnectFromHost();
    }

    QTcpServer server;
    QList<Request> requests;
};

} // namespace cact::test
