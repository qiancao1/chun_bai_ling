#include "plts.h"
#include "global.h"
#include "ui_plts.h"
#include <QMessageBox>
#include <QThread>
#include <QDateTime>
#include <QDate>
#include <QTime>
#include <QFileDialog>
#include <QFile>
#include <QDir>
#include <QPushButton>
#include <QStandardPaths>
#include <QSharedPointer>
#include <QSet>
#include <QMutex>
#include <QListWidget>
#include <QCheckBox>
#include <QDateTimeEdit>
#include <QMenu>
#include <QAction>
#include <QLabel>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QColor>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonParseError>
#include <QSaveFile>
#include <algorithm>
#include <atomic>

// ============================================================================
// 多账号批量推送（2026-12-31 重构：表格任务视图）
//
// 一行 = 一个机器人（账号）的一条推送任务，一个机器人同时只能有一条在跑/在等定时。
// 每账号一份 PushAccountState（待发列表 / 成功失败计数 / 失败名单 / 文本 / 定时 / 状态）。
//   - 左边表格：状态 | 机器人 | 群(待/总/败) | 好友(待/总/败) | 定时开始 | 开始时间 | 已耗时 | 预计 | 文本
//   - 右边文本框：编辑推送正文；点表格某行 → 把该行文本载入右框
//   - 底部「添加到推送列表」：给「推送账号」里勾选的账号各建一条任务行（准备待发数据）
//   - 表格行右键「开始 / 继续推送」：只推该行（用该行自己的文本；勾了定时就排定时）
//   - 底部「开始全部」：列表所有行各自开始（各自的文本）；「停止全部」：全部停掉
//   - 右键「停止推送」停该行；「重新生成 / 删除推送文件」「删除失败好友」也在右键菜单
// ============================================================================

bool ts_m_stopPush = false;          // 是否有账号正在真实发送（mainwindow 切账号会看这个）

// 推送失败记录：兜底失败名单里的两项（dead=确定可删 / net=临时失败）
struct PushFailItem {
    int     seq    = 0;       // 好友 seq（私聊）/ 下标（群）
    QString openid;           // 好友 openid / 群号
    QString kind;             // "dead"（确定可删） / "net"（临时失败）
    QString reason;           // 平台报错摘要（已压成单行）
};

// 任务状态（只在主线程读写）
enum PltsTaskStatus {
    StIdle = 0,   // 已生成待发数据，还没开始
    StWaiting,    // 等定时到点
    StRunning,    // 正在发送
    StStopped,    // 已停止（还有剩余待发，可继续）
    StDone        // 全部发完
};

// 单个账号的推送状态（主线程 / 工作线程 / 网络回调线程共用）
struct PushAccountState {
    int      appid    = 0;
    QString  appidStr;
    QList<int>     friendStatus;   // 待发好友 seq（发过的置 0），受 mtx 保护
    QList<QString> groupStatus;    // 待发群 openid（发过的清空）  ，受 mtx 保护
    QMutex   mtx;
    std::atomic<int> okF{0};       // 私聊成功/失败计数
    std::atomic<int> failF{0};
    std::atomic<int> okG{0};       // 群成功/失败计数
    std::atomic<int> failG{0};
    QList<PushFailItem> friendFails;   // 受 ts_m_failMutex 保护（和文件追加共用一把锁）
    QList<PushFailItem> groupFails;
    std::atomic<int> gen{0};       // 批次号：重新生成后，上一批在飞的回调不再入账

    // ---- 任务视图字段 ----
    QString   text;                // 本任务推送文本
    int       totalF = 0;          // 本批好友总数
    int       totalG = 0;          // 本批群总数
    QDateTime scheduledAt;         // 定时开始（无效 = 没有定时）
    QDateTime startedAt;           // 首次开始时间
    QDateTime finishedAt;          // 结束（完成/停止）时间
    int       status = StIdle;     // PltsTaskStatus
    std::atomic<int> activeRuns{0}; // 在跑的好友/群线程数
    std::atomic<int> runToken{0};   // 运行令牌：每次开始/停止 +1，旧线程看到不一致就退
    std::atomic<bool> dirty{false}; // 有进度变化（发出一条/成功失败回调）→ 主线程 tick 时立即存盘
    std::atomic<bool> wantResume{false}; // 重启时原任务在"推送中"→ 等账号上线后自动接着推剩下的
};

QMutex ts_m_failMutex;             // 保护所有账号的失败名单 + 名单文件追加
QMutex g_pushStateMutex;           // 保护 g_pushStates 表本身
QHash<int, QSharedPointer<PushAccountState>> g_pushStates;
QList<QSharedPointer<PushAccountState>> g_pushStateOrder;   // 表格行顺序（首次出现顺序）

namespace {

// 失败名单文件：data/<appid>_f_fail.txt（私聊）/ data/<appid>_g_fail.txt（群）
// 每行：seq \t openid \t kind \t reason
QString pushFailFilePath(const QString &appid, bool friendPush)
{
    return QStringLiteral("data/%1_%2_fail.txt")
        .arg(appid, friendPush ? QStringLiteral("f") : QStringLiteral("g"));
}

QString pushOneLine(QString s, int maxLen)
{
    s.replace(QLatin1Char('\r'), QLatin1Char(' '));
    s.replace(QLatin1Char('\n'), QLatin1Char(' '));
    s.replace(QLatin1Char('\t'), QLatin1Char(' '));
    s = s.simplified();
    if (s.size() > maxLen) s = s.left(maxLen) + QStringLiteral("…");
    return s;
}

// 去掉 PostAsync 追加的 "\n[Network Error: N]"，只剩平台回包本体
QString pushRespBody(const QString &resp)
{
    QString body = resp;
    const int p = body.indexOf(QStringLiteral("\n[Network Error:"));
    if (p >= 0) body.truncate(p);
    return body.trimmed();
}

QJsonObject pushRespJson(const QString &resp)
{
    const QString body = pushRespBody(resp);
    const int b = body.indexOf(QLatin1Char('{'));
    const int e = body.lastIndexOf(QLatin1Char('}'));
    if (b < 0 || e <= b) return QJsonObject();
    QJsonParseError pe;
    const QJsonDocument d = QJsonDocument::fromJson(body.mid(b, e - b + 1).toUtf8(), &pe);
    return (pe.error == QJsonParseError::NoError && d.isObject()) ? d.object() : QJsonObject();
}

// 成功判定与 addmsglog 同口径：回包带非空 id（ROBOT1.0_…）或「消息提交安全审核成功」
bool isPushSendSuccess(const QString &resp)
{
    const QJsonObject o = pushRespJson(resp);
    if (!o.isEmpty()) {
        if (!o.value(QStringLiteral("id")).toString().isEmpty()) return true;
        if (o.value(QStringLiteral("message")).toString() == QStringLiteral("消息提交安全审核成功")) return true;
        return false;    // 平台明确报错（带 message / code / err_code）
    }
    return resp.contains(QStringLiteral("ROBOT"));   // 非 JSON：老判定兜底
}

// 确定可删的失败：用户/群已注销(11255 / 40011028)、无好友关系(40054004)
// 网络错误(302/超时/空回包)、频控等临时失败一律不算 —— 否则会把正常好友误删
bool isPermanentPushFail(const QString &resp)
{
    const QJsonObject o = pushRespJson(resp);
    const qlonglong code    = o.value(QStringLiteral("code")).toVariant().toLongLong();
    const qlonglong errCode = o.value(QStringLiteral("err_code")).toVariant().toLongLong();
    if (code == 11255 || errCode == 40011028 || code == 40054004 || errCode == 40054004)
        return true;
    return resp.contains(QStringLiteral("已注销"))
        || resp.contains(QStringLiteral("无好友关系"))
        || resp.contains(QStringLiteral("请求的资源不存在"));
}

// 失败原因摘要（单行）
QString pushErrorSummary(const QString &resp, QNetworkReply::NetworkError err)
{
    const QJsonObject o = pushRespJson(resp);
    QString msg = o.value(QStringLiteral("message")).toString();
    if (msg.isEmpty()) msg = pushRespBody(resp);
    if (msg.isEmpty() && err != QNetworkReply::NoError)
        msg = QStringLiteral("Network Error: %1").arg(int(err));
    if (msg.isEmpty()) msg = QStringLiteral("无回包（超时/断连）");
    return pushOneLine(msg, 160);
}

// 记一条失败并**立刻追加**进名单文件（回调线程直接写，进程崩了也不丢已确认的失败）
void recordPushFail(QList<PushFailItem> &list, const QString &appid, bool friendPush, const PushFailItem &it)
{
    QMutexLocker locker(&ts_m_failMutex);
    list.append(it);
    QFile f(pushFailFilePath(appid, friendPush));
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        const QString line = QStringLiteral("%1\t%2\t%3\t%4\n")
                                 .arg(it.seq).arg(it.openid, it.kind, it.reason);
        f.write(line.toUtf8());
        f.close();
    }
}

// 从名单文件读回内存（先清空）
void loadPushFailFile(QList<PushFailItem> &list, const QString &appid, bool friendPush)
{
    QMutexLocker locker(&ts_m_failMutex);
    list.clear();
    QFile f(pushFailFilePath(appid, friendPush));
    if (!f.open(QIODevice::ReadOnly)) return;
    const QByteArray all = f.readAll();
    f.close();
    const QList<QByteArray> lines = all.split('\n');
    for (QByteArray ln : lines) {
        if (ln.endsWith('\r')) ln.chop(1);
        if (ln.trimmed().isEmpty()) continue;
        const QList<QByteArray> parts = ln.split('\t');
        if (parts.size() < 3) continue;
        PushFailItem it;
        it.seq    = parts.at(0).toInt();
        it.openid = QString::fromUtf8(parts.at(1));
        it.kind   = QString::fromUtf8(parts.at(2));
        it.reason = parts.size() >= 4 ? QString::fromUtf8(parts.mid(3).join('\t')) : QString();
        list.append(it);
    }
}

// 整份重写名单文件（删完好友后调用；空名单 = 直接删文件）
void rewritePushFailFile(const QString &appid, bool friendPush, const QList<PushFailItem> &list)
{
    QFile f(pushFailFilePath(appid, friendPush));
    if (list.isEmpty()) { f.remove(); return; }
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    QByteArray out;
    for (const PushFailItem &it : list)
        out += QStringLiteral("%1\t%2\t%3\t%4\n").arg(it.seq).arg(it.openid, it.kind, it.reason).toUtf8();
    f.write(out);
    f.close();
}

