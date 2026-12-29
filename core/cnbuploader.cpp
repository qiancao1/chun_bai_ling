#include <QObject>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QTimer>
#include <QUrlQuery>
#include <QFileInfo>
#include <QUrl>
#include <future>
#include <qmessageauthenticationcode.h>
#include "netmanager.h"   // 请替换为实际路径
#include "global.h"
#include "cnbuploader.h"  // ImgUploadCtx / ImgUploadResult / 渠道链入参出参
#include "qqbotclient.h"  // 渠道 3 要调 uploadRichMediaPoolAsync（友元）

// ============================================================================
// 图床渠道表（uploadimgCb 的 index 顺序，2026-11-29 调整）
//   0 COS     腾讯云对象存储
//   1 本地    upload()               —— 本机 HTTP 图床
//   2 远程    uploadImageByPathAsync —— 本机另一个图床服务（写死 127.0.0.1）
//   3 富媒体  doRichMediaUpload      —— 真正的 QQ 富媒体上传（uploadRichMediaPoolAsync）：
//                                       走 cos put 链接池复用，链接发完消息后回池；
//                                       需要调用方传 ImgUploadCtx（cli/targetType/openid）
//   4 CDN     uploadToMhimgAsync     —— 第三方图床（upload.api.cli.im，草料），最后兜底
// CNB 渠道已整体移除（含设置页 UI、g_cnb、定时清理、测试按钮）。
// ============================================================================

void uploadToMhimgAsync(const QByteArray &imageData,
                        const QString &originalFileName,
                        std::function<void(QString)> callback)
{
    // 静态计数器与禁用标志（线程安全，程序重启后自动重置）
    static std::atomic<int> errorCount(0);
    static std::atomic<bool> disabled(false);

    // 如果已被禁用，直接回调空字符串
    if (disabled.load()) {
        callback(QString());
        return;
    }

    if (imageData.isEmpty()) {
        callback(QString());
        return;
    }

    // 构造 multipart 数据（与原代码相同）
    QByteArray hash = QCryptographicHash::hash(imageData, QCryptographicHash::Md5);
    QString hashHex = hash.toHex();
    QString extension = ".jpg";
    if (!originalFileName.isEmpty()) {
        int dot = originalFileName.lastIndexOf('.');
        if (dot != -1) extension = originalFileName.mid(dot);
    }
    QString fileName = hashHex + extension;
    QString boundary = "----WebKitFormBoundary" +
                       QUuid::createUuid().toString(QUuid::WithoutBraces).left(16);

    QByteArray body;
    body.append("--" + boundary.toUtf8() + "\r\n");
    body.append("Content-Disposition: form-data; name=\"Filedata\"; filename=\"" + fileName.toUtf8() + "\"\r\n");
    body.append("Content-Type: image/jpeg\r\n\r\n");
    body.append(imageData);
    body.append("\r\n");
    body.append("--" + boundary.toUtf8() + "--\r\n");

    QString contentType = "multipart/form-data; boundary=" + boundary;
    QHash<QString,QString> headers;
    headers["User-Agent"]= "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36";
    headers["Accept"]= "*/*";
    headers["Origin"]= "https://cli.im";
    headers["Referer"]= "https://cli.im/deqr/";
    headers["Sec-Fetch-Site"]= "same-site";
    headers["Sec-Fetch-Mode"]= "cors";
    headers["Content-Type"]= contentType;

    // 发起异步 POST
    NetManager::instance()->postAsync(
        "https://upload.api.cli.im/upload.php?kid=cliim",
        body,
        headers,
        30000,
        [callback](const QString &responseBody, QNetworkReply::NetworkError error) {
            // 成功时，重置错误计数并返回 URL
            auto onSuccess = [&]() {
                errorCount.store(0);
            };
            // 失败时，增加错误计数，达到阈值则禁用
            auto onFailure = [&]() {
                int newCount = errorCount.fetch_add(1) + 1;
                if (newCount >= 16) {
                    disabled.store(true);
                }
                callback(QString());
            };

            if (error != QNetworkReply::NoError) {
                onFailure();
                return;
            }
            QJsonParseError parseErr;
            QJsonDocument doc = QJsonDocument::fromJson(responseBody.toUtf8(), &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                onFailure();
                return;
            }
            QJsonObject obj = doc.object();
            QString status = obj.value("status").toString();
            if (status != "1") {
                onFailure();
                return;
            }
            QJsonObject dataObj = obj.value("data").toObject();
            QString url = dataObj.value("path").toString();
            if (url.isEmpty()) {
                onFailure();
                return;
            }
            // 成功
            errorCount.store(0);
            callback(url);
        }
        );
}
void uploadImageByPathAsync(const QString &serverUrl,
                            const QString &localPath,
                            int timeoutMs,
                            std::function<void(QString)> callback)
{
    QFileInfo fi(localPath);
    if (!fi.exists() || !fi.isFile() || !fi.isReadable()) {
        callback(QString());
        return;
    }

    QString url = serverUrl + "/upload_by_path";
    QByteArray data = QString(R"({"path":"%1"})").arg(localPath).toUtf8();

    NetManager::instance()->postAsync(
        url,
        data,
        QHash<QString, QString>(),
        timeoutMs,
        [callback](const QString &responseBody, QNetworkReply::NetworkError error) {
            if (error != QNetworkReply::NoError) {
                callback(QString());
                return;
            }
            QJsonParseError parseErr;
            QJsonDocument doc = QJsonDocument::fromJson(responseBody.toUtf8(), &parseErr);
            if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
                callback(QString());
                return;
            }
            QString urlResult = doc.object().value("url").toString();
            callback(urlResult);
        }
        );
}




