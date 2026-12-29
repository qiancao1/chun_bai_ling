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

#include "global.h"
#include <QWaitCondition>   // AI 插件工具调用的发送拦截：等被扣下的消息（见 global.h）
#include <QSharedPointer>   // gate 表存 shared_ptr（QWaitCondition 不可拷贝）
#include <QMessageBox>
#include <qtcpserver.h>
#include <QNetworkReply>
#include "chatpage.h"
#include "pluginmarket.h"
#include "plugininstaller.h"   // 市场安装：下载 + 解压 + 加载
#include "ailog.h"             // AI 长期日志（#日志长度 / #清空日志）
#include "netmanager.h"
#include "mainwindow.h"
#include <QHostInfo>
#include <QThreadPool>
#include <QThread>
#include <QDateTime>
#include <QTime>      // AI 日志环形缓冲要打 HH:mm:ss
#include <QMutex>
#include <algorithm>   // std::sort（指令整理排版按字数排序）
#include "qq_bind_login.h"


std::function<bool(int, int, const QString &, const QString &, const QString &, const QString &)>
    g_aiQqRouter;

namespace {
struct AiQqOwnBox {
    QMutex      mtx;
    int         appid = 0;
    QStringList ids;
};
AiQqOwnBox &aiQqOwn() { static AiQqOwnBox b; return b; }
}

void aiQqOwnSet(int appid, const QStringList &ids, bool owned)
{
    AiQqOwnBox &b = aiQqOwn();
    QMutexLocker l(&b.mtx);
    if (!owned || appid <= 0) {
        b.appid = 0;
        b.ids.clear();
        return;
    }
    b.appid = appid;
    b.ids.clear();
    for (const QString &id : ids)
        if (!id.trimmed().isEmpty()) b.ids << id.trimmed();
}

bool aiQqOwnMatch(int appid, int type, const QString &openid)
{
    // type=2 私聊（openid = 对方 openid），type=0 群（openid = 群 group_openid；
    // botnomsg 收到群消息时传进来的第 3 参就是它）。频道 1/3 不接。
    if (type != 0 && type != 2) return false;
    AiQqOwnBox &b = aiQqOwn();
    QMutexLocker l(&b.mtx);
    if (b.appid <= 0 || b.ids.isEmpty() || appid != b.appid) return false;
    for (const QString &id : std::as_const(b.ids))
        if (id.compare(openid, Qt::CaseInsensitive) == 0) return true;
    return false;
}

bool 框架退出=false;
bool g_restartRequested=false;
int miaomiao32=0;
int miaomiao=0;
QString wuqx= "#无权限⚡\n"
               ">机器人需要是管理员才能执行当前命令呢\n"
               ">请将机器人添加到管理员列表后再试试\n"
               ">如果已经是管理员 请艾特一次机器人后在试试\n"
               "**注意：得开启机器人接收全部信息,艾特机器人才有效果**\n"
               "\n---\n\n"
               "具体教程：\n>1.点击机器人头像\n>2.点击右上角设置\n>3.机器人可获得群聊信息 改为 获取全部信息\n\n"
               "**注意本操作只能群主设置 并且QQ版本不能过低**";

QString g_neiw;
bool g_upload_calc_hash = true;
QString g_currency_name = QStringLiteral("铃铛");
qint64 g_points_per_ad = 1000;

bool g_msg_time_stat = false;
Global::Global() {}

int mapTypeToTabIndex(int type)
{
    switch (type) {
    case 0:
         return 1;
    case 1:
        return 2;
    case 2:
        return 3;
    case 3:
        return 4;
    case 18: //有人申请加群
        return 1;
    case 19: //管理员更变 日志添加到 群里面
        return 1;
    case 20: //机器人群管权限调整
        return 1;
    case 4: //群主动修改
        return 1;
    case 5: //私聊主动修改
        return 3;
    default:
        return 0;
    }
}
QPair<int, QString> splitWrappedMsgId(const QString &wrapped, int expectType);   // 定义在 core/api2.cpp
QMap<QString, QTimer*> m_openidTimers;  // 只能由主线程访问

// ================== AI 插件工具调用：发送拦截（说明见 global.h） ==================
// 一张进程内的「拦截表」：AI 调插件前登记一个 token 并把 msgid 打上标记，
// 插件往出发消息时在发送入口被认出、扣在这里 —— 消息**不会**真的 POST 到平台。
// 唤醒走 QWaitCondition（不是空转轮询）：拦截线程 append 完就 wakeAll。
// ⚠ 存 QSharedPointer：QWaitCondition 不可拷贝，QHash::insert 要求 value 可拷贝。
namespace {
struct ToolGate {
    QStringList    texts;         // 扣下来的所有正文（按到达顺序）
    qint64         lastMs = 0;    // 最后一条到达的毫秒时间戳（判「静默」用）
    QWaitCondition cond;          // 有新内容 / 要收工 → 唤醒等待方
};
QMutex                              g_toolGateMutex;
QHash<int, QSharedPointer<ToolGate>> g_toolGates;
int                                 g_toolGateNext = 0;   // 自增 token（永不复用）
}

int toolGateBegin()
{
    QMutexLocker lk(&g_toolGateMutex);
    const int token = ++g_toolGateNext;
    g_toolGates.insert(token, QSharedPointer<ToolGate>::create());
    return token;
}

void toolGateEnd(int token)
{
    if (token <= 0) return;
    QMutexLocker lk(&g_toolGateMutex);
    auto it = g_toolGates.find(token);
    if (it != g_toolGates.end()) {
        it.value()->cond.wakeAll();   // 叫醒可能还在等的线程（它会看到表里没自己了 → 直接返回）
        g_toolGates.erase(it);
    }
}

QString toolGateMsgId(int token, const QString &realMsgId)
{
    // 负数下标：splitWrappedMsgId 解析出来 < 0，所有「按 index 改日志」的分支都会跳过，
    // 但真实 msgid 还在第二个 '|' 之后，插件想用照样能用。
    if (token <= 0) return realMsgId;
    return QStringLiteral("|-%1|%2").arg(token).arg(realMsgId);
}

int toolGateTokenFromMsgId(const QString &msgid)
{
    // 形如 "|-12|xxxx" → 12。不是这个格式一律 0（照常发送）。
    if (!msgid.startsWith(QLatin1String("|-"))) return 0;
    const int bar = msgid.indexOf(QLatin1Char('|'), 2);
    if (bar <= 2) return 0;
    bool ok = false;
    const int token = msgid.mid(2, bar - 2).toInt(&ok);
    return (ok && token > 0) ? token : 0;
}

// 发送入口调：命中就返回 true（调用方当发送成功，直接 return，不真发）。
bool toolGateIntercept(int token, const QString &text)
{
    if (token <= 0 || text.isEmpty()) return false;
    QMutexLocker lk(&g_toolGateMutex);
    auto it = g_toolGates.find(token);
    if (it == g_toolGates.end()) return false;   // token 早过期（插件延迟发）→ 让它正常发出去
    ToolGate *g = it.value().data();
    g->texts.append(text);
    g->lastMs = QDateTime::currentMSecsSinceEpoch();
    g->cond.wakeAll();                           // 叫醒在等的 AI 线程
    return true;
}

// 等被扣下来的话：
//   收到第一条之后不立刻走 —— 插件常常连发好几条（分段/多图），
//   所以再等 quietMs 的「静默」才认为说完了；总时长上限 waitMs。
QStringList toolGateWait(int token, int waitMs, int quietMs)
{
    if (token <= 0) return QStringList();
    if (waitMs <= 0) waitMs = 10000;
    if (quietMs < 0) quietMs = 0;

    const qint64 start = QDateTime::currentMSecsSinceEpoch();
    QMutexLocker lk(&g_toolGateMutex);

    for (;;) {
        // ⚠ 必须持一份 shared_ptr：等待期间 toolGateEnd 可能把条目 erase 掉，
        //    只拿裸指针的话 QWaitCondition 会被析构，而我们正睡在它身上（未定义行为）。
        QSharedPointer<ToolGate> g;
        {
            auto it = g_toolGates.find(token);
            if (it == g_toolGates.end()) return QStringList();   // 被 toolGateEnd 收走了
            g = it.value();
        }

        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 elapsed = now - start;

        if (!g->texts.isEmpty() && now - g->lastMs >= quietMs)
            return g->texts;                                  // 说完了（静默够久）
        if (elapsed >= waitMs)
            return g->texts;                                  // 到点（可能一条都没有）

        // 睡到「下一个该判断的时刻」：静默窗口到期 or 总超时，取近的那个
        qint64 slice = waitMs - elapsed;
        if (!g->texts.isEmpty())
            slice = qMin(slice, quietMs - (now - g->lastMs));
        if (slice <= 0) slice = 1;
        g->cond.wait(&g_toolGateMutex, static_cast<unsigned long>(slice));
        if (框架退出) {                                       // 正在退出：别拖着线程池
            auto it2 = g_toolGates.find(token);
            return (it2 == g_toolGates.end()) ? QStringList() : it2.value()->texts;
        }
    }
}

// ================== 插件测试（插件页「测试插件」按钮）：发送拦截 ==================
// 与上面的 toolGate 完全独立：那边是「AI 调插件、一条指令一个 token」，
// 这边是「整台插件在测、一条指令一个序号」，可以同时在跑。
// 表很小（一次测试几十条），加锁开销可以忽略；只有 Active() 走原子变量（发送入口每次都问）。
namespace {
struct PluginTestCtx {
    QString                  uuid;      // 正在测试的插件（空 = 没在测）
    int                      seq = -1;  // 当前正在测第几条（插件没回传 msgid 时按它归属）
    QHash<int, QStringList>  texts;     // 序号 → 被扣下的正文（按到达顺序）
    int                      total = 0; // 累计扣下多少条
};
QMutex       g_pluginTestMutex;
PluginTestCtx g_pluginTest;
QAtomicInt   g_pluginTestOn(0);         // 快判：发送入口每次都问，别为它抢锁
}

bool pluginTestActive()
{
    return g_pluginTestOn.loadAcquire() != 0;
}

void pluginTestBegin(const QString &uuid)
{
    QMutexLocker lk(&g_pluginTestMutex);
    g_pluginTest = PluginTestCtx();
    g_pluginTest.uuid = uuid;
    g_pluginTestOn.storeRelease(uuid.isEmpty() ? 0 : 1);
}

void pluginTestEnd()
{
    g_pluginTestOn.storeRelease(0);      // 先关闸，再清表（中间进来的那一条不管了）
    QMutexLocker lk(&g_pluginTestMutex);
    g_pluginTest = PluginTestCtx();
}

void pluginTestSetSeq(int seq)
{
    QMutexLocker lk(&g_pluginTestMutex);
    g_pluginTest.seq = seq;
}

int pluginTestCurrentSeq()
{
    QMutexLocker lk(&g_pluginTestMutex);
    return g_pluginTest.seq;
}

QString pluginTestMsgId(int seq, const QString &realMsgId)
{
    // "|T3|真实id"：splitWrappedMsgId 把 "T3".toInt() 解成 -1 → 下标负数 →
    // 所有「按 index 改日志 / 并进入站那条」的分支自动跳过；真实 msgid 仍在第二个 '|' 之后。
    return QStringLiteral("|T%1|%2").arg(seq).arg(realMsgId);
}

// "|T3|xxx" → 3；不是这个格式 → -1
static int pluginTestSeqFromMsgId(const QString &msgid)
{
    if (!msgid.startsWith(QLatin1String("|T"))) return -1;
    const int bar = msgid.indexOf(QLatin1Char('|'), 2);
    if (bar <= 2) return -1;
    bool ok = false;
    const int seq = msgid.mid(2, bar - 2).toInt(&ok);
    return ok ? seq : -1;
}

bool pluginTestIntercept(const QString &uuid, const QString &msgid, const QString &text)
{
    QMutexLocker lk(&g_pluginTestMutex);
    if (g_pluginTest.uuid.isEmpty()) return false;
    // 只拦「正在测试的那个插件」：别的插件（含框架自己的定时推送）照常发，别误吞。
    if (uuid != g_pluginTest.uuid) return false;

    // 归属：msgid 里带 |T<序号>| 就用它（最准）；插件把 msgid 换掉/丢了 → 落到当前正在测的那条。
    int seq = pluginTestSeqFromMsgId(msgid);
    if (seq < 0) seq = g_pluginTest.seq;

    g_pluginTest.texts[seq].append(text.isEmpty() ? QStringLiteral("（空文本）") : text);
    ++g_pluginTest.total;
    return true;
}

QStringList pluginTestTakeTexts(int seq)
{
    QMutexLocker lk(&g_pluginTestMutex);
    auto it = g_pluginTest.texts.find(seq);
    if (it == g_pluginTest.texts.end()) return QStringList();
    const QStringList out = it.value();
    g_pluginTest.texts.erase(it);   // 取完就清：同一条指令只汇总一次
    return out;
}

int pluginTestInterceptedCount()
{
    QMutexLocker lk(&g_pluginTestMutex);
    return g_pluginTest.total;
}

// 被动回复（带 msgid）限速：**按 bucket（= appid）分桶**，每桶一条独立的时间片队列。
//   · 桶内串行、跨桶完全并行 —— 腾讯的额度是按机器人号算的，10 个号本该有 10 份 60 条/秒，
//     合成一个全局队列等于把总量焊死在 60 条/秒（批量推送 1000 个群要 16 秒，怎么加线程都没用）。
//   · 单桶仍按 perSec 串行：总量受限后，任何单个群也不可能超 100 条/秒（官方上限），不会撞频控。
//   · 锁只用来「预订一个时间片」，睡眠在锁外做，不会互相堵住。
//   · bucket 传空 = 兼容旧行为（所有调用共用 "" 这个桶）。
void paceMsgIdReply(int perSec, const QString &bucket)
{
    static QMutex paceMutex;
    static QHash<QString, qint64> paceNextMs;   // 桶 → 下一个可用时间片（毫秒时间戳）
    static qint64 paceSweptAt = 0;              // 上次清理闲置桶的时间

    if (perSec <= 0) perSec = 60;
    const qint64 stepMs = qMax<qint64>(1, 1000 / perSec);

    qint64 waitMs = 0;
    {
        QMutexLocker locker(&paceMutex);
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

        // 顺手清理长期不用的桶（换号/重连会带来新的 appid），避免 QHash 无界增长。
        // 一分钟才扫一次，且只在锁内做一次线性遍历（桶数量 = 账号数，几十个，可忽略）。
        if (nowMs - paceSweptAt > 60000) {
            paceSweptAt = nowMs;
            for (auto it = paceNextMs.begin(); it != paceNextMs.end(); ) {
                // nextMs 是「未来时间」表示还有人在排队 → 负数差值，不会误删
                if (nowMs - it.value() > 60000) it = paceNextMs.erase(it);
                else ++it;
            }
        }

        qint64 &nextMs = paceNextMs[bucket];    // 没有就是 0 → qMax 取 nowMs，立刻可发
        const qint64 slotMs = qMax(nowMs, nextMs);
        nextMs = slotMs + stepMs;
        waitMs = slotMs - nowMs;
    }
    if (waitMs > 0) QThread::msleep(static_cast<unsigned long>(waitMs));
}


// 未命中兜底（有 ychfwcl 时）的延迟：用户说完这句之后安静 5 秒才回，
// 期间又发一条就**重新计时**（见 botnomsg）。
static constexpr int kNoReplyDelayMs = 5000;

// ==================== 未命中兜底：把 [匹配指令] 换成最接近的几条指令 ====================
// 场景：用户艾特机器人说了句什么都没命中 → 走到 botnomsg 的兜底回复（fallbackReply）。
// 兜底文案由管理员配，里面可以写占位符 [匹配指令]，**发送时**替换成跟用户输入最像的指令，
// 比干巴巴一句「没听懂」有用得多。文案本身是共享配置，绝不原地改（每次发都是临时副本）。
//
// 取「这条消息」的用户正文：**直接读日志库**。
// 收消息时 qqbotclient 已经把正文 append 进 g_logdb[tabIndex] 了（msgid 里的编号就是它的 seq），
// 而 LogDB::readLog 先查 m_cache 再落库 —— 刚进来的那条必然在缓存里，等于零磁盘 I/O。
// 读不到（日志页清了库 / seq 已经过期）就返回空 → 占位符清空，不影响兜底本身。
static QString hintUserText(int tabIndex, const QString &appidStr,
                            const QString &openid, uint64_t seq)
{
    if (tabIndex < 0 || tabIndex >= static_cast<int>(g_logdb.size())) return QString();
    LogDB *db = g_logdb[tabIndex].get();
    if (!db) return QString();
    Message m;
    if (!db->readLog(appidStr, openid, seq, m)) return QString();
    return m.msg;
}

// ---------- 候选指令词：按 appid 缓存 ----------
// 兜底这条路上唯一「重」的就是候选词表：要遍历**所有插件 × 所有规则**，每条规则还要查一次
// 改名覆盖（读锁 + 哈希）。而它只在「插件增删 / 规则配置保存」时才变 ——
// 所以按 appid 缓存一份**预处理过的**词表（展示名 + 小写名 + 长度），匹配时零 trim、零 toLower。
// 失效判据：插件数量变了 / 规则版本号变了（改名、改启用类型都会 ++）/ 超过 TTL
//   （TTL 只为兜住「重载插件但插件数量不变」这种，60 秒内的旧名字最多只影响提示，不影响功能）。
struct HintWord {
    QString disp;    // 展示用（改过名就是新名）
    QString low;     // 小写，比较用（trim 在构建时就做完了）
    int     len = 0;
};
struct HintWordCache {
    QVector<HintWord> words;
    qint64  builtMs   = 0;
    int     pluginNum = -1;
    quint64 version   = 0;
};
static QHash<int, HintWordCache> g_hintWordCache;
static QMutex      g_hintWordCacheMutex;      // botnomsg 在多个工作线程 + 主线程（定时器）上都会跑
static constexpr qint64 kHintWordCacheTtlMs = 60000;

// 编辑距离（按字符算，中文 1 字 = 1 步）。带早退：某一行最小值已经 > maxDist 就直接放弃 ——
// 阈值 0.5 意味着绝大多数候选在前面几步就能判死，不用把整张表算完。
// 缓冲区 thread_local：这条路径上不额外 new QVector。
static int hintEditDistance(const QString &a, const QString &b, int maxDist)
{
    const int n = a.size();
    const int m = b.size();
    if (n == 0) return m;
    if (m == 0) return n;
    if (qAbs(n - m) > maxDist) return maxDist + 1;   // 长度差就超了，根本不用算

    thread_local QVector<int> prev;
    thread_local QVector<int> cur;
    if (prev.size() < m + 1) { prev.resize(m + 1); cur.resize(m + 1); }

    for (int j = 0; j <= m; ++j) prev[j] = j;
    for (int i = 1; i <= n; ++i) {
        cur[0] = i;
        int rowMin = i;
        const QChar ca = a.at(i - 1);
        for (int j = 1; j <= m; ++j) {
            const int cost = (ca == b.at(j - 1)) ? 0 : 1;
            int v = prev[j] + 1;                                  // 删
            if (cur[j - 1] + 1 < v) v = cur[j - 1] + 1;            // 增
            if (prev[j - 1] + cost < v) v = prev[j - 1] + cost;    // 改
            cur[j] = v;
            if (v < rowMin) rowMin = v;
        }
        if (rowMin > maxDist) return maxDist + 1;   // 这一行整行都超了，往后只会更大
        prev.swap(cur);
    }
    return prev[m];
}

// 相似度 0~1。两个入参都已经是 trim + 小写，长度也一并传进来（省掉每个候选两次 size()）。
// 中文的实际情况是「带参数」「打半截」远多于「打错字」→ 先看前缀 / 包含，都不沾才算编辑距离。
static double hintSimilarityLow(const QString &a, int aLen, const QString &b, int bLen)
{
    if (aLen == 0 || bLen == 0) return 0.0;
    if (a == b) return 1.0;                                       // 一模一样（多半是权限没放行 / 已停用）

    if (bLen >= 2) {                                              // 指令本身是单字时不做包含判断，太容易误伤
        if (a.startsWith(b)) return 0.90;                         // "签到一下"
        if (a.contains(b))   return 0.80;                         // "我想签到"
    }

    if (aLen == 1) {
        if (b.startsWith(a)) return 0.62;                         // "开" → 开启签到 / 开局
        if (b.contains(a))   return 0.55;                         // 字在中间的："打开宝箱"
        return 0.0;
    }
    if (b.startsWith(a)) return 0.86;                             // 只打了半截："签到" → 签到一下
    if (b.contains(a))   return 0.70;

    const int len = qMax(aLen, bLen);
    const int maxDist = len / 2;                 // 阈值 0.5 ⇔ dist ≤ len/2，超了不算
    if (maxDist <= 0) return 0.0;
    const int dist = hintEditDistance(a, b, maxDist);
    if (dist > maxDist) return 0.0;
    return 1.0 - double(dist) / double(len);
}

// 构建候选词表（只建一次，命中的是 hintWordsFor 的缓存）
static QVector<HintWord> hintBuildWords(int appid)
{
    QStringList raw;
    if (pluginPage) raw = pluginPage->pluginCommandWords(appid);

    // 框架自带的那几条（# 开头的管理指令不放：普通群成员打不出来，提示了也没用）
    static const QStringList kBuiltin = {
        QStringLiteral("菜单"),         QStringLiteral("帮助"),         QStringLiteral("签到"),
        QStringLiteral("我的id"),       QStringLiteral("代管列表"),     QStringLiteral("修改昵称"),
        QStringLiteral("添加本群代管"), QStringLiteral("删除本群代管"),
        QStringLiteral("本群状态"),     QStringLiteral("获取加群列表"), QStringLiteral("禁言列表"),
        QStringLiteral("数据统计"),     QStringLiteral("更新日志")
    };
    raw += kBuiltin;
    if (!g_currency_name.isEmpty()) raw << (g_currency_name + QStringLiteral("商店"));
    raw << QStringLiteral("兑换物品");

    QVector<HintWord> out;
    out.reserve(raw.size());
    QSet<QString> seen;                     // 插件词和自带词会撞（"签到"两边都有），统一在这儿去重
    for (const QString &w : qAsConst(raw)) {
        const QString t = w.trimmed();
        const QString low = t.toLower();
        const int len = low.size();
        if (len == 0 || len > 32) continue;  // 太长的（整句说明）提示出来也不像指令
        if (seen.contains(low)) continue;
        seen.insert(low);
        HintWord hw;
        hw.disp = t;
        hw.low  = low;
        hw.len  = len;
        out.append(hw);
    }
    return out;
}

// 取候选词表：命中缓存就是 O(1) 浅拷贝（QVector 隐式共享），不命中才重建。
static QVector<HintWord> hintWordsFor(int appid)
{
    const int pluginNum = m_pluginList.size();
    const quint64 version = pluginPage ? pluginPage->ruleVersion() : 0;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    {
        QMutexLocker lk(&g_hintWordCacheMutex);
        auto it = g_hintWordCache.constFind(appid);
        if (it != g_hintWordCache.constEnd()) {
            const HintWordCache &e = it.value();
            if (e.version == version && e.pluginNum == pluginNum
                && now - e.builtMs < kHintWordCacheTtlMs) {
                return e.words;
            }
        }
    }

    // 重建放在锁外：遍历插件表本身不慢，万一两个线程同时重建也就是白干一次
    HintWordCache e;
    e.words     = hintBuildWords(appid);
    e.builtMs   = now;
    e.pluginNum = pluginNum;
    e.version   = version;
    {
        QMutexLocker lk(&g_hintWordCacheMutex);
        if (g_hintWordCache.size() > 64) g_hintWordCache.clear();   // 机器人数量正常远小于这个
        g_hintWordCache.insert(appid, e);
    }
    return e.words;
}