// 重新生成推送文件时清掉旧批次名单文件
void resetPushFailState(const QString &appid)
{
    QMutexLocker locker(&ts_m_failMutex);
    QFile::remove(pushFailFilePath(appid, true));
    QFile::remove(pushFailFilePath(appid, false));
}

// ---- 每账号状态表 ----
QSharedPointer<PushAccountState> getPushState(int appid)
{
    QMutexLocker locker(&g_pushStateMutex);
    auto it = g_pushStates.constFind(appid);
    if (it != g_pushStates.constEnd()) return it.value();
    QSharedPointer<PushAccountState> st(new PushAccountState);
    st->appid = appid;
    st->appidStr = QString::number(appid);
    g_pushStates.insert(appid, st);
    g_pushStateOrder.append(st);
    return st;
}

QList<QSharedPointer<PushAccountState>> allPushStates()
{
    QMutexLocker locker(&g_pushStateMutex);
    return g_pushStateOrder;
}

// 该账号还有多少条待发（好友 seq!=0 的个数 + 群非空个数）
int pendingOf(const QSharedPointer<PushAccountState> &st)
{
    int n = 0;
    QMutexLocker lk(&st->mtx);
    for (int seq : st->friendStatus) if (seq != 0) ++n;
    for (const QString &g : st->groupStatus) if (!g.isEmpty()) ++n;
    return n;
}

// 机器人显示名：昵称 (appid)，找不到账号表就 AppID
QString botLabelOf(int appid)
{
    for (const auto &acc : std::as_const(m_accounts)) {
        if (!acc) continue;
        if (acc->appid_int != appid) continue;
        return QStringLiteral("%1 (%2)").arg(acc->nickname.isEmpty() ? acc->appid : acc->nickname).arg(appid);
    }
    return QStringLiteral("AppID %1").arg(appid);
}

// 从磁盘读这个账号的待发列表 + 失败名单（覆盖内存）
void loadPushStateFromDisk(const QSharedPointer<PushAccountState> &st)
{
    QList<int> f;
    QList<QString> g;
    QFile fFile(QStringLiteral("data/%1_f.bin").arg(st->appid));
    if (fFile.open(QIODevice::ReadOnly)) {
        QDataStream in(&fFile);
        in >> f;
        fFile.close();
    }
    QFile gFile(QStringLiteral("data/%1_g.bin").arg(st->appid));
    if (gFile.open(QIODevice::ReadOnly)) {
        QDataStream in(&gFile);
        in >> g;
        gFile.close();
    }
    {
        QMutexLocker lk(&st->mtx);
        st->friendStatus = f;
        st->groupStatus  = g;
    }
    // 失败名单从磁盘读回（重启后内存为空；失败计数以名单条数为准）
    loadPushFailFile(st->friendFails, st->appidStr, true);
    loadPushFailFile(st->groupFails, st->appidStr, false);
    st->failF.store(st->friendFails.size());
    st->failG.store(st->groupFails.size());
}

// ---- 单个账号的私聊发送线程 ----
void runPushFriends(QSharedPointer<PushAccountState> st, const int gen, const int tok, const QString &text)
{
    struct FinishGuard {
        QSharedPointer<PushAccountState> s;
        ~FinishGuard() { s->activeRuns.fetch_sub(1, std::memory_order_relaxed); }
    } finishGuard{st};

    const int appid = st->appid;
    const QString appidStr = st->appidStr;
    BotDB *db = g_botdb.value(appid, nullptr);
    QQBotClient *bot = m_botClients.value(appid, nullptr);
    if (!db || !bot) return;

    // 一次扫库拿到所有好友可用的被动回复 msgid（窗口 1 小时），下面每 60 秒再补扫一次
    // （好友多、队列长时跑过 1 小时，老 msgid 就作废了 → 必须换新的，不能一直用开局那份）
    LogDB *ldbF = g_logdb[mapTypeToTabIndex(2)].get();
    QHash<QString, QStringList> replyIds;
    if (ldbF) replyIds = ldbF->getRecentMsgIdMap(appidStr, false);
    QElapsedTimer replyIdsTimerF;
    replyIdsTimerF.start();

    const QString pname = QStringLiteral("[批量推送]");
    int len = 0;
    {
        QMutexLocker lk(&st->mtx);
        len = st->friendStatus.size();
    }

    // 好友**没有**分钟限制（「30 条/分钟」只是「未认证」机器人才有的，这里都是有认证的）→
    // 只做秒级限速：被动回复走**本号** 60 条/秒（paceMsgIdReply 按 appid 分桶）；
    // 主动发送维持原来的 8 条/秒。
    const int maxPerSec = 8;
    const int minIntervalMs = 1000 / maxPerSec;   // 125ms
    QElapsedTimer timer;
    timer.start();

    for (int i = 0; i < len; ++i) {
        if (st->runToken.load(std::memory_order_relaxed) != tok) return;   // 被停止/重启
        if (st->gen.load(std::memory_order_relaxed) != gen) return;       // 被重新生成

        int seqId = 0;
        {
            QMutexLocker lk(&st->mtx);
            seqId = (i < st->friendStatus.size()) ? st->friendStatus.at(i) : 0;
        }
        if (seqId == 0) continue;

        // 每 60 秒换一份 msgid：老的可能已经超过 1 小时窗口，再拿去发会被平台拒（消息就丢了）
        if (ldbF && replyIdsTimerF.elapsed() > 60 * 1000) {
            replyIds = ldbF->getRecentMsgIdMap(appidStr, false);
            replyIdsTimerF.restart();
        }

        QString user;
        db->getOpenIdBySeqId(seqId, user);

        if (user.isEmpty()) {
            // 取不到 openid：send_msgAsync 会直接返回、不触发回调（也发不出去）
            // 记一条临时失败（不删好友），别让这个人在统计里凭空消失
            st->failF.fetch_add(1, std::memory_order_relaxed);
            PushFailItem it;
            it.seq    = seqId;
            it.kind   = QStringLiteral("net");
            it.reason = QStringLiteral("取不到 openid，未发送");
            recordPushFail(st->friendFails, appidStr, true, it);
            {
                QMutexLocker lk(&st->mtx);
                st->friendStatus[i] = 0;
            }
            st->dirty.store(true, std::memory_order_relaxed);
            continue;
        }

        // 混合发送：有 msgid 就走被动回复（好友窗口 1 小时），没有就走主动发送
        QString msgid = replyIds.value(user).value(0);

        // ⚠ text 必须传**局部副本**：send_msgAsync 会原地改写正文（摘 #^/#$、改插件指令名、追小尾巴）
        QString body = text;

        // 异步发送 + 回调统计：成功/失败按平台真实回包算
        bot->send_msgAsync(2, user, pname, body, msgid, 0, false, 0, false,
                           [st, gen, seqId, user, appidStr](const QString &resp, QNetworkReply::NetworkError err) {
                               if (st->gen.load(std::memory_order_relaxed) != gen) return;
                               if (isPushSendSuccess(resp)) {
                                   st->okF.fetch_add(1, std::memory_order_relaxed);
                               } else {
                                   st->failF.fetch_add(1, std::memory_order_relaxed);
                                   PushFailItem it;
                                   it.seq    = seqId;
                                   it.openid = user;
                                   it.kind   = isPermanentPushFail(resp) ? QStringLiteral("dead") : QStringLiteral("net");
                                   it.reason = pushErrorSummary(resp, err);
                                   recordPushFail(st->friendFails, appidStr, true, it);
                               }
                               st->dirty.store(true, std::memory_order_relaxed);
                           });
        {
            QMutexLocker lk(&st->mtx);
            st->friendStatus[i] = 0;
        }
        st->dirty.store(true, std::memory_order_relaxed);

        if (!msgid.isEmpty()) {
            paceMsgIdReply(60, appidStr);   // 被动回复：本号 60 条/秒
        } else {
            qint64 elapsed = timer.elapsed();
            if (elapsed < minIntervalMs) {
                QThread::msleep(minIntervalMs - elapsed);
            }
            timer.restart();      // 重置计时器，准备下一次间隔计算
        }
    }
}

