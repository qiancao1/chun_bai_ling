#include "netmanager.h"
#include "global.h"
#include <qhash.h>
#include <QElapsedTimer>
#include <qmetaobject.h>
#include <qnetworkreply.h>
#include <qpointer.h>
#include <qrunnable.h>
#include <qsslerror.h>
#include <qthread.h>
#include <qthreadpool.h>
#include <qtimer.h>
#include <qurl.h>

// 回调默认丢线程池（不落主线程、不落调用方线程）
NetManager::CallbackThread NetManager::s_cbThread = CallbackOnPoolThread;

// ── 统一请求头默认值 / 协议开关 ──
//
// UA 默认值刻意与 qqbotclient.cpp 里 WS 握手那套"完整头"一致（同一条腾讯网关，
// 同一个进程，两条路的客户端指纹必须是同一个），否则 WAF 做关联分析时很容易
// 把"WS 自称浏览器、HTTP 自称空"判成异常。要换成自称（qiancao/x.y）就调
// NetManager::setDefaultUserAgent()，传空串则完全不补 UA。
QString NetManager::s_userAgent = QStringLiteral(
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");

bool NetManager::s_http2Enabled = true;

// 头值是否全是 HTTP/1.1 允许的 ASCII（含水平制表符）。
// HTTP 头的 value 名义上是 ISO-8859-1/ASCII，实际服务器绝大多数只认 ASCII；
// 中文按 UTF-8 塞进去是裸多字节，会被严格实现直接判 400 Bad Request
// （COS 更狠：签名把 header 算进去，直接 SignatureDoesNotMatch）。
static bool isAsciiHeaderValue(const QByteArray &v)
{
    for (int i = 0; i < v.size(); ++i) {
        const uchar c = uchar(v.at(i));
        if (c > 0x7E || (c < 0x20 && c != '\t'))
            return false;
    }
    return true;
}

void NetManager::applyHeaders(QNetworkRequest &request,
                              const QHash<QString, QString> &headers,
                              bool allowContentType,
                              bool skipHost)
{
    bool hasUa = false;
    bool hasAccept = false;

    for (auto it = headers.begin(); it != headers.end(); ++it) {
        const QByteArray key = it.key().toUtf8();
        const QByteArray val = it.value().toUtf8();

        // 非法头名（空 / 带空格 / 带换行）一律不发：这类东西发出去不是 400 就是
        // 被中间层当成请求头注入（RFC 7230 §3.2.4 明确要求拒绝）。
        if (key.isEmpty() || key.contains('\r') || key.contains('\n') || key.contains(' '))
            continue;
        if (val.contains('\r') || val.contains('\n') || !isAsciiHeaderValue(val))
            continue;

        // COS 内网改写自己写了 Host（签名按 Host 校验），业务头里的 Host 不能覆盖它
        if (skipHost && qstricmp(key.constData(), "Host") == 0)
            continue;

        // 没有 body 的请求（GET 等），Content-Type 描述的是 body 的类型，
        // 带了属于非标准用法（RFC 7231 §3.1.1.5），严格网关会当非法请求拒掉。
        if (!allowContentType && qstricmp(key.constData(), "Content-Type") == 0)
            continue;

        if (qstricmp(key.constData(), "User-Agent") == 0)      hasUa = true;
        else if (qstricmp(key.constData(), "Accept") == 0)     hasAccept = true;

        request.setRawHeader(key, val);
    }

    // 兜底：调用方没给就补一套。Qt 不会自动加这两个头。
    if (!hasUa && !s_userAgent.isEmpty())
        request.setRawHeader("User-Agent", s_userAgent.toUtf8());
    if (!hasAccept)
        request.setRawHeader("Accept", "*/*");

    // Connection / Keep-Alive / Transfer-Encoding 不在这里补：
    // HTTP/2 下它们是禁止的伪头，由 Qt 按协议版本自己决定。
}

// 把回调交出去执行。必须在网络线程里调用。
//
// CallbackOnPoolThread：包成 QRunnable 丢进全局线程池。
//   - worker 没有事件循环，所以只能「包成任务丢进去」，不能 invokeMethod 投递；
//   - 复用业务已有的 worker，不额外起线程、不额外上下文切换；
//   - 回调在 worker 里跑完即止，互相并行。
// CallbackOnNetThread：原地执行（回调极轻量时才用，重活会堵住网络线程）。
void NetManager::dispatchCallback(CallbackThread where,
                                  const QString &response,
                                  QNetworkReply::NetworkError err,
                                  Callback cb)
{
    if (!cb)
        return;

    if (where == CallbackOnNetThread) {
        cb(response, err);
        return;
    }

    // 把回调拷进一个自持有的 QRunnable，交给全局线程池。
    // 线程池会在某个 worker 线程上执行 run()，跑完自动 delete（setAutoDelete(true)）。
    QRunnable *task = QRunnable::create([cb, response, err]() {
        cb(response, err);
    });
    QThreadPool::globalInstance()->start(task);
}



void NetManager::dispatchCallbackEx(CallbackThread where,
                                    const NetReplyInfo &info,
                                    CallbackEx cb)
{
    if (!cb)
        return;

    if (where == CallbackOnNetThread) {
        cb(info);
        return;
    }

    QRunnable *task = QRunnable::create([cb, info]() {
        cb(info);
    });
    QThreadPool::globalInstance()->start(task);
}


void NetManager::init() {
    // 只起一条网络线程，不预建任何 QNAM。
    // 连接池改为「按 host 惰性创建、按流量自适应大小」——
    // 低频 host 只占 1 个 NAM（连接复用率最高），高频 host 再逐步加。
    m_netThread = new QThread(this);
    m_netThread->start();

    // 周期性回收：某 host 连续多轮没有在途请求时，把扩出来的多余 NAM 收掉，
    // 只留 kNamMin 个（保留 1 个能保住连接复用）。
    QTimer *gc = new QTimer(this);
    gc->setInterval(5000);
    QObject::connect(gc, &QTimer::timeout, this, [this]() {
        QMutexLocker locker(&m_managerMutex);
        for (auto it = m_pools.begin(); it != m_pools.end(); ++it) {
            HostPool *p = it.value();
            if (p->inflight > 0) {
                p->idleTicks = 0;
                continue;
            }
            if (++p->idleTicks < 3)          // 连续 15 秒空闲才缩容
                continue;
            p->idleTicks = 0;
            while (p->nams.size() > kNamMin) {
                QNetworkAccessManager *mgr = p->nams.takeLast();
                mgr->deleteLater();          // 跨线程，必须用 deleteLater
            }
        }
    });
    gc->start();
}

// 取该 host 的连接池，不存在则建。调用方必须已持有 m_managerMutex。
NetManager::HostPool *NetManager::poolFor(const QString &host)
{
    HostPool *p = m_pools.value(host, nullptr);
    if (p)
        return p;

    p = new HostPool;
    // 首个 NAM 在这里同步建出来，保证 acquire 后一定能拿到
    QNetworkAccessManager *mgr = new QNetworkAccessManager();
    mgr->moveToThread(m_netThread);
    p->nams.append(mgr);
    m_pools.insert(host, p);
    return p;
}

// 按 host 取一个 NAM，并在池内轮询。
//
// 池内 NAM 数量由「该 host 当前在途请求数」驱动：
//   在途 1~6   → 1 个 NAM（就一个连接池，复用率最高）
//   在途 7~12  → 2 个 NAM
//   ...
// 上限 kNamMax。每 NAM 对同一 host 只有 6 条连接（Qt 硬限制），
// 所以需要的 NAM 数 = ceil(目标并发 / 6)。
QNetworkAccessManager *NetManager::pickManager(const QString &url, int needConcurrency)
{
    const QString host = QUrl(url).host().toLower();

    QMutexLocker locker(&m_managerMutex);
    if (!m_netThread)
        return nullptr;

    HostPool *p = poolFor(host);
    p->inflight += 1;          // 计入本次请求
    p->idleTicks = 0;

    // ---- 按需扩容 ----
    // needConcurrency <= 0 表示不限，直接给到该 host 的上限；
    // 否则按 6 条/NAM 反推，并至少覆盖当前在途数
    // （枚举常量参与模板推导会歧义，统一先取成 int）
    const int kMin = int(kNamMin);
    const int kMax = int(kNamMax);
    const int connPer = int(kConnPerNam);

    int want = 0;
    const int byInflight = (p->inflight + connPer - 1) / connPer;
    if (needConcurrency <= 0) {
        want = kMax;
    } else {
        const int byNeed = (needConcurrency + connPer - 1) / connPer;
        want = qMax(byNeed, byInflight);
    }
    want = qBound(kMin, want, kMax);

    while (p->nams.size() < want) {
        QNetworkAccessManager *mgr = new QNetworkAccessManager();
        mgr->moveToThread(m_netThread);
        p->nams.append(mgr);
    }

    const int idx = (p->rr++) % p->nams.size();
    return p->nams[idx];
}

// 请求完成时调用：该 host 在途数 -1。
void NetManager::notifyFinished(const QString &url)
{
    const QString host = QUrl(url).host().toLower();

    QMutexLocker locker(&m_managerMutex);
    HostPool *p = m_pools.value(host, nullptr);
    if (!p)
        return;

    if (p->inflight > 0)
        p->inflight -= 1;
}

// 关掉该 host 池里的所有连接。
//
// 为什么需要：QNetworkAccessManager 的 keep-alive / HTTP/2 连接在对端异常断开后
// 有时不会被及时回收，后续请求继续往这条死连接上写 → 每次都拿不到响应体
// （表现就是「获取登录Ws错误: illegal value / 网络不通」，而且重启程序立刻恢复，
// 因为重启等于换了一套 QNAM）。clearConnectionCache() 只断空闲连接，
// 在途请求不受影响，所以可以随时调用。
void NetManager::clearConnectionCache(const QString &url)
{
    const QString host = QUrl(url).host().toLower();

    QList<QNetworkAccessManager *> nams;
    {
        QMutexLocker locker(&m_managerMutex);
        HostPool *p = m_pools.value(host, nullptr);
        if (!p)
            return;
        // 还有别的请求在这个 host 上跑（消息发送等）就先别动连接：
        // 等这一批跑完、下一次失败时再来断，避免打断正常业务。
        if (p->inflight > 0)
            return;
        nams = p->nams;
    }

    // NAM 亲和性在网络线程，且可能被 GC 定时器 deleteLater 掉 ——
    // 用 QPointer 兜住：对象没了就跳过，绝不对野指针调方法。
    for (QNetworkAccessManager *mgr : std::as_const(nams)) {
        QPointer<QNetworkAccessManager> guard(mgr);
        QMetaObject::invokeMethod(mgr, [guard]() {
            if (guard)
                guard->clearConnectionCache();
        }, Qt::QueuedConnection);
    }
}

// 彻底换掉该 host 的整套 QNAM。
//
// clearConnectionCache() 只断空闲连接，如果坏的是更下层（h2 会话状态、连接池索引等），
// 光断连接不一定能救回来。而「重启程序就好」之所以有效，本质就是整套 QNAM 被重建了。
// 这里直接等价做掉：池子整个丢掉，下一次请求 pickManager 会惰性建一套全新的。
//
// 安全前提：只在该 host 没有在途请求时执行（有就原样放回，等下次机会），
// 这样不会把别人正在跑的请求（发消息、传文件）连根拔掉。
void NetManager::resetHostPool(const QString &url)
{
    const QString host = QUrl(url).host().toLower();

    QList<QNetworkAccessManager *> nams;
    {
        QMutexLocker locker(&m_managerMutex);
        HostPool *p = m_pools.take(host);
        if (!p)
            return;
        if (p->inflight > 0) {
            m_pools.insert(host, p);      // 还有请求在跑，放回去
            return;
        }
        nams = p->nams;
        delete p;                          // HostPool 是纯结构体，没有线程亲和性
    }

    // NAM 的亲和性在网络线程，只能 deleteLater（在网络线程的事件循环里真正销毁）。
    // 新池已经不在 m_pools 里了，pickManager 会建新的，互不影响。
    for (QNetworkAccessManager *mgr : std::as_const(nams))
        mgr->deleteLater();
}

void NetManager::postAsync(const QString& url, const QByteArray& data,
                           const QHash<QString, QString>& headers, int timeoutMs,
                           Callback callback, CallbackThread where) {
    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        dispatchCallback(where, QString(), QNetworkReply::UnknownNetworkError, callback);
        return;
    }

    // 将请求投递到 mgr 所在线程（如果 mgr 在主线程，则直接执行）
    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        applyHeaders(request, headers);              // POST 有 body，Content-Type 照发
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        QNetworkReply* reply = mgr->post(request, data);
        QTimer* timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);


        QObject::connect(reply, &QNetworkReply::finished, [self, url, callback, where, reply]() {
            // 先让连接池知道这个 host 的在途数降了
            self->notifyFinished(url);
            // 只把「数据」取出来就交给回调线程池，网络线程不做任何用户代码
            QString response = QString::fromUtf8(reply->readAll());
            QNetworkReply::NetworkError err = reply->error();
            reply->deleteLater();
            dispatchCallback(where, response, err, callback);
        });
    }, Qt::QueuedConnection);
}