static QString hmacSha1Hex(const QString &key, const QString &data)
{
    QMessageAuthenticationCode code(QCryptographicHash::Sha1, key.toUtf8());
    code.addData(data.toUtf8());
    QByteArray result = code.result();
    return QString(result.toHex().toLower());
}


QString generateAuthorization(const QString &secretId,
                              const QString &secretKey,
                              const QString &method,
                              const QString &uri,          // 必须以 "/" 开头
                              const QString &host,         // 例如 "bucket.cos.ap-guangzhou.myqcloud.com"
                              const QDateTime &now = QDateTime::currentDateTimeUtc())
{
    // 1. 时间窗口
    qint64 start = now.toSecsSinceEpoch();
    qint64 end = start + 3600;  // 1 小时有效期
    QString keyTime = QString::number(start) + ";" + QString::number(end);
    QMap<QString, QString> headers;
    headers.insert("host", host.toLower());  // key 小写，value 原样
    QStringList headerKeys = headers.keys();  // 已排序
    QString headerList = headerKeys.join(";");
    QStringList headerValuePairs;
    for (const QString &key : headerKeys) {
        headerValuePairs << key + "=" + headers.value(key);
    }
    QString headerValueList = headerValuePairs.join("&");
    QString paramList = "";
    QString paramValueList = "";
    QString httpMethod = method.toLower();
    QString formatStr = httpMethod + "\n" + uri + "\n" + paramValueList + "\n" + headerValueList + "\n";
    QByteArray sha1Format = QCryptographicHash::hash(formatStr.toUtf8(), QCryptographicHash::Sha1).toHex();
    QString stringToSign = "sha1\n" + keyTime + "\n" + QString(sha1Format) + "\n";
    QString signKey = hmacSha1Hex(secretKey, keyTime);
    QString signature = hmacSha1Hex(signKey, stringToSign);

    // 9. 拼接最终 Authorization
    QString auth = "q-sign-algorithm=sha1"
                   "&q-ak=" + secretId +
                   "&q-sign-time=" + keyTime +
                   "&q-key-time=" + keyTime +
                   "&q-header-list=" + headerList +
                   "&q-url-param-list=" + paramList +
                   "&q-signature=" + signature;

    return auth;
}