// [匹配指令] 最多填几条。9 条是权衡：单字输入（"开"）能提示到的词本来就多，
// 3 条常常只看到三分之一；再往上加消息就太长了（每条约 8~14 个字）。
static constexpr int kHintMaxCount = 9;

// 挑跟输入最像的 maxCount 条（分数从高到低，只留 >= 0.5 的）。
static QStringList hintClosestCommands(const QString &input, int appid, int maxCount)
{
    QStringList out;
    const QString text = input.trimmed();
    // 说了一整段话就别猜了（乱猜比不猜更烦），只做「短句 / 命令 + 少量参数」这一档
    if (text.isEmpty() || text.size() > 32 || maxCount <= 0) return out;

    const QString low = text.toLower();          // 只转一次，候选那边构建时就转好了
    const int inLen = low.size();
    const QVector<HintWord> cand = hintWordsFor(appid);   // 隐式共享，拷贝 O(1)
    struct Hit { double score; QString word; };
    QVector<Hit> best;      // 最多 maxCount 条，一直保持从高到低

    for (const HintWord &w : cand) {
        const double s = hintSimilarityLow(low, inLen, w.low, w.len);
        if (s < 0.5) continue;                      // 低于 0.5 基本是无关的了
        int pos = best.size();
        while (pos > 0 && best.at(pos - 1).score < s) --pos;   // 稳定：同分保留先来的
        if (pos >= maxCount) continue;
        best.insert(pos, Hit{s, w.disp});
        while (best.size() > maxCount) best.removeLast();
    }

    for (const Hit &h : qAsConst(best)) out.append(h.word);
    return out;
}

// 把兜底文案里的 [匹配指令] 换成最像的几条（最多 kHintMaxCount 条）。文案里没这个占位符就原样返回。
static QString hintFillFallback(const QString &tpl, const QString &userText, int appid)
{
    static const QString kPlaceholder = QStringLiteral("[匹配指令]");
    if (!tpl.contains(kPlaceholder)) return tpl;
    const QStringList best = hintClosestCommands(userText, appid, kHintMaxCount);
    QString fill;
    const int n = best.size();
    for (int i = 0; i < n; ++i) {
        if (i > 0 && i % 3 == 0) fill += QLatin1Char('\n');
        fill += QStringLiteral("「[%1]()」").arg(best.at(i));
    }

    QString out = tpl;
    out.replace(kPlaceholder, fill);    // 一条都没匹配上 → 占位符清空（不瞎猜，也不留一串方括号）

    if (fill.isEmpty() && out.trimmed().isEmpty())
        out = QStringLiteral("没有找到相近的指令，发送 [菜单]() 看看都能做什么");
    return out;
}

void botnomsg(int appid,int type,const QString &openid,const QString &msgid,int addint)
{
    // AI 工作台接管了**这个号 + 这一个人的**私聊 → 这条私聊的「未命中兜底」不发。
    // ⚠ 一定按人判：别人的私聊没人在管，那句兜底是人家的唯一回音，不能跟着一起吞。
    if (aiQqOwnMatch(appid, type, openid)) return;

    if (!m_botClients.contains(appid)) return;
    QQBotClient *c = m_botClients[appid];
    if (c->m_info->fallbackReply.isEmpty()) return;
    int tabIndex = type + 1;
    if(tabIndex<1 || tabIndex>4) return;
    auto [index, realMsgId] = splitWrappedMsgId(msgid, type);
    if(index<0) return;
    int n = g_logdb [tabIndex]->incrementBufferStatus2(index,addint+1); //32位额外+1
    if(n >= 200) return; //255代表被处理了
    if(n >= 3)
    {
        // 正文从日志库里取（msgid 里的编号 = 这条消息在 g_logdb[tabIndex] 里的 seq）
        const QString appidStr = c->m_info->appid;
        const uint64_t seq = static_cast<uint64_t>(index);

        if(!c->m_info->ychfwcl){
            // 立即兜底：文案里 [匹配指令] 已经换成最像的指令了
            // ⚠ send_msgAsync 第 4 参是 QString&（非 const），别传 const
            QString reply = hintFillFallback(c->m_info->fallbackReply,
                                             hintUserText(tabIndex, appidStr, openid, seq), appid);
            if(!reply.isEmpty())
                c->send_msgAsync(type, openid, "[未被处理回应]", reply, msgid, 0, false, 0, true);
            return;
        }

        QMetaObject::invokeMethod(qApp, [=]() {
            if (m_openidTimers.contains(openid)) {
                QTimer *oldTimer = m_openidTimers[openid];
                oldTimer->start();  // 重新计时 5 秒
                return;  // 无需创建新定时器
            }

            QTimer *timer = new QTimer();
            timer->setSingleShot(true);
            timer->setInterval(kNoReplyDelayMs);

            // 3. 连接回调（注意 lambda 捕获所有需要的变量）
            QObject::connect(timer, &QTimer::timeout, qApp, [=]() {
                // 回调执行时，该定时器已触发，需要从 map 中移除
                m_openidTimers.remove(openid);  // 先移除自身

                // 到点时重新判一遍：期间可能已经被别的处理者吃掉（状态位 >=200），
                // 或者这条私聊正好是工作台接管的那个人的 —— 这两种都不该再追问
                // 「是不是没听懂指令」。
                if (aiQqOwnMatch(appid, type, openid)) {
                    timer->deleteLater();
                    return;
                }
                if (g_logdb[tabIndex]
                    && g_logdb[tabIndex]->getBufferStatus(static_cast<uint64_t>(seq)) >= 200) {
                    timer->deleteLater();
                    return;
                }

                // 执行业务逻辑
                if (!m_botClients.contains(appid)) {
                    timer->deleteLater();
                    return;
                }
                QQBotClient *c2 = m_botClients[appid];
                if (c2->m_info->fallbackReply.isEmpty()) {
                    timer->deleteLater();
                    return;
                }

                // 文案与 [匹配指令] 都到点再取：管理员可能刚改过配置，日志库那边也早就刷盘了
                // （在不在缓存里都一样，readLog 自己会判）。
                QString reply = hintFillFallback(c2->m_info->fallbackReply,
                                                 hintUserText(tabIndex, appidStr, openid, seq), appid);
                if (!reply.isEmpty())
                    c2->send_msgAsync(type, openid, "[未被处理回应]", reply, msgid, 0, false, 0, true);

                timer->deleteLater();  // 任务完成，清理定时器
            });

            // 4. 保存定时器到 map，并启动
            m_openidTimers.insert(openid, timer);
            timer->start();

            //qDebug() << "添加定时（或重置）" << openid;
        }, Qt::QueuedConnection);
    }
}


QString python_code4(const QString &py_code,int appid,const QList<QString> user_list,const QList<QString> user_name_list)
{
    py::gil_scoped_acquire gil;
    try {
        py::module_ qiancao = py::module_::import("qiancao_sdk");
        py::object api = qiancao.attr("QQApi")(g_keyuuid);

        // 每次全新命名空间（`py::dict(模块.__dict__)` 是同一对象引用、不拷贝，等于把模块本体当 globals）
        py::dict exec_globals;
        exec_globals.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        exec_globals["__builtins__"] = py::module_::import("builtins");
        exec_globals["UserList"] = py::cast(user_list);
        exec_globals["UserNameList"] = py::cast(user_name_list);
        exec_globals["g_appid"] = py::cast(appid);
        exec_globals["api"] = api;               // 注入 api 对象

        // 4. 执行用户代码
        py::exec(py_code.toStdString(), exec_globals);

        // 5. 读取返回值
        QString ret;
        if (exec_globals.contains("__result__"))
            ret = QString::fromStdString(py::str(exec_globals["__result__"]));
        return ret;
    } catch (const py::error_already_set &e) {
        AppendEventLog("[Python] Execute code error: " + QString::fromUtf8(e.what()) ,0xff);
    } catch (const std::exception &e) {
        AppendEventLog("[Python] Execute code error: " + QString::fromUtf8(e.what()) ,0xff);
    }
    return QString();
}

QString python_code(const QString &py_code)
{
    py::gil_scoped_acquire gil;
    py::object sys, stdout_old, stringio;
    try {
        // 重定向 stdout 以捕获 print 输出
        sys = py::module_::import("sys");
        stdout_old = sys.attr("stdout");
        stringio = py::module_::import("io").attr("StringIO")();
        sys.attr("stdout") = stringio;

        // 每次全新命名空间（`py::dict(模块.__dict__)` 是同一对象引用、不拷贝，等于把模块本体当 globals）
        py::dict exec_globals;
        exec_globals.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        exec_globals["__builtins__"] = py::module_::import("builtins");

        // 执行用户代码
        py::exec(py_code.toStdString(), exec_globals);

        // 恢复 stdout 并获取 print 输出
        sys.attr("stdout") = stdout_old;
        std::string output = py::str(stringio.attr("getvalue")());
        return QString::fromStdString(output);
    } catch (const std::exception &e) {

        if (!sys.is_none() && !stdout_old.is_none()) {
            try { sys.attr("stdout") = stdout_old; } catch (...) {}
        }
        return QString::fromUtf8(e.what());
    }
}
void cancelTimer(const QString &openid)
{
    QMetaObject::invokeMethod(qApp, [=]() {
        if (!m_openidTimers.contains(openid)) return;

        QTimer *timer = m_openidTimers.take(openid);  // 从 map 取出
        timer->stop();
        timer->deleteLater();  // 安全销毁
        //qDebug() << "取消定时" << openid;
    }, Qt::QueuedConnection);
}

// 写日志前的脱敏副本：把内嵌 base64 图片负载压成短占位。
//   ![img](data:image/png;base64,iVBORw0...AAAA) → ![img](data:image/png;base64,<base64 已省略 123456 字符>)
//   ![](xxx,b64AAAA...)                         → ![](xxx,b64<base64 已省略 123456 字符>)
// 关键字（base64 / b64）后面跟 ≥64 个 base64 字符（允许折行/空白）才认作负载；否则原样保留。
// 前面只做一次 contains 粗筛，普通消息（不含 b64）直接返回原串，零开销。
QString redactInlineBase64ForLog(const QString &text)
{
    if (text.size() < 80) return text;
    // 粗筛：base64 / b64 都没提到就不可能含内嵌图（注意 "base64" 不含子串 "b64"，两个都要查）
    if (!text.contains(QLatin1String("base64"), Qt::CaseInsensitive)
        && !text.contains(QLatin1String("b64"), Qt::CaseInsensitive))
        return text;

    auto isB64Char = [](QChar c) -> bool {
        const ushort u = c.unicode();
        return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9')
            || u == '+' || u == '/' || u == '=';
    };
    auto isB64Space = [](QChar c) -> bool {
        return c == '\r' || c == '\n' || c == ' ' || c == '\t';
    };

    QString out;
    out.reserve(qMin(text.size() + 32, 8192));
    const int n = text.size();
    int i = 0;
    while (i < n) {
        const int p1 = text.indexOf(QLatin1String("base64"), i, Qt::CaseInsensitive);
        const int p2 = text.indexOf(QLatin1String("b64"), i, Qt::CaseInsensitive);
        int p;
        int kwLen;
        if (p1 >= 0 && (p2 < 0 || p1 <= p2)) { p = p1; kwLen = 6; }
        else if (p2 >= 0)                    { p = p2; kwLen = 3; }
        else { out += text.mid(i); break; }

        const int kwEnd = p + kwLen;
        int j = kwEnd;
        while (j < n && (text.at(j) == ',' || text.at(j) == ';' || text.at(j) == ':' || isB64Space(text.at(j))))
            ++j;
        int k = j;
        int payload = 0;
        int lastNonSpace = j;
        while (k < n) {
            const QChar c = text.at(k);
            if (isB64Char(c)) { ++payload; lastNonSpace = ++k; }
            else if (isB64Space(c)) { ++k; }
            else break;
        }
        if (payload < 64) {
            out += text.mid(i, kwEnd - i);      // 不是内嵌图负载：原样保留这几个字符，继续往后找
            i = kwEnd;
            continue;
        }
        out += text.mid(i, j - i);              // 保留关键字与分隔符（如 "data:image/png;base64,"）
        out += QStringLiteral("<base64 已省略 %1 字符>").arg(payload);
        i = lastNonSpace;                       // 跳过整段负载（尾部空白留到下一轮原样输出）
    }
    return out;
}

void AppendEventLog(const QString &msg,int color)
{
    if(框架退出) return;
    Message m;
    m.msg= redactInlineBase64ForLog(msg);   // 事件日志同样不存整段 base64 原文
    m.Color_0=color;
    m.timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");
    g_logdb[0]->appendLog("0","0",m);
    logPage->onNewLogAdded(0,0,0,"",m);

}

// ================= AI 工作台：插件运行时日志环形缓冲 =================
// 见 global.h 的说明。注意两点：
//   1) 这是「逐段写入」的 —— print("a") 会先写 "a" 再写 "\n"，所以必须攒到换行才算一行；
//   2) 谁都会调（Python 回调、C++ catch），全程持递归锁，单条超长要截断，
//      否则插件打一坨 json / base64 能把内存顶上天。
// ⚠ 三个都是**故意泄漏的堆对象**（不写全局静态）：退出时 Python 收尾还可能在打日志，
//   全局对象已经销毁就会 UAF/崩在退出上。这点内存（几 MB 上限）不值得换一个崩溃对话框。
static QMutex &aiLogMutexRef()
{
    static QMutex *m = new QMutex(QMutex::Recursive);
    return *m;
}
static QStringList &aiLogLinesRef()
{
    static QStringList *l = new QStringList();
    return *l;
}
static QString &aiLogPendingRef()
{
    static QString *s = new QString();
    return *s;
}

void aiLogPush(const QString &text)
{
    if (text.isEmpty()) return;
    QStringList &lines   = aiLogLinesRef();
    QString     &pending = aiLogPendingRef();

    QMutexLocker locker(&aiLogMutexRef());
    pending += text;

    int nl;
    while ((nl = pending.indexOf(QLatin1Char('\n'))) >= 0) {
        QString line = pending.left(nl);
        pending.remove(0, nl + 1);
        while (line.endsWith(QLatin1Char('\r'))) line.chop(1);
        if (line.size() > 4000) line = line.left(4000) + QStringLiteral(" …(截断)");
        lines.append(QStringLiteral("[%1] %2")
                         .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), line));
        while (lines.size() > 3000) lines.removeFirst();
    }

    // 一直不换行（比如进度条式的 \r 输出）：攒到 8000 字就强制切一行，别无限等
    if (pending.size() > 8000) {
        QString line = pending.left(4000) + QStringLiteral(" …(截断)");
        pending.clear();
        lines.append(QStringLiteral("[%1] %2")
                         .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), line));
        while (lines.size() > 3000) lines.removeFirst();
    }
}

QString aiLogTail(const QString &keyword, int maxLines, int *totalOut)
{
    if (totalOut) *totalOut = 0;
    if (maxLines <= 0) maxLines = 80;

    QStringList &lines   = aiLogLinesRef();
    QString     &pending = aiLogPendingRef();

    QMutexLocker locker(&aiLogMutexRef());

    // 还没换行的那半行也带上（多半是最后一句 print 还没补 \n）
    QStringList all = lines;
    if (!pending.trimmed().isEmpty())
        all.append(QStringLiteral("[%1] %2")
                       .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")),
                            pending.left(4000)));

    const QString kw = keyword.trimmed();
    if (kw.isEmpty()) {
        if (totalOut) *totalOut = all.size();
        return all.mid(qMax(0, all.size() - maxLines)).join(QLatin1Char('\n'));
    }

    QStringList hit;
    for (const QString &ln : std::as_const(all))
        if (ln.contains(kw, Qt::CaseInsensitive)) hit << ln;
    if (totalOut) *totalOut = hit.size();
    return hit.mid(qMax(0, hit.size() - maxLines)).join(QLatin1Char('\n'));
}

// ================= 定时任务归属（run_timer 认领用）=================
// thread_local：同一个插件可能同时在不同线程跑（定时器回调 / 规则处理），各线程各记各的。
static thread_local QString t_aiRunningPlugin;

void aiSetRunningPlugin(const QString &tag) { t_aiRunningPlugin = tag; }
QString aiRunningPlugin() { return t_aiRunningPlugin; }
void showAutoCloseMessageBox(const QString &title, const QString &text, int timeoutMs)
{
    QMessageBox *msgBox = new QMessageBox(QMessageBox::Information, title, text,
                                          QMessageBox::NoButton, nullptr);
    msgBox->setAttribute(Qt::WA_DeleteOnClose);
    msgBox->show();
    QTimer::singleShot(timeoutMs, msgBox, &QMessageBox::close);
}

/**
 * @brief 将字符串中的所有换行序列统一替换为单个 '\r'
 * @param input 原始字符串（可能包含 \r\n, \n, \r 等）
 * @return 处理后的字符串，所有换行符被替换为 '\r'
 */
QString normalizeNewlinesToCR(const QString &input)
{
    QString result;
    result.reserve(input.size());
    int i = 0;
    const int len = input.size();
    while (i < len) {
        const QChar ch = input[i];
        if (ch == '\r') {
            if (i + 1 < len && input[i + 1] == '\n') {
                result.append('\n');
                ++i;
            } else {

                result.append('\r');
            }
        }
        else if (ch == '\n') {
            result.append('\r');
        }
        else {
            result.append(ch);
        }
        ++i;
    }
    result.replace(QStringLiteral("\\n"),QStringLiteral("\r"));
    return result;
}
QString python_code3(const QString &py_code,const MessageEvent &msg)
{
    py::gil_scoped_acquire gil;
    try {
        py::module_ qiancao = py::module_::import("qiancao_sdk");
        py::object api = qiancao.attr("QQApi")(g_keyuuid);

        // 每次全新命名空间（`py::dict(模块.__dict__)` 是同一对象引用、不拷贝，等于把模块本体当 globals）
        py::dict exec_globals;
        exec_globals.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        exec_globals["__builtins__"] = py::module_::import("builtins");
        exec_globals["msg"] = py::cast(msg);
        exec_globals["api"] = api;               // 注入 api 对象

        // 4. 执行用户代码
        py::exec(py_code.toStdString(), exec_globals);

        // 5. 读取返回值
        QString ret;
        if (exec_globals.contains("__result__"))
            ret = QString::fromStdString(py::str(exec_globals["__result__"]));

        return ret;
    } catch (const py::error_already_set &e) {
        QString text = "[Python] Execute code error: " + QString::fromUtf8(e.what());
        AppendEventLog(text ,0xff);
        return text;

    } catch (const std::exception &e) {
        QString text ="[Python] Execute code error: " + QString::fromUtf8(e.what());
        AppendEventLog(text ,0xff);
        return text;
    }
    return "代码执行完成 未返回数据";
}

static qint64 signPyToNumber(const py::object &o, bool *okOut)
{
    if (okOut) *okOut = false;
    try {
        if (py::isinstance<py::bool_>(o)) return 0;          // True/False 不算数量
        if (py::isinstance<py::int_>(o)) {
            if (okOut) *okOut = true;
            return py::cast<qint64>(o);
        }
        if (py::isinstance<py::float_>(o)) {
            if (okOut) *okOut = true;
            return static_cast<qint64>(py::cast<double>(o));
        }
        if (py::isinstance<py::str>(o)) {                    // "1000" 也认（有些脚本 return str(...)）
            bool numOk = false;
            const qint64 v = QString::fromStdString(py::cast<std::string>(o)).trimmed().toLongLong(&numOk);
            if (okOut) *okOut = numOk;
            return numOk ? v : 0;
        }
    } catch (const std::exception &) {
        // 转不了就算了，当 0
    }
    return 0;
}

// 一份「已编译好」的签到脚本（一个机器人一份；脚本内容被改过就重建）
struct SignPyUnit {
    std::string src;                    // 源码全文：用来判断配置有没有被改过
    PyObject   *globals     = nullptr;  // 脚本的全局命名空间（占一份引用）
    PyObject   *fn          = nullptr;  // 签到函数（占一份引用；只写顶层式的为空）
    PyObject   *constPoints = nullptr;  // 顶层 __sign_points__（占一份引用）
    std::string defaultReply;           // 顶层 __result__（可空）
    bool        hasFn = false;
};
// ⚠ 表里故意存裸 PyObject* 而不是 py::object：这张表是静态的，它的析构函数可能跑在
//   解释器 finalize 之后，那时再 Py_DECREF 就是 use-after-free。
//   所以静态析构阶段**一个 Python 对象都不碰**（进程退出由系统回收）。
static QHash<int, SignPyUnit *> g_signUnits;
static PyObject *g_signSharedApi = nullptr;   // QQApi(g_keyuuid)：无状态，全进程一个就够

// 全进程共用的 api 实例（QQApi 只有 self.uuid 一个字段，共享完全安全）
static PyObject *signSharedApi()
{
    if (g_signSharedApi) return g_signSharedApi;
    py::module_ sdk = py::module_::import("qiancao_sdk");
    py::object api  = sdk.attr("QQApi")(g_keyuuid);
    g_signSharedApi = api.release().ptr();    // 接管这一份引用，永不释放
    return g_signSharedApi;
}

// 编译 + 顶层执行一次 + 找函数。出异常就交给调用方的 catch（此时不会有半成品进表）
static SignPyUnit *buildSignUnit(const std::string &src)
{
    py::dict g;
    g.attr("update")(py::module_::import("qq_api").attr("__dict__"));
    g["__builtins__"] = py::module_::import("builtins");
    g["api"]          = py::reinterpret_borrow<py::object>(signSharedApi());

    py::exec(src, g);                     // ← 顶层只跑这一次（语法/运行错误在这里抛）

    auto *u = new SignPyUnit;
    u->src     = src;
    u->globals = g.release().ptr();

    // 函数：认几个常见名字，任选其一
    static const char *kFnNames[] = { "on_sign", "sign", "qiandao", "签到", "checkin", "main" };
    for (const char *n : kFnNames) {
        PyObject *cand = PyDict_GetItemString(u->globals, n);   // 借用引用
        if (cand && PyFunction_Check(cand)) {
            Py_INCREF(cand);
            u->fn    = cand;
            u->hasFn = true;
            break;
        }
    }

    // 顶层写法只在这里读一次（之后不看 globals 里的旧值了）
    if (PyObject *sp = PyDict_GetItemString(u->globals, "__sign_points__")) {
        Py_INCREF(sp);
        u->constPoints = sp;
    }
    if (PyObject *rs = PyDict_GetItemString(u->globals, "__result__")) {
        try { u->defaultReply = std::string(py::str(py::reinterpret_borrow<py::object>(rs))); } catch (...) {}
        PyDict_DelItemString(u->globals, "__result__");   // 删掉，之后函数里再赋值才算「这次改的」
    }
    return u;
}