std::future<QByteArray> NetManager::post(const QString &url, const QByteArray &jsonData,
                                      const QHash<QString, QString> &headers, int timeoutMs) {
    // 1. 使用 shared_ptr 管理 promise，保证跨线程安全
    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        promise->set_value(QByteArray());
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        applyHeaders(request, headers);              // POST 有 body，Content-Type 照发
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        QNetworkReply *reply = mgr->post(request, jsonData);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        // 证书问题会直接断掉连接，连复用都谈不上
        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
            promise->set_value(reply->readAll());
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future; // 毫秒级返回
}

std::future<RawReply> NetManager::postRaw(const QString &url, const QByteArray &data,
                                         const QHash<QString, QString> &headers, int timeoutMs) {
    auto promise = std::make_shared<std::promise<RawReply>>();
    std::future<RawReply> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        RawReply r;
        r.error = QNetworkReply::UnknownNetworkError;
        r.errorString = QStringLiteral("无法创建网络连接池");
        promise->set_value(r);
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        applyHeaders(request, headers);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        QNetworkReply *reply = mgr->post(request, data);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
            RawReply r;
            r.body = reply->readAll();
            r.error = reply->error();
            r.errorString = reply->errorString();
            r.httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            r.finalUrl = reply->url().toString();
            r.bytesReceived = r.body.size();
            promise->set_value(r);
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future;
}
// ── cos put 请求构建（阻塞版 put / 回调版 putAsync 共用）──
// 内网模式（g_neiw 非空，启动时探测已确定）：URL 域名区域段替换成 g_neiw
// （如 .accelerate. → .ap-guangzhou.），Host 头保留原域名（cos 签名按 Host 校验，路由也按 Host 走）
// ——连接时由内网 DNS 直达内网。
// 返回 true = 已改写内网。调用方据此禁用 HTTP/2（H2 无 Host 头，:authority 取自 URL 会顶掉手动 Host）。
// 公网（g_neiw 空）或非 cos 域名：原样直连，返回 false。
//
// 业务 headers 不在这里设：调用点随后统一走 applyHeaders(..., skipHost=true)，
// 这样 UA/Accept 兜底、非法值过滤只有一份实现，Host 也不会被业务头顶掉。
static bool buildCosPutRequest(const QString &url, const QHash<QString, QString> &headers, QNetworkRequest &request)
{
    Q_UNUSED(headers)
    QUrl originalUrl(url);
    QString originalHost = originalUrl.host();
    bool isCos = originalHost.contains(".cos.") || originalHost.contains(".myqcloud.com");

    bool rewritten = false;
    if (isCos && !g_neiw.isEmpty()) {
        QString newHost = originalHost;
        if (newHost.contains(".accelerate.")) {
            newHost.replace(".accelerate.", "." + g_neiw + ".");
        } else if (newHost.contains(".cos.")) {
            QStringList parts = originalHost.split('.');
            int cosIdx = parts.indexOf("cos");
            if (cosIdx != -1 && cosIdx + 1 < parts.size()) {
                parts[cosIdx + 1] = g_neiw;
                newHost = parts.join('.');
            }
        }
        if (newHost != originalHost) {
            QUrl newUrl = originalUrl;
            newUrl.setHost(newHost);
            request.setUrl(newUrl);
            request.setRawHeader("Host", originalHost.toUtf8());
            rewritten = true;
        }
    }
    if (!rewritten)
        request.setUrl(originalUrl);

    return rewritten;
}

