#pragma once

#include <QByteArray>
#include <QObject>
#include <QUrl>

#include <map>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QTcpServer;
class QTcpSocket;

// Passes what a wallet reads during a restore on to its node. The wallet gives up the whole
// search at the first request without an answer; this asks again meanwhile. It listens on
// 127.0.0.1 only, under a random path that it tells its wallet alone, answers only the reads that a
// search makes, and talks to the one node it was made for. It keeps no log: requests name
// accounts. Blocks it reads ahead of the wallet, in memory, so that a network that is gone for
// some minutes doesn't end the search.
class RestoreRelay : public QObject {
public:
    explicit RestoreRelay(QUrl node, QObject* parent = nullptr);
    ~RestoreRelay() override;

    // Again after stop() too, at the same address: the wallet stays with the first it was given.
    bool start();
    void stop();
    QString address() const;
    // Whether an address is one of a relay, of this run or an earlier one.
    static bool isAddress(const QString& address);

    // The wallet waits 60 seconds for an answer.
    int patienceMilliseconds = 55000;
    int firstPauseMilliseconds = 500;
    // Without a byte from the node for this long, it is asked again.
    int silenceMilliseconds = 15000;
    qint64 largestAnswer = 32 * 1024 * 1024;
    // How much is kept of what is read ahead, with the answers still on their way at their
    // largest, and with how many questions at once. A node answers with 10 MiB at most.
    qint64 mostAhead = 128 * 1024 * 1024;
    qint64 largestAhead = 11 * 1024 * 1024;
    int questionsAhead = 4;

private:
    struct Request;
    struct Ahead;
    void read(QTcpSocket* socket);
    void ask(const std::shared_ptr<Request>& request);
    void askAhead(const std::shared_ptr<Ahead>& ahead);
    void readAhead();
    // False for a question that was forgotten meanwhile.
    bool wanted(const std::shared_ptr<Ahead>& ahead);
    void forgetAhead();
    // True when the blocks are there or on their way.
    bool answerFromAhead(const std::shared_ptr<Request>& request);
    QNetworkReply* post(const QByteArray& body, const QByteArray& authorization, int timeout, qint64 largest);
    static void answer(QTcpSocket* socket, int status, const QByteArray& body);

    QUrl m_node;
    QByteArray m_login;
    QByteArray m_path;
    quint16 m_port = 0;
    std::unique_ptr<QTcpServer> m_server;
    std::unique_ptr<QNetworkAccessManager> m_network;
    // By their first block. What the wallet has asked for is no longer here.
    std::map<qint64, std::shared_ptr<Ahead>> m_ahead;
    QByteArray m_authorization;
    qint64 m_lastBlock = 0;
    qint64 m_nextBlock = 0;
    qint64 m_blocksEach = 0;
    qint64 m_held = 0;
    // Questions ahead that have no answer yet, those that wait to be asked again too.
    int m_asking = 0;
};