qint64 python_sign_code(const QString &py_code, const MessageEvent &msg,
                        bool signedToday, int total, int streak, qint64 points,
                        QString *replyOut, bool *ok)
{
    if (ok) *ok = false;
    if (replyOut) replyOut->clear();

    // 全程持 GIL：下面的静态表因此天然串行，不用再加锁
    py::gil_scoped_acquire gil;
    try {
        const std::string src = py_code.toStdString();

        // ---- 1) 取缓存；脚本内容变了就重建（改脚本不用重启框架）----
        SignPyUnit *u = g_signUnits.value(msg.appid, nullptr);
        if (!u || u->src != src) {
            u = buildSignUnit(src);
            g_signUnits.insert(msg.appid, u);
            // ⚠ 被换掉的旧 unit 故意不释放：py::exec 里的 Python 代码可能让出 GIL，
            //   另一个线程说不定还捏着旧指针在用，DECREF 掉就是 use-after-free。
            //   代价只有「改一次脚本留几十 KB」，按次计、重启即清，不值得为它上引用计数。
        }

        // 只有顶层 __result__ 也算「有脚本」（老行为：0 铃铛 + 固定文案，不记签到）
        if (!u->hasFn && !u->constPoints && u->defaultReply.empty()) {
            AppendEventLog("[签到] #python 里既没有签到函数（on_sign / sign / qiandao / 签到 / "
                           "checkin / main），也没有 __sign_points__，这次不算签到", 0xff);
            return 0;                        // ok 仍为 false
        }

        // ---- 2) 调用：msg 和四项状态全部走参数，globals 里没有会变的东西 ----
        py::object ret;
        if (u->hasFn) {
            ret = py::reinterpret_borrow<py::object>(u->fn)(
                      py::cast(msg), py::bool_(signedToday), py::int_(total),
                      py::int_(streak), py::int_(points));
        } else {
            ret = py::reinterpret_borrow<py::object>(u->constPoints);   // 顶层写法：__sign_points__ = 1000
        }

        // ---- 3) 折返回值：数字 / (数字, 文本) ----
        qint64 amount = 0;
        bool numOk = true;
        if (ret && !ret.is_none()) {
            if (py::isinstance<py::tuple>(ret) || py::isinstance<py::list>(ret)) {
                py::sequence seq = py::reinterpret_borrow<py::sequence>(ret);
                if (seq.size() >= 1) amount = signPyToNumber(seq[0], &numOk);
                if (seq.size() >= 2 && replyOut) {
                    try { *replyOut = QString::fromStdString(py::str(seq[1])); } catch (...) {}
                }
            } else {
                amount = signPyToNumber(ret, &numOk);
            }
        }
        if (!numOk) {
            AppendEventLog("[签到] 脚本返回值不是数字，按 0 处理（想加铃铛请 return 数量）", 0xff);
        }

        // ---- 4) 文案：二元组文本 > 函数里 `global __result__` > 顶层 __result__ ----
        if (replyOut && replyOut->isEmpty()) {
            if (PyObject *rs = PyDict_GetItemString(u->globals, "__result__")) {
                try { *replyOut = QString::fromStdString(py::str(py::reinterpret_borrow<py::object>(rs))); } catch (...) {}
                PyDict_DelItemString(u->globals, "__result__");   // 用完就删，别串到下一次
            }
        }
        if (replyOut && replyOut->isEmpty())
            *replyOut = QString::fromStdString(u->defaultReply);

        if (amount < 0) amount = 0;
        if (ok) *ok = true;
        return amount;
    } catch (const py::error_already_set &e) {
        const QString text = "[签到] Python 代码执行出错: " + QString::fromUtf8(e.what());
        AppendEventLog(text, 0xff);
        if (replyOut) *replyOut = text;
    } catch (const std::exception &e) {
        const QString text = "[签到] Python 代码执行出错: " + QString::fromUtf8(e.what());
        AppendEventLog(text, 0xff);
        if (replyOut) *replyOut = text;
    }
    return 0;
}

QString handleMessage(const MessageEvent &ev, AccountInfo *info) {
    QString p1, p2, p3;  // 最多三个参数，p3 自动收尾剩余

    if (!info->bai_sr.isEmpty() && ev.msg.startsWith(info->bai_sr)) {
        int cnt = extractParams(ev.msg, info->bai_sr, 0, p1);
        if (cnt == -1) return QStringLiteral("指令错误");
        if (cnt == 0) {
            //没提供参数
            if(ev.type==0)
            {

                if (ev.bitmap & BIT_AI_BAI) return QStringLiteral("本群已在白名单");
                auto *db = g_botdb[info->appid_int];
                GroupRecord2 rec;
                db->getGroupInfo(ev.groupId,rec);
                rec.bitmap |= BIT_AI_BAI;
                db->addGroup(ev.groupId,rec);
                return QStringLiteral("添加本群 ai白名单成功");
            }else if(ev.type==2)
            {
                auto *db = g_botdb[info->appid_int];
                UserRecord rec;
                db->getUserBySeqId(ev.user_int,rec);
                if (rec.bitmap & BIT_AI_BAI) return QStringLiteral("你已经已在白名单");

                rec.bitmap |= BIT_AI_BAI;
                db->updateUserBySeqId(ev.user_int,rec);
                return QStringLiteral("添加 ai白名单成功");
            }
            return QStringLiteral("目前只支持 群 和 私聊设置白名单");
        }
        //提供了参数
        if(p1.size()==32)
        {
            auto *db = g_botdb[info->appid_int];
            GroupRecord2 rec;
            if(db->getGroupInfo(p1,rec))
            {
                if(p1!=ev.groupId) return QStringLiteral("传递参数1 群id 在数据库 未记录 请检查是否是真实群id 或者将机器人移出 对应群再次邀请");
                rec.create_time= QDateTime::currentSecsSinceEpoch()/60;
                rec.inviter_seq_id=ev.user_int;
            }
            if (rec.bitmap & BIT_AI_BAI) return QStringLiteral("本群已在白名单");
            rec.bitmap |= BIT_AI_BAI;
            db->addGroup(ev.groupId,rec);
            return QStringLiteral("添加本群 ai白名单成功");
        }
        int user_id = p1.toInt();
        if(user_id <2147483636 && user_id>0)
        {
            auto *db = g_botdb[info->appid_int];
            UserRecord rec;
            db->getUserBySeqId(ev.user_int,rec);
            if (rec.bitmap & BIT_AI_BAI) return QStringLiteral("该用户已经在白名单 或 已经开启");
            rec.bitmap |= BIT_AI_BAI;
            db->updateUserBySeqId(ev.user_int,rec);
            return QStringLiteral("添加成功 你确保整个 id 是你需要添加的人");
        }

        return QStringLiteral("参数错误 指令{群id|好友id} 好友id 是短id");
    }

    // ========== 白名单删除 ==========

    if (!info->bai_sc.isEmpty() && ev.msg.startsWith(info->bai_sc)) {
        int cnt = extractParams(ev.msg, info->bai_sc, 0, p1);
        if (cnt == -1) return QStringLiteral("指令错误");
        if (cnt == 0) {
            // 无参数：操作当前会话（群或私聊）
            if (ev.type == 0) {

                if (!(ev.bitmap & BIT_AI_BAI)) return QStringLiteral("本群不在白名单");
                auto *db = g_botdb[info->appid_int];
                GroupRecord2 rec;
                db->getGroupInfo(ev.groupId, rec);
                rec.bitmap &= ~BIT_AI_BAI;
                db->addGroup(ev.groupId, rec);
                return QStringLiteral("删除本群 AI 白名单成功");

            } else if (ev.type == 2) {
                auto *db = g_botdb[info->appid_int];
                UserRecord rec;
                db->getUserBySeqId(ev.user_int, rec);
                if (!(rec.bitmap & BIT_AI_BAI)) return QStringLiteral("该用户不在白名单");
                rec.bitmap &= ~BIT_AI_BAI;
                db->updateUserBySeqId(ev.user_int, rec);
                return QStringLiteral("删除当前用户白名单成功");
            }
            return QStringLiteral("目前只支持群和私聊设置白名单");
        }

        if (p1.size() == 32) {
            // 参数为群ID（长ID）
            auto *db = g_botdb[info->appid_int];
            GroupRecord2 rec;
            if (db->getGroupInfo(p1, rec)) {
                if (p1 != ev.groupId) return QStringLiteral("只能操作当前群");
                if (!(rec.bitmap & BIT_AI_BAI)) return QStringLiteral("该群不在白名单");
                rec.bitmap &= ~BIT_AI_BAI;
                db->addGroup(ev.groupId, rec);
                return QStringLiteral("删除本群 AI 白名单成功");
            } else {
                return QStringLiteral("数据库中无此群记录，可能未添加白名单 相当于删除成功");
            }
        }

        int user_id = p1.toInt();
        if (user_id > 0 && user_id < 2147483636) {
            // 参数为合法的用户ID（仅校验，操作当前用户）
            auto *db = g_botdb[info->appid_int];
            UserRecord rec;
            db->getUserBySeqId(ev.user_int, rec);
            if (!(rec.bitmap & BIT_AI_BAI)) return QStringLiteral("该用户不在白名单");
            rec.bitmap &= ~BIT_AI_BAI;
            db->updateUserBySeqId(ev.user_int, rec);
            return QStringLiteral("删除当前用户白名单成功");
        }

        return QStringLiteral("参数错误，指令{群id|好友id}，好友id为短id");
    }


    if (!info->bai_qy.isEmpty() && ev.msg.startsWith(info->bai_qy)) {
        QString cmd = info->bai_qy;
        int cnt = extractParams(ev.msg, cmd, 0, p1);
        if (cnt < 1) return QStringLiteral("请指定 1（启用）或 0（关闭）");
        QString status = p1.split(QStringLiteral(" ")).first();
        if (status != QStringLiteral("0") && status != QStringLiteral("1")) return QStringLiteral("状态值必须为 0 或 1");
        bool enable = (status == QStringLiteral("1"));
        return QStringLiteral("白名单已%1").arg(enable ? QStringLiteral("启用") : QStringLiteral("关闭"));

    }

    return QString();
}


// ==================== 指令文本归一化 ====================
// 只做两件**无损**的事：
//   ① 去掉首尾空白 —— 机器人自己的 at 被框架过滤掉之后，经常留下一个前导空格，
//      " 撤回" 会让 startsWith / == 全部失配（这就是「发了没反应」的元凶之一）；
//   ② <@!id> 折成 <@id> —— parseBanCommand / parseRecallCommand / 各指令的正则只按 <@ 写，
//      遇到 <@! 会解析失败（另一个元凶）。
// ⚠ **不切开头的 at**：框架已经把「@机器人」那个标签过滤掉了，消息里出现的 at 一定是**别人**，
//   也就是指令目标 —— 群里最自然的写法就是「@某人 踢」。切掉的话目标就没了。


QString ruqunhy(AccountInfo *info,const MessageEvent &ev);
QString 内置指令(MessageEvent &ev)
{
    QString text;
    if(ev.msg==QStringLiteral("我的id") || ev.msg==QStringLiteral("我的ID"))
    {
        if(g_botdb.contains(ev.appid))
        {
            QByteArray userKeyBytes = QByteArray::fromHex(ev.user.toUtf8());
            QByteArray groupKeyBytes = QByteArray::fromHex(ev.groupId.toUtf8());
            auto *db =  g_botdb[ev.appid];
            text = QStringLiteral("**我的ID**\n>user_id:%1\n个人ID>:%2\n群ID>：%3\n>昵称：%4 [修改昵称]()\n>今日消息统计：%5\n>本群消息统计：%6")
                       .arg(ev.user_int).arg(ev.user, ev.groupId,ev.nickname2)
                       .arg(db->getUserTodayMsgCount(userKeyBytes)).arg(db->getGroupTodayMsgCount(groupKeyBytes));

        }else
            text = QStringLiteral("**我的ID**\n>user_id:%1\n>个人ID:[%2]()\n群ID>：[%3]()\n>昵称：%4 [修改昵称]()").arg(ev.user_int).arg(ev.user, ev.groupId,ev.nickname2);
    }
    if(ev.msg==QStringLiteral("代管列表"))
    {
        text.reserve(200);
        text.append(QStringLiteral("**本群代管列表**"));
        for (int i = 0; i < 20; ++i) {
            if(ev.qid[i]==0){
                text.append(QStringLiteral("\n>%1:空位.. [添加](添加本群代管 <id>)").arg(i+1));
            }else
            {
                text.append(QStringLiteral("\n>%1:%2 [删除](删除本群代管 %3)").arg(i+1).arg(ev.qid[i]).arg(ev.qid[i]));
            }
        }

        text.append(QStringLiteral("\n\n添加代管后可以使用机器人 禁言撤回 同意加群等指令 如果不知道id可以使用 [添加本群代管]() + 艾特 添加"));
    }
    if(ev.at_you)
    {
        if(ev.msg.startsWith(QStringLiteral("修改昵称")))
        {
            QString newname;
            int cnt = extractParams(ev.msg, QStringLiteral("修改昵称"), 0, newname);
            if (cnt == -1) return QStringLiteral("[修改昵称] 缺少新昵称");
            if(newname.isEmpty()) return QStringLiteral("请在指令后面 跟随新昵称");
            uint32_t now = QDateTime::currentSecsSinceEpoch();
            if(m_nickReviewWidget->addReview(ev.appid,ev.user_int,newname,now)) return QStringLiteral("提交审核成功 等待通过就可以使用新昵称");
            return QStringLiteral("提交昵称修改失败");
        }
    }
    return text;
}
QString addbot(int appid,const QString &secret,int type,const QString  &markdown,int wsIntents)
{
    if (appid==0) return "appid 为0";
    if (secret.isEmpty()) return "secret 为空";
    int existingIndex = -1;
    for (int i = 0; i < m_accounts.size(); ++i) {
        if (m_accounts[i]->appid_int == appid) {
            existingIndex = i;
            break;
        }
    }
    if (existingIndex==-1) { //添加新
        auto oldInfoPtr = std::make_shared<AccountInfo>();
        oldInfoPtr->secret = secret;

        oldInfoPtr->type = type;
        int md=0;
        if(markdown.isEmpty())
            md=-1;
        else
            md = markdown.toInt();
        if(md == -1)
            oldInfoPtr->markdown = true;
        else
            oldInfoPtr->markdown = (md==1);

        if(wsIntents == 0)
            oldInfoPtr->wsIntents = kDefaultWsIntents;
        else
            oldInfoPtr->wsIntents = wsIntents;
        oldInfoPtr->nickname = QString::number(appid);
        oldInfoPtr->appid=oldInfoPtr->nickname;
        oldInfoPtr->appid_int = oldInfoPtr->appid.toInt();
        m_accounts.append(oldInfoPtr);
        // 新增账号必须落盘：refreshCards2 只画卡片，不写 LMDB，
        // 否则（含扫码登录）重启后账号就没了。
        accountPage->saveAccounts(oldInfoPtr.get());
        QMetaObject::invokeMethod(qApp, [=]() {
            accountPage->refreshCards2(oldInfoPtr.get());

        });

    } else {

        auto &oldInfoPtr = m_accounts[existingIndex];

        oldInfoPtr->secret = secret;

        oldInfoPtr->type = type;
        int md=0;
        if(markdown.isEmpty())
            md=-1;
        else
            md = markdown.toInt();
        if(md == -1)
            oldInfoPtr->markdown = true;
        else
            oldInfoPtr->markdown = (md==1);
        if(wsIntents == 0)
            oldInfoPtr->wsIntents = kDefaultWsIntents;
        else
            oldInfoPtr->wsIntents = wsIntents;
        accountPage->saveAccounts(oldInfoPtr.get());

    }


    return "添加成功 注意 重复appid,是覆盖请确定appid 正确";
}



// ---------- 辅助函数（从之前的回答中已有） ----------
bool updateGlobalPluginList(QString& errorMsg);   // 从网络拉取并填充 m_allPlugins

static bool isPluginInstalled(const QString& id) {
    for (const PluginInfo &p : std::as_const(m_pluginList)) {
        if (p.id == id) return true;
    }
    return false;
}

// ---------- 处理 #插件市场 指令 ----------
QString handlePluginMarket(const QString& msg) {
    // 1. 解析参数
    QString cmd = msg.trimmed();
    if (!cmd.startsWith("#插件市场"))
        return "错误：指令格式不正确";

    QString args = cmd.mid(QString("#插件市场").length()).trimmed();
    int page = 1;
    QString keyword;
    QString tagFilter;

    if (!args.isEmpty()) {
        const QStringList parts = args.split(' ', Qt::SkipEmptyParts);
        for (const QString& part : parts) {
            if (part.startsWith("标签:", Qt::CaseInsensitive)) {
                tagFilter = part.mid(3).trimmed();
            } else {
                bool ok;
                int num = part.toInt(&ok);
                if (ok && num > 0) {
                    page = num;
                } else {
                    if (!keyword.isEmpty()) keyword += " ";
                    keyword += part;
                }
            }
        }
    }

    // 2. 确保插件列表已加载
    if (m_allPlugins.isEmpty()) {
        QString err;
        if (!updateGlobalPluginList(err)) {
            return QString("获取插件列表失败：%1").arg(err);
        }
    }

    // 3. 过滤插件
    QList<PluginInfo2> filtered;
    for (const PluginInfo2& info : std::as_const(m_allPlugins)) {
        // 标签过滤
        if (!tagFilter.isEmpty()) {
            bool tagMatched = false;
            for (const QString& tag : info.tags) {
                if (tag.contains(tagFilter, Qt::CaseInsensitive)) {
                    tagMatched = true;
                    break;
                }
            }
            if (!tagMatched) continue;
        }

        // 关键词搜索（名称 + 备注）
        if (!keyword.isEmpty()) {
            if (!info.name.contains(keyword, Qt::CaseInsensitive) &&
                !info.remark.contains(keyword, Qt::CaseInsensitive)) {
                continue;
            }
        }

        filtered.append(info);
    }

    // 4. 分页
    const int pageSize = 20;
    int total = filtered.size();
    int totalPages = (total + pageSize - 1) / pageSize;

    if (total == 0)
        return "没有匹配的插件。";
    if (page > totalPages)
        return QString("页码超出，共 %1 页，当前请求第 %2 页").arg(totalPages).arg(page);

    int start = (page - 1) * pageSize;
    int end = qMin(start + pageSize, total);

    // 5. 构建 Markdown 回复
    QString result;
    result += QString("📦 **插件列表** (第 %1/%2 页，共 %3 个，筛选后 %4 个)\n\n")
                  .arg(page)
                  .arg(totalPages)
                  .arg(m_allPlugins.size())
                  .arg(total);

    for (int i = start; i < end; ++i) {
        const PluginInfo2& info = filtered[i];
        int displayIndex = i + 1;  // 当前页内的序号（从1开始）

        // 检查是否已安装
        bool installed = isPluginInstalled(info.id);
        // 本平台是否有可用包（原生库没发对应平台版本时为 false，不给安装链接）
        const bool localAvailable = PluginMarketMeta::availableOnThisPlatform(info);

        // 插件名 + 安装链接（使用上下文参数，保证点击后能准确定位）
        // 链接格式： #安装插件 序号 页码 搜索词 标签
        // 注意：如果搜索词或标签包含空格，需用引号或URL编码，为简单，我们假设无空格
        QString installLink;
        if (installed) {
            installLink = "[已安装]";
        } else if (!localAvailable) {
            // 例如只发了 Windows 的 dll，当前却跑在 Linux 上 —— 别给一个必然失败的安装入口
            installLink = QString("[本平台(%1)暂无版本]").arg(PluginMarketMeta::platformName());
        } else {
            // 构建参数：将当前过滤条件传递过去
            QString argsForLink;
            argsForLink += QString::number(displayIndex) + " " + QString::number(page);
            if (!keyword.isEmpty()) argsForLink += " " + keyword;
            if (!tagFilter.isEmpty()) argsForLink += " 标签:" + tagFilter;
            installLink = QString("[安装](#安装插件 %1)").arg(argsForLink);
        }

        result += QString("**%1.%2** %3\n")
                      .arg(displayIndex)
                      .arg(info.name,installLink);


        // 第二行：类型和说明
        result += QString("> [%1] %2\n\n")
                      .arg(info.type.isEmpty() ? "未知" : info.type, info.remark);
    }


    if (page > 1) {
        result += QString("[上一页](#插件市场 %1) | [下一页](#插件市场 %2)\n").arg(page-1).arg(page+1);
    }else{
        result += QString("[下一页](#插件市场 %1)\n").arg(page+1);
    }
    if (!keyword.isEmpty() || !tagFilter.isEmpty()) {
        result += "提示：使用 [#插件市场]() 页码 搜索词`\n或 `#插件市场 页码 标签:标签名` 筛选\n";
    }

    return result;
}


QString onMessageReceived(const QString& msg) {
    if (msg.startsWith("#插件市场")) {
        return handlePluginMarket(msg);
    }
    else if (msg.startsWith("#安装插件")) {
        // ---------- 处理安装，不单独写函数，内联 ----------
        QString cmd = msg.trimmed();
        QString args = cmd.mid(QString("#安装插件").length()).trimmed();
        QStringList parts = args.split(' ', Qt::SkipEmptyParts);
        if (parts.isEmpty()) {

            return "安装失败：缺少插件序号";
        }

        bool ok;
        int localIndex = parts[0].toInt(&ok);
        if (!ok || localIndex < 1) {

            return "安装失败：无效的序号";
        }

        QString keyword;
        QString tagFilter;

        if (parts.size() > 2) {
            keyword = parts[2];
        }
        if (parts.size() > 3) {
            tagFilter = parts[3];
        }

        // 确保插件列表已加载
        if (m_allPlugins.isEmpty()) {
            QString err;
            if (!updateGlobalPluginList(err)) {

                return "获取插件列表失败：" + err;
            }
        }

        // 重建过滤列表（与市场指令逻辑一致）
        QList<PluginInfo2> filtered;
        for (const PluginInfo2& info : std::as_const(m_allPlugins)) {
            if (!tagFilter.isEmpty()) {
                bool tagMatched = false;
                for (const QString& tag : info.tags) {
                    if (tag.contains(tagFilter, Qt::CaseInsensitive)) {
                        tagMatched = true;
                        break;
                    }
                }
                if (!tagMatched) continue;
            }
            if (!keyword.isEmpty()) {
                if (!info.name.contains(keyword, Qt::CaseInsensitive) &&
                    !info.remark.contains(keyword, Qt::CaseInsensitive)) {
                    continue;
                }
            }
            filtered.append(info);
        }

        // 检查序号
        if (localIndex < 1 || localIndex > filtered.size()) {

            return QString("安装失败：序号 %1 超出范围（当前筛选结果共 %2 个）")
                .arg(localIndex).arg(filtered.size());
        }

        const PluginInfo2& target = filtered[localIndex - 1];

        // 检查是否已安装
        if (isPluginInstalled(target.id)) {
            return "该插件已安装，无需重复安装。";
        }

        // ---------- 下载 + 解压 + 加载 ----------
        // 统一实现在 plugin/plugininstaller.h：定位 7z → 下载 zip → 解压到
        // plugins/<名字>/ → 按目录内容识别入口并 LoadPlugin。
        // 这里是同步阻塞调用（和上面 #插件市场 拉列表一个风格），
        // 因此会占用当前处理线程，和 fetchPluginListFromUrl 同一约束。
        QString note;
        const QString installErr = PluginInstaller::installMarketPlugin(target, note);
        if (!installErr.isEmpty()) {
            const QString dispName = target.name.isEmpty() ? target.id : target.name;
            return QString("❌ 安装「%1」失败：%2").arg(dispName, installErr);
        }

        QString okName = target.name.isEmpty() ? target.id : target.name;
        QString okstr = QString("✅ 已安装「%1」").arg(okName);
        if (!target.versionName.isEmpty()) okstr += QString(" %1").arg(target.versionName);
        if (!note.isEmpty()) okstr += "\n> " + note;
        okstr += "\n发送 [#插件列表]() 查看已装插件，或 [#插件市场]() 继续浏览";
        return okstr;
    }
    return "";
}