std::future<QByteArray> NetManager::put(const QString &url, const QByteArray &data,
                                     const QHash<QString, QString> &headers, int timeoutMs,
                                     bool cosRewrite) {
    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        promise->set_value(QByteArray());
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        // cosRewrite=false：不碰 URL/Host（KG 图床等固定区域+签名的 PUT 不能被 g_neiw 改写）
        bool internalEp = false;
        if (cosRewrite) {
            internalEp = buildCosPutRequest(url, headers, request);
        } else {
            request.setUrl(QUrl(url));
        }
        applyHeaders(request, headers, true, /*skipHost=*/true);            // 业务头 + UA/Accept 兜底

        // 内网改写时禁用 HTTP/2：H2 无 Host 头（:authority 取自 URL 会顶掉手动 Host），HTTP/1.1 下手动 Host 必定生效
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled && !internalEp);
        QNetworkReply *reply = mgr->put(request, data);

        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });


        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
            if (reply->error() != QNetworkReply::NoError) {
                promise->set_exception(std::make_exception_ptr(
                    std::runtime_error(reply->errorString().toStdString())
                    ));
            } else {
                int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                if (statusCode >= 200 && statusCode < 300) {
                    promise->set_value(reply->readAll());
                } else {
                    promise->set_exception(std::make_exception_ptr(
                        std::runtime_error(("HTTP error " + std::to_string(statusCode)).c_str())
                        ));
                }
            }
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future;
}