// 辅助函数：SHA1 返回十六进制小写字符串
static QString sha1Hex(const QString &data)
{
    return QString(QCryptographicHash::hash(data.toUtf8(), QCryptographicHash::Sha1).toHex());
}


QString generatePresignedUrl(const QString &objectKey,int expireSeconds = 60)
{

    // 2. 路径：必须以 "/" 开头
    QString path = "/" + objectKey;

    // 3. 计算时间戳（Unix 秒）
    qint64 now = QDateTime::currentSecsSinceEpoch();
    qint64 end = now + expireSeconds;
    QString keyTime = QString::number(now) + ";" + QString::number(end);

    // 4. 构造 HttpString（GET 请求，无参数，无头部）
    //    格式：method + "\n" + path + "\n" + params + "\n" + headers + "\n"
    //    参数和头部均为空，所以是 "\n\n" 夹在中间
    QString httpString = "get\n" + path + "\n\n\n";

    // 5. 计算 StringToSign
    QString sha1Http = sha1Hex(httpString);
    QString stringToSign = "sha1\n" + keyTime + "\n" + sha1Http + "\n";

    // 6. 计算 SignKey
    QString signKey = hmacSha1Hex(g_cos.secretKey, keyTime);

    // 7. 计算 Signature
    QString signature = hmacSha1Hex(signKey, stringToSign);

    // 8. 拼接 URL 参数（查询字符串）
    //    注意：q-header-list 和 q-url-param-list 为空字符串
    QString query = QString(
                        "q-sign-algorithm=sha1"
                        "&q-ak=%1"
                        "&q-sign-time=%2"
                        "&q-key-time=%3"
                        "&q-header-list="
                        "&q-url-param-list="
                        "&q-signature=%4"
                        ).arg(g_cos.secretId, keyTime, keyTime, signature);

    // 9. 编码 objectKey（保留斜杠和普通字符）
    QString encodedKey = QUrl::toPercentEncoding(objectKey, "/");

    // 10. 拼接最终 URL
    QString url = g_cos.baseUrl + "/" + encodedKey + "?" + query;

    return url;
}
std::atomic<int> g_counter{0};
const int MAX_FILES = 2000; //2000张 1张1m 也就2G cos一般 10g