// ---- 单个账号的群发送线程 ----
void runPushGroups(QSharedPointer<PushAccountState> st, const int gen, const int tok, const QString &text)
{
    struct FinishGuard {
        QSharedPointer<PushAccountState> s;
        ~FinishGuard() { s->activeRuns.fetch_sub(1, std::memory_order_relaxed); }
    } finishGuard{st};

    const int appid = st->appid;
    const QString appidStr = st->appidStr;
    QQBotClient *bot = m_botClients.value(appid, nullptr);
    if (!bot) return;

    // 群日志库（type=0 → tabIndex=1）
    LogDB *ldb = g_logdb[mapTypeToTabIndex(0)].get();
    // 群的被动回复窗口 1 小时（旧口径 5 分钟），整批推送可能跑很久 → 先扫一次，之后每 60 秒重扫
    // （既换掉快过期的，也补上这一分钟内新收到的）
    QHash<QString, QStringList> replyIds;
    if (ldb) replyIds = ldb->getRecentMsgIdMap(appidStr, true);
    QElapsedTimer replyIdsTimer;
    replyIdsTimer.start();

    const QString pname = QStringLiteral("[批量推送]");
    int len = 0;
    {
        QMutexLocker lk(&st->mtx);
        len = st->groupStatus.size();
    }

    // 群硬限：只有「主动发送」（不带 msgid）才吃 50 条/分钟（官方 60，留 10 条保险）；
    // 被动回复不占这个额度（只受 paceMsgIdReply 的**本号** 60 条/秒限制）。
    // 主动额度满 50 条就睡到下一个整分钟再继续，期间支持中途停止（runToken 变化即退出）。
    const int GROUP_MIN_LIMIT = 50;
    int sentThisMinute = 0;                      // 本分钟内「主动发送」条数
    qint64 minuteStart = QDateTime::currentMSecsSinceEpoch();

    for (int i = 0; i < len; ++i) {
        if (st->runToken.load(std::memory_order_relaxed) != tok) return;
        if (st->gen.load(std::memory_order_relaxed) != gen) return;

        QString gid;
        {
            QMutexLocker lk(&st->mtx);
            gid = (i < st->groupStatus.size()) ? st->groupStatus.at(i) : QString();
        }
        if (gid.isEmpty()) continue;

        if (ldb && replyIdsTimer.elapsed() > 60 * 1000) {
            replyIds = ldb->getRecentMsgIdMap(appidStr, true);
            replyIdsTimer.restart();
        }

        // 混合发送：有 msgid 就走被动回复（群窗口 1 小时），没有就走主动发送
        QString msgid = replyIds.value(gid).value(0);

        if (msgid.isEmpty()) {
            // 主动发送才受 50 条/分钟限制；满了就等到下一个整分钟
            qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
            if (nowMs - minuteStart >= 60000) { sentThisMinute = 0; minuteStart = nowMs; }
            if (sentThisMinute >= GROUP_MIN_LIMIT) {
                qint64 waitMs = 60000 - (nowMs - minuteStart);
                while (waitMs > 0) {
                    if (st->runToken.load(std::memory_order_relaxed) != tok) return;
                    QThread::msleep(qMin<qint64>(waitMs, 200));
                    waitMs = 60000 - (QDateTime::currentMSecsSinceEpoch() - minuteStart);
                }
                sentThisMinute = 0;
                minuteStart = QDateTime::currentMSecsSinceEpoch();
            }
        }

        // 异步发送：立刻返回，不再把调用线程钉在 RTT 上。
        // ⚠ text 必须传**局部副本**：send_msgAsync 会原地改写正文（摘 #^/#$ 前缀、改插件指令名）
        const int gIdx = i;
        QString body = text;
        bot->send_msgAsync(0, gid, pname, body, msgid, 0, false, 0, false,
                           [st, gen, gid, gIdx, appidStr](const QString &resp, QNetworkReply::NetworkError err) {
                               if (st->gen.load(std::memory_order_relaxed) != gen) return;
                               if (isPushSendSuccess(resp)) {
                                   st->okG.fetch_add(1, std::memory_order_relaxed);
                               } else {
                                   st->failG.fetch_add(1, std::memory_order_relaxed);
                                   PushFailItem it;
                                   it.seq    = gIdx;
                                   it.openid = gid;
                                   it.kind   = isPermanentPushFail(resp) ? QStringLiteral("dead") : QStringLiteral("net");
                                   it.reason = pushErrorSummary(resp, err);
                                   recordPushFail(st->groupFails, appidStr, false, it);
                               }
                               st->dirty.store(true, std::memory_order_relaxed);
                           });
        {
            QMutexLocker lk(&st->mtx);
            st->groupStatus[i] = QString();
        }
        st->dirty.store(true, std::memory_order_relaxed);

        // 带上 msgid 就是被动回复，可以走本号 60 条/秒；主动发送才吃 50 条/分钟
        if (!msgid.isEmpty()) paceMsgIdReply(60, appidStr);
        else ++sentThisMinute;
    }
}

// 表格单元格写入（不存在就建）
void setTableCell(QTableWidget *t, int r, int c, const QString &s, const QColor &col = QColor())
{
    QTableWidgetItem *it = t->item(r, c);
    if (!it) {
        it = new QTableWidgetItem;
        t->setItem(r, c, it);
    }
    if (it->text() != s) it->setText(s);
    if (col.isValid() && it->foreground().color() != col) it->setForeground(col);
}

} // namespace

plts::plts(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::plts)
{
    ui->setupUi(this);

    // 底部只留：推送群/推送私聊 | 定时开始+日期 | 导入好友 | 添加到推送列表 | 开始全部 | 停止全部
    // 其余旧按钮（删除失败好友 / 生成与删除推送文件 / 单个开始·停止）收进任务表格右键菜单
    for (QPushButton *b : {ui->scsbshy, ui->sctswj_2, ui->sctswj, ui->ksts, ui->tzts})
        b->hide();
    // 原来的「推送状态合计」标签也被左侧表格取代，隐藏
    ui->ts_ztbq->hide();

    // 新增三个按钮：添加到推送列表 / 开始全部 / 停止全部（插在「导入好友」后面）
    {
        auto mk = [this](const QString &text, const QString &tip) {
            auto *btn = new QPushButton(text, this);
            btn->setToolTip(tip);
            return btn;
        };
        m_btnAdd = mk(QStringLiteral("添加到推送列表"),
                      QStringLiteral("把「推送账号」里勾选的账号加成任务行（按当前勾选的 推送群/推送私聊 准备待发数据）"));
        m_btnStartAll = mk(QStringLiteral("开始全部"),
                           QStringLiteral("开始 / 继续列表里所有任务行（每行用自己的推送文本；勾了「定时开始」则全部排到该时间）"));
        m_btnStopAll = mk(QStringLiteral("停止全部"),
                          QStringLiteral("停掉所有正在推送 / 等定时的任务（待发保留，之后可继续）"));
        const int idx = ui->horizontalLayout->indexOf(ui->drhy);
        ui->horizontalLayout->insertWidget(idx + 1, m_btnAdd);
        ui->horizontalLayout->insertWidget(idx + 2, m_btnStartAll);
        ui->horizontalLayout->insertWidget(idx + 3, m_btnStopAll);
        connect(m_btnAdd, &QPushButton::clicked, this, [this]() { onAddToPushList(); });
        connect(m_btnStartAll, &QPushButton::clicked, this, [this]() { onStartAll(); });
        connect(m_btnStopAll, &QPushButton::clicked, this, [this]() { onStopAll(); });
    }

    // ---- 不改 .ui，全用代码重画主体布局 ----
    // 原 verticalLayout 只有两项：[textEdit, 底部按钮行]
    //   现在：mainRow（左表格 | 右textEdit）、账号行、底部按钮行
    ui->verticalLayout->removeWidget(ui->textEdit);

    {
        auto *mainRow = new QHBoxLayout;
        mainRow->setSpacing(2);
        mainRow->setContentsMargins(2, 2, 2, 2);

        m_table = new QTableWidget(this);
        m_table->setColumnCount(9);
        m_table->setHorizontalHeaderLabels(QStringList{
            QStringLiteral("状态"), QStringLiteral("机器人"),
            QStringLiteral("群 待/总/败"), QStringLiteral("好友 待/总/败"),
            QStringLiteral("定时开始"), QStringLiteral("开始时间"),
            QStringLiteral("已耗时"), QStringLiteral("预计"),
            QStringLiteral("推送文本")});
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
        m_table->setSelectionMode(QAbstractItemView::SingleSelection);
        m_table->verticalHeader()->setVisible(false);
        m_table->horizontalHeader()->setStretchLastSection(true);
        m_table->setColumnWidth(0, 86);
        m_table->setColumnWidth(1, 118);
        m_table->setColumnWidth(2, 72);
        m_table->setColumnWidth(3, 72);
        m_table->setColumnWidth(4, 138);
        m_table->setColumnWidth(5, 138);
        m_table->setColumnWidth(6, 58);
        m_table->setColumnWidth(7, 86);
        m_table->setToolTip(QStringLiteral("点某行 → 右边文本框载入该行推送文本\n右键某行：开始 / 继续推送、停止、重新生成、删除推送文件、删除失败好友（只针对该行）"));
        connect(m_table, &QTableWidget::cellClicked, this, [this](int row, int col) {
            onTableClicked(row, col);
        });
        m_table->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_table, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
            showActionMenu(m_table->viewport()->mapToGlobal(pos));
        });

        mainRow->addWidget(m_table, 5);
        mainRow->addWidget(ui->textEdit, 4);
        ui->verticalLayout->insertLayout(0, mainRow);
    }

    // ---- 「推送账号 / 定时开始」一行（原来放在 textEdit 下方，现在插到 mainRow 与底部按钮之间）----
    {
        auto *acctRow = new QHBoxLayout;
        acctRow->setSpacing(4);
        acctRow->setContentsMargins(2, 2, 2, 2);

        m_listAccounts = new QListWidget(this);
        m_listAccounts->setFlow(QListView::LeftToRight);      // 横排自动换行
        m_listAccounts->setWrapping(true);
        m_listAccounts->setResizeMode(QListView::Adjust);
        m_listAccounts->setSelectionMode(QAbstractItemView::NoSelection);
        m_listAccounts->setFixedHeight(64);
        m_listAccounts->setToolTip(QStringLiteral("勾选要推送的账号（可多选，默认勾选在线账号），然后点底部「添加到推送列表」"));

        m_dsks = new QCheckBox(QStringLiteral("定时开始"), this);
        m_dsks->setToolTip(QStringLiteral("勾选后到设定的日期时间自动开始推送（须晚于当前时间）"));

        m_dsksTime = new QDateTimeEdit(this);
        m_dsksTime->setCalendarPopup(true);
        m_dsksTime->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
        {
            // 默认：今天 12:00:00；若已过则顺延到明天 12:00:00
            QDateTime def(QDate::currentDate(), QTime(12, 0, 0));
            if (def <= QDateTime::currentDateTime()) def = def.addDays(1);
            m_dsksTime->setDateTime(def);
        }
        m_dsksTime->setEnabled(false);
        connect(m_dsks, &QCheckBox::toggled, this, [this](bool on) {
            m_dsksTime->setEnabled(on);
        });

        acctRow->addWidget(m_listAccounts, 1);

        // 「定时开始 + 日期时间」挪到底部那一行（原来按钮的位置，紧跟 推送群/推送私聊）
        ui->horizontalLayout->insertSpacing(2, 12);
        ui->horizontalLayout->insertWidget(3, m_dsks);
        ui->horizontalLayout->insertWidget(4, m_dsksTime);

        ui->verticalLayout->insertLayout(1, acctRow);
    }

    // 右边文本框只作为「新任务的内容输入框 + 查看某行内容」：
    // 已添加任务的内容在添加那一刻就固定了，右框再改字不会影响任何已有任务
    ui->textEdit->setPlaceholderText(QStringLiteral("在这里粘贴推送文本…\n输入内容 → 勾选机器人/群或私聊 → 点「添加到推送列表」固定为任务内容"));

    // 1 秒心跳：状态机 + 刷新表格（每 3 秒写盘 + 状态标签）
    m_uiTimer = new QTimer(this);
    connect(m_uiTimer, &QTimer::timeout, this, [this]() {
        tickTasks();
        refreshTable();
        if (++m_tickCounter % 3 == 0) 保存();
    });
    m_uiTimer->start(1000);

    refreshAccountList();
    restoreTasks();   // 从 data/plts_tasks.json 恢复上次的任务列表（含文本 / 状态 / 定时）
}

plts::~plts()
{
    保存();
    delete ui;
}

void plts::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    refreshAccountList();
    refreshTable();
}