std::future<QByteArray> NetManager::get(const QString &url,const QHash<QString, QString> &headers, int timeoutMs) {

    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        promise->set_value(QByteArray());
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;

        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        request.setUrl(QUrl(url));
        applyHeaders(request, headers, /*allowContentType=*/false);   // GET 无 body，不发 Content-Type

        QNetworkReply *reply = mgr->get(request);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
           promise->set_value(reply->readAll());
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future; // 毫秒级返回
}

// 带诊断信息的 GET（二进制安全）。get() 的失败路径什么都留不下，下载图片/文件时
// 「403 防盗链」和「DNS 没解析」都表现成空字符串 —— 这个方法把 status / Qt error /
// 最终 URL 全带回来，调用方才有得报。
std::future<RawReply> NetManager::getRaw(const QString &url,
                                         const QHash<QString, QString> &headers,
                                         int timeoutMs, int idleMs, bool disableHttp2) {
    auto promise = std::make_shared<std::promise<RawReply>>();
    std::future<RawReply> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        RawReply r;
        r.errorString = QStringLiteral("没有可用的 QNetworkAccessManager");
        promise->set_value(r);
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute,
                             s_http2Enabled && !disableHttp2);
        request.setUrl(QUrl(url));
        applyHeaders(request, headers, /*allowContentType=*/false);

        QNetworkReply *reply = mgr->get(request);

        // 元信息用：计时 + 重定向次数（redirected 信号每次跳转都会发）
        auto tick = std::make_shared<QElapsedTimer>();
        tick->start();
        auto redirectCnt = std::make_shared<int>(0);
        QObject::connect(reply, &QNetworkReply::redirected, reply, [redirectCnt](const QUrl &) {
            ++(*redirectCnt);
        });

        // 边收边自己攒一份：超时 abort 之后 reply->readAll() 未必还拿得到已经收到的字节，
        // 而「断点续传」（Range: bytes=N-）恰恰就靠这段半截图接下去。
        auto acc = std::make_shared<QByteArray>();
        QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply, acc]() {
            acc->append(reply->readAll());
        });

        // 总时长硬上限（老行为：一个计时器到底）
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        // idleMs > 0：再挂一个「没新数据」计时器，每来一批就重置。
        // 只慢不卡就不该被杀 —— 2~3MB 的图在 30KB/s 的线路上要 70 秒以上。
        if (idleMs > 0) {
            QTimer *idle = new QTimer(reply);
            idle->setSingleShot(true);
            QObject::connect(idle, &QTimer::timeout, reply, [reply]() { reply->abort(); });
            QObject::connect(reply, &QNetworkReply::downloadProgress, idle,
                             [idle, idleMs](qint64 got, qint64 total) {
                                 Q_UNUSED(total);
                                 if (got > 0) idle->start(idleMs);
                             });
            idle->start(idleMs);
        }

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply, acc, tick, redirectCnt]() {
            self->notifyFinished(url);
            acc->append(reply->readAll());
            RawReply r;
            r.body        = *acc;
            r.bytesReceived = r.body.size();
            r.contentLength = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
            if (r.contentLength <= 0) r.contentLength = -1;   // 没给 / chunked
            // 206 的 Content-Length 只是本段长度，整份长度要从 Content-Range 尾部拿：
            //   Content-Range: bytes 0-0/2205811   →  2205811
            const QByteArray cr = reply->rawHeader("Content-Range");
            if (!cr.isEmpty()) {
                const int slash = cr.lastIndexOf('/');
                if (slash > 0) {
                    const QByteArray tail = cr.mid(slash + 1).trimmed();
                    if (tail != "*") r.rangeTotal = tail.toLongLong();
                }
            }
            r.httpStatus  = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            r.error       = reply->error();
            r.errorString = reply->errorString();
            r.finalUrl    = reply->url().toString();
            // 网页抓取元信息：Content-Type / 压缩 / ETag / 重定向次数 / 耗时
            r.contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
            if (r.contentType.isEmpty())
                r.contentType = QString::fromLatin1(reply->rawHeader("Content-Type"));
            r.contentEncoding = QString::fromLatin1(reply->rawHeader("Content-Encoding"));
            r.etag           = QString::fromLatin1(reply->rawHeader("ETag"));
            r.lastModified   = QString::fromLatin1(reply->rawHeader("Last-Modified"));
            r.redirects      = *redirectCnt;
            if (r.redirects == 0 && !r.finalUrl.isEmpty() && r.finalUrl != url) r.redirects = 1;
            r.elapsedMs      = tick->elapsed();
            // Operation canceled 基本只有一种来源：我们自己 abort（超时 / 取消）——
            // 它不是「链接坏了」，而是「时间到了」。调用方要区别对待。
            r.aborted     = (r.error == QNetworkReply::OperationCanceledError);
            promise->set_value(r);
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future;
}