QString generateObjectKey() {
    int idx = g_counter.fetch_add(1) % MAX_FILES;
    return QString("temp/%1.jpg").arg(idx); // 文件名循环覆盖
}
QString uploadFileSync_cos(const QString &localPath)
{
    // 1. 读取文件数据
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    QByteArray data = file.readAll();
    file.close();
    if (data.isEmpty())
        return QString();

    QString objectKey = generateObjectKey();
    QString encodedKey = QUrl::toPercentEncoding(objectKey);
    QString url = g_cos.baseUrl + "/" + encodedKey;

    // 3. 准备请求头
    QHash<QString, QString> headers;
    headers.insert("Content-Type", "image/png"); // 替换原来的 "application/octet-stream"

    QString path = "/" + objectKey;  // 注意：使用原始 objectKey，未编码，但签名规范要求原始字符串
    QString auth = generateAuthorization(g_cos.secretId, g_cos.secretKey, "PUT", path, g_cos.host);
    headers.insert("Authorization", auth);

    // 4. 公网 / 内网都走同一个 put —— 内网改写由 buildCosPutRequest 统一处理（put 和 putAsync 都调它），
    //    所以不用再按 g_neiw 分叉。旧的内网分支是 putAsync + [&] 引用捕获：函数早就返回了，
    //    回调还在别的线程跑，抓的是已销毁的栈变量；而且它不等结果就把 URL 返回，测试拿到的是空对象链接。
    //
    //    ⚠ 必须 try/catch：NetManager::put 在 HTTP 失败 / 超时 / 被 abort 时是
    //      promise->set_exception(...)，get() 会抛 std::runtime_error。
    //      设置页「测试接口」是在 GUI 线程直接调本函数的，异常不接住 = std::terminate，
    //      表现就是点一下整个进程直接没了（这就是「COS 测试上传会崩」的原因）。
    bool ok = false;
    try {
        std::future<QByteArray> f = NetManager::instance()->put(url, data, headers, 30000);
        f.get();
        ok = true;
    } catch (const std::exception &e) {
        qWarning() << "COS 上传失败:" << localPath << e.what();
        // 只有设置页「测试接口」调本函数（GUI 线程），写事件日志是安全的
        AppendEventLog(QString("COS 上传失败: %1 | %2").arg(localPath, QString::fromUtf8(e.what())));
    } catch (...) {
        qWarning() << "COS 上传失败(未知异常):" << localPath;
        AppendEventLog(QString("COS 上传失败(未知异常): %1").arg(localPath));
    }

    if (!ok) {
        if (++g_cos.errcs >= 16)
            g_cos.e = false;
        return QString();
    }
    g_cos.errcs = 0;
    return generatePresignedUrl(objectKey);
}
void doCosUploadAsync(const QByteArray &data, std::function<void(QString)> callback)
{
    if (!g_cos.e || g_cos.errcs >= 16) {
        callback(QString());
        return;
    }

    QString objectKey = generateObjectKey();
    QString encodedKey = QUrl::toPercentEncoding(objectKey);
    QString url = g_cos.baseUrl + "/" + encodedKey;

    QString path = "/" + objectKey;
    QString auth = generateAuthorization(g_cos.secretId, g_cos.secretKey, "PUT", path, g_cos.host);

    QHash<QString, QString> headers;
    headers.insert("Content-Type", "image/png");
    headers.insert("Authorization", auth);

    NetManager::instance()->putAsync(
        url,
        data,
        headers,
        30000,
        [callback, objectKey](const QString &response, QNetworkReply::NetworkError error) {
            if (error == QNetworkReply::NoError) {
                g_cos.errcs = 0;
                QString presignedUrl = generatePresignedUrl(objectKey);
                callback(presignedUrl);
            } else {
                g_cos.errcs++;
                if (g_cos.errcs >= 16) {
                    g_cos.e = false;
                }
                callback(QString());
            }
        }
        );
}