// 刷新「推送账号」勾选列表：首次默认勾在线账号，之后保留用户勾选
void plts::refreshAccountList()
{
    QSet<int> checked;
    for (int i = 0; i < m_listAccounts->count(); ++i) {
        QListWidgetItem *it = m_listAccounts->item(i);
        if (it && it->checkState() == Qt::Checked)
            checked.insert(it->data(Qt::UserRole).toInt());
    }
    const bool firstFill = (m_listAccounts->count() == 0);

    m_listAccounts->clear();
    for (const auto &acc : std::as_const(m_accounts)) {
        if (!acc) continue;
        const int appid = acc->appid_int;
        const QString name = acc->nickname.isEmpty() ? acc->appid : acc->nickname;
        const bool online = acc->online;
        const QString text = QStringLiteral("%1 (%2)%3")
                                 .arg(name).arg(appid)
                                 .arg(online ? QStringLiteral(" 在线") : QStringLiteral(" 离线"));
        QListWidgetItem *it = new QListWidgetItem(text, m_listAccounts);
        it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
        it->setData(Qt::UserRole, appid);
        it->setCheckState((firstFill ? online : checked.contains(appid)) ? Qt::Checked : Qt::Unchecked);
        it->setToolTip(online ? QStringLiteral("在线") : QStringLiteral("离线（离线账号不会推送）"));
    }
}

QList<int> plts::checkedAppids() const
{
    QList<int> out;
    for (int i = 0; i < m_listAccounts->count(); ++i) {
        const QListWidgetItem *it = m_listAccounts->item(i);
        if (it && it->checkState() == Qt::Checked)
            out.append(it->data(Qt::UserRole).toInt());
    }
    return out;
}

int plts::selectedAppid() const
{
    if (!m_table) return 0;
    const int row = m_table->currentRow();
    if (row < 0) return 0;
    const QTableWidgetItem *it = m_table->item(row, 0);
    if (!it) return 0;
    return it->data(Qt::UserRole).toInt();
}

// 点表格某行 → 右框只做「查看」载入该行固定好的推送内容；不绑定编辑，右框再改字不会改这一行
void plts::onTableClicked(int row, int col)
{
    Q_UNUSED(col);
    const QTableWidgetItem *it = m_table->item(row, 0);
    if (!it) return;
    const int appid = it->data(Qt::UserRole).toInt();
    if (appid <= 0) return;
    const auto st = getPushState(appid);

    m_loadingText = true;
    ui->textEdit->setPlainText(st->text);
    m_loadingText = false;
}

// 右键菜单（任务表格）：只针对右键点中的那一行任务（不改右框文本）
void plts::showActionMenu(const QPoint &globalPos)
{
    const QPoint vp = m_table->viewport()->mapFromGlobal(globalPos);
    const QTableWidgetItem *it = m_table->itemAt(vp);
    if (!it) return;                     // 点空白处不弹菜单
    const int row = it->row();
    m_table->setCurrentCell(row, 0);     // selectRow 不改 currentRow，selectedAppid() 靠 currentRow
    m_table->selectRow(row);

    const int sel = selectedAppid();
    if (sel <= 0) return;
    const QString tail = QStringLiteral("（%1）").arg(botLabelOf(sel));
    const auto rowSt = getPushState(sel);
    const bool isWaiting = rowSt && rowSt->status == StWaiting;

    QMenu menu(this);
    QAction *aStart   = menu.addAction(QStringLiteral("开始 / 继续推送") + tail);
    // 正在「等待定时」的行多一个「强制开始推送」：忽略定时时间，立刻开推
    QAction *aForce   = nullptr;
    if (isWaiting)
        aForce = menu.addAction(QStringLiteral("强制开始推送（忽略定时，立即开始）") + tail);
    QAction *aStop    = menu.addAction(QStringLiteral("停止推送") + tail);
    menu.addSeparator();
    QAction *aGen     = menu.addAction(QStringLiteral("重新生成推送文件") + tail);
    QAction *aDel     = menu.addAction(QStringLiteral("删除推送文件") + tail);
    menu.addSeparator();
    QAction *aDelFail = menu.addAction(QStringLiteral("删除失败好友（当前登录账号）"));

    QAction *chosen = menu.exec(globalPos);
    if (!chosen) return;
    if (chosen == aStart)        on_ksts_clicked(false);
    else if (chosen == aForce)   forceStartRow(sel);
    else if (chosen == aStop)    on_tzts_clicked(false);
    else if (chosen == aGen)     on_sctswj_2_clicked();
    else if (chosen == aDel)     on_sctswj_clicked(false);
    else if (chosen == aDelFail) on_scsbshy_clicked();
}

// 表格刷新（每秒）
void plts::refreshTable()
{
    const auto states = allPushStates();
    const int n = states.size();
    if (m_table->rowCount() != n)
        m_table->setRowCount(n);

    const QDateTime now = QDateTime::currentDateTime();

    for (int r = 0; r < n; ++r) {
        const auto &st = states.at(r);

        int pendingF = 0, pendingG = 0;
        {
            QMutexLocker lk(&st->mtx);
            for (int seq : st->friendStatus) if (seq != 0) ++pendingF;
            for (const QString &g : st->groupStatus) if (!g.isEmpty()) ++pendingG;
        }
        const int okF   = st->okF.load();
        const int okG   = st->okG.load();
        const int failF = st->failF.load();
        const int failG = st->failG.load();

        // 状态
        QString sTxt;
        QColor sCol;
        if (st->wantResume.load(std::memory_order_relaxed)
            && st->status != StRunning && st->status != StWaiting) {
            sTxt = QStringLiteral("… 等待上线续推"); sCol = QColor(0xB0, 0x8A, 0x00);
        } else switch (st->status) {
        case StWaiting: sTxt = QStringLiteral("… 等待定时"); sCol = QColor(0xB0, 0x8A, 0x00); break;
        case StRunning: sTxt = QStringLiteral("● 推送中");   sCol = QColor(0x1E, 0x8E, 0x3E); break;
        case StStopped: sTxt = QStringLiteral("× 已停止");   sCol = QColor(0xC0, 0x39, 0x2B); break;
        case StDone:    sTxt = QStringLiteral("√ 已完成");   sCol = QColor(0x24, 0x5C, 0x9E); break;
        default:        sTxt = QStringLiteral("○ 未开始");   sCol = QColor(0x88, 0x88, 0x88); break;
        }

        // 已耗时
        QString spent = QStringLiteral("-");
        if (st->startedAt.isValid()) {
            const QDateTime end = st->finishedAt.isValid() ? st->finishedAt : now;
            qint64 secs = st->startedAt.secsTo(end);
            if (secs < 0) secs = 0;
            spent = QTime(0, 0).addSecs(int(secs % 86400)).toString(QStringLiteral("HH:mm:ss"));
        }

        // 预计剩余时间：按固定速度直接算，未开始/停止了也能提前看到
        //   私聊 ≈ 480 条/分钟（8 条/秒）；群 ≈ 50 条/分钟（主动发送限额，约 1.2 秒/条）
        QString eta = QStringLiteral("-");
        {
            const int pending = pendingF + pendingG;
            if (pending > 0) {
                const double secs = pendingF * 60.0 / 480.0 + pendingG * 60.0 / 50.0;
                int totalSec = int(secs + 0.5);
                if (totalSec < 1) totalSec = 1;
                if (totalSec > 86399) totalSec = 86399;
                eta = QStringLiteral("≈") + QTime(0, 0).addSecs(totalSec).toString(QStringLiteral("HH:mm:ss"));
            } else if (st->status == StDone) {
                eta = QStringLiteral("0");
            }
        }

        // 文本摘要（单行）
        QString tsum = st->text;
        tsum.replace(QLatin1Char('\r'), QLatin1Char(' '));
        tsum.replace(QLatin1Char('\n'), QLatin1Char(' '));
        tsum = tsum.simplified();
        if (tsum.size() > 18) tsum = tsum.left(18) + QStringLiteral("…");

        setTableCell(m_table, r, 0, sTxt, sCol);
        QTableWidgetItem *c0 = m_table->item(r, 0);
        if (c0) c0->setData(Qt::UserRole, st->appid);
        setTableCell(m_table, r, 1, botLabelOf(st->appid));
        QTableWidgetItem *c1 = m_table->item(r, 1);
        if (c1) c1->setToolTip(QStringLiteral("群：等待%1 / 全部%2 / 成功%3 / 失败%4\n好友：等待%5 / 全部%6 / 成功%7 / 失败%8")
                                   .arg(pendingG).arg(st->totalG).arg(okG).arg(failG)
                                   .arg(pendingF).arg(st->totalF).arg(okF).arg(failF));
        setTableCell(m_table, r, 2, QStringLiteral("%1/%2/%3").arg(pendingG).arg(st->totalG).arg(failG));
        setTableCell(m_table, r, 3, QStringLiteral("%1/%2/%3").arg(pendingF).arg(st->totalF).arg(failF));
        setTableCell(m_table, r, 4, st->scheduledAt.isValid() ? st->scheduledAt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QStringLiteral("-"));
        setTableCell(m_table, r, 5, st->startedAt.isValid() ? st->startedAt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) : QStringLiteral("-"));
        setTableCell(m_table, r, 6, spent);
        setTableCell(m_table, r, 7, eta);
        setTableCell(m_table, r, 8, tsum);
    }
}

