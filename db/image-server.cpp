/*
 * 纯白铃 - QQ 机器人管理平台 - DLL 插件 SDK
 * [当前文件的简短功能描述]
 *
 * Copyright (C) 2026 两个月亮
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

// http_image_server.cpp
// 本地 HTTP 图床服务，支持上传和读取，上传时基于内容 SHA-256 哈希命名并自动去重
// 修改：IP 白名单 -> Token 认证；新增 /remote_upload 接口

#include "global.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QAbstractSocket>
#include <QTimer>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QUrlQuery>
#include <QUrl>
#include <QByteArray>
#include <QString>
#include <QTextStream>

#include <QSslSocket>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslConfiguration>
#include "netmanager.h"
#include <QDir>
#include <QUuid>
#include <QDateTime>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QSet>
#include <QCryptographicHash>
#include <QNetworkReply>


#include <QUrl>
#include <QFileInfo>

// 全局服务器指针和端口
static void handleRequest(QTcpSocket *socket);
static void releaseConnBuffer(QTcpSocket *socket);

// 每个连接的接收缓冲。长连接下不能每条请求后清空，
// 否则粘包时第二条请求的残留数据会丢。
static QHash<QTcpSocket *, QByteArray> g_connBuffers;

// 连接断开时回收缓冲，防止客户端异常断线造成泄漏
static void releaseConnBuffer(QTcpSocket *socket)
{
    g_connBuffers.remove(socket);
}

// 长连接空闲超时：N 毫秒内无数据就踢掉，避免客户端只连不发导致连接无限堆积
static void setupIdleTimeout(QAbstractSocket *socket, int ms = 30000)
{
    QTimer *idle = new QTimer(socket);      // 父对象 = socket，随连接自动回收
    idle->setSingleShot(true);
    idle->setInterval(ms);
    QObject::connect(idle, &QTimer::timeout, socket, [socket]() {
        socket->disconnectFromHost();
    });
    // 注意：必须在 readyRead->handleRequest 之后再 connect，
    // 保证先处理数据再重置计时
    QObject::connect(socket, &QAbstractSocket::readyRead, idle, [idle]() {
        idle->start();
    });
    idle->start();
}


class HttpImageServer : public QTcpServer
{
    Q_OBJECT

private:
    bool m_useSsl = false;
    QList<QSslCertificate> m_certChain;   // 完整证书链（第一个为服务器证书）
    QSslKey m_privateKey;

public:
    explicit HttpImageServer(QObject *parent = nullptr) : QTcpServer(parent) {}

    // ========== 加载三个证书文件 ==========
    // certPath: 服务器证书（PEM）
    // keyPath:  私钥（无密码的 PEM）
    // caPath:   中间证书链（PEM，可选）
    bool setupSsl(const QString &certPath, const QString &keyPath, const QString &caPath = QString())
    {
        if (certPath.isEmpty() || keyPath.isEmpty()) {
            m_useSsl = false;
            AppendEventLog("SSL setup: 文件路径为空");
            return false;
        }

        // 1. 加载服务器证书（作为链的第一个）
        QFile certFile(certPath);
        if (!certFile.open(QIODevice::ReadOnly)) {
            AppendEventLog("SSL setup: 无法打开服务器证书文件 " + certPath);
            m_useSsl = false;
            return false;
        }
        m_certChain = QSslCertificate::fromDevice(&certFile, QSsl::Pem);
        certFile.close();
        if (m_certChain.isEmpty()) {
            AppendEventLog("SSL setup: 服务器证书文件无效或空");
            m_useSsl = false;
            return false;
        }
        QSslCertificate serverCert = m_certChain.first();  // 记录第一个证书用于去重

        // 2. 如果提供了中间证书链，加载并追加（过滤与服务器证书相同的）
        if (!caPath.isEmpty()) {
            QFile caFile(caPath);
            if (caFile.open(QIODevice::ReadOnly)) {
                const QList<QSslCertificate> caCerts = QSslCertificate::fromDevice(&caFile, QSsl::Pem);
                caFile.close();
                if (!caCerts.isEmpty()) {
                    int added = 0;
                    for (const QSslCertificate &cert : caCerts) {
                        if (cert != serverCert) {   // 过滤重复
                            m_certChain.append(cert);
                            ++added;
                        }
                    }
                    AppendEventLog(QString("SSL setup: 加载中间证书 %1 个，去重后添加 %2 个")
                                       .arg(caCerts.size()).arg(added));
                } else {
                    AppendEventLog("SSL setup: 中间证书文件无有效证书");
                }
            } else {
                AppendEventLog("SSL setup: 无法打开中间证书文件 " + caPath + "，忽略");
            }
        }

        // 3. 加载私钥
        QFile keyFile(keyPath);
        if (!keyFile.open(QIODevice::ReadOnly)) {
            AppendEventLog("SSL setup: 无法打开私钥文件 " + keyPath);
            m_useSsl = false;
            return false;
        }
        m_privateKey = QSslKey(&keyFile, QSsl::Rsa, QSsl::Pem);
        keyFile.close();
        if (m_privateKey.isNull()) {
            AppendEventLog("SSL setup: 私钥无效（可能加密或格式错误）");
            m_useSsl = false;
            return false;
        }

        AppendEventLog(QString("SSL setup 成功，证书链共 %1 个证书").arg(m_certChain.size()));
        m_useSsl = true;
        return true;
    }

    bool isSslEnabled() const { return m_useSsl; }

protected:
    void incomingConnection(qintptr socketDescriptor) override
    {
        if (m_useSsl) {
            // ---------- HTTPS 分支 ----------
            QSslSocket *sslSocket = new QSslSocket();
            if (!sslSocket->setSocketDescriptor(socketDescriptor)) {
                AppendEventLog("SSL: setSocketDescriptor 失败");
                delete sslSocket;
                return;
            }


            // 设置证书链和私钥
            sslSocket->setLocalCertificateChain(m_certChain);
            sslSocket->setPrivateKey(m_privateKey);


            //QSslConfiguration config = sslSocket->sslConfiguration();
            //config.setProtocol(QSsl::TlsV1_2);
            //sslSocket->setSslConfiguration(config);

            // 握手完成后连接 readyRead
            connect(sslSocket, &QSslSocket::encrypted, this, [this, sslSocket]() {

                // 每次有数据到达都调用 handleRequest
                connect(sslSocket, &QSslSocket::readyRead, this, [sslSocket]() {

                    handleRequest(sslSocket);
                });

                // 必须在 readyRead->handleRequest 之后再装，保证先处理数据再重置计时
                setupIdleTimeout(sslSocket);

                if (sslSocket->bytesAvailable() > 0) {

                    handleRequest(sslSocket);
                }
            });

            // 错误处理
            connect(sslSocket, &QSslSocket::errorOccurred, this, [sslSocket](QAbstractSocket::SocketError error) {
                AppendEventLog("SSL 错误: " + QString::number(error) + " " + sslSocket->errorString());
                sslSocket->deleteLater();
            });

            // 断开清理
            connect(sslSocket, &QSslSocket::disconnected, sslSocket, &QSslSocket::deleteLater);
            connect(sslSocket, &QSslSocket::disconnected, this, [sslSocket]() {
                releaseConnBuffer(sslSocket);
            });

            //qDebug() << QSslSocket::sslLibraryVersionString();
            sslSocket->startServerEncryption();

        } else {
            // ---------- HTTP 分支 ----------
            QTcpSocket *socket = new QTcpSocket();
            if (!socket->setSocketDescriptor(socketDescriptor)) {
                delete socket;
                return;
            }

            // 关闭 Nagle：小请求立即发出，不要等攒包，否则压测时人为引入延迟
            socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);

            connect(socket, &QTcpSocket::readyRead, this, [socket]() {
                handleRequest(socket);
            });

            setupIdleTimeout(socket);   // 长连接必须有空闲回收，否则连接只增不减

            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::disconnected, this, [socket]() {
                releaseConnBuffer(socket);
            });
        }
    }

private:


};

HttpImageServer *g_server = nullptr;
static quint16 g_port = 0;

QString ws_token = QString();
QString g_ip = QString();
bool e_img=false;
static QString g_allowedReadDir = QDir::current().absolutePath() + "/uploads";
// Token 认证相关
static QSet<QString> g_validTokens;      // 存储合法的 Token
static bool g_tokenAuthEnabled = false;  // 若为 true 且列表非空，才要求 Token
static bool g_ssl = false;  // 若为 true 且列表非空，才要求 Token
bool is_server(){
    return g_server;
}
void setUploadTokens(const QStringList &tokens)
{
    g_validTokens.clear();
    for (const QString &token : tokens) {
        g_validTokens.insert(token);
    }
    g_tokenAuthEnabled = true;
}

void addUploadToken(const QString &token)
{
    g_validTokens.insert(token);
    g_tokenAuthEnabled = true;
}
static bool isPathInAllowedDir(const QString &requestedPath)
{
    QDir allowed(g_allowedReadDir);
    QString absoluteAllowed = allowed.absolutePath();
    QFileInfo fi(requestedPath);
    QString absoluteRequest = QDir::cleanPath(fi.absoluteFilePath());
    return absoluteRequest.startsWith(absoluteAllowed);

}


static bool isTokenValid(const QString &token)
{
    if (!g_tokenAuthEnabled || g_validTokens.isEmpty())
        return false;   // 未配置 Token 列表时默认拒绝（提高安全性）
    return g_validTokens.contains(token);
}

// 返回请求体的字节数。没有 Content-Length（GET/HEAD 等一律没有）就是 0。
// 注意：这里绝不能返回 -1 —— handleRequest 会把它算进 totalNeeded，
// 导致少消费 1 个字节、在缓冲区头部留下一个孤立的 '\n'，
// 于是同一条 keep-alive 连接上的**下一条请求**会被解析成空请求行，
// 回报 400 "Malformed request line" 并断开连接（浏览器表现为 css/js 随机 400）。
static int getContentLength(const QByteArray &headers)
{
    QRegularExpression re("Content-Length:\\s*(\\d+)", QRegularExpression::CaseInsensitiveOption);
    auto match = re.match(headers);
    if (match.hasMatch())
        return match.captured(1).toInt();
    return 0;
}

static QString getBoundary(const QByteArray &headers)
{
    QRegularExpression re("boundary=(.+)", QRegularExpression::CaseInsensitiveOption);
    auto match = re.match(headers);
    if (match.hasMatch())
        return match.captured(1).trimmed();
    return QString();
}

// 解析 multipart 文件数据，同时返回原始文件名和文件内容
static QByteArray extractFileFromMultipart(const QByteArray &body, const QString &boundary, QString &outFileName)
{
    if (boundary.isEmpty())
        return QByteArray();

    QString boundaryStr = "--" + boundary;
    QByteArray boundaryBytes = boundaryStr.toUtf8();
    QByteArray endBoundaryBytes = (boundaryStr + "--").toUtf8();

    int start = body.indexOf(boundaryBytes);
    if (start < 0)
        return QByteArray();

    int partStart = start + boundaryBytes.size();
    if (body.mid(partStart, 2) == "\r\n")
        partStart += 2;

    int partEnd = body.indexOf(boundaryBytes, partStart);
    if (partEnd < 0)
        partEnd = body.indexOf(endBoundaryBytes, partStart);
    if (partEnd < 0)
        return QByteArray();

    QByteArray part = body.mid(partStart, partEnd - partStart);
    int headerEnd = part.indexOf("\r\n\r\n");
    if (headerEnd < 0)
        return QByteArray();

    QByteArray headersPart = part.left(headerEnd);
    QByteArray fileData = part.mid(headerEnd + 4);
    while (fileData.endsWith("\r\n"))
        fileData.chop(2);

    QRegularExpression filenameRe("filename=\"([^\"]+)\"", QRegularExpression::CaseInsensitiveOption);
    auto match = filenameRe.match(QString::fromUtf8(headersPart));
    if (match.hasMatch())
        outFileName = match.captured(1);

    return fileData;
}

static const char *httpStatusText(int code)
{
    switch (code) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    case 500: return "Internal Server Error";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    default:  return "OK";
    }
}

// keepAlive = true 时写完即返回，连接留给下一条请求复用（长连接）。
// 原来无条件 disconnectFromHost()，导致每条请求都新建 TCP 连接，
// 压测时临时端口被 TIME_WAIT 吃光，客户端报 12029。
static void sendResponse(QTcpSocket *socket, int statusCode, const QByteArray &contentType,
                         const QByteArray &body, bool keepAlive = true,
                         const QByteArray &extraHeaders = QByteArray())
{
    QByteArray response;
    response.reserve(body.size() + 256 + extraHeaders.size());

    response += "HTTP/1.1 " + QByteArray::number(statusCode) + " "
                + httpStatusText(statusCode) + "\r\n";
    response += "Content-Type: " + contentType + "\r\n";
    // 必须有 Content-Length：否则客户端只能靠「连接关闭」判断响应体结束，
    // 那样长连接无从谈起
    response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    response += "Access-Control-Allow-Origin: *\r\n";
    response += keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    response += extraHeaders;   // 调用方自带 "\r\n" 结尾（如 Set-Cookie）
    response += "\r\n";
    response += body;

    socket->write(response);
    socket->flush();

    if (!keepAlive)
        socket->disconnectFromHost();
}

static void sendErrorResponse(QTcpSocket *socket, int code, const QString &message,
                              bool keepAlive = true)
{
    QByteArray body = message.toUtf8();
    sendResponse(socket, code, "text/plain; charset=utf-8", body, keepAlive);
}



// 从请求头里取 Cookie: webui_token=xxx（webui 静态页首访带 ?token= 时种下，之后资源/刷新靠它）
static QString webuiCookieToken(const QByteArray &headerPart)
{
    const QString headers = QString::fromLatin1(headerPart);
    QRegularExpression re(QStringLiteral("(?:^|\\r?\\n)\\s*Cookie\\s*:\\s*([^\\r\\n]*)"),
                          QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatch m = re.match(headers);
    if (!m.hasMatch())
        return QString();
    const QStringList pairs = m.captured(1).split(';');
    for (const QString &p : pairs) {
        const int eq = p.indexOf('=');
        if (eq <= 0)
            continue;
        if (p.left(eq).trimmed() == QLatin1String("webui_token"))
            return QUrl::fromPercentEncoding(p.mid(eq + 1).trimmed().toUtf8());
    }
    return QString();
}

static void webui(QTcpSocket *socket, const QByteArray &pathQuery, const QByteArray &headerPart)
{
    // 1. 分离路径和查询参数
    QString path = QString::fromUtf8(pathQuery);
    int qmPos = path.indexOf('?');
    QString pathOnly = (qmPos != -1) ? path.left(qmPos) : path;
    QString queryPart = (qmPos != -1) ? path.mid(qmPos + 1) : QString();

    QUrlQuery urlQuery(queryPart);
    const QString queryToken = urlQuery.queryItemValue("token");

    // 静态页也要 token：否则任何爬虫/扫描器直接 GET /webui/ 就能拿到页面（之前只挡了 WS）。
    // 放行规则与 WS 一致：本机（127.0.0.1 / ::1）免 token；远程必须 ?token= 或 Cookie webui_token。
    const QHostAddress peerAddr = socket->peerAddress();
    bool isLocal = peerAddr.isLoopback();
    if (!isLocal && peerAddr.protocol() == QAbstractSocket::IPv6Protocol)
        isLocal = (peerAddr.toIPv4Address() >> 24) == 0x7f;   // IPv4-mapped ::ffff:127.x

    QString token = queryToken;
    const bool fromQuery = !token.isEmpty();
    if (token.isEmpty())
        token = webuiCookieToken(headerPart);

    if (!isLocal && (ws_token.isEmpty() || token != ws_token)) {
        sendErrorResponse(socket, 403, "Forbidden");
        return;
    }

    // 首次用 ?token= 进来的远程访问：种 HttpOnly Cookie，后续 index.html 里的
    // style.css / app.js 等相对资源请求自动带上，前端不用改。
    QByteArray extraHeaders;
    if (!isLocal && fromQuery) {
        extraHeaders = "Set-Cookie: webui_token=" + token.toUtf8()
                       + "; Path=/webui; Max-Age=2592000; HttpOnly; SameSite=Strict";
        if (g_ssl)
            extraHeaders += "; Secure";
        extraHeaders += "\r\n";
    }

    QString relativePath;
    if (pathOnly.startsWith("/webui/")) {
        relativePath = pathOnly.mid(6);           // 去掉 "/webui/"
        while (relativePath.startsWith('/'))      // 移除所有前导斜杠
            relativePath = relativePath.mid(1);
        if (relativePath.isEmpty())               // "/webui/" 本身 → 首页
            relativePath = "index.html";
    } else if (pathOnly == "/webui" || pathOnly == "/webui/") {
        relativePath = "index.html";
    } else {
        sendErrorResponse(socket, 404, "Invalid path");
        return;
    }

    relativePath = QDir::cleanPath(relativePath);
    if (relativePath.startsWith('/')) {
        sendErrorResponse(socket, 403, "Forbidden");
        return;
    }

    if (relativePath.contains("..") || relativePath.startsWith("..")) {
        sendErrorResponse(socket, 403, "Forbidden");
        return;
    }

    QString baseDir = "./webui";
    QDir baseDirObj(baseDir);
    QString fullPath = baseDirObj.absoluteFilePath(relativePath);
    if (!fullPath.startsWith(baseDirObj.absolutePath())) {
        sendErrorResponse(socket, 403, "Forbidden");
        return;
    }

    QFileInfo fi(fullPath);
    if (!fi.exists() || !fi.isFile()) {
        sendErrorResponse(socket, 404, "File not found");
        return;
    }

    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) {
        sendErrorResponse(socket, 500, "Cannot open file");
        return;
    }
    QByteArray data = file.readAll();
    file.close();

    QMimeDatabase mimeDb;
    QString mimeType = mimeDb.mimeTypeForFile(fullPath).name();
    if (mimeType.isEmpty())
        mimeType = "application/octet-stream";

    if (fi.fileName().endsWith(".html", Qt::CaseInsensitive)) {
        // 所有 html 页面都做占位符替换（index.html / admin.html 等）
        QString content = QString::fromUtf8(data);
        content.replace("占位符方式",  g_ssl ? "wss" : "ws");
        content.replace("占位符端口", QString::number(g_config["webws_p"].toInt()));
        content.replace("占位符token", token);
        data = content.toUtf8();
    }
    sendResponse(socket, 200, mimeType.toUtf8(), data, true, extraHeaders);
}
bool isImagePath(const QString &filePath)
{
    QFileInfo info(filePath);
    QString suffix = info.suffix();  // 得到 "jpg", "png" 等（不含点）
    if (suffix.isEmpty())
        return false;

    static const QStringList imageSuffixes = {
        "jpg", "jpeg", "png", "gif", "bmp",
        "tiff", "tif", "webp", "ico", "svg"
    };
    return imageSuffixes.contains(suffix, Qt::CaseInsensitive);
}
static void handleGet(QTcpSocket *socket, const QByteArray &pathQuery)
{
    QUrl url(QString::fromUtf8(pathQuery));
    QUrlQuery query(url);
    // FullyDecoded：默认的 PrettyDecoded 不会还原 %2F（保留字符 '/'），
    // 导致 upload() 用 toPercentEncoding 拼出来的 C%3A%2FUsers%2F... 一律 404。
    QString filePath = query.queryItemValue("path", QUrl::FullyDecoded);
    filePath.replace("%3A",":");
    Message msg;

    QDateTime currentDateTime = QDateTime::currentDateTime();
    msg.timestamp = currentDateTime.toString("yyyy-MM-dd HH:mm:ss");
    if (filePath.isEmpty()) {
        sendErrorResponse(socket, 400, "Missing 'path' parameter");
        msg.msg = "http图床 请求路径为空";
        logPage->onNewLogAdded(0,0,0,"",msg);
        return;
    }
    if (!isImagePath(filePath)) {
        msg.msg = "http图床 尝试请求非图片文件 路径："+filePath;
        logPage->onNewLogAdded(0,0,0,"",msg);
        sendErrorResponse(socket, 404, "File not found");
        return;
    }

    QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile()) {
        sendErrorResponse(socket, 404, "File not found");
        msg.msg = "http图床(404) path:"+filePath;
        logPage->onNewLogAdded(0,0,0,"",msg);
        return;
    }

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        sendErrorResponse(socket, 500, "Failed to open file");
        msg.msg = "http图床(500)打开文件失败 path:"+filePath;
        logPage->onNewLogAdded(0,0,0,"",msg);
        return;
    }
    QByteArray data = file.readAll();
    file.close();

    QMimeDatabase mimeDb;
    QString mimeType = mimeDb.mimeTypeForFile(filePath).name();
    if (mimeType.isEmpty())
        mimeType = "application/octet-stream";

    msg.msg = "http(200)图床 请求："+filePath;
    logPage->onNewLogAdded(0,0,0,"",msg);
    sendResponse(socket, 200, mimeType.toUtf8(), data);
}
// 计算 MD5 哈希（十六进制小写）
static QString calculateMd5(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Md5).toHex();
}

// 核心上传逻辑：保存文件并返回 JSON 响应
static void processUpload(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body, const QByteArray &pathQuery)
{



    QDir dir;
    if (!dir.exists("uploads"))
        dir.mkdir("uploads");

    // 检查 Content-Type 是否为 multipart/form-data
    QString contentType;
    QRegularExpression ctRe("Content-Type: (.+)", QRegularExpression::CaseInsensitiveOption);
    auto match = ctRe.match(QString::fromUtf8(headers));
    if (match.hasMatch())
        contentType = match.captured(1);

    if (!contentType.contains("multipart/form-data")) {
        sendErrorResponse(socket, 400, "Expected multipart/form-data");
        return;
    }

    QString boundary = getBoundary(headers);
    if (boundary.isEmpty()) {
        sendErrorResponse(socket, 400, "Missing boundary");
        return;
    }

    QString originalFileName;
    QByteArray fileData = extractFileFromMultipart(body, boundary, originalFileName);
    if (fileData.isEmpty()) {
        sendErrorResponse(socket, 400, "No file data found");
        return;
    }

    // 计算哈希
    QString hashHex = calculateMd5(fileData);

    // 提取扩展名
    QString extension;
    if (!originalFileName.isEmpty()) {
        QFileInfo fi(originalFileName);
        QString suffix = fi.suffix();
        if (!suffix.isEmpty())
            extension = "." + suffix;
    }

    QString savePath = QDir::current().absolutePath() + "/uploads/" + hashHex + extension;

    // 去重保存
    bool fileAlreadyExists = QFile::exists(savePath);
    if (!fileAlreadyExists) {
        QFile newFile(savePath);
        if (!newFile.open(QIODevice::WriteOnly)) {
            sendErrorResponse(socket, 500, "Failed to save file");
            return;
        }
        newFile.write(fileData);
        newFile.close();
    }

    // 构造访问 URL
    QString accessUrl = QString("http://%1:%2/?path=%3").arg(g_ip).arg(g_port).arg(QString::fromUtf8(QUrl::toPercentEncoding(savePath)));
    QJsonObject respObj;
    respObj["url"] = accessUrl;
    respObj["hash"] = hashHex;
    QByteArray respBody = QJsonDocument(respObj).toJson(QJsonDocument::Compact);

    sendResponse(socket, 200, "application/json", respBody);
}

// 原有 /upload 接口（改用 Token 认证）
static void handlePost(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body, const QByteArray &pathQuery)
{
    processUpload(socket, headers, body, pathQuery);
}

// 新增远程上传接口 /remote_upload（与 /upload 逻辑完全相同，只是路径不同）
static void handleRemotePost(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body, const QByteArray &pathQuery)
{
    processUpload(socket, headers, body, pathQuery);
}
static void handleUploadByPath(QTcpSocket *socket, const QByteArray &headers, const QByteArray &body, const QByteArray &pathQuery)
{
    // 1. 可选：只允许本机访问
    if (!socket->peerAddress().isLoopback()) {
        sendErrorResponse(socket, 403, "Only localhost is allowed");
        return;
    }

    // 2. 解析 JSON body
    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(body, &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        sendErrorResponse(socket, 400, "Invalid JSON, expected {\"path\": \"...\"}");
        return;
    }
    QJsonObject obj = doc.object();
    if (!obj.contains("path") || !obj["path"].isString()) {
        sendErrorResponse(socket, 400, "Missing 'path' field");
        return;
    }
    QString localPath = obj["path"].toString();

    // 3. 读取本地文件
    QFileInfo srcInfo(localPath);
    if (!srcInfo.exists() || !srcInfo.isFile()) {
        sendErrorResponse(socket, 404, "Local file not found");
        return;
    }
    QFile srcFile(localPath);
    if (!srcFile.open(QIODevice::ReadOnly)) {
        sendErrorResponse(socket, 500, "Failed to open local file");
        return;
    }
    QByteArray fileData = srcFile.readAll();
    srcFile.close();

    // 4. 保存到 uploads 目录（去重）
    QString hashHex = calculateMd5(fileData);
    QString extension = srcInfo.suffix();
    if (!extension.isEmpty())
        extension = "." + extension;
    QString savePath = QDir::current().absolutePath() + "/uploads/" + hashHex + extension;

    if (!QFile::exists(savePath)) {
        QFile destFile(savePath);
        if (!destFile.open(QIODevice::WriteOnly)) {
            sendErrorResponse(socket, 500, "Failed to save file");
            return;
        }
        destFile.write(fileData);
        destFile.close();
    }

    // 5. 返回 URL
    QString accessUrl = QString("http://%1:%2/?path=%3")
                            .arg(g_ip)
                            .arg(g_port)
                            .arg(QString::fromUtf8(QUrl::toPercentEncoding(savePath)));
    QJsonObject respObj;
    respObj["url"] = accessUrl;
    respObj["hash"] = hashHex;
    QByteArray respBody = QJsonDocument(respObj).toJson(QJsonDocument::Compact);
    sendResponse(socket, 200, "application/json", respBody);
}// 使用 Qt 的 HTTP 客户端直接调用 /upload_by_path



QString uploadImageByPath(const QString &serverUrl, const QString &localPath, int timeoutMs, QString *errorMsg)
{
    // 1. 检查本地文件是否存在且可读
    QFileInfo fi(localPath);
    if (!fi.exists()) {
        if (errorMsg) *errorMsg = QString("Local file does not exist: %1").arg(localPath);
        return QString();
    }
    if (!fi.isFile()) {
        if (errorMsg) *errorMsg = QString("Path is not a file: %1").arg(localPath);
        return QString();
    }
    if (!fi.isReadable()) {
        if (errorMsg) *errorMsg = QString("File is not readable: %1").arg(localPath);
        return QString();
    }

    QString url = serverUrl +"/upload_by_path";
    QByteArray data = QString(R"({"path":"%1"})").arg(localPath).toUtf8();
    // ⚠ 必须 try/catch：NetManager::post 在失败 / 超时 / 被 abort 时是
    //   promise->set_exception(...)，get() 抛 std::runtime_error。
    //   设置页「测试接口」在 GUI 线程直接调本函数，不接住 = std::terminate（进程直接没）。
    QByteArray responseBody;
    try {
        std::future<QByteArray> future = NetManager::instance()->post(url, data, QHash<QString,QString>(), timeoutMs);
        responseBody = future.get();
    } catch (const std::exception &e) {
        if (errorMsg) *errorMsg = QString("Request failed: %1").arg(e.what());
        return QString();
    } catch (...) {
        if (errorMsg) *errorMsg = QStringLiteral("Request failed");
        return QString();
    }
    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(responseBody, &parseErr);
    if (parseErr.error != QJsonParseError::NoError) {
        if (errorMsg) *errorMsg = QString("JSON parse error: %1").arg(parseErr.errorString());
        return QString();
    }
    QString urlResult = doc.object().value("url").toString();
    if (urlResult.isEmpty()) {
        if (errorMsg) *errorMsg = "Response missing 'url' field";
        return QString();
    }
    return urlResult;
}

QString webhook_sig(const QJsonObject &obj, const QString &secret);
QString webhook(QTcpSocket *socket, const QByteArray &pathQuery, const QByteArray &body) {


    QStringList parts = QString::fromUtf8(pathQuery).split('/', Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        return "{}";
    }
    bool ok=false;
    int appid = parts[1].toInt(&ok);  // ✅ 这里 parts[1] 就是 "11111111"

    if (!ok) return "{}";

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(body, &err);
    if (err.error != QJsonParseError::NoError) return "{}";
    QJsonObject obj = doc.object();
    int op = obj.value("op").toInt(-1);
    auto it = m_botClients.find(appid);

    if (it == m_botClients.end()){

        if(op==13){


            if(parts.size()>=3){
                if(parts[2].size()>=16){
                    QString text =webhook_sig(obj,parts[2]);
                    AppendEventLog("未存在的账号 "+parts[1]+" secret:"+parts[2]+" webhook 验证op:13 res:"+text);
                    return text;
                }
            }
        }
        static int jishu;
        jishu++;
        if(jishu%100==0){
            AppendEventLog(QString("收到不在账号列表的机器人信息：%1 如果不是你的机器人 你可以尝试 更换端口 这里是 每100条只显示一条 内容：%2").arg(appid).arg(QString::fromUtf8(body)));
        }

        return "{}";
    }
    auto* client = it.value();


    if(op==13){
        QString text =webhook_sig(obj,client->m_info->secret); //优化方法 直接 文本判断 op 是否 13 再解析
        AppendEventLog("webhook 验证op:13 res:"+text);
        return text;
    }
    //QElapsedTimer t;
    //t.start();
    //auto &m_client = m_botClients[appid];
    //for(int i=0;i<10000;++i)
    //{
    //    m_client->onTextMessage(body);
    //}
    //qDebug() <<"time:" << t.elapsed();

    client->onTextMessageReceived(QString::fromUtf8(body));
    if(client->m_info->autoht)  return "{\"code\":0}";
    return "{}";
}

static void handleRequest(QTcpSocket *socket)
{

    g_connBuffers[socket].append(socket->readAll());
    QByteArray &buffer = g_connBuffers[socket];

    bool keepAlive = true;

    // while 而非 if：长连接下客户端可能把多条请求合并进一个 TCP 包
    while (true) {
        const int headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd == -1)
            break;                       // 请求头没收全，等下一次 readyRead

        const QByteArray headerPart = buffer.left(headerEnd);
        const int contentLength = getContentLength(headerPart);
        const int totalNeeded = headerEnd + 4 + contentLength;
        if (buffer.size() < totalNeeded)
            break;                       // body 没收全，等下一次 readyRead

        const QByteArray requestData = buffer.left(totalNeeded);
        buffer.remove(0, totalNeeded);

        const QList<QByteArray> lines = requestData.split('\n');
        if (lines.isEmpty()) {
            sendErrorResponse(socket, 400, "Bad request", false);
            keepAlive = false;
            break;
        }

        const QByteArray requestLine = lines[0].trimmed();
        const QList<QByteArray> parts = requestLine.split(' ');
        if (parts.size() < 2) {
            sendErrorResponse(socket, 400, "Malformed request line", false);
            keepAlive = false;
            break;
        }

        const QByteArray method = parts[0];
        const QByteArray path   = parts[1];

        // 客户端明确要求关闭时，本条处理完就断
        if (headerPart.toLower().contains("connection: close"))
            keepAlive = false;

        const int bodyStart = requestData.indexOf("\r\n\r\n") + 4;
        QByteArray body;
        if (bodyStart > 0 && bodyStart < requestData.size())
            body = requestData.mid(bodyStart);

        if (method == "GET") {
            if (path.startsWith("/web"))
                webui(socket, path, headerPart);
            else
                handleGet(socket, path);

        } else if (method == "POST") {
            //AppendEventLog("收到webhook 信息："+body);
            if (path.startsWith("/webhook/"))
            {
                sendResponse(socket, 200, "application/json",
                             webhook(socket, path, body).toUtf8(), keepAlive);
            }

            else if (path.startsWith("/upload")) {        // 原有的 /upload 或 /remote_upload
                handlePost(socket, headerPart, body, path);
            } else if (path == "/remote_upload" || path == "/remote_upload/") {
                handleRemotePost(socket, headerPart, body, path);
            } else if (path == "/upload_by_path" || path == "/upload_by_path/") {
                handleUploadByPath(socket, headerPart, body, path);   // 新增
            } else {
                sendErrorResponse(socket, 404, "Not Found", keepAlive);
            }
        } else {
            sendErrorResponse(socket, 404, "Not Found", keepAlive);
        }

        if (!keepAlive)
            break;
    }

    if (!keepAlive) {
        socket->disconnectFromHost();
        releaseConnBuffer(socket);
    }
    // keepAlive 为 true：什么都不做，等下一个 readyRead 复用这条连接
}
// 本地直接保存文件的辅助函数（供内部调用）
QString upload(const QString &path)
{
    if(!g_server) return QString();
    if(g_ip.isEmpty()) return QString();
    if(!e_img) return QString();
    if(g_ssl)
        return QString("https://%1:%2/?path=%3").arg(g_ip).arg(g_port).arg(QString::fromUtf8(QUrl::toPercentEncoding(path)));
    else
        return QString("http://%1:%2/?path=%3").arg(g_ip).arg(g_port).arg(QString::fromUtf8(QUrl::toPercentEncoding(path)));
}

QString upload(const QByteArray &data)
{
    if(g_ip.isEmpty()) return QString();
    if(!e_img) return QString();
    QString hashHex = calculateMd5(data);
    QString savePath = QDir::current().absolutePath() + "/uploads/" + hashHex + ".png";
    bool fileAlreadyExists = QFile::exists(savePath);
    if (!fileAlreadyExists) {
        QFile newFile(savePath);
        if (!newFile.open(QIODevice::WriteOnly)) {
            return QString();
        }
        newFile.write(data);
        newFile.close();
    }
    return QString("http://%1:%2/?path=%3").arg(g_ip).arg(g_port).arg(QString::fromUtf8(QUrl::toPercentEncoding(savePath)));
}
void stopImageServer()
{
    if (!g_server) {
        return;
    }
    g_server->close();
    delete g_server;
    g_server = nullptr;
}

// 对外启动函数
// 新增两个参数，默认空字符串表示不启用 SSL
bool startImageServer(quint16 port,
                      const QString &certPath = "",
                      const QString &keyPath = "",const QString &ssl_pem="")
{
    if(port!=g_port)
        stopImageServer();
    if (g_server) {
        qDebug() << "Server already running on port" << g_port;
        return true;
    }
    if (!QDir().mkpath(g_allowedReadDir)) {
        return false;
    }

    g_server = new HttpImageServer();
    g_ssl=false;
    // 尝试加载证书（如果提供了路径）
    if (!certPath.isEmpty() && !keyPath.isEmpty()) {
        AppendEventLog("检测到SSL证书 启用SSL模型");
        if (!g_server->setupSsl(certPath, keyPath,ssl_pem)) {
            AppendEventLog("webhook SSL设置失败 请确认证书");

        }else g_ssl=true;
    }

    // 默认只有 30，高并发下待处理队列一满新连接就被直接拒绝（客户端表现为 12029）
    g_server->setMaxPendingConnections(4096);

    if (!g_server->listen(QHostAddress::Any, port)) {
        // 以前这里只说 "Failed to start server on port X"，不带原因，
        // headless 下根本分不清是端口被占用还是权限不足（<1024 需要 root）。
        const QString reason = g_server->errorString();
        qWarning().noquote() << QString("Failed to start server on port %1: %2").arg(port).arg(reason);
        AppendEventLog(QString("HTTP 端口 %1 监听失败：%2（端口被占用就换个端口，或用 --webui-port 临时指定）")
                           .arg(port).arg(reason), 0xff);
        delete g_server;
        g_server = nullptr;
        return false;
    }

    g_port = port;
    if (g_server->isSslEnabled()) {
        AppendEventLog( "HTTPS Server started on port"+QString::number(port));
    } else {
        AppendEventLog( "HTTP Server started on port"+QString::number(port));
    }
    return true;
}

void set_ip(const QString &ip)
{
    g_ip = ip;
}


static QString generateBoundary()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).replace("-", "");
}

static QByteArray buildMultipart(const QString& fieldName, const QString& fileName, const QByteArray& fileData, const QString& boundary)
{
    QByteArray body;
    body.append("--" + boundary.toUtf8() + "\r\n");
    body.append("Content-Disposition: form-data; name=\"" + fieldName.toUtf8() + "\"; filename=\"" + fileName.toUtf8() + "\"\r\n");
    body.append("Content-Type: application/octet-stream\r\n\r\n");
    body.append(fileData);
    body.append("\r\n");
    body.append("--" + boundary.toUtf8() + "--\r\n");
    return body;
}


 #include "image-server.moc"