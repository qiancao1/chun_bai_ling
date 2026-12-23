#pragma once
#include <future>
#include <QNetworkAccessManager>
#include <qhash.h>
#include <qlist.h>
#include <qmutex.h>
#include <qnetworkreply.h>
#include <qnetworkrequest.h>
#include <qobject.h>
#include <qthread.h>
using Callback = std::function<void(const QString&, QNetworkReply::NetworkError)>;

// 一次网络请求的完整结果（getAsyncEx 专用）。
//
// 为什么要这个结构：原来的 Callback 只给「响应体 + 网络错误」，HTTP 状态码和
// errorString 全被丢掉了。腾讯网关在 401/429/5xx 时经常返回**空 body**，
// 调用方拿到空串就只能猜（历史上就出过「所有失败都报成 illegal value」的事）。
// 这里把状态码和错误文本一起带出来，调用方才能区分「网络不通 / 鉴权被拒 / 服务端抽风」。
struct NetReplyInfo {
    QString body;                                            // 响应体（UTF-8）
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
    int httpStatus = 0;                                      // 0 = 根本没收到 HTTP 响应
    QString errorString;                                     // Qt 的网络错误描述
};
using CallbackEx = std::function<void(const NetReplyInfo&)>;

// 一次 GET 的完整结果，**二进制安全**（NetReplyInfo 的 body 是 QString，下载图片会被
// UTF-8 解码毁掉，所以另立一个）。
//
// 为什么需要：get() 只回 QByteArray，失败时全是空 —— 分不清「403 防盗链」「DNS 没解析」
// 「超时 abort」「302 到 http 被策略拦」。draw_image 下载生成图时就卡在这里，只能报
// 「没拿到内容」，根本没法排查。
struct RawReply {
    QByteArray body;
    int httpStatus = 0;                                  // 0 = 根本没收到 HTTP 响应
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
    QString errorString;                                 // Qt 的网络错误描述
    QString finalUrl;                                    // 跟完重定向后的地址（和请求的不一样就是被转过）
    bool timedOut = false;                               // 调用方自己加的等待超时（不是协议层的）
    // 下载诊断：只收了一半就说「下载失败」最误导。2~3MB 的图在慢线路上本来就要一分钟以上，
    // 以前一到 60 秒就被自己 abort，报出来是「HTTP 200，Operation canceled」，看着像防盗链。
    qint64 bytesReceived = 0;                            // 实际收到多少（被 abort 也照样有）
    qint64 contentLength = -1;                           // 服务器给的总长度，-1 = 没给
    qint64 rangeTotal    = -1;                           // 206 时从 Content-Range 尾部读出的**整份**长度
    bool   aborted       = false;                        // 是我们自己 abort 的（超时/取消），不是链接坏
    // 网页抓取要看的元信息（抓取类工具首行摘要用：状态/类型/压缩/重定向/耗时）
    QString contentType;                                 // Content-Type 响应头（原样，含 charset）
    QString contentEncoding;                             // Content-Encoding（gzip/br 等；body 已被 QNAM 解开）
    QString etag;                                        // ETag（条件请求 / 缓存差异）
    QString lastModified;                                // Last-Modified
    int     redirects    = 0;                            // 重定向次数
    qint64  elapsedMs    = 0;                            // 从发请求到收完的耗时
};


class NetManager : public QObject {
    Q_OBJECT
public:
    // 单例：整个进程只有一条网络线程、一套 QNAM 连接池。
    //
    // 原来这里按 CPU 核数创建 16 个实例（16 条线程 × 50 个 QNAM = 800 个 QNAM），
    // 问题有三：① 连接池彼此独立，同一 host 的请求被撒到 16 个池里，keep-alive 复用被稀释；
    // ② 800 个 QNAM 大部分空转，内存/句柄纯浪费；③ 首次调用没有锁保护，多线程
    //    同时进来会重复创建整套实例。
    //
    // 异步 QNAM 本身是事件循环驱动的，1 条线程就能撑起上千并发 ——
    // 并发能力来自 QNAM 数量（每个 QNAM 对同一 host 有 6 条连接），跟线程数无关。
    static NetManager* instance() {
        static NetManager *s_inst = nullptr;
        static QMutex    s_initMutex;
        if (!s_inst) {
            QMutexLocker locker(&s_initMutex);
            if (!s_inst)
                s_inst = new NetManager(0);
        }
        return s_inst;
    }