bool extractLoadParams(const QString &cmd, int &type, QString &path) {
    QStringList parts = cmd.split(' ', Qt::SkipEmptyParts);
    if (parts.size() < 3) return false;
    bool ok;
    type = parts[1].toInt(&ok);
    if (!ok) return false;
    path = parts[2];
    return true;
}
QString checkUpdate(const MessageEvent &ev);
QString getLatestDownloadUrl();
QString qcLinuxUpdateApply(const QString &downloadUrl);   // mainwindow.cpp：Linux 更新统一入口
bool __cqkj=false;
QString upadmin(AccountInfo *info,MessageEvent &ev)
{

    if(ev.member_role>2) return QString();

    // ---------- AI 长期日志（没有 UI，用指令调）----------
    // 日志正文是 AI 自己用 write_log 工具写的，这里只管"上限"和"清空"。
    if (ev.msg.startsWith(QStringLiteral("#日志长度"))) {
        const QString num = ev.msg.mid(QStringLiteral("#日志长度").length()).trimmed();
        if (num.isEmpty()) {
            return QStringLiteral("当前 AI 长期日志上限：%1 字符\n发送 [#日志长度 20000]() 可修改（0 = 恢复默认 10000）")
                    .arg(AiLog::maxChars());
        }
        bool ok = false;
        const int v = num.toInt(&ok);
        if (!ok || v < 0) return QStringLiteral("日志长度必须是不小于 0 的整数（0 = 恢复默认 10000）");
        const int n = AiLog::setMaxChars(v);   // v <= 0 时按默认值处理
        saveConfig();
        return QStringLiteral("AI 长期日志上限已设为 %1 字符（写满后从最早的记录开始丢）").arg(n);
    }
    if (ev.msg.startsWith(QStringLiteral("#清空日志"))) {
        QString err;
        if (!AiLog::clear(ev.appid, &err)) return QStringLiteral("清空 AI 长期日志失败：") + err;
        return QStringLiteral("已清空本账号的 AI 长期日志");
    }

    // ---------- 启用插件 ----------
    if (ev.msg.startsWith(QStringLiteral("#启用插件"))) {
        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#启用插件"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[启用插件] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        QMetaObject::invokeMethod(qApp, [index]() {
            pluginPage->Enabled_Plugin(m_pluginList[index]); // 假设返回 bool
            pluginPage->updatePluginItemInUI(index);
        }, Qt::QueuedConnection);
        return QStringLiteral("已启用插件 %1").arg(m_pluginList[index].name);
    }
    // ---------- 禁用插件 ----------
    if (ev.msg.startsWith(QStringLiteral("#禁用插件"))) {
        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#禁用插件"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[禁用插件] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        if (QThread::currentThread() == qApp->thread()) {
            pluginPage->disable_Plugin(m_pluginList[index]);
            pluginPage->updatePluginItemInUI(index);
        } else {
            QMetaObject::invokeMethod(qApp, [index]() {
                pluginPage->disable_Plugin(m_pluginList[index]);
                pluginPage->updatePluginItemInUI(index);
            }, Qt::QueuedConnection);
        }
        return  QStringLiteral("已禁用插件 %1").arg(m_pluginList[index].name);
    }
    // ---------- 重载插件 ----------
    if (ev.msg.startsWith(QStringLiteral("#重载插件"))) {
        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#重载插件"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[重载插件] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        if (QThread::currentThread() == qApp->thread()) {
            pluginPage->Reload_Plugin(index); // 注意参数可能是序号
        } else {
            QMetaObject::invokeMethod(qApp, [index]() {
                pluginPage->Reload_Plugin(index);
            }, Qt::QueuedConnection);
        }
        return QStringLiteral("已重载插件 %1").arg(m_pluginList[index].name);
    }
    // ---------- 卸载插件 ----------
    if (ev.msg.startsWith(QStringLiteral("#卸载插件"))) {
        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#卸载插件"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[卸载插件] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        QString name = m_pluginList[index].name;
        if (QThread::currentThread() == qApp->thread()) {
            pluginPage->uninstall_Plugin2(index);
            pluginPage->savePlugins();
        } else {
            QMetaObject::invokeMethod(qApp, [index]() {
                pluginPage->uninstall_Plugin2(index);
                pluginPage->savePlugins();
            }, Qt::QueuedConnection);
        }

        return QStringLiteral("已卸载插件 %1").arg(name) ;
    }
    QString rrrr = onMessageReceived(ev.msg);
    if(!rrrr.isEmpty()) return rrrr;
    // ---------- 加载插件 ----------
    if (ev.msg.startsWith(QStringLiteral("#加载插件"))) {

        QString path = ev.msg.mid(QStringLiteral("#加载插件").length()).trimmed();
        if (path.isEmpty()) {
            return QStringLiteral("错误：用法 #加载插件 <路径> dll 类型需指定dll js python只需要指定文件夹");
        }

        // ----- 自动检测类型 -----
        QFileInfo info(path);
        if (!info.exists()) {
            return QStringLiteral("错误：路径不存在 - %1").arg(path);
        }

        int type = -1;  // 最终确定的类型
        if (info.isFile() && isNativePluginSuffix(info.suffix())) {
            // 原生动态库（Win .dll / macOS .dylib / Linux .so），默认以 64 位方式加载（内部自动降级 32 位）
            type = 1;
        } else if (info.isDir()) {
            // 检查入口文件，优先 Python
            QString pyPath = path + QStringLiteral("/main.py");
            QString jsPath = path + QStringLiteral("/main.js");
            if (QFile::exists(pyPath)) {
                type = 0;   // Python
            } else if (QFile::exists(jsPath)) {
                type = 3;   // JS
            } else {
                return QStringLiteral("错误：文件夹 %1 中没有 main.py 或 main.js，无法加载").arg(path);
            }
        } else {
            return QStringLiteral("错误：路径既不是原生插件库文件（%1），也不是插件文件夹 - %2")
                    .arg(nativePluginFilters().join(QStringLiteral(" / ")), path);
        }

        // ----- 执行加载（在主线程）-----
        QString resultMsg;
        if (QThread::currentThread() == qApp->thread()) {
            QList<int> dummy;
            resultMsg = pluginPage->LoadPlugin(path, type, true, dummy);
        } else {
            QMetaObject::invokeMethod(qApp, [path, type, &resultMsg]() {
                QList<int> dummy;
                resultMsg = pluginPage->LoadPlugin(path, type, true, dummy);
            }, Qt::QueuedConnection);
        }

        if (!resultMsg.isEmpty())
            return QStringLiteral("加载插件失败，错误内容：")+resultMsg;
        else {
            pluginPage->savePlugins();
            return QStringLiteral("加载成功 发送 [#插件列表]() 查看");

        }
    }
    if (ev.msg == QStringLiteral("#扫描插件")) {
        QString result;
        result.reserve(4096);
        result.append(QStringLiteral("**📂 可用插件文件（点击加载）**\n"));

        QStringList dirs = {QStringLiteral("plugin"), QStringLiteral("plugins")};
        for (const QString &dirName : dirs) {
            QDir dir(dirName);
            if (!dir.exists()) {
                result.append(QStringLiteral("\n**%1** 目录不存在\n").arg(dirName));
                continue;
            }

            result.append(QStringLiteral("\n**%1** 目录:\n>").arg(dirName));

            // 原生动态库后缀随平台变化，不能写死 "*.dll"（见 global.h 的 nativePluginFilters）
            const QStringList nativeFiles = dir.entryList(nativePluginFilters(), QDir::Files, QDir::Name);
            const QStringList subDirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);

            if (nativeFiles.isEmpty() && subDirs.isEmpty()) {
                result.append(QStringLiteral("  (空)\n"));
                continue;
            }

            // 原生动态库文件
            for (const QString &dll : nativeFiles) {
                QString fullPath = dirName + QStringLiteral("/") + dll;
                result.append(QStringLiteral("  `%1` [加载](#加载插件 %2)\n").arg(dll, fullPath));
            }

            // 文件夹
            for (const QString &sub : subDirs) {
                QString fullPath = dirName + QStringLiteral("/") + sub;
                QString pyPath = fullPath + QStringLiteral("/main.py");
                QString jsPath = fullPath + QStringLiteral("/main.js");
                bool hasPy = QFile::exists(pyPath);
                bool hasJs = QFile::exists(jsPath);


                if (hasPy) {
                    result.append(QStringLiteral("  `%1`").arg(sub));
                    result.append(QStringLiteral(" [加载](#加载插件 %1/)").arg(fullPath));
                } else if (hasJs) {
                    result.append(QStringLiteral("  `%1`").arg(sub));
                    result.append(QStringLiteral(" [加载](#加载插件 %1/)").arg(fullPath));
                } else {
                    continue;
                }
                result.append(QStringLiteral("\n"));
            }
        }

        result.append(QStringLiteral("\n💡 点击加载按钮自动识别类型：DLL 或 Python/JS（优先 Python）"));
        return result;
    }
    if(ev.msg==QStringLiteral("webui"))
    {
        if(ev.type == 2 || ev.type == 3)
        {
            int port=g_config[QStringLiteral("webhook_p")].toInt();
            return QStringLiteral("%1://%2:%3/webui/index.html?token=%4").arg(g_config[QStringLiteral("SSL")].toBool() ? QStringLiteral("https") : QStringLiteral("http"),g_ip).arg(port).arg(ws_token);
        }
        return QStringLiteral("请在 私聊环境获取链接 否则其他人登录可恶意操作");
    }
    if(ev.msg==QStringLiteral("重启框架"))
    {
        return QStringLiteral("发送[#确认重启框架]() 来重启");
    }
    if(ev.msg==QStringLiteral("#确认重启框架"))
    {
        QJsonObject obj;
        obj[QStringLiteral("msgid")] = ev.msgId;
        obj[QStringLiteral("type")]   = ev.type;
        obj[QStringLiteral("openid")] = ev.groupId;
        obj[QStringLiteral("time")]   = QDateTime::currentSecsSinceEpoch();
        obj[QStringLiteral("appid")]  = ev.appid;
        g_config[QStringLiteral("zdcq")] = obj;
        saveConfig();   // 必须同步写入磁盘
        restartFramework();
        return QStringLiteral("正在重启");
    }
    if(ev.msg==QStringLiteral("#更新框架"))
    {

        return checkUpdate(ev);
    }
    if(ev.msg==QStringLiteral("#确认更新框架"))
    {
        #ifdef _WIN32
        if(!__cqkj) return QStringLiteral("请发送 [#更新框架]() 来检查是否需要更新");

            QString appDir = QCoreApplication::applicationDirPath();
            QString exePath = QDir(appDir).filePath(QStringLiteral("纯白铃32.exe"));
            if (!QFile::exists(exePath))
                return QStringLiteral("纯白铃32.exe 不存在 或 运行失败 需要这个才能更新框架");

            std::wstring exe = exePath.toStdWString();
            std::wstring args = L" http";   // 注意参数前有空格
            std::wstring cmdLine = exe + args;

            STARTUPINFOW si = { sizeof(si) };
            PROCESS_INFORMATION pi;
            if (CreateProcessW(nullptr, &cmdLine[0], nullptr, nullptr, FALSE,
                               CREATE_NEW_CONSOLE, nullptr, nullptr, &si, &pi)) {
                QJsonObject obj;
                obj[QStringLiteral("msgid")] = ev.msgId;
                obj[QStringLiteral("type")]   = ev.type;
                obj[QStringLiteral("openid")] = ev.groupId;
                obj[QStringLiteral("time")]   = QDateTime::currentSecsSinceEpoch();
                obj[QStringLiteral("appid")]  = ev.appid;
                g_config[QStringLiteral("zdcq")] = obj;
                saveConfig();   // 必须同步写入磁盘
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                QCoreApplication::quit();
                return QString();
            }


        return QStringLiteral("启动失败（CreateProcess 返回错误）");
        #else
        // Linux：和「检查更新 → 前往下载」共用同一套更新逻辑（qcLinuxUpdateApply）
        const QString linuxPkgUrl = getLatestDownloadUrl();
        if (linuxPkgUrl.isEmpty()) {
            return QStringLiteral("未找到 Linux 版本的更新包，请检查仓库 release");
        }

        // 保存回复上下文（重启后由 zdcq 发「更新完成」）
        QJsonObject obj;
        obj[QStringLiteral("msgid")]  = ev.msgId;
        obj[QStringLiteral("type")]   = ev.type;
        obj[QStringLiteral("openid")] = ev.groupId;
        obj[QStringLiteral("time")]   = QDateTime::currentSecsSinceEpoch();
        obj[QStringLiteral("appid")]  = ev.appid;
        g_config[QStringLiteral("zdcq")] = obj;
        saveConfig();   // 必须同步写入磁盘

        const QString linuxApplyErr = qcLinuxUpdateApply(linuxPkgUrl);
        if (!linuxApplyErr.isEmpty())
            return linuxApplyErr;

        // 主程序退出
        QCoreApplication::quit();
        return QString(); // 成功
        #endif
    }
    if(ev.msg==QStringLiteral("关闭webui"))
    {
        setA->set_webui(false);
        return QStringLiteral("已关闭webui");
    }
    if(ev.msg==QStringLiteral("开启webui"))
    {
        setA->set_webui(true);
        return QStringLiteral("已开启webui");
    }
    if(ev.msg==QStringLiteral("botlist"))
    {
        QString res;
        res.append(QStringLiteral("#机器人列表🌴:\n"));
        for (const auto& bot : std::as_const(m_accounts)) {
            QString status = bot->online ? QStringLiteral("[在线](logout %1)") : QStringLiteral("[离线](login %1)");
            QString log;
            if(bot->unid.isEmpty())
            {
                log = QStringLiteral(">![#24px #24px](%1) %2(%3) %4\n").arg(bot->avatarPath,bot->nickname,bot->appid,status.arg(bot->appid));
            }else
                log = QStringLiteral(">![#24px #24px](https://thirdqq.qlogo.cn/qqapp/%1/%2/100) %3(%4) %5\n").arg(bot->appid,bot->unid,bot->nickname,bot->appid,status.arg(bot->appid));
            res.append(log);
        }
        res.append(QStringLiteral("#可用指令：\n[login](login {appid}) 登录指定机器人\n[logout](logout {appid}) 下线指定机器人\n"
                   "[delbot](delbot {appid}) 删除一个机器人\n[addbot](addbot {appid,secret,type,markdown,wsIntents}) 添加一个机器人\n[boterr](boterr {appid}) 查看最后错误日志"));
        return  res;
    }else if(ev.msg.startsWith(QStringLiteral("boterr")))
    {
        QString appid_str;
        int cnt = extractParams(ev.msg, QStringLiteral("boterr"), 0, appid_str);
        if (cnt == -1) return QStringLiteral("boterr 缺少appid参数");
        int appid = appid_str.toInt();
        if (g_CW.contains(appid))
        {
            auto *cw = g_CW[appid];
            return QStringLiteral("以下是机器人最后错误:\n> ")+ cw->m_info->err+QStringLiteral("\n\n如果是空代表无错误");
        }else return QStringLiteral("查看最后错误的appid 未添加在 账号列表");
    }else if(ev.msg.startsWith(QStringLiteral("addadmin"))){
        QString appid_str,user;
        int cnt = extractParams(ev.msg, QStringLiteral("boterr"), 0, appid_str,user);
        if (cnt <= 1) return QStringLiteral("addadmin 缺少appid参数 或 ID 参数");
        int appid = appid_str.toInt();
        int index = accinfo(appid);
        if(index==-1) return QStringLiteral("appid对应机器人不存在");
        QString &admin = m_accounts[index]->admin;
        if(admin.contains(user)) return QStringLiteral("对应id已经添加到 管理列表");
        admin.append(QStringLiteral(" "));
        admin.append(user);
        admin.replace(QStringLiteral("  "),QStringLiteral(" "));
        accountPage->saveAccounts( m_accounts[index].get());
        return QStringLiteral("添加 %1 为 %2 管理员").arg(user,m_accounts[index]->nickname);


    }else if(ev.msg.startsWith(QStringLiteral("deladmin"))){
        QString appid_str,user;
        int cnt = extractParams(ev.msg, QStringLiteral("boterr"), 0, appid_str,user);
        if (cnt <= 1) return QStringLiteral("addadmin 缺少appid参数 或 ID 参数");
        int appid = appid_str.toInt();
        int index = accinfo(appid);
        if(index==-1) return QStringLiteral("appid对应机器人不存在");
        QString &admin = m_accounts[index]->admin;
        if(!admin.contains(user)) return QStringLiteral("对应id不存在 管理列表");

        admin.remove(user);
        admin.replace(QStringLiteral("  "),QStringLiteral(" "));
        admin.replace(QStringLiteral("  "),QStringLiteral(" "));
        accountPage->saveAccounts( m_accounts[index].get());
        return QStringLiteral("从 %1 删除 %2 管理员").arg(m_accounts[index]->nickname,user);

    }
    return QString();
}

void restartFramework()
{
    // 指令「#确认重启框架」和标题栏「快速重启」按钮共用。
    // 这里**只打标记 + 退出事件循环**，真正的清理统一在 main() 尾部做（全程序唯一一处），
    // 尾部清理完看到这个标记才拉起新进程。
    // 顺序不能换：新进程必须等旧进程把 LMDB 环境放掉才能打开同名环境。
    QMetaObject::invokeMethod(qApp, []() {
        g_restartRequested = true;
        qApp->quit();
    }, Qt::QueuedConnection);
}

// 插件名指令的前缀：必须发「AA插件名」才查这个插件的指令。
// 直接用插件名会跟插件自己注册的指令撞车（如插件叫「签到」），所以统一加前缀。
static const QString kCmdListPluginPrefix = QStringLiteral("AA");

// ==================== 指令整理：按长度排版 ====================
// 给「指令列表」和「AA插件名」共用：把一串指令词 / 插件名排成可点列表。
// 排版规则（用户定的）：
//   · 标题一行（#指令列表 / #插件名），然后每行都以 ">" 开头（QQ 的引用块），末尾再补一行 ">"；
//   · 先按字数升序排（同字数按名字排），每档单独起行；
//   · 2 字（含 1 字）一行 5 个、3 字 4 个、4 字 3 个、5~6 字 2 个、7 字及以上一行 1 个；
//   · 每项 = [词](目标) —— prefixLink=true 时目标是 "AA词"（插件名列表用，点一下发 AA插件名），
//     否则保留原来的空链接 [词]()（插件指令列表用，点一下还是发原指令，不能被 AA 污染）；
//   · 行内分隔固定为 " | "（两侧空格要留着）。
static QString layoutCmdLinks(const QString &title, QStringList words, bool prefixLink)
{
    if (words.isEmpty()) return QString();

    // 去空白 + 忽略大小写去重（同一条指令被两个插件注册过只留一条）
    QStringList list;
    list.reserve(words.size());
    QSet<QString> seen;
    for (const QString &w : std::as_const(words)) {
        const QString t = w.trimmed();
        if (t.isEmpty()) continue;
        const QString k = t.toLower();
        if (seen.contains(k)) continue;
        seen.insert(k);
        list.append(t);
    }
    if (list.isEmpty()) return QString();

    std::sort(list.begin(), list.end(), [](const QString &a, const QString &b) {
        if (a.size() != b.size()) return a.size() < b.size();
        return a < b;
    });

    QString out = title;
    out.append('\n');
    for (int i = 0; i < list.size(); ) {
        const int len = list[i].size();
        const int perLine = (len <= 2) ? 5
                          : (len == 3) ? 4
                          : (len == 4) ? 3
                          : (len <= 6) ? 2 : 1;
        int end = i + 1;
        while (end < list.size() && list[end].size() == len) ++end;   // 同字数的一段
        for (int k = i; k < end; k += perLine) {
            QStringList row;
            for (int m = k; m < end && m < k + perLine; ++m) {
                const QString &w = list[m];
                // 插件名要带 AA（裸名和插件指令撞车）；插件指令本身必须原样发出去
                row.append(prefixLink
                           ? QStringLiteral("[%1](%2)").arg(w, kCmdListPluginPrefix + w)
                           : QStringLiteral("[%1]()").arg(w));
            }
            out.append('>');
            out.append(row.join(QStringLiteral(" | ")));
            out.append('\n');
        }
        i = end;
    }
    out.append('>');
    return out;
}