// 富媒体（渠道 3）—— 真正的 uploadRichMediaPool(Async)，走 cos put 链接池复用
// ----------------------------------------------------------------------------
// 以前这里是空的，注释写的是「签名拿不到 targetType / openid，做不了真正的上传」。
// 现在上下文（ImgUploadCtx：cli + targetType + openid）由调用方一路传下来，
// 这一段就是 processImageTags / processImageTagsAsync 里原来那句「先试富媒体」，
// 搬进渠道链里统一做 —— 池子、复用捷径（put 覆盖即完成）、占位注册全都不变。
//
// ⚠ 出参 parked：uploadRichMediaPool(Async) park 的 put 链接。
//   必须交给调用方转存到**发送线程**，消息真发出去之后再回池（见 cospool.h 的时序）；
//   留在这里就永远粘在 NetManager 线程的 thread_local 上，既回不了池、也没法复用。
// ⚠ 阻塞还是异步由 ImgUploadCtx::blocking 决定：同步发送链用阻塞版（调用方本来就在等），
//   异步发送链用异步版（不能占死 NetManager 线程池的 worker）。
// ⚠ 本函数是 QQBotClient 的友元（uploadRichMediaPool(Async) 是私有成员），故不能加 static。
void doRichMediaUpload(const QByteArray &fileData, const ImgUploadCtx &up,
                       ImgUploadDone onDone)
{
    ImgUploadResult r;
    // ⚠ targetType = **消息来源类型**（判定见 core/api.cpp 的 get_url）：
    //     0 群聊 / 1 频道 / 2 私聊 / 3 频道私聊。
    //   0 是完全合法的常态值，**不能**拿它当「没有上下文」—— 旧代码写的 `up.targetType == 0`
    //   等于把群聊的图整条富媒体渠道剔掉（群聊发图会静默降级）。只有越界才算非法。
    if (!up.cli || up.openid.isEmpty() || fileData.isEmpty()
        || up.targetType < 0 || up.targetType > 3) {
        onDone(r);          // 没有上下文（外部直接调 uploadimg）/ 没数据 → 这一档直接跳过
        return;
    }

    // ① 阻塞链（processImageTags 同步版 / uploadimg 的 future）：调用方本来就在等，
    //    用阻塞版更稳 —— 它每条路径都会 return；异步版在「客户端中途销毁」时
    //    会直接 return 而不回调，把等 future 的调用方**永久卡住**。
    if (up.blocking) {
        qint64 expire = 0;
        QString md5, outurl;
        bool ok = false;
        up.cli->uploadRichMediaPool(up.targetType, up.openid, 1, fileData, QString(),   // filename 空 → 走图片池子复用
                                    expire, md5, ok, outurl, /*usePool=*/true);
        // 阻塞版 park 在**当前线程**（就是调用方线程），收出来随结果交回去 ——
        // 调用方再 parkCosPutEntry 落回自己的 thread_local，等消息发完统一回池
        r.parked = takeCosPutPending();
        if (ok && !outurl.isEmpty())
            r.url = outurl + QStringLiteral("&response-content-type=image%2Fpng");
        onDone(r);
        return;
    }

    // ② 异步链（processImageTagsAsync）：全程零阻塞
    up.cli->uploadRichMediaPoolAsync(up.targetType, up.openid, 1, fileData, QString(),   // filename 空 → 走图片池子复用
                                     /*usePool=*/true,
        [onDone](const QString &, qint64, const QString &, bool ok, const QString &outurl) {
            ImgUploadResult r;
            r.parked = takeCosPutPending();     // 成败都收：条目留在本线程就等于丢了
            if (ok && !outurl.isEmpty())
                r.url = outurl + QStringLiteral("&response-content-type=image%2Fpng");
            onDone(r);
        });
}