    // ── 回调执行线程 ──
    // 这些 *Async / Delete2 的回调**不在网络线程执行**，而是丢进「线程池」。
    //
    // 为什么不用"投回调用方线程"：调用方通常是 QThreadPool 的 QRunnable worker，
    // 它们跑完 run() 就被回收、**没有事件循环**，投过去要么没人执行、要么上下文已销毁。
    //
    // 也不投主线程：GUI 线程被回调的重活拖住会卡界面。
    //
    // 所以用 Qt 的全局线程池（QThreadPool::globalInstance()）：
    //   - worker 本身没有事件循环，所以**不能 invokeMethod 投递**，
    //     只能把回调体包成 QRunnable 丢进去执行（见 .cpp 的 dispatchCallback）。
    //   - 复用现成 worker，不额外起线程、不额外上下文切换。
    //   - 前提：回调是轻量的（收完响应就转手），不能在里面阻塞等网络，
    //     否则会占死 worker。
    enum CallbackThread {
        CallbackOnPoolThread  = 0,   // 丢线程池（默认）
        CallbackOnNetThread   = 1    // 就在网络线程跑（回调极轻量时才用）
    };

    // 全局默认（仅作默认值读写口，各方法都带 where 参数）
    static CallbackThread s_cbThread;
    static void setDefaultCallbackThread(CallbackThread t) { s_cbThread = t; }
    static CallbackThread defaultCallbackThread() { return s_cbThread; }

    // ── 请求头兜底 / 协议开关（见 .cpp 的 applyHeaders 说明）──
    //
    // 默认 UA：Qt 5.15 **不会**自动补 User-Agent，抓包看到的是"裸请求"（空 UA），
    // 这是各类 WAF 最常见的拦截规则之一。默认值与 qqbotclient 里 WS 握手那套
    // "完整头"口径保持一致（同为 Windows 浏览器风格），避免同进程两条路指纹对不上。
    static void setDefaultUserAgent(const QString &ua) { s_userAgent = ua; }
    static QString defaultUserAgent() { return s_userAgent; }

    // HTTP/2 总开关。某些 WAF 规则只按 HTTP/1.1 写，看到 h2 直接 RST；
    // 排查时可一键把它关掉让全部请求退回 1.1（COS 内网改写那条仍单独强制 1.1）。
    static void setHttp2Enabled(bool on) { s_http2Enabled = on; }
    static bool http2Enabled() { return s_http2Enabled; }

    // 注意这里返回的是标准库的 std::future
    std::future<QByteArray> post(const QString &url, const QByteArray &jsonData,
                              const QHash<QString, QString> &headers, int timeoutMs);
    // 同 post()，但把响应体 / Qt 错误 / HTTP 状态码一起带回来（同步发送失败时日志要写原因）。
    // 不改 post() 的返回类型，避免影响二进制/页面的调用方。
    std::future<RawReply> postRaw(const QString &url, const QByteArray &data,
                                  const QHash<QString, QString> &headers, int timeoutMs);
    std::future<QByteArray> get(const QString &url,const QHash<QString, QString> &headers=QHash<QString, QString>(), int timeoutMs=30000) ;
    // 同 get()，但把状态码 / Qt 错误 / 最终 URL 一起带回来（下载图片、文件时用，排查靠它）
    //
    // idleMs > 0：改成「卡住才算超时」—— 每收到新数据就把计时器重置，慢但不卡的传输不会被打断
    //            （大图/慢线路必需），timeoutMs 此时退化成「单次总时长硬上限」。
    // disableHttp2：强制走 HTTP/1.1。Qt 5.15 的 HTTP/2 在部分 CDN 上会莫名
    //            报 Operation canceled（200 + 零字节），换协议就正常。
    std::future<RawReply> getRaw(const QString &url,
                                 const QHash<QString, QString> &headers = QHash<QString, QString>(),
                                 int timeoutMs = 30000,
                                 int idleMs = 0,
                                 bool disableHttp2 = false);