QString admin_zl(AccountInfo *info,MessageEvent &ev)
{
    // ==================== 指令整理（「指令列表」/「AA插件名」） ====================
    // 权限：默认只给超管 / 机器人管理；账号勾了「指令列表公开」(cmdlist_all) 后群里所有人都能用，
    //       其它指令的权限一点不变（下面 member_role > 2 那道照旧）。
    // 群里要艾特机器人；私聊 / 后台 at_you 本来就是 true，直接可用。
    if (info && ev.at_you && (info->cmdlist_all || ev.member_role <= 2)) {
        // 1) 「指令列表」→ 全部可用插件的名字，按长度排版成可点列表；
        // 2)「AA插件名」→ 这个插件可用的指令，同样按长度排版。
        //    ⚠ 必须带 AA 前缀：裸插件名会跟插件自己注册的指令撞车（插件叫「签到」时尤其明显）。
        if (ev.msg == QStringLiteral("指令列表") || ev.msg == QStringLiteral("#指令列表")) {
            const QString out = layoutCmdLinks(QStringLiteral("#指令列表"),
                                               pluginPage->enabledPluginNames(ev.appid), true);
            return out.isEmpty() ? QStringLiteral("当前没有可用的插件") : out;
        }
        {
            // 「AA插件名」= 插件名指令（前缀忽略大小写，插件名忽略大小写）
            const QString key = ev.msg.trimmed();
            if (key.startsWith(kCmdListPluginPrefix, Qt::CaseInsensitive)) {
                const QString pname = key.mid(kCmdListPluginPrefix.size()).trimmed();
                if (!pname.isEmpty()) {
                    for (const PluginInfo &p : std::as_const(m_pluginList)) {
                        if (!p.enabled) continue;
                        if (p.appid.contains(ev.appid)) continue;      // 这个插件对该机器人禁用
                        if (p.name.trimmed().compare(pname, Qt::CaseInsensitive) != 0) continue;
                        const QString out = layoutCmdLinks(QStringLiteral("#") + p.name.trimmed(),
                                                           pluginPage->pluginCommandWordsOf(p, ev.appid), false);
                        return out.isEmpty() ? QStringLiteral("插件「%1」没有可用的指令").arg(p.name) : out;
                    }
                    // 没匹配到任何插件 → 不拦这条消息（可能只是插件自己注册的 "AA…" 指令），
                    // 继续走后面的插件分发。
                    return QString();
                }
            }
        }
    }

    if(ev.member_role>2){

        if(!info->cbl) return QString();
        if(ev.msg==QStringLiteral("#纯白铃铛") || ev.msg.startsWith(QStringLiteral("纯白铃")) )
        {
            return             QStringLiteral("**普通权限**\n>[我的ID]() 获取ID\n>[代管列表]() 查看本群代管\n[修改昵称]() <新昵称>\n\n"
                    "**群管理**\n>"
                    "[踢]() <艾特> 移除某个成员\n>"
                    "[撤回]() <艾特> <条数> 可能有接口频率限制(不指定用户时撤回机器人)\n>"
                    "[禁言]() <艾特> <秒> \n>"
                    "[解禁]() <艾特> 解除禁言某个人\n>"
                    "[免验证]() <艾特> 删除某人的验证\n>"
                    "[铃铛商店]() 一个全局商店\n>"
                    "[一键解禁]() 批量解除\n>"
                    "[禁言列表]() 获取禁言列表\n>"
                    "[本群状态]() 查看开启列表\n>"
                    "[开入群验证]() | [关入群验证]()\n>"

                    "[获取加群列表]() 获取申请加群列表\n"
                    "[添加本群代管]() | [删除本群代管]()\n>"
                    "[开申请加群提示]() | [关申请加群提示]()\n>"
                    "[开自动同意加群]() | [关自动同意加群]()\n>"
                    "[设置自动同意加群答案]()\n>"
                    "[开刷屏检测](设置刷屏检测) | [关刷屏检测](取消刷屏检测)\n>"
                    "[开自动撤回]() | [开自动撤回50]() | [关自动撤回]() 本群发出去的消息撤回(秒数在电脑端设；开自动撤回后面可跟任意百分比1~99，如[开自动撤回30]，不带数字=100%)\n>"
                    "[开入群提示](设置入群提示) | [关入群提示](取消入群提示)\n>[开退群提示](设置退群提示) | [关退群提示](取消退群提示)\n\n---\n\n需要群主或者管理才能触发指令");
        }
        return QString();
    }
    if(ev.msg==QStringLiteral("#纯白铃铛") || ev.msg.startsWith(QStringLiteral("纯白铃")))
    {
        int js=0,dll=0,dll32=0,python=0;
        for(const auto & p :std::as_const(m_pluginList))
        {
            if(p.type==0) python++;
            else if(p.type ==1) dll++;
            else if(p.type ==2) dll32++;
            else if(p.type ==3) js++;
        }
        return
            QString(
            QStringLiteral("**普通权限**\n>[我的ID]() 获取ID\n>[代管列表]() 查看本群代管\n[修改昵称]() <新昵称>\n\n"
            "**群管理**\n>"
            "[踢]() <艾特> 移除某个成员\n>"
            "[撤回]() <艾特> <条数> 可能有接口频率限制(不指定用户时撤回机器人)\n>"
            "[禁言]() <艾特> <秒> \n>"
            "[解禁]() <艾特> 解除禁言某个人\n>"
           "[免验证]() <艾特> 删除某人的验证\n>"
           "[铃铛商店]() 一个全局商店\n>"
           "[一键解禁]() 批量解除\n>"
           "[禁言列表]() 获取禁言列表\n>"
           "[本群状态]() 查看开启列表\n>"
           "[开入群验证]() | [关入群验证]()\n>"
            "[开自动撤回]() | [关自动撤回]()\n>"
            "[获取加群列表]() 获取申请加群列表\n"
            "[添加本群代管]() | [删除本群代管]()\n>"
            "[开申请加群提示]() | [关申请加群提示]()\n>"
            "[开自动同意加群]() | [关自动同意加群]()\n>"
            "[设置自动同意加群答案]()\n>"
            "[开刷屏检测](设置刷屏检测) | [关刷屏检测](取消刷屏检测)\n>"
            "[开自动撤回]() | [开自动撤回50]() | [关自动撤回]() 本群发出去的秒数撤回(秒数在电脑端设；开自动撤回30=本群按30%撤，不带数字=100%)\n>"
            "[开入群提示](设置入群提示) | [关入群提示](取消入群提示)\n>[开退群提示](设置退群提示) | [关退群提示](取消退群提示)\n\n"

            "**管理**\n"
            ">[取]() 获取某条信息原始数据\n"
            ">[md]() 复读指令\n"
            ">[重启框架]() 字面意思\n"
            ">[接口测试]() 字面意思\n\n"
            ">[数据统计]() 查看机器人收发统计\n\n"
            "**插件相关**\n"
            ">JS:%1 | Python:%4\nDLL:%2 | DLL32:%3\n>"
            "[#插件启用]() <序号>\n>[#插件禁用]() <序号>\n>[#插件列表]() | [#插件列表A]()\n>"
            "[指令列表]() 按插件看全部指令（发 AA插件名 看单个插件的指令）\n\n"
            "**其他**\n"
            ">[开启拟人]() | [关闭拟人]()\n"
            ">[%5]() 启用或取消白名单系统\n"
            ">[%6]() {群id|好友id} 设置白名单\n"
            ">[%7]() {群id|好友id} 取消白名单\n\n"
            "**机器人设置**\n"
            ">[login]() <appid> 登录某个机器人\n"
            ">[logout]() <appid> 下线某个bot\n"
            ">[delbot]() <appid> 删除某个bot\n"
            "\n\n---\n\n"
            "**下面为超级管理员可用**\n"
            ">[webui]() 网页ui\n"
            "[关闭webui]() | [开启webui]()\n\n"
            "**插件管理**\n>"
            "[#启用插件]() <序号>\n>"
            "[#禁用插件]() <序号>\n>"
            "[#重载插件]() <序号>\n>"
            "[#卸载插件]() <序号>\n>"
            "[#加载插件]() <路径>\n>"
            "[#扫描插件]()\n\n"

            "**机器人管理**\n"

            ">[boterr]() <appid> 查看最后登录错误\n"
            ">[botlist]() 查看框架机器人列表\n"
            ">[addbot]() <appid> <secret> \n"
            ">[addbot2]() 二维码登录 \n"
            ">[addadmin]() <appid> <ID> 为某个bot添加一个管理员\n"
            ">[deladmin]() <appid> <ID> 删除某个bot一个管理员\n\n"
            "**框架相关**\n"
            ">[#重启框架]()\n>[#更新框架]()\n"

                       ">'<>'为必填 '{}'可选\n>以上指令需要艾特 机器人才能触发"))
                        .arg(js).arg(dll).arg(dll32).arg(python)

                        .arg(info->bai_qy.isEmpty() ? QStringLiteral("未设置") : info->bai_qy,
                 info->bai_sr.isEmpty() ? QStringLiteral("未设置") : info->bai_sr,
                 info->bai_sc.isEmpty() ? QStringLiteral("未设置") : info->bai_sc);
    }
    if (ev.msg.contains(QStringLiteral("取"))) {
        QRegularExpression nonChinese(QStringLiteral("[^\\x{4E00}-\\x{9FA5}]"));
        QString onlyChinese = ev.msg;
        onlyChinese.remove(nonChinese);  // 移除所有非基本汉字
        if (onlyChinese == QStringLiteral("取")) {
            return QStringLiteral("```python\n")+ev.raw+QStringLiteral("\n```");
        }
    }
    if(!ev.at_you) return QString();

    if (ev.msg == QStringLiteral("#插件列表")) {
        // 你已有的代码，保持不变
        QString res;
        res.reserve(1024);
        res.append(QStringLiteral("**插件列表**\n"));
        for (int i = 0; i < m_pluginList.size(); ++i) {
            auto &p = m_pluginList[i];
            res.append(QStringLiteral(">"));
            res.append(QString::number(i));
            res.append(QStringLiteral("."));
            if (p.type == 0)  res.append(QStringLiteral("[Py] "));
            else if (p.type == 1) res.append(QStringLiteral("[x64] "));
            else if (p.type == 2) res.append(QStringLiteral("[x32] "));
            else if (p.type == 3) res.append(QStringLiteral("[JS] "));
            res.append(p.name);

            if (!p.appid.contains(ev.appid))
                res.append(QStringLiteral(" [禁用](#插件禁用"));
            else
                res.append(QStringLiteral(" [启用](#插件启用"));
            res.append(QString::number(i));
            res.append(QStringLiteral(") "));
            res.append(QStringLiteral("[卸载](#卸载插件"));
            res.append(QString::number(i));
            res.append(QStringLiteral(")\n"));
        }
        res.append(QStringLiteral("可用指令：\n[#插件列表]()\n>[#插件启用]() <序号>\n>[#插件禁用]()<序号>\n\n**需超管权限**\n>[#插件列表A]()\n>[#重载插件]() <序号>\n>[#启用插件]() <序号>\n>[#禁用插件]() <序号>\n>[#卸载插件]() <序号>\n>[#加载插件]() <路径>\n[#插件市场]()\n[#扫描插件]() 查看现有插件"));
        return res;
    }
    if (ev.msg == QStringLiteral("#插件列表A")) {
        // 你已有的代码，保持不变
        QString res;
        res.reserve(1024);
        res.append(QStringLiteral("**插件列表**\n"));
        for (int i = 0; i < m_pluginList.size(); ++i) {
            auto &p = m_pluginList[i];
            res.append(QStringLiteral(">"));
            res.append(QString::number(i));
            res.append(QStringLiteral("."));
            if (p.type == 0)  res.append(QStringLiteral("[Py] "));
            else if (p.type == 1) res.append(QStringLiteral("[x64] "));
            else if (p.type == 2) res.append(QStringLiteral("[x32] "));
            else if (p.type == 3) res.append(QStringLiteral("[JS] "));
            res.append(p.name);

            if (p.enabled)
                res.append(QStringLiteral(" [禁用](#禁用插件"));
            else
                res.append(QStringLiteral(" [启用](#启用插件"));
            res.append(QString::number(i));
            res.append(QStringLiteral(") "));
            res.append(QStringLiteral("[卸载](#卸载插件"));
            res.append(QString::number(i));
            res.append(QStringLiteral(")\n"));
        }
        res.append(QStringLiteral("可用指令：\n[#插件列表]() {当前bot}\n>[#插件启用]() <序号>\n>[#插件禁用]()<序号>\n\n**需超管权限**\n>[#插件列表A]()\n>[#重载插件]() <序号>\n>[#启用插件]() <序号>\n>[#禁用插件]() <序号>\n>[#卸载插件]() <序号>\n>[#加载插件]() <路径>\n[#插件市场]()\n[#扫描插件]() 查看现有插件"));
        return res;
    }

    if (ev.msg.startsWith(QStringLiteral("#插件启用"))) {

        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#插件启用"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[插件启用] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        if(!m_pluginList[index].appid.contains(ev.appid)) return QStringLiteral("当前插件已经对当前机器人是 启用状态");
        m_pluginList[index].appid.removeAll(ev.appid);
        pluginPage->savePlugins();
        /*
        QMetaObject::invokeMethod(qApp, [index]() {
            pluginPage->Enabled_Plugin(m_pluginList[index]); // 假设返回 bool

        }, Qt::BlockingQueuedConnection); // 注意：使用 BlockingQueuedConnection 会阻塞当前线程直到 lambda 执行完毕
        */
        return QStringLiteral("已启用插件 %1").arg(m_pluginList[index].name);
    }
    if (ev.msg.startsWith(QStringLiteral("#插件禁用"))) {
        QString index_ser;
        int cnt = extractParams(ev.msg, QStringLiteral("#插件禁用"), 0, index_ser);
        if (cnt == -1) return QStringLiteral("[插件禁用] 缺少序号");
        int index = index_ser.toInt();
        if (index < 0 || index >= m_pluginList.size()) {
            return QStringLiteral("错误：无效的插件序号，当前共 %1 个插件").arg(m_pluginList.size());
        }
        if(m_pluginList[index].appid.contains(ev.appid)) return QStringLiteral("当前插件已经对当前机器人是 禁用状态");
        m_pluginList[index].appid.append(ev.appid);
        pluginPage->savePlugins();
        return  QStringLiteral("已禁用插件 %1").arg(m_pluginList[index].name);
    }
    if (ev.msg== QStringLiteral("数据统计")) {
        return  info->StatT;
    }
    if(ev.msg==QStringLiteral("接口测试"))
    {
        QString resu;

        if(m_botClients.contains(info->appid_int))
        {
            resu.reserve(1024);
            QQBotClient *client = m_botClients[info->appid_int];

            resu.append(QStringLiteral("\n\n**获取用户信息**\n>"));
            resu.append( client->get_groups_members(ev.groupId,ev.user));

            resu.append(QStringLiteral("\n\n**获取群列表**\n>"));
            resu.append(client->get_groups_list(QStringLiteral("")));

            resu.append(QStringLiteral("\n\n**获取好友列表**\n>"));
            resu.append(client->get_users_list(QStringLiteral("")));

            resu.append(QStringLiteral("\n\n**获取群成员列表**\n>"));
            resu.append(client->get_members_list(ev.groupId,QString()));

            resu.append(QStringLiteral("\n\n**移除群成员**\n>"));
            resu.append(client->del_members(ev.groupId,info->unid));
            resu.append(QStringLiteral("\n\n**禁言列表**\n>"));
            resu.append(client->getGroupRestrictChatSetting(ev.groupId));



        }
        return resu;
    }
    if(ev.msg==QStringLiteral("取"))
    {
        QJsonParseError err;
        QJsonDocument dom = QJsonDocument::fromJson(ev.raw.toUtf8(), &err);
        if (err.error == QJsonParseError::NoError && !dom.isNull()) {
            return dom.toJson(QJsonDocument::Indented);
        }
        return QStringLiteral("```json\n")+ ev.raw+QStringLiteral("\n```\n");  // 若 ev.raw 是 QString，需要转为 QByteArray
    }
    if(ev.msg.startsWith(QStringLiteral("md")))
    {
        QString text = ev.msg.mid(2).trimmed(); // 删除"md"并去除前导空白
        if (text.startsWith(QStringLiteral("#python"))) {
            text = python_code3(text, ev);
        }
        return text;
    }
    if (ev.msg == QStringLiteral("开启拟人") || ev.msg == QStringLiteral("关闭拟人")) {
        if (ev.type != 0 && ev.type != 1) {
            return QStringLiteral("除群和频道外，其他类型无需手动操作");
        }
        const bool turnOn = (ev.msg == QStringLiteral("开启拟人"));
        auto *db = g_botdb.value(ev.appid, nullptr);
        if (!db) return QStringLiteral("操作失败：本地没有该机器人的数据库");
        bool isEnabled = false;
        if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gr) {
                // BIT_Ainiren：0=开 1=关
                isEnabled = (gr.bitmap & BIT_Ainiren) == 0;
                if (turnOn) gr.bitmap &= ~BIT_Ainiren;
                else        gr.bitmap |= BIT_Ainiren;
            })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
        if (turnOn) return isEnabled ? QStringLiteral("本群已开启拟人，无需重复开启") : QStringLiteral("拟人已开启");
        return !isEnabled ? QStringLiteral("本群未开启拟人，无需关闭") : QStringLiteral("拟人已关闭");
    }

    if(ev.msg==QStringLiteral("addbot2"))
    {

        QQBindLogin::instance().start([ev](bool ok, const QString& sid, const QString& qrUrl, const QString& err) {
            auto *c= m_botClients [ev.appid];

            if (ok) {
                QString text = QStringLiteral(R"(<@%1> 请在60秒内点击按钮登录\n然后没有任何反馈 发送 [纯白铃]() 看看？ 前提这个指令是开的#b:#{"keyboard":{"content":{"rows":[{"buttons":[{"action":{"data":"%2","permission":{"type":2},"type":0,"unsupport_tips":"不支持"},"id":"1","render_data":{"label":"点我登录","style":1,"visited_label":"你已点击"}}]}]}}}#b:#)");
                text = text.arg(ev.user,qrUrl);
                c->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[ADDBOT]"),text,ev.msgId);
               return;
            }
            QString text = QStringLiteral("获取登录二维码失败");
            c->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[ADDBOT]"),text,ev.msgId);
            return ;
        });
        return QStringLiteral("*");
    }
    else if(ev.msg.startsWith(QStringLiteral("addbot")))
    {
        //[addbot]() <appid> <secret> "
        QString appid_str,secret,lonin_type,emd,ev2;
        int cnt = extractParams(ev.msg, QStringLiteral("addbot"), 0, appid_str,secret);
        if (cnt <= 1) return QStringLiteral("login 缺少appid参数 secret 不想输入 发送[addbot2]() 扫码登录");
        int appid = appid_str.toInt();

        if (g_CW.contains(appid))
        {
            return QStringLiteral("机器人已经存在 不能重复添加");
        }
        addbot(appid_str.toInt(),secret,0,QStringLiteral("1"),0);
        return QStringLiteral("添加成功");
    }
    else if(ev.msg.startsWith(QStringLiteral("login")))
    {
        QString appid_str;
        int cnt = extractParams(ev.msg, QStringLiteral("login"), 0, appid_str);
        if (cnt == -1) return QStringLiteral("login 缺少appid参数");
        int appid = appid_str.toInt();

        if (g_CW.contains(appid))
        {
            auto *cw = g_CW[appid];
            if(cw->m_info->online) return QStringLiteral("机器人已经在线 无须重复登录");
            if(!cw->m_info->admin.contains(ev.user) ){
                if(ev.member_role!=1) return QStringLiteral("你非该机器人管理员 或者超管 不能执行删除");
            }
            QMetaObject::invokeMethod(qApp, [=]() {
                cw->onLoginButton();
            });
            doWork(1000);
            if(cw->m_info->err.isEmpty())
                return QStringLiteral("#提交登录\n请发送 [botlist]() 获取登录状态\n[boterr](boterr %1) 查看最后错误").arg(appid);
            return QStringLiteral("#提交登录\n请发送 [botlist]() 获取登录状态\n[boterr](boterr %1) 查看最后错误\n疑似登录错误：\n>%2").arg(appid).arg(cw->m_info->err);
        }else
        {
            return QStringLiteral("要登录的 appid 在框架账号列表不存在");
        }
    }else if(ev.msg.startsWith(QStringLiteral("logout")))
    {
        QString appid_str;
        int cnt = extractParams(ev.msg,QStringLiteral("logout"), 0, appid_str);
        if (cnt == -1) return QStringLiteral("login 缺少appid参数");
        int appid = appid_str.toInt();
        if (g_CW.contains(appid))
        {
            auto *cw = g_CW[appid];
            if(!cw->m_info->online) return QStringLiteral("机器人未在线 无须下线");
            if(!cw->m_info->admin.contains(ev.user) ){
                if(ev.member_role!=1) return QStringLiteral("你非该机器人管理员 或者超管 不能执行删除");
            }
            QMetaObject::invokeMethod(qApp, [=]() {
                cw->onLoginButton();
            });
            return QStringLiteral("下线成功 请发送 [botlist]() 获取登录状态");
        }else return QStringLiteral("要下线的 appid 在框架账号列表不存在");

    }else if(ev.msg.startsWith(QStringLiteral("delbot")))
    {
        QString appid_str;
        int cnt = extractParams(ev.msg, QStringLiteral("delbot"), 0, appid_str);
        if (cnt == -1) return QStringLiteral("delbot 缺少appid参数");
        int appid = appid_str.toInt();

        if (g_CW.contains(appid))
        {
            auto *cw = g_CW[appid];
            if(!cw->m_info->admin.contains(ev.user) ){
                if(ev.member_role!=1) return QStringLiteral("你非该机器人管理员 或者超管 不能执行删除");
            }

            QMetaObject::invokeMethod(qApp, [=]() {
                accountPage->onDeleteAccount(appid);
            });
            return QStringLiteral("删除成功");
        }
        return QStringLiteral("删除失败 appid 不存在");
    }
    QString res = handleMessage(ev,info);
    if(!res.isEmpty()){
        return res;
    }

    return upadmin(info,ev);
}

//===========================================================================================================================================我猜你在找这个
void Messages(AccountInfo *info,MessageEvent &ev) {
    if (ev.at_you && g_aiQqRouter
        && g_aiQqRouter(info->appid_int, ev.type, ev.user, ev.groupId, ev.msg, ev.msgId))
    {
        return ;
    }
    if(Blacklist::contains(info->appid_int, ev.groupId) || Blacklist::contains(info->appid_int, ev.user)) { //黑名单（按账号隔离）
        return;
    }
    //QElapsedTimer  t;
    //t.start();
    QString text,ret;
    ret = keyword->match(info->appid_int,ev.msg);
    if(ret == QStringLiteral("*")) return;
    if(!ret.isEmpty())
    {
        if(m_botClients.contains(info->appid_int))
        {
            if(ret.startsWith(QStringLiteral("#python"))) ret = python_code(ret,ev);
            if(!ret.isEmpty())
            {
                QQBotClient *client = m_botClients[info->appid_int];
                if(text.isEmpty()) text = QStringLiteral("[关键词匹配]");
                client->send_msgAsync(ev.type,ev.groupId,text,ret,ev.msgId);
                return;
            }
        }
    }

    int outlen= pluginPage->dispatch_message(ev.raw,ev);
    //qDebug() <<"dispatch_message " << t.nsecsElapsed()/1000000.0  <<"ms";
    ret= 内置指令(ev);
    if(ret.isEmpty())
        ret = admin_zl(info,ev); //机器人管理
    if(ret.isEmpty())
        ret = schedule->ppzl(ev,text,info);
    if(ret==QStringLiteral("*")) return ;
    if(!ret.isEmpty())
    {
        QQBotClient *client = m_botClients[info->appid_int];
        client->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[私有指令]"),ret,ev.msgId);
        return;
    }
    ret =ruqunhy(info,ev);
    if(ret==QStringLiteral("!!!!")) return ; //命中违禁词处罚了
    if(!ret.isEmpty() && ret!=QStringLiteral("*"))
    {
        QQBotClient *client = m_botClients[info->appid_int];
        client->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[入群提示]"),ret,ev.msgId);
        return;
    }
    ret = ai_ui->Ai_qx(info,ev);
    if(ret.isEmpty() || !ev.op){
        if(ev.subType ==0 && ev.type<=3){
            auto [index, realMsgId] = splitWrappedMsgId(ev.msgId, ev.type);
            if(index<0) return;
            int n = g_logdb [ev.type+1]->getBufferStatus(index);
            if(n >= 250) return; //255代表被处理了

            ret = ai_ui->Ai_post(info,ev,index);
        }
    }

    if(ret==QStringLiteral("*")) return;
    if(!ret.isEmpty())
    {
        QQBotClient *client = m_botClients[info->appid_int];
        if(text.isEmpty()) text = QStringLiteral("[Ai]");
        client->send_msgAsync(ev.type,ev.groupId,text,ret,ev.msgId);
        return;
    }
    // qDebug()<<"其他0:" << t.nsecsElapsed()/1000000.0  <<"ms";
    if(ev.at_you && ev.subType==0)
        botnomsg(ev.appid,ev.type,ev.groupId,ev.msgId,outlen);
}


