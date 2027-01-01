#include "RestoreRelay.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

namespace {
const QString PATH_START = QStringLiteral("/logos-restore-");
constexpr int LARGEST_REQUEST = 64 * 1024;
constexpr int LONGEST_PAUSE = 8000;

// All that LEZ's restore_keys asks a sequencer.
bool isRead(const QByteArray& body)
{
    static const QSet<QString> reads { QStringLiteral("getLastBlockId"), QStringLiteral("getBlock"),
                                       QStringLiteral("getBlockRange"), QStringLiteral("getAccount"),
                                       QStringLiteral("getPublications") };
    return reads.contains(QJsonDocument::fromJson(body).object().value(QStringLiteral("method")).toString());
}

QByteArray header(const QByteArray& head, const QByteArray& name)
{
    for (const QByteArray& line : head.split('\n'))
        if (const qsizetype colon = line.indexOf(':'); colon > 0 && line.left(colon).trimmed().toLower() == name)
            return line.mid(colon + 1).trimmed();
    return {};
}
}

struct RestoreRelay::Request {
    QPointer<QTcpSocket> socket;
    QByteArray body;
    QByteArray authorization;
    QElapsedTimer since;
    int pause = 0;
};

RestoreRelay::RestoreRelay(QUrl node, QObject* parent)
    : QObject(parent), m_node(std::move(node))
{
    QByteArray random(16, 0);
    QRandomGenerator::system()->generate(random.begin(), random.end());
    m_path = PATH_START.toLatin1() + random.toHex();
}

RestoreRelay::~RestoreRelay() = default;

bool RestoreRelay::start()
{
    if (m_server)
        return true;
    auto server = std::make_unique<QTcpServer>();
    server->setProxy(QNetworkProxy::NoProxy);
    if (!server->listen(QHostAddress::LocalHost, m_port))
        return false;
    m_port = server->serverPort();
    m_network = std::make_unique<QNetworkAccessManager>();
    connect(server.get(), &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket* socket = m_server->nextPendingConnection()) {
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
        }
    });
    m_server = std::move(server);
    return true;
}

void RestoreRelay::stop()
{
    // Open connections belong to the server, and the questions on the way to the network.
    m_network.reset();
    m_server.reset();
}

QString RestoreRelay::address() const
{
    return QStringLiteral("http://127.0.0.1:%1%2").arg(m_port).arg(QString::fromLatin1(m_path));
}

bool RestoreRelay::isAddress(const QString& address)
{
    const QUrl url(address);
    return url.host() == QStringLiteral("127.0.0.1") && url.path().startsWith(PATH_START);
}

void RestoreRelay::read(QTcpSocket* socket)
{
    // Nothing is taken from the socket before the request is whole.
    const QByteArray all = socket->peek(LARGEST_REQUEST + 1);
    const qsizetype end = all.indexOf("\r\n\r\n");
    if (end < 0) {
        if (all.size() > LARGEST_REQUEST)
            answer(socket, 413, {});
        return;
    }
    const QByteArray head = all.left(end);
    if (!head.startsWith("POST " + m_path + " "))
        return answer(socket, 404, {});
    bool counted = false;
    const qint64 length = header(head, "content-length").toLongLong(&counted);
    if (!counted || length < 0 || end + 4 + length > LARGEST_REQUEST)
        return answer(socket, 413, {});
    if (all.size() < end + 4 + length)
        return;
    disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
    const auto request = std::make_shared<Request>();
    request->socket = socket;
    request->body = all.mid(end + 4, length);
    request->authorization = header(head, "authorization");
    request->pause = firstPauseMilliseconds;
    request->since.start();
    if (!isRead(request->body))
        return answer(socket, 403, {});
    ask(request);
}

void RestoreRelay::ask(const std::shared_ptr<Request>& request)
{
    const qint64 left = patienceMilliseconds - request->since.elapsed();
    if (!m_network || !request->socket)
        return;
    if (left <= 0)
        return answer(request->socket, 504, {});
    QNetworkRequest question(m_node);
    question.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    question.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    question.setTransferTimeout(int(qMin<qint64>(silenceMilliseconds, left)));
    if (!request->authorization.isEmpty())
        question.setRawHeader("Authorization", request->authorization);
    QNetworkReply* const reply = m_network->post(question, request->body);
    connect(request->socket, &QObject::destroyed, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::downloadProgress, this, [this, reply](qint64 received) {
        if (received > largestAnswer)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, request] {
        reply->deleteLater();
        if (!request->socket)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (body.size() > largestAnswer)
            return answer(request->socket, 502, {});
        if (reply->error() == QNetworkReply::NoError && status == 200)
            return answer(request->socket, 200, body);
        // Not answered, too busy, or broken. Anything else will be the same next time.
        if (status >= 300 && status < 500 && status != 408 && status != 429)
            return answer(request->socket, status, {});
        if (request->since.elapsed() + request->pause >= patienceMilliseconds)
            return answer(request->socket, 504, {});
        QTimer::singleShot(request->pause, m_server.get(), [this, request] { ask(request); });
        request->pause = qMin(request->pause * 2, LONGEST_PAUSE);
    });
}

void RestoreRelay::answer(QTcpSocket* socket, int status, const QByteArray& body)
{
    socket->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Failed")
                  + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}