// 状态机（每秒，主线程）：定时到点开推 / 线程退出判完成或停止 / 维护 ts_m_stopPush
void plts::tickTasks()
{
    const QDateTime now = QDateTime::currentDateTime();
    bool anyRunning = false;
    bool anyDirty = false;

    for (const auto &st : allPushStates()) {
        // 重启续跑：上次关程序时还在「推送中」→ 等该账号登录上线后自动接着推剩余待发
        if (st->wantResume.load(std::memory_order_relaxed)
            && st->status != StRunning && st->status != StWaiting) {
            QQBotClient *botR = m_botClients.value(st->appid, nullptr);
            if (botR && botR->isOnline() && g_botdb.contains(st->appid)) {
                st->wantResume.store(false, std::memory_order_relaxed);
                if (pendingOf(st) > 0) startPushAccount(st->appid);
                else st->status = StDone;
            }
        }
        if (st->status == StWaiting) {
            if (!st->scheduledAt.isValid() || now >= st->scheduledAt) {
                QQBotClient *bot = m_botClients.value(st->appid, nullptr);
                if (!bot || !bot->isOnline() || !g_botdb.contains(st->appid)) {
                    // 到点但账号掉线/没库 → 判停止（保留待发，可稍后手动「开始推送」继续）
                    st->status = StStopped;
                    st->scheduledAt = QDateTime();
                    st->finishedAt = now;
                } else {
                    startPushAccount(st->appid);
                }
            }
        } else if (st->status == StRunning
                   && st->activeRuns.load(std::memory_order_relaxed) == 0) {
            // 好友/群线程都退了：还有待发 = 被中途停止（或个别异常），否则算全部发完
            if (pendingOf(st) == 0) {
                st->status = StDone;
            } else {
                st->status = StStopped;
            }
            st->finishedAt = now;
            // 让可能还没退干净的旧线程令牌失效，防止后续误跑
            st->runToken.fetch_add(1, std::memory_order_relaxed);
        }

        if (st->status == StRunning) anyRunning = true;
        if (st->dirty.exchange(false, std::memory_order_relaxed)) anyDirty = true;
    }

    ts_m_stopPush = anyRunning;
    // 有发出一条 / 收到成功失败回调 → 这一天内立刻写盘（重启后进度不丢，接着剩下的发）
    if (anyDirty) 保存();
}

// 给某账号生成一批待发数据（原「生成推送文件」的单账号版）
bool plts::prepareAccountData(int appid, const QHash<QString,int> &fullGroups, QString *why,
                              const QString *newText)
{
    if (!g_botdb.contains(appid)) {
        if (why) *why = QStringLiteral("未登录/未打开数据库");
        return false;
    }
    const bool doG = ui->checkBox_tsq->isChecked();
    const bool doF = ui->checkBox_tssl->isChecked();
    if (!doG && !doF) {
        if (why) *why = QStringLiteral("未勾选推送群/推送私聊");
        return false;
    }

    // 先把待发数据算出来：空数据直接失败，别动已有的任务状态/进度
    QList<int> f;
    QList<QString> g;
    if (doF) {
        BotDB *fdb = g_botdb.value(appid, nullptr);
        const QList<int> raw = fdb ? fdb->getFriendList() : QList<int>();
        for (int seq : raw) {
            // 跳过坏记录：seq<=0（好友事件 user_int 没解析出来时 write 过 key=0）或 seq→openid 查不到
            // → 这类条目发不出去，若留在列表里会变成「总 1 / 待 0」卡死、点开始报没有待发任务
            if (seq <= 0) continue;
            QString openid;
            if (!fdb->getOpenIdBySeqId(static_cast<uint32_t>(seq), openid) || openid.isEmpty())
                continue;
            f.append(seq);
        }
    }
    if (doG) {
        for (auto it = fullGroups.constBegin(); it != fullGroups.constEnd(); ++it)
            if (it.value() == appid) g.append(it.key());
    }
    if (f.isEmpty() && g.isEmpty()) {
        if (why) *why = QStringLiteral("没有群/好友数据（好友库无有效好友记录）");
        return false;
    }

    const auto st = getPushState(appid);

    // 新批次：先 +1 批次号（上一批在飞的回调不再入账），再清旧失败名单/统计
    st->gen.fetch_add(1, std::memory_order_relaxed);
    st->okF.store(0);
    st->failF.store(0);
    st->okG.store(0);
    st->failG.store(0);
    resetPushFailState(st->appidStr);
    {
        QMutexLocker locker(&ts_m_failMutex);
        st->friendFails.clear();
        st->groupFails.clear();
    }

    {
        QMutexLocker lk(&st->mtx);
        st->friendStatus = f;
        st->groupStatus  = g;
    }
    st->totalF = f.size();
    st->totalG = g.size();
    st->status = StIdle;
    st->scheduledAt = QDateTime();
    st->startedAt = QDateTime();
    st->finishedAt = QDateTime();
    // 推送内容固定到本任务：显式传入的为准；「重新生成推送文件」没传就保留原内容，绝不拿右框去覆盖
    if (newText) st->text = *newText;
    else if (st->text.trimmed().isEmpty()) st->text = ui->textEdit->toPlainText();
    st->dirty.store(false, std::memory_order_relaxed);
    st->wantResume.store(false, std::memory_order_relaxed);
    return true;
}

// 启动某账号的发送线程（好友/群各一条；已有的待发列表为准）
void plts::startPushAccount(int appid)
{
    if (!g_botdb.contains(appid)) return;
    const auto st = getPushState(appid);

    bool hasF = false, hasG = false;
    {
        QMutexLocker lk(&st->mtx);
        for (int seq : std::as_const(st->friendStatus))
            if (seq != 0) { hasF = true; break; }
        for (const QString &gid : std::as_const(st->groupStatus))
            if (!gid.isEmpty()) { hasG = true; break; }
    }
    if (!hasF && !hasG) {
        st->status = StDone;
        st->finishedAt = QDateTime::currentDateTime();
        return;
    }

    st->status = StRunning;
    st->scheduledAt = QDateTime();
    st->wantResume.store(false, std::memory_order_relaxed);
    if (!st->startedAt.isValid())
        st->startedAt = QDateTime::currentDateTime();
    st->finishedAt = QDateTime();

    const int gen = st->gen.load(std::memory_order_relaxed);
    const int tok = st->runToken.fetch_add(1, std::memory_order_relaxed) + 1;
    const QString text = st->text;

    if (hasF) {
        st->activeRuns.fetch_add(1, std::memory_order_relaxed);
        QThread *th = QThread::create([st, gen, tok, text]() { runPushFriends(st, gen, tok, text); });
        connect(th, &QThread::finished, th, &QObject::deleteLater);
        th->start();
    }
    if (hasG) {
        st->activeRuns.fetch_add(1, std::memory_order_relaxed);
        QThread *th = QThread::create([st, gen, tok, text]() { runPushGroups(st, gen, tok, text); });
        connect(th, &QThread::finished, th, &QObject::deleteLater);
        th->start();
    }
}

bool plts::保存() {
    const auto states = allPushStates();
    for (const auto &st : states) {
        QList<int> fList;
        QList<QString> gList;
        {
            QMutexLocker lk(&st->mtx);
            fList = st->friendStatus;
            gList = st->groupStatus;
        }

        // 待发列表：只保存未完成的（seq != 0 / 非空）
        QList<int> pendingFriends;
        for (int seq : std::as_const(fList)) {
            if (seq != 0) pendingFriends.append(seq);
        }
        QList<QString> pendingGroups;
        for (const QString &gid : std::as_const(gList)) {
            if (!gid.isEmpty()) pendingGroups.append(gid);
        }

        // 好友列表
        QFile fFile(QStringLiteral("data/%1_f.bin").arg(st->appid));
        if (fFile.open(QIODevice::WriteOnly)) {
            QDataStream out(&fFile);
            out << pendingFriends; // 只写未完成的
            fFile.close();
        } else {
            return false;
        }

        // 群列表
        QFile gFile(QStringLiteral("data/%1_g.bin").arg(st->appid));
        if (gFile.open(QIODevice::WriteOnly)) {
            QDataStream out2(&gFile);
            out2 << pendingGroups;
            gFile.close();
        } else {
            return false;
        }
    }

    // ---- 任务列表本身也落盘（data/plts_tasks.json）：重开面板 / 重启后恢复表格行 ----
    // 含每行文本、状态、定时/开始/结束时间、总数与成功数（待发列表和失败名单在 *_f.bin / *_fail.txt）
    {
        QJsonArray tasksArr;
        for (const auto &st : states) {
            QJsonObject o;
            o.insert(QStringLiteral("appid"),  st->appid);
            o.insert(QStringLiteral("text"),   st->text);
            o.insert(QStringLiteral("status"), int(st->status));
            o.insert(QStringLiteral("sched"),    st->scheduledAt.isValid() ? st->scheduledAt.toString(Qt::ISODate) : QString());
            o.insert(QStringLiteral("started"),  st->startedAt.isValid()   ? st->startedAt.toString(Qt::ISODate)   : QString());
            o.insert(QStringLiteral("finished"), st->finishedAt.isValid()  ? st->finishedAt.toString(Qt::ISODate)  : QString());
            o.insert(QStringLiteral("totalF"), st->totalF);
            o.insert(QStringLiteral("totalG"), st->totalG);
            o.insert(QStringLiteral("okF"), st->okF.load());
            o.insert(QStringLiteral("okG"), st->okG.load());
            o.insert(QStringLiteral("resume"), st->wantResume.load());
            tasksArr.append(o);
        }
        QJsonObject root;
        root.insert(QStringLiteral("draft"), ui->textEdit ? ui->textEdit->toPlainText() : QString());
        root.insert(QStringLiteral("tasks"), tasksArr);
        QDir().mkpath(QStringLiteral("data"));
        QSaveFile sf(QStringLiteral("data/plts_tasks.json"));
        if (sf.open(QIODevice::WriteOnly)) {
            sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
            sf.commit();
        }
    }

    return true;
}