quint32 getTimestampMs() {
    using namespace std::chrono;
    // 取 steady_clock（单调时钟，不受系统时间调整影响，适合做差值计算）
    auto now = steady_clock::now();
    auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count();
    return static_cast<quint32>(ms);
}
void addMessage(UserStat &stat,quint32 now) {
    int capacity = stat.buffer.size();
    if (capacity == 0) return; // 防御性检查

    int writePos = (stat.head + stat.count) % capacity;
    stat.buffer[writePos] = now;

    if (stat.count < capacity) {
        stat.count++;
    } else {
        stat.head = (stat.head + 1) % capacity;
    }
}

bool isSpam(const UserStat &stat, quint32 now, int threshold,int times) {
    if (stat.count < threshold) return false;

    int capacity = stat.buffer.size();
    int validCount = 0;
    for (int i = 0; i < stat.count; ++i) {
        int idx = (stat.head + i) % capacity;
        if ((now - stat.buffer[idx]) <= times) {
            if (++validCount >= threshold) return true;
        }
    }
    return false;
}
bool shuaping(AccountInfo *info, const MessageEvent &ev) {

    auto it = info->stat.find(ev.user_int);
    if (it == info->stat.end()) {
        UserStat newStat;
        newStat.buffer.resize(info->tiaoshu + 1);
        it = info->stat.insert(ev.user_int, newStat);
    }
    UserStat &stat = it.value();
    quint32 now = getTimestampMs();
    addMessage(stat,now);
    if (isSpam(stat, now, info->tiaoshu,info->times)) {

        return true;
    }
    return false;
}
QString sendapp(int appid,const QString& text,const PendingGroupEvent &evt)
{
    QString sentText = text;
    sentText.replace("{群名}",evt.gname);


    if(sentText.contains("#python"))
        sentText = python_code4(sentText, appid,evt.user,evt.username);
    else {

        if(sentText.contains("{艾特}"))
        {
            QString nat;
            int estimatedLen = evt.user.size() * 36; // 视实际 ID 长度调整，也可遍历一次精确计算
            nat.reserve(estimatedLen);

            bool first = true;
            for(const auto &id : std::as_const(evt.user))
            {
                if(!first)
                    nat.append(",");
                first = false;
                nat.append("<@").append(id).append(">");
            }

            sentText.replace("{艾特}",nat);
        }

        if(sentText.contains("{ID}"))
        {
            QString result = evt.user.join(",");
            sentText.replace("{ID}",result);
        }
        if(sentText.contains("{数量}")) sentText.replace("{数量}",QString::number(evt.user.size()));

        if(sentText.contains("{头像}"))
        {
            QString nat;
            int estimatedLen = evt.user.size() * 32*4;
            nat.reserve(estimatedLen);
            for(const auto &id : std::as_const(evt.user))
            {
                QString hh = QString("![#24px #24px](https://thirdqq.qlogo.cn/qqapp/%1/%2/100)\n").arg(appid).arg(id);
                nat.append(hh);
            }
            sentText.replace("{头像}",nat);
        }
        if(sentText.contains("{混合}"))
        {
            QString nat;
            int estimatedLen = evt.user.size() * 32*4; // 视实际 ID 长度调整，也可遍历一次精确计算
            nat.reserve(estimatedLen);
            int i=0;
            for(const auto &id : std::as_const(evt.user))
            {
                QString hh = QString("![#24px #24px](https://thirdqq.qlogo.cn/qqapp/%1/%2/100) <@%3>\n").arg(appid).arg(id,id);
                nat.append(hh);
                i++;
            }
            sentText.replace("{混合}",nat);
        }
        if(sentText.contains("{混合x}"))
        {
            QString nat;
            int estimatedLen = evt.user.size() * 32*4; // 视实际 ID 长度调整，也可遍历一次精确计算
            nat.reserve(estimatedLen);
            int i=0;
            for(const auto &id : std::as_const(evt.user))
            {
                QString hh = QString("![#24px #24px](https://thirdqq.qlogo.cn/qqapp/%1/%2/100) %3\n").arg(appid).arg(id,evt.username[i]);
                nat.append(hh);
                i++;
            }
            sentText.replace("{混合}",nat);
        }
        if(sentText.contains("{昵称}"))
        {
            QString nat;
            int estimatedLen = evt.username.size() * 32*4; // 视实际 ID 长度调整，也可遍历一次精确计算
            nat.reserve(estimatedLen);
            for(const auto &username : std::as_const(evt.username))
            {
                nat.append(username).append(" ");
            }

            sentText.replace("{昵称}",nat);
        }

    }
    return sentText;

}
static int parseTimeUnit(const QString &unit) {
    static const QMap<QString, int> unitMap = {
        {"秒", 1}, {"s", 1},
        {"分钟", 60}, {"分", 60}, {"min", 60}, {"m", 60},
        {"月", 30 * 24 * 3600}, {"month", 30 * 24 * 3600}
    };
    return unitMap.value(unit.toLower(), -1);
}

// 解析禁言命令，返回 {ID, 禁言秒数}，失败时秒数返回负数
static std::pair<QString, int> parseBanCommand(const QString &msg) {
    // 1. 预处理：去掉常见的 @ 提及符号，只保留核心内容
    //    ⚠ 先删 <@! 再删 <@：平台的 at 有两种写法（<@id> / <@!id>），
    //      少删一个「!」整条正则就失配，指令会变成"解析失败"。
    QString clean = msg;
    clean.remove("<@!");
    clean.remove("<@");
    clean.remove(">");
    clean = clean.trimmed();

    // 2. 定义正则（ID必须是32位十六进制）
    QString idPattern = "[0-9a-fA-F]{32}";


    static const QRegularExpression re1(
        "^\\s*禁言\\s*(" + idPattern + ")"           // 组1: ID
                                       "(?:\\s+(\\d+)\\s*(秒|分钟|分|月|s|m|min|month)?)?\\s*$"
        );


    static const QRegularExpression re2(
        "^\\s*禁言\\s*(\\d+)\\s*(秒|分钟|分|月|s|m|min|month)?"  // 组1:数字, 组2:单位
        "\\s+(" + idPattern + ")\\s*$"                           // 组3: ID
        );

    // 模式3: 目标在前 —— "<@id> 禁言 60"（群里更自然的写法）。形状和 re1 一样：ID=1 数字=2 单位=3
    //        数字同样可以省略（"@某人 禁言" = 默认 30 秒），和 re1 保持一致
    static const QRegularExpression re3(
        "^\\s*(" + idPattern + ")\\s*禁言(?:\\s*(\\d+)\\s*(秒|分钟|分|月|s|m|min|month)?)?\\s*$"
        );

    QRegularExpressionMatch match = re1.match(clean);
    bool isTimeFirst = false;

    if (!match.hasMatch()) {
        match = re3.match(clean);
        if (!match.hasMatch()) {
            match = re2.match(clean);
            isTimeFirst = true;
            if (!match.hasMatch()) {
                return {"", -1}; // 解析失败
            }
        }
    }

    QString id;
    int seconds = 30; // 默认30秒

    if (!isTimeFirst) {
        // 情况A：ID在组1，数字在组2，单位在组3
        id = match.captured(1);
        QString numStr = match.captured(2);
        QString unit = match.captured(3);

        if (!numStr.isEmpty()) {
            int multiplier = 1;
            if (!unit.isEmpty()) {
                multiplier = parseTimeUnit(unit);
                if (multiplier < 0) return {"", -2}; // 未知单位
            }
            seconds = numStr.toInt() * multiplier;
            if (seconds <= 0) seconds = 30;
        }
    } else {
        // 情况B：数字在组1，单位在组2，ID在组3
        QString numStr = match.captured(1);
        QString unit = match.captured(2);
        id = match.captured(3);

        int multiplier = 1;
        if (!unit.isEmpty()) {
            multiplier = parseTimeUnit(unit);
            if (multiplier < 0) return {"", -2};
        }
        seconds = numStr.toInt() * multiplier;
        if (seconds <= 0) seconds = 30;
    }

    return {id, seconds};
}
static QPair<QString, int> parseRecallCommand(const QString &msg) {
    // 1. 预处理：去掉 "撤回" 前缀，去除尖括号，去除“条”字
    QString clean = msg;
    clean.remove("撤回");
    clean.remove("<@!");     // 同 parseBanCommand：<@id> / <@!id> 两种 at 写法都要吃掉
    clean.remove("<@");
    clean.remove(">");
    clean.remove("条");      // 忽略单位后缀
    clean = clean.trimmed();

    // 2. 定义 ID 正则（32位十六进制）
    const QString idPattern = "[0-9a-fA-F]{32}";

    // 3. 匹配各种组合（顺序任意，数字可选）
    // 模式1: ID 数字 (ID在前)
    static const QRegularExpression re1("^\\s*(" + idPattern + ")\\s+(\\d+)\\s*$");
    // 模式2: 数字 ID (数字在前)
    static const QRegularExpression re2("^\\s*(\\d+)\\s+(" + idPattern + ")\\s*$");
    // 模式3: 只有 ID (无数字 → 默认1条)
    static const QRegularExpression re3("^\\s*(" + idPattern + ")\\s*$");
    // 模式4: 只有数字 (无 ID → 撤回自己的)
    static const QRegularExpression re4("^\\s*(\\d+)\\s*$");

    // 模式0: 光秃秃一句「撤回」（没目标也没条数）→ 撤机器人自己最近 1 条。
    //        条数默认 1，和「撤回 <@id>」一致，不用非得写数字。
    if (clean.isEmpty()) return qMakePair(QString(), 1);

    QRegularExpressionMatch match;

    if ((match = re1.match(clean)).hasMatch()) {
        return qMakePair(match.captured(1), match.captured(2).toInt());
    }
    if ((match = re2.match(clean)).hasMatch()) {
        return qMakePair(match.captured(2), match.captured(1).toInt());
    }
    if ((match = re3.match(clean)).hasMatch()) {
        return qMakePair(match.captured(1), 1);   // 默认1条
    }
    if ((match = re4.match(clean)).hasMatch()) {
        return qMakePair(QString(), match.captured(1).toInt()); // 无ID
    }

    // 完全无法解析
    return qMakePair(QString(), -1);
}

// 撤回指令：两种语序都认（「撤回 [<@id>] [条数]」/「<@id> 撤回 [条数]」），
// 且**必须能解析出条数**才算命令 —— 否则「撤回不了」这种聊天会被当成指令。
// 判定和执行共用这一个函数，免得两边口径漂移。
static bool isRecallCmd(const QString &msg)
{
    if (!msg.contains(QStringLiteral("撤回"))) return false;
    // 「开/关自动撤回」是开关指令，别被「撤回」两个字带进来（它们本来也解析不出条数，这里是兜底）
    if (msg.startsWith(QStringLiteral("开自动撤回")) || msg.startsWith(QStringLiteral("关自动撤回")))
        return false;
    return parseRecallCommand(msg).second >= 0;
}

// ==================== 「指令 + 目标」的严格匹配 ====================
// 聊天里随手带个「踢」「解禁」再加个 @ 人，不该被当成指令执行。口径统一成：
//   整句 = 指令词 + 一个目标，前后不许再有多余的字（框架已过滤机器人的 at，at 只会是别人）。
//   两种语序都认：词在前「踢 <@某人>」、目标在前「<@某人> 踢」（群里更自然的写法）。
//   目标 = <@openid> / <@!openid>（内容不限定 32 位，频道场景可能是别的 uid）
//        或裸的 32 位 id；allowNumId=true 时还认纯数字 id（代管用）。
// 返回目标 id；不匹配返回空 → 调用方当聊天放过去，一个字都不回。
static QString matchAtCmd(const QString &msg, const QString &word, bool allowNumId = false)
{
    const QString w = QRegularExpression::escape(word);
    const QString at = QStringLiteral("<@!?([^>]{1,80})>");

    // ① 词在前：踢 <@某人> / 踢 32位id
    //    （带时间尾巴的禁言不走这里，它有自己的 parseBanCommand）
    const QString target = allowNumId
        ? QStringLiteral("(?:<@!?([^>]{1,80})>|([0-9a-fA-F]{32})|(\\d{1,10}))")
        : QStringLiteral("(?:<@!?([^>]{1,80})>|([0-9a-fA-F]{32}))");
    const QRegularExpressionMatch m1 =
        QRegularExpression(QStringLiteral("^\\s*") + w + QStringLiteral("\\s*") + target
                           + QStringLiteral("\\s*$")).match(msg);
    if (m1.hasMatch()) {
        if (!m1.captured(1).isEmpty()) return m1.captured(1);   // <@id>
        if (!m1.captured(2).isEmpty()) return m1.captured(2);   // 裸 32 位 id
        return m1.captured(3);                                  // 纯数字 id（allowNumId）
    }

    // ② 目标在前：<@某人> 踢 —— 后面不许再有任何字（不然就是聊天）
    const QRegularExpressionMatch m2 =
        QRegularExpression(QStringLiteral("^\\s*") + at + QStringLiteral("\\s*") + w
                           + QStringLiteral("\\s*$")).match(msg);
    if (m2.hasMatch()) return m2.captured(1);

    return QString();
}

// ==================== 群管指令的权限判定 ====================
// member_role 取值见 qqbotclient.h：1超管 2机器人管理 3群主 4群管 5代管 6群成员。
// 下面这批指令都写在 ruqunhy 的 if(admin) 块里，只有 role 6（普通成员）走不到那儿 ——
// 以前是**静默吞掉**，普通成员发完一个字都收不到；现在统一回一句明确的没权限。
static const char *kGroupManageDenied =
    "该命令需要 管理员 或 群主 或 代管 才能执行";

// 这个 msg 是不是「群管指令」。判断口径要和下面 if(admin){...} 里的分支保持一致，
// 否则会出现「管理员能用、普通成员却被当聊天放过去」的漏判。
static bool isGroupManageCmd(const QString &rawMsg)
{

    const QString msg = rawMsg;

    // 1) 整句指令（不带参数）
    //    ⚠ 铃铛商店**不在这**：它是面向全体成员的商店（积分靠看广告来），
    //       拦了普通成员就看不到在售列表了。同理「兑换物品」也不管。
    static const QStringList kExact = {
        QStringLiteral("一键解禁"),
        QStringLiteral("禁言列表"),
        QStringLiteral("本群状态"),
        QStringLiteral("开入群验证"),
        QStringLiteral("关入群验证"),
        QStringLiteral("获取加群列表"),
        QStringLiteral("开申请加群提示"),
        QStringLiteral("关申请加群提示"),
        QStringLiteral("开自动同意加群"),
        QStringLiteral("关自动同意加群"),
        QStringLiteral("设置刷屏检测"),
        QStringLiteral("取消刷屏检测"),
        QStringLiteral("开自动撤回"),
        QStringLiteral("关自动撤回"),
        QStringLiteral("设置入群提示"),
        QStringLiteral("取消入群提示"),
        QStringLiteral("设置退群提示"),
        QStringLiteral("取消退群提示"),
    };
    if (kExact.contains(msg)) return true;

    // 2) 参数型指令：**整句就是「指令 + 目标」才算命令**。
    //    口径必须和下面 if(admin) 里的解析完全一致（同一套 matchAtCmd / parseBanCommand /
    //    parseRecallCommand），否则会出现「管理员能用、普通成员却被当聊天放过去」或者反过来
    //    「聊天里带个禁言 + 随手 @ 个人，普通成员被糊一句没权限」。
    if (msg.startsWith(QStringLiteral("开自动撤回"))) {    // 开自动撤回[75|50]，不带数字 = 全部撤回
        return true;
    }
    // 先用 contains 粗筛：绝大多数聊天连这几个词都没有，直接跳过正则（matchAtCmd 里的正则
    // 是按词动态拼的，不像 parseBanCommand 那样能 static 缓存，别让每条消息都去编译一遍）。
    if (msg.contains(QStringLiteral("踢"))
        && !matchAtCmd(msg, QStringLiteral("踢")).isEmpty())     return true;   // 踢 <@id> / <@id> 踢
    if (msg.contains(QStringLiteral("解禁"))
        && !matchAtCmd(msg, QStringLiteral("解禁")).isEmpty())   return true;   // 解禁 <@id>
    if (msg.contains(QStringLiteral("免验证"))
        && !matchAtCmd(msg, QStringLiteral("免验证")).isEmpty()) return true;   // 免验证 <@id>
    // 代管：<@openid> / 32 位 id / 库里的纯数字 id
    if (msg.contains(QStringLiteral("添加本群代管"))
        && !matchAtCmd(msg, QStringLiteral("添加本群代管"), true).isEmpty()) return true;
    if (msg.contains(QStringLiteral("删除本群代管"))
        && !matchAtCmd(msg, QStringLiteral("删除本群代管"), true).isEmpty()) return true;
    // 禁言 / 撤回：解析函数里的正则自带 ^…$，能解析出来就说明整句就是命令
    if (msg.contains(QStringLiteral("禁言")) && parseBanCommand(msg).second >= 0) return true;
    if (isRecallCmd(msg)) return true;                      // 撤回（两种语序，见 isRecallCmd）
    if (msg.startsWith(QStringLiteral("设置自动同意加群答案"))) {   // 后面必须有关键词
        return !msg.mid(QStringLiteral("设置自动同意加群答案").length()).trimmed().isEmpty();
    }
    return false;
}