// 把「下载完成」回调交出去执行。分发规则与 dispatchCallback 完全一致（见上），
// 只是携带的是二进制 data + tooBig。必须在网络线程里调用。
void NetManager::dispatchDownloadCallback(CallbackThread where,
                                          const QByteArray &data, bool tooBig,
                                          QNetworkReply::NetworkError err,
                                          DownloadCallback cb)
{
    if (!cb)
        return;

    if (where == CallbackOnNetThread) {
        cb(data, tooBig, err);
        return;
    }

    QRunnable *task = QRunnable::create([cb, data, tooBig, err]() {
        cb(data, tooBig, err);
    });
    QThreadPool::globalInstance()->start(task);
}

// ── 异步下载（带体积上限）──
// 请求在池化 NAM 所在线程建立 / 收完，**不阻塞调用方**，回调按 where 分发。
//
// 为什么不再在调用方栈上 new 一个 QNAM + QEventLoop：
//   1. reply->deleteLater() 只有在线程的事件循环里跑到 DeferredDelete 才会真正删；
//      调用方 QEventLoop::exec() 一返回就没人转事件循环了 → 那个 QNAM/reply 上下文
//      及其内部线程、socket 就一直挂着，每次下载漏一份（这就是原先的泄漏点）。
//      这里 reply 挂在网络线程上，那条线程的 exec() 一直在跑，deleteLater 必定执行。
//   2. QNAM 从池里复用，不再每次下载都新建/销毁一整套连接池与内部线程。
//   3. 网络线程只负责收字节，落盘 / 转码等重活全在回调线程（线程池）里做。
void NetManager::downloadAsync(const QString &url, qint64 maxBytes, int timeoutMs,
                               DownloadCallback callback, CallbackThread where)
{
    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {                          // pickManager 未计入在途，无需 notifyFinished
        dispatchDownloadCallback(where, QByteArray(), false,
                                 QNetworkReply::UnknownNetworkError, callback);
        return;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        // 有些直链按 UA 拦（空 UA / 爬虫 UA 直接 403）。
        // 这里用全局默认 UA（浏览器风格），与所有 API 请求保持同一口径 ——
        // 原来那句 "Mozilla/5.0 (qiancao)" 一眼就是爬虫，反而更招拦。
        if (!s_userAgent.isEmpty())
            request.setRawHeader("User-Agent", s_userAgent.toUtf8());
        request.setRawHeader("Accept", "*/*");

        QNetworkReply *reply = mgr->get(request);
        auto bigFlag = std::make_shared<bool>(false);

        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        // 边收边判体积：任一时刻「已收」或「Content-Length」超过上限就立刻掐断，
        // 不让它把整个大文件读完（这才是「先检查大小，超限就不下载」的落点）。
        if (maxBytes > 0) {
            QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                             [reply, maxBytes, bigFlag](qint64 received, qint64 total) {
                                 if (*bigFlag)
                                     return;
                                 if (received > maxBytes || (total > 0 && total > maxBytes)) {
                                     *bigFlag = true;
                                     reply->abort();
                                 }
                             });
        }

        QObject::connect(reply, &QNetworkReply::finished,
                         [self, url, reply, bigFlag, callback, where]() {
            self->notifyFinished(url);
            const QByteArray body = reply->readAll();
            const QNetworkReply::NetworkError err = reply->error();
            const bool tooBig = *bigFlag;
            reply->deleteLater();
            // 超限 / 网络错误 / 超时（abort）→ 一律回空 data，由 tooBig 区分原因
            const bool netOk = (err == QNetworkReply::NoError);
            dispatchDownloadCallback(where, (tooBig || !netOk) ? QByteArray() : body,
                                     tooBig, err, callback);
        });
    }, Qt::QueuedConnection);
}