    // ── 异步下载（带体积上限），复用连接池 ──
    // 与 get()/getAsync() 的差别：
    //   ① 边收边判体积 —— Content-Length 或已收字节一旦超过 maxBytes 立刻 abort
    //      （maxBytes <= 0 表示不限），用于「文件太大就别下了」这类场景；
    //   ② 回调额外带 tooBig，让调用方区分「超限」与「网络失败」（两者都返回空 data）。
    // 回调线程由 where 决定，默认丢线程池（与 postAsync/getAsync 一致），
    // **不阻塞调用方线程**。
    using DownloadCallback = std::function<void(const QByteArray &data, bool tooBig,
                                                QNetworkReply::NetworkError err)>;
    void downloadAsync(const QString &url, qint64 maxBytes, int timeoutMs,
                       DownloadCallback callback,
                       CallbackThread where = CallbackOnPoolThread);
    std::future<QByteArray> Patch (const QString &url, const QByteArray &jsonData,
                               const QHash<QString, QString> &headers, int timeoutMs);
    // cosRewrite=false：不走 buildCosPutRequest 的 COS 内网域名改写，URL/Host 原样直连。
    // 给「域名/签名固定、不能按 g_neiw 换区域」的第三方 COS 上传用（如 KG 图床桶固定 Shanghai）。
    std::future<QByteArray> put(const QString &url, const QByteArray &jsonData,
                                         const QHash<QString, QString> &headers, int timeoutMs,
                                         bool cosRewrite = true);
    void putAsync(const QString& url, const QByteArray& data,
                              const QHash<QString, QString>& headers, int timeoutMs,
                              Callback callback,
                              CallbackThread where = CallbackOnPoolThread);
    // 同 putAsync，但回调带 HTTP 状态码 / errorString（见 NetReplyInfo）。
    // 给「PUT 到 COS 失败要能说清原因」的调用方用（403 签名/权限、400 参数、超时 abort 以前全是同一个错误枚举）。
    void putAsyncEx(const QString& url, const QByteArray& data,
                    const QHash<QString, QString>& headers, int timeoutMs,
                    CallbackEx callback,
                    CallbackThread where = CallbackOnPoolThread);
    std::future<QByteArray> Delete(const QString &url,
                                const QByteArray &data,
                                const QHash<QString, QString> &headers = {},
                                int timeoutMs = 30000);
    void Delete2(const QString &url, const QByteArray &data,
                 const QHash<QString, QString> &headers, int timeoutMs=30000,
                 Callback callbacks=Callback(),
                 CallbackThread where = CallbackOnPoolThread);



    // 异步 POST，回调默认丢线程池（见 CallbackThread 说明）
    void postAsync(const QString& url, const QByteArray& data,
                   const QHash<QString, QString>& headers, int timeoutMs,
                   Callback callback=Callback(),
                   CallbackThread where = CallbackOnPoolThread);
    void getAsync(const QString &url, const QHash<QString, QString> &headers, int timeoutMs,
                  Callback callbacks=Callback(),
                  CallbackThread where = CallbackOnPoolThread);

    // 同 getAsync，但回调额外带上 HTTP 状态码 / errorString（见 NetReplyInfo）。
    // 只给「必须知道成败原因」的调用方用（如 QQ 的 /gateway 拉取），
    // 普通业务仍用 getAsync，别为了多一个字段把热路径全改一遍。
    void getAsyncEx(const QString &url, const QHash<QString, QString> &headers, int timeoutMs,
                    CallbackEx callback,
                    CallbackThread where = CallbackOnPoolThread);

    // 关掉某个 host 池里所有连接（空闲连接全断，活动请求不受影响）。
    //
    // 用于「连不上对端、重启程序就好」的场景：QNAM 里那条 keep-alive / h2 连接
    // 在对端异常断开后可能已经废了，之后每个请求都复用它，于是永远失败 ——
    // 只有重启（=丢掉整个 QNAM）才能恢复。这里给一个不用重启的复位口。
    void clearConnectionCache(const QString &url);