QString ruqunhy(AccountInfo *info, const MessageEvent &ev)
{
    if (ev.type != 0) return QString(); // 仅群聊
    if(ev.user.isEmpty()) return QString();
    // 群成员（role 6）发**完整**的群管指令 → 明确回一句没权限。
    // 为什么放在 if(info->cbl) 外面：群管指令总开关关着的时候，后面整块都进不去，
    // 用户照菜单敲了一份完整指令却一点反应都没有 —— 这条判断必须走在开关前面。
    if (ev.member_role >= 6 && isGroupManageCmd(ev.msg))
        return QString::fromUtf8(kGroupManageDenied);
    if(info->cbl) {
        bool admin=(ev.member_role <=3);

        if(admin)
        {
            if (ev.msg.startsWith(QStringLiteral("添加本群代管")))
            {
                // 整句只能是「添加本群代管 + 一个 @人 / 32位openid / 数字id」，多一个字当聊天
                const QString QID = matchAtCmd(ev.msg, QStringLiteral("添加本群代管"), true);
                if (QID.isEmpty()) return QString();
                int id = QID.toInt();
                if(QID.size()==32)
                {
                    auto *db = g_botdb[info->appid_int];

                    QString text ;
                    id =  db->getOrUpdateUser(QID,text);
                }

                if(id<=0) return QStringLiteral("添加的ID：#1 异常 可能从来没记录该用户 请让该用户发言一次").arg(id);
                for (int i = 0; i < 20; ++i) {
                    if (ev.qid[i] == id) {

                        return QStringLiteral("该ID:%1 已经添加在代管列表").arg(id);
                    }

                }
                auto *db = g_botdb[info->appid_int];
                GroupRecord2 gid;
                db->getGroupInfo(ev.groupId, gid);
                for (int i = 0; i < 20; ++i) { //懒得记录空位置了
                    if (ev.qid[i] == 0) {
                        gid.qid[i]=id;
                        db->addGroup(ev.groupId, gid);
                        return QStringLiteral("添加代管成功 该用户目前可以使用机器人 管理员指令");
                    }

                }
                return QStringLiteral("添加代管失败 代管上线20位 已经达到上限制");
            }
            if (ev.msg.startsWith(QStringLiteral("删除本群代管")))
            {
                // 同添加：整句只能是「删除本群代管 + 一个目标」
                const QString QID = matchAtCmd(ev.msg, QStringLiteral("删除本群代管"), true);
                if (QID.isEmpty()) return QString();
                int id = QID.toInt();
                if(QID.size()==32)
                {
                    auto *db = g_botdb[info->appid_int];
                    QString text ;
                    id =  db->getOrUpdateUser(QID,text);
                }

                if(id<=0) return QStringLiteral("添加的ID：#1 异常 可能从来没记录该用户 请让该用户发言一次").arg(id);
                for (int i = 0; i < 20; ++i) {
                    if (ev.qid[i] == id) {
                        auto *db = g_botdb[info->appid_int];
                        GroupRecord2 gid;
                        db->getGroupInfo(ev.groupId, gid);
                        gid.qid[i]=0;
                        db->addGroup(ev.groupId, gid);
                        return QStringLiteral("删除代管成功");

                    }

                }
                return QStringLiteral("该ID:%1 不存在在代管列表").arg(id);
            }

        }else if(ev.member_role==4 || ev.member_role==5)
        {
            if (ev.msg.startsWith(QStringLiteral("添加本群代管")))  return QStringLiteral("添加本群代管 这个指令只有群主才能使用");
            if (ev.msg.startsWith(QStringLiteral("删除本群代管"))) return QStringLiteral("删除本群代管 这个指令只有群主才能使用");
            admin =true;
        }
        if (admin) {
            if (ev.msg == QStringLiteral("本群状态"))
            {
                QString text;
                text.reserve(256);
                text.append(QStringLiteral("已开启状态\n>"));
                text.append(ev.bitmap & BIT_ruqun ? QStringLiteral("❌") : QStringLiteral("✅")); //这两个 0是开
                text.append(QStringLiteral("入群提示\n>"));
                text.append(ev.bitmap & BIT_tuiqun ? QStringLiteral("❌") : QStringLiteral("✅"));
                text.append(QStringLiteral("退群提示\n>"));
                text.append(ev.bitmap & BIT_SHUA_P ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("刷屏检测\n>"));
                text.append(ev.bitmap & BIT_Ainiren ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("AI拟人\n>"));
                text.append(ev.bitmap & BIT_AI_BAI ? QStringLiteral("❌") : QStringLiteral("✅"));
                text.append(QStringLiteral("AI白名单\n>"));
                text.append(ev.bitmap & BIT_RUQUN_YZ ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("入群验证\n>"));
                text.append(ev.bitmap & BIT_AUTO_JOJN_KG ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("入群申请提示\n>"));
                // 自动撤回：每群自定义百分比优先；否则两位挡位（0=未设 1=全部 2=75% 3=50%）
                const int rcPct = recallCustomPercent(ev.bitmap);
                const int reclv = recallLevelFromBitmap(ev.bitmap);
                const int rcShow = rcPct > 0 ? qMin(rcPct, 100)
                                             : (reclv > 0 ? recallLevelPercent(reclv) : 0);
                text.append(rcShow > 0 ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("自动撤回"));
                if (rcShow > 0) text.append(QStringLiteral("(%1%)").arg(rcShow));
                text.append(QStringLiteral("\n>"));
                text.append(ev.bitmap & BIT_AUTO_JOJN ? QStringLiteral("✅") : QStringLiteral("❌"));
                text.append(QStringLiteral("自动同意入群.."));
                if(g_botdb.contains(ev.appid)){
                    auto *db = g_botdb[ev.appid];
                    GroupRecord2 gid;
                    db->getGroupInfo(ev.groupId,gid);
                    text.append(QString::number(gid.autoref.size()));
                }
                text.append(QStringLiteral("\n\n关键词撤回 不在计划内"));
                return text;
            }

            if (ev.msg == QStringLiteral("获取加群列表"))
            {
                if(!ev.bot_admin) return wuqx;
                auto *c = m_botClients[ev.appid];
                QString js = c->getjoin_request_list(ev.groupId,30);

                QJsonParseError parseError;
                QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8(), &parseError);
                if (parseError.error != QJsonParseError::NoError) {
                    return QStringLiteral("❌ 获取加群列表失败，可能接口超过调用频率");
                }

                QJsonObject root = doc.object();
                QJsonArray list = root[QStringLiteral("list")].toArray();
                int count = list.size();

                // 构建回复文本（预分配空间）
                QString text;

                text.reserve(100 + count * 100);
                if(count == 0 && js.contains(QStringLiteral("admin")))
                {
                    text = QStringLiteral("📋 **加群申请列表**\n非管理员无法获取 或 频率超限 ..")+js;
                }
                else if (count == 0) {
                    text = QStringLiteral("📋 **加群申请列表**\n当前暂无加群申请。");
                } else {
                    text += QStringLiteral("📋 **加群申请列表**\n");
                    for (int i = 0; i < count; ++i) {
                        QJsonObject item = list[i].toObject();
                        QString username = item[QStringLiteral("member_openid")].toString();
                        QString applyAt = item[QStringLiteral("apply_at")].toString();
                        //QString id = item["join_request_id"].toString();
                        text += QStringLiteral("> **%1** 申请时间：`%2`\n")
                                    .arg(username, applyAt);
                    }
                    // 可选：添加下一页游标（如果需要）
                    text.append(QStringLiteral("\n[一键同意](一键同意加群) 每次处理30个"));
                    QString nextCursor = root[QStringLiteral("next_cursor")].toString();
                    if (!nextCursor.isEmpty()) {
                        text += QStringLiteral("\n📌 下一页游标：`%1`").arg(nextCursor);
                    }
                }

                return text;
            }
            if (ev.msg == QStringLiteral("一键同意加群"))
            {
                if(!ev.bot_admin) return wuqx;
                auto *c = m_botClients[ev.appid];
                // 获取最多30条加群申请
                QString js = c->getjoin_request_list(ev.groupId, 40);

                QJsonParseError parseError;
                QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8(), &parseError);
                if (parseError.error != QJsonParseError::NoError) {
                    return QStringLiteral("❌ 获取加群列表失败，可能接口超过调用频率");
                }

                QJsonObject root = doc.object();
                QJsonArray list = root[QStringLiteral("list")].toArray();
                int count = list.size();
                if(count == 0 && js.contains(QStringLiteral("admin")))
                {
                    return QStringLiteral("📋 **加群申请列表**\n非管理员无法获取 或 频率超限");
                }
                if (count == 0) {
                    return QStringLiteral("📋 当前没有待处理的加群申请。");
                }
                // 遍历所有申请，逐个同意
                for (const QJsonValue &val : std::as_const(list)) {
                    QJsonObject item = val.toObject();
                    QString joinRequestId = item[QStringLiteral("join_request_id")].toString();
                    QString memberOpenid = item[QStringLiteral("member_openid")].toString();
                    QString username = item[QStringLiteral("username")].toString();
                    c->approveGroupJoinRequest(ev.groupId,memberOpenid,true,joinRequestId,QString(),false,[](auto, auto){ return; });
                }

                // 立即回复用户，表示开始处理
                return QStringLiteral("✅ 共 %1 条加群申请，已开始逐一同处理，如果没处理代表 接口频率限制 每分钟只处理60个").arg(count);
            }
            if (ev.msg.startsWith(QStringLiteral("同意加群")))
            {
                if(!ev.bot_admin) return wuqx;
                QString QID,joinRequestId;
                QString text = ev.msg;
                text.remove(QStringLiteral("同意加群"));
                text = text.trimmed();
                QStringList list = text.split(QStringLiteral(" "));

                if(list.size()<2) return QStringLiteral("参数不满足 指令 同意加群 userid RequestId");
                auto *c = m_botClients[ev.appid];
                 c->approveGroupJoinRequest(ev.groupId,list[0],true,list[1],QString(),false,[c,ev](const QString &resp, auto){
                    if(resp!=QStringLiteral("{}")){
                        QString text = resp;
                        c->send_messages(ev.type,ev.groupId,QStringLiteral("[同意加群]"),text,ev.msgId);
                        return ;
                    }
                    QString text = QStringLiteral("同意加群成功");
                    c->send_messages(ev.type,ev.groupId,QStringLiteral("[同意加群]"),text,ev.msgId);
                    return ;
                });
            }
            if (ev.msg == QStringLiteral("禁言列表"))
            {
                 if(!ev.bot_admin) return wuqx;
                auto *c = m_botClients[ev.appid];
                QString js = c->getGroupRestrictChatSetting(ev.groupId);
                QJsonParseError parseError;
                QJsonDocument doc = QJsonDocument::fromJson(js.toUtf8(), &parseError);
                if (parseError.error != QJsonParseError::NoError) {

                    return QStringLiteral("❌ 获取禁言列表失败，可能接口超过调用频率");
                }
                QJsonObject root = doc.object();
                QJsonObject globalRule = root[QStringLiteral("global_rule")].toObject();
                QString mode = globalRule[QStringLiteral("mode")].toString();
                const QJsonArray members = root[QStringLiteral("members")].toArray();
                int memberCount = members.size();
                int estimatedSize = 100 + memberCount * 80;
                QString reply;
                reply.reserve(estimatedSize);

                // 3. 构建回复文本（不用数组容器）
                reply += QStringLiteral("📋 **禁言列表**\n");

                if (memberCount == 0) {
                    reply += QStringLiteral("当前群组没有禁言成员，也未开启全局禁言。");
                } else if(memberCount == 0 ){
                    if (mode != QStringLiteral("none")) {
                        reply += QStringLiteral("🔒 **全局禁言模式**：`") + mode + QStringLiteral("`\n");
                    }
                    if (memberCount > 0) {
                        reply += QStringLiteral("📌 **被禁言成员**：");
                        for (const QJsonValue &val : members) {
                            QJsonObject member = val.toObject();
                            QString member_openid = member[QStringLiteral("member_openid")].toString();
                            QString expireAt = member[QStringLiteral("mute_expire_at")].toString();
                            reply += QStringLiteral("\n>**")+expireAt+QStringLiteral("**\n><@")+member_openid+QStringLiteral("> | [解禁](解禁 ")+member_openid+QStringLiteral(")");
                        }
                    }
                }
                return reply;
            }
            // 只认整句：「踢 <@某人>」/「<@某人> 踢」/「踢 32位id」。
            // 聊天里带个「踢」字、或者后面多写一个字都不算（matchAtCmd 里两条正则都带 ^…$）。
            if (ev.msg.contains(QStringLiteral("踢"))) {

                const QString QID = matchAtCmd(ev.msg, QStringLiteral("踢"));
                if (QID.isEmpty()) return QString();      // 不是命令 → 当聊天放过去，别插嘴
                if (!ev.bot_admin) {
                    return wuqx;
                }
                return QStringLiteral("确认移除该成员 发送 [确认移除](#确认移除%1) 移除该成员").arg(QID);
            }
            // ---------- #确认移除 命令处理 ----------
            if (ev.msg.startsWith(QStringLiteral("#确认移除"))) {

                if (!ev.bot_admin) {
                    return wuqx;
                }
                QString trimmed = ev.msg.trimmed();
                static const QRegularExpression re(QStringLiteral("^#确认移除\\s*([0-9a-fA-F]{32})$"));
                QRegularExpressionMatch match = re.match(trimmed);
                if (!match.hasMatch()) {
                    return QStringLiteral("确认移除命令格式错误：请使用“#确认移除”+32位十六进制ID，例如“#确认移除 a1b2c3d4...”");
                }
                QString QID = match.captured(1);
                auto *c = m_botClients[ev.appid];
                c->del_members(ev.groupId,QID,false,[c,ev](const QString &resp,auto){
                    QString text = QStringLiteral("移除成功");
                    if(!resp.contains(QStringLiteral("success"))) text = QStringLiteral("移除失败 结果:")+resp;

                    c->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[纯白铃]"),text,ev.msgId);
                });
                return QStringLiteral("*");
            }

            if (ev.msg.contains(QStringLiteral("禁言"))) {
                // ⚠ 先解析再判权限：反过来的话，机器人不是管理员时，管理员在群里
                //    聊到「禁言」两个字（「禁言是什么意思」）就会被糊一句无权限。
                auto [QID, sj] = parseBanCommand(ev.msg);

                if (QID.isEmpty() && sj != -2) {
                    return QString();     // 不是完整指令 → 当聊天放过去，一个字都不回
                }
                if(!ev.bot_admin) return wuqx;
                if (sj == -2) {
                    return QStringLiteral("[禁言] 未知的时间单位，支持：秒、分钟、月");
                }

                auto *c = m_botClients[ev.appid];
                QString res = c->setGroupRestrictChatSetting(ev.groupId, QID, sj,[c,ev](const QString resp,QNetworkReply::NetworkError err){
                    QString text = (resp == QStringLiteral("{}") ? QStringLiteral("禁言成功") : QStringLiteral("禁言失败，可能无权限..") + resp);
                    c->send_msgAsync(ev.type,ev.groupId,QStringLiteral("[禁言某人]"),text,ev.msgId);

                });
                return QStringLiteral("*"); //异步 这里不返回消息
            }
            if (ev.msg.startsWith(QStringLiteral("免验证"))) {
                // 整句必须是「免验证 + @某人 / 32位id」，后面多写一个字就当聊天
                const QString qid = matchAtCmd(ev.msg, QStringLiteral("免验证"));
                if (qid.isEmpty()) return QString();
                if (qid.size()!=32) {
                    return QStringLiteral("错误的 id 不是 32字节hex");
                }
                auto *db = g_botdb[info->appid_int];
                GroupRecord2 gid;
                QString text;

                int id= db->getOrUpdateUser(qid,text);
                db->getGroupInfo(ev.groupId, gid);
                for(int i=0;i<gid.jojnyz.size();++i){
                    if(gid.jojnyz[i]==id)
                    {
                        gid.jojnyz.removeAt(i);
                        gid.jojntime.removeAt(i);

                        auto *c = m_botClients[ev.appid];
                        c->setGroupRestrictChatSetting(ev.groupId,qid,0,[](auto,auto){});

                        return QStringLiteral("免验证成功");
                    }
                }
                return QStringLiteral("免验证失败 该用户不再验证列表 如果需要解除禁言 发送 [解禁]() + 艾特 指令");
            }
            if (ev.msg.contains(QStringLiteral("解禁")))
            {
                // 整句必须是「解禁 + @某人 / 32位id」。用 matchAtCmd 锚定开头，聊天里带个「解禁」
                // 不会再拿一串聊天文字去调解禁接口；「一键解禁」也不在这（它下面有 == 分支）。
                const QString QID = matchAtCmd(ev.msg, QStringLiteral("解禁"));
                if (QID.isEmpty()) return QString();
                if(!ev.bot_admin) return wuqx;
                auto *c = m_botClients[ev.appid];
                QString res = c->setGroupRestrictChatSetting(ev.groupId,QID,0);
                if(res==QStringLiteral("{}"))
                {
                    return QStringLiteral("解除成功");
                }
                return QStringLiteral("解除失败可能无权限..")+res;
            }
            if (ev.msg == QStringLiteral("一键解禁"))
            {
                if(!ev.bot_admin) return wuqx;
                auto *c = m_botClients[ev.appid];
                QString immediateReply = QStringLiteral("⏳ 正在执行一键解禁，请稍候...");
                c->getGroupRestrictChatSetting(ev.groupId, [=](const QString& jsonStr, QNetworkReply::NetworkError err) {
                    if (err != QNetworkReply::NoError) {
                        QString text = QStringLiteral("❌ 获取禁言列表失败（网络错误）");
                        c->send_msgAsync(ev.type, ev.groupId, QStringLiteral("[私有指令]"), text, ev.msgId);
                        return;
                    }
                    QJsonParseError parseError;
                    QJsonDocument doc = QJsonDocument::fromJson(jsonStr.toUtf8(), &parseError);
                    if (parseError.error != QJsonParseError::NoError) {
                        QString text = QStringLiteral("❌ 解析禁言列表失败");
                        c->send_msgAsync(ev.type, ev.groupId, QStringLiteral("[私有指令]"), text, ev.msgId);
                        return;
                    }
                    QJsonObject root = doc.object();
                    QJsonArray members = root[QStringLiteral("members")].toArray();
                    if (members.isEmpty()) {
                        QString text = QStringLiteral("✅ 当前没有需要解禁的成员");
                        c->send_msgAsync(ev.type, ev.groupId, QStringLiteral("[私有指令]"), text, ev.msgId);
                        return;
                    }
                    // 构造批量解禁的 JSON 数组
                    QJsonArray delMembers;
                    for (const QJsonValue &val : std::as_const(members)) {
                        QJsonObject member = val.toObject();
                        QString openid = member[QStringLiteral("member_openid")].toString();
                        QJsonObject delItem;
                        delItem[QStringLiteral("member_openid")] = openid;
                        delItem[QStringLiteral("op")] = QStringLiteral("del");
                        delMembers.append(delItem);
                    }
                    // 异步调用批量解禁接口
                    c->setGroupRestrictChatSetting(ev.groupId, delMembers, [=](const QString& resJson, QNetworkReply::NetworkError err2) {
                        QString text;
                        if (err2 != QNetworkReply::NoError) {
                            text = QStringLiteral("❌ 一键解禁失败（网络错误）");
                        } else if (resJson == QStringLiteral("{}")) {
                            text = QStringLiteral("✅ 一键解禁成功，已解除 ") + QString::number(delMembers.size()) + QStringLiteral(" 名成员的禁言");

                        } else {
                            text = QStringLiteral("❌ 一键解禁失败，可能无权限或接口错误: ") + resJson;
                        }
                        c->send_msgAsync(ev.type, ev.groupId, QStringLiteral("[私有指令]"), text, ev.msgId);
                    });
                });

                // 由于是异步处理，这里返回一个占位消息（或空字符串）
                return immediateReply;   // 或 return "";
            }

            // 撤回：两种语序都认（「撤回 [<@id>] [条数]」/「<@id> 撤回 [条数]」）。
            // 解析不出条数 = 聊天（「撤回不了」）→ 直接放过去，一个字都不回。
            if (isRecallCmd(ev.msg)) {

                auto [targetId, count] = parseRecallCommand(ev.msg);

                // 限制最大条数
                if (count > 30) count = 30;
                if (count <= 0) count = 1;

                auto *c = m_botClients[ev.appid];
                // 获取最近200条消息（与原逻辑一致）
                QList<Message> msgList = g_logdb[1]->getRecentLogs(
                    QString::number(ev.appid), ev.groupId, 2147483636, 200, true
                    );

                int deleted = 0;      // 已撤回数量
                int failed = 0;       // 失败次数（仅针对指定用户）

                if (targetId.isEmpty()) {
                    for (const auto &m : std::as_const(msgList)) {
                        if (m.plugin_ch.isEmpty()) continue;  // 不是机器人发送的消息
                        c->delete_messages(0, ev.groupId, m.plugin_ch, [](auto, auto) { return; });
                        deleted++;
                        if (deleted >= count) break;
                    }
                    return QString();
                } else {
                    if(!ev.bot_admin) return wuqx;
                    for (const auto &m : std::as_const(msgList)) {
                        if (m.user != targetId) continue;
                        if (deleted < 3) {
                            QString res = c->delete_messages(0, ev.groupId, m.ch);
                            if (res.contains(QStringLiteral("权限"))) {
                                return QStringLiteral("[撤回] 无撤回权限，请确认是管理员或机器人有管理员权限");
                            }
                            if (res != QStringLiteral("{}")) {
                                failed++;
                                if (failed >= 3) {
                                    return QStringLiteral("[撤回] 撤回完成，但失败次数超过3次，自动终止");
                                }
                            }
                        } else {
                            c->delete_messages(0, ev.groupId, m.ch, [](auto, auto) { return; });
                        }

                        deleted++;
                        if (deleted >= count) {
                            return QStringLiteral("[撤回] 已撤回 %1 条 %2 的消息").arg(deleted).arg(targetId);
                        }
                    }
                    return QStringLiteral("[撤回] 撤回完成，但可能未达到指定数量（已撤回 %1 条）").arg(deleted);
                }
            }
            // 自动撤回：群级开关 + 每群可单独设置撤回概率（百分比）；真正撤多少秒看电脑端「自动撤回(秒)」
            //   指令：开自动撤回 [任意百分比] / 关自动撤回
            //     · 不带数字 = 全部 100%（挡位 1，老行为）
            //     · 带数字 1~99 = 本群自定义百分比（存 bitmap bits 16~22，最优先）
            //     · 75 / 50 的老挡位（2/3）仍认（历史数据照常生效）
            //     · 群没设置 → 电脑端「概率撤回(%)」兜底
            //   数字写法：阿拉伯数字或中文（五十 / 七十五 / 一百 / 全部）
            // ⚠ 故意不判 ev.bot_admin：撤的是机器人自己发的消息，不需要机器人是管理员
            if (ev.msg.startsWith(QStringLiteral("开自动撤回"))) {
                const QString tail = ev.msg.mid(QStringLiteral("开自动撤回").size()).trimmed();
                int pct = 100;                                 // 不带数字 = 全部撤回
                if (tail.contains(QStringLiteral("一百")) || tail.contains(QStringLiteral("全部"))) pct = 100;
                else if (tail.contains(QStringLiteral("七十五"))) pct = 75;
                else if (tail.contains(QStringLiteral("五十")))   pct = 50;
                else {
                    static const QRegularExpression rePct(QStringLiteral("(\\d{1,3})"));
                    const auto pm = rePct.match(tail);
                    if (pm.hasMatch()) pct = pm.captured(1).toInt();
                }
                pct = qBound(1, pct, 100);

                auto git = g_botdb.find(info->appid_int);
                if (git == g_botdb.end() || !git.value()) return QStringLiteral("开启失败：本地没有该机器人的群数据库");
                auto *db = git.value();

                // updateGroup 在写事务内基于库里最新 bitmap 改，避免并发开关互相整份覆盖；
                // 且必须检查返回值：旧代码不检查 addGroup 结果，写库失败也回「成功」。
                bool alreadySame = false;
                const bool okWrite = db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                    const int curCustom = recallCustomPercent(gid.bitmap);
                    const int curLv = recallLevelFromBitmap(gid.bitmap);
                    const int curPct = curCustom > 0 ? curCustom
                                                     : (curLv > 0 ? recallLevelPercent(curLv) : 0);
                    if (curPct == pct) { alreadySame = true; return; }
                    gid.bitmap &= ~(BIT_AUTO_RECALL | BIT_AUTO_RECALL_LV);
                    if (pct >= 100) {
                        gid.bitmap |= BIT_AUTO_RECALL;             // 全部：仍走老挡位 1（账号设了概率时按账号概率）
                        gid.bitmap = recallSetCustomPercent(gid.bitmap, 0);
                    } else {
                        gid.bitmap = recallSetCustomPercent(gid.bitmap, pct);   // 本群自定义百分比
                    }
                });
                if (!okWrite) return QStringLiteral("开启失败：群数据库写入失败（配置未保存，请稍后重试）");
                if (alreadySame)
                    return QStringLiteral("本群已经开启 自动撤回（%1%）").arg(pct);
                return QStringLiteral("开启自动撤回成功（%1%） 撤回秒数在电脑端 机器人管理 页的「自动撤回(秒)」设置")
                        .arg(pct);
            }
            if (ev.msg == QStringLiteral("关自动撤回")) {
                auto git = g_botdb.find(info->appid_int);
                if (git == g_botdb.end() || !git.value()) return QStringLiteral("关闭失败：本地没有该机器人的群数据库");
                auto *db = git.value();
                bool wasOff = false;
                const bool okWrite = db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                    if (recallCustomPercent(gid.bitmap) <= 0 && recallLevelFromBitmap(gid.bitmap) == 0) {
                        wasOff = true;
                        return;
                    }
                    gid.bitmap &= ~(BIT_AUTO_RECALL | BIT_AUTO_RECALL_LV);
                    gid.bitmap = recallSetCustomPercent(gid.bitmap, 0);
                });
                if (!okWrite) return QStringLiteral("关闭失败：群数据库写入失败，请稍后重试");
                if (wasOff) return QStringLiteral("本群已经关闭 自动撤回");
                return QStringLiteral("关闭自动撤回成功");
            }
            // 以下群开关统一走 db->updateGroup 原子读-改-写：判重、改位都在写事务里基于最新 bitmap 做，
            // 避免并发执行「开自动撤回」和别的开关时互相拿旧快照整份覆盖。
            if (ev.msg == QStringLiteral("设置刷屏检测") || ev.msg == QStringLiteral("取消刷屏检测")) {
                if(!ev.bot_admin) return wuqx;
                const bool turnOn = (ev.msg == QStringLiteral("设置刷屏检测"));
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        already = turnOn ? bool(gid.bitmap & BIT_SHUA_P) : !bool(gid.bitmap & BIT_SHUA_P);
                        if (already) return;
                        if (turnOn) gid.bitmap |= BIT_SHUA_P; else gid.bitmap &= ~BIT_SHUA_P;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (already) return turnOn ? QStringLiteral("当前已经开启 刷屏检测") : QStringLiteral("当前已经关闭 刷屏检测");
                return turnOn ? QStringLiteral("设置刷屏检测成功") : QStringLiteral("关闭刷屏检测成功");
            }
            if (ev.msg == QStringLiteral("开申请加群提示") || ev.msg == QStringLiteral("关申请加群提示")) {
                const bool turnOn = (ev.msg == QStringLiteral("开申请加群提示"));
                if (turnOn && !ev.bot_admin) return wuqx;
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        already = turnOn ? bool(gid.bitmap & BIT_AUTO_JOJN_KG) : !bool(gid.bitmap & BIT_AUTO_JOJN_KG);
                        if (already) return;
                        if (turnOn) gid.bitmap |= BIT_AUTO_JOJN_KG; else gid.bitmap &= ~BIT_AUTO_JOJN_KG;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (already) return turnOn ? QStringLiteral("当前已经开启 申请加群提示") : QStringLiteral("当前已经关闭 申请加群提示");
                return turnOn ? QStringLiteral("设置申请加群提示成功") : QStringLiteral("关闭申请加群提示成功");
            }
            if (ev.msg == QStringLiteral("开违禁词检测") || ev.msg == QStringLiteral("关违禁词检测")) {
                const bool turnOn = (ev.msg == QStringLiteral("开违禁词检测"));
                if (turnOn && !ev.bot_admin) return wuqx;
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        already = turnOn ? bool(gid.bitmap & BIT_PUNISH) : !bool(gid.bitmap & BIT_PUNISH);
                        if (already) return;
                        if (turnOn) gid.bitmap |= BIT_PUNISH; else gid.bitmap &= ~BIT_PUNISH;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (already) return turnOn ? QStringLiteral("当前已经开启 违禁词检测") : QStringLiteral("当前已经关闭 违禁词检测");
                return turnOn ? QStringLiteral("设置违禁词检测成功") : QStringLiteral("关闭违禁词检测成功");
            }
            if (ev.msg == QStringLiteral("开自动同意加群") || ev.msg == QStringLiteral("关自动同意加群")) {
                const bool turnOn = (ev.msg == QStringLiteral("开自动同意加群"));
                if (turnOn && !ev.bot_admin) return wuqx;
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                int autorefLen = 0;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        already = turnOn ? bool(gid.bitmap & BIT_AUTO_JOJN) : !bool(gid.bitmap & BIT_AUTO_JOJN);
                        if (!turnOn || !already) {
                            if (turnOn) gid.bitmap |= BIT_AUTO_JOJN; else gid.bitmap &= ~BIT_AUTO_JOJN;
                        }
                        autorefLen = gid.autoref.size();
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (turnOn) {
                    if (already) return QStringLiteral("当前已经开启 自动同意加群");
                    return QStringLiteral("设置自动同意加群成功 请使用 [设置自动同意加群答案]() <关键词> 来设置自动同意关键词\n"
                    "如果没设置就全部同意..当前设置的关键词长度(由于并不能查看关键词 请重新设置覆盖)..") + QString::number(autorefLen);
                }
                return already ? QStringLiteral("当前已经关闭 自动同意加群") : QStringLiteral("关闭自动同意加群成功");
            }
            if (ev.msg == QStringLiteral("开入群验证") || ev.msg == QStringLiteral("关入群验证")) {
                const bool turnOn = (ev.msg == QStringLiteral("开入群验证"));
                if (turnOn && !ev.bot_admin) return wuqx;
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        already = turnOn ? bool(gid.bitmap & BIT_RUQUN_YZ) : !bool(gid.bitmap & BIT_RUQUN_YZ);
                        if (already) return;
                        if (turnOn) gid.bitmap |= BIT_RUQUN_YZ; else gid.bitmap &= ~BIT_RUQUN_YZ;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (already) return turnOn ? QStringLiteral("当前已经开启 入群验证") : QStringLiteral("当前已经关闭 入群验证");
                return turnOn ? QStringLiteral("开入群验证成功，开启后 有人入群将会限时5分钟验证 直到 单击验证按钮 否则踢出 \n")
                              : QStringLiteral("关入群验证成功成功");
            }


            if (ev.msg.startsWith(QStringLiteral("设置自动同意加群答案"))) {
                QString text;
                int cnt = extractParams(ev.msg, QStringLiteral("设置自动同意加群答案"), 0, text);
                if (cnt == -1) return QStringLiteral("[设置自动同意加群答案] 缺少关键词");

                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("设置失败：本地没有该机器人的群数据库");
                QByteArray utf8 = text.toUtf8();
                if(utf8.size()>=128) return QStringLiteral("设置的关键词长度不能超128字节 当前%1字节").arg(utf8.size());
                // 截断与 '\0' 终止由 toGroupRecord 按 UTF-8 字节数安全处理；
                // 删掉旧的 gid.autoref[utf8.size()]='\0'（中文时 utf8.size() > QString 长度，越界写）。
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) { gid.autoref = text; }))
                    return QStringLiteral("设置失败：群数据库写入失败，请稍后重试");
                return QStringLiteral("设置自动同意加群答案 完成 这里是不显示答案的 最长128直接 相当于42个中文 使用（,） 英文逗号分割多个关键词 可以不设置关键词 会全部通过 然后 没处理可能是 接口跳用超频率");
            }
            if (ev.msg == QStringLiteral("设置入群提示") || ev.msg == QStringLiteral("取消入群提示")) {
                const bool turnOn = (ev.msg == QStringLiteral("设置入群提示"));
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        // BIT_ruqun 0=开 1=关
                        already = turnOn ? !(gid.bitmap & BIT_ruqun) : bool(gid.bitmap & BIT_ruqun);
                        if (already) return;
                        if (turnOn) gid.bitmap &= ~BIT_ruqun; else gid.bitmap |= BIT_ruqun;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (turnOn) return already ? QStringLiteral("当前已经设置 入群提示") : QStringLiteral("设置入群提示成功");
                return already ? QStringLiteral("当前没有设置 入群提示") : QStringLiteral("取消入群提示成功 如需打开 请发送 [设置入群提示]()");
            }
            if (ev.msg == QStringLiteral("设置退群提示") || ev.msg == QStringLiteral("取消退群提示")) {
                const bool turnOn = (ev.msg == QStringLiteral("设置退群提示"));
                auto *db = g_botdb.value(info->appid_int, nullptr);
                if (!db) return QStringLiteral("操作失败：本地没有该机器人的群数据库");
                bool already = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &gid) {
                        // BIT_tuiqun 0=开 1=关
                        already = turnOn ? !(gid.bitmap & BIT_tuiqun) : bool(gid.bitmap & BIT_tuiqun);
                        if (already) return;
                        if (turnOn) gid.bitmap &= ~BIT_tuiqun; else gid.bitmap |= BIT_tuiqun;
                    })) return QStringLiteral("操作失败：群数据库写入失败，请稍后重试");
                if (turnOn) return already ? QStringLiteral("当前已经设置 退群提示") : QStringLiteral("设置退群提示成功");
                return already ? QStringLiteral("当前没有设置 退群提示") : QStringLiteral("取消退群提示成功 如需打开 请发送 [设置退群提示]()");
            }
            // 其他管理命令不处理，继续往下
        }else{
            // 没权限的（role 6）在 ruqunhy 开头就拦掉了，这里只剩关键词处罚
            if(keyword_Punish->match(ev)) return QStringLiteral("!!!!");
        }
    }
    // ---------- 入群事件（缓存起来，等待主线程合并发送） ----------
    if (ev.subType == 2) {
        if (info->rqhy.isEmpty()) return QString(); // 无回复内容则忽略
        auto *db = g_botdb.value(info->appid_int, nullptr);
        if (!db) return QString();                   // 账号还没建库：别拿空指针去 getGroupInfo
        if (ev.bitmap & BIT_ruqun) return QString(); // 已关闭入群提示
        // ⚠ ev.bitmap 只是这条事件进来时的一次快照。getOrUpdateUser() 在「每日重载 / 扩容换 env /
        //   领不到租约 / 写事务失败（MAP_FULL 等）」这些路径上会直接 return 0，
        //   根本不回填 ev.bitmap（保持 0）→ 上面的判断会把「已关闭」当成「开」，照样发欢迎语。
        //   所以开关一律以库里的群记录为准，这里再确认一次。
        {
            GroupRecord2 gsw;
            if (db->getGroupInfo(ev.groupId, gsw) && (gsw.bitmap & BIT_ruqun))
            {
                // 走到这里 = 库里是「关」，但事件的 bitmap 没带上这一位（就是上面说的没回填）
                if (!(ev.bitmap & BIT_ruqun))
                    AppendEventLog(QStringLiteral("[入群提示] 库里已关闭但 ev.bitmap 未回填 ev=%1 db=%2 群:%3")
                                       .arg(ev.bitmap).arg(gsw.bitmap).arg(ev.groupId), 0xff);
                return QString(); // 已关闭入群提示（以群记录为准）
            }
        }
        qint64 now = QDateTime::currentSecsSinceEpoch();
        if (info->rq_lq > 0) {
            GroupRecord2 gid;
            // ⚠ 读不到群记录时**不能**写回：gid 是默认构造的全 0，addGroup 会把整条群记录
            //   （bitmap / qid / autoref / xychy_time…）覆盖成 0，等于把「入群提示」开关悄悄打开。
            if (db->getGroupInfo(ev.groupId, gid)) {
                bool cdHit = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &g) {
                        if (now - g.xychy_time < info->rq_lq) { cdHit = true; return; }
                        g.xychy_time = now;
                    })) {
                    return QString();
                }
                if (cdHit) return QString();
            }
        }
        if(info->rq_ychf==0)
        {
            QString sentText;
            if(info->rqhy.contains(QStringLiteral("#python")))
                return   python_code4(info->rqhy,ev.appid,QStringList() << ev.user,QStringList() << ev.nickname);
            PendingGroupEvent ext;
            ext.gname = ev.groupname;
            ext.user.append(ev.user);
            ext.username.append( ev.nickname);
            return  sendapp(info->appid_int,info->rqhy,ext);
        }
        QMutexLocker locker(&info->pendingMutex);
        auto &entry = info->pendingJoin[ev.groupId];
        if (entry.user.isEmpty()) {
            entry.gname = ev.groupname;
        }
        entry.startTime = now+info->rq_ychf;
        entry.user.append(ev.user);
        entry.username.append(ev.nickname);
        entry.msgid = ev.msgId;
        return QString(); // 不立即回复
    }
    if (ev.subType == 3) {
        {
            QMutexLocker locker(&chatPage->m_GMutex);
            if (!chatPage->全量群.contains(ev.groupId)) return QString();
        }
        if (info->tqhy.isEmpty()) return QString();

        if (ev.bitmap & BIT_tuiqun) return QString(); // 已关闭退群提示
        // 同入群：ev.bitmap 可能因 getOrUpdateUser() 提前 return 而没被回填（恒为 0），
        // 以库里的群记录为准再确认一次。
        {
            GroupRecord2 lsw;
            // 用 value() 而不是 operator[]：后者在 appid 不存在时会**插入一个 nullptr**，
            // 之后 qqbotclient 里 `g_botdb.contains(appid)` 为真就敢直接解引用 → 空指针崩溃。
            auto *ldb = g_botdb.value(info->appid_int, nullptr);
            if (ldb && ldb->getGroupInfo(ev.groupId, lsw) && (lsw.bitmap & BIT_tuiqun))
                return QString(); // 已关闭退群提示（以群记录为准）
        }
        qint64 now = QDateTime::currentSecsSinceEpoch();
        if (info->tq_lq > 0) {
            auto *db = g_botdb.value(info->appid_int, nullptr);
            GroupRecord2 gid;
            // 同入群：读不到群记录就别写回，否则会把整条群记录（含 bitmap）覆盖成 0。
            if (db && db->getGroupInfo(ev.groupId, gid)) {
                bool cdHit = false;
                if (!db->updateGroup(ev.groupId, [&](GroupRecord2 &g) {
                        if (now - g.tq_CD < info->tq_lq) { cdHit = true; return; }
                        g.tq_CD = now;
                    })) {
                    return QString();
                }
                if (cdHit) return QString();
            }
        }

        if(info->tq_ychf==0)
        {
            PendingGroupEvent ext;
            ext.gname = ev.groupname;
            ext.user.append(ev.user);
            ext.username.append( ev.nickname);
            return  sendapp(info->appid_int,info->tqhy,ext);
        }
        QMutexLocker locker(&info->pendingMutex2);
        auto &entry = info->pendingLeave[ev.groupId];
        if (entry.user.isEmpty()) {
            entry.gname = ev.groupname;

        }
        entry.startTime = now+info->tq_ychf;

        entry.user.append(ev.user);
        entry.username.append(ev.nickname);
        return QString();
    }
    return QString();
}