// uploadimg 的纯回调版：渠道链 COS→本地→远程(127.0.0.1)→富媒体→CDN，不占任何线程等待，
// 完成时调用 onDone（结果 URL 或空串）。onDone 可能在 NetManager 线程池线程触发，
// 个别同步失败路径（如渠道被禁用直接 callback）在发起线程触发。
//
// ⚠ 递归写成「自由函数 + shared_ptr 状态」，**不用自引用的 std::function**
//   （`*f = [.., f](){}` 会形成引用环，每张图泄漏一份 fileData，几百 KB 起）。
namespace {

struct ImgChain {
    QByteArray fileData;
    QString    filePath;
    ImgUploadCtx up;
    ImgUploadDone onDone;
    QList<CosPutPoolEntry> parked;    // 渠道 3 在别的线程 park 的链接，随结果一起交出去
    int  index = 0;
    bool delivered = false;           // 防重复收尾（渠道回调理论上只回一次，多一层保险）
};
using ImgChainPtr = std::shared_ptr<ImgChain>;

void imgChainStep(const ImgChainPtr &c);   // 前向：下面几个互相调用

// 唯一出口：url + 已收拢的池条目交给调用方（池条目只交一次）
void imgChainFinish(const ImgChainPtr &c, const QString &url)
{
    if (c->delivered) return;
    c->delivered = true;

    ImgUploadResult r;
    r.url = url;
    r.parked = c->parked;
    c->parked.clear();
    if (c->onDone) c->onDone(r);
}

// 客户端已经摘表销毁（账号被删 / 重启）→ 整条链作废：上传出去也没人发，纯浪费配额，
// 也避免继续拿一个可能已经析构的 cli 指针。只比指针，不解引用。
bool imgChainAlive(const ImgChainPtr &c)
{
    if (!c->up.cli) return true;                                  // 无上下文 = 不涉及客户端
    return m_botClients.value(c->up.appid) == c->up.cli;
}

// 交给下一档渠道
void imgChainNext(const ImgChainPtr &c)
{
    ++c->index;
    imgChainStep(c);
}

void imgChainStep(const ImgChainPtr &c)
{
    if (c->index >= 5 || !imgChainAlive(c)) {
        imgChainFinish(c, QString());
        return;
    }

    auto stepDone = [c](const QString &result) {
        if (!result.isEmpty()) imgChainFinish(c, result);
        else                   imgChainNext(c);
    };

    switch (c->index) {
    case 0: // COS（腾讯云对象存储）—— 未启用（!g_cos.e）或连续失败 16 次后立刻回调空串跳过
        doCosUploadAsync(c->fileData, stepDone);
        break;
    case 1: // 本地图床 —— 只是拼一个指向本机 HTTP 图床的 URL（由平台来拉），不做网络 IO。
        // 未启用（!e_img / g_server 未起 / g_ip 空）时 upload() 直接返回空串，零耗时跳过。
        // 内嵌 b64 图（路径不是真实文件、但 fileData 就是解码后的图片字节）：不能拿 b64 串当
        // 文件路径拼 URL（那会拼出几 MB 的坏链接）→ 走字节版 upload(data)，由本地图床自己存
        // 进 uploads/ 对外提供（未启用同样立刻返回空）。
        if (!QFileInfo::exists(c->filePath) && !c->fileData.isEmpty())
            stepDone(upload(c->fileData));
        else
            stepDone(upload(c->filePath));
        break;
    case 2: // 远程服务器（本机另一个图床服务，127.0.0.1）
        if (!setA || !setA->远程服务器 || !QFileInfo::exists(c->filePath)) {
            stepDone(QString());
            break;
        }
        uploadImageByPathAsync("http://127.0.0.1:" + setA->远程端口 + "/", c->filePath, 30000, stepDone);
        break;
    case 3: // 富媒体（QQ 富媒体，走 put 链接池）—— 前三条外部图床都失败才轮到它
        doRichMediaUpload(c->fileData, c->up, [c](const ImgUploadResult &r) {
            c->parked.append(r.parked);            // 先收池条目，成功失败都收
            if (!r.url.isEmpty()) imgChainFinish(c, r.url);
            else                  imgChainNext(c);
        });
        break;
    case 4: // CDN（第三方图床）
        uploadToMhimgAsync(c->fileData, c->filePath, stepDone);
        break;
    default:
        stepDone(QString());
    }
}

} // namespace

void uploadimgCb(const QString &filePath, const ImgUploadCtx &up, ImgUploadDone onDone)
{
    // 文件内容：调用方读过了就直接用（热路径每张图只读一次盘），没读过才自己读
    QByteArray fileData = up.data;
    if (fileData.isEmpty()) {
        QFile file(filePath);
        if (!file.open(QIODevice::ReadOnly)) {
            onDone(ImgUploadResult());
            return;
        }
        fileData = file.readAll();
        file.close();
    }

    auto c = std::make_shared<ImgChain>();
    c->fileData = std::move(fileData);
    c->filePath = filePath;
    c->up = up;
    c->onDone = onDone;

    imgChainStep(c);
}

std::future<ImgUploadResult> uploadimg(const QString &filePath, const ImgUploadCtx &up)
{
    auto promise = std::make_shared<std::promise<ImgUploadResult>>();
    std::future<ImgUploadResult> future = promise->get_future();

    uploadimgCb(filePath, up, [promise](const ImgUploadResult &r) {
        promise->set_value(r);
    });
    return future;
}