void NetManager::getAsync(const QString &url,const QHash<QString, QString> &headers, int timeoutMs,
                          Callback callbacks, CallbackThread where) {



    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        dispatchCallback(where, QString(), QNetworkReply::UnknownNetworkError, callbacks);
        return;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        applyHeaders(request, headers, /*allowContentType=*/false);   // GET 无 body，不发 Content-Type
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        QNetworkReply *reply = mgr->get(request);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, callbacks, where, reply]() {
            self->notifyFinished(url);
            QString response = QString::fromUtf8(reply->readAll());
            QNetworkReply::NetworkError err = reply->error();
            reply->deleteLater();
            dispatchCallback(where, response, err, callbacks);
        });
    }, Qt::QueuedConnection);


}

// 带状态码的 GET（实现与 getAsync 完全一致，只是 finished 里多取两个字段）。
// 取 attribute 必须在 deleteLater 之前、且仍在网络线程里，所以只能在这里做。
void NetManager::getAsyncEx(const QString &url,const QHash<QString, QString> &headers, int timeoutMs,
                            CallbackEx callback, CallbackThread where) {

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        NetReplyInfo info;
        info.error = QNetworkReply::UnknownNetworkError;
        info.errorString = QStringLiteral("连接池不可用");
        dispatchCallbackEx(where, info, callback);
        return;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        applyHeaders(request, headers, /*allowContentType=*/false);   // GET 无 body，不发 Content-Type
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        QNetworkReply *reply = mgr->get(request);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, callback, where, reply]() {
            self->notifyFinished(url);
            NetReplyInfo info;
            info.body        = QString::fromUtf8(reply->readAll());
            info.error       = reply->error();
            info.errorString = reply->errorString();
            info.httpStatus  = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            reply->deleteLater();
            dispatchCallbackEx(where, info, callback);
        });
    }, Qt::QueuedConnection);
}