void processPendingEvents()
{
    // ⚠ 防重入：sendapp() 里会跑 #python 脚本，脚本可能绕回事件循环再次进到这里
    static bool s_running = false;
    if (s_running) return;
    s_running = true;

    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // 到期条目一律「锁内先摘出并删掉，锁外才发送」。
    // ⚠ 顺序不能反：原来是边发边删，一旦 sendapp 中途抛异常 / 提前 return / 崩溃，
    //    这条 entry 就永久留在 map 里 —— 同一个群之后再来新成员也永远等不到提醒，
    //    这就是「一个群只提醒了一次」最可能的那条路。先删再发，就不可能卡住。
    struct PendingOut {
        QString groupId;
        PendingGroupEvent evt;
    };

    for (const auto &acc : std::as_const(m_accounts)) {
        if (!acc) continue;

        // ⚠ 绝对不能 return：某个账号没有 client（未登录 / 已停用）会把**后面所有账号**一起卡死。
        // 也不能用 m_botClients[]（key 存在但值是 nullptr 时会拿到空指针直接崩）。
        QQBotClient *client = m_botClients.value(acc->appid_int, nullptr);
        if (!client) continue;

        QList<PendingOut> joinOut;
        {
            QMutexLocker locker(&acc->pendingMutex);
            for (auto it = acc->pendingJoin.begin(); it != acc->pendingJoin.end(); ) {

                if (now >= it.value().startTime) {
                    joinOut.append({ it.key(), it.value() }); // 值拷贝，与 map 里的副本彻底解耦
                    it = acc->pendingJoin.erase(it);          // 先摘出，后面无论发生什么都不会残留
                } else {
                    ++it;
                }
            }
        }
        for (const PendingOut &p : std::as_const(joinOut)) {
            // 开关可能在「排队等延迟」这段时间里被关掉：排队时校验过一次不够，
            // 发送前再按库里的群记录确认一次，否则关了开关照样会把攒着的人发出去。
            {
                BotDB *pdb = g_botdb.value(acc->appid_int, nullptr);
                GroupRecord2 psw;
                if (pdb && pdb->getGroupInfo(p.groupId, psw) && (psw.bitmap & BIT_ruqun))
                {
                    AppendEventLog(QString("[入群提示] 延迟队列发送前拦下（库里已关闭）群:%1 db=%2")
                                       .arg(p.groupId).arg(psw.bitmap), 0xff);
                    continue;
                }
            }
            QString sentText = sendapp(acc->appid_int, acc->rqhy, p.evt);
            client->send_msgAsync(0, p.groupId, "[入群提示]", sentText, p.evt.msgid);
        }

        QList<PendingOut> leaveOut;
        {
            QMutexLocker locker(&acc->pendingMutex2);
            for (auto it = acc->pendingLeave.begin(); it != acc->pendingLeave.end(); ) {

                if (now >= it.value().startTime ) {
                    leaveOut.append({ it.key(), it.value() });
                    it = acc->pendingLeave.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const PendingOut &p : std::as_const(leaveOut)) {
            // 同入群：排队期间开关可能被关掉，发送前按群记录再确认一次。
            {
                BotDB *pdb = g_botdb.value(acc->appid_int, nullptr);
                GroupRecord2 psw;
                if (pdb && pdb->getGroupInfo(p.groupId, psw) && (psw.bitmap & BIT_tuiqun))
                    continue;
            }
            QString sentText = sendapp(acc->appid_int, acc->tqhy, p.evt);
            client->send_msgAsync(0, p.groupId, "[退群提示]", sentText, QString());
        }
    }

    s_running = false;
}

QString extractBetween(const QString &source, const QString &left, const QString &right) {
    int start = source.indexOf(left);
    if (start == -1) return QString();
    start += left.length();
    int end = source.indexOf(right, start);
    if (end == -1) return QString();
    return source.mid(start, end - start);
}


QString replaceBetweenAll(const QString &original,const QString &left,const QString &right,
                          const QString &replacement,int maxReplacements)
{
    if (left.isEmpty() || right.isEmpty()) return original;
    QString result = original;
    int count = 0;
    int startPos = 0;
    while (true) {
        int posLeft = result.indexOf(left, startPos);
        if (posLeft == -1) break;
        int posRight = result.indexOf(right, posLeft + left.length());
        if (posRight == -1) break;

        result = result.left(posLeft) + replacement + result.mid(posRight + right.length());
        count++;
        if (maxReplacements != -1 && count >= maxReplacements) break;

        startPos = posLeft + replacement.length();
    }
    return result;
}

#include <QRegularExpression>
#include <QString>

// 将字节数转换为可读字符串，如 1024 -> "1KB", 1536000 -> "1.5MB"
QString formatFileSize(qint64 bytes)
{
    if (bytes < 1024)
        return QString("%1B").arg(bytes);
    if (bytes < 1024 * 1024)
        return QString("%1KB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024 * 1024 * 1024)
        return QString("%1MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    return QString("%1GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

/**
 * @brief 将文本中所有 [file,name=xxx,size=xxx,url=xxx] 格式的标签替换为 "[文件]文件名(大小)"
 * @param content 原始文本
 * @param format  替换格式，默认为 "[文件]%1(%2)"，其中 %1=文件名, %2=格式化后的大小
 * @return 替换后的文本
 */
QString replaceFileTag(const QString &content, const QString &format)
{
    // 正则匹配: [file, name=值, size=数值, url=值]  属性顺序可能变化，这里兼容 name 和 size 出现任意顺序
    // 使用两个捕获组分别捕获 name 和 size，不依赖顺序
    static QRegularExpression re("\\[file,\\s*(?:name=([^,\\]]+)[^\\]]*?,\\s*size=(\\d+)|size=(\\d+)[^\\]]*?,\\s*name=([^,\\]]+))[^\\]]*\\]");
    QString result = content;
    int offset = 0;
    QRegularExpressionMatchIterator it = re.globalMatch(content);
    while (it.hasNext()) {
        QRegularExpressionMatch match = it.next();
        QString nameValue;
        QString sizeValueStr;
        // 尝试两种顺序捕获
        if (!match.captured(1).isEmpty()) {
            nameValue = match.captured(1).trimmed();
            sizeValueStr = match.captured(2);
        } else {
            nameValue = match.captured(4).trimmed();
            sizeValueStr = match.captured(3);
        }
        qint64 sizeBytes = sizeValueStr.toLongLong();
        QString sizeReadable = formatFileSize(sizeBytes);
        QString replacement = format.arg(nameValue, sizeReadable);

        return replacement;
    }
    return "[文件]";
}

QString uploadToMhimg(const QByteArray &imageData, const QString &originalFileName, QString *errorMsg)
{
    if (imageData.isEmpty()) {
        if (errorMsg) *errorMsg = "Image data is empty";
        return QString();
    }

    QByteArray hash = QCryptographicHash::hash(imageData, QCryptographicHash::Md5);
    QString hashHex = hash.toHex();

    // 2. 确定文件扩展名
    QString extension = ".jpg";
    if (!originalFileName.isEmpty()) {
        int dot = originalFileName.lastIndexOf('.');
        if (dot != -1)
            extension = originalFileName.mid(dot);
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

    QHash<QString,QString> h;
    h["User-Agent"]= "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36";
    h["Accept"]= "*/*";
    h["Origin"]= "https://cli.im";
    h["Referer"]= "https://cli.im/deqr/";
    h["Sec-Fetch-Site"]= "same-site";
    h["Sec-Fetch-Mode"]= "cors";
    h["Content-Type"]= contentType;

    auto future = NetManager::instance()->post("https://upload.api.cli.im/upload.php?kid=cliim",body,h,30000);

    QString responseBody = future.get();

    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(responseBody.toUtf8(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorMsg) *errorMsg = "Invalid JSON response: " + parseErr.errorString();
        return QString();
    }
    QJsonObject obj = doc.object();
    QString status = obj.value("status").toString();
    if (status != "1") {
        QString msg = obj.value("msg").toString();
        if (errorMsg) *errorMsg = QString("Upload failed, status=%1, msg=%2").arg(status, msg);
        return QString();
    }
    QJsonObject dataObj = obj.value("data").toObject();
    QString url = dataObj.value("path").toString();
    if (url.isEmpty()) {
        if (errorMsg) *errorMsg = "Response missing data.path";
        return QString();
    }
    return url;
}

QString uploadToMhimg(const QString &filePath, QString *errorMsg)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMsg) *errorMsg = QString("Cannot open file: %1").arg(file.errorString());
        return QString();
    }
    QByteArray data = file.readAll();
    file.close();
    return uploadToMhimg(data, filePath, errorMsg);
}
qint64 mergeToId(int appid, int type) {
    return (static_cast<qint64>(appid) << 32) | (static_cast<quint32>(type));
}
void parseFromId(qint64 id, int &appid, int &type) {
    appid = static_cast<int>(id >> 32);
    type = static_cast<int>(id & 0xFFFFFFFF);
}

QString upload(const QString &path);
QString uploadImageSync(const QString& serverUrl, const QString& token, const QString& filePath,int timeoutMs = 30000, QString* errorMsg = nullptr);
QString uploadImageByPath(const QString &serverUrl,const QString &localPath, int timeoutMs,QString *errorMsg);


QString joinIntListFast(const QList<int>& list, const QString& sep) {
    if (list.isEmpty()) return {};

    // 1. 计算总长度
    int totalLen = 0;
    int sepLen = sep.length();
    for (int v : list) {
        totalLen += QString::number(v).length();  // 当前数字的字符长度
        totalLen += sepLen;                       // 分隔符长度（每个数字后都加，最后再减）
    }
    totalLen -= sepLen;  // 最后一个数字后面不加分隔符

    // 2. 预分配内存
    QString result;
    result.reserve(totalLen);

    // 3. 拼接
    for (int i = 0; i < list.size(); ++i) {
        if (i != 0) result += sep;
        result += QString::number(list.at(i));
    }
    return result;
}


void doWork(int totalDelay) {
    if(totalDelay==0) return;
    const int step = 100;        // 每 100ms 检查一次

    QElapsedTimer timer;
    timer.start(); // 开始计时

    while (timer.elapsed() < totalDelay) {
        if (QThread::currentThread()->isInterruptionRequested()) {
            return;
        }
        int remaining = totalDelay - timer.elapsed();
        if (remaining > step) {
            QThread::msleep(step);
        } else {
            QThread::msleep(remaining);
        }
    }
}


QStringList takeAllTextMiddle(const QString &original, const QString &leftMarker,const QString &rightMarker,bool includeSides)
{
    QStringList results;
    int searchStart = 0;
    int leftLen = leftMarker.length();
    int rightLen = rightMarker.length();

    while (true) {
        int leftPos = original.indexOf(leftMarker, searchStart);
        if (leftPos == -1)
            break;   // 没有更多左标记

        int rightPos = original.indexOf(rightMarker, leftPos + leftLen);
        if (rightPos == -1)
            break;   // 左标记之后没有右标记，后续也不会有，因为右标记必须出现在左标记之后

        // 提取匹配部分
        if (includeSides) {
            // 包含左右标记
            results << original.mid(leftPos, rightPos - leftPos + rightLen);
        } else {
            // 只取中间
            results << original.mid(leftPos + leftLen,
                                    rightPos - leftPos - leftLen);
        }

        // 继续从右标记之后查找下一个
        searchStart = rightPos + rightLen;
    }

    return results;
}
QString subTextReplace(const QString &source,const QString &find,const QString &replace,
                       int replaceCount,int startPos)
{
    if (find.isEmpty())
        return source;          // 空子串无法替换，直接返回


    int idx = startPos - 1;
    if (idx < 0)
        idx = 0;
    if (idx > source.length())
        return source;          // 起始位置超出长度，无替换

    // 如果替换次数为0，不替换
    if (replaceCount == 0)
        return source;

    // 结果字符串（可变拷贝）
    QString result = source;
    int replaced = 0;
    int offset = 0;             // 因为每次替换会改变字符串长度，用于修正查找位置

    while (true) {
        // 从当前 offset 开始查找 find 在 result 中的位置
        int pos = result.indexOf(find, offset);

        if (pos == -1)
            break;              // 找不到更多
        result.replace(pos, find.length(), replace);
        replaced++;

        if (replaceCount != -1 && replaced >= replaceCount)
            break;
        offset = pos + replace.length();
    }

    return result;
}
bool downloadFile(const QString &url, const QString &savePath, QString &errorMsg) {

    auto f = NetManager::instance()->get(url,QHash<QString,QString>(),30000);
    QByteArray data = f.get();
    QFile file(savePath);
    if (!file.open(QIODevice::WriteOnly)) {
        errorMsg = "无法创建文件: " + savePath;
        return false;
    }
    file.write(data);
    file.close();
    return true;
}


QByteArray R_file(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {}; // 或记录 errorString()
    }
    return file.readAll();
}

bool W_file(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    qint64 written = file.write(data);
    file.close();
    return written == data.size();
}
