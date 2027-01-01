#include "RestoreRelay.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonArray>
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

#include <utility>

namespace {
const QString PATH_START = QStringLiteral("/logos-restore-");
constexpr int LARGEST_REQUEST = 64 * 1024;
constexpr int LONGEST_PAUSE = 8000;

// All that LEZ's restore_keys asks a sequencer.
bool isRead(const QString& method)
{
    static const QSet<QString> reads { QStringLiteral("getLastBlockId"), QStringLiteral("getBlock"),
                                       QStringLiteral("getBlockRange"), QStringLiteral("getAccount"),
                                       QStringLiteral("getPublications") };
    return reads.contains(method);
}

// Ours in a question ahead. The answer repeats it before the blocks, and the wallet's goes there.
const QByteArray AHEAD_ID = QByteArrayLiteral("\"id\":7700770");
constexpr int AHEAD_NUMBER = 7700770;
constexpr int START = 200;

// Anything but these will be the same next time.
bool worthAskingAgain(int status)
{
    return status < 300 || status >= 500 || status == 408 || status == 429;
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
    QString method;
    // For getBlockRange.
    QByteArray id;
    qint64 first = 0;
    qint64 last = 0;
    QElapsedTimer since;
    int pause = 0;
};

struct RestoreRelay::Ahead {
    qint64 first = 0;
    qint64 last = 0;
    QByteArray answer;
    int pause = 0;
    // The wallet, when it is here before the blocks are.
    std::shared_ptr<Request> waiting;
};

RestoreRelay::RestoreRelay(QUrl node, QObject* parent)
    : QObject(parent), m_node(std::move(node))
{
    // The wallet would make the header from the address, and here it gets another address.
    if (!m_node.userInfo().isEmpty()) {
        m_login = "Basic " + (m_node.userName(QUrl::FullyDecoded) + QLatin1Char(':')
                              + m_node.password(QUrl::FullyDecoded)).toUtf8().toBase64();
        m_node.setUserInfo({});
    }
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
    forgetAhead();
    m_lastBlock = 0;
    m_asking = 0;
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
    const QJsonObject question = QJsonDocument::fromJson(request->body).object();
    request->method = question.value(QStringLiteral("method")).toString();
    if (!isRead(request->method))
        return answer(socket, 403, {});
    if (request->method == QStringLiteral("getBlockRange")) {
        const QJsonArray range = question.value(QStringLiteral("params")).toArray();
        request->id = QByteArray::number(question.value(QStringLiteral("id")).toInteger(-1));
        request->first = range.at(0).toInteger();
        request->last = range.at(1).toInteger();
        if (range.size() == 2 && request->id != "-1" && request->first > 0 && request->last >= request->first) {
            if (answerFromAhead(request))
                return readAhead();
            // The start of a search, or not what was expected.
            forgetAhead();
            m_authorization = request->authorization;
            m_blocksEach = request->last - request->first + 1;
            m_nextBlock = request->last + 1;
            readAhead();
        }
    }
    ask(request);
}

bool RestoreRelay::answerFromAhead(const std::shared_ptr<Request>& request)
{
    const auto found = m_ahead.find(request->first);
    if (found == m_ahead.end() || found->second->last != request->last || found->second->waiting
        || request->authorization != m_authorization)
        return false;
    const std::shared_ptr<Ahead> ahead = found->second;
    if (!ahead->answer.isEmpty()) {
        m_ahead.erase(found);
        m_held -= ahead->answer.size();
        answer(request->socket, 200, ahead->answer.replace(ahead->answer.indexOf(AHEAD_ID), AHEAD_ID.size(),
                                                           "\"id\":" + request->id));
        return true;
    }
    ahead->waiting = request;
    QTimer::singleShot(patienceMilliseconds, request->socket, [request] { answer(request->socket, 504, {}); });
    return true;
}

bool RestoreRelay::wanted(const std::shared_ptr<Ahead>& ahead)
{
    const auto entry = m_ahead.find(ahead->first);
    if (entry != m_ahead.end() && entry->second == ahead)
        return true;
    --m_asking;
    readAhead();
    return false;
}

void RestoreRelay::forgetAhead()
{
    m_ahead.clear();
    m_held = 0;
    m_nextBlock = 0;
}

void RestoreRelay::readAhead()
{
    while (m_network && m_nextBlock > 0 && m_nextBlock <= m_lastBlock && m_asking < questionsAhead
           && m_held + (m_asking + 1) * largestAhead <= mostAhead) {
        const auto ahead = std::make_shared<Ahead>();
        ahead->first = m_nextBlock;
        ahead->last = qMin(m_nextBlock + m_blocksEach - 1, m_lastBlock);
        ahead->pause = firstPauseMilliseconds;
        m_nextBlock = ahead->last + 1;
        m_ahead.emplace(ahead->first, ahead);
        ++m_asking;
        askAhead(ahead);
    }
}

void RestoreRelay::askAhead(const std::shared_ptr<Ahead>& ahead)
{
    const QJsonObject question { { QStringLiteral("jsonrpc"), QStringLiteral("2.0") }, { QStringLiteral("id"), AHEAD_NUMBER },
                                 { QStringLiteral("method"), QStringLiteral("getBlockRange") },
                                 { QStringLiteral("params"), QJsonArray { ahead->first, ahead->last } } };
    QNetworkReply* const reply = post(QJsonDocument(question).toJson(QJsonDocument::Compact), m_authorization, silenceMilliseconds, largestAhead);
    connect(reply, &QNetworkReply::finished, m_server.get(), [this, reply, ahead] {
        reply->deleteLater();
        if (!wanted(ahead))
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (reply->error() == QNetworkReply::NoError && status == 200)
            ahead->answer = body;
        if (const QByteArray start = ahead->answer.left(START); start.contains(AHEAD_ID) && start.contains("\"result\":")) {
            --m_asking;
            m_held += body.size();
            if (const auto waiting = std::exchange(ahead->waiting, nullptr); waiting && waiting->socket)
                answerFromAhead(waiting);
            return readAhead();
        }
        if (status != 200 && worthAskingAgain(status) && body.size() <= largestAhead) {
            QTimer::singleShot(ahead->pause, m_server.get(), [this, ahead] {
                if (wanted(ahead))
                    askAhead(ahead);
            });
            ahead->pause = qMin(ahead->pause * 2, LONGEST_PAUSE);
            return;
        }
        // A refusal is for the wallet to hear, when it asks for these blocks itself.
        const auto waiting = ahead->waiting;
        --m_asking;
        forgetAhead();
        if (waiting && waiting->socket)
            ask(waiting);
    });
}

QNetworkReply* RestoreRelay::post(const QByteArray& body, const QByteArray& authorization, int timeout, qint64 largest)
{
    QNetworkRequest question(m_node);
    question.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    question.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    question.setTransferTimeout(timeout);
    if (const QByteArray& login = authorization.isEmpty() ? m_login : authorization; !login.isEmpty())
        question.setRawHeader("Authorization", login);
    QNetworkReply* const reply = m_network->post(question, body);
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply, largest](qint64 received) {
        if (received > largest)
            reply->abort();
    });
    return reply;
}

