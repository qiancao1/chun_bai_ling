#ifndef COSPOOL_H
#define COSPOOL_H

#include <QString>
#include <QList>

// ============================================================================
// cos put 链接池 —— 「一条 presigned 链接反复 put 不同内容」的那套回收/复用机制
// ----------------------------------------------------------------------------
// 背景：QQ 富媒体上传每张图都要 prepare(申请 100K) → put → finish → files，
//   其中 prepare/files 是几百毫秒的往返。同一个 COS 对象其实可以重复 put，
//   所以链接用完不丢、**回池**给下一条消息继续 put，就省掉了 prepare 和 files。
//
// 时序（关键，别乱序）：
//   1. takeCosPutEntry()   取一条链接 —— 取用即移出池子，别人拿不到；
//   2. put 真实内容；
//   3. parkCosPutEntry()   暂存到**本线程** thread_local，此时链接**不能**回池：
//      消息还没发出去，池子里的人一 put 就会覆盖这条消息正在引用的图（无 CD 直接串图）；
//   4. 消息真正发送完成（send_* 返回）→ CosPutPendingGuard 只把**本次**park 的那一段回池，
//      下一条立即复用（不会把外层未发完的链接也刷回去）。
//
// 实现都在 core/api.cpp（g_cosPutPool / t_cosPutPending）；这里只是把
// CosPutPoolEntry 与这几个自由函数收拢成一处声明，免得每个用到的地方各写一遍。
// ============================================================================
struct CosPutPoolEntry {
    QString presignedUrl;   // 可重复 put 的 cos 链接
    QString uploadId;       // upload_prepare 返回的 upload_id
    int     partIndex = 0;  // 分片 index（100K 申请只有 1 片）
    qint64  expireAt = 0;     // 链接失效时刻（毫秒）：min(诞生+TTL, 预签名 q-key-time 到期-60s 余量)
    qint64  createdAt = 0;    // 链接诞生时刻（毫秒，仅用于日志看复用年龄）
    QString fileInfo;         // 首次 /files 返回的 file_info —— 同 upload_id 固定不变，复用时直接用
    QString rawUrl;           // 首次 /files 返回的原始 raw_url（不带时间戳，出参时再加工）
    int     infoFileType = -1; // fileInfo 是哪类 fileType 上传后拿到的（捷径防跨类型误用）
};

bool takeCosPutEntry(CosPutPoolEntry &out);                        // 取一条（移出池子），池空返回 false
void parkCosPutEntry(const CosPutPoolEntry &entry);                // 暂存到本线程（等发送完成）
QList<CosPutPoolEntry> takeCosPutPending();                        // 取走本线程暂存的全部条目
void flushCosPutList(QList<CosPutPoolEntry> list);                 // 一整批回池（跨线程安全）
void flushCosPutPending();                                         // 本线程暂存的全部回池
void clearCosPutPool();                                            // 清空池（复用链接 403/凭证失效时整批丢弃）

#endif // COSPOOL_H