// 启动 / 重开面板：从 data/plts_tasks.json 恢复任务列表（含每行文本 / 状态 / 统计 / 定时）
// 没有 json（老版本留下的 *_f.bin / *_g.bin）时：把有待发的账号直接恢复成任务行
void plts::restoreTasks()
{
    QFile f(QStringLiteral("data/plts_tasks.json"));
    QJsonObject root;
    if (f.open(QIODevice::ReadOnly)) {
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
        f.close();
        if (pe.error == QJsonParseError::NoError && doc.isObject()) root = doc.object();
    }

    // 右框草稿：每次恢复都填回（重开面板时文本框是新建的空框）
    const QString draft = root.value(QStringLiteral("draft")).toString();
    if (!draft.isEmpty()) {
        m_loadingText = true;
        ui->textEdit->setPlainText(draft);
        m_loadingText = false;
    }

    // 内存里已有任务（重开面板）→ 不能用磁盘数据盖掉当前进度
    if (!allPushStates().isEmpty()) return;

    auto countPending = [](const QSharedPointer<PushAccountState> &st, int *pf, int *pg) {
        int f0 = 0, g0 = 0;
        QMutexLocker lk(&st->mtx);
        for (int seq : st->friendStatus) if (seq != 0) ++f0;
        for (const QString &gid : st->groupStatus) if (!gid.isEmpty()) ++g0;
        if (pf) *pf = f0;
        if (pg) *pg = g0;
    };

    const QJsonArray arr = root.value(QStringLiteral("tasks")).toArray();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        const QJsonObject o = v.toObject();
        const int appid = o.value(QStringLiteral("appid")).toInt();
        if (appid <= 0) continue;
        const int totalF0 = o.value(QStringLiteral("totalF")).toInt();
        const int totalG0 = o.value(QStringLiteral("totalG")).toInt();
        // 空任务行（删除过推送文件 / 建失败撤回）不恢复
        if (totalF0 <= 0 && totalG0 <= 0) continue;

        const auto st = getPushState(appid);
        st->text = o.value(QStringLiteral("text")).toString();
        st->status = o.value(QStringLiteral("status")).toInt();
        st->scheduledAt = QDateTime::fromString(o.value(QStringLiteral("sched")).toString(), Qt::ISODate);
        st->startedAt   = QDateTime::fromString(o.value(QStringLiteral("started")).toString(), Qt::ISODate);
        st->finishedAt  = QDateTime::fromString(o.value(QStringLiteral("finished")).toString(), Qt::ISODate);
        st->totalF = totalF0;
        st->totalG = totalG0;
        st->okF.store(o.value(QStringLiteral("okF")).toInt());
        st->okG.store(o.value(QStringLiteral("okG")).toInt());
        st->wantResume.store(o.value(QStringLiteral("resume")).toBool(), std::memory_order_relaxed);

        loadPushStateFromDisk(st);   // 待发列表 + 失败名单（失败计数以名单条数为准）

        int pf = 0, pg = 0;
        countPending(st, &pf, &pg);
        if (st->totalF < pf) st->totalF = pf;
        if (st->totalG < pg) st->totalG = pg;

        // 重启后发送线程已不在：原来「推送中」且还有剩余待发 → 置「已停止」并标记自动续跑
        // （tickTasks 里等该账号上线后自动接着推剩下的；没有剩余待发 → 直接算完成）
        if (st->status == StRunning) {
            if (pf + pg > 0) {
                st->status = StStopped;
                st->wantResume.store(true, std::memory_order_relaxed);
            } else {
                st->status = StDone;
            }
        }
        if (st->status == StWaiting && !st->scheduledAt.isValid())
            st->status = StStopped;
    }

    // 兼容旧数据：没有 json 时，扫 data/<appid>_f.bin / _g.bin 里有待发的账号
    if (allPushStates().isEmpty()) {
        const QStringList files = QDir(QStringLiteral("data")).entryList(
            QStringList{QStringLiteral("*_f.bin"), QStringLiteral("*_g.bin")}, QDir::Files);
        QSet<int> ids;
        for (const QString &fn : files) {
            const int id = fn.left(fn.size() - 6).toInt();   // 去掉 "_f.bin" / "_g.bin"
            if (id > 0) ids.insert(id);
        }
        QList<int> sorted = ids.values();
        std::sort(sorted.begin(), sorted.end());
        for (int id : sorted) {
            const auto st = getPushState(id);
            loadPushStateFromDisk(st);
            int pf = 0, pg = 0;
            countPending(st, &pf, &pg);
            if (pf + pg <= 0) {
                // 空文件：不留空行
                QMutexLocker locker(&g_pushStateMutex);
                g_pushStates.remove(id);
                g_pushStateOrder.removeAll(st);
                continue;
            }
            st->totalF = pf;
            st->totalG = pg;
            st->status = StIdle;
        }
    }
}

void plts::on_sctswj_2_clicked()
{
    refreshAccountList();
    // 表格选中了一行 → 只操作这一个机器人（右键该行来的）；没选中行 → 按「推送账号」勾选的
    QList<int> appids;
    const int sel = selectedAppid();
    if (sel > 0) appids.append(sel);
    else appids = checkedAppids();
    if (appids.isEmpty())
    {
        QMessageBox::warning(this,"生成失败","请先在「推送账号」里勾选要推送的账号（或在表格某行右键）");
        return;
    }
    if(!ui->checkBox_tsq->isChecked() && !ui->checkBox_tssl->isChecked())
    {
        QMessageBox::warning(this,"生成失败","推送群 或推送好友必须打勾一个");
        return ;
    }

    // 全量群先拷快照（避免遍历期间长期持锁）
    QHash<QString,int> fullGroups;
    {
        QMutexLocker locker(&chatPage->m_GMutex);
        fullGroups = chatPage->全量群;
    }

    QStringList okList, failList, busyList;
    int totalF = 0, totalG = 0;

    for (int appid : appids) {
        const auto st = getPushState(appid);
        if (st->status == StRunning || st->status == StWaiting) {
            busyList << botLabelOf(appid);
            continue;
        }
        QString why;
        if (prepareAccountData(appid, fullGroups, &why)) {
            okList << QStringLiteral("%1（群 %2 / 好友 %3）").arg(botLabelOf(appid)).arg(st->totalG).arg(st->totalF);
            totalF += st->totalF;
            totalG += st->totalG;
        } else {
            failList << QStringLiteral("%1：%2").arg(botLabelOf(appid), why);
        }
    }

    refreshTable();
    保存();

    if (okList.isEmpty()) {
        QString msg = QStringLiteral("没有生成任何推送文件。");
        if (!failList.isEmpty()) msg += QStringLiteral("\n") + failList.join('\n');
        if (!busyList.isEmpty()) msg += QStringLiteral("\n正在推送中（先停）：") + busyList.join(", ");
        QMessageBox::warning(this, "生成失败", msg);
        return;
    }

    QString msg = QStringLiteral("已生成 %1 个账号的推送任务：群 %2 条，好友 %3 条\n%4")
                      .arg(okList.size()).arg(totalG).arg(totalF).arg(okList.join('\n'));
    if (!failList.isEmpty()) msg += QStringLiteral("\n\n跳过：\n") + failList.join('\n');
    if (!busyList.isEmpty()) msg += QStringLiteral("\n\n正在推送中跳过：") + busyList.join(", ");
    msg += QStringLiteral("\n\n下一步：右键该行「开始 / 继续推送」或点底部「开始全部」（内容沿用该任务已固定的文本）。");
    QMessageBox::information(this, "生成完成", msg);
}

// ==================== 导入好友（CSV/TXT 的 openid 列）====================
namespace {

// 拆一行 CSV：支持 "..." 包裹（字段内可含逗号）、"" 转义
QStringList splitCsvLine(const QString &line)
{
    QStringList out;
    QString cur;
    bool inQuote = false;
    for (int i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (inQuote) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) { cur.append(QLatin1Char('"')); ++i; }
                else inQuote = false;
            } else {
                cur.append(c);
            }
        } else {
            if (c == QLatin1Char('"'))      inQuote = true;
            else if (c == QLatin1Char(',')) { out.append(cur); cur.clear(); }
            else                            cur.append(c);
        }
    }
    out.append(cur);
    return out;
}

// openid 只认 32 位十六进制（= 16 字节），与 BotDB 里的 key 口径一致
bool isOpenidHex(const QString &s)
{
    if (s.size() != 32) return false;
    for (const QChar &c : s) {
        const ushort u = c.unicode();
        const bool hex = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || (u >= 'A' && u <= 'F');
        if (!hex) return false;
    }
    return true;
}

} // namespace

void plts::on_drhy_clicked()
{
    if(ts_m_stopPush)
    {
        QMessageBox::warning(this,"已经在运行","正在群发中，先停止推送再导入");
        return;
    }
    if(!g_botdb.contains(g_appid))
    {
        QMessageBox::warning(this,"导入失败","请登录账号 自动打开数据库后再试试");
        return;
    }

    // ---- 当前账号是谁（必须让用户看清楚：导错账号不好删）----
    QString accName = QString("AppID %1").arg(g_appid);
    QString accDetail;
    for (const auto &acc : std::as_const(m_accounts)) {
        if (!acc) continue;
        if (acc->appid_int != g_appid) continue;
        accName = acc->nickname.isEmpty() ? acc->appid : acc->nickname;
        accDetail = QString("AppID：%1").arg(acc->appid);
        if (!acc->botqq.isEmpty()) accDetail += QString("    机器人QQ：%1").arg(acc->botqq);
        break;
    }

    // ---- 选文件 ----
    QString defDir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (defDir.isEmpty()) defDir = QDir::homePath();
    const QString path = QFileDialog::getOpenFileName(this, "选择要导入的好友文件（CSV/TXT）",
                                                      defDir,
                                                      "文本 / CSV (*.txt *.csv);;所有文件 (*.*)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this,"导入失败","文件打不开：\n" + path);
        return;
    }
    QString content = QString::fromUtf8(f.readAll());
    f.close();
    if (content.isEmpty()) {
        QMessageBox::warning(this,"导入失败","文件是空的");
        return;
    }

    // ---- 切行（吃掉 BOM / CR）----
    QStringList lines = content.split(QLatin1Char('\n'));
    for (QString &l : lines) {
        if (l.endsWith(QLatin1Char('\r'))) l.chop(1);
    }
    if (!lines.isEmpty() && lines.first().startsWith(QChar(0xFEFF)))
        lines[0].remove(0, 1);

    // ---- 找 openid 列：先按表头找（优先 openid；旧文件只有 union_openid 列时兜底用它），
    //      没有表头就从左往右猜第一个十六进制列 ----
    int col = -1;
    int startLine = 0;
    for (int i = 0; i < qMin(lines.size(), 5) && col < 0; ++i) {
        const QStringList fields = splitCsvLine(lines.at(i));
        int unionCol = -1;
        for (int c = 0; c < fields.size(); ++c) {
            const QString h = fields.at(c).trimmed().toLower();
            if (h == "openid") { col = c; startLine = i + 1; break; }
            if (h == "union_openid" && unionCol < 0) unionCol = c;
        }
        if (col < 0 && unionCol >= 0) { col = unionCol; startLine = i + 1; }
    }
    if (col < 0) {
        // 没有表头：取第一个非空行里最靠左的十六进制列（openid 列）
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).trimmed().isEmpty()) continue;
            const QStringList fields = splitCsvLine(lines.at(i));
            for (int c = 0; c < fields.size(); ++c) {
                if (isOpenidHex(fields.at(c).trimmed())) { col = c; break; }
            }
            if (col >= 0) { startLine = i; break; }
        }
    }
    if (col < 0) {
        QMessageBox::warning(this,"导入失败","没找到 openid 列（文件里没有任何 32 位十六进制的 ID）");
        return;
    }

    // ---- 收集 openid（去重、跳过无效行）----
    QStringList ids;
    QStringList invalidSamples;
    QSet<QString> seen;
    int dataRows = 0;
    int dupRows = 0;
    for (int i = startLine; i < lines.size(); ++i) {
        if (lines.at(i).trimmed().isEmpty()) continue;
        ++dataRows;
        const QStringList fields = splitCsvLine(lines.at(i));
        const QString id = (col < fields.size()) ? fields.at(col).trimmed().toUpper() : QString();
        if (!isOpenidHex(id)) {
            if (invalidSamples.size() < 5)
                invalidSamples.append(QString("第 %1 行：%2").arg(i + 1).arg(lines.at(i).trimmed().left(60)));
            continue;
        }
        if (seen.contains(id)) { ++dupRows; continue; }
        seen.insert(id);
        ids.append(id);
    }

    if (ids.isEmpty()) {
        QMessageBox::warning(this,"导入失败",
            QString("没有一条有效 openid\n（共 %1 行数据，全部无效或为空）").arg(dataRows));
        return;
    }

    // ---- 二次确认：账号 + 数量 + 不可撤销提示，默认按钮是「取消」----
    QString info = QString("%1\n%2\n\n"
                           "文件：%3\n"
                           "有效 openid：%4 条（原始 %5 行，重复 %6 行）")
                       .arg(accName, accDetail.isEmpty() ? QString() : accDetail)
                       .arg(QDir::toNativeSeparators(path))
                       .arg(ids.size()).arg(dataRows).arg(dupRows);
    if (!invalidSamples.isEmpty()) {
        info += "\n\n以下行没有导入（不是 32 位十六进制）：\n" + invalidSamples.join('\n');
        if (dataRows > ids.size() + dupRows)
            info += "\n……共 " + QString::number(dataRows - ids.size() - dupRows) + " 行无效";
    }
    info += "\n\n⚠ 导入后会直接写进这个账号的好友库，**不好单独删掉**。\n"
            "请再核对一次上面的 AppID / 账号是否就是要导入的那个。";

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("确认导入好友");
    box.setText("即将导入好友到：" + accName);
    box.setInformativeText(info);
    QPushButton *okBtn = box.addButton("确认导入到该账号", QMessageBox::AcceptRole);
    QPushButton *noBtn = box.addButton("取消", QMessageBox::RejectRole);
    box.setDefaultButton(noBtn);      // 默认落在「取消」，防手滑回车
    box.exec();
    if (box.clickedButton() != okBtn) return;

    // ---- 真正写库（整批一个事务：要么全进，要么全不进）----
    QApplication::setOverrideCursor(Qt::WaitCursor);
    int newCount = 0, alreadyCount = 0;
    QStringList invalid;
    const int ret = g_botdb[g_appid]->batchImportFriends(ids, BotDB::nowMinutes(),
                                                         &newCount, &alreadyCount, &invalid);
    QApplication::restoreOverrideCursor();

    if (ret < 0) {
        QMessageBox::critical(this,"导入失败",
            "写数据库失败了（整批已回滚，一条都没进去）。\n请确认账号已登录后重试。");
        return;
    }

    QString done = QString("导入完成\n\n新增好友：%1\n已经是好友（跳过）：%2").arg(newCount).arg(alreadyCount);
    if (!invalid.isEmpty()) done += QString("\n无效 openid：%1").arg(invalid.size());
    done += "\n\n下一步：勾选「推送私聊」→ 在推送账号列表右键「生成推送文件」→ 再右键「开始 / 继续推送」。";
    QMessageBox::information(this, "导入完成", done);
}