    // 更彻底：把这个 host 的整套 QNAM 全部丢掉重建（等价于"重启程序"那一步）。
    // 只在没有在途请求时生效，否则原样保留、下次再试。
    void resetHostPool(const QString &url);

private:
    NetManager(int index) : m_index(index) { init(); }
    ~NetManager() { cleanup(); }
    void init();
    void cleanup();

    // 按 host 取一个 QNetworkAccessManager，并在其池内轮询。
    // 池内 NAM 数量随该 host 的实时在途数自适应：流量小就只用一个（复用最好），
    // 流量大再逐步加（一个 NAM 对同一 host 只有 6 条连接，是 Qt 的硬限制）。
    QNetworkAccessManager *pickManager(const QString &url, int needConcurrency = 1);

    // 请求完成时调用，让池知道该 host 的在途数降了，必要时缩容
    void notifyFinished(const QString &url);

    // 把回调交出去执行。必须在「网络线程」中调用。
    //
    //   CallbackOnPoolThread → 包成 QRunnable 丢进全局线程池（默认）
    //   CallbackOnNetThread  → 直接在当前线程原地执行
    static void dispatchCallback(CallbackThread where,
                                 const QString &response,
                                 QNetworkReply::NetworkError err,
                                 Callback cb);

    // 同 dispatchCallback，携带完整的 NetReplyInfo
    static void dispatchCallbackEx(CallbackThread where,
                                   const NetReplyInfo &info,
                                   CallbackEx cb);

    // 同 dispatchCallback，只是携带的是二进制 data + tooBig（下载专用）
    static void dispatchDownloadCallback(CallbackThread where,
                                         const QByteArray &data, bool tooBig,
                                         QNetworkReply::NetworkError err,
                                         DownloadCallback cb);

    // 统一注入请求头（所有 post/get/put/delete 都走这里，替代原来九处
    // 逐字重复的 `for (headers) setRawHeader(...)`）。干四件事：
    //   ① 补 User-Agent（调用方没给时）—— 空 UA 会被 WAF 拦；
    //   ② 补 Accept: */* —— Cloudflare 之类把"缺 Accept"当异常评分项；
    //   ③ 丢弃含 CR/LF 或非 ASCII 的头（HTTP/1.1 头只允许 ASCII，
    //      中文原样塞进去会被判非法请求，COS 还会签名不匹配）；
    //   ④ allowContentType=false 时跳过 Content-Type（GET/DELETE 没 body，
    //      带它属于非标准用法，严格网关会 400）。
    //   ⑤ skipHost=true 时跳过 Host（COS 内网改写要保留自己手写的 Host，
    //      由 buildCosPutRequest 负责，不能被业务头的 Host 顶掉）。
    static void applyHeaders(QNetworkRequest &request,
                             const QHash<QString, QString> &headers,
                             bool allowContentType = true,
                             bool skipHost = false);

    static QString s_userAgent;
    static bool    s_http2Enabled;

    int m_index;
    QThread *m_netThread = nullptr;

    // ---- 惰性连接池（按 host 建组）----
    // 不预建 NAM，用到哪个 host 才建哪个 host 的池。
    struct HostPool {
        QList<QNetworkAccessManager*> nams;
        int rr = 0;            // 池内轮询下标
        int inflight = 0;      // 该 host 当前在途请求数
        int idleTicks = 0;     // 连续空转轮次数，用于缩容
    };

    // 池内 NAM 数量上下限。kConnPerNam=6 是 Qt「单 NAM 对单 host」的连接上限。
    enum { kNamMin = 1, kNamMax = 256, kConnPerNam = 6 };

    HostPool *poolFor(const QString &host);   // 取池，无则建（调用方须持有 m_managerMutex）

    QHash<QString, HostPool*> m_pools;        // host -> 池
    QMutex m_managerMutex;                    // 保护 m_pools
};