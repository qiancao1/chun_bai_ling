#ifndef CNBUPLOADER_H
#define CNBUPLOADER_H

#include <QString>
#include <QByteArray>
#include <QList>
#include <functional>
#include <future>
#include "cospool.h"

class QQBotClient;

// ============================================================================
// 图片上传渠道链（uploadimgCb）—— 0 COS → 1 本地 → 2 远程(127.0.0.1) → 3 富媒体 → 4 CDN
// ----------------------------------------------------------------------------
// 渠道开关语义（未启用 = 立即回空串、零耗时跳到下一档）：
//   0 COS     → g_cos.e（设置页启用）+ 连续失败 < 16 次
//   1 本地    → e_img 开 + g_server 已起 + g_ip 非空（只拼 URL，不写盘不发请求）
//   2 远程    → setA->远程服务器（127.0.0.1 上的另一个图床服务）
//   3 富媒体  → 有 ImgUploadCtx（cli / targetType / openid 齐全）
//   4 CDN     → 草料，最后兜底，连续失败 16 次后自动禁用
// 所以「启用了哪个就用哪个」；全都没启用才真正一路落到草料。
//
// 渠道 3 是 QQ 富媒体（uploadRichMediaPoolAsync，走 put 链接池复用）——
// 它必须知道「发到哪个会话」，所以调用方要把上下文一起传进来；
// 没有上下文（cli 空 / openid 空 / targetType 非法）就跳过 3 号，直接落到 CDN。
// CNB 渠道已于 2026-11-29 整体移除。
// ============================================================================
struct ImgUploadCtx {
    QQBotClient *cli = nullptr;   // 提供 appid + access token；空 = 不做富媒体
    int          appid = 0;       // 只用于「客户端是否还挂着」的指针比对，不解引用
    int          targetType = 0;  // 消息来源：0 群聊 / 1 频道 / 2 私聊 / 3 频道私聊（0 合法！）
    QString      openid;          // 会话 id（群/私聊的 openid）
    // true = 调用方本来就在等结果（uploadimg 的 future），渠道 3 走**阻塞版**
    //   uploadRichMediaPool —— 它每条路径都会 return，不会把调用方永久卡住；
    // false = 调用方在 NetManager 回调线程上，渠道 3 必须走异步版（不能阻塞线程池 worker）。
    bool         blocking = false;
    // 非空 = 调用方**已经读过**的文件内容，链里直接用，不再读第二遍盘；
    //   空 = 链自己按 filePath 读（QByteArray 是隐式共享，拷进来只是 ref++，不复制数据）。
    //   processImageTags / processImageTagsAsync 的热路径本来就要读这份数据算 md5，
    //   不传进来就会每张图多一次 open+read（图片越大越亏）。
    QByteArray   data;
};

struct ImgUploadResult {
    QString url;                     // 可直接写进正文的图片链接；失败为空
    // 富媒体这一步在**别的线程** park 的 put 链接（见 cospool.h 的时序）：
    // 调用方要负责把它转存到发送线程（parkCosPutEntry），消息发完后统一回池，
    // 否则这些链接就永远留在那个线程的 thread_local 里 —— 既回不了池也没法复用。
    QList<CosPutPoolEntry> parked;
};

using ImgUploadDone = std::function<void(const ImgUploadResult &)>;

// 纯回调版：整条链无阻塞 —— 前四档都是「未启用就立即回空串跳过」：
//   COS（!g_cos.e）、本地图床（!e_img / 服务未起，且它只拼 URL 不做 IO）、
//   远程 127.0.0.1（!setA->远程服务器）、富媒体（走 uploadRichMediaPoolAsync）。
// onDone 可能在 NetManager 线程池线程触发。
void uploadimgCb(const QString &filePath, const ImgUploadCtx &up, ImgUploadDone onDone);

// 阻塞版：内部就是 uploadimgCb + promise（调用方在自己的线程上 get()）。
std::future<ImgUploadResult> uploadimg(const QString &filePath, const ImgUploadCtx &up);

#endif // CNBUPLOADER_H