// 删除失败好友：按失败名单把「已注销 / 无好友关系」的成员从好友库删掉
// （网络错误这类临时失败不删，只留在名单里）
void plts::on_scsbshy_clicked()
{
    if (ts_m_stopPush) {
        QMessageBox::warning(this, "推送中", "先停止推送（等发完）再删失败好友，避免名单还在写入");
        return;
    }
    if (!g_botdb.contains(g_appid)) {
        QMessageBox::warning(this, "删除失败", "请登录账号 自动打开数据库后再试试");
        return;
    }
    const QString appidStr = QString::number(g_appid);
    const auto st = getPushState(g_appid);

    // 以磁盘上的失败名单为准（重启后内存是空的）
    loadPushFailFile(st->friendFails, appidStr, true);

    QList<PushFailItem> dead;
    {
        QMutexLocker locker(&ts_m_failMutex);
        for (const PushFailItem &it : std::as_const(st->friendFails)) {
            if (it.kind == QStringLiteral("dead") && it.seq > 0)
                dead.append(it);
        }
    }
    if (dead.isEmpty()) {
        QMessageBox::information(this, "没有可删除的好友",
            "当前账号没有「已注销 / 无好友关系」类的失败记录。\n"
            "（网络错误 302 / 超时这类临时失败只计数，不会删好友）");
        return;
    }

    QString info = QString("当前账号：AppID %1\n将删除 %2 个确定失败的好友（已注销 / 无好友关系）：\n")
                       .arg(g_appid).arg(dead.size());
    const int showN = qMin(dead.size(), 12);
    for (int i = 0; i < showN; ++i)
        info += QString("  #%1 %2　%3\n").arg(dead.at(i).seq).arg(dead.at(i).openid, dead.at(i).reason);
    if (dead.size() > showN) info += QString("  …… 还有 %1 个\n").arg(dead.size() - showN);
    info += "\n会从好友库（BotDB.friends）里移除，删了不可恢复。";

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("确认删除失败好友");
    box.setText(QString("从当前账号删除 %1 个失败好友？").arg(dead.size()));
    box.setInformativeText(info);
    QPushButton *okBtn = box.addButton("确认删除", QMessageBox::AcceptRole);
    QPushButton *noBtn = box.addButton("取消", QMessageBox::RejectRole);
    box.setDefaultButton(noBtn);      // 默认落在「取消」，防手滑回车
    box.exec();
    if (box.clickedButton() != okBtn) return;

    auto *db = g_botdb[g_appid];
    QSet<int> removedSeqs;
    int failed = 0;
    for (const PushFailItem &it : std::as_const(dead)) {
        if (db->removeFriend(static_cast<uint32_t>(it.seq)))
            removedSeqs.insert(it.seq);
        else
            ++failed;
    }

    int remainCount = 0;
    {
        QMutexLocker locker(&ts_m_failMutex);
        QList<PushFailItem> remain;
        for (const PushFailItem &it : std::as_const(st->friendFails)) {
            if (removedSeqs.contains(it.seq)) continue;   // 删成功的不再留在名单里
            remain.append(it);
        }
        st->friendFails = remain;
        remainCount = remain.size();
        rewritePushFailFile(appidStr, true, st->friendFails);
    }
    st->failF.store(remainCount);

    QMessageBox::information(this, "删除完成",
        QString("已从好友库删除：%1 个\n删除失败（保留在名单里）：%2 个\n名单剩余：%3 条")
            .arg(removedSeqs.size()).arg(failed).arg(remainCount));
}

// 删除推送文件：清掉勾选账号（没勾就用选中行；都没有就全部未在跑的账号）的待发数据和文件
void plts::on_sctswj_clicked(bool checked)
{
    Q_UNUSED(checked);
    refreshAccountList();
    // 表格选中了一行 → 只删这一个；没选中行 → 删勾选的；都没勾 → 删全部未在跑的
    QList<int> appids;
    const int selDel = selectedAppid();
    if (selDel > 0) {
        appids.append(selDel);
    } else {
        appids = checkedAppids();
        if (appids.isEmpty()) {
            for (const auto &st : allPushStates())
                appids.append(st->appid);
        }
    }
    if (appids.isEmpty()) {
        QMessageBox::information(this, "没有可删的推送任务", "表格里还没有推送任务。");
        return;
    }

    int removed = 0, busy = 0;
    for (int appid : appids) {
        const auto st = getPushState(appid);
        if (st->status == StRunning || st->status == StWaiting) {
            ++busy;
            continue;
        }
        // 作废在飞态 + 清盘
        st->gen.fetch_add(1, std::memory_order_relaxed);
        st->runToken.fetch_add(1, std::memory_order_relaxed);
        QFile::remove(QStringLiteral("data/%1_f.bin").arg(appid));
        QFile::remove(QStringLiteral("data/%1_g.bin").arg(appid));
        {
            QMutexLocker lk(&st->mtx);
            st->friendStatus.clear();
            st->groupStatus.clear();
        }
        {
            QMutexLocker locker(&ts_m_failMutex);
            st->friendFails.clear();
            st->groupFails.clear();
        }
        resetPushFailState(QString::number(appid));
        st->okF.store(0); st->failF.store(0);
        st->okG.store(0); st->failG.store(0);
        st->totalF = 0; st->totalG = 0;
        st->status = StIdle;
        st->wantResume.store(false, std::memory_order_relaxed);
        st->scheduledAt = QDateTime();
        st->startedAt = QDateTime();
        st->finishedAt = QDateTime();
        ++removed;
    }

    refreshTable();
    保存();
    QMessageBox::information(this, "删除完成",
        QString("已清除 %1 个账号的推送任务。").arg(removed)
        + (busy > 0 ? QString("\n跳过正在推送/定时等待的账号：%1 个（先停止再删）").arg(busy) : QString()));
}

// 停一个任务（右键「停止推送」/「停止全部」共用）
static bool stopPushState(const QSharedPointer<PushAccountState> &st)
{
    if (!st) return false;
    if (st->status != StRunning && st->status != StWaiting) return false;
    st->runToken.fetch_add(1, std::memory_order_relaxed);   // 在飞线程看到不一致就退
    st->wantResume.store(false, std::memory_order_relaxed); // 手动停止 → 不再自动续跑
    if (st->status == StWaiting) st->scheduledAt = QDateTime();
    st->status = StStopped;
    st->finishedAt = QDateTime::currentDateTime();
    return true;
}

// 右键「停止推送」：只停当前选中行（右键菜单已把该行设为当前行）
void plts::on_tzts_clicked(bool checked)
{
    Q_UNUSED(checked);
    const int sel = selectedAppid();
    if (sel > 0) stopPushState(getPushState(sel));

    tickTasks();
    refreshTable();
    保存();
}

// 底部「停止全部」：停掉所有在跑 / 等定时的任务（不受当前选中行影响）
void plts::onStopAll()
{
    int stoppedCount = 0;
    for (const auto &st : allPushStates())
        if (stopPushState(st)) ++stoppedCount;

    tickTasks();
    refreshTable();
    保存();

    if (stoppedCount > 0)
        QMessageBox::information(this, "停止全部",
            QStringLiteral("已停止 %1 个任务（待发保留，之后右键该行「开始 / 继续推送」可续发）。").arg(stoppedCount));
    else
        QMessageBox::information(this, "停止全部", QStringLiteral("当前没有正在推送 / 等定时的任务。"));
}