std::future<QByteArray> NetManager::Patch (const QString &url, const QByteArray &jsonData,
                                      const QHash<QString, QString> &headers, int timeoutMs) {
    // 1. 使用 shared_ptr 管理 promise，保证跨线程安全
    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        promise->set_value(QByteArray());
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        applyHeaders(request, headers);              // PATCH 有 body，Content-Type 照发

        QNetworkReply *reply = mgr->sendCustomRequest(request, "PATCH", jsonData);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
            promise->set_value(reply->readAll());
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future; // 毫秒级返回
}
void NetManager::Delete2(const QString &url,const QByteArray &data,
                                        const QHash<QString, QString> &headers,int timeoutMs,
                                        Callback callbacks, CallbackThread where) {
    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        dispatchCallback(where, QString(), QNetworkReply::UnknownNetworkError, callbacks);
        return;
    }
    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        applyHeaders(request, headers);              // DELETE 可能带 body，Content-Type 照发
        QNetworkReply *reply = mgr->sendCustomRequest(request, "DELETE", data);
        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });
        QObject::connect(reply, &QNetworkReply::finished, [self, url, callbacks, where, reply]() {
            self->notifyFinished(url);
            QString response = QString::fromUtf8(reply->readAll());
            QNetworkReply::NetworkError err = reply->error();
            reply->deleteLater();
            dispatchCallback(where, response, err, callbacks);
        });
    }, Qt::QueuedConnection);
    return ;
}

void NetManager::putAsync(const QString& url, const QByteArray& data,
                          const QHash<QString, QString>& headers, int timeoutMs,
                          Callback callback, CallbackThread where)
{
    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        dispatchCallback(where, QString(), QNetworkReply::UnknownNetworkError, callback);
        return;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        const bool internalEp = buildCosPutRequest(url, headers, request);
        applyHeaders(request, headers, true, /*skipHost=*/true);   // 业务头 + UA/Accept 兜底

        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);

        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled && !internalEp);

        QNetworkReply* reply = mgr->put(request, data);
        QTimer* timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        // SSL 错误忽略（内网可能证书问题）
        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError>&) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, callback, where, reply]() {
            self->notifyFinished(url);
            QString response = QString::fromUtf8(reply->readAll());
            QNetworkReply::NetworkError err = reply->error();
            reply->deleteLater();
            dispatchCallback(where, response, err, callback);
        });
    }, Qt::QueuedConnection);
}