void RestoreRelay::ask(const std::shared_ptr<Request>& request)
{
    const qint64 left = patienceMilliseconds - request->since.elapsed();
    if (!m_network || !request->socket)
        return;
    if (left <= 0)
        return answer(request->socket, 504, {});
    QNetworkReply* const reply = post(request->body, request->authorization, int(qMin<qint64>(silenceMilliseconds, left)), largestAnswer);
    connect(request->socket, &QObject::destroyed, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply, request] {
        reply->deleteLater();
        if (!request->socket)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        if (body.size() > largestAnswer)
            return answer(request->socket, 502, {});
        if (reply->error() == QNetworkReply::NoError && status == 200) {
            if (request->method == QStringLiteral("getLastBlockId"))
                m_lastBlock = QJsonDocument::fromJson(body).object().value(QStringLiteral("result")).toInteger();
            return answer(request->socket, 200, body);
        }
        // Else it wasn't answered, or the node is too busy or broken.
        if (!worthAskingAgain(status))
            return answer(request->socket, status, {});
        if (request->since.elapsed() + request->pause >= patienceMilliseconds)
            return answer(request->socket, 504, {});
        QTimer::singleShot(request->pause, m_server.get(), [this, request] { ask(request); });
        request->pause = qMin(request->pause * 2, LONGEST_PAUSE);
    });
}

void RestoreRelay::answer(QTcpSocket* socket, int status, const QByteArray& body)
{
    if (socket->state() != QAbstractSocket::ConnectedState)
        return;
    socket->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Failed")
                  + "\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    socket->disconnectFromHost();
}