// 右键「强制开始推送」：忽略定时时间，立刻开始该行（只对「等待定时」的行显示/有效）
void plts::forceStartRow(int appid)
{
    const auto st = getPushState(appid);
    if (!st) return;
    const QString label = botLabelOf(appid);

    if (st->status != StWaiting) {
        QMessageBox::information(this, "强制开始", QStringLiteral("%1 当前不在「等待定时」状态，无需强制开始。").arg(label));
        return;
    }
    if (pendingOf(st) == 0) {
        QMessageBox::warning(this, "强制开始", QStringLiteral("%1 没有待发任务（已推完/已删除）。").arg(label));
        return;
    }
    QQBotClient *bot = m_botClients.value(appid, nullptr);
    if (!bot || !bot->isOnline() || !g_botdb.contains(appid)) {
        QMessageBox::warning(this, "强制开始", QStringLiteral("%1 未登录/离线，无法强制开始（定时仍保留）。").arg(label));
        return;
    }

    st->scheduledAt = QDateTime();   // 丢掉定时，startPushAccount 会置 StRunning
    startPushAccount(appid);

    tickTasks();
    refreshTable();
    保存();
}

// 开始/继续指定任务行：逐行判断状态、待发、文本、账号在线 → 立即开推或排定时
void plts::startTaskRows(const QList<int> &appids)
{
    if (appids.isEmpty()) return;

    // 定时目标时间（勾了「定时开始」才算；带日期，须晚于当前时间）
    QDateTime target;
    if (m_dsks->isChecked()) {
        target = m_dsksTime->dateTime();
        const QDateTime now = QDateTime::currentDateTime();
        if (target <= now) {
            QMessageBox::warning(this, "开始失败",
                QStringLiteral("定时时间 %1 已经过去了，请改到当前时间（%2）之后")
                    .arg(target.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                         now.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))));
            return;
        }
    }

    QStringList startedList, scheduledList, skippedList, failList;

    for (int appid : appids) {
        const auto st = getPushState(appid);
        const QString label = botLabelOf(appid);

        // 一个机器人同时只能有一个在「执行」（推送中 / 定时等待）
        if (st->status == StRunning || st->status == StWaiting) {
            skippedList << QStringLiteral("%1 %2").arg(label, st->status == StRunning ? "已经在推送中" : "已经在等定时");
            continue;
        }
        if (pendingOf(st) == 0) {
            failList << QStringLiteral("%1：没有待发任务（已推完/已删除），要重推请右键「重新生成推送文件」").arg(label);
            continue;
        }
        // 每行只用自己固定好的文本（st->text）；绝不拿右框内容顶替，避免全部任务发同一篇
        if (st->text.trimmed().isEmpty()) {
            failList << QStringLiteral("%1：该任务推送内容为空，请重新「添加到推送列表」").arg(label);
            continue;
        }

        if (target.isValid()) {
            st->scheduledAt = target;
            st->status = StWaiting;
            scheduledList << QStringLiteral("%1（%2）").arg(label, target.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
        } else {
            QQBotClient *bot = m_botClients.value(appid, nullptr);
            if (!bot || !bot->isOnline()) {
                failList << QStringLiteral("%1：未登录/离线").arg(label);
                continue;
            }
            startPushAccount(appid);
            startedList << label;
        }
    }

    tickTasks();
    refreshTable();
    保存();

    if (startedList.isEmpty() && scheduledList.isEmpty()) {
        QString msg = QStringLiteral("没有任务开始推送。");
        if (!skippedList.isEmpty()) msg += QStringLiteral("\n") + skippedList.join('\n');
        if (!failList.isEmpty())    msg += QStringLiteral("\n") + failList.join('\n');
        QMessageBox::warning(this, "开始失败", msg);
        return;
    }

    QString msg;
    if (!startedList.isEmpty())
        msg += QStringLiteral("已开始推送 %1 个任务：\n%2").arg(startedList.size()).arg(startedList.join('\n'));
    if (!scheduledList.isEmpty()) {
        if (!msg.isEmpty()) msg += QStringLiteral("\n\n");
        msg += QStringLiteral("已定时 %1 个任务，到点自动开始：\n%2").arg(scheduledList.size()).arg(scheduledList.join('\n'));
    }
    if (!skippedList.isEmpty()) msg += QStringLiteral("\n\n跳过：\n") + skippedList.join('\n');
    if (!failList.isEmpty())    msg += QStringLiteral("\n\n失败：\n") + failList.join('\n');
    QMessageBox::information(this, "推送任务", msg);
}

// 右键「开始 / 继续推送」：只推当前选中行（右键菜单已把该行设为当前行）
void plts::on_ksts_clicked(bool checked)
{
    Q_UNUSED(checked);
    const int sel = selectedAppid();
    if (sel <= 0) {
        QMessageBox::warning(this, "开始失败", "请先在任务表格的某一行上右键 →「开始 / 继续推送」");
        return;
    }
    startTaskRows(QList<int>{sel});
}

// 底部「开始全部」：列表里所有还有待发的任务各自按自己固定好的内容开始（已完成的行不会重推）
void plts::onStartAll()
{
    const auto states = allPushStates();
    if (states.isEmpty()) {
        QMessageBox::information(this, "开始全部", "任务列表还是空的：先在「推送账号」勾选账号 → 输入推送内容 → 点「添加到推送列表」。");
        return;
    }
    QList<int> ids;
    for (const auto &st : states) {
        if (st->status == StRunning || st->status == StWaiting) continue;   // 已在跑/等定时的跳过
        if (pendingOf(st) <= 0) continue;                                     // 已完成 / 没待发的历史任务不重推
        ids.append(st->appid);
    }
    if (ids.isEmpty()) {
        QMessageBox::information(this, "开始全部",
            "列表里没有可开始的任务（都已发完或还没生成待发）。\n要重推某一行：右键它「重新生成推送文件」再开始。");
        return;
    }
    startTaskRows(ids);
}

// 底部「添加到推送列表」：勾选账号 + 右侧当前文本 → 为每个账号固定一条任务（内容 + 待发文件落盘）
void plts::onAddToPushList()
{
    refreshAccountList();
    const QList<int> appids = checkedAppids();
    if (appids.isEmpty()) {
        QMessageBox::warning(this, "添加失败", "请先在「推送账号」里勾选要推送的账号");
        return;
    }
    if (!ui->checkBox_tsq->isChecked() && !ui->checkBox_tssl->isChecked()) {
        QMessageBox::warning(this, "添加失败", "推送群 或 推送私聊 至少要勾选一个");
        return;
    }

    // 推送内容必须在添加时就有：固定到每个任务里（之后右框怎么改都不影响已添加的任务）
    const QString text = ui->textEdit->toPlainText();
    if (text.trimmed().isEmpty()) {
        QMessageBox::warning(this, "添加失败",
            "推送内容为空：请先在右侧文本框输入要推送的内容，再点「添加到推送列表」。");
        return;
    }

    // 全量群先拷快照（避免遍历期间长期持锁）
    QHash<QString,int> fullGroups;
    {
        QMutexLocker locker(&chatPage->m_GMutex);
        fullGroups = chatPage->全量群;
    }

    // 已在列表里的账号（未在跑）再添加 = 重置该任务：待发重新生成、进度清零、内容换成当前输入 → 先确认
    QStringList resetList, skipList, okList, failList;
    for (int appid : appids) {
        bool exists = false;
        {
            QMutexLocker locker(&g_pushStateMutex);
            exists = g_pushStates.contains(appid);
        }
        if (!exists) continue;
        const auto st = getPushState(appid);
        if (st->status == StRunning || st->status == StWaiting) {
            skipList << QStringLiteral("%1（正在推送 / 等定时）").arg(botLabelOf(appid));
            continue;
        }
        resetList << botLabelOf(appid);
    }
    if (!resetList.isEmpty()) {
        const auto r = QMessageBox::question(this, "重置已有任务",
            QStringLiteral("以下账号已经在推送列表里：\n%1\n\n继续会用右侧文本重新生成它们的待发列表"
                           "（发送进度清零，已经发过的会重发）。确定继续？").arg(resetList.join('\n')),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (r != QMessageBox::Yes)
            return;
    }

    for (int appid : appids) {
        const QString label = botLabelOf(appid);
        // 正在推送 / 等定时的跳过（已在上面 skipList 记过），别动它的待发数据
        {
            bool exists = false;
            {
                QMutexLocker locker(&g_pushStateMutex);
                exists = g_pushStates.contains(appid);
            }
            if (exists) {
                const auto st0 = getPushState(appid);
                if (st0->status == StRunning || st0->status == StWaiting)
                    continue;
            }
        }
        QString why;
        if (prepareAccountData(appid, fullGroups, &why, &text)) {
            const auto st = getPushState(appid);
            okList << QStringLiteral("%1（群 %2 / 好友 %3）").arg(label).arg(st->totalG).arg(st->totalF);
        } else {
            failList << QStringLiteral("%1：%2").arg(label, why);
        }
    }

    refreshTable();
    保存();

    if (okList.isEmpty()) {
        QString msg = QStringLiteral("没有添加到推送列表。");
        if (!skipList.isEmpty()) msg += QStringLiteral("\n") + skipList.join('\n');
        if (!failList.isEmpty()) msg += QStringLiteral("\n") + failList.join('\n');
        QMessageBox::warning(this, "添加失败", msg);
        return;
    }

    QString msg = QStringLiteral("已添加 %1 个任务到推送列表（内容已固定为本次输入，并存入本地 data/plts_tasks.json）：\n%2")
                      .arg(okList.size()).arg(okList.join('\n'));
    if (!skipList.isEmpty()) msg += QStringLiteral("\n\n跳过：\n") + skipList.join('\n');
    if (!failList.isEmpty()) msg += QStringLiteral("\n\n失败：\n") + failList.join('\n');
    msg += QStringLiteral("\n\n下一步：点底部「开始全部」或右键该行「开始 / 继续推送」（各任务发各自固定好的内容）。\n"
                          "要给另一个机器人不同内容：直接改右框文本 → 勾选它 → 再点「添加到推送列表」。");
    QMessageBox::information(this, "添加到推送列表", msg);
}