// 与 putAsync 同一套请求构造，只是 finished 里把 HTTP 状态码 / errorString 一起带回来。
// 用途：COS 上传失败时旧回调只有错误枚举，分不清「403 签名/权限」「400 参数/大小」「超时 abort」。
void NetManager::putAsyncEx(const QString& url, const QByteArray& data,
                            const QHash<QString, QString>& headers, int timeoutMs,
                            CallbackEx callback, CallbackThread where)
{
    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        NetReplyInfo info;
        info.error = QNetworkReply::UnknownNetworkError;
        info.errorString = QStringLiteral("连接池不可用");
        dispatchCallbackEx(where, info, callback);
        return;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        const bool internalEp = buildCosPutRequest(url, headers, request);
        applyHeaders(request, headers, true, /*skipHost=*/true);   // 业务头 + UA/Accept 兜底

        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled && !internalEp);

        QNetworkReply* reply = mgr->put(request, data);
        QTimer* timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        // SSL 错误忽略（内网可能证书问题）
        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError>&) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, callback, where, reply]() {
            self->notifyFinished(url);
            NetReplyInfo info;
            info.body        = QString::fromUtf8(reply->readAll());
            info.error       = reply->error();
            info.httpStatus  = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            info.errorString = reply->errorString();
            reply->deleteLater();
            dispatchCallbackEx(where, info, callback);
        });
    }, Qt::QueuedConnection);
}
// NetManager.cpp
std::future<QByteArray> NetManager::Delete(const QString &url,
                                        const QByteArray &data,
                                        const QHash<QString, QString> &headers,
                                        int timeoutMs) {
    auto promise = std::make_shared<std::promise<QByteArray>>();
    std::future<QByteArray> future = promise->get_future();

    NetManager *self = this;
    QNetworkAccessManager *mgr = pickManager(url);
    if (!mgr) {
        promise->set_value(QByteArray());
        return future;
    }

    QMetaObject::invokeMethod(mgr, [=]() {
        QNetworkRequest request;
        request.setUrl(QUrl(url));
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setAttribute(QNetworkRequest::Http2AllowedAttribute, s_http2Enabled);
        applyHeaders(request, headers);              // DELETE 可能带 body，Content-Type 照发

        // ★★★ 关键修改：使用 sendCustomRequest 发送 DELETE 请求体和数据 ★★★
        QNetworkReply *reply = mgr->sendCustomRequest(request, "DELETE", data);

        QTimer *timer = new QTimer(reply);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
        timer->start(timeoutMs);

        QObject::connect(reply, &QNetworkReply::sslErrors, reply, [reply](const QList<QSslError> &) {
            reply->ignoreSslErrors();
        });

        QObject::connect(reply, &QNetworkReply::finished, [self, url, promise, reply]() {
            self->notifyFinished(url);
            promise->set_value(reply->readAll());
            reply->deleteLater();
        });
    }, Qt::QueuedConnection);

    return future;
}


void NetManager::cleanup() {

    if (!m_netThread) return;

    // 1. 退出事件循环
    m_netThread->quit();

    // 2. 等待网络线程完全结束（最多等 3 秒，防止死锁）
    if (!m_netThread->wait(3000)) {
        qWarning() << "网络线程退出超时，强制终止";
        m_netThread->terminate();
        m_netThread->wait();
    }

    // 3. 回收所有 host 池及其 QNAM。
    // 这些 QNAM 的线程亲和性是 m_netThread（已停止），直接 delete 有风险，
    // 先把亲和性改回本线程再销毁。
    {
        QMutexLocker locker(&m_managerMutex);
        for (HostPool *p : std::as_const(m_pools)) {
            for (QNetworkAccessManager *mgr : std::as_const(p->nams)) {
                mgr->moveToThread(QThread::currentThread());
                delete mgr;
            }
            p->nams.clear();
            delete p;
        }
        m_pools.clear();
    }

    // 5. 安全清理线程对象本身
    m_netThread->deleteLater();
    m_netThread = nullptr;
}