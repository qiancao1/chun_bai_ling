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


#include "apiprocessor.h"
#include "netmanager.h"
#include "qqbotclient.h"
#include "cnbuploader.h"  // 图片上传渠道链（0 COS → 1 本地 → 2 远程 → 3 富媒体 → 4 CDN）
#include "qcffmpeg.h"     // 自建 ffmpeg.dll 的动态加载封装（用到才加载，缺了就补包）
#include <QRandomGenerator>
#include <qwaitcondition.h>
#include <string>
#include <cstring>
#include "global.h"
#include <QFile>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QtMath>
#include <QNetworkReply>
#include <QFileInfo>
#include <QRegularExpression>
#include <QVarLengthArray>
#include <QUrl>
#include <QMutex>
#include <QAtomicInteger>
#include <QSet>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QThread>
#include <QProcess>
#include <QTimer>
#include <QDir>
#ifdef Q_OS_WIN
#include <qt_windows.h>   // 指纹只用一次 GetFileAttributesExW（见 calculateFileMD5AndSize）
#endif
#include <thread>
#include <memory>
#include <functional>
#include <initializer_list>
#include "plugininstaller.h"   // 插件自更新 API：下载 / 解压 / 覆盖 / 重载（与插件市场同一套实现）

const int OUTLOG = 1; //输出日志
const int API_ID_SEND_MESSAGES    = 2; //发送消息
const int API_ID_SEND_MESSAGES_ARK = 3; //发送卡片
const int API_ID_DELETE_MESSAGES  = 4; //撤回消息
const int API_ID_GENERATE_SHARE_LINK = 5; //获取邀请链接
const int API_ID_RESPOND_INTERACTION = 6; //响应回调
const int API_ID_BOT_LIST = 7; //获取机器人列表
const int API_ID_GET_OPENID = 8; //获取用户openid
const int API_ID_GET_USER_NAME=9; //获取用户昵称
const int API_ID_PYTHON_HTTP=10; //弃用
const int API_ID_GET_USER_ID=11;

const int API_ID_HTMLIMG1=12; //html制图
const int API_ID_HTMLIMG2=13;
const int API_ID_DS=14; //添加定时
const int API_ID_AI=15; //调用内部AI
const int API_ID_GET_MEMBER=16;//获取群成员消息
const int API_ID_GET_MEMBER_LIST=17; //获取群成员列表
const int API_ID_GET_groups_info=18;//获取群消息
const int API_ID_GET_groups_bot_state=19; //获取机器人群内状态

const int API_ID_SET_JOIN_REQUEST=20; //处理加群请求
const int API_ID_GET_JOIN_REQUEST_LIST=21 ;//获取加群列表
const int API_ID_SET_MUTE_G=22; //禁言某人
const int API_ID_GET_MUTE_LIST_G=23; //获取禁言列表

const int API_ID_REMOV_MEMBER =24;//批量移除成员
const int API_ID_GET_GROUP_BLCKLIST=25; //获取群黑名单列表
const int API_ID_GROUP_BLCKLIST=26; //修改黑名单列表

// 插件自更新 / 自重载（参数1 文本型）：
//   · 空串            → 5 秒后重载**调用者自己**
//   · 插件市场的 JSON → 5 秒后下载 JSON 里的包，覆盖更新**调用者自己**，再重载
// 为什么要延迟 5 秒：调用栈此刻还在插件自己里面（DLL 导出函数 / Python handler），
// 当场卸载会把脚下的地板拆了 —— 必须等这个调用返回、控制权交回框架之后再做。
const int API_ID_RELOAD_PLUGIN=27;

// 查询群公告列表（分页）：GET /v2/groups/{group_openid}/announces?cursor=&limit=
// 参数：_1 群 openid、_2 分页游标（空串=首页）、_3 单页数量（空/非数字=10，上限 50）
// 返回：{"announces":[{content,publish_time,pinned,publisher_openid,publisher_name,read_count,images[],type}],"next_cursor":""}
// ⚠ 错误码 11253 = 应用无接口访问权限（仅白名单机器人可用）
const int API_ID_GET_GROUP_ANNOUNCES=28;



QString renderInThread(const QString &htmlContent,int width = 400) ;
inline QString toQString(const char* s) {
    return s ? QString::fromUtf8(s) : QString();
}

inline int toInt(const char* s) {
    return s ? std::atoi(s) : 0;
}

inline bool toBool(const char* s) {
    if (!s) return false;
    QString str = QString::fromUtf8(s).trimmed().toLower();
    return str == "1" || str == "true";
}

inline QJsonArray toJsonArray(const char* s) {
    if (!s) return QJsonArray();
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(s));
    if (doc.isArray()) return doc.array();

    return QJsonArray();
}

inline QJsonObject toJsonObject(const char* s) {
    if (!s) return QJsonObject();
    QJsonDocument doc = QJsonDocument::fromJson(QByteArray(s));
    if (doc.isObject()) return doc.object();

    return QJsonObject();
}

inline QByteArray toByteArray(const char* s) {
    if (!s) return QByteArray();
    return QByteArray(s, std::strlen(s));
}

QString formatDuration(qint64 seconds) {
    const qint64 DAY_SECS = 86400;
    qint64 days = seconds / DAY_SECS;
    qint64 remainder = seconds % DAY_SECS;
    qint64 hours = remainder / 3600;
    qint64 minutes = (remainder % 3600) / 60;
    qint64 secs = remainder % 60;

    return QString("%1天%2时%3分%4秒")
        .arg(days)
        .arg(hours, 2, 10, QChar('0'))
        .arg(minutes, 2, 10, QChar('0'))
        .arg(secs, 2, 10, QChar('0'));
}

// ---------------------------------------------------------------------------
// markdown 链接扫描器（2026-11-13）
//
// 语义**逐条等价**于原来那条正则的 globalMatch：
//     QRegularExpression(R"((?<!!)\[([^\]]*?)\]\(([^\)]*?)\))")
//   · `(?<!!)`        → '[' 前一个字符不能是 '!'（`![..](..)` 是图片）；没有前一个字符视为通过
//   · `\[([^\]]*?)\]` → '[' 到**第一个** ']'（[^\]] 吃不到 ']'，懒惰/贪婪结果相同）
//   · ']' 后面必须紧跟 '('，否则整条不成立，从 '[' 的下一位重新找（与正则回溯行为一致）
//   · `([^\)]*?)`     → '(' 到**第一个** ')'；两个字符类都允许换行，这里 indexOf 同样允许
//   · 命中后从 ')' 之后继续 → 各命中互不重叠，顺序一致
//
// 为什么不用正则：这条路径每条消息都走（纯文本回复的「图片耗时」全在这里）。
//   3000 字、60 个 `[词](词)` 的帮助文本实测要 812k 周期（≈0.27ms），几乎全是**分配**：
//   每个命中要 new 一个 QRegularExpressionMatch（含 2 个捕获组），再 captured(1)/captured(2)
//   各建一个 QString，再 url.toLower() 建一个 —— 60 个链接就是近 200 次堆分配。
//   这里改单趟字符扫描：零 match 对象、零 captured、切片用 QStringView，命中只记 4 个下标。
// ---------------------------------------------------------------------------
struct QcMdLink
{
    int start   = 0;   // 整个 "[text](url)" 的起点
    int end     = 0;   // 终点（')' 的下一位）
    int textPos = 0, textLen = 0;   // 方括号内的范围
    int urlPos  = 0, urlLen  = 0;   // 圆括号内的范围
};

static void qcScanMdLinks(const QString &s, QVarLengthArray<QcMdLink, 64> &out)
{
    out.clear();
    if (!s.contains(QLatin1String("]("))) return;          // 快筛：一个链接都没有

    const int n = s.size();
    int i = 0;
    while (i < n) {
        if (s.at(i) != QLatin1Char('[')) { ++i; continue; }
        if (i > 0 && s.at(i - 1) == QLatin1Char('!')) { ++i; continue; }   // ![..](..) 是图片

        const int j = s.indexOf(QLatin1Char(']'), i + 1);
        if (j < 0) break;                                  // 后面再没有 ']' 了，不可能再有命中
        if (j + 1 >= n || s.at(j + 1) != QLatin1Char('(')) { ++i; continue; }

        const int k = s.indexOf(QLatin1Char(')'), j + 2);
        if (k < 0) break;                                  // 没有 ')' 收尾

        QcMdLink m;
        m.start   = i;
        m.end     = k + 1;
        m.textPos = i + 1;  m.textLen = j - i - 1;
        m.urlPos  = j + 2;  m.urlLen  = k - j - 2;
        out.append(m);
        i = k + 1;
    }
}

// ---------------------------------------------------------------------------
// 往 output 追加一个 XML 属性值（<qqbot-cmd-input text="…" show="…"/>）
//   只需要三处转义，**不需要 percent-encoding**（2026-11-13）：
//     %  → %25    QQ 侧会把它当转义前缀，原文的 % 必须挡掉
//     \  → \\
//     "  → \"     两者都是原作者的意图，只是以前被上一行 toPercentEncoding 抢先编码成
//                 %5C / %22 而永远走不到，等于死代码
//   中文等非 ASCII 一律原样输出（腾讯的 md 指令语法本来就收 UTF-8 原文）。
// 单趟扫描、零临时 QString：以前每个链接要 toPercentEncoding(1 次 QByteArray)
// + fromUtf8(1 次 QString) + 两次 replace(可能 realloc)，60 个链接就是 200 多次分配。
// ---------------------------------------------------------------------------
static void qcAppendAttrEscaped(QString &out, QStringView v)
{
    const int n = v.size();
    int last = 0;
    for (int i = 0; i < n; ++i) {
        const QChar ch = v.at(i);
        const char *rep = nullptr;
        if (ch == QLatin1Char('%'))       rep = "%25";
        else if (ch == QLatin1Char('\\')) rep = "\\\\";
        else if (ch == QLatin1Char('"'))  rep = "\\\"";
        else continue;

        if (i > last) out.append(v.mid(last, i - last));
        out.append(QLatin1String(rep));
        last = i + 1;
    }
    if (last == 0) { out.append(v); return; }        // 无特殊字符：整段一次 memcpy
    if (last < n) out.append(v.mid(last));
}

QString convertMdLinksKeepHttp(const QString &input)
{
    QVarLengthArray<QcMdLink, 64> links;
    qcScanMdLinks(input, links);
    if (links.isEmpty()) return input;

    QString output;
    output.reserve(input.size());          // 只会变短（丢掉 "(url)"），一次分配到位
    int lastIndex = 0;

    for (const QcMdLink &m : qAsConst(links)) {
        if (m.start > lastIndex)
            output.append(QStringView(input).mid(lastIndex, m.start - lastIndex));

        // 原来是 url.toLower() 再 startsWith —— 每个链接白建一份小写副本，这里直接无大小写比较
        const QStringView url = QStringView(input).mid(m.urlPos, m.urlLen);
        const bool isHttp = url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
                         || url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);

        if (isHttp)
            output.append(QStringView(input).mid(m.start, m.end - m.start));   // 原样保留整条
        else
            output.append(QStringView(input).mid(m.textPos, m.textLen));       // 只留方括号里的字

        lastIndex = m.end;
    }
    if (lastIndex < input.size())
        output.append(QStringView(input).mid(lastIndex));

    return output;
}

QString convertMarkdownLinksToXml(const QString &input)
{
    QVarLengthArray<QcMdLink, 64> links;
    qcScanMdLinks(input, links);
    if (links.isEmpty()) return input;

    QString output;
    // 一个 `[词](词)` 大约膨胀成 50~60 字节的 XML；先留出 1.5 倍 + 每个链接 48 字节，
    // 避免 60 个链接一路 append 触发十几次 realloc（Debug 的 QString 增长是 2 倍拷贝）。
    output.reserve(input.size() + input.size() / 2 + links.size() * 48);
    int lastIndex = 0;

    for (const QcMdLink &m : qAsConst(links)) {
        if (m.start > lastIndex)
            output.append(QStringView(input).mid(lastIndex, m.start - lastIndex));

        // 全部用 view 切片：不再为每个链接建 showText / url 两个 QString（2 次堆分配）
        const QStringView showV = QStringView(input).mid(m.textPos, m.textLen);
        const QStringView urlV  = QStringView(input).mid(m.urlPos,  m.urlLen);

        // 无大小写前缀比较（原来是 url.toLower() 再逐条 startsWith，白建 60 份副本）
        const bool keep = urlV.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
                       || urlV.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
                       || urlV.startsWith(QLatin1String("mqqapi://"), Qt::CaseInsensitive)
                       || urlV.startsWith(QLatin1String("tenpaysdk://"), Qt::CaseInsensitive)
                       || urlV.startsWith(QLatin1String("qagent://"), Qt::CaseInsensitive);

        if (keep) {
            output.append(QStringView(input).mid(m.start, m.end - m.start));
        } else if (urlV.size() > 95) {
            // 超长指令退回 qagent 链接 —— 这是**真 URL query**，必须 percent-encode
            output.append(QLatin1Char('['));
            qcAppendAttrEscaped(output, showV);
            output.append(QLatin1String("](qagent://aio/inlinecmd?command="));
            output.append(QString::fromUtf8(QUrl::toPercentEncoding(urlV.toString())));
            output.append(QLatin1Char(')'));
        } else {
            // 模板是**固定**的，只有两个占位符，直接拼到 output（已 reserve）：
            //   · QString::arg 每次要建 QVarLengthArray + 扫两遍模板 + 多次拷贝，60 个链接就是 60 次
            //   · 属性值只做 % \ " 三处转义，不再 percent-encode（见 qcAppendAttrEscaped）
            output.append(QLatin1String("<qqbot-cmd-input text=\""));
            // 空 url → 用方括号里的文字当指令（与原逻辑 encodedUrl.isEmpty() 时回填一致）
            qcAppendAttrEscaped(output, urlV.isEmpty() ? showV : urlV);
            output.append(QLatin1String("\" show=\""));
            qcAppendAttrEscaped(output, showV);
            output.append(QLatin1String("\" reference=\"false\" />"));
        }

        lastIndex = m.end;
    }
    if (lastIndex < input.size())
        output.append(QStringView(input).mid(lastIndex));

    return output;
}
QString botlist()
{
    qint64 now = QDateTime::currentSecsSinceEpoch();

    QJsonArray array;
    for(auto &info : m_accounts)
    {
        if (!info) continue;
        if(info->appid_int==0) continue;
        QJsonObject obj;
        obj["appid"] = info->appid_int;
        obj["name"] = info->nickname;
        obj["qq"]=info->botqq;
        obj["avatarPath"] = info->avatarPath;
        obj["total_received"] = info->message_received;//累计
        obj["total_sent"]=info->message_sent;
        obj["received"] = info->received;//当前运行
        obj["sent"]=info->sent;
        obj["today_received"] = info->received_day;//今日（跨天自动清零）
        obj["today_sent"] = info->sent_day;
        obj["ad_total"] = info->ad_watched_total;   // 广告看完：累计
        obj["ad_session"] = info->ad_watched;       // 广告看完：本次启动以来
        obj["ad_today"] = info->ad_watched_day;     // 广告看完：今日（跨天自动清零）
        obj["online"] = info->online;
        obj["id"] = info->pduid; //频道id
        obj["union_openid"]=info->unid;   //QQid
        if(info->online)
            obj["time"] = formatDuration(now-info->startup_time);
        else
            obj["time"] = "未在线";
        obj["admin"] = info->admin;
        if(g_botdb.contains(info->appid_int)){
            auto *db = g_botdb[info->appid_int];

            obj["dau"] = db->m_userDailyMsg.size();
            obj["group_dau"] = db->m_groupDailyMsg.size();
        }else{
            obj["dau"] = 0;
            obj["group_dau"] = 0;
        }

        // 跨天清零统一走 AccountInfo::checkDailyReset()（以前这里只清今日加群/好友/频道，
        // 还把日计时变量改成当天 —— 等下次启动走到 fromJson 时日期"相等"就跳过，
        // received_day/sent_day 再也不清零，首页「今日收发」会一直累加）。
        // 落盘交给 AccountPage::onStatTick（每分钟一次），这里只改内存。
        info->checkDailyReset();
        obj["today_join_count"] = info->今日加群数量;       // 今日加群
        obj["today_leave_count"] = info->今日退群数量;       // 今日退群
        obj["today_friend_count"] = info->今日好友数量;      // 今日新增好友
        obj["today_del_friend_count"] = info->今日删除好友数量; // 今日删除好友
        obj["today_channel_join_count"] = info->今日频道数量;    // 今日加入频道
        obj["today_channel_leave_count"] = info->今日退出频道数量; // 今日退出频道
        array.append(obj);

    }
    return QJsonDocument(array).toJson();
}


#include <QImageReader>
#include <QImage>
#include <QBuffer>
#include <QMutex>
#include <QHash>

// ---------------------------------------------------------------------------
// 文件指纹（上传缓存键）= 「绝对路径 | 文件大小 | mtime」**原样拼接，不读内容、不做哈希**
//
//   · 只 1 次 QFileInfo（= 一次 stat）就三样全有，IO/CPU 都可忽略
//   · 为什么连哈希都不做：XXH64 有 11 GB/s，压这几十字节只要 0.02μs，
//     而一次 stat 本身就要 1~3μs —— 省它毫无意义，直接拼字符串更简单也更省事
//   · 为什么不用内容哈希：**读文件才是瓶颈**（页缓存 ~3 GB/s、机械盘 0.1 GB/s，比哈希慢一个数量级），
//     而「路径 + 大小 + mtime」已足够判断「是不是同一个文件、有没有被改过」
//     （make / rsync / 各类构建系统判文件变更用的就是这三样）。图片同理：
//     换一张图 → 内容变了 → 大小或 mtime 必然变
//
// 现在唯一还要真打开文件的只剩宽高解析（QImageReader），所以用内存表按
//   (绝对路径, 大小, mtime) 缓存 w/h：命中就直接返回，连图片头都不解析。
//   反复发的固定素材 = 全程只有 1 次 stat。
//
// 已知取舍（别再当 bug 查）：
//   · 同一份内容放两个不同路径 → 两个键 → 各上传一次（缓存不跨路径共享）
//   · 被 cp -p 之类覆盖（大小、mtime 都被保留）→ 可能误命中
//   · 内容没变、只被 touch → 键变 → 白重传一次
//   · key 比 16 字节 hex 长（中文路径 100+ 字节）→ 库体积、B-tree 分支因子都比哈希版差，
//     靠「双库按日轮换」把单库压到一天的量来抵消
// ⚠ 函数名沿用历史的 "MD5"（5 个调用点，语义都是「取缓存键」）。
// ---------------------------------------------------------------------------
static const int    kFpCacheMax     = 65536;  // 记忆表上限（先清过期项，还超才整表清空）
static const qint64 kFpMemoTtlMs    = 15000;  // 「稳」文件的 stat 结果记忆多久
static const qint64 kFpMemoSettleMs = 3000;   // mtime 距现在小于这个值 → 认为还在被写，**不记忆**

struct FileFpEntry {
    qint64 size      = 0;
    qint64 mtime     = 0;   // Win：FILETIME 原始刻度（100ns）；其它平台：毫秒
    qint64 checkedMs = 0;   // 这次 stat 的时刻（steady 毫秒）
    qint64 ttlMs     = 0;   // 本条记忆的有效期；0 = 立刻过期（文件刚被写过，下次照样 stat）
    int    w         = -1;  // -1 = 没解析过宽高；0 = 非图片（音频/视频/文件）
    int    h         = -1;
};
static QMutex                      s_fpMutex;
static QHash<QString, FileFpEntry> s_fpCache;    // key = 绝对路径（清洗过）

// 单调毫秒：只给 stat 记忆算 TTL 用（不受系统改时间影响）
static inline qint64 qcSteadyMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------
// 本地文件指纹的取值：**一次属性查询**，不碰时区、不做路径解析。
//
// 为什么不用 QFileInfo（本机实测一条带 2 张图的消息「图片耗时」580μs 全在这）：
//   · fi.size()             → GetFileAttributesEx（1 次系统调用；本机 ~85μs，过滤器驱动在拦）
//   · fi.lastModified()     → FILETIME 先转**本地时区** QDateTime，toMSecsSinceEpoch() 又转回 UTC
//                             每次两次时区换算，Qt5 里走全局锁 —— 满负载下就是排队点
//   · fi.absoluteFilePath() → 又一次 GetFullPathName
// 指纹只需要「文件变了就对不上」，用**原始 FILETIME（100ns 刻度）**最合适：零时区、零额外调用。
// 键格式因此变了，但没影响 —— cache_db 是纯内存 MemKV，重启本来就清空。
// ---------------------------------------------------------------------------
#ifdef Q_OS_WIN
static bool qcFileStatRaw(const QString &path, qint64 &fsize, qint64 &fmtime)
{
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!::GetFileAttributesExW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                ::GetFileExInfoStandard, &fad))
        return false;
    fsize  = (qint64(fad.nFileSizeHigh) << 32) | qint64(fad.nFileSizeLow);
    fmtime = (qint64(fad.ftLastWriteTime.dwHighDateTime) << 32)
             | qint64(fad.ftLastWriteTime.dwLowDateTime);
    return true;
}
#endif

// 写 stat 记忆表。注意两个字段的分工：
//   size/mtime  = 指纹本体（文件一变就对不上）
//   checkedMs   = **这次 stat 的时刻**，只决定「多久之内还敢不再 stat」
// 文件还在被写（mtime 距今不足 kFpMemoSettleMs）时，checkedMs 直接写成已过期：
//   stat 每次照做（正确），但之前解析出的宽高照样复用（省一次 QImageReader）。
static void rememberFileFp(const QString &absPath, qint64 size, qint64 mtime,
                           int w, int h, qint64 nowMs)
{
#ifdef Q_OS_WIN
    const qint64 fileUnixMs = mtime / 10000 - 11644473600000LL;   // FILETIME(1601) → Unix 毫秒
#else
    const qint64 fileUnixMs = mtime;
#endif
    const bool settled = (QDateTime::currentMSecsSinceEpoch() - fileUnixMs) > kFpMemoSettleMs;

    QMutexLocker lock(&s_fpMutex);
    // 调用方没解析宽高（w<0）时别把之前存下来的宽高冲掉
    auto old = s_fpCache.find(absPath);
    if (w < 0 && old != s_fpCache.end() && old->size == size && old->mtime == mtime) {
        w = old->w;
        h = old->h;
    }
    if (s_fpCache.size() >= kFpCacheMax) {
        for (auto it = s_fpCache.begin(); it != s_fpCache.end(); ) {
            if (nowMs - it->checkedMs > it->ttlMs) it = s_fpCache.erase(it);
            else                                   ++it;
        }
        if (s_fpCache.size() >= kFpCacheMax) s_fpCache.clear();
    }
    FileFpEntry e;
    e.size      = size;
    e.mtime     = mtime;
    e.checkedMs = nowMs;
    e.ttlMs     = settled ? kFpMemoTtlMs : 0;   // 不稳的文件：ttl=0，下次照样 stat
    e.w         = w;
    e.h         = h;
    s_fpCache.insert(absPath, e);
}

bool calculateFileMD5AndSize(const QString &filePath, QString &md5, int &width, int &height)
{
    if (filePath.isEmpty()) return false;

    const bool   wantSize = (width == 0 && height == 0);   // 调用方没给宽高才需要解析
    const qint64 nowMs    = qcSteadyMs();

    // 绝对路径只做纯字符串清洗（零系统调用）；相对路径才真去取一次绝对路径
    const QString absPath = QDir::isAbsolutePath(filePath)
                                ? QDir::cleanPath(filePath)
                                : QDir(filePath).absolutePath();

    // ── 先查 stat 记忆表：TTL 内同一路径**一次系统调用都不做** ──
    //   本机一次 GetFileAttributesEx ≈ 100~200μs（过滤器驱动），一条带 2 张图的消息
    //   光这一项就是 0.43ms。asset 图（插件自带、几天都不变）以前每条消息都白付这份钱。
    qint64 fsize = 0, fmtime = 0;
    int    wHit = -1, hHit = -1;
    bool   fresh = false;
    {
        QMutexLocker lock(&s_fpMutex);
        auto it = s_fpCache.constFind(absPath);
        if (it != s_fpCache.constEnd() && it->ttlMs > 0
                && nowMs - it->checkedMs <= it->ttlMs) {
            fsize = it->size;
            fmtime = it->mtime;
            wHit  = it->w;
            hHit  = it->h;
            fresh = true;
        }
    }

    if (!fresh) {
        bool ok = false;
#ifdef Q_OS_WIN
        ok = qcFileStatRaw(absPath, fsize, fmtime);
#else
        const QFileInfo fi0(absPath);
        fsize = fi0.size();
        if (fsize > 0) {
            fmtime = fi0.lastModified().toMSecsSinceEpoch();
            ok = true;
        }
#endif
        if (!ok || fsize <= 0) {
            //qWarning() << "文件为空或读取失败:" << filePath;
            return false;
        }
    }

    // ① 指纹 = 绝对路径 + '|' + 大小 + '|' + mtime，**原样拼接，不做任何哈希**
    //   · Windows 文件名不允许 '|'，分隔无歧义；纯可打印字符，写日志/JSON 也干净
    //   · 代价：key 比 16 字节的哈希长（英文路径约 60 字节，中文路径 100+ 字节）——
    //     库按天整库删除，单库最多一天的量，所以这个膨胀是可控的
    md5 = absPath + QLatin1Char('|') + QString::number(fsize)
                + QLatin1Char('|') + QString::number(fmtime);

    if (!wantSize) {
        if (!fresh) rememberFileFp(absPath, fsize, fmtime, -1, -1, nowMs);
        return true;
    }

    // ② 宽高也在记忆里 → 整条链零系统调用、零开文件
    if (fresh && wHit >= 0) {
        width  = wHit;
        height = hHit;
        return true;
    }

    // ③ 记忆过期时 stat 已经做过了：宽高表按 size+mtime 复用，免掉 QImageReader 再开一次文件
    {
        QMutexLocker lock(&s_fpMutex);
        auto it = s_fpCache.find(absPath);
        if (it != s_fpCache.end() && it->size == fsize && it->mtime == fmtime && it->w >= 0) {
            width  = it->w;
            height = it->h;
            it->checkedMs = nowMs;   // 文件确实没变 → 重新给满 TTL
            return true;
        }
    }

    // ④ 只有真没缓存过才解析图片头（QImageReader 自己只拉头部那几 KB）
    QImageReader reader(absPath);
    if (!reader.canRead()) {
        //qWarning() << "无法识别图片格式:" << filePath;
        // 非图片（音频/视频/文件）→ 宽高留 0，并记住，免得每次都再来撞一次
        rememberFileFp(absPath, fsize, fmtime, 0, 0, nowMs);
        return true;
    }
    const QSize size = reader.size();
    if (size.isEmpty()) {
        //qWarning() << "无法获取图片尺寸:" << filePath;
        return false;
    }
    width  = size.width();
    height = size.height();
    rememberFileFp(absPath, fsize, fmtime, width, height, nowMs);

    return true;
}

// ---------------------------------------------------------------------------
// 把指纹串（calculateFileMD5AndSize 的输出）拆成「纯路径」+「版本号」。
//
// 为什么要拆：缓存 key 里带指纹 = **每改一次文件就多一个 key**。
//   插件如果是覆盖式写同一个路径（每次重画 tmp/case.png 再发），一条消息一个 key，
//   旧 key 要躺到过期（1430 分钟）才被清 —— 一天下来能堆到 MemKV 的 10 万条上限。
//   key 里只留路径 → 一个文件永远只有一条记录，覆盖后新版本直接写回同一个 key。
//   版本号挪进**值**里做校验（见 cachedValueIfFreshVer），文件真变了照样会 miss 重传。
//
// 切法：Windows 文件名不允许 '|'，所以「从右数两个 '|'」一定切得开。
//   · 指纹     "C:/a/b.png|12345|133000000000000000"  → path="C:/a/b.png" ver="12345|1330…"
//   · 外链 md5 "9f2c…"（32 位十六进制，没有 '|'）    → path=整串      ver=""（= 不校验，老行为）
// 外链本来就是「URL 即内容」，不会覆盖，不需要拆分。
// ---------------------------------------------------------------------------
static void splitFileFp(const QString &fp, QString &absPath, QString &ver)
{
    absPath.clear();
    ver.clear();
    if (fp.isEmpty()) return;

    const int b = fp.lastIndexOf(QLatin1Char('|'));
    if (b <= 0) { absPath = fp; return; }                  // 没有分隔符 → 外链 md5，整串当 key
    const int a = fp.lastIndexOf(QLatin1Char('|'), b - 1);
    if (a <= 0) { absPath = fp; return; }                  // 只有一个分隔符 → 不是指纹格式，原样当 key
    absPath = fp.left(a);
    ver     = fp.mid(a + 1);                               // "<size>|<mtime>"
}

// ---------------------------------------------------------------------------
// 临时产物**不写上传缓存**（2026-11-13）
//
// 典型形态：插件用相对路径写 tmp/image/out.png、tmp/voice.m4a，而且多半每次重写
// （有的还带随机名 / 时间戳 / uuid）。这种路径永不重复 → 命中率恒为 0，写进缓存只会：
//   · 白占内存（一条 0.5~1.5KB，十万条就是几十上百 MB，32 位版尤其紧张）
//   · 把 MemKV 顶到条目上限，触发分片淘汰 —— 连**真能命中**的固定素材一起被挤掉
//   · 每条消息多一次 QHash 插入（分片锁竞争）
// 所以这类路径只上传、不缓存：下次同路径再来就照常重传（本来也不会命中）。
//
// 判据（三层，且**只认程序工作目录下的 tmp/ 与 temp/**）：
//   ① 路径里必须真的含 "/tmp/" 或 "/temp/" 段 —— 硬保险，前缀表算错也绝不会全挡
//   ② 绝对路径落在 <cwd>/tmp/ 或 <cwd>/temp/ 之下
//   ③ 文件名主干是 32/40/64 位十六进制（内容哈希寻址）→ **照常缓存**
//      tmp/ 下混着程序自己的图缓存：tmp/image/15d4cc…png、tmp/image/ai/a553a6….jpg、
//      tmp/聊天图片/448034….png —— 同名必同内容，缓存真能命中，挡掉就是全部重传。
//
// ⚠ 绝不能把「系统临时目录」算进来：QQ 收到的图全下载在 %TEMP% 下（QQ_1794…png、
//   <uuid>.png），一挡就变成「所有图都不缓存」，2026-11-13 踩过一次。
// ⚠ plugin: 键（appid:plugin:名字）不经过这里 —— 插件显式命名的缓存是「作品」不是产物。
// ---------------------------------------------------------------------------

// 文件名主干是不是 32/40/64 位十六进制（= 内容哈希寻址）。零分配、纯字符扫描。
static bool qcIsHashLikeStem(const QString &stem)
{
    const int n = stem.size();
    if (n != 32 && n != 40 && n != 64) return false;
    for (int i = 0; i < n; ++i) {
        const ushort c = stem.at(i).unicode();
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))
            continue;
        return false;
    }
    return true;
}

static bool isEphemeralMediaPath(const QString &absPath)
{
    if (absPath.isEmpty()) return false;

    // ① 硬保险：必须先出现 tmp/temp 段。
    if (!absPath.contains(QLatin1String("/tmp/"), Qt::CaseInsensitive)
        && !absPath.contains(QLatin1String("/temp/"), Qt::CaseInsensitive))
        return false;

    // ② 必须在工作目录的 tmp/ 或 temp/ 之下（不碰系统临时目录）。
    static const QStringList kPrefixes = []() {
        QStringList r;
        QString cwd = QDir::cleanPath(QDir::currentPath());
        if (cwd.endsWith(QLatin1Char('/'))) cwd.chop(1);   // 盘根 "C:/" → "C:"，否则拼出 "C://tmp/"
        if (!cwd.isEmpty()) {
            r << cwd + QLatin1String("/tmp/")
              << cwd + QLatin1String("/temp/");
        }
        return r;
    }();
    if (kPrefixes.isEmpty()) return false;

    bool inTmp = false;
    for (const QString &p : kPrefixes) {
        if (absPath.startsWith(p, Qt::CaseInsensitive)) { inTmp = true; break; }
    }
    if (!inTmp) return false;

    // ③ 内容哈希命名的（程序自己的图缓存）照常缓存，其余才挡。
    const int slash = absPath.lastIndexOf(QLatin1Char('/'));
    QString stem = absPath.mid(slash + 1);
    const int dot = stem.lastIndexOf(QLatin1Char('.'));
    if (dot > 0) stem.truncate(dot);
    return !qcIsHashLikeStem(stem);
}

// ===========================================================================
// 富媒体长链接驻留（2026-11-29）
// ---------------------------------------------------------------------------
// 富媒体的链接不是「一条链接」，而是**同一个池条目的 rawUrl + 一个时间戳**：
//
//   https://multimedia.nt.qq.com.cn/download?appid=1407&fileid=AbC…&rkey=CAES…  ← rawUrl（几百字节）
//   &t=1733000000000                                                            ← bustRawUrlCache 加的
//
// rawUrl 来自 put 链接池（upload_prepare 的 presignedUrl → put → files 的 raw_url），
// 同一个池条目永远是同一条 rawUrl，一条缓存各存一份 → 上万条就是几十 MB 纯浪费。
//
// ★ 为什么 t 必须原样存回来、绝不能读时重算（本模块最容易改错的一处）：
//   池条目的 cos 对象是**被反复覆盖复写**的 —— 同一个 upload_id 一直 put 不同的图片内容。
//   所以在 QQ 侧只有「当初那条带 t 的链接」在 CDN 上缓存着那张原图。读缓存时若重算一个新 t，
//   就是一条新链接 → QQ 回源 cos → 读到最近一次 put 的内容 → **串图**（显示成别人的图）。
//   即：t 不是「用来刷新的随机数」，而是「指向 QQ CDN 里那张图的索引」，必须逐条存。
//
// 完整链路（一次「复用 put」的生命周期，改这里之前务必读完）：
//   ① 首次：upload_prepare → presignedUrl（**签名 cos 链接，有效期只有 1 小时**）→ put → files → raw_url
//   ② 复用：直接对同一个 presignedUrl 再 put 新图（cos 内容被覆盖）→ bustRawUrlCache 分配一个
//      **全新** t 拼上去 → 「rawUrl&t=新t」就是这张新图；消息发完把条目还回池
//   ③ 腾讯侧：每条「rawUrl&t=xxx」都会被 QQ 图片 CDN 缓存（**缓存 7 天**），之后同一链接不再回源 cos
//      —— 所以 cos 签名 1 小时过期不影响已缓存的图，「rawUrl + 老 t」7 天内始终显示当初那张图
//   ⇒ 新图用新 t、老图用老 t，互不干扰。这就是缓存里必须逐条存 t 的全部原因。
//
// 做法（2026-11-29 结构化后，一个字符都不进缓存条目）：
//   写缓存：base 换成池里分配的**整数编号**，t 存成**整数时间戳**
//           → MemEntry{ richId = 编号, richT = t, body = 空 }
//           （&response-content-type=image%2Fpng 是调用方拼的常量，不存，读时统一补）
//   读缓存：base + "&t=" + <richT> + "&response-content-type=image%2Fpng"
//   普通链接（COS / 本地 / 草料）不是这个形态 → 原样进 MemEntry::body。
//
// 池容量 1024 条（同时活跃的 put 条目只有几十个，正常远到不了）；超了按注册顺序淘汰最早的。
// 被淘汰的编号还原不了 → 下游当「未命中」→ 该图重新上传一次，仅此而已，不会出错。
//
// ⚠ 富媒体的 put 用的是 QQ 的 cos 签名（upload_prepare 返回的 presignedUrl），和我们自己的
//   腾讯云 COS（g_cos / g_neiw 内网改写）是两套完全不同的东西。这里只处理 download 链接末尾
//   的 &t=；带 ?q-sign-… 的 cos 签名串压根不匹配，原样不动。
// ===========================================================================
static const int kRichUrlPoolCap = 1024;

// 渠道链 doRichMediaUpload 拿到 outurl 后统一追加的常量（见 core/cnbuploader.cpp 富媒体分支）。
// 存缓存时剥掉、读缓存时补上 —— 每条省 33 字节，且保证「存进去什么、读出来还是什么」。
static const char kRichTailFixed[] = "&response-content-type=image%2Fpng";

// id 从 1 开始自增（**编号 0 保留给"不是富媒体"**，见 MemKV::MemEntry::richId）。
// 用 quint32 而不是 base36 字符串：缓存条目里直接存 4 字节整数，一个字符都不用存。
struct RichUrlPool {
    QMutex                  lock;
    QHash<QString, quint32> idByBase;    // rawUrl → 编号
    QHash<quint32, QString> baseById;    // 编号 → rawUrl
    QStringList             order;       // 注册顺序（FIFO 淘汰）
    quint32                 seq = 0;     // 编号自增
};
static RichUrlPool &richUrlPool()
{
    static RichUrlPool p;
    return p;
}

// 把「…&t=<毫秒时间戳>[&其它]」拆成 base（&t= 之前）和 tail（&t= 起）。
// 不是这个形状 → false，调用方原样存（COS 的 ?q-sign-…、本地 ?path=、草料的普通 URL 都不带 &t=，不会被碰）。
static bool splitRichMediaUrl(const QString &url, QString *base, QString *tail)
{
    const int ti = url.indexOf(QLatin1String("&t="));
    if (ti <= 0) return false;

    int p = ti + 3;                       // &t= 后面必须是纯数字（时间戳）
    const int n = url.size();
    const int digitsStart = p;
    while (p < n && url.at(p).isDigit()) ++p;
    if (p == digitsStart) return false;                    // &t= 后面没数字 → 不是时间戳
    if (p < n && url.at(p) != QLatin1Char('&')) return false;  // 数字后面不是参数分隔符 → 不是

    *base = url.left(ti);
    *tail = url.mid(ti);
    return !base->isEmpty();
}

// rawUrl → 编号（同一个 rawUrl 永远拿到同一个编号；0 表示失败）
static quint32 internRichUrlBase(const QString &base)
{
    RichUrlPool &pool = richUrlPool();
    QMutexLocker locker(&pool.lock);

    auto it = pool.idByBase.constFind(base);
    if (it != pool.idByBase.constEnd()) return it.value();

    while (pool.order.size() >= kRichUrlPoolCap) {
        const QString oldBase = pool.order.takeFirst();
        pool.baseById.remove(pool.idByBase.take(oldBase));
    }

    const quint32 id = ++pool.seq;               // 从 1 起，0 专门表示"非富媒体"
    pool.idByBase.insert(base, id);
    pool.baseById.insert(id, base);
    pool.order.append(base);
    return id;
}

// 写缓存前：把富媒体链接拆成「池编号 + 时间戳」两个整数，一个字符都不留进条目。
//   只认两种尾巴（都是 bustRawUrlCache 出来后的形态）：
//     "&t=<纯数字>"                                    ← 还没拼 response-content-type
//     "&t=<纯数字>&response-content-type=image%2Fpng"  ← 调用方拼完的常态
//   尾巴是别的形状 → false，调用方原样进 body（宁可多占内存，也不能还原成一条错的链接）。
static bool splitRichMediaValue(const QString &url, quint32 *id, qint64 *t)
{
    if (!url.startsWith(QLatin1String("http"), Qt::CaseInsensitive)) return false;
    QString base, tail;
    if (!splitRichMediaUrl(url, &base, &tail)) return false;         // tail 形如 "&t=1733…"

    const int amp = tail.indexOf(QLatin1Char('&'), 3);               // 时间戳结束处
    const QString ts = (amp < 0) ? tail.mid(3) : tail.mid(3, amp - 3);
    if (ts.isEmpty()) return false;
    if (amp >= 0 && tail.mid(amp) != QLatin1String(kRichTailFixed)) return false;

    bool ok = false;
    const qint64 v = ts.toLongLong(&ok);
    if (!ok || v <= 0) return false;

    const quint32 rid = internRichUrlBase(base);
    if (rid == 0) return false;
    *id = rid;
    *t  = v;
    return true;
}

// 读缓存后：用「池编号 + 时间戳」还原成完整链接；编号已被淘汰 → 空（下游当未命中）
static QString expandRichMediaById(quint32 id, qint64 t)
{
    if (id == 0 || t <= 0) return {};

    RichUrlPool &pool = richUrlPool();
    QMutexLocker locker(&pool.lock);
    const QString base = pool.baseById.value(id);
    if (base.isEmpty()) return {};              // 已被淘汰：当未命中 → 重传一次

    // ⚠ t 原样用回，**不能**在这里重新 bust（见文件头「为什么 t 必须原样存回来」）：
    //   重算 t = 新链接 = QQ 回源 cos = 拿到最近一次 put 的内容 = 串图。
    const QChar sep = base.contains(QLatin1Char('?')) ? QLatin1Char('&') : QLatin1Char('?');
    return base + sep + QLatin1String("t=") + QString::number(t) + QLatin1String(kRichTailFixed);
}

// ---------------------------------------------------------------------------
// 读上传缓存（**唯一入口**）
//   条目在 MemKV 里是**结构化的**（body / expireAt / verA / verB / richId / richT），
//   这里把它还原成下游一直在用的 "<过期秒>||||<payload>" 字符串形态 ——
//   下游（cachedUrlIfFresh / mediaCachedInfos / 各调用点）因此一行都不用改。
//   图片 payload 是 <url>、媒体是裸 file_info 列表。
//
//   ★ 只读不删（2026-10-20，2026-11-13 更新）：
//     cache_db 是**纯内存**（db/memkv.h），过期条目由 main.cpp 里每分钟一次的
//     sweepExpired() 统一回收，所以这里**不需要**再 remove —— 读缓存永远是「一次纯读」：
//       · 一次 QHash 查找（64 片各一把锁，无竞争约 100ns，跟库里有多少条无关）
//       · 不拿全局数据库锁、不碰磁盘、不阻塞别的线程的上传写入
//     命中但已过期 → getEx 直接返回 false，让调用方重新上传；重传成功后覆盖写同一 key，
//     不会堆垃圾条目。
//
//   ver 非空时校验文件版本（imageB_ 用 size|mtime，已拆成两个整数存在条目里）：
//   对不上当未命中 —— 同一个路径永远只有一条 key，覆盖式改写不会堆 key（见 splitFileFp）。
// ---------------------------------------------------------------------------
static QString cachePayloadIfFresh(const QString &key, const QString &ver)
{
    if (!cache_db || key.isEmpty()) return {};

    MemKV::MemEntry e;
    if (!cache_db->getEx(key, e)) return {};    // ← 整个读缓存链路就这一次库访问（含过期判断）

    // ① 文件版本校验：比两个整数，不再从字符串里切 "ver=…||||" 那一段
    if (!ver.isEmpty()) {
        const int bar = ver.indexOf(QLatin1Char('|'));
        if (bar > 0) {
            bool okA = false, okB = false;
            const qint64 a = ver.left(bar).toLongLong(&okA);
            const qint64 b = ver.mid(bar + 1).toLongLong(&okB);
            if (okA && okB && (e.verA != a || e.verB != b))
                return {};                      // 文件被覆盖过 → 未命中
        }
    }

    // ② payload：富媒体用「池编号 + t」现场还原（t 必须原样用回，理由见文件头）
    QString payload;
    if (e.richId != 0) {
        payload = expandRichMediaById(e.richId, e.richT);
        if (payload.isEmpty()) return {};       // 编号已被淘汰 → 未命中，重传一次
    } else {
        payload = e.body;
    }
    if (payload.isEmpty()) return {};

    // ③ 拼回 "<过期秒>||||<payload>"：下游仍按这个格式取值，接口保持不变
    if (e.expireAt != 0)
        return QStringLiteral("%1||||%2").arg(e.expireAt).arg(payload);
    return payload;
}

// 无版本校验的读（plugin: 键、外链 md5 走这条）
static QString cachedValueIfFresh(const QString &key)
{
    return cachePayloadIfFresh(key, QString());
}

// 带「文件版本」校验的读：key 里只有路径，指纹已拆成 verA/verB 存在条目字段里（见 splitFileFp）。
// 版本不一致 = 这个路径已经被覆盖写过 → 当**未命中**，调用方重新上传、写回同一条 key。
// 这样「一个文件永远只有一条缓存」，覆盖式写入也不会堆 key。
// 返回值**不含 ver 段**，下游（mediaCachedInfos / lastIndexOf 那套）一行都不用改。
static QString cachedValueIfFreshVer(const QString &key, const QString &ver)
{
    return cachePayloadIfFresh(key, ver);
}

// 写一条单值缓存（图片 URL / 单条 file_info 都走它）。
//   ver 非空 → 拆成 verA/verB 两段整数存，读时按版本比对；
//   ver 为空 → 无版本校验（plugin: 键永远走这条）。
//   pathHint = 这条缓存对应的本地文件路径（外链 md5 也照传，判据不会命中它）：
//              落在工作目录 tmp/ 下的临时产物就**一律不写**，见 isEphemeralMediaPath。

// 富媒体链接在腾讯侧有 7 天 CDN 缓存（cos 签名 1 小时过期不影响：命中 CDN 缓存不回源 cos），
// 所以本地缓存也留 6 天，留一天余量。其他渠道维持调用方给的 1430 分钟：
//   · 自己腾讯云 COS 的 ?q-sign-… 链接 1 小时就废，给它挂 6 天 = 下游拿死链、还不重传；
//   · 本地图床 / 草料链接本身长期有效，但没必要跟着拉长。
static const qint64 kRichCacheTtlSec = 6LL * 24 * 60 * 60;

// "<size>|<mtime>" → verA/verB 两个整数；格式不对就留 0/0（= 不做版本校验）
static void fillFileVer(MemKV::MemEntry &e, const QString &ver)
{
    if (ver.isEmpty()) return;
    const int bar = ver.indexOf(QLatin1Char('|'));
    if (bar <= 0) return;
    bool okA = false, okB = false;
    const qint64 a = ver.left(bar).toLongLong(&okA);
    const qint64 b = ver.mid(bar + 1).toLongLong(&okB);
    if (okA && okB) { e.verA = a; e.verB = b; }
}

static void putValueCacheVer(const QString &key, const QString &value, qint64 expire,
                             const QString &ver, const QString &pathHint)
{
    if (!cache_db || key.isEmpty() || value.isEmpty() || expire <= 0) return;
    if (isEphemeralMediaPath(pathHint)) return;        // tmp/ 下的临时产物：只上传、不缓存

    MemKV::MemEntry e;

    // ① 富媒体：链接拆成「池编号 + 时间戳」两个整数，一个字符都不进条目
    quint32 richId = 0;
    qint64  richT  = 0;
    if (splitRichMediaValue(value, &richId, &richT)) {
        e.richId = richId;
        e.richT  = richT;
        // 过期时间**由分配的时间戳 t 推导**（t/1000 + 6 天），不用「写缓存时刻」：
        //   t 是 bustRawUrlCache 分配那一刻 = 这张图进 QQ CDN 的时刻，6 天窗口从它起算最准。
        const qint64 richEnd = richT / 1000 + kRichCacheTtlSec;
        if (richEnd > expire) expire = richEnd;
    } else {
        e.body = value;                                // 普通条目：URL / file_info 原样
    }

    // ② 文件版本：拆成两个整数（"<size>|<mtime>"）
    fillFileVer(e, ver);

    e.expireAt = expire;
    cache_db->putEx(key, e);
}

// 写一条「纯载荷 + 版本」的缓存（媒体 file_info 列表走这儿）。
// 与 putValueCacheVer 的区别只有一点：载荷确定不是富媒体链接，不用试拆。
static void putPayloadCache(const QString &key, const QString &payload, qint64 expire,
                            const QString &ver)
{
    if (!cache_db || key.isEmpty() || payload.isEmpty() || expire <= 0) return;
    MemKV::MemEntry e;
    e.body     = payload;
    e.expireAt = expire;
    fillFileVer(e, ver);
    cache_db->putEx(key, e);
}

// 「<过期秒>||||<url>」格式的缓存 → 新鲜时返回 url；缺失 / 过期 / 不是这个格式一律空。
// 和各个调用点原来手写的 lastIndexOf("||||") 解析是同一套规则，抽出来给 plugin: 键用。
static QString cachedUrlIfFresh(const QString &key)
{
    const QString v = cachedValueIfFresh(key);
    if (v.isEmpty()) return {};
    const int sep = v.lastIndexOf(QStringLiteral("||||"));
    if (sep <= 0) return {};
    bool ok = false;
    const qint64 expire = v.left(sep).toLongLong(&ok);
    if (!ok) return {};
    if (QDateTime::currentSecsSinceEpoch() >= expire) return {};
    const QString url = v.mid(sep + 4);
    // plugin: 键可能被两种用途共用（md 图片存 URL、富媒体/媒体标签存裸 file_info）。
    // 这里只认「真的像 URL」的值：拿到 file_info 时当未命中，交给图片上传逻辑重新传，
    // 免得把一坨 file_info 当图片地址塞进 Markdown。
    if (!url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        && !url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        && !url.startsWith(QLatin1String("qqbot-media://"), Qt::CaseInsensitive))
        return {};
    return url;
}

// 前向声明：定义在文件后半部分（媒体上传缓存那一节）
static QStringList mediaCachedInfos(const QString &cached);

// plugin: 键的**统一读法**（富媒体/语音/视频/文件 用）：
//   缓存值是 "过期秒||||info1||info2||…"，info 是**裸 file_info**（图片 1 条、切段音频 N 条）。
//   同一份文件（同一张图/同一首歌）只要还在有效期内，就直接复用上次上传好的 file_info，
//   不用再走一遍上传（file_info 是账号级的，跨号不通用 —— key 里带 appid）。
//   返回空 = 没有 / 过期 / 认不出 → 调用方重新上传。
static QStringList cachedMediaInfosIfFresh(const QString &key)
{
    const QStringList infos = mediaCachedInfos(cachedValueIfFresh(key));
    // 值可能是「md 图片」（type==1）存进来的 URL —— 同一个 plugin 名字被两种用途共用时会出现。
    // URL 不是 file_info，拿去 send_Media 必失败，所以这里当未命中，让调用方重新上传。
    if (infos.size() == 1
        && (infos.first().startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
            || infos.first().startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
            || infos.first().startsWith(QLatin1String("qqbot-media://"), Qt::CaseInsensitive)))
        return {};
    return infos;
}


// 与 cachedMediaInfosIfFresh 同，但 key 里只有路径、指纹在值里（见 cachedValueIfFreshVer）。
//   ver 为空时行为完全等同于 cachedMediaInfosIfFresh（外链 md5 / 没指纹的调用）。
static QStringList cachedMediaInfosIfFreshVer(const QString &key, const QString &ver)
{
    const QStringList infos = mediaCachedInfos(cachedValueIfFreshVer(key, ver));
    if (infos.size() == 1
        && (infos.first().startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
            || infos.first().startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
            || infos.first().startsWith(QLatin1String("qqbot-media://"), Qt::CaseInsensitive)))
        return {};
    return infos;
}


// 异步发送的「回执投递」：把框架完成回调里的响应，送回**发起它的那个插件**。
//
// 两种语言走两条通道（都由 reqId 的格式区分，Python 的是随机 16 位、不相撞）：
//   · Python：拿 GIL → qiancao_sdk._deliver → loop.call_soon_threadsafe 排进事件循环
//     （调用现场是 QThreadPool 的 worker，不是那条事件循环线程，直接改 Future 会破坏线程模型）
//   · JS：reqId = "#js|<uuid>|<请求id>" → NodePluginManager::deliverApiResult
//     → 主线程 QProcess 写回该 Worker，bridge 的 pending 按 id 命中
static void deliverPluginAsyncResult(const QString &reqId, const QString &resp)
{
    if (reqId.isEmpty()) return;

    // ── JS 插件：reqId 形如 "#js|<uuid>|<请求id>"（bridge.js 的 send_message_async）──
    //   用 NodeProcess::sendResponse 把结果写回那个 Worker，bridge 的 pending 按 id 命中，
    //   插件那边 await 的 Promise 就拿到真实响应（含 plugin: 键不可用时的 JSON 数组）。
    if (reqId.startsWith(QLatin1String("#js|"))) {
        const int bar = reqId.lastIndexOf(QLatin1Char('|'));
        if (bar > 4) {
            const QString uuid = reqId.mid(4, bar - 4);
            const int jsId = reqId.mid(bar + 1).toInt();
            if (!uuid.isEmpty() && jsId > 0)
                NodePluginManager::instance().deliverApiResult(uuid, jsId, resp);
        }
        return;
    }

    if (!Py_IsInitialized()) return;      // 解释器已在收尾 → 直接丢，别在关停阶段崩
    py::gil_scoped_acquire gil;
    try {
        py::module_ m = py::module_::import("qiancao_sdk");
        if (py::hasattr(m, "_deliver"))
            m.attr("_deliver")(reqId.toStdString(), resp.toStdString());
    } catch (const py::error_already_set &e) {
        qWarning() << "[qiancao] 异步回执投递失败 reqId=" << reqId << ":" << e.what();
    }
}

// 把插件 API 的第 7 参（`_7`）直接变成底层要的 Callback —— 各 case 通用。
//   `_7` 非空 = Python SDK 的 `xxx_async()` 调用 → 底层（Get/Post/Delete/put2）见到 Callback 就走
//            PostAsync/GetAsync 等异步分支，完成后由 deliverPluginAsyncResult 唤醒等待中的协程；
//   `_7` 为空（JS / DLL 插件、老的同步调用）→ 返回**空 Callback**，底层原样走同步，行为一字不变。
// ⚠ 回调只按值捕获 reqId，**绝不捕获 this** —— 请求飞行途中客户端被摘表销毁也不会悬空。
static Callback pluginAsyncCb(const char *_7)
{
    if (_7 == nullptr) return Callback();
    const QString reqId = toQString(_7);
    if (reqId.isEmpty()) return Callback();
    return [reqId](const QString &resp, QNetworkReply::NetworkError) {
        deliverPluginAsyncResult(reqId, resp);
    };
}

// ---------------------------------------------------------------------------
// 「插件自更新 / 自重载」的防重入表（API_ID_RELOAD_PLUGIN 专用）
// ---------------------------------------------------------------------------
// 延迟 5 秒 + 下载解压可能几十秒，这期间同一插件完全可能被再触发一次
// （群里连着两条指令、插件自己在循环里调）。两次更新会同时删 / 改**同一个**
// plugins/<目录>，结果是谁也别想装对 —— 所以按 uuid 只放行一个。
static QMutex g_pluginReloadMutex;
static QSet<QString> g_pluginReloadPending;

// true = 占位成功（本次已受理）；false = 该插件已有一个在排队
static bool pluginReloadAcquire(const QString &uuid)
{
    QMutexLocker locker(&g_pluginReloadMutex);
    if (g_pluginReloadPending.contains(uuid)) return false;
    g_pluginReloadPending.insert(uuid);
    return true;
}
static void pluginReloadRelease(const QString &uuid)
{
    QMutexLocker locker(&g_pluginReloadMutex);
    g_pluginReloadPending.remove(uuid);
}


// Python 入口（pybind11 绑的就是它）。
//   `release` 是局部 RAII：myCallback 先跑完 → release 析构、**重新拿回 GIL** → 然后 pybind11
//   才 decode 成 str。顺序不能变，否则就是无 GIL 调 Python C API。
//   返回值直接透传 myCallback 的 TLS 指针：pybind 会立刻拷成 Python str，拷完就不再用。
const char* myCallbackA(const char* uuid, int apiId, int appid, const char* _1, const char* _2,
                       const char* _3, const char* _4, const char* _5,
                       const char* _6, const char* _7, const char* _8)
{
    py::gil_scoped_release release;
    return myCallback(uuid,apiId,appid,_1,_2,_3,_4,_5,_6,_7,_8);
}
// 真正的实现：内部用 thread_local 缓冲拼结果，返回的是 **TLS 裸指针**（框架持有、只读）。
// 本函数不直接对外 —— 交给插件的是下面的 myCallback，它只做两件事：透传指针、
// 给「同步就返回」的结果补一次异步回执投递（理由见那里）。
static const char* myCallbackImpl(const char* uuid, int apiId, int appid, const char* _1, const char* _2,
                       const char* _3, const char* _4, const char* _5,
                       const char* _6, const char* _7, const char* _8) {

    static thread_local std::string result="{}";
    result="{}"; //初始化（只清内容，capacity 保留）
     //qDebug() << "apiid:"<< apiId << " appid:"<< appid << " _1:" << _1 << "_2" <<_2 << "_3"<<_3 << "_4"<<_4 << "_5"<<_6 << "_7"<<_7 ;
    if (apiId == 10000) {
        miaomiao32 = 0;
        return result.c_str();
    }
    if (apiId == 10001) {//32位异常
        QString text = toQString(_1);
        if (_2 == nullptr || strlen(_2) == 0) {
            AppendEventLog(text);
           return result.c_str();
        }

        AppendEventLog(text,toInt(_2));
        return result.c_str();
    }
    if(apiId==10002)
    {
        botnomsg(appid,toInt(_1),toQString(_2),toQString(_3));
        return result.c_str();
    }

    QString pname;
    int pluginindex=0;
    if(strcmp(uuid, g_keyuuid2) != 0)
    {
        for(int i=0;i<m_pluginList.size();i++)
        {
            if(m_pluginList[i].uuid!=uuid) continue;
            pluginindex=i;
            if(apiId==OUTLOG || apiId ==API_ID_SEND_MESSAGES || apiId == API_ID_SEND_MESSAGES_ARK)
                pname = "["+m_pluginList[i].name+"]";
            else
                pname = "[]";
            break;
        }
        if(apiId==API_ID_AI)
        {
            result = "无权限调用内置Ai 请等待授权添加？";
            return result.c_str();//这里
        }
    }else{
        pname = "[私有指令]";
    }
    if(pname.isEmpty()) return result.c_str();

    // ── 插件测试（插件页「测试插件」按钮）：正在测的那个插件发的「文本 / 卡片」一律扣下 ──
    //   插件想说出去的话就是判断「有没有复读用户输入」的证据，这里存进测试收集表后
    //   直接当发送成功返回 —— 不 POST、不写日志、一个字都不出这台机器。
    //   ⚠ 必须放在下面的「bot 在线检查」**之前**：测试不该要求机器人已登录，
    //     否则用户为了查一句复读还得先掉线重连一次。
    //   ⚠ 归属：优先按 msgid 里的 "|T<序号>|" 认（见 pluginTestMsgId），
    //     插件没把 msgid 回传时由收集器退化成「当前正在测的那条」。
    if ((apiId == API_ID_SEND_MESSAGES || apiId == API_ID_SEND_MESSAGES_ARK) && pluginTestActive()) {
        if (pluginTestIntercept(toQString(uuid), toQString(_4), toQString(_3))) {
            // Python SDK 的 *_async 在等回执：给一个和真发送成功一样的 "{}"，别让协程挂到超时。
            const QString testReqId = toQString(_7);
            if (!testReqId.isEmpty())
                deliverPluginAsyncResult(testReqId, QStringLiteral("{}"));
            result = "{}";
            return result.c_str();
        }
    }

    QQBotClient *client=nullptr;
    if(apiId!=OUTLOG && apiId!=API_ID_BOT_LIST && apiId!=API_ID_PYTHON_HTTP && apiId!=API_ID_HTMLIMG1 && apiId!=API_ID_HTMLIMG2 && apiId!=API_ID_AI && apiId!=API_ID_RELOAD_PLUGIN)
    {
        bool ok=false;
        for(int i=0;i<m_accounts.size();i++)
        {
            if(m_accounts[i]->appid_int!=appid) continue;
            if(!m_accounts[i]->online)
            {
                result = "{\"msg\":\"bot不在线\"}";
                AppendEventLog(QString("插件：%1 发送消息：%2 时bot不在线 无法发送消息 目标appid:%3").arg(pname,toQString(_3),QString::number(appid)));
                return result.c_str();
            }
            ok = true;
            if(m_botClients.contains(appid))
            {
                client = m_botClients[appid];
                break;
            }
            result = "{\"msg\":\"client没找到 代表机器人未登录 一般来说online 是 false 这里不会执行\"}";
            return result.c_str();
        }
        if(!ok)
        {
            AppendEventLog(QString("插件：%1 发送消息：%2 时指定appid不可用 无法发送消息 目标appid:%3").arg(pname,toQString(_3),QString::number(appid)));
            return result.c_str();
        }
    }


    switch (apiId) {
    case OUTLOG: {
        QString text = pname+toQString(_1);
        if (_2 == nullptr || strlen(_2) == 0) {
            AppendEventLog(text);
            break;
        }

        AppendEventLog(text,toInt(_2));
        break;
    }
    case API_ID_SEND_MESSAGES: {
        m_pluginList[pluginindex].SendQuantity++;
        int type = toInt(_1);
        QString openid = toQString(_2);
        QString ret;
        if(openid.isEmpty())
        {
            ret = "对象id为空";
            result = ret.toStdString();
            break;
        }
        QString text =toQString(_3);
        QString msgid = toQString(_4);
        int is_wakeup = wakeupToInt(toQString(_5));
        if(logPage->wanzjson){
            logPage->onNewLogAdded(QString("appid:%1 群id:%2 消息：%3 msgid:%4").arg(appid).arg(openid,text,msgid));
        }
        const QString reqId = (_7 == nullptr) ? QString() : toQString(_7);
        const QString pn = (strcmp(uuid, g_keyuuid2) != 0) ? toQString(uuid) : pname;

        const int recallSec = qBound(0, toInt(_8), QQBotClient::kRecallMaxSec);

        {
            const int gateTok = toolGateTokenFromMsgId(msgid);
            if (gateTok > 0 && toolGateIntercept(gateTok, text)) {
                // ⚠ Python SDK 的 *_async 版在等回执：不回调的话协程会一直挂到超时。
                //   这里给一个和真发送成功一样的 "{}"，让它以为发出去了。
                if (!reqId.isEmpty())
                    deliverPluginAsyncResult(reqId, QStringLiteral("{}"));
                result = "{}";
                break;
            }
        }


        if(toBool(_6))
        {
            if(reqId.isEmpty())
                ret = client->send_msgAsync(type, openid, pn, text, msgid, is_wakeup,
                                            false, 0, false, Callback(), recallSec);
            else
                ret = client->send_msgAsync(type, openid, pn, text, msgid, is_wakeup,
                                            false, 0, false,
                                            [reqId](const QString &resp, QNetworkReply::NetworkError) {
                                                deliverPluginAsyncResult(reqId, resp);
                                            }, recallSec);
        }
        else
            ret = client->send_messages(type, openid, pn, text, msgid, is_wakeup,
                                        false, 0, false, recallSec);
        result = ret.toStdString();
        break;
    }
    case API_ID_SEND_MESSAGES_ARK: {
        m_pluginList[pluginindex].SendQuantity++;
        int type = toInt(_1);
        QString openid = toQString(_2);
        QJsonObject ark = toJsonObject(_3);
        QString msgid = toQString(_4);
        int is_wakeup = wakeupToInt(toQString(_5));

        MessageLogContext ctx;
        ctx.recallSec = qBound(0, toInt(_8), QQBotClient::kRecallMaxSec);
        ctx.isReply = !msgid.isEmpty();      // 主动消息（没有要回复的 msgid）不撤
        if (Callback cb = pluginAsyncCb(_7)) { ctx.cb = cb; ctx.openid = openid; }
        QString ret = client->send_messages_ark(type, openid,pname, ark, msgid, is_wakeup, 0, ctx);
        result = ret.toStdString();
        break;
    }
    case API_ID_DELETE_MESSAGES: {
        int type = toInt(_1);
        QString openid = toQString(_2);
        QString msgid = toQString(_3);

        QString ret = client->delete_messages(type, openid, msgid, pluginAsyncCb(_7));
        result = ret.toStdString();
        break;
    }
    case API_ID_GENERATE_SHARE_LINK: {
        QString callback_data = toQString(_1);
        QString ret = client->generate_share_link(callback_data, pluginAsyncCb(_7));
        result = ret.toStdString();
        break;
    }
    case API_ID_RESPOND_INTERACTION: {
        QString interaction_id = toQString(_1);
        int code = toInt(_2);
        QString data = toQString(_3);
        QString ret = client->respond_interaction(interaction_id, code, data, pluginAsyncCb(_7));
        result = ret.toStdString();
        break;
    }
    case API_ID_BOT_LIST:{
        QString ret = botlist();
        result = ret.toStdString();
        break;
    }
    case API_ID_GET_OPENID: {
        if(!g_botdb.contains(appid))
        {
            result = "";
            break;
        }
        if(!g_botdb.contains(appid)) break ;
        BotDB *db = g_botdb[appid];
        QString user;
        db->getOpenIdBySeqId(toInt(_1),user);
        result =user.toStdString();
        break;
    }
    case API_ID_GET_USER_NAME: {

        if(!g_botdb.contains(appid))
        {
            result = "";
            break;
        }

        QString text = toQString(_1);
        // _2 = 是否取「默认昵称」：true / 不传 → 原始 nickname（老行为）；
        //      false → 审核后的正式昵称 name（可能为空，没审核过就是空串）
        bool use_default = (_2 == nullptr || strlen(_2) == 0) ? true : toBool(_2);

        BotDB *db = g_botdb[appid];

        if(text.size()==32)
        {
            // 长 id：一次调用同时拿到原始昵称和审核后的昵称（后者可能为空）
            QString name, review_name;
            db->getOrUpdateUser(text, name, review_name);
            result = (use_default ? name : review_name).toStdString();
            break;
        }

        UserRecord userShort{};
        if(!db->getUserBySeqId((uint32_t)text.toInt(), userShort))
        {
            result = "";
            break;
        }

        result = use_default ? std::string(userShort.nickname) : std::string(userShort.name);
        break;
    }
    case API_ID_PYTHON_HTTP: {

        result = "弃用..";
        break;
    }
    case API_ID_GET_USER_ID: {
        if(!g_botdb.contains(appid))
        {
            result = "";
            break;
        }
        BotDB *db = g_botdb[appid];
        QString name;
        uint32_t id = db->getOrUpdateUser(toQString(_1),name);
        result = id;
        break;
    }
    case API_ID_HTMLIMG1: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="HTMLIMG1参数1为空";
            break;
        }
        result = renderInThread(text,toInt((_2))).toStdString();
        break;
    }
    case API_ID_HTMLIMG2: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="HTMLIMG2参数1为空";
            break;
        }
        result = ScreenA->captureHtmlSync(text,toInt(_2),toInt(_3),toInt(_4)).toStdString();
        break;
    }
    case API_ID_DS: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="添加定时 参数1 备注为空";
            break;
        }
        QString text2 = toQString(_2);
        if(text2.isEmpty())
        {
            result ="添加定时 参数3 定时时间为空";
            break;
        }
        QString text3 = toQString(_4);
        if(text3.isEmpty())
        {
            result ="添加定时 参数3 python代码为空";
            break;
        }
        result = schedule->add_byAi(text,appid,text2,toInt(_3),text3).toStdString();
        break;
    }
    case API_ID_AI: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="添加定时 参数1 模型不能是空";
            break;
        }
        QString text2 = toQString(_2);
        if(text2.isEmpty())
        {
            result ="添加定时 参数2 提交AI 内容不能是空";
            break;
        }
        result = ai_ui->Ai_post(text,text2,toInt(_3)).toStdString();
        break;
    }
    case API_ID_GET_MEMBER: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取用户信息 参数1 群id不能是空";
            break;
        }
        QString text2 = toQString(_2);
        if(text2.isEmpty())
        {
            result ="获取用户信息 参数2 用户id 内容不能是空";
            break;
        }
        result = client->get_groups_members(text,text2, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_groups_info: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取用户信息 参数1 群id不能是空";
            break;
        }

        result = client->get_groups_info(text, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_groups_bot_state: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取机器人状态 参数1 群id不能是空";
            break;
        }

        result = client->get_groups_bot_state(text, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_MEMBER_LIST: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取群成员列表 参数1 群id不能是空";
            break;
        }
        QString cursor = toQString(_2);

        result = client->get_members_list(text, cursor, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_SET_JOIN_REQUEST: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="处理加群 参数1 群id不能是空";
            break;
        }
        QString user = toQString(_2);
        if(user.isEmpty())
        {
            result ="处理加群 参数2 用户ID不能是空";
            break;
        }
        bool op = toBool(_3);
        QString id = toQString(_4);
        QString reject = toQString(_5);
        bool bilack = toBool(_6);
        result = client->approveGroupJoinRequest(text,user,op,id,reject,bilack, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_SET_MUTE_G: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="设置禁言 参数1 群id不能是空";
            break;
        }
        QString user = toQString(_2);
        if(user.isEmpty())
        {
            result ="设置禁言 参数2 JSON不能是空";
            break;
        }
        QJsonDocument doc = QJsonDocument::fromJson(user.toUtf8());
        if (doc.isNull() || !doc.isArray()) {

            result ="设置禁言 参数2 json无法解析";
            break  ;
        }
        QJsonArray membersArray = doc.array();
        result = client->setGroupRestrictChatSetting(text,membersArray, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_MUTE_LIST_G: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取禁言列表 参数1 群id不能是空";
            break;
        }
        result = client->getGroupRestrictChatSetting(text, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_JOIN_REQUEST_LIST: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取加群列表 参数1 群id不能是空";
            break;
        }
        result = client->getjoin_request_list(text, 20, QString(), pluginAsyncCb(_7)).toStdString();
        break;
    }
    // 查询群公告列表（api 28）：_1 群 openid、_2 游标（空=首页）、_3 单页数量（空/0=10，最大 50）
    // 返回 announces[]（type=announcement 公告 / instruction 入群须知）+ next_cursor（空=没有更多）
    // ⚠ 仅白名单机器人可用，否则平台回 11253
    case API_ID_GET_GROUP_ANNOUNCES: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取群公告列表 参数1 群id不能是空";
            break;
        }
        QString cursor = toQString(_2);
        int limit = toInt(_3);          // 空串/nullptr → 0，交给下面按默认 10 处理

        result = client->get_group_announces(text, cursor, limit, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GET_GROUP_BLCKLIST: {

        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="获取群黑名单列表 参数1 群id不能是空";
            break;
        }
        QString cursor = toQString(_2);

        result = client->get_member_blacklist(text,cursor, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_GROUP_BLCKLIST: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="设置群黑名单列表 参数1 群id不能是空";
            break;
        }
        QString user_list = toQString(_2);
        bool op = toBool(_3);
        result = client->member_blacklist(text,user_list,op, pluginAsyncCb(_7)).toStdString();
        break;
    }
    case API_ID_REMOV_MEMBER: {
        QString text = toQString(_1);
        if(text.isEmpty())
        {
            result ="移除群成员 参数1 群id不能是空";
            break;
        }
        QString user_list = toQString(_2);
        if(user_list.isEmpty())
        {
            result ="移除群成员 参数2 设置的用户不能是空";
            break;
        }
        bool add_blacklist = toBool(_3);
        result = client->del_members(text,user_list,add_blacklist, pluginAsyncCb(_7)).toStdString();
        break;
    }
    // ==================== 插件自更新 / 自重载 ====================
    // 参数1（文本型）：
    //   ""          → 5 秒后重载**调用者自己**
    //   插件市场 JSON → 5 秒后下载 JSON 指定的包，覆盖更新自己，再重载
    //
    // JSON 字段与 plugin/plugininstaller.h、插件市场一致：
    //   downloadUrl        Windows 包 / Python、JS 的通用包
    //   downloadUrl_linux  原生库（DLL / DLL32）的 Linux 包
    //   index              原生库入口文件基名（可选，缺省按目录内容识别）
    //   type / id / name   可选；type 缺省按**已装插件自己的类型**推断
    //   也接受 url / link 这类别名，方便插件直接拼一段短 JSON。
    //   还可以把市场接口的原始返回（对象数组，或 {"plugins":[...]}）整段丢进来 ——
    //   会按 id / name 挑出"自己那一条"。
    //
    // ⚠ 为什么要等 5 秒：这次调用**就在插件自己的栈上**（原生库导出函数 / Python handler /
    //   JS 回调）。当场 uninstall 等于把脚下的地板拆了 —— 必须等本函数返回、控制权交回
    //   框架之后再动手。这也是为什么下载放在 5 秒之后而不是现在。
    // ⚠ 只更新**调用者自己**：JSON 里的 id / name 只用于在市场列表里认出自己那条，
    //   不会去动别的插件。
    case API_ID_RELOAD_PLUGIN: {
        const QString selfUuid = toQString(uuid);
        const QString argText  = toQString(_1).trimmed();

        // 私有指令通道（g_keyuuid2）不对应任何插件，直接拒绝
        if (pluginindex < 0 || pluginindex >= m_pluginList.size()
            || m_pluginList[pluginindex].uuid != selfUuid) {
            result = R"({"ok":false,"msg":"只有插件自己可以调用重载接口"})";
            break;
        }

        const QString selfName = m_pluginList[pluginindex].name;
        const QString selfId   = m_pluginList[pluginindex].id;
        const int     selfType = m_pluginList[pluginindex].type;

        // ---- 解析 JSON（空串 = 只重载）----
        PluginInfo2 upd;
        if (!argText.isEmpty()) {
            QJsonParseError perr;
            const QJsonDocument doc = QJsonDocument::fromJson(argText.toUtf8(), &perr);
            if (perr.error != QJsonParseError::NoError) {
                result = QString(R"({"ok":false,"msg":"参数 JSON 解析失败：%1"})")
                             .arg(perr.errorString()).toStdString();
                break;
            }

            // 在市场列表里按 id / name 认自己那一条
            auto pickSelf = [&](const QJsonArray &arr) {
                for (const QJsonValue &v : arr) {
                    const QJsonObject c = v.toObject();
                    if ((!selfId.isEmpty() && c.value("id").toString() == selfId)
                        || (!selfName.isEmpty() && c.value("name").toString() == selfName))
                        return c;
                }
                return QJsonObject();
            };

            QJsonObject obj;
            if (doc.isArray()) {
                obj = pickSelf(doc.array());
                if (obj.isEmpty()) {
                    result = R"({"ok":false,"msg":"JSON 数组里没有这个插件（按 id / name 匹配不上）"})";
                    break;
                }
            } else if (doc.isObject()) {
                const QJsonObject o = doc.object();
                const QJsonArray arr = o.value("plugins").toArray().isEmpty()
                                     ? o.value("data").toArray()
                                     : o.value("plugins").toArray();
                if (!arr.isEmpty()) {
                    obj = pickSelf(arr);
                    if (obj.isEmpty()) {
                        result = R"({"ok":false,"msg":"JSON 列表里没有这个插件（按 id / name 匹配不上）"})";
                        break;
                    }
                } else {
                    obj = o;   // 就是一个插件对象
                }
            } else {
                result = R"({"ok":false,"msg":"参数 JSON 必须是对象或数组"})";
                break;
            }

            auto pickStr = [&](std::initializer_list<const char *> keys) {
                for (const char *k : keys) {
                    const QString v = obj.value(QLatin1String(k)).toString().trimmed();
                    if (!v.isEmpty()) return v;
                }
                return QString();
            };

            upd.downloadUrl      = pickStr({"downloadUrl", "download_url", "url", "link"});
            upd.downloadUrlLinux = pickStr({"downloadUrl_linux", "download_url_linux",
                                            "url_linux", "link_linux"});
            upd.index            = pickStr({"index", "entry"});
            upd.type             = pickStr({"type"});
            upd.id               = pickStr({"id"});
            upd.name             = pickStr({"name"});

            if (upd.downloadUrl.isEmpty() && upd.downloadUrlLinux.isEmpty()) {
                result = R"({"ok":false,"msg":"JSON 里没有下载地址（downloadUrl / downloadUrl_linux）"})";
                break;
            }
            if (upd.type.isEmpty()) {
                // 只影响 Linux 上取哪个包地址（原生库用 downloadUrl_linux，Python/JS 用通用包）
                switch (selfType) {
                case 0: upd.type = QStringLiteral("Python"); break;
                case 1: upd.type = QStringLiteral("DLL");    break;
                case 2: upd.type = QStringLiteral("DLL32");  break;
                case 3: upd.type = QStringLiteral("JS");     break;
                default: break;
                }
            }
            // 缺省用调用者自己的身份去定位旧实例
            if (upd.id.isEmpty())   upd.id   = selfId;
            if (upd.name.isEmpty()) upd.name = selfName;
        }

        const bool doUpdate = !argText.isEmpty();

        // 同一插件只放行一个（上一次还在 5 秒延迟 / 下载解压里就别插队）
        if (!pluginReloadAcquire(selfUuid)) {
            result = R"({"ok":true,"msg":"该插件已有一个重载/更新在排队，本次忽略","delay":5})";
            break;
        }

        // ---- 5 秒后（排到主线程事件循环）再动手 ----
        QMetaObject::invokeMethod(qApp, [doUpdate, selfUuid, selfName, upd]() {
            QTimer::singleShot(5000, qApp, [doUpdate, selfUuid, selfName, upd]() {
                // 重新按 uuid 定位：这 5 秒里插件可能被手动卸掉 / 换了目录
                int idx = -1;
                for (int i = 0; i < m_pluginList.size(); ++i) {
                    if (m_pluginList[i].uuid == selfUuid) { idx = i; break; }
                }
                if (idx < 0) {
                    AppendEventLog(QString("[插件重载] %1 已不在插件列表里（可能已被卸载），放弃")
                                       .arg(selfName), 0xff);
                    pluginReloadRelease(selfUuid);
                    return;
                }
                if (!pluginPage) {
                    pluginReloadRelease(selfUuid);
                    return;
                }

                // 只重载
                if (!doUpdate) {
                    AppendEventLog(QString("[插件重载] %1 按插件请求重载").arg(selfName));
                    pluginPage->Reload_Plugin(idx);
                    pluginReloadRelease(selfUuid);
                    return;
                }

                // 更新：目录取**当前**记录里的实际落地目录（不是 5 秒前的快照）
                const QString targetDir =
                    PluginInstaller::installDirOf(m_pluginList[idx].path);
                if (targetDir.isEmpty()) {
                    AppendEventLog(QString("[插件更新] %1 失败：拿不到插件目录").arg(selfName), 0xff);
                    pluginReloadRelease(selfUuid);
                    return;
                }

                // 下载 + 解压是阻塞的（可能几十秒），扔后台线程；卸载 / 加载由它自己投回主线程
                std::thread([selfUuid, selfName, upd, targetDir]() {
                    QString note;
                    const QString err = PluginInstaller::updateInstalledPlugin(upd, targetDir, note);
                    if (err.isEmpty())
                        AppendEventLog(QString("[插件更新] %1 %2").arg(selfName, note));
                    else
                        AppendEventLog(QString("[插件更新] %1 失败：%2").arg(selfName, err), 0xff);
                    // 整个流程结束才放开这个插件（放太早会被下一次更新插队）
                    QMetaObject::invokeMethod(qApp, [selfUuid]() { pluginReloadRelease(selfUuid); },
                                              Qt::QueuedConnection);
                }).detach();
            });
        }, Qt::QueuedConnection);

        result = doUpdate
                     ? R"({"ok":true,"msg":"已受理：5 秒后下载并更新，然后重载","delay":5})"
                     : R"({"ok":true,"msg":"已受理：5 秒后重载","delay":5})";
        break;
    }

    default:
        result = R"({"error":"Unknown apiId"})";
        break;
    }

    return result.c_str();
}

// 对外入口（get_plugin_info 交给插件的那个函数指针就是它）。
//   直接透传 impl 的指针：**框架持有、调用方只读、不释放**（契约见文件开头的说明）。
const char* myCallback(const char* uuid, int apiId, int appid, const char* _1, const char* _2,
                       const char* _3, const char* _4, const char* _5,
                       const char* _6, const char* _7, const char* _8) {
    const char* r = myCallbackImpl(uuid, apiId, appid, _1, _2, _3, _4, _5, _6, _7, _8);
    // Python SDK 的 *_async 把 req_id 塞在 _7 等回执。**凡是「同步就返回」的结果必须当场投递一次**，
    // 否则协程会一直等到 60 秒超时才拿到一个假的 timeout —— 而真正的错误（bot不在线 / client没找到 /
    // 发送类型错误 / pname 为空 …）全都在这条早退路径上，永远不会回调。
    // 真异步路径返回的是 "{}"（sendMessagesAsyncCore 末尾），回执稍后由发送完成回调投递 → 跳过，不重复。
    if (_7 != nullptr && _7[0] != '\0' && r != nullptr && std::strcmp(r, "{}") != 0)
        deliverPluginAsyncResult(toQString(_7), toQString(r));
    return r;
}






QString get_url(int type,const QString &openid,const QString &text = QString(),const QString &text2 = QString())
{
    QString url;
    if(type==0) url = "https://api.bot.qq.com/v2/groups/" + openid;
    else if(type==1) url = "https://api.bot.qq.com/channels/" + openid;
    else if(type==2) url = "https://api.bot.qq.com/v2/users/" + openid;
    else url = "https://api.bot.qq.com/dms/" + openid;
    if(!text.isEmpty()) url +="/" + text;
    if(!text2.isEmpty()) url +="/" + text2;
    return url;
}




static bool extractParamValue(QStringView params, const QString &key, QString &value) {
    int pos = 0;
    const int len = params.size();
    while (pos < len) {
        // 跳过空格
        while (pos < len && params[pos].isSpace()) ++pos;
        if (pos >= len) break;

        // 检查 key 是否匹配
        bool keyMatch = true;
        for (int i = 0; i < key.size(); ++i) {
            if (pos + i >= len || params[pos + i].toLower() != key[i].toLower()) {
                keyMatch = false;
                break;
            }
        }
        if (!keyMatch) {
            // 不匹配，跳至下一个逗号
            while (pos < len && params[pos] != ',') ++pos;
            if (pos < len && params[pos] == ',') ++pos;
            continue;
        }

        // key 匹配，跳到等号
        pos += key.size();
        while (pos < len && params[pos].isSpace()) ++pos;
        if (pos >= len || params[pos] != '=') {
            // 格式错误，跳过
            while (pos < len && params[pos] != ',') ++pos;
            if (pos < len && params[pos] == ',') ++pos;
            continue;
        }
        ++pos; // 跳过 '='

        // 跳过等号后的空格
        while (pos < len && params[pos].isSpace()) ++pos;
        if (pos >= len) break;

        // 提取 value，直到逗号或结尾
        int valueStart = pos;
        while (pos < len && params[pos] != ',') ++pos;
        int valueLen = pos - valueStart;
        // 去除 value 尾部的空格
        while (valueLen > 0 && params[valueStart + valueLen - 1].isSpace()) --valueLen;

        if (valueLen > 0) {
            value = params.mid(valueStart, valueLen).toString();
        } else {
            value.clear();
        }
        return true;
    }
    return false;
}

struct ImageInfo {
    QString urlOrPath;
    int x = 0;
    int y = 0;
};

static ImageInfo parseImageTagContent(QStringView tagContent) {
    ImageInfo info;
    // 去掉开头的 "image" 和可能的逗号、空格
    int start = 0;
    while (start < tagContent.size() && tagContent[start].isSpace()) ++start;
    if (start < tagContent.size() && tagContent[start].toLower() == 'i') {
        // 跳过 "image" 单词
        if (tagContent.size() >= start + 5 &&
            tagContent.mid(start, 5).compare(QLatin1String("image"), Qt::CaseInsensitive) == 0) {
            start += 5;
        }
    }
    // 跳过后面的空白和逗号
    while (start < tagContent.size() && (tagContent[start].isSpace() || tagContent[start] == ',')) ++start;
    if (start >= tagContent.size()) return info;

    QStringView params = tagContent.mid(start);
    // 提取 url 或 path
    if (!extractParamValue(params, QStringLiteral("url"), info.urlOrPath)) {
        extractParamValue(params, QStringLiteral("path"), info.urlOrPath);
    }
    QString xStr, yStr;
    if (extractParamValue(params, QStringLiteral("x"), xStr)) info.x = xStr.toInt();
    if (extractParamValue(params, QStringLiteral("y"), yStr)) info.y = yStr.toInt();

    return info;
}



void get_ref(QString &text,QString &message_reference)
{

    int refStart = text.indexOf(QLatin1String("[ref,"), 0, Qt::CaseInsensitive);
    if (refStart != -1) {
        int refEnd = text.indexOf(']', refStart);
        if (refEnd != -1) {
            QStringView tagContent = QStringView(text).mid(refStart + 5, refEnd - refStart - 5);
            int idxPos = tagContent.indexOf(QLatin1String("msg_idx="), 0, Qt::CaseInsensitive);
            if (idxPos != -1) {
                int valStart = idxPos + 8;
                int valEnd = tagContent.size();
                int commaPos = tagContent.indexOf(',', valStart);
                if (commaPos != -1) valEnd = commaPos;
                while (valEnd > valStart && tagContent[valEnd - 1].isSpace()) --valEnd;
                if (valEnd > valStart) {
                    message_reference = tagContent.mid(valStart, valEnd - valStart).toString();
                } else {
                    message_reference.clear();
                }
            } else {
                message_reference.clear();
            }
            text.remove(refStart, refEnd - refStart + 1);
            // 「引用」必须带正文，只剩引用平台直接报错。正文被这个标记吃空（AI 单发了 <seq:N>、
            // 插件只拼了 [ref,msg_idx=N]）时就不带引用了，让上层按「内容为空」正常处理。
            // ⚠ 别用 text.trimmed().isEmpty()：trimmed() 会给整条正文再拷一份（正文里常带
            //   1.3k 的 REFIDX msgid，等于每条消息多一次 3.5KB 分配），这里扫一遍零分配。
            bool blank = true;
            for (const QChar ch : qAsConst(text)) {
                if (!ch.isSpace()) { blank = false; break; }
            }
            if (blank) {
                message_reference.clear();
                text.clear();
            }
        }
    }

}
// 图片上传渠道链（定义在 core/cnbuploader.cpp，声明在 cnbuploader.h）。
// 渠道 3 = QQ 富媒体（uploadRichMediaPoolAsync + put 链接池），需要 ImgUploadCtx 才生效。

// 内嵌 base64 图片（data URI 或上游省略 data: 前缀的简写）：
//   · data:image/png;base64,iVBORw0...（标准写法）
//   · image/png;base64,xxx / image/jpeg;b64,xxx / base64,xxx / b64,xxx
//   · 前缀写法不规范的 xxx,b64...（逗号前的前缀含 b64，或逗号后紧跟 b64 且后面全是 base64 字符）
// **不落盘**：在内存里解码出字节/宽高/md5，上传时直接把字节交给渠道链（COS/富媒体/CDN 都吃 QByteArray）；
// 正文里保留原始 b64（上传失败时回退原文，不露临时路径）。
static bool isInlineBase64ImageUrl(const QString &url)
{
    const QString u = url.trimmed();
    if (u.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) return true;
    const int comma = u.indexOf(QLatin1Char(','));
    if (comma <= 0 || comma > 64) return false;
    const QString head = u.left(comma).toLower();
    const bool headB64 = head.contains(QLatin1String("base64"))
                      || head.contains(QLatin1String("b64"));
    const bool tailB64 = u.mid(comma + 1, 3).compare(QLatin1String("b64"), Qt::CaseInsensitive) == 0;
    if (!headB64 && !tailB64) return false;
    // 逗号后面必须像 base64 负载（至少 64 个 base64 字符），避免把带逗号的本地路径（如 xxx,b64.png）误判
    int cnt = 0;
    for (int i = comma + 1; i < u.size(); ++i) {
        const QChar c = u.at(i);
        if (c.isSpace()) continue;
        if (!((c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
              || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
              || (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
              || c == QLatin1Char('+') || c == QLatin1Char('/') || c == QLatin1Char('=')))
            return false;
        if (++cnt >= 64) return true;
    }
    return false;
}

// 按文件头猜图片扩展名（b64 前缀里没写 mime 时用）
static QString sniffImageExtByMagic(const QByteArray &b)
{
    if (b.startsWith("\x89PNG\r\n\x1a\n")) return QStringLiteral("png");
    if (b.startsWith("\xFF\xD8\xFF")) return QStringLiteral("jpg");
    if (b.startsWith("GIF87a") || b.startsWith("GIF89a")) return QStringLiteral("gif");
    if (b.size() >= 12 && b.startsWith("RIFF") && b.mid(8, 4) == "WEBP") return QStringLiteral("webp");
    if (b.startsWith("BM")) return QStringLiteral("bmp");
    return QStringLiteral("png");
}

// 内嵌 b64 图在内存里的解码结果（不落盘）
struct InlineB64Image {
    QByteArray data;
    QString ext;
    QString md5;
    int width = 0;
    int height = 0;
};

// 解码内嵌 base64 图片；不写任何文件。宽高用 QImageReader 读内存 QBuffer 头部。
// 解码失败返回 false（调用方保持原文不动）。
static bool decodeInlineBase64Image(const QString &url, InlineB64Image *out)
{
    if (!out) return false;
    out->data.clear(); out->ext.clear(); out->md5.clear();
    out->width = 0; out->height = 0;

    const QString u = url.trimmed();
    const int comma = u.indexOf(QLatin1Char(','));
    if (comma <= 0) return false;
    const QString head = u.left(comma).toLower();
    QString payload = u.mid(comma + 1);

    // 简化写法：base64,<payload> / xxx,b64,<payload> / xxx,b64<payload>
    if (payload.startsWith(QLatin1String("base64,"), Qt::CaseInsensitive))
        payload = payload.mid(7);
    else if (payload.startsWith(QLatin1String("b64,"), Qt::CaseInsensitive))
        payload = payload.mid(4);
    else if (!head.contains(QLatin1String("base64")) && !head.contains(QLatin1String("b64"))
             && payload.startsWith(QLatin1String("b64"), Qt::CaseInsensitive))
        payload = payload.mid(3);

    // 去掉换行/空白（有的模型会折行）
    QString clean;
    clean.reserve(payload.size());
    for (int i = 0; i < payload.size(); ++i) {
        const QChar c = payload.at(i);
        if (!c.isSpace()) clean.append(c);
    }
    QByteArray img = QByteArray::fromBase64(clean.toLatin1());
    if (img.isEmpty()) return false;

    // 扩展名：优先取 data:image/<subtype> / image/<subtype> 前缀，取不到按魔数猜
    QString ext;
    const int imgPos = head.indexOf(QLatin1String("image/"));
    if (imgPos >= 0) {
        ext = head.mid(imgPos + 6);
        ext = ext.section(QLatin1Char(';'), 0, 0).section(QLatin1Char(' '), 0, 0).trimmed();
    }
    if (ext == QLatin1String("jpeg")) ext = QStringLiteral("jpg");
    bool extOk = !ext.isEmpty() && ext.size() <= 5;
    for (int i = 0; extOk && i < ext.size(); ++i) {
        const ushort c = ext.at(i).unicode();
        extOk = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    }
    if (!extOk) ext = sniffImageExtByMagic(img);

    out->md5 = QString::fromLatin1(QCryptographicHash::hash(img, QCryptographicHash::Md5).toHex());
    out->ext = ext;
    out->data = img;

    // 宽高：从内存读图片头（读不到留 0，后面按「无尺寸」补 #1000px #0px）
    QBuffer buf(&img);
    if (buf.open(QIODevice::ReadOnly)) {
        QImageReader reader(&buf);
        if (reader.canRead()) {
            const QSize sz = reader.size();
            if (!sz.isEmpty()) { out->width = sz.width(); out->height = sz.height(); }
        }
        buf.close();
    }
    return true;
}

// 原样放行、**不做任何上传**的图片地址：
//   · http(s) 外链 —— 平台自己去取；
//   · qqbot-media://image/v1/<token> —— 「素材」页上传后拿到的引用链接，平台发送时自动转存，
//     本地上传反而会失败（它根本不是本地文件）。
// 统一走这里，免得每个分支各写一遍 startsWith。
static bool isPassThroughImageUrl(const QString &url)
{
    return url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
        || url.startsWith(QLatin1String("qqbot-media://"), Qt::CaseInsensitive);
}

// ---------- plugin: 图片缓存键（同步版/异步版共用） ----------
//   写法 ①  plugin:名字            → name=名字, localPath 空 → **只查缓存**（key = appid:plugin:名字）
//   写法 ②  plugin:名字|本地路径    → name=名字, localPath=本地路径 → **总是上传覆盖**缓存
// 名字两侧空白忽略；名字为空算「不是 plugin 键」（退回原来的本地路径逻辑，不报错）。
static bool parsePluginImageTag(const QString &raw, QString *name, QString *localPath)
{
    const QString u = raw.trimmed();
    if (!u.startsWith(QLatin1String("plugin:"), Qt::CaseInsensitive)) return false;
    const int bar = u.indexOf(QLatin1Char('|'));
    const QString n = (bar < 0 ? u.mid(7) : u.mid(7, bar - 7)).trimmed();
    if (n.isEmpty()) return false;
    if (name) *name = n;
    if (localPath) *localPath = (bar < 0 ? QString() : u.mid(bar + 1).trimmed());
    return true;
}

// 不可用的 plugin: 键 → JSON 数组（插件拿回去处理完再重发）：
//   ["plugin:商城图标","plugin:地图"]
static QString pluginKeysJson(const QStringList &keys)
{
    QJsonArray arr;
    for (const QString &k : keys) arr.append(k);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

// Markdown 图片 ![alt](url) 的匹配串。**不需要处理的地址直接在匹配阶段排掉**，
// 免得先抠出来占一个 allTags/replacements 槽位再 continue 掉：
//   · mdPass  = markdown 消息（type==1）用：http(s) 和 qqbot-media:// 都原样发出去，
//               平台自己去取 / 自己转存，框架这边一个字都不用改；
//   · mdMedia = 纯文本 / ark（type 0/2）用：图片要被抠出来当媒体发（info = url），
//               所以 http 仍要匹配，**只排 qqbot-media** —— 它不是能下载的地址，
//               塞进 info 只会上传失败，留着原文反而无害。
//   · 内嵌 base64 两种正则都要匹配：解析后先落盘成临时本地文件，再走正常上传链进图床。
static const QRegularExpression& mdImageRegexPassThrough()
{
    static const QRegularExpression re(R"(!\[([^\]]*)\]\(((?!\s*(?:https?:|qqbot-media:))[^)]*)\))");
    return re;
}

static const QRegularExpression& mdImageRegexMedia()
{
    static const QRegularExpression re(R"(!\[([^\]]*)\]\(((?!\s*qqbot-media:)[^)]*)\))");
    return re;
}

// 给「按 type 选正则」用：type==1 → markdown（http 也放行）
static const QRegularExpression& mdImageRegexFor(int type)
{
    return type == 1 ? mdImageRegexPassThrough() : mdImageRegexMedia();
}

// 给「放行」的图片补尺寸标记（与原来 needPadding 的规则完全一致）：
//   无尺寸       → 补 #1000px #0px（宽 1000、高自适应）
//   只有宽度     → 补 #0px
//   已有宽高     → 原样
// 平台对没写 #宽px #高px 的图会按原始尺寸渲染，AI 十次有八次忘写，所以这步不能省。
static QString padImageAltForMarkdown(const QString &alt)
{
    static const QRegularExpression sizeRe(R"(#(\d+)px)");
    QList<int> sizes;
    QRegularExpressionMatchIterator sit = sizeRe.globalMatch(alt);
    while (sit.hasNext()) sizes.append(sit.next().captured(1).toInt());

    if (sizes.size() >= 2) return alt;                       // 已经有宽高：一个字都不动
    if (sizes.size() == 1)                                   // 只有宽度：补高度 0（自适应）
        return alt.trimmed() + QLatin1String(" #0px");

    QString core = alt;                                      // 无尺寸：去掉残留标记后补 1000 宽
    core.remove(sizeRe);
    core = core.trimmed();
    return core.isEmpty() ? QStringLiteral("#1000px #0px")
                          : core + QLatin1String(" #1000px #0px");
}

// markdown 里 http(s) / qqbot-media 的图片**不参与上传**（原样发出去），
// 但尺寸标记还得补 —— 平台对没写 #宽px #高px 的图按原始尺寸渲染（AI 十次有八次忘写），
// qqbot-media 的素材图同样会撑爆。所以两类都补，规则一致：
//   无尺寸 → #1000px #0px；只有宽度 → 补 #0px；已有宽高 → 不动。
// 纯正则一趟 + 原地改写：不建 allTags、不算 md5、不读文件、不发请求。
// 放在真正扫描本地图片之前跑，避免两套下标互相打架。
static void normalizePassThroughImageSizes(QString &text)
{
    // 快筛：正则必须以 "![" 开头，没有它一个都匹配不上 ——
    //   原来这里是按 "](" 筛的（正文里 markdown **链接**也含 "]("），
    //   于是每条带按钮的纯文本回复都白跑一趟 globalMatch（正则里还有 (?:https?:|qqbot-media:)）。
    if (!text.contains(QLatin1String("!["))) return;          // 没有 markdown 图片

    static const QRegularExpression re(R"(!\[([^\]]*)\]\((\s*(?:https?:|qqbot-media:)[^)]*)\))",
                                       QRegularExpression::CaseInsensitiveOption);
    QList<QRegularExpressionMatch> hits;
    QRegularExpressionMatchIterator it = re.globalMatch(text);
    while (it.hasNext()) hits.append(it.next());

    // 从后往前改，前面的下标才不会失效
    for (int i = hits.size() - 1; i >= 0; --i) {
        const QRegularExpressionMatch &m = hits.at(i);
        const QString alt = m.captured(1);
        const QString newAlt = padImageAltForMarkdown(alt);
        if (newAlt == alt) continue;
        text.replace(m.capturedStart(), m.capturedLength(),
                     QStringLiteral("![%1](%2)").arg(newAlt, m.captured(2)));
    }
}

// 违禁词过滤：把正文里的 "64" 换成 "6_"。
// 只动纯文本：跳过所有成对 [...] 标签（[image,...] / [file,...] / [audio,...] / [video,...] / [flie,...] /
// [ref,...] / [get url...] / [post url...] 等）、markdown 链接整段 [text](url)、markdown 图片整段
// ![alt](url) 以及裸 URL，否则会破坏 base64 图（data:...;base64,）、#64px 尺寸、带 64 的地址/文件名。
static QString filterBannedWord64(const QString &input)
{
    if (!input.contains(QLatin1String("64"))) return input;
    const int n = input.size();

    auto findCloseBracket = [&](int from) -> int {   // from 指向 '[' 后一位，支持嵌套与转义
        int depth = 1;
        for (int j = from; j < n; ++j) {
            const QChar c = input.at(j);
            if (c == QLatin1Char('\\')) { ++j; continue; }
            if (c == QLatin1Char('[')) ++depth;
            else if (c == QLatin1Char(']') && --depth == 0) return j;
        }
        return -1;
    };
    auto findCloseParen = [&](int from) -> int {
        int depth = 0;
        for (int j = from; j < n; ++j) {
            const QChar c = input.at(j);
            if (c == QLatin1Char('\\')) { ++j; continue; }
            if (c == QLatin1Char('(')) ++depth;
            else if (c == QLatin1Char(')')) { if (depth == 0) return j; --depth; }
        }
        return -1;
    };
    // 裸 URL：返回结束后的位置；不是 URL 返回 -1
    auto urlEndAt = [&](int pos) -> int {
        if (pos > 0) {
            const QChar p = input.at(pos - 1);
            // 只把 ASCII 字母数字/下划线算「URL 紧贴在单词里」；中文后面直接跟链接要照常识别
            if (p.unicode() < 128 && (p.isLetterOrNumber() || p == QLatin1Char('_'))) return -1;
        }
        static const char *const kSchemes[] = { "https://", "http://", "data:", "qqbot-media:", "file://" };
        const QChar first = input.at(pos).toLower();
        if (first != QLatin1Char('h') && first != QLatin1Char('d')
            && first != QLatin1Char('q') && first != QLatin1Char('f'))
            return -1;
        int len = 0;
        for (const char *s : kSchemes) {
            const QLatin1String scheme(s);
            if (input.mid(pos, scheme.size()).compare(scheme, Qt::CaseInsensitive) == 0) {
                len = scheme.size();
                break;
            }
        }
        if (len == 0) return -1;
        int j = pos + len;
        while (j < n) {
            const QChar c = input.at(j);
            if (c.isSpace() || c == QLatin1Char(')') || c == QLatin1Char(']')
                || c == QLatin1Char('>') || c == QLatin1Char('<')
                || c == QLatin1Char('"') || c == QLatin1Char('\''))
                break;
            ++j;
        }
        return j;
    };

    QString out;
    out.reserve(input.size() + 8);
    int i = 0;
    while (i < n) {
        // markdown 图片 ![alt](url)：整段原样保留（含 b64 / 尺寸 / 地址）
        if (input.at(i) == QLatin1Char('!') && i + 1 < n && input.at(i + 1) == QLatin1Char('[')) {
            const int rb = findCloseBracket(i + 2);
            if (rb != -1 && rb + 1 < n && input.at(rb + 1) == QLatin1Char('(')) {
                const int rp = findCloseParen(rb + 2);
                if (rp != -1) {
                    out.append(input.mid(i, rp + 1 - i));
                    i = rp + 1;
                    continue;
                }
            }
        }
        if (input.at(i) == QLatin1Char('[')) {
            const int rb = findCloseBracket(i + 1);
            if (rb != -1) {
                if (rb + 1 < n && input.at(rb + 1) == QLatin1Char('(')) {
                    // markdown 链接 [text](url)：整段原样保留（方括号里的文字和 URL 都不过滤）
                    const int rp = findCloseParen(rb + 2);
                    if (rp != -1) {
                        out.append(input.mid(i, rp + 1 - i));
                        i = rp + 1;
                    } else {
                        out.append(input.mid(i, rb + 1 - i));
                        i = rb + 1;
                    }
                    continue;
                }
                // 其余成对 [...] 一律按结构标签处理（[image,...]/[file,...]/[appid,...]/[reply,...] 等），整段跳过
                out.append(input.mid(i, rb + 1 - i));
                i = rb + 1;
                continue;
            }
        }
        const int ue = urlEndAt(i);
        if (ue > i) {
            out.append(input.mid(i, ue - i));
            i = ue;
            continue;
        }
        if (input.at(i) == QLatin1Char('6') && i + 1 < n && input.at(i + 1) == QLatin1Char('4')) {
            out.append(QLatin1String("6_"));
            i += 2;
            continue;
        }
        out.append(input.at(i));
        ++i;
    }
    return out;
}

// 本地图片路径不存在时的默认图：运行目录下的「图片不存在.webp」（程序目录优先，其次工作目录）。
// 没找到返回空 —— 调用方保持原行为（跳过该标签）。
static QString missingImagePlaceholderPath()
{
    static const QStringList s_bases = {
        QCoreApplication::applicationDirPath(),
        QDir::currentPath()
    };
    for (const QString &base : s_bases) {
        if (base.isEmpty()) continue;
        const QString p = QDir(base).filePath(QStringLiteral("图片不存在.webp"));
        if (QFileInfo(p).isFile()) return p;
    }
    return QString();
}

QString QQBotClient::processImageTags(QString &text, int type, QString &info,
                                      int targetType, const QString &openid,
                                      QString &message_reference, QString *pluginErr)
{
    if (pluginErr) pluginErr->clear();
    get_ref(text, message_reference);
    // 违禁词过滤：64 → 6_（只替换正文，跳过图片/媒体标签与 URL）
    text = filterBannedWord64(text);
    // ---------- 纯文本快路（与 processImageTagsAsync 同一判据）----------
    //   正文里既没有旧标签 `[image`、也没有 markdown 图 `![` → 一个要上传/补尺寸的东西都没有，
    //   整条链只剩「markdown 链接转换」，和下面第 4 步的 allTags.isEmpty() 分支逐字节一致。
    //   以前这里照样要跑：normalizePassThroughImageSizes 的 globalMatch + mdImgRe.globalMatch
    //   两趟全局正则（60 个 `[词](词)` 时实测 800k 周期 ≈ 0.27ms），扫完才发现 allTags 是空的。
    if (!text.contains(QLatin1String("[image"), Qt::CaseInsensitive)
        && !text.contains(QLatin1String("!["))) {
        if (type == 0 || type == 2)
            text = convertMdLinksKeepHttp(text);
        else
            text = convertMarkdownLinksToXml(text);
        return text;
    }
    // md 消息里放行的图（http / qqbot-media）先补齐尺寸；纯文本 / ark 不涉及 markdown，跳过
    if (type == 1) normalizePassThroughImageSizes(text);
    const QRegularExpression &mdImgRe = mdImageRegexFor(type);
    static const QRegularExpression sizeRe(R"(#(\d+)px)");
    // ---------- 1. 定义统一的图片标签结构 ----------
    struct ImgTag {
        int start;          // 起始位置
        int length;         // 原始长度

        // 用于最终替换的宽高（优先使用用户指定，否则使用文件读取）
        int width;
        int height;

        // 扩展字段（仅对 Markdown 图片有效）
        bool isMdImg = false;          // 是否来自 ![]()
        bool needPadding = false;      // 是否需要补尺寸（用户未指定任何尺寸）
        QString alt;                   // 修正后的完整 alt（已补全或保持原样）
        QString coreText;              // 去除所有尺寸标记后的纯文本（用于 needPadding=true 时拼接）
        int userWidth = 0;             // 用户指定的宽度（若有）
        int userHeight = 0;            // 用户指定的高度（若有）
        bool hasUserSize = false;      // 用户是否指定了至少一个尺寸

        QString url;                   // 图片路径或 URL（b64 图保留原始 b64 串，不落盘）
        QByteArray memData;            // 非空 = 内嵌 b64 解码后的图片字节（内存上传，不落盘）
        QString memMd5;                // 内容 md5（缓存 key 用）
        QString memExt;                // 图片扩展名
    };
    QList<ImgTag> allTags;

    // ---------- 2. 解析旧标签 [image] ----------
    int searchFrom = 0;
    while (true) {
        int imgStart = text.indexOf(QLatin1String("[image"), searchFrom, Qt::CaseInsensitive);
        if (imgStart == -1) break;

        int imgEnd = imgStart + 1;
        int bracketDepth = 1;
        while (imgEnd < text.size() && bracketDepth > 0) {
            if (text[imgEnd] == '[') bracketDepth++;
            else if (text[imgEnd] == ']') bracketDepth--;
            ++imgEnd;
        }
        if (bracketDepth != 0) break;

        int tagLen = imgEnd - imgStart;
        int contentStart = imgStart + 6; // "[image"
        while (contentStart < imgEnd - 1 && (text[contentStart].isSpace() || text[contentStart] == ','))
            ++contentStart;
        int contentLen = tagLen - (contentStart - imgStart) - 1;
        if (contentLen < 0) contentLen = 0;
        QStringView tagContentView = QStringView(text).mid(contentStart, contentLen);

        ImageInfo imgInfo = parseImageTagContent(tagContentView);
        if (!imgInfo.urlOrPath.isEmpty()) {
            ImgTag tag;
            tag.start = imgStart;
            tag.length = tagLen;
            tag.url = imgInfo.urlOrPath;
            tag.width = imgInfo.x;
            tag.height = imgInfo.y;
            tag.isMdImg = false;            // 旧标签
            allTags.append(tag);
        }
        searchFrom = imgEnd;
    }

    // ---------- 3. 解析 Markdown 图片标签 ![]() ----------

    QRegularExpressionMatchIterator it = mdImgRe.globalMatch(text);
    while (it.hasNext()) {
        QRegularExpressionMatch match = it.next();
        QString alt = match.captured(1).trimmed();
        QString url = match.captured(2).trimmed();
        if (url.isEmpty()) continue;
        // 正则里已经排过了，这里再兜一层大小写变体（HTTP:// 之类）：
        //   type==1 → http(s) / qqbot-media 都放行；type 0/2 → 只有 qqbot-media 放行
        if (type == 1 ? isPassThroughImageUrl(url)
                      : url.startsWith(QLatin1String("qqbot-media:"), Qt::CaseInsensitive))
            continue;

        // 内嵌 base64 图片：只在内存解码（不落盘）；正文里 url 保留原始 b64，上传失败回退原文。
        // 解不出来就原样保留（跳过该标签）。
        InlineB64Image b64;
        if (isInlineBase64ImageUrl(url)) {
            if (!decodeInlineBase64Image(url, &b64)) continue;
        }

        // 提取所有尺寸标记 #数字px

        QRegularExpressionMatchIterator sizeIt = sizeRe.globalMatch(alt);
        QList<int> sizes;
        while (sizeIt.hasNext()) {
            QRegularExpressionMatch sizeMatch = sizeIt.next();
            sizes.append(sizeMatch.captured(1).toInt());
        }
        int count = sizes.size();

        // 提取核心文本（去除所有尺寸标记）
        QString coreText = alt;
        coreText.remove(sizeRe);

        // 确定 needPadding、修正后的 alt、用户尺寸
        bool needPadding = false;
        QString modifiedAlt = alt;
        int userWidth = 0, userHeight = 0;
        bool hasUserSize = false;

        if (count == 0) {
            needPadding = true;            // 无尺寸 → 需要补
            hasUserSize = false;
            // modifiedAlt 保持原样（无尺寸）
        } else if (count == 1) {
            // 只有宽度 → 立即补高度 #0px
            modifiedAlt = alt.trimmed() + " #0px";
            needPadding = false;
            userWidth = sizes[0];
            userHeight = 0;
            hasUserSize = true;
        } else { // count >= 2
            // 已有完整尺寸，不变
            needPadding = false;
            userWidth = sizes[0];
            userHeight = sizes[1];
            hasUserSize = true;
            // modifiedAlt 保持原样
        }

        ImgTag tag;
        tag.start = match.capturedStart();
        tag.length = match.capturedLength();
        tag.url = url;
        tag.memData = b64.data;
        tag.memMd5 = b64.md5;
        tag.memExt = b64.ext;
        tag.isMdImg = true;
        tag.alt = modifiedAlt;
        tag.coreText = coreText;
        tag.needPadding = needPadding;
        tag.userWidth = userWidth;
        tag.userHeight = userHeight;
        tag.hasUserSize = hasUserSize;
        // 当前宽高先设为用户指定值（后续可能被文件读取覆盖，但会恢复）
        tag.width = userWidth;
        tag.height = userHeight;
        // b64 图：宽高已在内存解析出来（不走文件读取），没指定尺寸时直接用它
        if (!b64.data.isEmpty() && !hasUserSize) {
            tag.width = b64.width;
            tag.height = b64.height;
        }

        allTags.append(tag);
    }

    // ---------- 4. 若没有任何图片标签，处理其他 Markdown 链接后返回 ----------
    if (allTags.isEmpty()) {
        if (type == 0 || type == 2)
            text = convertMdLinksKeepHttp(text);
        else
            text = convertMarkdownLinksToXml(text);
        return text;
    }

    // ---------- 5. 按起始位置从后往前排序 ----------
    std::sort(allTags.begin(), allTags.end(),
              [](const ImgTag &a, const ImgTag &b) { return a.start > b.start; });



    // ========== 定义 ReplaceInfo 结构体（放在循环外） ==========
    struct ReplaceInfo {
        int start;
        int length;
        QString newUrl;
        bool isMdImg;
        QString coreText;
        QString alt;
        int width;
        int height;
        bool needPadding;
        QString fileFp;          // 用于缓存写入
        QString originalUrl;      // 原始路径（上传失败时回退）
    };

    // ========== 如果 type == 1，使用并发上传 ==========
    if (type == 1) {
        // ---------- 替换信息结构体 ----------
        struct ReplaceInfo {
            int start;
            int length;
            QString newUrl;
            bool isMdImg;
            QString coreText;
            QString alt;
            int width;
            int height;
            bool needPadding;
            QString fileFp;
            QString originalUrl;
            QByteArray fileData; // 为了备用上传保存数据
            QString pluginCacheKey;  // 非空 = plugin: 键，上传成功后要覆盖的缓存 key（appid:plugin:名字）
        };

        QList<ReplaceInfo> replacements;
        std::vector<std::pair<int, std::future<ImgUploadResult>>> uploadFutures;

        // ---------- plugin: 键预检（同步版：整条都在调用线程上，一个请求都还没发） ----------
        // 只有「plugin:名字（不带路径）」需要预检：查不到 / 已过期 → 收集起来，本条一个字都不发，
        // 把不可用的 key 组 JSON 数组通过 pluginErr 交回调用方；带路径的写法永远上传覆盖，不预检。
        if (pluginErr) {
            QStringList missing;
            for (const ImgTag &tag : std::as_const(allTags)) {
                if (isPassThroughImageUrl(tag.url)) continue;
                QString name, localPath;
                if (!parsePluginImageTag(tag.url, &name, &localPath)) continue;
                if (!localPath.isEmpty()) continue;                  // 有路径 → 上传覆盖
                const QString key = QStringLiteral("plugin:") + name;
                if (missing.contains(key)) continue;                 // 同一个 key 只报一次
                if (!cachedUrlIfFresh(m_info->appid + ":plugin:" + name).isEmpty()) continue;
                missing.append(key);
            }
            if (!missing.isEmpty()) {
                *pluginErr = pluginKeysJson(missing);
                return text;                                        // 调用方拿到 pluginErr 后直接返回，不发消息
            }
        }

        // 没给 pluginErr（调用方不关心 plugin 键）→ 连写法①都不认，一律按原来的本地路径逻辑走
        const bool allowPlugin = (pluginErr != nullptr);

        // ---------- 遍历所有标签 ----------
        for (int idx = 0; idx < allTags.size(); ++idx) {
            ImgTag &tag = allTags[idx];
            QString newUrl = tag.url;
            // http(s) / qqbot-media:// 都算「外部地址」：不读文件、不上传，原样发出去
            const bool isPassThrough = isPassThroughImageUrl(newUrl);

            // plugin: 键（同步版没有线程切换问题，一律认）
            QString pluginCacheKey;   // 非空 = 要读/要写的缓存 key（appid:plugin:名字）
            QString pluginLocalPath;  // 写法②才有
            if (allowPlugin && !isPassThrough) {
                QString name;
                if (parsePluginImageTag(newUrl, &name, &pluginLocalPath))
                    pluginCacheKey = m_info->appid + ":plugin:" + name;
            }

            // 写法①：只有键 → 纯查缓存（预检已确认命中），不上传、不读文件
            if (!pluginCacheKey.isEmpty() && pluginLocalPath.isEmpty()) {
                if (tag.isMdImg && tag.hasUserSize) {
                    tag.width = tag.userWidth;
                    tag.height = tag.userHeight;
                }
                replacements.append({
                    tag.start,
                    tag.length,
                    cachedUrlIfFresh(pluginCacheKey),
                    tag.isMdImg,
                    tag.coreText,
                    tag.alt,
                    tag.width,
                    tag.height,
                    tag.needPadding,
                    QString(),
                    tag.url,
                    QByteArray(),
                    QString()
                });
                continue;
            }

            // 写法②：带路径 → 用这个本地路径上传，成功后覆盖 plugin 缓存
            if (!pluginCacheKey.isEmpty())
                newUrl = pluginLocalPath;

            if (!isPassThrough && !newUrl.isEmpty()) {
                QString fileFp;
                const bool isMem = !tag.memData.isEmpty();   // 内嵌 b64 内存图：不读盘、不 stat
                if (isMem) {
                    // 内容 md5 当缓存 key（同一张 b64 图重复发直接命中缓存，不重复上传）；
                    // 用 b64| 前缀与真实文件指纹（含 |size|mtime）区分开
                    fileFp = QStringLiteral("b64|") + tag.memMd5;
                } else if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height)) {
                    // 本地文件不存在（或不是文件）→ 用运行目录下的默认图「图片不存在.webp」顶上，
                    // 否则下面的 calculateFileMD5AndSize 会失败、这个标签就原样残留在正文里
                    // ⚠ 别再「先 QFileInfo(newUrl).isFile() 再调指纹函数」——那是每条消息每张图
                    //   **两次 stat**。本机实测一次 stat ≈ 85μs（过滤器驱动，连 kernel32.dll 都要 96μs），
                    //   一张图 170μs、两张图 340μs，全部压在「图片耗时」这一列上。
                    //   这里合并成一次：指纹函数自己就 stat，失败（不存在/空/目录）才换默认图重试。
                    const QString placeholder = missingImagePlaceholderPath();
                    if (placeholder.isEmpty())
                        continue;                       // 连默认图都没有 → 保持原行为
                    newUrl = placeholder;
                    tag.url = placeholder;              // 回退路径也指向默认图
                    if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height))
                        continue;
                }

                if (tag.isMdImg && tag.hasUserSize) {
                    tag.width = tag.userWidth;
                    tag.height = tag.userHeight;
                }

                // 缓存检查（纯读一次；过期就当未命中，不删 —— 见 cachedValueIfFresh）
                // ⚠ plugin: 键带路径时（写法②）跳过 imageB_ 缓存：每次都上传一遍覆盖缓存。
                // ⚠ key 只带路径，指纹在值里校验（见 splitFileFp / cachedValueIfFreshVer）：
                //   覆盖式改写同一个文件不会再多造 key，版本对不上照样重传。
                QString ck, cver;
                splitFileFp(fileFp, ck, cver);
                QString cacheKey = m_info->appid + ":imageB_" + ck;
                bool cacheValid = false;
                QString cachedUrl;
                if (pluginCacheKey.isEmpty() && cache_db && !ck.isEmpty()) {
                    QString cached = cachedValueIfFreshVer(cacheKey, cver);
                    if (!cached.isEmpty()) {
                        int sepIdx = cached.lastIndexOf("||||");
                        if (sepIdx != -1) {
                            qint64 expireTime = cached.left(sepIdx).toLongLong();
                            cachedUrl = cached.mid(sepIdx + 4);
                            if (QDateTime::currentSecsSinceEpoch() < expireTime)
                                cacheValid = true;
                        }
                    }
                }

                // 读取文件数据（用于备用上传）
                QByteArray fileData;
                if (!cacheValid) {
                    if (isMem) {
                        fileData = tag.memData;     // b64 内存图：直接用解码字节，不落盘
                    } else {
                        QFile file(newUrl);
                        if (file.open(QIODevice::ReadOnly)) {
                            fileData = file.readAll();
                            file.close();
                        }
                    }
                }

                int replaceIdx = replacements.size();
                replacements.append({
                    tag.start,
                    tag.length,
                    cacheValid ? cachedUrl : QString(),
                    tag.isMdImg,
                    tag.coreText,
                    tag.alt,
                    tag.width,
                    tag.height,
                    tag.needPadding,
                    fileFp,
                    newUrl,   // b64 图上传失败时回退成原始 b64 正文，不露临时路径
                    fileData, // 保存数据
                    pluginCacheKey
                });

                if (!cacheValid) {
                    // 渠道链：COS → 本地 → 远程(127.0.0.1) → 富媒体(3 号，走 put 链接池) → CDN，
                    // 这里只负责把上下文递进去 + 记账。
                    ImgUploadCtx up;
                    up.cli = this;
                    up.appid = m_info->appid_int;
                    up.targetType = targetType;
                    up.openid = openid;
                    up.blocking = true;   // 本函数最后要 future.get() 等结果 → 渠道 3 走阻塞版
                    up.data = fileData;   // 上面已经读过了，别再读一遍盘
                    std::future<ImgUploadResult> future = uploadimg(newUrl, up);
                    uploadFutures.emplace_back(replaceIdx, std::move(future));
                }
            } else {
                // HTTP 链接或空路径
                replacements.append({
                    tag.start,
                    tag.length,
                    newUrl,
                    tag.isMdImg,
                    tag.coreText,
                    tag.alt,
                    tag.width,
                    tag.height,
                    tag.needPadding,
                    QString(),
                    newUrl,
                    QByteArray(),
                    QString()
                });
            }
        }

        // ---------- 等待所有上传任务完成并获取结果 ----------
        for (auto &pair : uploadFutures) {
            int replaceIdx = pair.first;
            std::future<ImgUploadResult> &future = pair.second;
            ImgUploadResult res;
            try {
                res = future.get();
            } catch (const std::exception &e) {
                //qWarning() << "uploadimg exception:" << e.what();
            }
            const QString &uploadedUrl = res.url;

            // 富媒体渠道（3 号）在别的线程 park 的 put 链接 → 转存到**本线程**，
            // 等这条消息发送完成，send_* 里的 CosPutPendingGuard 会统一回池，链接才能复用。
            for (const CosPutPoolEntry &e : std::as_const(res.parked))
                parkCosPutEntry(e);

            // 更新 replacements 中的 newUrl
            if (!uploadedUrl.isEmpty()) {
                replacements[replaceIdx].newUrl = uploadedUrl;
                if (cache_db) {
                    qint64 expire = QDateTime::currentSecsSinceEpoch() + 1430 * 60;
                    // plugin: 键优先写（上传成功后覆盖旧链接）
                    const QString pluginKey = replacements[replaceIdx].pluginCacheKey;
                    if (!pluginKey.isEmpty())
                        putValueCacheVer(pluginKey, uploadedUrl, expire, QString(), QString());
                    QString fileFp = replacements[replaceIdx].fileFp;
                    QString ck2, cver2;
                    splitFileFp(fileFp, ck2, cver2);
                    putValueCacheVer(m_info->appid + ":imageB_" + ck2, uploadedUrl, expire, cver2, ck2);
                }
            } else {
                // 上传失败，保留原路径
                replacements[replaceIdx].newUrl = replacements[replaceIdx].originalUrl;
            }
        }

        // ---------- 统一替换 text ----------
        std::sort(replacements.begin(), replacements.end(),
                  [](const ReplaceInfo &a, const ReplaceInfo &b) {
                      return a.start > b.start;
                  });

        for (const ReplaceInfo &ri : std::as_const(replacements)) {
            if (ri.newUrl.isEmpty()) {
                text.replace(ri.start, ri.length, QString());
                continue;
            }
            QString markdownImg;
            if (ri.isMdImg) {
                if (ri.needPadding) {
                    int w = (ri.width > 0) ? ri.width : 0;
                    int h = (ri.height > 0) ? ri.height : 0;
                    if (w > 0 || h > 0)
                        markdownImg = QString("![%1 #%2px #%3px](%4)").arg(ri.coreText).arg(w).arg(h).arg(ri.newUrl);
                    else
                        markdownImg = QString("![%1 #1000px #0px](%2)").arg(ri.coreText, ri.newUrl);
                } else {
                    markdownImg = QString("![%1](%2)").arg(ri.alt, ri.newUrl);
                }
            } else {
                int w = (ri.width > 0) ? ri.width : 1000;
                int h = ri.height;
                if (h > 0)
                    markdownImg = QString("![#%1px #%2px](%3)").arg(w).arg(h).arg(ri.newUrl);
                else
                    markdownImg = QString("![#1000px #0px](%2)").arg(ri.newUrl);
            }
            text.replace(ri.start, ri.length, markdownImg);
        }
    }

    else{

        bool firstProcessed = false;  // 用于 type==0 只处理第一个标签
        bool neiwang=false;//测试内网是否可用
        // 没给 pluginErr（调用方不关心 plugin 键）→ 连写法①都不认，一律按原来的本地路径逻辑走
        const bool allowPlugin = (pluginErr != nullptr);
        for (int idx = 0; idx < allTags.size(); ++idx) {
        ImgTag &tag = allTags[idx];
        QString newUrl = tag.url;
        // http(s) / qqbot-media:// 都算「外部地址」：不读文件、不上传，原样发出去
        const bool isPassThrough = isPassThroughImageUrl(newUrl);

        // ---------- plugin: 键（type 0 也认：缓存里存的是**裸 file_info**） ----------
        //   写法① plugin:名字          → 纯读缓存（file_info 跟着上传它的账号走，key 里带 appid）
        //   写法② plugin:名字|本地路径   → 用这个本地路径上传，成功后覆盖缓存
        // 同一张图/同一首歌/同一个文件只要还在有效期内，直接复用上次上传好的 file_info，
        // 不用再走一遍 upload_prepare + 分片上传。
        QString pluginKey;      // 非空 = 要读/要写的缓存 key（appid:plugin:名字）
        QString pluginName;     // 插件给的名字（未命中时要原样报回给它）
        QString pluginLocal;    // 写法②才有
        if (allowPlugin && !isPassThrough) {
            if (parsePluginImageTag(newUrl, &pluginName, &pluginLocal))
                pluginKey = m_info->appid + QStringLiteral(":plugin:") + pluginName;
        }

        // type==0（只处理第一条）写法①：命中直接拿 file_info；未命中整条不发、交回 JSON
        if (type == 0 && !pluginKey.isEmpty() && pluginLocal.isEmpty()) {
            if (!firstProcessed) {
                firstProcessed = true;
                const QStringList infos = cachedMediaInfosIfFresh(pluginKey);
                if (infos.isEmpty()) {
                    // 预检之后、到这里之前刚好过期（或换库）→ 兜底走「失败」这条路，绝不上传
                    if (pluginErr && pluginErr->isEmpty())
                        *pluginErr = pluginKeysJson(QStringList{ QStringLiteral("plugin:") + pluginName });
                    return text;
                }
                info = infos.first();
            }
            text.replace(tag.start, tag.length, QString());
            continue;                           // 不读文件、不上传
        }

        // ---------- 仅对本地非 HTTP 路径执行上传 ----------
        if (!isPassThrough && !newUrl.isEmpty()) {
            QString fileFp;
            // 写法②：换成插件给的本地路径（后面照常走「读文件 → 上传」）
            if (!pluginKey.isEmpty() && !pluginLocal.isEmpty())
                newUrl = pluginLocal;
            const bool isMem = !tag.memData.isEmpty();   // 内嵌 b64 内存图：不读盘、不 stat
            // 本地文件不存在（或不是文件）→ 用运行目录下的默认图「图片不存在.webp」顶上，
            // 否则下面的 calculateFileMD5AndSize 会失败、这个标签就原样残留在正文里
            // 一次 stat 搞定：指纹函数自己 stat，失败（不存在/空/目录）才换默认图重试
            // （以前是先 isFile() 再调它 = 每张图两次 stat，本机一次 85μs）
            if (isMem) {
                fileFp = QStringLiteral("b64|") + tag.memMd5;
            } else if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height)) {
                const QString placeholder = missingImagePlaceholderPath();
                if (placeholder.isEmpty())
                    continue;                           // 连默认图都没有 → 保持原行为
                newUrl = placeholder;
                tag.url = placeholder;                  // 回退路径也指向默认图
                // 计算 MD5 并获取文件实际宽高（会写入 tag.width / tag.height）
                if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height))
                    continue;
            }

            // 如果是 Markdown 图片且用户指定了尺寸，则恢复为用户指定的值
            if (tag.isMdImg && tag.hasUserSize) {
                tag.width = tag.userWidth;
                tag.height = tag.userHeight;
            }

            // 根据 type 进行上传和缓存
            if (type == 0) {
                // ========== 类型 0：富媒体上传，只处理第一个标签 ==========
                if (!firstProcessed) {
                    firstProcessed = true;

                    // 写法②（带路径）= 插件明确要求「用这张新图覆盖」→ 跳过缓存，一定重传
                    const bool forceUpload = (!pluginKey.isEmpty() && !pluginLocal.isEmpty());
                    // 缓存 key：plugin 键优先（插件自己命名）；否则走 imageA_ + **纯路径**
                    // （指纹在值里校验，见 splitFileFp —— 覆盖式改写不再堆 key）
                    QString ckA, cverA;
                    splitFileFp(fileFp, ckA, cverA);
                    const bool usePluginKey = !pluginKey.isEmpty();
                    const QString cacheKey = usePluginKey
                                                 ? pluginKey
                                                 : m_info->appid + ":imageA_" + ckA;
                    bool cacheValid = false;
                    QString cachedUrl;

                    // 缓存检查（纯读一次；过期就当未命中，不删 —— 见 cachedValueIfFresh）
                    // ⚠ type==0 的缓存值是**裸 file_info**（不是 URL），所以走 media 那套解析，
                    //   不能用 cachedUrlIfFresh（那个只认 http/qqbot-media 开头的值）。
                    if (!forceUpload && cache_db && !cacheKey.isEmpty()) {
                        const QStringList infos = usePluginKey
                                                      ? cachedMediaInfosIfFresh(cacheKey)
                                                      : cachedMediaInfosIfFreshVer(cacheKey, cverA);
                        if (!infos.isEmpty()) {
                            cachedUrl = infos.first();
                            cacheValid = true;
                        }
                    }

                    if (cacheValid) {
                        newUrl = cachedUrl;
                    } else {
                        bool ok = false;

                        // type==0 用 file_info 发送 → 不复用 COS 链接池
                        // （usePool=false → 直接走原始分片上传，不受池子那套占位/复写逻辑影响）
                        qint64 imgExpire = 0; QString imgMd5;
                        QString fileInfo;
                        if (isMem) {
                            // 内嵌 b64：内存字节直接上传（不落盘）
                            QString outurlMem;
                            fileInfo = uploadRichMediaPool(targetType, openid, 1, tag.memData,
                                                           QStringLiteral("image.") + tag.memExt,
                                                           imgExpire, imgMd5, ok, outurlMem, /*usePool=*/false);
                        } else {
                            fileInfo = uploadRichMediaPoolA(targetType, openid, 1, newUrl, imgExpire, imgMd5, ok, /*usePool=*/false);
                        }

                        // 返回的就是裸 file_info，直接拿去发/缓存（以前要先从 "[image,path=…]" 里抠出来）
                        if (ok && !fileInfo.isEmpty()) {
                            newUrl = fileInfo;
                            if (cache_db) {
                                qint64 expire = QDateTime::currentSecsSinceEpoch() + 1440 * 60;
                                // plugin: 键优先写（同一张图下次只给名字就能直接复用）
                                if (!pluginKey.isEmpty())
                                    putValueCacheVer(pluginKey, newUrl, expire, QString(), QString());
                                putValueCacheVer(m_info->appid + ":imageA_" + ckA, newUrl, expire, cverA, ckA);
                            }
                        } else {
                            newUrl = tag.url;
                        }
                    }
                    info = newUrl;
                }
                // 类型 0：所有图片标签均删除
                text.replace(tag.start, tag.length, QString());
            }
            else if (type == 2) {
                info = newUrl;
                text.replace(tag.start, tag.length, QString());
            }    
        }
        else {
            // ---------- HTTP 链接（或空路径）不上传，仅替换 ----------
            if (type == 0 || type == 2) {
                info = newUrl;
                text.replace(tag.start, tag.length, QString());
            } else if (type == 1) {
                // HTTP 链接，保留原有内容，但也要遵循 Markdown 图片的 alt 规则
                QString markdownImg;
                if (tag.isMdImg) {
                    if (tag.needPadding) {
                        // 无法获取尺寸，只保留核心文本（不加尺寸）
                        markdownImg = QStringLiteral("![%1](%2)").arg(tag.coreText,newUrl);
                    } else {
                        markdownImg = QStringLiteral("![%1](%2)").arg(tag.alt,newUrl);
                    }
                } else {
                    // 旧 [image] 标签，保持原逻辑（默认宽度 1000）
                    int w = (tag.width > 0) ? tag.width : 1000;
                    int h = tag.height;
                    if (h > 0)
                        markdownImg = QStringLiteral("![#%1px #%2px](%3)").arg(w).arg(h).arg(newUrl);
                    else
                        markdownImg = QStringLiteral("![#%1px #0px](%2)").arg(w).arg(newUrl);
                }
                text.replace(tag.start, tag.length, markdownImg);
            }
        }
    }
    }
    // ---------- 6. 处理其他 Markdown 链接 ----------

    if (type == 0 || type == 2) 
        text = convertMdLinksKeepHttp(text);
    else
        text = convertMarkdownLinksToXml(text);

    return text;

}
static QMutex g_cosPutPoolMutex;
static QList<CosPutPoolEntry> g_cosPutPool;

static const qint64 COS_POOL_TTL_MS   = 58 * 60 * 1000;  // 55 分钟超时删除

static const int    COS_POOL_MAX      = 10000;


// 生成一张随机像素的小 PNG：合法图片（能过 file_type=1 的内容类型检查），
// 像素随机 → 每次内容不同，避免缓存命中。池子新建链接的占位用。
QByteArray makePlaceholderPng()
{
    QImage img(8, 8, QImage::Format_RGB32);
    quint64 seed = QDateTime::currentMSecsSinceEpoch();
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            img.setPixel(x, y, qRgb((seed >> 33) & 0xFF, (seed >> 41) & 0xFF, (seed >> 49) & 0xFF));
        }
    }
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return buf.data();
}

// 从池子取一条可用链接。O(1) 无遍历：回池 append 即保序，队头永远最早入池——
// 只看队头：过期就弹出（55 分钟超时惰性清理），没过期直接取走。
// 取到返回 true 并移出池子。
bool takeCosPutEntry(CosPutPoolEntry &out)
{
    QMutexLocker locker(&g_cosPutPoolMutex);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    while (!g_cosPutPool.isEmpty() && nowMs >= g_cosPutPool.first().expireAt)
        g_cosPutPool.removeFirst();    // 队头过期 → 丢弃（55 分钟超时，惰性清理）
    if (g_cosPutPool.isEmpty()) return false;
    out = g_cosPutPool.takeFirst();
    return true;
}

// 取走的链接先暂存在这里（put 已完成，等这条消息发送完成）
// thread_local：一条消息的「上传图片 → 发送消息」在同一线程内完成，天然按消息隔离
static thread_local QList<CosPutPoolEntry> t_cosPutPending;

// put 成功后暂存（不入池），等消息发送完再回池
void parkCosPutEntry(const CosPutPoolEntry &entry)
{
    t_cosPutPending.append(entry);
}


// 把一组链接回池：立即可复用（无 CD）。跨线程安全（池有锁）。
void flushCosPutList(QList<CosPutPoolEntry> list)
{
    if (list.isEmpty()) return;
    QMutexLocker locker(&g_cosPutPoolMutex);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    for (const CosPutPoolEntry &e : list) {
        if (nowMs >= e.expireAt) continue;              // 已过期直接丢弃
        if (g_cosPutPool.size() >= COS_POOL_MAX) break;
        g_cosPutPool.append(e);
    }
}

// 清空池：复用链接 put 被 COS 403（如 InvalidAccessKeyId：预签名用的临时 AK 已失效）时，
// 池里其它同批/更老的链接往往也已失效，整批丢弃，别让后续每张图都先失败一次再兜底。
void clearCosPutPool()
{
    QMutexLocker locker(&g_cosPutPoolMutex);
    g_cosPutPool.clear();
}

// 从 presigned_url 的 query 里解析 COS 签名的到期时刻（毫秒）：
//   q-key-time / q-sign-time = "<start>;<end>"（unix 秒，十/十六进制都兼容）—— COS 预签名格式。
// 解析不到返回 0（按 COS_POOL_TTL_MS 兜底）。
// ⚠ 实测复用池链接 put 被 COS 403 InvalidAccessKeyId（临时 AK 已过期/不存在）→ 预签名自身
//   声明的有效期可能比 58 分钟短，必须按它提前丢弃，不能只靠 58 分钟 TTL。
static qint64 cosPresignedExpireMs(const QString &url)
{
    const int q = url.indexOf(QLatin1Char('?'));
    if (q < 0) return 0;
    const QStringList pairs = url.mid(q + 1).split(QLatin1Char('&'));
    for (const QString &kv : pairs) {
        const int eq = kv.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        const QString k = kv.left(eq);
        if (k != QLatin1String("q-key-time") && k != QLatin1String("q-sign-time")) continue;
        const QString v = QUrl::fromPercentEncoding(kv.mid(eq + 1).toUtf8());
        const int semi = v.indexOf(QLatin1Char(';'));
        if (semi < 0) continue;
        const QString endStr = v.mid(semi + 1).trimmed();
        bool okDec = false, okHex = false;
        const qint64 dec = endStr.toLongLong(&okDec, 10);
        const qint64 hex = endStr.toLongLong(&okHex, 16);
        // 兼容十进制 / 十六进制两种写法：只认落在 2020~2100 年之间的 unix 秒
        auto plausible = [](qint64 s) { return s >= 1577836800LL && s < 4102444800LL; };
        if (okDec && plausible(dec)) return dec * 1000;
        if (okHex && plausible(hex)) return hex * 1000;
    }
    return 0;
}

// 池条目的失效时刻：min(当前 + COS_POOL_TTL_MS, 预签名签名到期 - 60 秒余量)
static qint64 cosPoolExpireAt(const QString &presignedUrl, qint64 nowMs)
{
    qint64 exp = nowMs + COS_POOL_TTL_MS;
    const qint64 sigEnd = cosPresignedExpireMs(presignedUrl);
    if (sigEnd > 0) {
        const qint64 safeEnd = sigEnd - 60 * 1000;   // 留 60s（本机时钟偏差 + put 重试耗时）
        if (safeEnd < exp) exp = safeEnd;
    }
    return exp;
}

// 取走当前线程暂存的全部条目（转移所有权），交给异步发送回调持有
QList<CosPutPoolEntry> takeCosPutPending()
{
    QList<CosPutPoolEntry> out;
    out.swap(t_cosPutPending);
    return out;
}




// 消息发送完成后统一回池（老语义：本线程 pending 全刷。现在只有手工清理会用到，
// 发送路径统一走下面的 CosPutPendingGuard —— 它只回池自己那一段）
void flushCosPutPending()
{
    flushCosPutList(takeCosPutPending());
}

// RAII：发送函数退出时（无论发送成败）把**本次 park 的**链接回池。
// ⚠ 只回池 baseline 之后新增的那一段：
//   同一线程上若发生嵌套发送（外层消息还在等发送完成、内层又发一条），把整份 pending
//   都刷回池 = 外层正在引用的链接被别的线程取走 put 覆盖 = **串图**。
//   而「取走即独占」是池的硬保证（takeCosPutEntry 加锁 + takeFirst 移出），
//   所以这里唯一的漏洞就是"回池范围过大"，用基线卡住即可。
struct CosPutPendingGuard {
    const int baseline;
    CosPutPendingGuard() : baseline(t_cosPutPending.size()) {}
    ~CosPutPendingGuard()
    {
        if (t_cosPutPending.size() <= baseline) return;   // 本次没 park 任何链接
        QList<CosPutPoolEntry> mine = t_cosPutPending.mid(baseline);
        while (t_cosPutPending.size() > baseline)          // Qt5 的 QList 没有 resize()，尾部逐个删（O(1)）
            t_cosPutPending.removeLast();
        flushCosPutList(mine);
    }
};

// 分配一个「保证不重复」的时间戳（毫秒）。
//   · 平时就是当前毫秒；
//   · 同一毫秒内的并发调用（高吞吐下很常见）→ 顺延 +1ms；
//   · 系统时间被往回调 → 也只会继续往前走。
// ★ 为什么必须严格不重复：一个 t 对应腾讯 CDN 里的一条缓存，两条不同的图拿到同一个 t
//   = 共用同一条链接 = 后发的那条命中前一张图的缓存 = **串图**。
static qint64 nextRichStamp()
{
    static QAtomicInteger<qint64> last(0);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (;;) {
        const qint64 prev = last.loadAcquire();
        const qint64 want = (now > prev) ? now : prev + 1;
        if (last.testAndSetRelease(prev, want)) return want;
    }
}

// raw_url 加时间戳：重复链接有缓存，加时间戳才会实时读取 cos 文件。
// ⚠ 这里生成的 t 会被 splitRichMediaValue 拆出来**单独存成整数字段**（MemEntry::richT），
//   读缓存时原样拼回。它不是一个可以随时重算的随机数：
//     · 每次「复用 put」都要一个**全新**的 t —— 旧的已被腾讯缓存，新 t 才会回源拿到刚 put 的图；
//     · 而缓存里存的那条消息必须用**当初那个** t —— 只有它对应腾讯 CDN 里那张原图。
//   （详见文件头「为什么 t 必须原样存回来」。）
QString bustRawUrlCache(const QString &rawUrl)
{
    if (rawUrl.isEmpty()) return rawUrl;
    QString sep = rawUrl.contains('?') ? "&" : "?";
    return rawUrl + sep + "t=" + QString::number(nextRichStamp());
}




// processImageTags 纯回调版（堵塞版不动；send_messagesAsync / send_messagesAsync2 接线用）：
// 热路径（type==1 md 图片）全程零线程等待：
//   阶段1（调用线程同步执行，微秒级）：解析标签 + md5 + 缓存命中判断 + 读文件；
//     无本地待上传（纯 http / 全缓存命中）→ 直接完成，零线程零阻塞
//   阶段2：每个待上传项走 uploadimgCb（uploadimg 的纯回调版，内部回调链，不占线程），
//     原子计数聚合并发回调（回调在 NetManager 线程池线程触发）
//   阶段3：最后一个回调所在线程统一替换文本 + convert 链接 → onDone
// 备用上传也全回调：整条渠道链（0 COS → 1 本地 → 2 远程 → 3 富媒体 → 4 CDN）都由 uploadimgCb
//   负责，其中 3 号就是 uploadRichMediaPoolAsync（prepare→put→finish→files 全异步，零线程）；
//   它在回调线程 park 的池条目由链自己 takeCosPutPending 收进出参，这里再收进共享状态，
//   完成时统一 re-park 到 onDone 线程 —— 「发送后回池」闭环不依赖特定线程
// 仅 type!=1（非 md 图片，低频）保留单线程包装（processImageTags 阻塞本体）
// 全部中间状态挂 shared_ptr，this 销毁安全（每个 touchpoint 用 appid 重查 m_botClients）。
//
// ★ plugin: 缓存键（2026-11-03）——只在本函数的**同步阶段**做（type==1、调用线程、还没派发任何线程）：
//   写法 ①  plugin:名字              → 只查缓存，命中就把 URL 填进去，零上传零线程
//   写法 ②  plugin:名字|本地路径      → **总是**上传这个本地文件，成功后覆盖缓存
//   缓存 key = "<appid>:plugin:<名字>"（与 imageB_ 一样带机器人前缀，多账号互不覆盖），
//   值仍是统一的 "<过期秒>||||<url>"。
//   ⚠ 只要有一个「写法①的键查不到 / 已过期」→ **整条消息一个字都不发**，把不可用的 key
//     组个 JSON 数组（["plugin:a","plugin:b"]）从 onDone 的 errJson 交回调用方，
//     由插件自己处理完再重发。这个「停下并交返回值」的动作必须在阶段0（还没发任何请求）
//     完成，所以整件事只允许发生在原地同步那一路 —— 调用方传 allowPluginKey=false
//     （媒体已经先派发出去了的那种正文）就整段不认 plugin: 键，走原来的本地路径逻辑。
void QQBotClient::processImageTagsAsync(const QString &textIn, int type, int targetType,
                                        const QString &openid,
                                        std::function<void(const QString &, const QString &,
                                                           const QString &, const QString &)> onDone,
                                        bool allowPluginKey)
{
    if (!onDone) return;
    const int appid = m_info->appid_int;

    // ---------- 纯文本快路（所有 type 通吃）----------
    //   正文里既没有旧标签 `[image`、也没有 markdown 图 `![` → 一个要上传的东西都没有，
    //   整条链只剩「摘掉 [ref,msg_idx=…] + markdown 链接转换」，全是纯 CPU 的几微秒。
    //   以前这条路照样要：make_shared<AsyncState>（内含 QMutex/QList/QString 一次堆分配）
    //   + 两趟全局正则扫 + convertMarkdownLinksToXml；type 0/2 更是 std::thread(...).detach()
    //   建一个线程再立刻销毁 —— 纯文本回复的「图片耗时」就是这么来的。
    //   这里直接收尾，行为与同步版 processImageTags 的「无标签分支」逐字节一致：
    //     type 0/2 → convertMdLinksKeepHttp；其余 → convertMarkdownLinksToXml。
    //   ⚠ 有标签才继续往下（type 0/2 的上传是阻塞的，必须离开调用线程）。
    if (!textIn.contains(QLatin1String("[image"), Qt::CaseInsensitive)
        && !textIn.contains(QLatin1String("!["))) {
        QString text = textIn;
        QString message_reference;
        get_ref(text, message_reference);
        // 违禁词过滤：64 → 6_（放在 get_ref 之后，避免动到 [ref,msg_idx=…]）
        text = filterBannedWord64(text);
        text = (type == 0 || type == 2) ? convertMdLinksKeepHttp(text)
                                        : convertMarkdownLinksToXml(text);
        onDone(text, QString(), message_reference, QString());
        return;
    }

    // ---------- type 0/2：上传是阻塞型，保留单线程包装 ----------
    if (type != 1) {
        std::thread([this, appid, textIn, type, targetType, openid, onDone]() mutable {
            QQBotClient *c = m_botClients.value(appid);   // 防 this 已销毁（与 doPost 同款保护）
            if (!c) return;

            QString text = textIn;
            QString info, message_reference;
            c->processImageTags(text, type, info, targetType, openid, message_reference);
            if (m_botClients.value(appid) != c) return;   // 回调前再确认一次
            onDone(text, info, message_reference, QString());
        }).detach();
        return;
    }

    // ---------- 共享状态 ----------
    struct ReplaceInfo {   // 字段与堵塞版一致
        int start;
        int length;
        QString newUrl;
        bool isMdImg;
        QString coreText;
        QString alt;
        int width;
        int height;
        bool needPadding;
        QString fileFp;
        QString originalUrl;
        QByteArray fileData;
        QString pluginCacheKey;   // 非空 = plugin: 键，上传成功后要写的缓存 key（appid:plugin:名字）
    };
    struct AsyncState {
        QMutex mutex;
        QString text;
        QString message_reference;
        QList<ReplaceInfo> replacements;
        std::atomic<int> pending{0};      // 未完成的待上传项（原子：回调并发聚合）
        std::atomic<bool> phase1Done{false};
        bool completed = false;           // 防重复收尾（mutex 内访问）
        QList<CosPutPoolEntry> parked;    // 备用线程 park 的池条目
    };
    auto st = std::make_shared<AsyncState>();
    st->text = textIn;

    // ---------- 收尾：替换文本 + re-park + convert + onDone ----------
    auto completeAll = [appid, st, onDone]() {
        QQBotClient *c = m_botClients.value(appid);
        if (!c) return;

        QString text, message_reference;
        {
            QMutexLocker locker(&st->mutex);
            if (st->completed) return;
            st->completed = true;

            QList<ReplaceInfo> reps = st->replacements;
            std::sort(reps.begin(), reps.end(),
                      [](const ReplaceInfo &a, const ReplaceInfo &b) { return a.start > b.start; });

            text = st->text;
            for (const ReplaceInfo &ri : std::as_const(reps)) {
                if (ri.newUrl.isEmpty()) {
                    text.replace(ri.start, ri.length, QString());
                    continue;
                }
                QString markdownImg;
                if (ri.isMdImg) {
                    if (ri.needPadding) {
                        int w = (ri.width > 0) ? ri.width : 0;
                        int h = (ri.height > 0) ? ri.height : 0;
                        if (w > 0 || h > 0)
                            markdownImg = QStringLiteral("![%1 #%2px #%3px](%4)").arg(ri.coreText).arg(w).arg(h).arg(ri.newUrl);
                        else
                            markdownImg = QStringLiteral("![%1 #1000px #0px](%2)").arg(ri.coreText, ri.newUrl);
                    } else {
                        markdownImg = QStringLiteral("![%1](%2)").arg(ri.alt, ri.newUrl);
                    }
                } else {
                    int w = (ri.width > 0) ? ri.width : 1000;
                    int h = ri.height;
                    if (h > 0)
                        markdownImg = QStringLiteral("![#%1px #%2px](%3)").arg(w).arg(h).arg(ri.newUrl);
                    else
                        markdownImg = QStringLiteral("![#1000px #0px](%2)").arg(ri.newUrl);
                }
                text.replace(ri.start, ri.length, markdownImg);
            }
            message_reference = st->message_reference;

            // 备用线程 park 的池条目统一转到本线程 thread_local，发送时取走、发送回调里回池
            for (const CosPutPoolEntry &e : std::as_const(st->parked))
                parkCosPutEntry(e);
            st->parked.clear();
        }

        if (m_botClients.value(appid) != c) return;   // onDone 前再确认一次
        text = convertMarkdownLinksToXml(text);       // 与堵塞版 type==1 收尾一致
        onDone(text, QString(), message_reference, QString());
    };

    // ---------- 聚合：计数减一，归零且阶段1已收口才收尾 ----------
    auto finishOne = [completeAll, st]() {
        if (st->pending.fetch_sub(1) == 1 && st->phase1Done.load())
            completeAll();
    };

    // ---------- 单项结果：写缓存 + 设置 newUrl ----------
    // 富媒体已经在渠道链的 3 号那一步试过了（uploadRichMediaPoolAsync），这里不再兜底重试。
    auto handleResult = [appid, st, finishOne](int replaceIdx, QString uploadedUrl) {
        QQBotClient *c = m_botClients.value(appid);

        // 正常结果：写缓存 + 设置 newUrl
        {
            QMutexLocker locker(&st->mutex);
            ReplaceInfo &ri = st->replacements[replaceIdx];
            if (!uploadedUrl.isEmpty()) {
                ri.newUrl = uploadedUrl;
                if (c && cache_db) {
                    qint64 expire = QDateTime::currentSecsSinceEpoch() + 1430 * 60;
                    // plugin: 键优先写（上传成功后覆盖旧链接）
                    if (!ri.pluginCacheKey.isEmpty())
                        putValueCacheVer(ri.pluginCacheKey, uploadedUrl, expire, QString(), QString());
                    QString ck, cver;
                    splitFileFp(ri.fileFp, ck, cver);
                    putValueCacheVer(c->m_info->appid + QStringLiteral(":imageB_") + ck, uploadedUrl, expire, cver, ck);
                }
            } else {
                // 上传失败，保留原路径
                ri.newUrl = ri.originalUrl;
            }
        }
        finishOne();
    };

    // ---------- 阶段1：解析 + 缓存 + 整理（调用线程同步执行） ----------
    QString &text = st->text;
    get_ref(text, st->message_reference);
    // 违禁词过滤：64 → 6_（放在 get_ref 之后，只替换正文，跳过图片/媒体标签与 URL）
    text = filterBannedWord64(text);
    // 异步版只服务 type==1（markdown）：放行的 http / qqbot-media 图先补齐尺寸
    normalizePassThroughImageSizes(text);
    // 异步版只服务 type==1（markdown），走「放行版」正则
    const QRegularExpression &mdImgRe = mdImageRegexPassThrough();
    static const QRegularExpression sizeRe(QStringLiteral(R"(#(\d+)px)"));

    struct ImgTag {
        int start;
        int length;
        int width;
        int height;
        bool isMdImg = false;
        bool needPadding = false;
        QString alt;
        QString coreText;
        int userWidth = 0;
        int userHeight = 0;
        bool hasUserSize = false;
        QString url;
        QByteArray memData;            // 非空 = 内嵌 b64 解码后的图片字节（内存上传，不落盘）
        QString memMd5;                // 内容 md5（缓存 key 用）
        QString memExt;                // 图片扩展名
    };
    QList<ImgTag> allTags;

    // 解析旧标签 [image]
    int searchFrom = 0;
    while (true) {
        int imgStart = text.indexOf(QLatin1String("[image"), searchFrom, Qt::CaseInsensitive);
        if (imgStart == -1) break;

        int imgEnd = imgStart + 1;
        int bracketDepth = 1;
        while (imgEnd < text.size() && bracketDepth > 0) {
            if (text[imgEnd] == '[') bracketDepth++;
            else if (text[imgEnd] == ']') bracketDepth--;
            ++imgEnd;
        }
        if (bracketDepth != 0) break;

        int tagLen = imgEnd - imgStart;
        int contentStart = imgStart + 6;
        while (contentStart < imgEnd - 1 && (text[contentStart].isSpace() || text[contentStart] == ','))
            ++contentStart;
        int contentLen = tagLen - (contentStart - imgStart) - 1;
        if (contentLen < 0) contentLen = 0;
        QStringView tagContentView = QStringView(text).mid(contentStart, contentLen);

        ImageInfo imgInfo = parseImageTagContent(tagContentView);
        if (!imgInfo.urlOrPath.isEmpty()) {
            ImgTag tag;
            tag.start = imgStart;
            tag.length = tagLen;
            tag.url = imgInfo.urlOrPath;
            tag.width = imgInfo.x;
            tag.height = imgInfo.y;
            tag.isMdImg = false;
            allTags.append(tag);
        }
        searchFrom = imgEnd;
    }

    // 解析 Markdown 图片标签 ![]()
    QRegularExpressionMatchIterator it = mdImgRe.globalMatch(text);
    while (it.hasNext()) {
        QRegularExpressionMatch match = it.next();
        QString alt = match.captured(1).trimmed();
        QString url = match.captured(2).trimmed();
        if (url.isEmpty()) continue;
        // 正则已排过；再兜一层大小写变体（HTTP:// 之类）——md 消息里这两类都原样发出去
        if (isPassThroughImageUrl(url)) continue;

        // 内嵌 base64 图片：只在内存解码（不落盘）；正文保留原始 b64，上传失败回退原文
        InlineB64Image b64;
        if (isInlineBase64ImageUrl(url)) {
            if (!decodeInlineBase64Image(url, &b64)) continue;
        }

        QRegularExpressionMatchIterator sizeIt = sizeRe.globalMatch(alt);
        QList<int> sizes;
        while (sizeIt.hasNext()) {
            QRegularExpressionMatch sizeMatch = sizeIt.next();
            sizes.append(sizeMatch.captured(1).toInt());
        }
        int count = sizes.size();

        QString coreText = alt;
        coreText.remove(sizeRe);

        bool needPadding = false;
        QString modifiedAlt = alt;
        int userWidth = 0, userHeight = 0;
        bool hasUserSize = false;

        if (count == 0) {
            needPadding = true;
            hasUserSize = false;
        } else if (count == 1) {
            modifiedAlt = alt.trimmed() + QStringLiteral(" #0px");
            needPadding = false;
            userWidth = sizes[0];
            userHeight = 0;
            hasUserSize = true;
        } else {
            needPadding = false;
            userWidth = sizes[0];
            userHeight = sizes[1];
            hasUserSize = true;
        }

        ImgTag tag;
        tag.start = match.capturedStart();
        tag.length = match.capturedLength();
        tag.url = url;
        tag.memData = b64.data;
        tag.memMd5 = b64.md5;
        tag.memExt = b64.ext;
        tag.isMdImg = true;
        tag.alt = modifiedAlt;
        tag.coreText = coreText;
        tag.needPadding = needPadding;
        tag.userWidth = userWidth;
        tag.userHeight = userHeight;
        tag.hasUserSize = hasUserSize;
        tag.width = userWidth;
        tag.height = userHeight;
        // b64 图：宽高已在内存解析出来（不走文件读取），没指定尺寸时直接用它
        if (!b64.data.isEmpty() && !hasUserSize) {
            tag.width = b64.width;
            tag.height = b64.height;
        }

        allTags.append(tag);
    }

    // 没有任何图片标签：只处理其他 Markdown 链接后直接完成（同步、零线程）
    if (allTags.isEmpty()) {
        text = convertMarkdownLinksToXml(text);
        onDone(text, QString(), st->message_reference, QString());
        return;
    }

    std::sort(allTags.begin(), allTags.end(),
              [](const ImgTag &a, const ImgTag &b) { return a.start > b.start; });

    // ---- plugin: 键解析（parsePluginImageTag，与本文件同步版共用同一套规则）----
    // ---------- 阶段0：plugin: 键预检（就地同步，一个请求都还没发出去） ----------
    // 只有「写法①（不带路径）」需要预检：查不到 / 已过期就收集起来，收集完**整条消息直接不发**，
    // 每个不可用的 key 组一个 JSON 数组从 errJson 交回调用方（插件处理完再重发）。
    // 带路径的写法不预检 —— 它永远要上传覆盖。
    if (allowPluginKey) {
        QStringList missing;
        for (const ImgTag &tag : std::as_const(allTags)) {
            if (isPassThroughImageUrl(tag.url)) continue;
            QString name, localPath;
            if (!parsePluginImageTag(tag.url, &name, &localPath)) continue;
            if (!localPath.isEmpty()) continue;                      // 有路径 → 上传覆盖
            const QString key = QStringLiteral("plugin:") + name;
            if (missing.contains(key)) continue;                     // 同一个 key 只报一次
            if (!cachedUrlIfFresh(m_info->appid + QStringLiteral(":plugin:") + name).isEmpty()) continue;
            missing.append(key);
        }
        if (!missing.isEmpty()) {
            onDone(QString(), QString(), QString(), pluginKeysJson(missing));
            return;
        }
    }

    // 遍历所有标签：缓存命中直接落位；未命中发起 uploadimgCb（纯回调，不占线程）
    for (int idx = 0; idx < allTags.size(); ++idx) {
        ImgTag &tag = allTags[idx];
        QString newUrl = tag.url;
        // http(s) / qqbot-media:// 都算「外部地址」：不读文件、不上传，原样发出去
        const bool isPassThrough = isPassThroughImageUrl(newUrl);

        // plugin: 键：allowPluginKey=false（正文是在媒体派发之后才进来的）→ 整段不认，走原来的本地路径逻辑
        QString pluginCacheKey;   // 非空 = 要读/要写的缓存 key（appid:plugin:名字）
        QString pluginLocalPath;  // 写法②才有
        if (allowPluginKey && !isPassThrough) {
            QString name;
            if (parsePluginImageTag(newUrl, &name, &pluginLocalPath))
                pluginCacheKey = m_info->appid + QStringLiteral(":plugin:") + name;
        }

        // 写法①：只有键 → 纯查缓存（阶段0 已确认命中），不上传、不读文件
        if (!pluginCacheKey.isEmpty() && pluginLocalPath.isEmpty()) {
            if (tag.isMdImg && tag.hasUserSize) {
                tag.width = tag.userWidth;
                tag.height = tag.userHeight;
            }
            st->replacements.append({
                tag.start,
                tag.length,
                cachedUrlIfFresh(pluginCacheKey),
                tag.isMdImg,
                tag.coreText,
                tag.alt,
                tag.width,
                tag.height,
                tag.needPadding,
                QString(),
                tag.url,
                QByteArray(),
                QString()
            });
            continue;
        }

        // 写法②：带路径 → 用这个本地路径上传，成功后覆盖 plugin 缓存
        if (!pluginCacheKey.isEmpty())
            newUrl = pluginLocalPath;

        if (!isPassThrough && !newUrl.isEmpty()) {
            QString fileFp;
            const bool isMem = !tag.memData.isEmpty();   // 内嵌 b64 内存图：不读盘、不 stat
            // 一次 stat 搞定（以前 isFile() + 指纹函数 = 每张图两次）
            if (isMem) {
                fileFp = QStringLiteral("b64|") + tag.memMd5;   // 内容 md5 当缓存 key
            } else if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height)) {
                // 与堵塞版一致：本地文件不存在 → 换成运行目录下的默认图「图片不存在.webp」
                const QString placeholder = missingImagePlaceholderPath();
                if (placeholder.isEmpty())
                    continue;                       // 连默认图都没有 → 保持原行为
                newUrl = placeholder;
                tag.url = placeholder;
                if (!calculateFileMD5AndSize(newUrl, fileFp, tag.width, tag.height))
                    continue;
            }

            if (tag.isMdImg && tag.hasUserSize) {
                tag.width = tag.userWidth;
                tag.height = tag.userHeight;
            }

            // 缓存检查（纯读一次；过期就当未命中，不删 —— 见 cachedValueIfFresh）
            // ⚠ plugin: 键带路径时（写法②）**跳过 imageB_ 缓存**：每次都上传一遍覆盖缓存，
            //   否则「改了同名文件但指纹没变」拿到的还是旧链接（写法②的语义就是覆盖）。
            // ⚠ key 只带路径，指纹在值里校验（见 splitFileFp / cachedValueIfFreshVer）。
            QString ck, cver;
            splitFileFp(fileFp, ck, cver);
            QString cacheKey = m_info->appid + QStringLiteral(":imageB_") + ck;
            bool cacheValid = false;
            QString cachedUrl;
            if (pluginCacheKey.isEmpty() && cache_db && !ck.isEmpty()) {
                QString cached = cachedValueIfFreshVer(cacheKey, cver);
                if (!cached.isEmpty()) {
                    int sepIdx = cached.lastIndexOf(QStringLiteral("||||"));
                    if (sepIdx != -1) {
                        qint64 expireTime = cached.left(sepIdx).toLongLong();
                        cachedUrl = cached.mid(sepIdx + 4);
                        if (QDateTime::currentSecsSinceEpoch() < expireTime)
                            cacheValid = true;
                    }
                }
            }

            // 读取文件数据（用于备用上传）
            QByteArray fileData;
            if (!cacheValid) {
                if (isMem) {
                    fileData = tag.memData;     // b64 内存图：直接用解码字节，不落盘
                } else {
                    QFile file(newUrl);
                    if (file.open(QIODevice::ReadOnly)) {
                        fileData = file.readAll();
                        file.close();
                    }
                }
            }

            int replaceIdx = st->replacements.size();
            st->replacements.append({
                tag.start,
                tag.length,
                cacheValid ? cachedUrl : QString(),
                tag.isMdImg,
                tag.coreText,
                tag.alt,
                tag.width,
                tag.height,
                tag.needPadding,
                fileFp,
                newUrl,   // b64 图上传失败时回退成原始 b64 正文，不露临时路径
                fileData,
                pluginCacheKey
            });

            if (!cacheValid) {
                // 需要上传：先计数再发起（发起可能同步重入回调，保证计数完整）
                ++st->pending;
                // 渠道链顺序：COS → 本地 → 远程(127.0.0.1) → 富媒体(3 号 = uploadRichMediaPoolAsync，
                // 走 put 链接池) → CDN。链里的池条目可能 park 在**别的线程**，
                // 一律收进 st->parked，completeAll 时 re-park 到 onDone 线程再回池。
                ImgUploadCtx up;
                up.cli = m_botClients.value(appid);
                up.appid = appid;
                up.targetType = targetType;
                up.openid = openid;
                up.data = fileData;   // 阶段1 已读过，链里不要再读一遍盘
                uploadimgCb(newUrl, up, [st, handleResult, replaceIdx](const ImgUploadResult &r) {
                    if (!r.parked.isEmpty()) {
                        QMutexLocker locker(&st->mutex);
                        st->parked.append(r.parked);
                    }
                    handleResult(replaceIdx, r.url);
                });
            }
        } else {
            // HTTP 链接或空路径
            st->replacements.append({
                tag.start,
                tag.length,
                newUrl,
                tag.isMdImg,
                tag.coreText,
                tag.alt,
                tag.width,
                tag.height,
                tag.needPadding,
                QString(),
                newUrl,
                QByteArray(),
                QString()
            });
        }
    }

    // 阶段1收口：无待上传项（全缓存命中）→ 同步收尾；有 → 最后一个回调收尾
    st->phase1Done = true;
    if (st->pending.load() == 0)
        completeAll();
}

// 参考 uploadRichMedia(QByteArray 版)，但走 put 链接池复用
// usePool=false：音视频/文件——实测复用链接服务端报「文件格式不对」，不做优化，
// 直接回退原始分片上传（uploadRichMedia），保险
QString QQBotClient::uploadRichMediaPool(int targetType, const QString& openid,int fileType,
                                         const QByteArray& data,const QString &filename,
                                         qint64& expireTime,QString &md5,bool &ok,QString &outurl,
                                         bool usePool) {

    ok=false;
    outurl.clear();
    expireTime = 0;
    if(data.isEmpty()) return QString();

    // 池子只服务图片（fileType==1）：usePool=false（视频/语音/文件）→ 走原始分片上传，
    //   每次 upload_prepare 拿全新 presigned_url，逐分片 put，再 part_finish + files。
    // ⚠ 这里再兜一道 fileType != 1 —— 别指望调用方一定把 usePool 传对（本函数它默认 true）。
    // ⚠ 旧代码写的是 `targetType == 4`：targetType 是**消息来源类型**（0 群聊 / 1 判断 /
    //   2 私聊 / 3 频道私聊），压根没有 4 这个值 → 条件恒假，等于没挡。
    if (!usePool || fileType != 1) {
        return uploadRichMedia(targetType, openid, fileType, data, filename, expireTime, md5, ok, outurl);
    }

    // ---- md5/sha1/md5_10m 一律用原文件真实值（file_size 也按真实大小，见下）----
    qint64 fileSize = data.size();
    QCryptographicHash md5Hash(QCryptographicHash::Md5);
    md5Hash.addData(data);
    md5 = md5Hash.result().toHex();
    QCryptographicHash sha1Hash(QCryptographicHash::Sha1);
    sha1Hash.addData(data);
    const QString sha1 = sha1Hash.result().toHex();
    QCryptographicHash md5_10mHash(QCryptographicHash::Md5);
    md5_10mHash.addData(data.left(10 * 1024 * 1024));
    const QString md5_10m = md5_10mHash.result().toHex();

    CosPutPoolEntry entry;
    bool haveEntry = false;
    bool fromPool = false;

    // 兜底：复用链任何一步失败 → 退回普通富媒体上传（声明真实大小、按真实内容走完整分片），
    //   保证图能发出去；同时记一条事件日志，方便看清挂在哪一步。
    auto fallbackDirect = [&](const QString &why) -> QString {
        AppendEventLog(QString("富媒体图片上传失败，改走普通上传：") + why.left(600));
        const QString nm = filename.isEmpty() ? QStringLiteral("text.png") : filename;
        return uploadRichMedia(targetType, openid, fileType, data, nm, expireTime, md5, ok, outurl);
    };

    // ---- 1. 从池子取一条可复用的 put 链接（取用即移出，顺带清理过期条目）----
    fromPool = takeCosPutEntry(entry);
    haveEntry = fromPool;

    // ---- 2. 池空 → upload_prepare：file_size 按真实大小（只下发 1 个分片 + put 链接）----
    // ⚠ 以前这里「先传占位 PNG → finish(占位) → files → 再把真实内容 put 覆盖」，
    //   实测最后那步 put 连续 3 次失败（同一链接 finish/files 完成后被平台锁住，不能再写）。
    //   现在恢复成小视频验证过的顺序：真实内容一次 put（放在 finish 之前）→ finish(真实) → files。
    if (!haveEntry) {
        // ⚠ 不能用固定 100K：实测「申请 100K + put 真实图片(>100K)」被 COS 403（AccessDenied）——
        //   平台按申请的 file_size 限定该链接可写大小；普通上传一直是按真实大小申请（成功路径），照它对齐。
        const qint64 APPLY_SIZE = fileSize;
        QJsonObject prepJson;
        prepJson["file_type"] = 1;
        prepJson["file_name"] = filename.isEmpty() ? QStringLiteral("text.png") : filename;
        prepJson["file_size"] = APPLY_SIZE;
        prepJson["md5"]       = md5;
        prepJson["sha1"]      = sha1;
        prepJson["md5_10m"]   = md5_10m;
        QString prepUrl = get_url(targetType, openid, "upload_prepare");
        QString response = PostSync(prepUrl, prepJson, QString(), 30000);
        if (response.isEmpty()) return fallbackDirect(QStringLiteral("upload_prepare 无响应"));

        QJsonDocument respDoc = QJsonDocument::fromJson(response.toUtf8());
        if (respDoc.isNull()) return fallbackDirect(response.left(200));
        QJsonObject respObj = respDoc.object();
        entry.uploadId = respObj["upload_id"].toString();
        if (entry.uploadId.isEmpty()) return fallbackDirect(response.left(300)); // 错误信息

        QJsonArray parts = respObj["parts"].toArray();
        if (parts.isEmpty()) return fallbackDirect(QStringLiteral("upload_prepare 未返回分片"));
        QJsonObject part = parts[0].toObject();
        entry.partIndex    = part["index"].toInt();
        entry.presignedUrl = part["presigned_url"].toString();
        if (entry.presignedUrl.isEmpty()) return fallbackDirect(QStringLiteral("upload_prepare 未返回 presigned_url"));
        const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
        entry.createdAt = nowMs;
        // 失效时刻按预签名声明有效期收紧（实测池里放久了复用会 403 InvalidAccessKeyId）
        entry.expireAt = cosPoolExpireAt(entry.presignedUrl, nowMs);
    }

    // ---- 3. 把完整文件 put 到 cos（申请 100K 但实际可传任意大小）----
    // ⚠ 不能用 QQBotClient::put：它内部 netWaitSync 把异常吞成空串（成功 PUT 也是空 body），
    //   失败根本判不出来 → putOk 恒 true。这里直接用 NetManager::put 的 future（失败会抛）。
    bool putOk = false;
    QString lastPutErr;
    int retry = 0;
    int currentTimeout = 30000;
    while (retry < 3 && !putOk) {
        try {
            QHash<QString, QString> h;
            h.insert("X-Union-Appid", m_info->appid);
            h.insert("Authorization", "QQBot " + m_accessToken);
            h.insert("Content-Type", "application/octet-stream");
            NetManager::instance()->put(entry.presignedUrl, data, h, currentTimeout).get();
            putOk = true;
        } catch (const std::exception &e) {
            lastPutErr = QString::fromUtf8(e.what());
            retry++;
            if (retry < 3) {
                QThread::msleep(1000 * (1 << (retry - 1)));
                currentTimeout += 10000;
            }
        }
    }
    if (!putOk) {
        const qint64 ageSec = entry.createdAt > 0
            ? (QDateTime::currentMSecsSinceEpoch() - entry.createdAt) / 1000 : -1;
        const QString which = fromPool ? QStringLiteral("pool age=%1s").arg(ageSec)
                                       : QStringLiteral("new");
        // 403（如 InvalidAccessKeyId 临时 AK 失效/请求过期）：池里其它旧链接多半也废了，整批清掉
        if (fromPool && lastPutErr.contains(QLatin1String("http=403")))
            clearCosPutPool();
        return fallbackDirect(QStringLiteral("put 文件到 cos 失败(重试3次)：[") + which + "] " + lastPutErr.left(300));
    }

    // ---- 3.5 复用捷径（md 图片）：put 覆盖 cos 内容即完成 —— 省掉 finish + files 两个 API，
    // 直接用已注册的 raw_url 加时间戳（链接实时反映本次 put 的数据）----
    if (fromPool && usePool && !entry.fileInfo.isEmpty() && entry.infoFileType == fileType) {
        outurl = bustRawUrlCache(entry.rawUrl);
        expireTime = entry.expireAt / 1000;   // 剩余有效期（秒）
        ok = true;
        parkCosPutEntry(entry);               // 暂存，等消息发送完成后回池（无 CD）
        return entry.fileInfo;
    }

    // ---- 4. 提交 put 成功（upload_part_finish，按实际 put 的数据提交）----
    {
        QJsonObject finishJson;
        finishJson["upload_id"]  = entry.uploadId;
        finishJson["part_index"] = entry.partIndex;
        finishJson["block_size"] = fileSize;
        finishJson["md5"]        = md5;
        QString finishUrl = get_url(targetType, openid, "upload_part_finish");
        PostSync(finishUrl, finishJson, QString(), 30000);
    }

    // ---- 5. 执行 /files 拿 file_info（平台回「超时」/ 空响应时再提交，最多 3 次）----
    QJsonObject filesJson;
    filesJson["upload_id"] = entry.uploadId;
    QString filesUrl = get_url(targetType, openid, "files");
    QString file_info, raw_url;
    int ttl = 0;
    QString lastFilesErr;
    for (int attempt = 0; attempt < 3; ++attempt) {
        QString filesResp = PostSync(filesUrl, filesJson, QString(), 30000);
        if (filesResp.isEmpty()) { lastFilesErr = QStringLiteral("files 无响应"); continue; }
        QJsonDocument filesRespDoc = QJsonDocument::fromJson(filesResp.toUtf8());
        if (filesRespDoc.isNull()) { lastFilesErr = filesResp.left(200); continue; }
        QJsonObject filesObj = filesRespDoc.object();
        file_info = filesObj["file_info"].toString();
        if (!file_info.isEmpty()) {
            raw_url = filesObj["raw_url"].toString();
            ttl = filesObj["ttl"].toInt();
            break;
        }
        lastFilesErr = filesResp.left(300);
        // 只有平台说「超时」（后台还在处理）才值得再提交；其它业务错误重试也一样
        if (!filesObj["message"].toString().contains(QStringLiteral("超时"))) break;
    }
    if (file_info.isEmpty())
        return fallbackDirect(lastFilesErr.isEmpty() ? QStringLiteral("files 注册失败") : lastFilesErr);

    // ---- 6. 成功：链接暂存（存下 file_info/raw_url），消息发送完成后回池即可复用 ----
    entry.fileInfo = file_info;
    entry.rawUrl   = raw_url;
    entry.infoFileType = fileType;
    parkCosPutEntry(entry);

    // raw_url 加时间戳，避免重复链接命中缓存
    outurl = bustRawUrlCache(raw_url);
    expireTime = QDateTime::currentSecsSinceEpoch() + ttl;
    ok = true;
    return file_info;
}

// ===========================================================================
// 媒体异步执行器 —— 一条常驻线程 + Qt 事件循环
// ---------------------------------------------------------------------------
// 为什么必须有它：QProcess 的 finished / errorOccurred 是**信号**，只有在「有 Qt 事件循环」
// 的线程里才会被投递。而本文件的调用方五花八门，全都没有事件循环：
//   · QThreadPool 的 worker —— `onTextMessageReceived` 就是把消息丢进全局线程池处理的
//   · Python 的 asyncio 后台线程（pluginpage 的 m_loop）
//   · 插件自己的线程（JS 宿主 / DLL 插件）
// 所以在调用方线程上 new 一个 QProcess 再等信号，等于永远收不到 —— 这就是原来只能
// `waitForFinished` 卡着的原因。
//
// 于是：起一条常驻线程跑 Qt 事件循环，所有「外部进程」和「需要延时的重试」都投到它上面：
//   · ffmpeg 探测/转码/切段 → QProcess 异步启动，进程退出才回调（不再 waitForFinished 卡 120s）
//   · 重试退避 → QTimer::singleShot，不 sleep 任何线程
// 调用方线程从头到尾**零阻塞**，也不再每次发送新建一条线程。
//
// 线程只做「解析输出 / 拼 JSON / 派发下一步」这类微秒级的事，耗时的都在 QProcess 或
// NetManager 的线程上，所以一条线程够用，不需要池子。
// ===========================================================================
static QThread *g_mediaThread = nullptr;
static QObject *g_mediaCtx    = nullptr;

static void ensureMediaThread()
{
    if (g_mediaThread) return;
    // 进程级常驻，不设 parent、不销毁（与 NetManager 的网络线程同款）
    g_mediaThread = new QThread();
    g_mediaThread->setObjectName(QStringLiteral("qiancao-media"));
    g_mediaThread->start();
    // 哨兵对象：只当 invokeMethod 的 context（决定任务落在哪个线程）。
    // 不需要 Q_OBJECT —— invokeMethod 的 functor 重载直接存拷贝并调用，不经过 moc。
    g_mediaCtx = new QObject();
    g_mediaCtx->moveToThread(g_mediaThread);
}

// 把任务投到媒体线程执行（已经在媒体线程则就地跑，省一次事件循环往返）
static void postToMedia(std::function<void()> fn)
{
    if (!fn) return;
    ensureMediaThread();
    if (QThread::currentThread() == g_mediaThread) { fn(); return; }
    QMetaObject::invokeMethod(g_mediaCtx, std::move(fn), Qt::QueuedConnection);
}

// 在媒体线程上延时执行（重试退避用；不 sleep 任何线程）
static void delayOnMedia(int ms, std::function<void()> fn)
{
    if (!fn) return;
    postToMedia([ms, fn]() {
        QTimer::singleShot(ms, g_mediaCtx, [fn]() { fn(); });
    });
}

// ---------------------------------------------------------------------------
// 「进程内 ffmpeg.dll」与「外部 ffmpeg.exe」的统一入口（**必须在媒体线程调用**）
//
//   blockingJob ：真正阻塞的那一小段（探测/转码/切段），会被丢到 QcFfmpeg 的
//                 单线程池里跑 —— 媒体线程本身仍然零阻塞，和以前起 QProcess 一样。
//   done        ：blockingJob 结束后**回到媒体线程**执行（所以里面可以安全地
//                 继续跑整条媒体链的下一次回调）。
//   fallback    ：最后手段 —— DLL 补不下来时走的老 QProcess 链路（现在只在
//                 没有 DLL 又下载失败、或者 Linux 上没编 .so 的情况下才会进来）。
//
// 为什么先 ensureAsync 再跑：发布版历史更新包只发 exe，老用户机器上根本没有
// ffmpeg.dll。第一次发语音时它会去 Gitee 下**那份 1.9MB 的小包**、只抽出 ffmpeg.dll
// （固定地址见 core/qcffmpeg.cpp 的 kFfmpegPackUrl），这期间这条请求会等它
// （而不是降级成「原样发」然后被 QQ 拒掉）。
// ---------------------------------------------------------------------------
static void runOnFfmpegDll(std::function<void()> blockingJob,
                           std::function<void()> done,
                           std::function<void()> fallback)
{
    if (!blockingJob) return;
    done = done ? done : std::function<void()>([]() {});

    if (QcFfmpeg::loaded()) {
        QcFfmpeg::runBlocking(blockingJob, [done]() {
            postToMedia(done);                 // 从后台线程跳回媒体线程
        });
        return;
    }

    QcFfmpeg::ensureAsync([blockingJob, done, fallback](bool ok) {
        // ensureAsync 的回调可能在网络线程 / 后台线程，先回媒体线程再决定
        postToMedia([ok, blockingJob, done, fallback]() {
            if (ok) {
                QcFfmpeg::runBlocking(blockingJob, [done]() {
                    postToMedia(done);
                });
                return;
            }
            if (fallback) fallback();
        });
    });
}

// 异步链（上传 / 媒体标签）跨多轮回调，中途账号或客户端可能已被销毁 ——
// 每一步进门都要先确认「自己还挂在全局表里」。
// ⚠ 必须是**自由函数**，且 appid 由调用方按值存进链状态后传进来：
//   写成成员函数会先解引用 this 去取 m_info->appid_int，而那一刻 this 可能已经析构（悬空访问）。
//   与本文件既有的 processImageTagsAsync / doPost 同款保护。
// ⚠ 守卫能成立的前提：销毁方是「先 m_botClients.take(appid) 再 deleteLater()」（见 accountpage.cpp），
//   所以表里查不到 == 这个指针已经不能再碰；value() 只比较指针，不解引用 self。
static bool clientAlive(const QQBotClient *self, int appid)
{
    return self && m_botClients.value(appid) == self;
}

// 把「网络回调」统一搬回媒体线程 —— 于是整条链的逻辑都是单线程的（不用操心锁），
// 同时手里有事件循环（重试退避 QTimer / 起 ffmpeg 都要）。
// ⚠ NetManager 的回调默认丢全局线程池，那些 worker 没有事件循环。
// ⚠ 进门第一件事就是 clientAlive 复检：请求在飞行途中（put 30s + 退避、prepare 30s…）
//   客户端完全可能已经被摘表销毁，那时再跑续写 lambda 就是往已析构对象上打。
//   查不到就静默丢掉这一步 —— 整条链已经没人等了，回调出去也无处可去。
//   ⚠ 这里是**唯一**的收口点：所有续写回调都套了 onMedia，所以不用每个 lambda 各写一遍。
static Callback onMedia(const QQBotClient *self, int appid, Callback cb)
{
    if (!cb) return cb;
    return [self, appid, cb](const QString &resp, QNetworkReply::NetworkError err) {
        postToMedia([self, appid, cb, resp, err]() {
            if (!clientAlive(self, appid)) return;
            cb(resp, err);
        });
    };
}

// 在媒体线程上跑一次外部进程；进程退出（或启动失败 / 超时被 kill）时**在媒体线程**回调 onDone。
//   code    ：退出码；<0 = 进程没能启动
//   err     ：stderr 全文（ffmpeg 的媒体信息就打在这里）
//   timedOut：是否超时被 kill
static void runProcessAsync(const QString &program, const QStringList &args, int timeoutMs,
                            std::function<void(int code, const QByteArray &err, bool timedOut)> onDone)
{
    if (!onDone) return;
    postToMedia([program, args, timeoutMs, onDone]() {
        QProcess *p = new QProcess();
        auto fired    = std::make_shared<bool>(false);
        auto timedOut = std::make_shared<bool>(false);

        // 统一出口：errorOccurred 与 finished 谁先到算谁，之后忽略（启动失败时只有 errorOccurred）
        auto finish = [p, fired, timedOut, onDone](int code) {
            if (*fired) return;
            *fired = true;
            const QByteArray err = p->readAllStandardError();
            p->deleteLater();                 // 媒体线程有事件循环，deleteLater 会被处理
            onDone(code, err, *timedOut);
        };

        QObject::connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), p,
                         [finish](int code, QProcess::ExitStatus) { finish(code); });
        QObject::connect(p, &QProcess::errorOccurred, p,
                         [finish](QProcess::ProcessError) { finish(-1); });

        p->start(program, args);
        if (timeoutMs > 0) {
            QTimer::singleShot(timeoutMs, p, [p, timedOut]() {
                *timedOut = true;
                p->kill();               // kill 会走 finished(CrashExit)，靠 fired 去重
            });
        }
    });
}

// 带退避重试的异步 put：失败（err != NoError）按 1s/2s/4s 退避重试，最多 3 次。
// doPut(timeoutMs, cb) 负责发起一次 put（通常就是包一层 put2）。
// 对照同步版：那边是 try { put(...) } catch(...) 的循环，但 NetManager::put 出错时是
// set_value(空) 而不是抛异常，所以那段 catch 实际是死代码 —— 这里按注释写的「重试 3 次」的真实意图实现。
// ⚠ 写成自由函数递归（而不是自引用的 shared_ptr<std::function>）——后者会形成引用环永不释放。
// ⚠ 每轮进门先 clientAlive：put + 退避加起来可能几十秒，这期间账号/客户端可能已被销毁，
//   那时再调 doPut 就是往已析构对象上打（self 只做指针比较，不解引用）。
static void putRetryStep(int appid, const QQBotClient *self,
                         std::function<void(int timeoutMs, Callback)> doPut,
                         std::function<void(bool ok)> onDone, int used, int timeoutMs)
{
    if (!clientAlive(self, appid)) return;    // 客户端已销毁 → 整条链放弃（不再回调，也没人等了）
    doPut(timeoutMs, onMedia(self, appid, [doPut, onDone, used, timeoutMs, appid, self]
                             (const QString &body, QNetworkReply::NetworkError err) {
        if (err == QNetworkReply::NoError) { onDone(true); return; }
        if (used + 1 >= 3)                 { onDone(false); return; }
        delayOnMedia(1000 * (1 << used), [doPut, onDone, used, timeoutMs, appid, self]() {
            putRetryStep(appid, self, doPut, onDone, used + 1, timeoutMs + 10000);
        });
    }));
}

static void putRetryAsync(int appid, const QQBotClient *self,
                          std::function<void(int timeoutMs, Callback)> doPut,
                          std::function<void(bool ok)> onDone)
{
    putRetryStep(appid, self, std::move(doPut), std::move(onDone), 0, 30000);
}

// 池空新建链接的占位 /files 注册（异步版）：与阻塞版一样只提交 upload_id 拿 file_info/raw_url。
// 空响应 / 非 JSON / 平台回「超时」（后台还在拉素材）→ 立刻再提交，最多 left 次；
// 其它业务错误直接失败（重试也一样）。doPost(body, cb) 由调用方包好 PostAsync，cb 语义同 PostAsync。
static void poolFreshFilesStep(int appid, const QQBotClient *self,
                               std::function<void(const QJsonObject &, Callback)> doPost,
                               const QString &uploadId,
                               std::function<void(bool ok, const QString &fileInfo,
                                                  const QString &rawUrl, const QString &errText)> onDone,
                               int left)
{
    if (!clientAlive(self, appid)) return;
    QJsonObject body{{"upload_id", uploadId}};
    doPost(body, onMedia(self, appid,
        [appid, self, doPost, uploadId, onDone, left](const QString &resp, QNetworkReply::NetworkError err) {
            if (!clientAlive(self, appid)) return;
            if (err != QNetworkReply::NoError || resp.isEmpty()) {
                if (left > 1) { poolFreshFilesStep(appid, self, doPost, uploadId, onDone, left - 1); return; }
                onDone(false, QString(), QString(),
                       resp.isEmpty() ? QStringLiteral("files 注册无响应（网络超时）") : resp.left(500));
                return;
            }
            QJsonDocument doc = QJsonDocument::fromJson(resp.toUtf8());
            QJsonObject obj = doc.object();
            const QString fileInfo = obj["file_info"].toString();
            const QString rawUrl   = obj["raw_url"].toString();
            if (!fileInfo.isEmpty() && !rawUrl.isEmpty()) {
                onDone(true, fileInfo, rawUrl, QString());
                return;
            }
            const QString msg = obj["message"].toString();
            if (left > 1 && msg.contains(QStringLiteral("超时"))) {
                poolFreshFilesStep(appid, self, doPost, uploadId, onDone, left - 1);
                return;
            }
            onDone(false, QString(), QString(), resp.left(500));
        }));
}

// COS 403/400 的错误响应是 XML（<?xml ...><Error><Code>..</Code><Message>..</Message>..）
// 日志只截前 160 字符刚好停在 XML 声明处，关键原因全丢 → 这里把 Code/Message 抽出来拼短串。
// 抽不到就压掉换行/多余空白后截 300 字符。
static QString summarizeCosErrorBody(const QString &body)
{
    const QString raw = body.trimmed();
    if (raw.isEmpty()) return QString();
    auto pick = [&raw](const QString &tag) -> QString {
        const QString open  = QStringLiteral("<") + tag + QStringLiteral(">");
        const QString close = QStringLiteral("</") + tag + QStringLiteral(">");
        const int a = raw.indexOf(open);
        if (a < 0) return QString();
        const int b = raw.indexOf(close, a + open.size());
        if (b < 0) return QString();
        return raw.mid(a + open.size(), b - a - open.size()).trimmed();
    };
    const QString code = pick(QStringLiteral("Code"));
    const QString msg  = pick(QStringLiteral("Message"));
    if (!code.isEmpty() || !msg.isEmpty())
        return (code + (msg.isEmpty() ? QString() : QStringLiteral(" / ") + msg)).left(300);
    QString one = raw;
    one.replace(QLatin1Char('\n'), QLatin1Char(' '));
    one.replace(QLatin1Char('\r'), QLatin1Char(' '));
    return one.simplified().left(300);
}

// uploadRichMediaPool 的纯回调版：prepare → put → finish → files 全链路异步，零线程零阻塞。
// 与阻塞版逻辑逐行对应（取池/复用捷径/暂存回池机制完全一致），仅把三个 PostSync 换成 PostAsync、
// 阻塞 put 换成 put2（NetManager::putAsync，已具备 cos 内网直连）。
// 回调在 NetManager 线程池线程触发（无事件循环）→ put 重试为立即重试，不能用 QTimer 退避。
void QQBotClient::uploadRichMediaPoolAsync(int targetType, const QString &openid, int fileType,
                                           const QByteArray &data, const QString &filename, bool usePool,
                                           std::function<void(const QString &result, qint64 expireTime,
                                                              const QString &md5, bool ok, const QString &outurl)> onDone)
{
    const int appid = m_info->appid_int;
    if (!onDone) return;
    if (data.isEmpty()) {
        onDone(QStringLiteral("上传数据为空（文件读出来是 0 字节）"), 0, QString(), false, QString());
        return;
    }

    // usePool=false（视频/语音/文件）→ 一律转「原始分片上传」的异步版（uploadRichMediaAsync）。
    //   池子那套（100K 申请 + 链复用 + 占位 PNG）只给图片用：链复用会把同一个 COS 对象交给多条消息，
    //   异步 put 重试时极易互相覆盖。
    // ⚠ 判的是 **fileType**，不是 targetType（后者是消息来源：0 群聊 / 1 判断 / 2 私聊 / 3 频道私聊）。
    if (!usePool || fileType != 1) {
        uploadRichMediaAsync(targetType, openid, fileType, data, filename, onDone);
        return;
    }

    // ---- 共享状态（全链路异步，跨线程存活）----
    struct PoolAsyncState {
        CosPutPoolEntry entry;
        bool fromPool = false;
        bool usePool = false;
        int targetType = 0;
        QString openid;
        QString filename;         // prepare / 兜底普通上传用的文件名（空则用 text.png）
        QByteArray data;
        qint64 fileSize = 0;
        int fileType = 0;
        QString md5, sha1, md5_10m;
        QString lastPutErr;       // 最后一次 put 失败原因（err/http/errorString/body）
        int retry = 0;
        int currentTimeout = 30000;
    };
    auto stp = std::make_shared<PoolAsyncState>();
    stp->usePool = usePool;
    stp->targetType = targetType;
    stp->openid = openid;
    stp->filename = filename.isEmpty() ? QStringLiteral("text.png") : filename;
    stp->data = data;
    stp->fileSize = data.size();
    stp->fileType = fileType;

    // ---- 同步部分（调用线程，微秒级）：md5/sha1 用原文件真实值 + 取池 ----
    QCryptographicHash md5Hash(QCryptographicHash::Md5);
    md5Hash.addData(data);
    stp->md5 = md5Hash.result().toHex();
    QCryptographicHash sha1Hash(QCryptographicHash::Sha1);
    sha1Hash.addData(data);
    stp->sha1 = sha1Hash.result().toHex();
    QCryptographicHash md5_10mHash(QCryptographicHash::Md5);
    md5_10mHash.addData(data.left(10 * 1024 * 1024));
    stp->md5_10m = md5_10mHash.result().toHex();

    stp->fromPool = usePool ? takeCosPutEntry(stp->entry) : false;

    auto fail = [stp, appid, onDone](const QString &msg) {
        if (!m_botClients.value(appid)) return;
        onDone(msg, 0, stp->md5, false, QString());
    };

    // 兜底：池空新建 / 复用链任何一步失败 → 退回普通富媒体上传（uploadRichMediaAsync，
    //   声明真实大小走完整分片链），保证图能发出去；同时记一条事件日志便于定位是占位链哪步挂了。
    auto fallbackDirect = [stp, appid, onDone](const QString &why) {
        QQBotClient *c = m_botClients.value(appid);
        if (!c) return;
        AppendEventLog(QString("富媒体图片上传失败，改走普通上传：") + why.left(600));
        c->uploadRichMediaAsync(stp->targetType, stp->openid, stp->fileType,
                                stp->data, stp->filename, onDone);
    };

    // ---- 4/5. finish → files（put 成功后）----
    auto afterPut = [this, appid, stp, onDone, fail, fallbackDirect]() {
        QQBotClient *c = m_botClients.value(appid);
        if (!c) return;

        // ---- 3.5 复用捷径（md 图片）：put 覆盖 cos 内容即完成 —— 省掉 finish + files 两个 API，
        // 直接用首次返回的 raw_url 加时间戳（链接实时反映本次 put 的数据）----
        if (stp->fromPool && !stp->entry.fileInfo.isEmpty()
            && stp->entry.infoFileType == stp->fileType) {
            QString outurl = bustRawUrlCache(stp->entry.rawUrl);
            parkCosPutEntry(stp->entry);   // 暂存在本回调线程，等消息发送完成后回池（无 CD）
            onDone(stp->entry.fileInfo, stp->entry.expireAt / 1000, stp->md5, true, outurl);
            return;
        }

        QJsonObject finishJson;
        finishJson["upload_id"]  = stp->entry.uploadId;
        finishJson["part_index"] = stp->entry.partIndex;
        finishJson["block_size"] = stp->fileSize;
        finishJson["md5"]        = stp->md5;
        QString finishUrl = get_url(stp->targetType, stp->openid, "upload_part_finish");
        c->PostAsync(finishUrl, finishJson, QString(), 30000,
            [this, appid, stp, onDone, fail, fallbackDirect](const QString &, QNetworkReply::NetworkError) {
                QQBotClient *c2 = m_botClients.value(appid);
                if (!c2) return;
                // /files 注册出 file_info / raw_url（平台回「超时」/ 空响应自动再提交，最多 3 次）
                auto doPost = [c2, stp](const QJsonObject &body, Callback cb) {
                    c2->PostAsync(get_url(stp->targetType, stp->openid, "files"),
                                  body, QString(), 30000, cb);
                };
                poolFreshFilesStep(
                    appid, c2, doPost, stp->entry.uploadId,
                    [stp, onDone, fallbackDirect](bool ok, const QString &fileInfo,
                                                  const QString &rawUrl, const QString &errText) {
                        if (!ok || fileInfo.isEmpty() || rawUrl.isEmpty()) {
                            fallbackDirect(errText.isEmpty() ? QStringLiteral("files 注册失败") : errText);
                            return;
                        }
                        // ---- 6. 成功：链接暂存（存下 file_info/raw_url），消息发送完成后回池 ----
                        if (stp->usePool) {
                            stp->entry.fileInfo = fileInfo;
                            stp->entry.rawUrl   = rawUrl;
                            stp->entry.infoFileType = stp->fileType;   // 记使用类型，与阻塞版捷径防跨类型一致
                            parkCosPutEntry(stp->entry);   // 暂存在本回调线程，onDone 同线程可 takeCosPutPending 取走
                        }
                        QString outurl = bustRawUrlCache(rawUrl);
                        onDone(fileInfo, stp->entry.expireAt / 1000, stp->md5, true, outurl);
                    },
                    /*left=*/3);
            });
    };

    // ---- 3. put 到 cos（NetManager::putAsyncEx：含 cos 内网直连 + 带回 HTTP 状态/错误原文），3 次重试 ----
    auto tryPut = std::make_shared<std::function<void()>>();
    *tryPut = [this, appid, stp, afterPut, fail, fallbackDirect, tryPut]() {
        QQBotClient *c = m_botClients.value(appid);
        if (!c) return;
        QHash<QString, QString> h;
        h.insert("X-Union-Appid", m_info->appid);
        h.insert("Authorization", "QQBot " + m_accessToken);
        h.insert("Content-Type", "application/octet-stream");
        NetManager::instance()->putAsyncEx(stp->entry.presignedUrl, stp->data, h, stp->currentTimeout,
                [appid, stp, afterPut, fail, fallbackDirect, tryPut](const NetReplyInfo &ri) {
                    const bool httpOk = (ri.httpStatus == 0 || (ri.httpStatus >= 200 && ri.httpStatus < 300));
                    if (ri.error == QNetworkReply::NoError && httpOk) { afterPut(); return; }
                    stp->lastPutErr = QStringLiteral("[%1] err=%2 http=%3 %4%5")
                        .arg(stp->fromPool
                                 ? QStringLiteral("pool age=%1s").arg(
                                       stp->entry.createdAt > 0
                                           ? (QDateTime::currentMSecsSinceEpoch() - stp->entry.createdAt) / 1000
                                           : -1)
                                 : QStringLiteral("new"))
                        .arg(static_cast<int>(ri.error))
                        .arg(ri.httpStatus)
                        .arg(ri.errorString.left(120))
                        .arg(ri.body.isEmpty() ? QString()
                                               : QStringLiteral(" body=") + summarizeCosErrorBody(ri.body));
                    stp->retry++;
                    const bool perm403 = (ri.httpStatus == 403);   // 签名/AK 失效类：重试同一链接无意义
                    // 复用链接 403（如 InvalidAccessKeyId 临时 AK 已失效）→ 池里其它旧链接一并清掉
                    if (stp->fromPool && perm403) clearCosPutPool();
                    if (stp->retry < 3 && !perm403) {
                        stp->currentTimeout += 10000;
                        if (m_botClients.value(appid)) (*tryPut)();   // 立即重试（回调线程无事件循环）
                    } else {
                        fallbackDirect(QStringLiteral("put 文件到 cos 失败(重试3次)：") + stp->lastPutErr);
                    }
                });
    };

    // ---- 2. 池子没有 → upload_prepare（file_size 按真实大小，md5 用真实值）----
    if (stp->fromPool) {
        (*tryPut)();
        return;
    }
    QQBotClient *c = m_botClients.value(appid);
    if (!c) return;
    // ⚠ 不能用固定 100K（同阻塞版：真实图片 > 100K 时 put 该链接被 COS 403）→ 按真实大小申请
    const qint64 APPLY_SIZE = stp->fileSize;

    QJsonObject prepJson;
    prepJson["file_type"] = fileType;
    prepJson["file_name"] = stp->filename;
    prepJson["file_size"] = APPLY_SIZE;
    prepJson["md5"]       = stp->md5;
    prepJson["sha1"]      = stp->sha1;
    prepJson["md5_10m"]   = stp->md5_10m;
    QString prepUrl = get_url(targetType, openid, "upload_prepare");
    c->PostAsync(prepUrl, prepJson, QString(), 30000,
        [this, appid, stp, tryPut, fallbackDirect](const QString &resp, QNetworkReply::NetworkError) {
            QQBotClient *c2 = m_botClients.value(appid);
            if (!c2) return;
            if (resp.isEmpty()) { fallbackDirect(QStringLiteral("upload_prepare 无响应（网络超时）")); return; }
            QJsonDocument doc = QJsonDocument::fromJson(resp.toUtf8());
            if (doc.isNull()) { fallbackDirect(resp.left(200)); return; }
            QJsonObject obj = doc.object();
            stp->entry.uploadId = obj["upload_id"].toString();
            if (stp->entry.uploadId.isEmpty()) { fallbackDirect(resp.left(300)); return; }
            QJsonArray parts = obj["parts"].toArray();
            if (parts.isEmpty()) { fallbackDirect(QStringLiteral("upload_prepare 未返回分片")); return; }
            QJsonObject part = parts[0].toObject();
            stp->entry.partIndex    = part["index"].toInt();
            stp->entry.presignedUrl = part["presigned_url"].toString();
            if (stp->entry.presignedUrl.isEmpty()) { fallbackDirect(QStringLiteral("upload_prepare 未返回 presigned_url")); return; }
            const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
            stp->entry.createdAt = nowMs;
            // 失效时刻按预签名声明有效期收紧（实测池里放久了复用会 403 InvalidAccessKeyId）
            stp->entry.expireAt = cosPoolExpireAt(stp->entry.presignedUrl, nowMs);

            // ⚠ 不再「先占位注册再 put 覆写」：占位后 finish+files 已完成，再往同一链接 put 真实内容
            //   会被平台拒绝（实测连败 3 次 → put 文件到 cos 失败(重试3次)）。
            //   改回小视频验证过的顺序：真实内容一次 put → finish(真实) → files。
            (*tryPut)();
        });
}


// ===========================================================================
// 上传的异步回调版
// 与同名同步函数逐段对应，只是把 PostSync → PostAsync、put → put2(回调)；
// 所有续写逻辑都经 onMedia() 回到媒体线程，所以整条链只有一条线程在跑，不用加锁。
// ===========================================================================

// 通用「POST /files 直到拿到 file_info」注册器。
// 语义（2026-12-28 用户定稿：超时也不再内部重试，统一交「外面」处理/重试）：
//   · file_info 有值 → 成功；
//   · 平台业务错误（含「富媒体文件上传超时」「下载失败」/ 频率限制 / 参数错）→ **立刻 onDone(false) 交出去**，
//     不在 filesRegStep 里循环；外层（如 uploadRichMedia_urlAsync / uploadRichMediaAsync）自行决定重试或改文件上传；
//   · 空响应 / 非 JSON（网络层没拿到有效回包）→ 内部重试，最多 left 次（默认 3 次）。
//   ⚠ 以前是超时在内部连打 3 次（同一 url 腾讯那边还在拉/根本拉不到，白等 ≈15s 才抛给外面）。
struct QQBotClient::FilesRegJob {
    int         appid      = 0;    // ⚠ 按值存下来：回调里靠它反查全局表，绝不回头解引用 this
    int         targetType = 0;
    QString     openid;
    QJsonObject body;
    int         timeoutMs = 30000;
    int         backoffMs = 0;     // >0 时按次递增退避（外链注册那条现在 = 0，不等待）
    int         left      = 3;     // 剩余尝试次数
    int         total     = 3;     // 初始次数（只用于日志「第 N/M 次」）
    QString     md5;               // 原样透传给 onDone
    MediaUploadDone onDone;
};

// 平台报错里带的 "trace_id"（每次请求都不一样，纯噪音，对用户和日志都毫无价值）→ 一律抹掉。
// ⚠ 故意**不解析 JSON**：这里收到的常常是被截断的 JSON、夹隐藏字符的回包，或者
//   "{…}\n[Network Error: 302]" 这种拼接文本，解析必失败；纯字符串扫键最稳。
//   顺手把挨着它的那个逗号一起吃掉，免得留下 `{"a":1,,"b":2}`。
static QString stripTraceIdField(QString s)
{
    static const QString kKey = QStringLiteral("\"trace_id\"");
    if (!s.contains(kKey)) return s;                 // 常规情况：零处理直接返回

    const int n = s.size();
    int from = 0;
    while (from < n) {
        const int k = s.indexOf(kKey, from);
        if (k < 0) break;

        // 键后面必须是冒号（防止 "trace_id" 出现在 message 正文里被误删）
        int i = k + kKey.size();
        while (i < n && s.at(i).isSpace()) ++i;
        if (i >= n || s.at(i) != QLatin1Char(':')) { from = k + kKey.size(); continue; }
        ++i;
        while (i < n && s.at(i).isSpace()) ++i;

        if (i < n && s.at(i) == QLatin1Char('"')) {
            ++i;                                     // 跳过开引号，逐个字符吃到收尾引号（认出 \" 转义）
            while (i < n) {
                if (s.at(i) == QLatin1Char('\\')) { i += 2; continue; }
                if (s.at(i) == QLatin1Char('"')) { ++i; break; }
                ++i;
            }
        } else {
            while (i < n && s.at(i) != QLatin1Char(',') && s.at(i) != QLatin1Char('}')) ++i;  // 数字/true/null
        }

        int start = k;
        int j = k - 1;
        while (j >= 0 && s.at(j).isSpace()) --j;
        if (j >= 0 && s.at(j) == QLatin1Char(',')) {
            start = j;                               // 前面有别的字段 → 删它尾部的逗号
        } else {
            int t = i;                               // 它是第一个字段 → 删它后面的逗号
            while (t < n && s.at(t).isSpace()) ++t;
            if (t < n && s.at(t) == QLatin1Char(',')) i = t + 1;
        }
        s.remove(start, i - start);
        from = start;
    }
    return s;
}

// 宽松 JSON 解析：平台回包偶尔夹隐藏字符（NUL / BOM / 代理页残留），裸 QJsonDocument::fromJson
// 会把整段判成 null —— 日志里看着是**完全合法的 JSON**，代码却走「非 JSON」分支，重试理由全错。
// 这里先剔 NUL，再截第一个 '{' 到最后一个 '}'，把这几种情况救回来。
// ⚠ 只用于「平台回包解析」，不要拿它做严格校验。
static bool parseJsonObjectLoose(const QString &response, QJsonObject &out)
{
    if (response.isEmpty()) return false;
    QString s = response;
    if (s.contains(QChar(0))) s.remove(QChar(0));          // NUL：qDebug 打出来看不见，fromJson 直接判死
    const int b = s.indexOf(QLatin1Char('{'));
    const int e = s.lastIndexOf(QLatin1Char('}'));
    if (b < 0 || e <= b) return false;                     // HTML / 纯文本网关页
    const QJsonDocument doc = QJsonDocument::fromJson(s.mid(b, e - b + 1).toUtf8());
    if (!doc.isObject()) return false;
    out = doc.object();
    return true;
}

void QQBotClient::filesRegStep(std::shared_ptr<FilesRegJob> job)
{
    if (!clientAlive(this, job->appid)) return;
    const QString url = get_url(job->targetType, job->openid, "files");

    PostAsync(url, job->body, QString(), job->timeoutMs,
        onMedia(this, job->appid, [this, job](const QString &response, QNetworkReply::NetworkError) {
            // 第几次 = 初始次数 - 剩余 + 1
            const int attempt = job->total - job->left + 1;
            // 退避：默认关闭（backoffMs = 0 → 失败立刻重发）。留着这个开关是为了以后想拉开间隔时
            // 只改 backoffMs 一处即可（>0 时按次递增：1.5s→3s→6s→12s）。
            const int waitMs = job->backoffMs > 0 ? (job->backoffMs << qMin(attempt - 1, 4)) : 0;
            // 重试一步：还有次数就再 POST 一次，用尽则把 msg 原样当失败文本交出去
            auto retryOrFail = [this, job, waitMs](const QString &msg) {
                if (job->left <= 1) {
                    job->onDone(msg, 0, job->md5, false, QString());
                    return;
                }
                job->left -= 1;
                if (waitMs > 0) delayOnMedia(waitMs, [this, job]() { filesRegStep(job); });
                else            filesRegStep(job);
            };

            // ⚠ 空 / 非 JSON 以前直接 `onDone(QString(),…)` → 上层拿到空串当正文发 → 被「内容不能为空」吞掉，
            //   用户那边就是「文件没发出来、日志也没有」。这里一律把**原始返回**当失败文本往上传。
            //   这两类属于「网络层没拿到有效响应」，重试有意义（次数 job->total=3）。
            if (response.isEmpty())
                { retryOrFail(QStringLiteral("文件注册无响应（网络超时）")); return; }

            // ⚠⚠ 这里**不能**再用裸 `QJsonDocument::fromJson(response.toUtf8())`：
            //   实测平台返回看着是完整 JSON（`{"message":"富媒体文件上传超时",...}`），却整段判成 null ——
            //   响应里夹了 NUL / BOM 之类的隐藏字符，一行歧义就被判「非 JSON」，
            //   于是永远走不到下面「平台说超时」的分支，重试理由全错。
            //   parseJsonObjectLoose 会先剔掉 NUL、再截第一个 '{' 到最后一个 '}'，能把这几种都救回来。
            QJsonObject r;
            if (!parseJsonObjectLoose(response, r)) {
                retryOrFail(response.left(500));   // 网关/代理回的 HTML 之类
                return;
            }
            const QString fileInfo = r["file_info"].toString();
            if (!fileInfo.isEmpty()) {
                job->onDone(fileInfo, QDateTime::currentSecsSinceEpoch() + r["ttl"].toInt(),
                            job->md5, true, r["raw_url"].toString());
                return;
            }
            // 平台业务错误（**包括「富媒体文件上传超时」**）一律立刻失败交出去，不在 filesRegStep 内部重试：
            // 「超时」交外面的调用方决定是重试还是改走「下载到本地 + 文件上传」（2026-12-28 用户要求）。
            // 注意 response 可能带 "\n[Network Error: 302]" 尾巴，原样传出去由外层判错/记录。
            job->onDone(response, 0, job->md5, false, QString());
        }));
}

// 定义在本文件后段（原远程音频兜底用的通用「URL 下载到临时文件」函数）
static void downloadRemoteAudioToTempAsync(const QString &url, qint64 maxBytes,
                                           std::function<void(const QString &localPath)> onDone);

// uploadRichMedia_url 的异步版：POST /files 注册外链。
// 出参：result = file_info / 平台错误文本；expireTime 由 ttl 推算；md5、outurl 恒空（外链没有 raw_url）。
// ⚠ 失败（含「富媒体文件上传超时」850027 / 40034003）**直接原文返回**，不做本机下载重传：
//   外链注册失败的大多就是链接本身，下载下来重走本地文件上传纯浪费流量（2026-12-28 用户定稿）；
//   上层（mediaChainSegLoop）会把原文发出去。
void QQBotClient::uploadRichMedia_urlAsync(int targetType, const QString &openid, int fileType,
                                           const QString &fileurl, MediaUploadDone onDone)
{
    if (!onDone) return;
    if (!fileurl.startsWith(QLatin1String("http"))) {
        onDone(QStringLiteral("外链格式不支持（必须以 http 开头）"), 0, QString(), false, QString());
        return;
    }
    // ⚠ QQ 自己的「文件接口」地址（api-bot.q.qq.com/v2/users/<openid>/files/...）**必须带 Authorization** 才能下，
    //   交给腾讯服务器去拉 → 它永远拉不到，只会一路回「富媒体文件下载失败 / 上传超时」。
    //   这种情况不进 /files，直接给一句人话。
    if (fileurl.contains(QLatin1String("api-bot.q.qq.com")) && fileurl.contains(QLatin1String("/files"))) {
        onDone(QStringLiteral("这个链接是 QQ 的文件接口地址（需要鉴权），平台下载不了；请先把文件下载到本地再发"),
               0, QString(), false, QString());
        return;
    }

    auto job = std::make_shared<FilesRegJob>();
    job->appid      = m_info->appid_int;
    job->targetType = targetType;
    job->openid     = openid;
    // file_name 与同步版 uploadRichMedia_url 逐字对齐（那边一直带着 "网络文件.bin"，异步版以前漏了）
    job->body       = QJsonObject{{"file_type", fileType}, {"url", fileurl},
                                  {"file_name", QStringLiteral("网络文件.bin")}};
    job->timeoutMs  = 300000;
    job->backoffMs  = 0;
    job->left       = 3;        // 只约束空响应 / 非 JSON 的网络层重试；业务错误（含超时）第 1 次就交出去
    job->total      = 3;
    job->onDone     = onDone;
    filesRegStep(job);
}

// ── 本地文件多分片上传（uploadRichMedia 的异步版）──
struct QQBotClient::RichUploadJob {
    int     appid      = 0;          // ⚠ 按值存下来：回调里靠它反查全局表，绝不回头解引用 this
    int     targetType = 0;
    QString openid;
    QByteArray data;
    QString md5;
    QString uploadId;
    QString finishUrl;
    QList<QByteArray>  chunks;       // 各分片数据（按 parts 顺序切）
    QList<QString>     partUrls;     // 各分片的 presigned_url
    QList<QJsonObject> finishJsons;  // 各分片的 finish 请求体
    MediaUploadDone onDone;
    bool finished = false;           // 保证 onDone 只回调一次
    int  partIdx  = 0;               // 串行推进用（公网分支：put 游标）
    int  finishIdx = 0;              // 串行推进用（finish 游标，内网分支并发 put 完之后用）
    int  pending  = 0;               // 并发计数用（内网分支并发 put）
};

void QQBotClient::richUploadReport(std::shared_ptr<RichUploadJob> job, const QString &result,
                                   qint64 expireTime, bool ok, const QString &outurl)
{
    if (job->finished) return;
    job->finished = true;
    auto cb = job->onDone;
    if (cb) cb(result, expireTime, job->md5, ok, outurl);
}

void QQBotClient::richUploadPrepareDone(std::shared_ptr<RichUploadJob> job, const QString &response)
{
    if (!clientAlive(this, job->appid)) return;
    // ⚠ 空 / 非 JSON 一律把**原始返回**交出去（以前给空串 → 上层当正文发 → 被吞掉，用户什么也看不到）
    if (response.isEmpty()) { richUploadReport(job, QStringLiteral("upload_prepare 无响应（网络超时）"), 0, false, QString()); return; }
    QJsonDocument doc = QJsonDocument::fromJson(response.toUtf8());
    if (doc.isNull())       { richUploadReport(job, response.left(500), 0, false, QString()); return; }
    const QJsonObject r = doc.object();
    job->uploadId = r["upload_id"].toString();
    if (job->uploadId.isEmpty()) { richUploadReport(job, response, 0, false, QString()); return; }   // 错误信息

    // 切分片 + 备好每片的 finish 体（顺序、切片方式与同步版逐个对应）
    int start = 0;
    const QJsonArray parts = r["parts"].toArray();
    for (const QJsonValue &pv : parts) {
        const QJsonObject part = pv.toObject();
        const int blockSizeA = part["block_size"].toString().toInt();
        const QByteArray chunk = job->data.mid(start, blockSizeA);
        start += blockSizeA;
        job->chunks.append(chunk);
        job->partUrls.append(part["presigned_url"].toString());
        QJsonObject finishJson;
        finishJson["upload_id"]  = job->uploadId;
        finishJson["part_index"] = part["index"].toInt();
        finishJson["block_size"] = chunk.size();
        QCryptographicHash chunkMd5(QCryptographicHash::Md5);
        chunkMd5.addData(chunk);
        finishJson["md5"] = QString(chunkMd5.result().toHex());
        job->finishJsons.append(finishJson);
    }
    if (job->chunks.isEmpty()) { richUploadReport(job, QStringLiteral("upload_prepare 未返回分片"), 0, false, QString()); return; }

    if (g_neiw.isEmpty()) {
        // 公网：与同步版一致 —— 逐分片「put → finish」串行推进
        job->partIdx = 0;
        richUploadPutNext(job);
    } else {
        // 内网：与同步版一致 —— 先并发 put 全部分片，全部成功后再并发提交 finish
        job->pending = job->chunks.size();
        for (int i = 0; i < job->chunks.size(); ++i) {
            const QString partUrl = job->partUrls[i];
            const QByteArray chunk = job->chunks[i];
            putRetryAsync(job->appid, this,
                          [this, partUrl, chunk](int timeoutMs, Callback cb) {
                              put2(partUrl, chunk, QStringLiteral("application/octet-stream"), timeoutMs, cb);
                          },
                          [this, job, i](bool putOk) {
                              if (!putOk) {
                                  richUploadReport(job, QStringLiteral("分片%1重试多次失败")
                                                        .arg(job->finishJsons[i]["part_index"].toInt()), 0, false, QString());
                                  return;
                              }
                              if (--job->pending == 0) richUploadFinishAll(job);
                          });
        }
    }
}

// 串行分支：传第 partIdx 片 → 提交它 → 下一片
void QQBotClient::richUploadPutNext(std::shared_ptr<RichUploadJob> job)
{
    if (job->finished) return;
    if (job->partIdx >= job->chunks.size()) { richUploadFinishAll(job); return; }
    const int i = job->partIdx;
    const QString partUrl = job->partUrls[i];
    const QByteArray chunk = job->chunks[i];
    putRetryAsync(job->appid, this,
                  [this, partUrl, chunk](int timeoutMs, Callback cb) {
                      put2(partUrl, chunk, QStringLiteral("application/octet-stream"), timeoutMs, cb);
                  },
                  [this, job, i](bool putOk) {
                      if (!putOk) {
                          richUploadReport(job, QStringLiteral("在上传%1分片时重试多次失败")
                                                .arg(job->finishJsons[i]["part_index"].toInt()), 0, false, QString());
                          return;
                      }
                      PostAsync(job->finishUrl, job->finishJsons[i], QString(), 30000,
                          onMedia(this, job->appid, [this, job, i](const QString &resp, QNetworkReply::NetworkError err) {
                              if (job->finished) return;
                              // 与 richUploadFinishNext 一致：finish 失败就地断掉，别把错误拖到 /files 变成「上传超时」
                              if (err != QNetworkReply::NoError) {
                                  const int partIndex = job->finishJsons[i]["part_index"].toInt();
                                  richUploadReport(job,
                                                   resp.isEmpty()
                                                       ? QStringLiteral("分片%1确认失败（无响应）").arg(partIndex)
                                                       : resp.left(500),
                                                   0, false, QString());
                                  return;
                              }
                              job->partIdx += 1;
                              richUploadPutNext(job);
                          }));
                  });
}

// 所有 put 完成 → **逐片串行**提交 finish → 全部成功后才去 /files 注册
// ⚠ 平台要求 part_index 按顺序确认：上一片 finish 返回之后才能提交下一片。
//   以前这里是 for 循环把全部 finish 一次性 PostAsync 投出去（并发）→ 平台判「顺序错误」。
//   同步版（api2.cpp:399-403）就是逐个 PostSync、等返回再下一个，这里按同样语义改成回调链。
void QQBotClient::richUploadFinishAll(std::shared_ptr<RichUploadJob> job)
{
    if (job->finished) return;
    if (job->finishJsons.isEmpty()) { richUploadFinishAllFiles(job); return; }
    job->finishIdx = 0;
    richUploadFinishNext(job);          // 启动串行链
}

// 提交第 finishIdx 片 → 等它返回 → 再提交下一片；全部完成才进入 /files。
void QQBotClient::richUploadFinishNext(std::shared_ptr<RichUploadJob> job)
{
    if (job->finished) return;
    if (job->finishIdx >= job->finishJsons.size()) { richUploadFinishAllFiles(job); return; }
    const int i = job->finishIdx;
    PostAsync(job->finishUrl, job->finishJsons[i], QString(), 30000,
        onMedia(this, job->appid, [this, job, i](const QString &resp, QNetworkReply::NetworkError err) {
            if (job->finished) return;

            // finish 失败必须在这里断掉：继续走 /files 只会拿到「富媒体文件上传超时」这种查不到根因的错。
            if (err != QNetworkReply::NoError) {
                const int partIndex = job->finishJsons[i]["part_index"].toInt();
                richUploadReport(job,
                                 resp.isEmpty()
                                     ? QStringLiteral("分片%1确认失败（无响应）").arg(partIndex)
                                     : resp.left(500),
                                 0, false, QString());
                return;
            }
            job->finishIdx += 1;
            richUploadFinishNext(job);
        }));
}

void QQBotClient::richUploadFinishAllFiles(std::shared_ptr<RichUploadJob> job)
{
    if (job->finished) return;
    auto fr = std::make_shared<FilesRegJob>();
    fr->appid      = job->appid;
    fr->targetType = job->targetType;
    fr->openid     = job->openid;
    fr->body       = QJsonObject{{"upload_id", job->uploadId}};
    fr->timeoutMs  = 30000;
    fr->left       = 3;
    fr->total      = 3;
    fr->md5        = job->md5;
    fr->onDone     = [this, job](const QString &result, qint64 expire, const QString &, bool ok, const QString &outurl) {
        richUploadReport(job, result, expire, ok, outurl);
    };
    filesRegStep(fr);
}

void QQBotClient::uploadRichMediaAsync(int targetType, const QString &openid, int fileType,
                                       const QByteArray &data, const QString &filename,
                                       MediaUploadDone onDone)
{
    if (!onDone) return;
    const qint64 fileSize = data.size();

    // 2. 计算哈希值 —— upload_prepare 的 md5/sha1/md5_10m 是可选参数，不传也能正常上传，
    //    所以由全局开关 g_upload_calc_hash 控制（默认关）。腾讯并不校验/采信我们传的 md5
    //    （它自己算），小视频也不例外 —— 关着时连整文件 md5 都不算。
    QString md5, sha1, md5_10m;
    if (g_upload_calc_hash) {
        QCryptographicHash md5Hash(QCryptographicHash::Md5);
        md5Hash.addData(data);
        md5 = md5Hash.result().toHex();
        QCryptographicHash sha1Hash(QCryptographicHash::Sha1);
        sha1Hash.addData(data);
        sha1 = sha1Hash.result().toHex();
        QCryptographicHash md5_10mHash(QCryptographicHash::Md5);
        md5_10mHash.addData(data.left(10 * 1024 * 1024));
        md5_10m = md5_10mHash.result().toHex();
    }
    QString name = filename;
    if(name.isEmpty())
        name="文件.bin";
    // 视频分两路（与同步版一致）：≤65M 走快传；>65M 当文件（file_type=4）走分片
    if (fileType == 2) {//60m以下稳定
        if (fileSize <= 65LL * 1024 * 1024) {
            // 快传有概率失败（平台偶发超时/返回异常）→ 失败后自动按「当文件上传」重走一次
            // （file_type=4 走分片上传，跳过本分支，不会递归回快传）
            uploadSmallVideoAsync(targetType, openid, data, name, md5, sha1, md5_10m,
                [this, targetType, openid, data, name, onDone](const QString &result, qint64 expire,
                                                               const QString &outmd5, bool ok,
                                                               const QString &outurl) {
                    if (ok) { onDone(result, expire, outmd5, ok, outurl); return; }
                    uploadRichMediaAsync(targetType, openid, 4, data, name, onDone);
                });
            return;
        }
        fileType = 4;
    }

    // 3. prepare：声明真实大小（有多大传多大）
    QJsonObject prepJson;
    prepJson["file_type"] = fileType;
    prepJson["file_name"] = name;
    prepJson["file_size"] = (qint64)fileSize;
    // 开关关着 → 三个摘要参数整组不传（平台当没给，照常上传）
    if (g_upload_calc_hash) {
        prepJson["md5"]     = md5;
        prepJson["sha1"]    = sha1;
        prepJson["md5_10m"] = md5_10m;
    }

    auto job = std::make_shared<RichUploadJob>();
    job->appid      = m_info->appid_int;
    job->targetType = targetType;
    job->openid     = openid;
    job->data       = data;
    job->md5        = md5;
    job->finishUrl  = get_url(targetType, openid, "upload_part_finish");
    job->onDone     = onDone;

    PostAsync(get_url(targetType, openid, "upload_prepare"), prepJson, QString(), 30000,
        onMedia(this, job->appid, [this, job](const QString &response, QNetworkReply::NetworkError) {
            richUploadPrepareDone(job, response);
        }));
}

// ── ≤80M 视频快传（uploadSmallVideo 的异步版）──
struct QQBotClient::SmallVideoJob {
    int     appid      = 0;          // ⚠ 按值存下来：回调里靠它反查全局表，绝不回头解引用 this
    int     targetType = 0;
    QString openid;
    QByteArray data;
    QString md5;
    QString uploadId;
    QString finishUrl;
    int     partIndex = 0;
    MediaUploadDone onDone;
    bool finished = false;
};

// 入口：prepare 固定申请 1K（返回 1 个分片 + put 链接）→ 整段写入 → 提交 → files 注册
void QQBotClient::uploadSmallVideoAsync(int targetType, const QString &openid, const QByteArray &data,
                                        const QString &filename, const QString &md5, const QString &sha1,
                                        const QString &md5_10m, MediaUploadDone onDone)
{
    if (!onDone) return;

    QJsonObject prepJson;
    prepJson["file_type"] = 2;
    prepJson["file_name"] = filename;
    // ⚠ 必须固定申请 1K（与同步版 uploadSmallVideo 一致）：这样 prepare 只返回 1 个分片 + put 链接，
    //   cos 的 presigned put 实际可传任意大小，整段数据一次 PUT 进去，part_finish 再按真实大小提交。
    //   超过 30M 平台会拆成多片 → 那就被当文件上传处理了；要保留「小视频快传」就必须单片一次传完。
    prepJson["file_size"] = (qint64)1024LL*1024*30;
    // 摘要参数按全局开关传（默认不传）；下面 part_finish 同理，md5 空着就不塞这个字段
    if (g_upload_calc_hash) {
        prepJson["md5"]     = md5;
        prepJson["sha1"]    = sha1;
        prepJson["md5_10m"] = md5_10m;
    }

    auto job = std::make_shared<SmallVideoJob>();
    job->appid      = m_info->appid_int;
    job->targetType = targetType;
    job->openid     = openid;
    job->data       = data;
    job->md5        = md5;
    job->finishUrl  = get_url(targetType, openid, "upload_part_finish");
    job->onDone     = onDone;

    PostAsync(get_url(targetType, openid, "upload_prepare"), prepJson, QString(), 30000,
        onMedia(this, job->appid, [this, job](const QString &response, QNetworkReply::NetworkError) {
            smallVideoPrepareDone(job, response);
        }));
}

void QQBotClient::smallVideoReport(std::shared_ptr<SmallVideoJob> job, const QString &result,
                                   qint64 expireTime, bool ok, const QString &outurl)
{
    if (job->finished) return;
    job->finished = true;
    auto cb = job->onDone;
    if (cb) cb(result, expireTime, job->md5, ok, outurl);
}

void QQBotClient::smallVideoPrepareDone(std::shared_ptr<SmallVideoJob> job, const QString &response)
{
    if (!clientAlive(this, job->appid)) return;
    // 同 richUploadPrepareDone：空 / 非 JSON 也要把原始返回带出去，不能吞成空串
    if (response.isEmpty()) { smallVideoReport(job, QStringLiteral("upload_prepare 无响应（网络超时）"), 0, false, QString()); return; }
    QJsonDocument doc = QJsonDocument::fromJson(response.toUtf8());
    if (doc.isNull())       { smallVideoReport(job, response.left(500), 0, false, QString()); return; }
    const QJsonObject r = doc.object();
    job->uploadId = r["upload_id"].toString();
    if (job->uploadId.isEmpty()) { smallVideoReport(job, response, 0, false, QString()); return; }   // 错误信息

    const QJsonArray parts = r["parts"].toArray();
    if (parts.isEmpty()) { smallVideoReport(job, QStringLiteral("upload_prepare 未返回分片"), 0, false, QString()); return; }
    const QJsonObject part = parts[0].toObject();
    const QString presignedUrl = part["presigned_url"].toString();
    if (presignedUrl.isEmpty()) { smallVideoReport(job, QStringLiteral("upload_prepare 未返回 presigned_url"), 0, false, QString()); return; }
    job->partIndex = part["index"].toInt();

    // 2. 整段视频写入 put 链接（重试 3 次，退避 1s/2s）
    const QByteArray data = job->data;
    putRetryAsync(job->appid, this,
                  [this, presignedUrl, data](int timeoutMs, Callback cb) {
                      put2(presignedUrl, data, QStringLiteral("application/octet-stream"), timeoutMs, cb);
                  },
                  [this, job](bool putOk) {
                      if (!putOk) { smallVideoReport(job, QStringLiteral("put 视频数据失败(重试3次)"), 0, false, QString()); return; }
                      smallVideoSubmit(job);
                  });
}

void QQBotClient::smallVideoSubmit(std::shared_ptr<SmallVideoJob> job)
{
    if (job->finished) return;
    // 3. 按真实数据提交
    QJsonObject finJson;
    finJson["upload_id"]  = job->uploadId;
    finJson["part_index"] = job->partIndex;
    finJson["block_size"] = job->data.size();
    // md5 是「分片摘要」，但腾讯不采信我们给的值（它自己算）→ 开关关着时不传；
    // 空串别硬塞（格式非法），直接省掉这个字段
    if (!job->md5.isEmpty())
        finJson["md5"] = job->md5;
    PostAsync(job->finishUrl, finJson, QString(), 30000,
        onMedia(this, job->appid, [this, job](const QString &, QNetworkReply::NetworkError) {
            auto fr = std::make_shared<FilesRegJob>();
            fr->appid      = job->appid;
            fr->targetType = job->targetType;
            fr->openid     = job->openid;
            fr->body       = QJsonObject{{"upload_id", job->uploadId}};
            fr->timeoutMs  = 30000;
            fr->left       = 3;
            fr->total      = 3;
            fr->md5        = job->md5;
            fr->onDone     = [this, job](const QString &result, qint64 expire, const QString &, bool ok, const QString &outurl) {
                smallVideoReport(job, result, expire, ok, outurl);
            };
            filesRegStep(fr);
        }));
}


void QQBotClient::uploadRichMediaPoolAAsync(int targetType, const QString &openid, int fileType,
                                            const QString &filePath, bool usePool, MediaUploadDone onDone)
{
    if (!onDone) return;

    if (filePath.startsWith(QLatin1String("http"))) {
        uploadRichMedia_urlAsync(targetType, openid, fileType, filePath, onDone);
        return;
    }

    if (!QFileInfo::exists(filePath)) {
        onDone(QStringLiteral("本地文件不存在"), 0, QString(), false, QString());
        return;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        onDone(QStringLiteral("本地文件读取失败"), 0, QString(), false, QString());
        return;
    }
    const QByteArray data = file.readAll();
    file.close();
    const QString filename = QFileInfo(filePath).fileName();
    // 池子只服务图片（fileType==1）；其余走原始分片上传的异步版。
    // ⚠ 旧代码判的是 `targetType != 4` —— targetType 是消息来源（0/1/2/3），恒真，等于没挡。
    if (usePool && fileType == 1) {
        uploadRichMediaPoolAsync(targetType, openid, fileType, data, filename, true, onDone);
        return;
    }

    uploadRichMediaAsync(targetType, openid, fileType, data, filename, onDone);
}

static QString findFfmpegPath()
{
#ifdef Q_OS_WIN
    const QString kExe = QStringLiteral("ffmpeg.exe");
#else
    const QString kExe = QStringLiteral("ffmpeg");
#endif

    // ① 设置里配的目录
    if (!ffmpegdiv.isEmpty()) {
        const QString p = QDir(ffmpegdiv).filePath(kExe);
        if (QFileInfo(p).isFile())
            return p;
    }

    // ② 主程序同目录（AppImage / 安装目录 / exe 旁边）
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.isEmpty()) {
        const QString beside = QDir(appDir).filePath(kExe);
        const QFileInfo bi(beside);
        if (bi.isFile()) {
#ifndef Q_OS_WIN
            if (!bi.isExecutable())
                QFile::setPermissions(beside, bi.permissions()
                                      | QFileDevice::ExeOwner
                                      | QFileDevice::ExeGroup
                                      | QFileDevice::ExeOther);
#endif
            return beside;
        }
    }

    // ③ 交给系统 PATH
    return kExe;
}


static QString audioM4aPathFor(const QString &srcFilePath)
{
    if (srcFilePath.isEmpty()
        || srcFilePath.startsWith(QLatin1String("http"), Qt::CaseInsensitive))
        return {};
    const QFileInfo fi(srcFilePath);
    return fi.absoluteDir().filePath(QStringLiteral("tmp/") + fi.fileName()
                                     + QStringLiteral(".m4a"));
}

// 切段产物（_seg000.m4a …）的目录 —— 与转换产物同一套 tmp/ 规矩（2026-10-31 补）
//   · m4a 本来就在 tmp/ 里（正常情况 = audioM4aPathFor 的转换产物）→ 原地切，段也留在同一个 tmp/
//   · m4a 不在 tmp/ 里（用户直接把一个 **.m4a 当成源** 发过来，压根没有「转换」这一步）→
//     段放 <它所在目录>/tmp/，否则 _seg000.m4a 就堆在用户的音乐目录里（截图那批就是这么来的）
// ⚠ 只认「目录名就是 tmp」这一条：源文件碰巧放在别人的 tmp 目录里也照样原地切，不叠成 tmp/tmp。
static QString audioSegDirFor(const QString &m4aPath)
{
    const QDir dir = QFileInfo(m4aPath).absoluteDir();
    if (dir.dirName().compare(QStringLiteral("tmp"), Qt::CaseInsensitive) == 0)
        return dir.absolutePath();
    return dir.filePath(QStringLiteral("tmp"));
}

QString convertAudioToSilk(const QString &srcFilePath)
{
    if (!QFile::exists(srcFilePath)) {
        //qWarning() << "源文件不存在:" << srcFilePath;
        return {};
    }

    // 去掉“小于1MB直接返回”的捷径（防止视频体积小但无音频的情况）
    // 无论大小，都走转换流程，确保输出格式统一

    QString ffmpegPath = findFfmpegPath();

    // 产物放 <源目录>/tmp/<源名>.m4a（见 audioM4aPathFor 的注释）
    const QString outputFilePath = audioM4aPathFor(srcFilePath);
    if (outputFilePath.isEmpty())          // 非本地文件（http URL）→ 不适用，原样发
        return srcFilePath;

    // ⚠ ffmpeg **不会**自己创建输出目录（实测：`Error opening output nodir/out.m4a:
    //   No such file or directory`，退出码 127，目录也不会被建出来）。少了这句 mkpath，
    //   就会静默走到下面的「exitCode() != 0 → 返回源路径」分支，表现成「音频怎么都压不下来」。
    if (!QDir().mkpath(QFileInfo(outputFilePath).absolutePath())) {
        AppendEventLog("音频转换目录创建失败: " + QFileInfo(outputFilePath).absolutePath());
        return srcFilePath;
    }

    // ① 进程内 DLL（首选）：24kHz / 单声道 / 32kbps AAC —— 与下面 ffmpeg.exe 的参数完全等价。
    //    DLL 里视频轨是整体跳过的（等价 -vn），所以「视频提取音频」也走这条。
    if (QcFfmpeg::load(nullptr)) {
        QString err;
        if (QcFfmpeg::convert(srcFilePath, outputFilePath, 24000, 1, 32, &err))
            return outputFilePath;

        // 「没有音轨」不是错误：按原文件返回（与旧行为一致，免得刷一条假报错）
        if (!err.contains(QStringLiteral("没有可用的音频轨")))
            AppendEventLog("ffmpeg.dll 转换失败:" + err);
        return srcFilePath;
    }

    QStringList ffmpegArgs = {
        "-y",                      // 覆盖输出
        "-i", srcFilePath,         // 输入（支持视频/音频）
        "-map", "0:a:0?",          // 【核心】明确取第一个音频轨，若无音频则跳过不报错
        "-vn",                     // 剔除视频画面
        "-c:a", "aac",             // 音频编码AAC
        "-b:a", "32k",             // 码率
        "-ar", "24000",            // 采样率
        "-ac", "1",                // 单声道
        outputFilePath
    };

    QProcess ffmpeg;
    ffmpeg.start(ffmpegPath, ffmpegArgs);

    if (!ffmpeg.waitForStarted()) {
        AppendEventLog("ffmpeg 启动失败");
        return srcFilePath;
    }

    // ⚠ 2026-10-02：转码现在全靠这一步（不再有进程内兜底），超时给宽一些 ——
    //   超时会被当作「转换失败」按原文件发送，而超长音频原样发大概率被 QQ 的 4:59 上限拒绝。
    if (!ffmpeg.waitForFinished(120000)) {
        AppendEventLog("ffmpeg 超时");
        ffmpeg.kill();
        return srcFilePath;
    }

    // 检查执行结果
    if (ffmpeg.exitCode() != 0) {
        QString err = ffmpeg.readAllStandardError();
        // 如果是“没有音频流”，这不是错误，按原文件返回即可
        if (!err.contains("Output file does not contain any stream")) {
            AppendEventLog("ffmpeg 转换失败:" + err);
        }
        return srcFilePath;
    }

    // 成功且生成文件
    return outputFilePath;
}


static const int AUDIO_SEG_MAX_SEC = 298;

static const qint64 kAudioSkipConvertBytes = 1024 * 1024;


static bool isCompactAudioContainer(const QString &suffix)
{
    static const QStringList kList = {
        QStringLiteral("opus"), QStringLiteral("m4a"), QStringLiteral("amr"),
        QStringLiteral("silk"), QStringLiteral("ogg"), QStringLiteral("aac"),
    };
    return kList.contains(suffix.toLower());
}

// 明确的视频后缀 —— 不可能是纯音频，直接判，连文件都不用打开（省一次 ffmpeg）
static bool hasDefiniteVideoExtension(const QString &suffix)
{
    static const QStringList kList = {
        QStringLiteral("avi"),  QStringLiteral("mkv"),  QStringLiteral("flv"),
        QStringLiteral("webm"), QStringLiteral("ts"),   QStringLiteral("m2ts"),
        QStringLiteral("mts"),  QStringLiteral("wmv"),  QStringLiteral("asf"),
        QStringLiteral("rm"),   QStringLiteral("rmvb"), QStringLiteral("mpg"),
        QStringLiteral("mpeg"), QStringLiteral("vob"),  QStringLiteral("ogv"),
        QStringLiteral("m4v"),  QStringLiteral("f4v"),
    };
    return kList.contains(suffix.toLower());
}

// 一次 `ffmpeg -i` 同时拿到「时长」与「容器里有没有视频轨」—— 两者都在 stderr 的媒体信息里。
// ⚠ 不给输出文件时 ffmpeg 会以非 0 退出，但信息照常打印完，不影响解析。
// 只对「体积够小、后缀又看不出是视频」的文件调用，所以这点进程开销只落在少数路径上。
struct MediaProbe
{
    double durationSec = -1;    // <0 = 未知（调用方按「不超长」处理）
    bool   hasVideo    = false;
};

static MediaProbe probeMediaInfo(const QString &filePath)
{
    MediaProbe info;

    // ① 进程内 DLL：直接读容器，没有进程启动开销（探测本来就只有几十毫秒，
    //    以前 fork 一个 ffmpeg.exe 比真正干活还贵）。
    if (QcFfmpeg::load(nullptr)) {
        const QcFfmpeg::Probe p = QcFfmpeg::probe(filePath);
        if (p.ok) {
            info.durationSec = (p.ms > 0) ? p.ms / 1000.0 : -1.0;
            info.hasVideo    = p.hasVideo;
        }
        return info;      // 读不出来（silk / 损坏文件）→ 照样是「未知」，不必再起 exe
    }

    // ② 没有 DLL → 外部 ffmpeg.exe（老链路，逻辑一个字没动）
    QProcess p;
    p.start(findFfmpegPath(), {"-i", filePath});
    if (!p.waitForStarted())
        return info;
    if (!p.waitForFinished(10000)) {
        p.kill();
        return info;
    }
    const QString err = QString::fromLocal8Bit(p.readAllStandardError());

    static QRegularExpression reDur("Duration:\\s*(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)");
    const auto m = reDur.match(err);
    if (m.hasMatch())
        info.durationSec = m.captured(1).toInt() * 3600
                         + m.captured(2).toInt() * 60
                         + m.captured(3).toDouble();

    // 形如 "  Stream #0:0[0x1](und): Video: h264 (High), yuv420p, ..."
    // （音频轨是 "Audio:"、字幕轨是 "Subtitle:"，不会误命中）
    static QRegularExpression reVid(QStringLiteral("Stream #\\d+:\\d+.*:\\s*Video:"));
    info.hasVideo = reVid.match(err).hasMatch();
    return info;
}

static double probeAudioDurationSec(const QString &filePath);   // 定义在下面，audioCanSendAsIs 要用

// 这个音频是否可以直接原样发送（已是小体积容器，或本身就不大）
// ⚠ 视频例外：视频当音频发时必须先提取音轨转码，哪怕只有几百 KB 也不能原样直传 ——
//   否则发给 file_type=3 的是个视频容器而不是语音。
static bool audioCanSendAsIs(const QString &path)
{
    QString p = path;
    const int cut = p.indexOf(QLatin1Char('?'));   // URL 可能带 query，别把它算进后缀
    if (cut >= 0) p.truncate(cut);
    const QFileInfo fi(p);

    const qint64 sz = fi.size();                   // 不存在 / URL → 0，不会误判成「小」
    if (sz <= 0 || sz >= kAudioSkipConvertBytes)
        return false;                              // 体积偏大 → 交给转换流程决定要不要切段

    // 体积够小（<1MB）才值得往下判：
    //   ① 紧凑容器（opus/m4a/amr/silk/ogg/aac）：体积小不代表时长短（低码率能拖很久），
    //      所以仍然探一次时长，但不必判视频轨 —— 这些容器里不可能有画面
    //   ② 明确的视频后缀：必须先提音轨转码 → 不探内容，直接进转换
    //   ③ 其他（mp3/wav/flac/mp4/mov/3gp…）：探「有没有视频轨」+「有没有超长」
    //      （.mp4/.mov/.3gp 光看后缀分不出音视频，m4a 也是 mp4 容器）
    // ⚠ SILK 是 QQ 自己的语音格式，ffmpeg 完全不认（连时长都读不出来）→ 探了也是白搭
    //   一次进程启动。语音消息本身都很短，直接原样发。
    if (fi.suffix().compare(QLatin1String("silk"), Qt::CaseInsensitive) == 0)
        return true;

    if (isCompactAudioContainer(fi.suffix()))
        return probeAudioDurationSec(p) <= AUDIO_SEG_MAX_SEC;
    if (hasDefiniteVideoExtension(fi.suffix()))
        return false;

    const MediaProbe mi = probeMediaInfo(p);
    return !mi.hasVideo && mi.durationSec <= AUDIO_SEG_MAX_SEC;
}

// 探测媒体时长（秒）；失败返回 -1。用于「转换产物要不要切段」以及上面的超长判断。
static double probeAudioDurationSec(const QString &filePath)
{
    return probeMediaInfo(filePath).durationSec;
}

// 切段后不足 10 秒的尾巴直接丢弃不发（只有最后一段可能偏短，前面几段都是满的 segSec）。
// 探测失败（<=0）时保守保留 —— 宁可多发一段，也别把用户最后那截语音吞掉。
static const int AUDIO_SEG_MIN_SEC = 10;

static QStringList dropShortAudioTail(const QStringList &segs)
{
    if (segs.size() < 2)
        return segs;                        // 只剩一段就没有「尾巴」可言，原样返回
    const double tailSec = probeAudioDurationSec(segs.last());
    if (tailSec <= 0 || tailSec >= AUDIO_SEG_MIN_SEC)
        return segs;

    QStringList out = segs;
    out.removeLast();
    AppendEventLog(QStringLiteral("音频切段：结尾仅 %1 秒（不足 %2 秒），已丢弃不发")
                       .arg(tailSec, 0, 'f', 1).arg(AUDIO_SEG_MIN_SEC));
    return out;
}

// 把 m4a 按 segSec 秒流复制切段（不重编码），段文件名 = 原名去 .m4a + _seg000.m4a ...
// ⚠ tmp/ 目录就是专门放这些产物的：**只要已有 _seg*.m4a 就直接用，绝不再起 ffmpeg，也绝不删**
//   （哪怕只切出 1 段 —— 那也是「整段音频的流复制产物」，直接上传即可；删了下次又要重切一遍）。
// 返回值里已丢掉不足 AUDIO_SEG_MIN_SEC 的结尾段（只有 ≥2 段时才可能丢）。
static QStringList splitM4aSegments(const QString &m4aPath, int segSec)
{
    if (!m4aPath.endsWith(".m4a"))
        return {};                       // 只切转换产物；转换失败兜底的原文件不动
    const QString base = m4aPath.left(m4aPath.size() - 4);
    const QString filter = QFileInfo(base).fileName() + "_seg*.m4a";

    // 段目录 = <m4a 所在目录>/tmp（m4a 自己就在 tmp/ 里时原地切）—— 见 audioSegDirFor
    QDir dir(audioSegDirFor(m4aPath));
    if (!dir.exists() && !QDir().mkpath(dir.absolutePath())) {
        AppendEventLog(QStringLiteral("切段目录创建失败:") + dir.absolutePath());
        return {};
    }
    QStringList out;
    const QStringList exist = dir.entryList(QStringList{filter}, QDir::Files, QDir::Name);
    if (!exist.isEmpty()) {              // 之前切过 → 直接复用产物，不起进程
        for (const QString &f : exist)
            out << dir.filePath(f);
        return dropShortAudioTail(out);  // 复用旧产物时同样丢掉不足 10 秒的尾巴
    }

    // ① 进程内 DLL（首选）：流复制切段，不起进程；段名规则与下面 ffmpeg 完全一致
    //    （<base> 是「去掉最后一级扩展名」的基名，所以 歌曲.mp3.m4a → 歌曲.mp3_seg000.m4a）。
    if (QcFfmpeg::load(nullptr)) {
        QString err;
        const QStringList segs = QcFfmpeg::split(m4aPath, dir.absolutePath(), segSec,
                                                QStringLiteral("m4a"), &err);
        if (segs.isEmpty()) {
            if (!err.isEmpty())
                AppendEventLog("ffmpeg.dll 切段失败:" + err);
            return {};                   // 切不出来 → 调用方按整文件发（与旧行为一致）
        }
        return dropShortAudioTail(segs);
    }

    // ② 没有 DLL → 外部 ffmpeg.exe（老链路）
    QString ffmpegPath = findFfmpegPath();
    QProcess p;
    p.start(ffmpegPath, {
        "-y", "-i", m4aPath,
        "-c", "copy",                    // AAC 直接流复制，秒级完成
        "-f", "segment",
        "-segment_time", QString::number(segSec),
        "-reset_timestamps", "1",
        // ⚠ 输出必须写进段目录（dir），不能再用 base 全路径：base 是源 m4a 的路径，
        //   源在用户目录时会把 _seg000.m4a 直接堆到人家音乐文件夹里
        dir.filePath(QFileInfo(base).fileName() + QStringLiteral("_seg%03d.m4a"))
    });
    if (!p.waitForStarted())
        return {};
    if (!p.waitForFinished(60000)) {
        p.kill();
        return {};
    }
    if (p.exitCode() != 0)
        return {};

    const QStringList files = dir.entryList(QStringList{filter}, QDir::Files, QDir::Name);
    if (files.isEmpty())
        return {};                       // 一段都没切出来（ffmpeg 失败）→ 空表，调用方按整文件发
    for (const QString &f : files)
        out << dir.filePath(f);
    return dropShortAudioTail(out);
}

// ===========================================================================
// ffmpeg 三个链路的**异步回调版** —— 逻辑与上面的同步版逐个对应。
//
// 现在的主路是**进程内 ffmpeg.dll**：阻塞的那一小段被 runOnFfmpegDll 丢到
// QcFfmpeg 的单线程池，跑完再跳回媒体线程 —— 媒体线程仍然零阻塞（和以前
// 起 QProcess 的效果一样，但少了一次进程创建 + 参数解析）。
// DLL 补不下来时才退回 runProcessAsync + 外部 ffmpeg.exe。
// ===========================================================================

// 探测：时长 + 容器里有没有视频轨（同 probeMediaInfo）
static void probeMediaInfoAsync(const QString &filePath, std::function<void(MediaProbe)> onDone)
{
    if (!onDone) return;

    // 退路：解析 `ffmpeg -i` 的 stderr
    auto viaExe = [filePath, onDone]() {
        runProcessAsync(findFfmpegPath(), {"-i", filePath}, 10000,
            [onDone](int, const QByteArray &errBytes, bool) {
                MediaProbe info;
                const QString err = QString::fromLocal8Bit(errBytes);
                static QRegularExpression reDur("Duration:\\s*(\\d+):(\\d+):(\\d+(?:\\.\\d+)?)");
                const auto m = reDur.match(err);
                if (m.hasMatch())
                    info.durationSec = m.captured(1).toInt() * 3600
                                     + m.captured(2).toInt() * 60
                                     + m.captured(3).toDouble();
                // 形如 "  Stream #0:0[0x1](und): Video: h264 (High), yuv420p, ..."
                // （音频轨是 "Audio:"、字幕轨是 "Subtitle:"，不会误命中）
                static QRegularExpression reVid(QStringLiteral("Stream #\\d+:\\d+.*:\\s*Video:"));
                info.hasVideo = reVid.match(err).hasMatch();
                onDone(info);
            });
    };

    auto out = std::make_shared<MediaProbe>();
    runOnFfmpegDll(
        [filePath, out]() {
            const QcFfmpeg::Probe p = QcFfmpeg::probe(filePath);
            if (!p.ok) return;                       // 读不出来 → 保持「未知（-1）」
            out->durationSec = (p.ms > 0) ? p.ms / 1000.0 : -1.0;
            out->hasVideo    = p.hasVideo;
        },
        [out, onDone]() { onDone(*out); },
        viaExe);
}

// 探测媒体时长（秒）；失败返回 -1（同 probeAudioDurationSec）
static void probeAudioDurationSecAsync(const QString &filePath, std::function<void(double)> onDone)
{
    probeMediaInfoAsync(filePath, [onDone](MediaProbe mi) { onDone(mi.durationSec); });
}

// 这个音频能否原样发送（同 audioCanSendAsIs）。
// 能一眼判定的分支（体积不合适 / silk / 明确视频后缀）直接同步回调，不白起一次 ffmpeg 进程。
static void audioCanSendAsIsAsync(const QString &path, std::function<void(bool)> onDone)
{
    QString p = path;
    const int cut = p.indexOf(QLatin1Char('?'));   // URL 可能带 query，别把它算进后缀
    if (cut >= 0) p.truncate(cut);
    const QFileInfo fi(p);

    const qint64 sz = fi.size();                   // 不存在 / URL → 0，不会误判成「小」
    if (sz <= 0 || sz >= kAudioSkipConvertBytes) { onDone(false); return; }

    // SILK 是 QQ 自己的语音格式，ffmpeg 完全不认（连时长都读不出来）→ 直接原样发
    if (fi.suffix().compare(QLatin1String("silk"), Qt::CaseInsensitive) == 0) { onDone(true); return; }

    if (isCompactAudioContainer(fi.suffix())) {
        // 紧凑容器里不可能有画面，只判时长（低码率小体积也能拖很久）
        probeAudioDurationSecAsync(p, [onDone](double sec) { onDone(sec <= AUDIO_SEG_MAX_SEC); });
        return;
    }
    if (hasDefiniteVideoExtension(fi.suffix())) { onDone(false); return; }   // 视频当音频发必须先转码

    probeMediaInfoAsync(p, [onDone](MediaProbe mi) {
        onDone(!mi.hasVideo && mi.durationSec <= AUDIO_SEG_MAX_SEC);
    });
}

// 转成 32k 单声道 m4a（同 convertAudioToSilk）；失败/超时一律回调「源路径本身」，不把路径改坏
static void convertAudioToSilkAsync(const QString &srcFilePath, std::function<void(QString)> onDone)
{
    if (!onDone) return;
    if (!QFile::exists(srcFilePath)) { onDone(QString()); return; }

    const QString outputFilePath = audioM4aPathFor(srcFilePath);
    if (outputFilePath.isEmpty()) { onDone(srcFilePath); return; }   // 非本地文件（http URL）→ 不适用

    // ⚠ ffmpeg 不会自己创建输出目录（退出码 127），少了这句会静默走到「失败 → 原样发」
    if (!QDir().mkpath(QFileInfo(outputFilePath).absolutePath())) {
        AppendEventLog("音频转换目录创建失败: " + QFileInfo(outputFilePath).absolutePath());
        onDone(srcFilePath);
        return;
    }

    // 退路：外部 ffmpeg.exe（DLL 缺失且补包失败时才走）
    auto viaExe = [srcFilePath, outputFilePath, onDone]() {
        const QString ffmpegPath = findFfmpegPath();
        QStringList ffmpegArgs = {
            "-y",                      // 覆盖输出
            "-i", srcFilePath,         // 输入（支持视频/音频）
            "-map", "0:a:0?",          // 明确取第一个音频轨，若无音频则跳过不报错
            "-vn",                     // 剔除视频画面
            "-c:a", "aac",
            "-b:a", "32k",
            "-ar", "24000",
            "-ac", "1",
            outputFilePath
        };

        runProcessAsync(ffmpegPath, ffmpegArgs, 120000,
            [srcFilePath, outputFilePath, onDone](int code, const QByteArray &errBytes, bool timedOut) {
                if (timedOut) { AppendEventLog("ffmpeg 超时"); onDone(srcFilePath); return; }
                if (code < 0) { AppendEventLog("ffmpeg 启动失败"); onDone(srcFilePath); return; }
                if (code != 0) {
                    const QString err = QString::fromLocal8Bit(errBytes);
                    // 「没有音频流」不算错误：按原文件返回即可
                    if (!err.contains("Output file does not contain any stream"))
                        AppendEventLog("ffmpeg 转换失败:" + err);
                    onDone(srcFilePath);
                    return;
                }
                onDone(outputFilePath);
            });
    };

    auto okFlag  = std::make_shared<bool>(false);
    auto errText = std::make_shared<QString>();

    runOnFfmpegDll(
        [srcFilePath, outputFilePath, okFlag, errText]() {
            QString e;
            if (QcFfmpeg::convert(srcFilePath, outputFilePath, 24000, 1, 32, &e)) {
                *okFlag = true;
            } else {
                *errText = e;
            }
        },
        [srcFilePath, outputFilePath, okFlag, errText, onDone]() {
            if (*okFlag) { onDone(outputFilePath); return; }
            if (!errText->contains(QStringLiteral("没有可用的音频轨")))
                AppendEventLog("ffmpeg.dll 转换失败:" + *errText);
            onDone(srcFilePath);
        },
        viaExe);
}

// 同 dropShortAudioTail，但时长探测走异步（回调落在媒体线程）
static void dropShortAudioTailAsync(const QStringList &segs, std::function<void(QStringList)> onDone)
{
    if (segs.size() < 2) { onDone(segs); return; }     // 只剩一段 → 没有尾巴可丢
    probeAudioDurationSecAsync(segs.last(), [segs, onDone](double tailSec) {
        if (tailSec <= 0 || tailSec >= AUDIO_SEG_MIN_SEC) { onDone(segs); return; }

        QStringList out = segs;
        out.removeLast();
        AppendEventLog(QStringLiteral("音频切段：结尾仅 %1 秒（不足 %2 秒），已丢弃不发")
                           .arg(tailSec, 0, 'f', 1).arg(AUDIO_SEG_MIN_SEC));
        onDone(out);
    });
}

// 把 m4a 按 segSec 秒流复制切段（同 splitM4aSegments）；已有同名段文件直接复用，不起进程、也不删
// 返回值里已丢掉不足 AUDIO_SEG_MIN_SEC 的结尾段
static void splitM4aSegmentsAsync(const QString &m4aPath, int segSec, std::function<void(QStringList)> onDone)
{
    if (!m4aPath.endsWith(".m4a")) { onDone(QStringList()); return; }   // 只切转换产物
    const QString base = m4aPath.left(m4aPath.size() - 4);
    const QString filter = QFileInfo(base).fileName() + "_seg*.m4a";

    // 段目录 = <m4a 所在目录>/tmp（m4a 自己就在 tmp/ 里时原地切）—— 见 audioSegDirFor
    const QString segDir = audioSegDirFor(m4aPath);
    if (!QDir(segDir).exists() && !QDir().mkpath(segDir)) {
        AppendEventLog(QStringLiteral("切段目录创建失败:") + segDir);
        onDone(QStringList());
        return;
    }

    {
        QDir dir(segDir);
        const QStringList exist = dir.entryList(QStringList{filter}, QDir::Files, QDir::Name);
        if (!exist.isEmpty()) {                    // 之前切过 → 直接复用产物（tmp/ 就是放这个的）
            QStringList out;
            for (const QString &f : exist) out << dir.filePath(f);
            dropShortAudioTailAsync(out, onDone);
            return;
        }
    }

    // 退路：外部 ffmpeg.exe（DLL 缺失且补包失败时才走）
    auto viaExe = [m4aPath, base, filter, segDir, segSec, onDone]() {
        runProcessAsync(findFfmpegPath(),
            { "-y", "-i", m4aPath,
              "-c", "copy",                            // AAC 直接流复制，秒级完成
              "-f", "segment",
              "-segment_time", QString::number(segSec),
              "-reset_timestamps", "1",
              // ⚠ 必须写进段目录：base 是源 m4a 的全路径，源在用户目录时会堆到人家音乐文件夹里
              QDir(segDir).filePath(QFileInfo(base).fileName() + QStringLiteral("_seg%03d.m4a")) },
            60000,
            [segDir, filter, onDone](int code, const QByteArray &, bool timedOut) {
                if (timedOut || code != 0) { onDone(QStringList()); return; }
                QDir d(segDir);
                const QStringList files = d.entryList(QStringList{filter}, QDir::Files, QDir::Name);
                if (files.isEmpty()) { onDone(QStringList()); return; }   // 一段都没切出来 → 按整文件发
                QStringList out;
                for (const QString &f : files) out << d.filePath(f);
                dropShortAudioTailAsync(out, onDone);
            });
    };

    auto segs    = std::make_shared<QStringList>();
    auto errText = std::make_shared<QString>();

    runOnFfmpegDll(
        [m4aPath, segDir, segSec, segs, errText]() {
            QString e;
            *segs = QcFfmpeg::split(m4aPath, segDir, segSec,
                                    QStringLiteral("m4a"), &e);
            *errText = e;
        },
        [segs, errText, onDone]() {
            if (segs->isEmpty()) {
                if (!errText->isEmpty())
                    AppendEventLog("ffmpeg.dll 切段失败:" + *errText);
                onDone(QStringList());              // 切不出来 → 调用方按整文件发
                return;
            }
            dropShortAudioTailAsync(*segs, onDone);
        },
        viaExe);
}

// 远程音频（URL 直传被平台按时长拒绝时）允许下载到本地的体积上限
static const qint64 kRemoteAudioMaxBytes = 50LL * 1024 * 1024;   // 50MB

// 异步下载远程文件到本机临时目录，完成后回调本地路径（超限 / 失败回调空串）。
//   · 边下边判体积：Content-Length 或已收字节一旦超过 maxBytes 立刻中止，
//     **不落盘**（满足「先检查文件大小，超 50MB 就不下载」）
//   · 文件名 = qiancao_remote_<url 的 md5 前 16 位><后缀>：同一 URL 复用同一份，
//     顺带复用它转好的 .m4a 与已切好的分段，不会每次重下重转
//   · 不阻塞调用线程：下载在 NetManager 网络线程，落盘在回调线程（线程池）
static void downloadRemoteAudioToTempAsync(const QString &url, qint64 maxBytes,
                                           std::function<void(const QString &localPath)> onDone)
{
    // 走 NetManager 的连接池（原地 new QNAM + QEventLoop 会让 reply->deleteLater()
    // 永远等不到事件循环去处理，每下漏一份）。
    NetManager::instance()->downloadAsync(
        url, maxBytes, 120000,
        [url, maxBytes, onDone](const QByteArray &data, bool tooBig, QNetworkReply::NetworkError) {
            if (tooBig) {
                AppendEventLog(QStringLiteral("远程文件超过大小上限（%1MB），放弃下载：")
                               .arg(maxBytes / 1024 / 1024) + url);
                onDone(QString());
                return;
            }
            if (data.isEmpty()) {
                AppendEventLog(QStringLiteral("远程文件下载失败：") + url);
                onDone(QString());
                return;
            }

            // 后缀沿用 URL 上的（ffmpeg 主要看内容，这只是让产物名好认一点）
            QString suffix;
            const QString pathPart = QUrl(url).path();
            const int dot = pathPart.lastIndexOf(QLatin1Char('.'));
            if (dot >= 0 && pathPart.size() - dot <= 6) {
                const QString s = pathPart.mid(dot + 1).toLower();
                if (s.size() >= 2 && s.size() <= 5
                    && QRegularExpression(QStringLiteral("^[a-z0-9]+$")).match(s).hasMatch())
                    suffix = QStringLiteral(".") + s;
            }

            const QString hash = QString::fromLatin1(
                QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex().left(16));
            const QString localPath = QDir(QDir::tempPath())
                .filePath(QStringLiteral("qiancao_remote_") + hash + suffix);

            QFile f(localPath);
            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                AppendEventLog(QStringLiteral("远程音频落盘失败：") + localPath);
                onDone(QString());
                return;
            }
            f.write(data);
            f.close();
            onDone(localPath);
        });
}

// ===========================================================================
// 媒体标签异步链 —— sendOneMedia 的纯回调版
// ---------------------------------------------------------------------------
// 与同步版 sendOneMedia 逐段对应，区别只在「等待」全部换成回调：
//   md5/缓存 →（音频）ffmpeg 探测/转码/切段 → 上传 → send_Media，逐条标签推进。
// 这里面**没有任何阻塞点、也不新建线程**：ffmpeg 走 QProcess 的进程退出回调，
// 上传走 PostAsync/put2，延时的重试走 QTimer。
//
// 线程：链条每跨一步都经 onMedia() 回到媒体线程，所以下面的状态只在一条线程上读写，
//       不需要加锁；调用方线程在第一行就返回了。
// 顺序：与同步版一致 —— 标签从后往前处理（这样从 text 里删标签不会影响前面的索引）。
// ---------------------------------------------------------------------------
// 媒体上传缓存 —— 键固定是 "<mediaType>_<源文件md5>"，值 = **裸 file_info 列表**：
//       "<过期秒>||||<file_info1>||<file_info2>||<file_info3>"
//   · 单文件 / 切完只剩一段 → 只有 1 条；音频超长切成 N 段 → N 条
//     （一条 file_info 装不下整段音频，所以逐段存、命中时逐段重发）
//   · 过期时间统一挂在最前面（与本库其它缓存的 "时间||||值" 惯例一致）
//   兼容旧值：早期版本存的是 "[<类型>,path=<file_info>,md5=<md5>,Time=<过期秒>]" 整串，
//   过期时间藏在 ",Time=" 里、file_info 得靠 path= 抠 —— 老库里就是这种，读取侧一并认。
// 读取：返回「未过期、可直接喂 send_Media 的裸 file_info」列表；空 = 没缓存 / 已过期 / 认不出。
// ---------------------------------------------------------------------------
static QStringList mediaCachedInfos(const QString &cached)
{
    if (cached.isEmpty()) return QStringList();
    const qint64 now = QDateTime::currentSecsSinceEpoch();

    // ① 现行格式：过期秒在前，"||||" 之后是 "||" 分隔的裸 file_info 列表
    const int sepIdx = cached.indexOf(QStringLiteral("||||"));
    if (sepIdx > 0) {
        bool okNum = false;
        const qint64 expire = cached.left(sepIdx).trimmed().toLongLong(&okNum);
        if (okNum) {
            if (now >= expire) return QStringList();
            return cached.mid(sepIdx + 4).split(QStringLiteral("||"), Qt::SkipEmptyParts);
        }
    }

    // ② 历史格式（旧版本写进库的值）
    if (cached.startsWith(QLatin1Char('['))) {
        const int timeIdx = cached.lastIndexOf(QStringLiteral(",Time="));
        if (timeIdx != -1) {
            // ⚠ 缓存串末尾还有个 ']'，toLongLong() 要求整串都是数字，带 ']' 会整体转换失败返回 0
            QString expireStr = cached.mid(timeIdx + 6);
            const int rbIdx = expireStr.indexOf(QLatin1Char(']'));
            if (rbIdx >= 0) expireStr.truncate(rbIdx);
            bool okNum = false;
            const qint64 expire = expireStr.trimmed().toLongLong(&okNum);
            if (!okNum || now >= expire) return QStringList();
        }
        // 抠出 <file_info>：",md5=" 是包装串自己加的，md5 是十六进制、不会跟它自己撞
        const int pIdx = cached.indexOf(QStringLiteral("path="));
        if (pIdx < 0) return QStringList();
        int end = cached.lastIndexOf(QStringLiteral(",md5="));
        if (end <= pIdx) end = cached.lastIndexOf(QLatin1Char(']'));
        if (end <= pIdx) return QStringList();
        return QStringList{ cached.mid(pIdx + 5, end - pIdx - 5) };
    }

    // ③ 认不出：与旧代码的兜底一致，原样当命中
    return QStringList{ cached };
}

// 写入媒体上传缓存（各段全部处理完、收尾时调一次）
//   · 1 条（整文件 / 单段）与 N 条（真多段）同一个格式，读取侧按 "||" 拆开逐条重发
//   · 有段失败 → 不写（免得把半截音频缓存下来）
//   · expire<=0（平台没给 ttl）→ 不写（写了也立刻判过期）
// ⚠ key 必须以 appid 开头（2026-10-21）：
//   上传接口返回的 <file_info> 是**跟着上传它的机器人账号走的** —— 里面嵌着该 appid 的
//   file_uuid / file_id / 权限串，拿去给另一个 appid 发，平台直接判无效（表现：发送失败、
//   卡住、或者被当成非法文件）。同一份本地文件在 A 号传过，B 号绝对不能复用这条缓存。
//   所以库里所有上传缓存的键统一是 "<appid>:<类型>_<文件指纹>"，缺了 appid 就是跨号串号。
static void putMediaUploadCache(const QString &appid, const QString &mediaType, const QString &fileFp,
                                const QStringList &infos, qint64 expire, bool allOk)
{
    if (!cache_db || fileFp.isEmpty() || !allOk || infos.isEmpty() || expire <= 0) return;
    // key 只留**路径**，把 size|mtime 挪进值里（见 splitFileFp）——
    // 覆盖式写同名文件的插件以前每条消息都造一个新 key，一天能把 MemKV 顶到 10 万条上限。
    QString ck, ver;
    splitFileFp(fileFp, ck, ver);
    if (isEphemeralMediaPath(ck)) return;    // tmp/ 下的临时产物：只上传、不缓存（见该函数说明）
    const QString key = appid + QLatin1Char(':') + mediaType + QLatin1Char('_') + ck;
    putPayloadCache(key, infos.join(QStringLiteral("||")), expire, ver);
}

// 按「现成的 key」写一条媒体缓存（载荷 = "info1||info2||…"）。
// 给 plugin: 键用 —— 插件自己命名（appid:plugin:名字），跟文件指纹无关，所以要能指定 key。
// 条件与 putMediaUploadCache 完全一致：有段失败 / 没 ttl / 没内容一律不写。
//   ver 非空时按版本校验（本地文件路径缓存用，见 splitFileFp）。
static void putMediaCacheRaw(const QString &key, const QStringList &infos, qint64 expire, bool allOk,
                             const QString &ver = QString())
{
    if (!cache_db || key.isEmpty() || !allOk || infos.isEmpty() || expire <= 0) return;
    putPayloadCache(key, infos.join(QStringLiteral("||")), expire, ver);
}

// 复制一份 ctx 但**去掉回调**。
// ⚠ 只有「本次发送的最后一条消息」才允许带回调：send_Media 每发一条（每个分段）都会在 HTTP
//   回调里触发一次 ctx.cb，4 段音频就把调用方回调 4 次 —— 插件/Python 那边每收到一次都会当成
//   「这一轮发完了」而继续下一步（甚至再发一轮），于是表现为「一直循环重复发这 4 个片段」。
//   契约见 send_messagesAsync 的注释：每条路径必须把 ctx.cb 触发**恰好一次**。
//   中间分段用这个版本：日志照记（pname/jsonString/openid 都保留），只是不回调。
static MessageLogContext ctxNoCb(const MessageLogContext &c)
{
    MessageLogContext r = c;
    r.cb = nullptr;
    return r;
}

// ===========================================================================
struct MediaTagMatch {              // 与 sendOneMedia 内部的 MatchInfo 同构
    int     start  = 0;
    int     length = 0;
    QString type;                   // "f"/"a"/"v"/"flie"…
    QString params;
};

// 单条标签的处理状态
struct QQBotClient::MediaTagCtx {
    QString     mediaType;          // file / audio / video
    int         fileType = 1;       // 1图片 2视频 3音频 4文件（本链只可能出现 2/3/4）
    QString     srcPath;            // 原始 path（或 URL）；产物路径一律由它推导
    QString     filePath;           // 会被替换成产物路径
    QString     m4aPath;
    QString     fileFp;
    QStringList audioSegs;          // 音频超长切段列表；空 = 单文件直传
    QStringList cachedInfos;        // 缓存命中的整串列表（1 条 = 整文件/单段；N 条 = 切好的多段）
    QStringList segInfos;           // 本次各段上传成功的整串 —— 全部段处理完时一次性写缓存
    QString     pluginCacheKey;     // 非空 = 插件命名的缓存 key（appid:plugin:名字），写完 file_info 后一起落库
    qint64      segExpire = 0;      // 多段缓存的统一过期时间（各段取最小）
    bool        segAllOk = true;    // 各段是否全部上传成功（有失败就不写缓存）
    bool        needUpload = true;
    bool        uploadStarted = false;  // 「上传 + 发送」只允许进入一次（任何回调重复触发都挡住）
    bool        fallbackDone  = false;  // 远程音频超时长的兜底链只允许走一次
    bool        done = false;       // 这条标签是否已收尾（防重复摘标签 / 重复推进）
};

// 整条链的状态
struct QQBotClient::MediaSendChain {
    int                  appid = 0;  // ⚠ 按值存下来：回调里靠它反查全局表，绝不回头解引用 this
    // 上传缓存 key 的账号前缀，**与图片/插件链路同一个来源**（AccountInfo::appid 字符串）。
    // 必须按值存：回调里不能解引用 this。用它拼 key 而不是 QString::number(appid)，
    // 是为了让「文字链路的 imageA_/imageB_/plugin:」和「媒体链路的 <类型>_/plugin:」
    // 永远落在同一套前缀上 —— 否则 appid 字符串一旦与 appid_int 的十进制写法不一致
    // （例如添加账号时末尾混进空白，addaccountdialog 未 trim），同一份文件会在两条路上
    // 各存一份缓存、永远互不命中。
    QString              appidStr;
    std::function<void(const QString &, const QString &)> onDone;
    QString              text;      // 逐条摘掉媒体标签后的文本
    QList<MediaTagMatch> matches;
    int                  idx = 0;   // 从 matches.size()-1 往前
    QString              response;  // 最终返回给调用方（= 最后一条标签的 send_Media 返回）
    int                  type = 0;
    QString              openid, pname, msgid;
    qint64               now_us = 0;
    int                  is_wakeup = 0;
    bool mode = false, noref = false;
    int                  sendType = 0;
    MessageLogContext    ctx;
    bool                 finished = false;
    // 摘掉全部媒体标签后**还有正文**吗（入口处一次性算好）。
    // 它决定「调用方回调 (ctx.cb) 归谁」：
    //   true  —— 正文+媒体混发（2026-10-31 起是**正常路径**，正文与媒体并行发出）：媒体一律不带回调，
    //            cb 归**正文**那次 send_messages*，即「回调只报正文是否成功，文件的成败不影响」(2026-10-20 拍板)
    //   false —— 纯媒体：cb 仍挂在最后一段媒体的 send_Media 上（与原来一致，时序 = 真发出去才回）
    // 另：true 时 send_Media 一律带 multiPart —— 正文可能抢先占了「250 = 已处理」，不绕过就会被 noref 吞掉。
    bool                 hasText = false;
};

// 分段发送的推进状态（音频切段 / 远程音频兜底 共用）
struct QQBotClient::MediaSegJob {
    QStringList paths;
    int         idx = 0;
};

// 一条标签处理完：从待发文本里摘掉它 → 推进到下一条（全部处理完则收尾回调）
void QQBotClient::mediaChainFinishTag(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc)
{
    if (!tc || tc->done) return;
    tc->done = true;
    if (st->idx >= 0 && st->idx < st->matches.size()) {
        const MediaTagMatch &m = st->matches[st->idx];
        st->text.remove(m.start, m.length);
    }
    st->idx -= 1;
    mediaChainStep(st);
}

// 处理第 st->idx 条标签
void QQBotClient::mediaChainStep(std::shared_ptr<MediaSendChain> st)
{
    if (!clientAlive(this, st->appid)) return;

    // ── 全部标签处理完 → 收尾 ──
    if (st->idx < 0) {
        if (st->finished) return;
        st->finished = true;
        auto cb = st->onDone;
        st->onDone = nullptr;
        // 收尾回调：只有「摘完标签还剩正文」才调（纯媒体由 send_Media 的回包触发 cb，这里不能重复调）。
        // 2026-10-31 起正文已经**并行**发掉了（sendMessagesAsyncCore 末尾），调用方传进来的 onDone
        // 是个空壳 —— 这里纯属兜底/兼容：谁传了真回调，照样按老语义把「剩余正文 + 最后一次响应」给它。
        if (cb && st->hasText) cb(st->text, st->response);
        return;
    }

    const MediaTagMatch m = st->matches[st->idx];

    // 规范化类型
    QString mediaType;
    if (m.type == QStringLiteral("f") || m.type == QStringLiteral("file") || m.type == QStringLiteral("flie")) mediaType = QStringLiteral("file");
    else if (m.type == QStringLiteral("a") || m.type == QStringLiteral("audio")) mediaType = QStringLiteral("audio");
    else if (m.type == QStringLiteral("v") || m.type == QStringLiteral("video")) mediaType = QStringLiteral("video");
    else {                                   // 认不出的类型：直接摘掉，推进
        st->text.remove(m.start, m.length);
        st->idx -= 1;
        mediaChainStep(st);
        return;
    }

    static QRegularExpression pathRe(R"(path\s*=\s*([^,\]]+))");
    static QRegularExpression urlRe(R"(url\s*=\s*([^,\]]+))");
    QString pathArg = pathRe.match(m.params).captured(1).trimmed();
    const QString urlArg = urlRe.match(m.params).captured(1).trimmed();

    if (pathArg.isEmpty() && urlArg.isEmpty()) {   // 既没路径也没 URL：摘掉标签，推进
        st->text.remove(m.start, m.length);
        st->idx -= 1;
        mediaChainStep(st);
        return;
    }
    if (!urlArg.isEmpty() && urlArg.startsWith(QStringLiteral("http"))) pathArg = urlArg;

    auto tc = std::make_shared<MediaTagCtx>();
    tc->mediaType = mediaType;
    tc->fileType  = (mediaType == "video") ? 2 : (mediaType == QStringLiteral("audio")) ? 3 : 4;
    tc->srcPath   = pathArg;
    tc->filePath  = pathArg;

    // ── plugin: 键（语音 / 视频 / 文件 与图片共用同一套「裸 file_info」缓存）──
    //   path=plugin:名字          → 纯读缓存（1 条 = 整文件/单段，N 条 = 上次切好的多段）
    //   path=plugin:名字|本地路径  → 用这个本地路径上传，成功后覆盖缓存
    // 缓存值是裸 file_info，跟着上传它的账号走 → key 里必须带 appid（同 putMediaUploadCache 的注释）
    {
        QString pluginName, pluginLocal;
        if (parsePluginImageTag(pathArg, &pluginName, &pluginLocal)) {
            tc->pluginCacheKey = st->appidStr + QStringLiteral(":plugin:") + pluginName;
            if (pluginLocal.isEmpty()) {
                tc->cachedInfos = cachedMediaInfosIfFresh(tc->pluginCacheKey);
                if (!tc->cachedInfos.isEmpty()) {
                    tc->needUpload = false;
                    mediaChainUploadAndSend(st, tc);       // 命中 → 逐条原样重发（可能多段）
                    return;
                }
                // 没有缓存又没有本地文件可传 → 摘掉标签跳过（别把 "plugin:名字" 当路径去撞）
                st->text.remove(m.start, m.length);
                st->idx -= 1;
                mediaChainStep(st);
                return;
            }
            tc->srcPath  = pluginLocal;                    // 写法②：用插件给的本地路径
            tc->filePath = pluginLocal;
        }
    }

    // ── 本地文件：md5 + 查上传缓存（命中就不用再传了）──
    //    外链（http）没有本地文件可算 md5，用 **URL 自身的 md5** 当缓存键 —— 同一首歌（点歌插件
    //    发的外链）再发一次就直接重放上次上传好的分段，不用再走「注册外链 → 40093013 → 下载 →
    //    转码 → 切段 → 逐段上传」整条兜底链（那条链慢到调用方会超时重试，表现得像"循环重复发"）。
    if (!tc->filePath.startsWith("http")) {
        int w = 0, h = 0;
        calculateFileMD5AndSize(tc->filePath, tc->fileFp, w, h);
    } else {
        tc->fileFp = QString::fromLatin1(
            QCryptographicHash::hash(tc->filePath.toUtf8(), QCryptographicHash::Md5).toHex());
    }
    // 缓存检查（纯读一次；过期就当未命中，不删 —— 见 cachedValueIfFresh）
    // ⚠ plugin 写法②（带路径）= 插件要求「用这个新文件覆盖」→ 跳过指纹缓存，一定重传
    // ⚠ key 只带路径（外链是 URL 的 md5，splitFileFp 原样放行），指纹在值里校验：
    //   覆盖式改写同一个文件不会再多造 key，版本对不上照样重传。
    if (tc->pluginCacheKey.isEmpty() && cache_db && !tc->fileFp.isEmpty()) {
        // ⚠ 带账号：<file_info> 跟着上传它的机器人走，跨号复用必失效（见 putMediaUploadCache 注释）
        QString ck, cver;
        splitFileFp(tc->fileFp, ck, cver);
        const QString cacheKey = st->appidStr + QLatin1Char(':') + mediaType + QLatin1Char('_') + ck;
        // 命中可能是 1 条（整文件/单段），也可能是切好的 N 段（见 mediaCachedInfos）
        tc->cachedInfos = mediaCachedInfos(cachedValueIfFreshVer(cacheKey, cver));

        if (!tc->cachedInfos.isEmpty())
            tc->needUpload = false;
    }
    // ── 本地音频：探测 →（必要时）转码 →（超长）切段 → 上传 ──
    // 对应同步版的 sendAsIs 判断 + 「先试切段、否则转码、再判超长」三连
    if (tc->needUpload && tc->fileType == 3 && !tc->srcPath.startsWith("http")) {
        const QString srcPath = tc->srcPath;
        tc->m4aPath = audioM4aPathFor(srcPath);
        if (!tc->m4aPath.isEmpty() && QFile::exists(tc->m4aPath))
            tc->filePath = tc->m4aPath;          // 上次转好的产物还在 → 直接复用

        audioCanSendAsIsAsync(tc->filePath, [this, st, tc, srcPath](bool sendAsIs) {
            if (!clientAlive(this, st->appid)) return;
            if (sendAsIs) { mediaChainUploadAndSend(st, tc); return; }   // 小体积容器/短视频 → 原样发

            // 时长探完：超长就切段（切不出多段则按单文件发）
            auto probeThenSplit = [this, st, tc](QStringList segs) {
                tc->audioSegs = segs;
                mediaChainUploadAndSend(st, tc);
            };
            // 判超长 → 超了再切段
            auto probeStep = [this, st, tc, probeThenSplit]() {
                probeAudioDurationSecAsync(tc->filePath, [this, st, tc, probeThenSplit](double d) {
                    if (!clientAlive(this, st->appid)) return;
                    if (d > AUDIO_SEG_MAX_SEC)
                        splitM4aSegmentsAsync(tc->filePath, AUDIO_SEG_MAX_SEC, probeThenSplit);
                    else
                        probeThenSplit(QStringList());       // 没超长 → 单文件直传
                });
            };
            auto convertStep = [this, st, tc, srcPath, probeStep]() {
                // ① 已经是 .m4a（多半就是上次转好的产物）→ 先试流复制切段（无损、秒级）
                if (tc->audioSegs.isEmpty() && tc->filePath.endsWith(QStringLiteral(".m4a"), Qt::CaseInsensitive)) {
                    splitM4aSegmentsAsync(tc->filePath, AUDIO_SEG_MAX_SEC,
                        [this, st, tc, probeStep](QStringList segs) {
                            tc->audioSegs = segs;
                            if (!tc->audioSegs.isEmpty()) { mediaChainUploadAndSend(st, tc); return; }
                            probeStep();     // 只切出 1 段 → 落到时长判断
                        });
                    return;
                }
                // ② 没有产物 → 转码（失败/超时它返回源路径本身，不会把路径改坏）
                if (tc->audioSegs.isEmpty() && !tc->m4aPath.isEmpty()) {
                    if (QFile::exists(tc->m4aPath)) {
                        tc->filePath = tc->m4aPath;
                        probeStep();
                    } else {
                        convertAudioToSilkAsync(srcPath, [this, st, tc, probeStep](const QString &converted) {
                            if (!converted.isEmpty()) tc->filePath = converted;
                            probeStep();
                        });
                    }
                    return;
                }
                probeStep();
            };
            convertStep();
        });
        return;
    }

    // 其余（视频 / 文件 / http 外链）直接进上传
    mediaChainUploadAndSend(st, tc);
}

// 进入「上传 + 发送」：needUpload=false 表示缓存命中，按 tc->cachedInfos 逐条发（可能多段）
void QQBotClient::mediaChainUploadAndSend(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc)
{
    if (!clientAlive(this, st->appid)) return;
    // ⚠ 单飞：这条标签只允许进「上传+发送」一次。音频链要跨 ffmpeg / 切段 / 探测好几个回调，
    //   任何一个回调重复触发都会再发一轮（表现为「同一批分段一直循环发」），这里一刀切死。
    if (tc->uploadStarted) return;
    tc->uploadStarted = true;

    if (!tc->needUpload) {
        // 缓存命中：1 条 = 整文件 / 单段；N 条 = 上次切好的多段 → 逐条原样重发
        QStringList infos;
        for (const QString &fi : std::as_const(tc->cachedInfos))
            if (!fi.isEmpty()) infos << fi;
        // ⚠ 只有**最后一条**带 ctx（里面是调用方回调）。每条都带 = 4 段回调 4 次 → 调用方
        //   以为每段都是一轮结束 → 又走下一轮，正是「循环重复发」的来源。
        // ⚠ 消息里还有正文（st->hasText）时，媒体**一条都不带回调** —— cb 归正文
        //   （契约「恰好一次」；回调只报正文成没成功，媒体成败不影响）。
        for (int i = 0; i < infos.size(); ++i) {
            const bool last = (i + 1 == infos.size());

            st->response = send_Media(st->type, st->openid, st->pname, infos[i],
                                      st->now_us, st->msgid, st->is_wakeup, st->noref,
                                      (!st->hasText && last) ? st->ctx : ctxNoCb(st->ctx), tc->fileType,
                                      /*multiPart=*/infos.size() > 1 || st->hasText);
        }
        mediaChainFinishTag(st, tc);
        return;
    }

    auto job = std::make_shared<MediaSegJob>();
    job->paths = tc->audioSegs.isEmpty() ? QStringList{tc->filePath} : tc->audioSegs;
    mediaChainSegLoop(st, tc, job);
}

// fileType → 中文名（只用于「上传失败」的提示文本与事件日志）
static QString mediaKindLabel(int fileType)
{
    switch (fileType) {
    case 1:  return QStringLiteral("图片");
    case 2:  return QStringLiteral("视频");
    case 3:  return QStringLiteral("音频");
    case 4:  return QStringLiteral("文件");
    default: break;
    }
    return QStringLiteral("媒体");
}

// 逐段串行上传并发送（与同步版的分段循环一致）
void QQBotClient::mediaChainSegLoop(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc,
                                    std::shared_ptr<MediaSegJob> job)
{
    if (!clientAlive(this, st->appid)) return;
    if (job->idx >= job->paths.size()) {
        // 全部段处理完 → 写缓存：整文件/单段存 1 条、真多段存 N 条，同一格式 "过期秒||||info1||info2||…"
        putMediaUploadCache(st->appidStr, tc->mediaType, tc->fileFp, tc->segInfos, tc->segExpire, tc->segAllOk);
        // 插件命名的那份（path=plugin:名字|本地路径 上传成功后覆盖）
        putMediaCacheRaw(tc->pluginCacheKey, tc->segInfos, tc->segExpire, tc->segAllOk);
        mediaChainFinishTag(st, tc);
        return;
    }

    const QString upPath = job->paths[job->idx];
    job->idx += 1;
    // ⚠ 只有最后一段允许带 ctx（= 调用方回调）。每段都带 → 4 段回调 4 次 → 调用方每收一次
    //   都当成一轮结束 → 重复发。见 ctxNoCb 的注释（契约是「恰好一次」）。
    const bool lastSeg = (job->idx >= job->paths.size());

    // ⚠ 图片（fileType==1）继续复用池子；**视频/语音/文件一律不复用**（usePool=false）：
    //   这几类的分片上传本来就是每次 upload_prepare 拿全新 presigned_url，一旦复用池链接，
    //   异步链下 put 重试时链接可能已被别的消息取走 → 互相覆盖（内容串号）。
    //   池子只对图片那条「100K 申请 + 单分片复写」有意义。函数内部还会按 fileType!=1 再挡一次。
    uploadRichMediaPoolAAsync(st->type, st->openid, tc->fileType, upPath, /*usePool=*/(tc->fileType == 1),
        [this, st, tc, job, upPath, lastSeg](const QString &fileInfo, qint64 expireTime, const QString &, bool ok, const QString &) {
            if (!clientAlive(this, st->appid)) return;

            // ⚠ 顺序必须与同步版一致：**先**判远程音频超时长，**后**判 ok。
            //   超时长时平台回的是报错文本（ok=false）；要是先 `if(!ok)` 就把报错当正文发掉了，
            //   下面这个兜底分支永远执行不到 —— 整条兜底链等于死代码。
            if (tc->fileType == 3 && fileInfo.contains("40093013") && upPath.startsWith(QLatin1String("http"))) {
                if (tc->fallbackDone) { mediaChainFinishTag(st, tc); return; }   // 兜底链只走一次
                tc->fallbackDone = true;
                mediaRemoteAudioFallback(st, tc, upPath, fileInfo);
                return;
            }

            if (!ok || fileInfo.isEmpty()) {
                tc->segAllOk = false;               // 有段失败 → 本次不写缓存（避免缓存成半截音频）
                const QString kind = mediaKindLabel(tc->fileType);
                // trace_id 每次都变、纯噪音 → 发出去之前先抹掉（纯字符串处理，见 stripTraceIdField）
                QString errInfo = stripTraceIdField(fileInfo.trimmed());   // 非 const：send_* 收的是 QString&
                if (errInfo.isEmpty())
                    errInfo = QStringLiteral("[%1发送失败：平台未返回错误信息]").arg(kind);
                else
                    errInfo = errInfo.left(300);        // 平台原文（可能是 JSON / 网关返回的 HTML），太长的截断


                {
                    const QString tagName = (tc->fileType == 1) ? QStringLiteral("image")
                                          : (tc->fileType == 2) ? QStringLiteral("video")
                                          : (tc->fileType == 3) ? QStringLiteral("audio")
                                                                : QStringLiteral("file");
                    QString logPname = st->pname;
                    if (logPname.contains(QStringLiteral("%1"))) {
                        const double elapsedMs = (QDateTime::currentMSecsSinceEpoch() * 1000.0
                                                  - static_cast<double>(st->now_us)) / 1000.0;
                        logPname = logPname.arg(QString::number(elapsedMs, 'f', 1));
                    }
                    addmsglog(errInfo, -1, logPname,
                              QStringLiteral("[%1,path=%2,]").arg(tagName, upPath),
                              st->now_us, st->type, st->openid,
                              /*tstat=*/nullptr, /*recordErr=*/false);   // 这条只是「本来要发的媒体」，真正的报错紧接着还会走一次 send_*
                }

                if (st->ctx.openid.isEmpty())
                    send_messages(st->type, st->openid, st->pname, errInfo, st->msgid,
                                  st->is_wakeup, st->mode, st->sendType, st->noref);
                else
                    // 有正文（st->hasText）时不占回调：cb 归后面那条正文
                    send_msgAsync(st->type, st->openid, st->pname, errInfo, st->msgid,
                                  st->is_wakeup, st->mode, st->sendType, st->noref,
                                  (!st->hasText && lastSeg) ? st->ctx.cb : Callback());
                mediaChainSegLoop(st, tc, job);
                return;
            }

            // 成功：累计本段的裸 file_info + 发送；缓存等全部段处理完再一次性写
            // （见 mediaChainSegLoop 开头）—— 多段时每段各写一次会互相覆盖，只留最后一段。
            if (!fileInfo.isEmpty()) {
                tc->segInfos << fileInfo;
                if (expireTime > 0)
                    tc->segExpire = (tc->segExpire == 0) ? expireTime : qMin(tc->segExpire, expireTime);
                st->response = send_Media(st->type, st->openid, st->pname, fileInfo,
                                          st->now_us, st->msgid, st->is_wakeup, st->noref,
                                          (!st->hasText && lastSeg) ? st->ctx : ctxNoCb(st->ctx), tc->fileType,
                                          /*multiPart=*/job->paths.size() > 1 || st->hasText);
            }
            mediaChainSegLoop(st, tc, job);
        });
}

// 远程音频超时长的兜底链（全部异步）：
//   下载（≤50MB）→ 转码 32k 单声道 m4a → 按 4:58 切段 → 逐段上传发送。
// 任一步失败就把平台原报错当文本发出去（与同步版一致）。
void QQBotClient::mediaRemoteAudioFallback(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc,
                                           const QString &url, const QString &errInfo)
{
    if (!clientAlive(this, st->appid)) return;

    downloadRemoteAudioToTempAsync(url, kRemoteAudioMaxBytes,
        [this, st, tc, errInfo](const QString &localFile) {
            // 下载回调在线程池线程（还顺手落了个盘）→ 搬回媒体线程再继续
            postToMedia([this, st, tc, errInfo, localFile]() {
                if (!clientAlive(this, st->appid)) return;

                auto sendOriginError = [this, st, errInfo]() {
                    // trace_id 每次都变、纯噪音 → 发出去之前先抹掉（纯字符串处理，见 stripTraceIdField）
                    QString e = stripTraceIdField(errInfo);   // 非 const：send_* 收的是 QString&
                    if (st->ctx.openid.isEmpty())
                        send_messages(st->type, st->openid, st->pname, e, st->msgid,
                                      st->is_wakeup, st->mode, st->sendType, st->noref);
                    else
                        // 有正文时 cb 归正文（这里只是"报错提示"，不算本轮结果）
                        send_msgAsync(st->type, st->openid, st->pname, e, st->msgid,
                                      st->is_wakeup, st->mode, st->sendType, st->noref,
                                      st->hasText ? Callback() : st->ctx.cb);
                };

                if (localFile.isEmpty()) {           // 超 50MB / 下载失败（日志已在下载里记过）
                    sendOriginError();
                    mediaChainFinishTag(st, tc);
                    return;
                }

                // 切好段 → 复用主链的分段发送循环
                auto afterSplit = [this, st, tc, errInfo, sendOriginError](QStringList segs) {
                    if (!clientAlive(this, st->appid)) return;
                    if (segs.isEmpty()) {
                        AppendEventLog(QStringLiteral("远程音频超时长处理失败（无法切段），按原内容输出：")
                                       + stripTraceIdField(errInfo));
                        sendOriginError();
                        mediaChainFinishTag(st, tc);
                        return;
                    }
                    auto job = std::make_shared<MediaSegJob>();
                    job->paths = segs;
                    mediaChainSegLoop(st, tc, job);
                };

                // 拿到可用的本地音频 → 探时长 → 切段（或直接用本地这份重发）
                auto afterConvert = [this, st, tc, afterSplit](const QString &usePath) {
                    if (!clientAlive(this, st->appid)) return;
                    probeAudioDurationSecAsync(usePath, [this, st, tc, afterSplit, usePath](double durSec) {
                        if (!clientAlive(this, st->appid)) return;
                        if (durSec > AUDIO_SEG_MAX_SEC)
                            splitM4aSegmentsAsync(usePath, AUDIO_SEG_MAX_SEC, afterSplit);
                        else if (durSec > 0)
                            afterSplit(QStringList{ usePath });   // 本地这份其实没超长 → 直接重发一次
                        else
                            afterSplit(QStringList());            // 探不到时长 → 走失败兜底
                    });
                };

                // 产物路径一律由「源」推导；已有产物直接复用，否则异步转码
                const QString m4a = audioM4aPathFor(localFile);
                if (!m4a.isEmpty() && QFile::exists(m4a))
                    afterConvert(m4a);
                else
                    convertAudioToSilkAsync(localFile, afterConvert);
            });
        });
}

// sendOneMedia 的纯回调版入口：扫出全部媒体标签，逐条推进，最后回调 onDone。
//   没有媒体标签 → 直接同步回调（零线程零等待，绝大多数发送走这条）
//   有媒体标签 → 交给媒体线程上的异步链（调用方线程立刻返回）
void QQBotClient::sendOneMediaAsync(int type, const QString &openid, const QString &pname, QString text,
                                    qint64 now_us, const QString &msgid, int is_wakeup, bool mode,
                                    int sendType, bool noref, const MessageLogContext &ctx,
                                    std::function<void(const QString &, const QString &)> onDone)
{

    if (!onDone) return;

    // 与 sendOneMedia 内部**同一份**正则（改一处必须改另一处）
    static QRegularExpression re(R"(\[(f(?:ile)?|a(?:udio)?|v(?:ideo)?|flie)\s*,\s*([^\]]+)\])",
                                 QRegularExpression::CaseInsensitiveOption);

    auto st = std::make_shared<MediaSendChain>();
    st->appid    = m_info->appid_int;
    st->appidStr = m_info->appid;          // 缓存 key 前缀：与文字/插件链路同一个来源
    st->onDone   = onDone;
    st->text     = text;
    st->type     = type;
    st->openid   = openid;
    st->pname    = pname;
    st->msgid    = msgid;
    st->now_us   = now_us;
    st->is_wakeup = is_wakeup;
    st->mode     = mode;
    st->sendType = sendType;
    st->noref    = noref;
    st->ctx      = ctx;

    {
        QRegularExpressionMatchIterator it = re.globalMatch(text);
        while (it.hasNext()) {
            QRegularExpressionMatch mm = it.next();
            MediaTagMatch mt;
            mt.start  = static_cast<int>(mm.capturedStart());
            mt.length = static_cast<int>(mm.capturedLength());
            mt.type   = mm.captured(1).toLower();
            mt.params = mm.captured(2);
            st->matches.append(mt);
        }
    }

    if (st->matches.isEmpty()) {          // 无媒体标签 → 零线程零等待
        onDone(text, QString());
        return;
    }

    // 摘掉**全部**标签后还剩正文吗 —— 决定 ctx.cb 归谁（见 MediaSendChain::hasText 的注释）。
    // 与链内逐条摘除的算法一致：从后往前 remove，前面的下标就不会被挪动。
    {
        QString rest = text;
        for (int i = st->matches.size() - 1; i >= 0; --i)
            rest.remove(st->matches[i].start, st->matches[i].length);
        st->hasText = !rest.trimmed().isEmpty();
    }

    st->idx = st->matches.size() - 1;     // 与同步版一致：从后往前处理
    postToMedia([this, st]() { mediaChainStep(st); });
}

QString QQBotClient::sendOneMedia(int type, const QString &openid,const QString &pname,QString &text,qint64 now_us,
                                  const QString &msgid,int is_wakeup,bool mode,int 发送类型,bool noref,const MessageLogContext &ctx)
{
    // 匹配短标签或全名标签：f/file, a/audio, v/video, flie(笔误)
    static QRegularExpression re(R"(\[(f(?:ile)?|a(?:udio)?|v(?:ideo)?|flie)\s*,\s*([^\]]+)\])",
                          QRegularExpression::CaseInsensitiveOption);

    QRegularExpressionMatchIterator it = re.globalMatch(text);

    struct MatchInfo {
        int start;
        int length;
        QString type;   // "f", "a", "v", "flie", etc.
        QString params;
    };
    QList<MatchInfo> matches;

    // 第一步：收集所有匹配位置和原始信息
    while (it.hasNext()) {
        QRegularExpressionMatch m = it.next();
        matches.append({static_cast<int>(m.capturedStart()), static_cast<int>(m.capturedLength()),
                        m.captured(1).toLower(), m.captured(2)});
    }
    QString response;
    // 第二步：从后往前处理（删除时不影响前面的索引）
    for (int i = matches.size() - 1; i >= 0; --i) {
        const MatchInfo &info = matches[i];
        QString rawType = info.type;

        // 规范化类型
        QString mediaType;
        if (rawType == "f" || rawType == "file") mediaType = "file";
        else if (rawType == "a" || rawType == "audio") mediaType = "audio";
        else if (rawType == "v" || rawType == "video") mediaType = "video";
        else if (rawType == "flie") mediaType = "file";   // 常见拼写错误
        else continue;
        static QRegularExpression pathRe(R"(path\s*=\s*([^,\]]+))");
        static QRegularExpression urlRe(R"(url\s*=\s*([^,\]]+))");

        QString filePath = pathRe.match(info.params).captured(1).trimmed();
        QString fileUrl  = urlRe.match(info.params).captured(1).trimmed();

        if (filePath.isEmpty() && fileUrl.isEmpty()) {
            text.remove(info.start, info.length);
            continue;
        }
        if(!fileUrl.isEmpty() && fileUrl.startsWith("http"))
        {
            filePath=fileUrl;
        }
        bool needUpload = true;
        QStringList audioSegs;   // 音频超长切段列表；空 = 单文件直传
        QStringList cachedInfos; // 缓存命中的整串列表（1 条 = 整文件/单段；N 条 = 切好的多段）
        QString fileInfo,fileFp;
        int fileType = 1;
        if (mediaType == "video") fileType = 2;
        else if (mediaType == "audio") fileType = 3;
        else if (mediaType == "file") fileType = 4;

        // ── plugin: 键（语音 / 视频 / 文件 与图片共用同一套「裸 file_info」缓存）──
        //   path=plugin:名字          → 纯读缓存（1 条 = 整文件/单段，N 条 = 上次切好的多段）
        //   path=plugin:名字|本地路径  → 用这个本地路径上传，成功后覆盖缓存
        QString pluginKey;
        {
            QString pluginName, pluginLocal;
            if (parsePluginImageTag(filePath, &pluginName, &pluginLocal)) {
                // ⚠ 带账号：file_info 跟着上传它的机器人走，跨号复用必失效（与异步链同一口径）
                pluginKey = m_info->appid + QStringLiteral(":plugin:") + pluginName;
                if (pluginLocal.isEmpty()) {
                    cachedInfos = cachedMediaInfosIfFresh(pluginKey);
                    if (!cachedInfos.isEmpty()) {
                        needUpload = false;     // 命中 → 直接逐条重发
                    } else {
                        // 没缓存又没有本地文件可传 → 摘掉标签跳过（别把 "plugin:名字" 当路径去撞）
                        text.remove(info.start, info.length);
                        continue;
                    }
                } else {
                    filePath = pluginLocal;     // 写法②：换成插件给的本地路径，照常上传
                }
            }
        }
        if(!filePath.startsWith("http"))
        {
            int w=0,h=0;
            calculateFileMD5AndSize(filePath,fileFp,w,h);
        }
        else
        {
            // 外链没有本地文件可算 md5 → 用 URL 自身的 md5 当缓存键（与异步链同款）：
            // 同一条外链再发一次直接重放上次上传好的分段/整串，不用重新注册+下载+转码+切段。
            fileFp = QString::fromLatin1(
                QCryptographicHash::hash(filePath.toUtf8(), QCryptographicHash::Md5).toHex());
        }
        // 缓存检查（纯读一次；过期就当未命中，不删 —— 见 cachedValueIfFresh）
        // ⚠ plugin 键（写法①已在上面的分支里查过并 return/命中；写法②要每次覆盖）→ 这里跳过指纹缓存
        // ⚠ key 只带路径，指纹在值里校验（见 splitFileFp / cachedValueIfFreshVer）
        if (pluginKey.isEmpty() && cache_db && !fileFp.isEmpty()) {
            // ⚠ 带账号：<file_info> 跟着上传它的机器人走，跨号复用必失效
            //   账号标识统一用 m_info->appid（与图片/插件链路同一来源），否则同一文件
            //   走同步/异步两条路会各存一份、互不命中
            QString ck, cver;
            splitFileFp(fileFp, ck, cver);
            QString cacheKey = m_info->appid + QLatin1Char(':') + mediaType + QLatin1Char('_') + ck;
            // 命中可能是 1 条（整文件/单段），也可能是切好的 N 段（见 mediaCachedInfos）
            cachedInfos = mediaCachedInfos(cachedValueIfFreshVer(cacheKey, cver));
            if (!cachedInfos.isEmpty())
                needUpload = false;
        }
        if(!filePath.startsWith("http"))
        {
            if(needUpload && fileType==3)
            {
                needUpload=true;

                // 源文件路径单独留一份：产物路径一律由「源」推导。
                // （filePath 下面会被替换成产物路径，再拿它去推就会拼出 <源>.m4a.m4a）
                const QString srcPath = filePath;
                // 产物路径：<源目录>/tmp/<源名>.m4a；空串 = 非本地文件（http URL），整条转换链路不适用
                const QString m4aPath = audioM4aPathFor(srcPath);

                // 之前 ffmpeg 转好的产物还在 → 直接复用，不必再重转一份
                if (!m4aPath.isEmpty() && QFile::exists(m4aPath))
                    filePath = m4aPath;

                // 已经是小体积容器（opus/m4a/amr…）或本身就不大 → 原样发，转换纯属浪费算力。
                // 只有这种「看着够小」的才值得花一次只读探测：小容器也可能是超长低码率音频。
                // （大文件走短路求值，根本不探，直接进转换）
                // audioCanSendAsIs() 内部已经判过「容器里有没有视频轨」和「时长有没有超 4:59」
                const bool sendAsIs = audioCanSendAsIs(filePath);

                if (!sendAsIs) {
                    // ① 已经是 .m4a（多半就是上次转好的产物）→ 直接流复制切段：无损、秒级、不重编码
                    if (filePath.endsWith(QStringLiteral(".m4a"), Qt::CaseInsensitive))
                        audioSegs = splitM4aSegments(filePath, AUDIO_SEG_MAX_SEC);

                    // ⚠ 只对本地文件走转码/切段：m4aPath 为空 = 源是 http URL，
                    //   那种情况直接原样上传（远程音频我们本地没有文件可转）
                    if (audioSegs.isEmpty() && !m4aPath.isEmpty()) {
                        // ② 转码：ffmpeg → 32kbps 单声道 .m4a。
                        //    码率/采样率/声道数与原来的进程内 Opus 完全一致，产物体积也就基本不变
                        //    （QQ 只校验时长和大小，不校验容器格式）。
                        if (QFile::exists(m4aPath)) {
                            filePath = m4aPath;                  // 已有产物（复用检查那步之外再兜一次）
                        } else {
                            const QString converted = convertAudioToSilk(srcPath);
                            // 转换失败时它返回源路径本身；为空（理论上不会）就保持原样发
                            if (!converted.isEmpty())
                                filePath = converted;
                        }

                        // 超长音频 → 切成多段，走下面的循环逐段上传发送
                        // （splitM4aSegments 只对 .m4a 生效：转换失败时 filePath 还是原文件，
                        //   它会直接返回空 = 原样发，不会把路径改坏）
                        if (probeAudioDurationSec(filePath) > AUDIO_SEG_MAX_SEC)
                            audioSegs = splitM4aSegments(filePath, AUDIO_SEG_MAX_SEC);
                    }
                }
            }

        }
        bool ok = true;
        if (needUpload) {
            // 音频超长时 audioSegs 是各分段路径；否则就是 filePath 本身
            const QStringList upPaths = audioSegs.isEmpty() ? QStringList{filePath} : audioSegs;
            QStringList segInfos;      // 本次各段上传成功的整串 —— 整条循环结束后一次性写缓存
            qint64      segExpire = 0; // 多段缓存的统一过期时间（各段取最小）
            bool        segAllOk = true;
            for (int si = 0; si < upPaths.size(); ++si) {
                const QString upPath = upPaths[si];
                // ⚠ 只有**最后一段**带 ctx（= 调用方回调）。send_Media 每发一条就触发一次 ctx.cb，
                //   4 段的音频会把调用方回调 4 次 —— 插件/Python 每收到一次都当成「这一轮发完了」，
                //   于是又走下一轮 = 「一直循环重复发这 4 个片段」。契约是「恰好一次」。
                const bool lastSeg = (si + 1 == upPaths.size());
                const MessageLogContext segCtx = lastSeg ? ctx : ctxNoCb(ctx);
                const Callback segCb = lastSeg ? ctx.cb : Callback();
                ok = true;
                qint64 expireTime = 0;
                QString md5;
                QString uploadedUrl;
                if(uploadedUrl.isEmpty())
                {
                    uploadedUrl = upPath;
                }
                // 图片（fileType==1）继续复用池子；视频/语音/文件一律不复用（usePool=false）：
                // 这几类走原始分片上传，每次 upload_prepare 拿全新 presigned_url；复用池链接在异步重试下会互相覆盖。
                // expireTime/md5 是引用出参（上传缓存要拿过期时间写 "<过期秒>||||…"）
                fileInfo = uploadRichMediaPoolA(type, openid, fileType, uploadedUrl, expireTime, md5, ok,
                                                /*usePool=*/(fileType == 1));
                if(fileType==3 && fileInfo.contains("40093013") && uploadedUrl.startsWith("http"))//上传音频时长超过限制
                {
                    // ── 远程音频（URL 直传）超时长 ──
                    // QQ 对 URL 直传的音频是在服务端做时长校验的，超 4:59 就回 40093013。
                    // 处理：先看体积（超 50MB 直接不下载）→ 拉回本地 → 转成 32k 单声道 m4a
                    //       → 按 AUDIO_SEG_MAX_SEC 切成 4:58 的分段逐条发。
                    // 整条链路丢进回调异步做（下载在网络线程，转码/上传在回调线程），
                    // 不占住当前 worker 线程；任一步失败就把平台原报错当文本发出去。
                    downloadRemoteAudioToTempAsync(uploadedUrl, kRemoteAudioMaxBytes,
                        [this, type, openid, pname, fileType, msgid, is_wakeup, mode, 发送类型, noref, now_us, segCtx, segCb, fileInfo]
                        (const QString &localFile) {
                            // 失败兜底：把平台返回的报错内容原样发出去（trace_id 每次都变、纯噪音 → 先抹掉）
                            auto sendOriginError = [&]() {
                                QString errInfo = stripTraceIdField(fileInfo);   // 非 const：send_* 收的是 QString&
                                if (segCtx.openid.isEmpty())
                                    send_messages(type,openid,pname,errInfo,msgid,is_wakeup,mode,发送类型,noref);
                                else
                                    send_msgAsync(type,openid,pname,errInfo,msgid,is_wakeup,mode,发送类型,noref,segCb);
                            };

                            if (localFile.isEmpty()) {        // 超 50MB / 下载失败（日志已在下载里记过）
                                sendOriginError();
                                return;
                            }

                            // 产物路径一律由「源」推导（见 audioM4aPathFor 的注释）
                            QString usePath = audioM4aPathFor(localFile);
                            if (usePath.isEmpty() || !QFile::exists(usePath))
                                usePath = convertAudioToSilk(localFile);   // 失败时它返回源路径本身

                            QStringList segs;
                            const double durSec = probeAudioDurationSec(usePath);
                            if (durSec > AUDIO_SEG_MAX_SEC)
                                segs = splitM4aSegments(usePath, AUDIO_SEG_MAX_SEC);
                            else if (durSec > 0)
                                segs = QStringList{ usePath };   // 本地这份其实没超长 → 直接重发一次

                            if (segs.isEmpty()) {
                                AppendEventLog(QStringLiteral("远程音频超时长处理失败（无法切段），按原内容输出：")
                                               + stripTraceIdField(fileInfo));
                                sendOriginError();
                                return;
                            }

                            for (int gi = 0; gi < segs.size(); ++gi) {
                                bool okSeg = true;
                                qint64 segExp = 0; QString segMd5;
                                QString segInfo = uploadRichMediaPoolA(type, openid, fileType, segs[gi], segExp, segMd5, okSeg, /*usePool=*/false);   // 非 const：send_messages/send_msgAsync 收的是 QString&
                                // 同样只有最后一段带回调（见上面 lastSeg 的注释）
                                const bool lastInner = (gi + 1 == segs.size());
                                if (!okSeg) {
                                    // trace_id 每次都变、纯噪音 → 发出去之前先抹掉（纯字符串处理）
                                    QString segErr = stripTraceIdField(segInfo);
                                    if (segCtx.openid.isEmpty())
                                        send_messages(type,openid,pname,segErr,msgid,is_wakeup,mode,发送类型,noref);
                                    else
                                        send_msgAsync(type,openid,pname,segErr,msgid,is_wakeup,mode,发送类型,noref,
                                                      lastInner ? segCb : Callback());
                                } else if (!segInfo.isEmpty()) {
                                    send_Media(type, openid,pname, segInfo,now_us, msgid,is_wakeup,noref,
                                               lastInner ? segCtx : ctxNoCb(segCtx), fileType,
                                               /*multiPart=*/segs.size() > 1);
                                }
                            }
                        });
                    text.remove(info.start, info.length);   // 标签照样要从待发文本里摘掉
                    continue;                               // 下载/转码/发送都在回调里做了
                }
                if(!ok)
                {
                    segAllOk = false;   // 有段失败 → 本次不写缓存（避免缓存成半截音频）
                    // trace_id 每次都变、纯噪音 → 发出去之前先抹掉（纯字符串处理，见 stripTraceIdField）
                    QString errInfo = stripTraceIdField(fileInfo);
                    if(segCtx.openid.isEmpty())
                        send_messages(type,openid,pname,errInfo,msgid,is_wakeup,mode,发送类型,noref);
                    else
                        send_msgAsync(type,openid,pname,errInfo,msgid,is_wakeup,mode,发送类型,noref,segCb);
                }else if (!fileInfo.isEmpty()) {
                    // 累计本段的裸 file_info；真正的写缓存放到整条循环之后一次性做（见下）——
                    // 逐段各写一次会互相覆盖，最后只剩最后一段。
                    segInfos << fileInfo;
                    if (expireTime > 0)
                        segExpire = (segExpire == 0) ? expireTime : qMin(segExpire, expireTime);
                }

                if (ok && !fileInfo.isEmpty()) {

                    response = send_Media(type, openid,pname, fileInfo,now_us, msgid,is_wakeup,noref,segCtx, fileType,
                                          /*multiPart=*/upPaths.size() > 1);
                }
            }

            // 写缓存：整文件/单段存 1 条、真多段存 N 条，同一格式 "过期秒||||info1||info2||…"
            putMediaUploadCache(m_info->appid, mediaType, fileFp, segInfos, segExpire, segAllOk);
            // 插件命名的那份（path=plugin:名字|本地路径 上传成功后覆盖）
            putMediaCacheRaw(pluginKey, segInfos, segExpire, segAllOk);
        }else{
            // 缓存命中：1 条 = 整文件 / 单段；N 条 = 上次切好的多段 → 逐条原样重发
            QStringList infos;
            for (const QString &fi : std::as_const(cachedInfos))
                if (!fi.isEmpty()) infos << fi;
            for (int i = 0; i < infos.size(); ++i) {
                // 同样只有最后一条带 ctx（回调恰好一次）—— 见上面 lastSeg 的注释
                const bool last = (i + 1 == infos.size());
                response = send_Media(type, openid,pname, infos[i],now_us, msgid,is_wakeup,noref,
                                      last ? ctx : ctxNoCb(ctx), fileType,
                                      /*multiPart=*/infos.size() > 1);
            }
        }
        //qDebug () << text;
        text.remove(info.start, info.length);
        //qDebug() <<text;
    }

    return response;
}



void QQBotClient::initjgt(int type,QJsonObject &json,const QJsonArray &prompt_keyboard,const QString &message_reference, const QString &msgid, int is_wakeup,int logindex,int index)
{
    if (!message_reference.isEmpty()) {
        QJsonObject refObj;
        refObj[QStringLiteral("message_id")] = message_reference;
        refObj[QStringLiteral("ignore_get_message_error")] = false;
        json[QStringLiteral("message_reference")] = refObj;
    }
    if(logindex!=1){
        json[QStringLiteral("msg_seq")] = QRandomGenerator::global()->bounded(1,1000);

    }

    if(is_wakeup == 1) // 0=false/空，1=true，2=非 true/false 的其他值（如 32 位目标用户 openid，见 send_messages_markdown 的 reward）
        json[QStringLiteral("is_wakeup")] = true;
    else if (msgid.startsWith(QStringLiteral("ROBOT"))|| !msgid.contains(QStringLiteral(":")))
        json[QStringLiteral("msg_id")] = msgid;
    else
        json[QStringLiteral("event_id")] = msgid;
    if (!prompt_keyboard.isEmpty()) {
        // 统一按新格式：suggest_prompt = [{"text": "..."}, ...]（建议回复，用户点一下直接发出）
        // 源头 bianl 里已经按这个格式组装好了，这里不再按 type 分流，也不再转换。
        json[QStringLiteral("suggest_prompt")] = prompt_keyboard;
    }
    if(m_info->action_button){
        QJsonObject js;
        //js["template_id"]=0;
        js[QStringLiteral("callback_data")]= QString::number(index);
        js[QStringLiteral("feedback")]=true;
        js[QStringLiteral("tts")]=true;
        js[QStringLiteral("re_generate")]=true;
        js[QStringLiteral("stop_generate")]=true;
        json[QStringLiteral("action_button")]=js;
    }
    if(logPage->wanzjson) logPage->onNewLogAdded(QJsonDocument(json).toJson());
}


QJsonObject parseLabelsToKeyboard(const QString &labelsText) {
    QJsonArray rowsArray;

    //qDebug() << labelsText;
    // ⚠ 正则提到循环外 + static：以前每行都重新 PCRE 编译一次（按钮越多越慢），
    //   而 bianl() 是**每条消息**都会走的路径。正则无状态，复用完全等价。
    static const QRegularExpression reRow(R"(\[([^\]]*)\])");
    const QStringList lines = labelsText.split('\r', Qt::SkipEmptyParts);
    for (const QString &line : lines) {

        QRegularExpressionMatchIterator it = reRow.globalMatch(line);

        QJsonArray buttonsArray;
        while (it.hasNext()) {
            QRegularExpressionMatch match = it.next();
            QString content = match.captured(1).trimmed(); // 去掉首尾空格

            // 按逗号分割字段（最多9个字段，索引0~8）
            QStringList fields = content.split(',');
            while (fields.size() < 9) fields.append(QString()); // 补足空字段


            QString label = fields[0].trimmed();
            QString actionData = fields[1].trimmed();
            int actionType = fields[2].trimmed().isEmpty() ? 2 : fields[2].trimmed().toInt();
            bool enter = (fields[3].trimmed() == "1");   // 立即发送
            bool reply = (fields[4].trimmed() == "1");   // 引用
            int style = fields[5].trimmed().isEmpty() ? 1 : fields[5].trimmed().toInt();
            QString modalContent = fields[6].trimmed();
            QString modalConfirm = fields[7].trimmed();
            QString modalCancel = fields[8].trimmed();

            // 跳过标题为空的按钮（可选）
            if (label.isEmpty()) continue;

            // ---------- 构建按钮 JSON（参考 ButtonData::toJson） ----------
            QJsonObject buttonObj;

            // render_data
            QJsonObject renderData;
            renderData[QStringLiteral("label")] = label;
            renderData[QStringLiteral("visited_label")] = label;   // 与原逻辑一致，通常相同
            if (style == 9999) {
                QJsonObject styleObj;
                styleObj[QStringLiteral("font_size")] = QStringLiteral("small");
                renderData[QStringLiteral("style")] = styleObj;
            } else {
                renderData[QStringLiteral("style")] = style;
            }
            buttonObj[QStringLiteral("render_data")] = renderData;

            // action
            QJsonObject action;
            action[QStringLiteral("type")] = actionType;
            action[QStringLiteral("data")] = actionData;
            action[QStringLiteral("unsupport_tips")] = "当前版本不支持该按钮";
            if (reply) action[QStringLiteral("reply")] = reply;   // 引用
            if (enter) action[QStringLiteral("enter")] = enter;   // 立即发送
            // anchor 默认不设置

            // permission (默认所有人可用)
            QJsonObject permission;
            permission[QStringLiteral("type")] =2;
            action[QStringLiteral("permission")] = permission;

            // modal（仅当弹出内容非空时添加）
            if (!modalContent.isEmpty()) {
                QJsonObject modal;
                modal[QStringLiteral("content")] = modalContent;
                if (!modalConfirm.isEmpty()) modal[QStringLiteral("confirm_text")] = modalConfirm;
                if (!modalCancel.isEmpty()) modal[QStringLiteral("cancel_text")] = modalCancel;
                action[QStringLiteral("modal")] = modal;
            }

            // subscribe_data 本例暂不处理
            buttonObj[QStringLiteral("action")] = action;

            buttonsArray.append(buttonObj);
        }

        if (!buttonsArray.isEmpty()) {
            QJsonObject rowObj;
            rowObj[QStringLiteral("buttons")] = buttonsArray;
            rowsArray.append(rowObj);
        }
    }

    QJsonObject result;
    result[QStringLiteral("rows")] = rowsArray;
    return result;
}
void QQBotClient::bianl(int type,int log, QString &text,QJsonValue  &keyboard,QJsonArray &prompt_keyboard,const QString &openid,QString &mb,const QString &pname)
{
    QString keyboard_data = extractBetween(text,QStringLiteral("#b:#"),QStringLiteral("#b:#"));
    if(!keyboard_data.isEmpty())
        text=replaceBetweenAll(text,QStringLiteral("#b:#"),QStringLiteral("#b:#"),QStringLiteral(""));
    mb = extractBetween(text,QStringLiteral("#mb:#"),QStringLiteral("#mb:#"));
    if(!mb.isEmpty())
        text=replaceBetweenAll(text,QStringLiteral("#mb:#"),QStringLiteral("#mb:#"),QStringLiteral(""));

    // #sp:#aaa|||bbb|||ccc#sp:#：显式指定 suggest_prompt（建议回复，每项 {"text": "..."}）。
    // 日常直接用 ||| 分隔纯文本即可，不用手组 JSON；也兼容 JSON 数组写法
    // （[{"text":"..."}] 或 ["..."]）。最多保留 3 条（与候选词随机取 3 个的上限一致）。
    QJsonArray spTag;
    {
        const QString sp_data = extractBetween(text,QStringLiteral( "#sp:#"), QStringLiteral("#sp:#"));
        if (!sp_data.isEmpty())
        {
            text = replaceBetweenAll(text, QStringLiteral("#sp:#"), QStringLiteral("#sp:#"), QStringLiteral(""));
            auto appendSpText = [&spTag](const QString &raw) {
                if (spTag.size() >= 3) return;
                const QString t = raw.trimmed();
                if (t.isEmpty()) return;
                spTag.append(QJsonObject{{QStringLiteral("text"), t}});
            };
            const QString trimmed = sp_data.trimmed();
            bool parsedJson = false;
            if (trimmed.startsWith(QLatin1Char('['))) {
                QJsonParseError spErr;
                const QJsonDocument spDoc = QJsonDocument::fromJson(trimmed.toUtf8(), &spErr);
                if (spErr.error == QJsonParseError::NoError && spDoc.isArray()) {
                    parsedJson = true;
                    for (const QJsonValue &v : spDoc.array()) {
                        if (v.isObject())
                            appendSpText(v.toObject().value(QStringLiteral("text")).toString());
                        else if (v.isString())
                            appendSpText(v.toString());
                    }
                }
            }
            if (!parsedJson) {
                for (const QString &part : trimmed.split(QStringLiteral("|||")))
                    appendSpText(part);
            }
        }
    }
    int index = mapTypeToTabIndex(type);

    Message log2;
    g_logdb[index]->readLog(m_info->appid,openid,log,log2);
    // ⚠ 必须是**值拷贝**，不能拿引用。
    // 这份列表由 UI 线程（BotRuleConfigWidget::oninitbot → account->mdbtnlist.clear()）重建，
    // 而本函数跑在消息线程上。原来拿的是 `const QList<mdbtn>&`，一旦 clear() 插进遍历中间，
    // 后面每个 bt、以及 bt.hxc[idx] 全都是「已析构的 QString」——
    // 把它赋给 QJsonValue 时 QString 会 d->ref.ref()，往那块已被别的模块（比如 LMDB 的脏页）
    // 复用走的堆块头上写 4 字节，于是数据库结构里就混进了按钮 JSON，几秒后崩在 mdb_put 里。
    // 拷一份之后遍历的是自己的副本：QList 隐式共享，ref++ 是原子的，与原列表脱钩。
    const QList<mdbtn> bts = m_info->mdbtnlist;
    for (const mdbtn &bt : bts)
    {

        bool isok=false;
        for(int i=0;i< bt.zl.size();++i)
        {
            switch (bt.pplx) {
            case 0:
                if(QString::compare(log2.msg, bt.zl[i], Qt::CaseInsensitive) != 0) continue; //判断等于
                break;
            case 1:
                if(!log2.msg.startsWith(bt.zl[i],Qt::CaseInsensitive)) continue; //判断头部
                break;
            case 2:
                if(!log2.msg.contains(bt.zl[i],Qt::CaseInsensitive)) continue; //判断包含
                break;
            case 3:
                if(!text.contains(bt.zl[i],Qt::CaseInsensitive)) continue;  //判断text 包含
                break;
            default:
                continue;
            }
            bool ok=false;
            for(int i2=0;i2< bt.jzc.size();++i2)
            {
                if(text.contains(bt.jzc[i2]))
                {
                    ok=true;
                    break;
                }
            }
            if(ok) continue;

            int len = bt.hxc.size();
            if (len > 64) len = 64;                 // 最多只考虑前 64 个（与易语言一致）
            int want = qMin(len, 3);                // 最多取 3 个
            quint64 usedMask = 0;                   // 每一位代表一个索引是否被选过
            for (int i = 0; i < want; ++i) {
                int idx;
                for (int tries = 0; tries < 128; ++tries) {
                    idx = QRandomGenerator::global()->bounded(len);   // 0 ~ len-1
                    if (!(usedMask & (1ULL << idx))) {
                        usedMask |= (1ULL << idx);   // 标记已使用
                        break;
                    }
                }
                // suggest_prompt 新格式：每项就是 {"text": "..."}（见 initjgt）
                const QString hxcText = bt.hxc[idx].trimmed();
                if (hxcText.isEmpty()) continue;
                prompt_keyboard.append(QJsonObject{{QStringLiteral("text"), hxcText}});
            }
            keyboard = bt.btnjson;
            isok=true;
            break;
        }
        if(isok) break;
    }

    // 显式 #sp:# 标签优先：命中 md 按钮规则生成的候选词会被它覆盖
    if (!spTag.isEmpty())
        prompt_keyboard = spTag;

    auto kbIsEmpty = [](const QJsonValue &v) {
        return v.isUndefined() || v.isNull()
            || (v.isObject() && v.toObject().isEmpty())
            || (v.isArray()  && v.toArray().isEmpty());
    };
    // 命中「md 按钮规则」（bt.btnjson）= 用户在框架里配的按钮规则 → 优先级最高
    const bool mdRuleHit = !kbIsEmpty(keyboard);

    if (!mdRuleHit)
    {
        QJsonParseError error;
        QJsonDocument doc = QJsonDocument::fromJson(keyboard_data.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError)
        {
            if (doc.isObject()) {
                keyboard = doc.object();
            } else if (doc.isArray()) {
                keyboard = doc.array();  // 这就兼容了你说的“实际是数组”的情况
            } else {
                keyboard = parseLabelsToKeyboard(keyboard_data);
            }
        }
        else
        {
            if(!keyboard_data.isEmpty())
                keyboard = parseLabelsToKeyboard(keyboard_data);
        }
    }

    // 按钮优先级（低 → 高）：插件默认(兜底) < 消息自带 #b:# < 用户在框架里的设置
    //   · md 按钮规则（上面 mdRuleHit）和群管「默认按钮」default_buttons 都是用户在框架里的设置 → 最高；
    //     用户配了 default_buttons 时直接覆盖消息自带的 #b:#（用户可随时在框架里重写按钮）；
    //   · 没配框架设置时，消息自带 #b:# 优先；
    //   · 都没带才用发送方插件 manifest（get_plugin_info）的 buttons 字段兜底。
    // 解析结果缓存在 AccountInfo / PluginInfo 里：文本没变就一直命中，每条消息零解析。
    // ⚠ 只有 markdown 消息（msg_type=2）才能真正挂键盘；普通文本那条通道本来就不带 keyboard，
    //    这里填了也不会被发出去（send_messages 的签名里根本没有 keyboard）。
    if (!mdRuleHit)
    {
        const QJsonValue userKb = m_info->defaultButtonKeyboard();
        if (!kbIsEmpty(userKb))
            keyboard = userKb;
        else if (kbIsEmpty(keyboard))
            keyboard = pluginDefaultButtonKeyboard(senderUuidFromPname(pname));
    }
    //小尾巴

    // 同上：值拷贝。zdywblist 由 TextReplaceConfigWidget::oninitbot 在 UI 线程 clear()+append() 重建。
    const QList<zdywb> wb= m_info->zdywblist;
    for (const zdywb &w : wb)
    {
        bool isok=false;
        for(int i=0;i< w.zl.size();++i)
        {
            switch (w.pplx) {
            case 0:
                if(QString::compare(log2.msg, w.zl[i], Qt::CaseInsensitive) != 0) continue; //判断等于
                break;
            case 1:
                if(!log2.msg.startsWith(w.zl[i],Qt::CaseInsensitive)) continue; //判断头部
                break;
            case 2:
                if(!log2.msg.contains(w.zl[i],Qt::CaseInsensitive)) continue; //判断包含
                break;
            case 3:
                if(!text.contains(w.zl[i],Qt::CaseInsensitive)) continue;  //判断text 包含
                break;
            default:
                continue;
            }
            bool ok=false;
            for(int i2=0;i2< w.jzc.size();++i2)
            {
                if(text.contains(w.jzc[i2]))
                {
                    ok = true;
                    break;
                }
            }
            if(ok) continue;
            for(int i2=0;i2<w.thck.size();++i2)
            {
                text.replace(w.thck[i2],w.thcv[i2]);

            }

            if(!w.data.isEmpty())  
            {
                QString data = w.data;
                data.replace(QStringLiteral("【*】"),text);
                text = data;
            }
            isok=true;
            break;
        }


        if(isok) break;
    }


    if(text.contains(QStringLiteral("{{name}}")))
    {
        if(g_botdb.contains(m_info->appid_int))  {
            auto *db = g_botdb [m_info->appid_int];
            QString username;
            db->getOrUpdateUser(openid,username);
            text.replace(QStringLiteral("{{name}}"), username);
        }

    }


    text.replace(QStringLiteral("{{appid}}"), m_info->appid);
    text.replace(QStringLiteral("{{botname}}"), m_info->nickname);
    text.replace(QStringLiteral("{{group}}"), openid);
    text.replace(QStringLiteral("{{user}}"), log2.user);
    text.replace(QStringLiteral("{{msg}}"), log2.msg);
    text.replace(QStringLiteral("{{昵称}}"), log2.name);
    text.replace(QStringLiteral("{{msgid}}"), log2.ch);
    static QRegularExpression re("\\{\\{([^}]+)\\}\\}");
    QRegularExpressionMatchIterator it = re.globalMatch(text);

    QList<QPair<int, int>> ranges;
    QStringList replacements;

    while (it.hasNext()) {
        auto match = it.next();
        QString inner = match.captured(1).trimmed();

        // 只处理含有逗号的关键字（参数化）
        if (!inner.contains(','))
            continue;

        QStringList parts = inner.split(',');
        if (parts.isEmpty())
            continue;

        QString keyword = parts[0].trimmed();
        QString replacement;

        if (keyword == QStringLiteral("随机数")) {
            int minVal = 0, maxVal = 100;   // 默认范围
            if (parts.size() >= 3) {
                minVal = parts[1].trimmed().toInt();
                maxVal = parts[2].trimmed().toInt();
            } else if (parts.size() == 2) {
                maxVal = parts[1].trimmed().toInt();
            }
            if (minVal > maxVal) qSwap(minVal, maxVal);
            int random = QRandomGenerator::global()->bounded(minVal, maxVal + 1);
            replacement = QString::number(random);
        }
        else if (keyword == QStringLiteral("选择")) {
            // 从第2个参数开始均为选项
            if (parts.size() < 2) {
                replacement = match.captured(0);  // 参数不足则保留原样
            } else {
                QStringList options;
                for (int i = 1; i < parts.size(); ++i) {
                    options << parts[i].trimmed();
                }
                int idx = QRandomGenerator::global()->bounded(options.size());
                replacement = options[idx];
            }
        }
        else if (keyword == QStringLiteral("日期")) {
            QString format = QStringLiteral("yyyy-MM-dd hh:mm:ss");   // 默认格式
            if (parts.size() >= 2) {
                format = parts[1].trimmed();
            }
            replacement = QDateTime::currentDateTime().toString(format);
        }
        else {
            // 未知关键字：原样保留
            replacement = match.captured(0);
        }

        ranges.append(qMakePair(match.capturedStart(0), match.capturedLength(0)));
        replacements.append(replacement);
    }

    // 从后往前替换
    for (int i = ranges.size() - 1; i >= 0; --i) {
        text.replace(ranges[i].first, ranges[i].second, replacements[i]);
    }
}


QString processText(const QString &text, int timeoutMs = 30000);
QPair<int, QString> splitWrappedMsgId(const QString &wrapped, int expectType);   // 定义在 api2.cpp

// ── 正文开头的「发送方式」标签 ──
//   #^  → 这条强制走普通文本（不看账号的 md 设置）
//   #$  → 这条强制走 markdown
// 两个标签都只认**最开头**的一处，命中后先摘掉再发（不能让 #^ 混进正文）。
// 不出现这两个标签时 mode/sendType 一个字都不动，该怎么发就怎么发。
// 实现上就是把 mode 置 true（=「手动指定发送方式」那条分支）+ 指定 sendType：
//   mode=true & sendType=0 → 普通文本；mode=true & sendType=1 → 原生 markdown。
// （sendType=2 是 markdown 模板，框架不支持，别用。）
static bool stripSendPrefix(QString &text, bool &mode, int &sendType)
{
    if (text.startsWith("#^")) {
        text.remove(0, 2);
        mode = true;
        sendType = 0;
        return true;
    }
    if (text.startsWith("#$")) {
        text.remove(0, 2);
        mode = true;
        sendType = 1;
        return true;
    }
    return false;
}

QString QQBotClient::send_msgAsync(int type, const QString &openid,const QString &pname, QString &text,
                              const QString &msgid,int is_wakeup,bool mode,int sendType,bool noref,Callback cb,int recallSec)
{
    CosPutPendingGuard _cosPutPoolGuard;   // 发送完成后（含异常路径）把本次用过的 put 链接立即回池
    if(type==18) type =0;
    if(recallSec==1) recallSec=2;
    if(type<0 || type >3 ) return R"({"msg":"发送类型错误 不在0-3之间"})";


    if (msgid.contains(QLatin1Char('|')) && !pname.startsWith(QLatin1Char('['))) {
        const int signAggTok = QQBotClient::signAggTokenFromMsgId(msgid);
        if (signAggTok > 0 && signAggIntercept(signAggTok, pname, text)) {
            // Python / JS 的 *_async 在等回执：给一个和真发送成功一样的 "{}"，别让协程挂到超时。
            if (cb) cb(QStringLiteral("{}"), QNetworkReply::NoError);
            return QStringLiteral("{}");
        }
    }

    // #^ / #$ 前缀（摘掉标签 + 强制本次的发送方式）；没写前缀的话 mode/sendType 原样
    stripSendPrefix(text, mode, sendType);

    // 插件侧的 pname 传的是**发起方裸 uuid**（展示标签一律以 '[' 开头）→ 按该插件**自己的**规则表
    // 把正文里的 [注册原名](...) 改写成改名后的指令（插件只认注册名，改不了这个）。
    // 框架 / AI / WebUI / 关键词匹配传的 "[某某|%1ms]" → uuid 空 → 正文一字不动，零副作用。
    // 人话 替换[]() 重定向指令 也就是框架有用户会修改指令 插件内的[]()没变 我们这里修改一下
    text = redirectPluginCmdsMarkdown(text, senderUuidFromPname(pname), m_info->appid_int);

    QString newtext;
    if(m_info->xxwb.isEmpty())
        newtext = text;
    else if(!text.startsWith(QStringLiteral("[audio,path=")) && !text.startsWith(QStringLiteral("[video,path=")) && !text.startsWith(QStringLiteral("[file,path="))) {

        newtext = text + m_info->xxwb;
    }else{
        newtext = text;
    }
    if(text.contains("#python"))
    {
        MessageEvent ev;
        ev.appid = m_info->appid_int;
        ev.groupId = openid;
        ev.msgId=msgid;
        ev.type = type;
        newtext =python_code(text,ev);
    }
    if(text.contains(QStringLiteral("[get url")) || text.contains(QStringLiteral("[post url"))){
        auto [index, realMsgId] = splitWrappedMsgId(msgid, type);
        QJsonValue keyboard;
        QJsonArray prompt_keyboard;
        QString mb;
        QString textB = normalizeNewlinesToCR(newtext); //处理换行
        bianl(type,index,textB,keyboard,prompt_keyboard,openid,mb,pname);//挂载按钮解析 小尾巴
        auto *processor = new AsyncApiProcessor(textB, [this,type,openid,pname,msgid,is_wakeup,mode,sendType,noref,mb,prompt_keyboard,keyboard,cb,recallSec](const QString &result) {
            QString text = result;
            return send_messagesAsync2(type,openid,pname,text,msgid,is_wakeup,mode,sendType,noref,mb,prompt_keyboard,keyboard,cb,recallSec);
        });
        processor->start();
        return "{}";
    }

    // cb 必须透传下去，否则调用方等不到回调（send_messagesAsync 里才会 ctx.cb = cb）
    //QElapsedTimer t;
    //t.start();
    QString r = send_messagesAsync(type,openid,pname,newtext,msgid,is_wakeup,mode,sendType,noref,cb,recallSec);
    //qDebug () << t.elapsed();
    return r;
}

// 发送耗时统计：账本结构体在 qqbotclient.h（MsgTimeStat）—— 因为「处理/图片/发送」三段要拼进
// 「[插件名|%1ms]」那个方括号，而拼的动作在 core/api2.cpp 的 addmsglog 收尾处。
// 这里只负责在关键节点 mark() / addMedia() / addSend()，再把账本交给 addmsglog。

QString QQBotClient::send_messages(int type, const QString &openid,const QString &pname, QString &text,
                                    const QString &msgid,int is_wakeup,bool mode,int sendType,bool noref,int recallSec)
{
    CosPutPendingGuard _cosPutPoolGuard;   // 发送完成后（含异常路径）把本次用过的 put 链接立即回池
    auto st = std::make_shared<MsgTimeStat>();   // 耗时统计账本（开关关掉时全程空转）
    if(type!=18){
        if(type<0 || type >3 ) return R"({"msg":"发送类型错误 不在0-3之间"})";
    }

    // 同 send_msgAsync：#^ 强制普通文本 / #$ 强制 markdown（标签在发送前摘掉）
    stripSendPrefix(text, mode, sendType);

    // 同 send_msgAsync：pname 是插件侧传的裸 uuid 时，按该插件把 [注册原名]() 改成改名后的指令
    // （改名可以按机器人分开配 → 传本客户端的 appid，取这个号实际生效的名字）
    text = redirectPluginCmdsMarkdown(text, senderUuidFromPname(pname), m_info->appid_int);

    QString newtext;
    if(m_info->xxwb.isEmpty())
        newtext = text;
    else if(!text.startsWith("[audio,path=") && !text.startsWith("[video,path=") && !text.startsWith("[file,path=")) {

        newtext = text + m_info->xxwb;
    }else{
            newtext = text;
        }
    // 自动撤回秒数随 ctx 往下沉，最终由 addmsglog（唯一登记点）在拿到平台回执后登记。
    // ctx.openid 保持为空 = 仍走同步分支，语义不变。
    if(recallSec==1) recallSec=2;
    MessageLogContext mctx;
    mctx.recallSec = recallSec;
    // 主动消息（没有要回复的 msgid）不自动撤回 —— 撤回只针对被动回复
    mctx.isReply = !msgid.isEmpty();

    if(text.contains("#python"))
    {
        MessageEvent ev;
        ev.appid = m_info->appid_int;
        ev.groupId = openid;
        ev.msgId=msgid;
        ev.type = type;
        newtext =python_code(text,ev);
    }

    auto [index, realMsgId] = splitWrappedMsgId(msgid, type);
    QJsonValue keyboard;
    QJsonArray prompt_keyboard;
    QString message_reference,mb;

    newtext=normalizeNewlinesToCR(newtext); //处理换行

    bianl(type,index,newtext,keyboard,prompt_keyboard,openid,mb,pname);//挂载按钮解析 小尾巴
    if(newtext.contains("[get url") || newtext.contains("[post url"))
        newtext = processText(newtext);
    // 处理耗时基准：addmsglog 里 [插件名|%1ms] 的那个 %1 就是它。
    // ⚠ 这行**不归 g_msg_time_stat 管** —— 全项目十几个 "[xx|%1ms]" 串都吃这个值，
    //   关掉统计只能停掉「新增的图片/返回耗时」，不能让它们全变成 0ms。
    auto now = std::chrono::steady_clock::now();
    qint64 now_us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    QString newtext2 = sendOneMedia(type,openid,pname,newtext,now_us,msgid,is_wakeup,mode,sendType,noref,mctx);//检查也没有要发送 的语言视频 文件 原位修改text
    if (newtext.isEmpty()) return newtext2;

    bool mbise= mb.isEmpty();
    if(newtext.isEmpty() && mbise)
    {
        QString response = R"({"message":"发送内容不能为空"})";
        addmsglog(response,index,pname,text,now_us,type,openid,st,true,recallSec, mctx.isReply);
        return response;
    }
    int seq_index=0;
    bool ok=false;
    if(index>0){

        g_logdb[type+1]->setBuffer_250(index,ok);
    }
    if(ok)
        seq_index = 1;
    else if(noref) return "{}";
    else seq_index = 2; //2是可以的 只不过里面用的 发送数量

    QString response,fileinfo;
    // plugin: 键的出口（同步版）：非空 = 有不可用的 key（JSON 数组）→ 本条**一个字都不发**，
    //   直接把 JSON 当接口返回值交给插件（插件处理完再重发）。只在 type==1 时可能非空。
    QString pluginErr;
    auto imgProc = [&](QString &t, int imgType) {
        t = processImageTags(t, imgType, fileinfo, type, openid, message_reference, &pluginErr);
        return pluginErr.isEmpty();
    };
    if(type==1 || type ==3)
    {
        if(!mbise)
        {
            st->mark();   // 图片耗时起点
            if (!imgProc(mb,1)) return pluginErr;//处理图片 + 回复
            st->addMedia();
            QString textA = forbidden->filterText(newtext);
            response = send_messages_mb(type, openid, textA, prompt_keyboard,keyboard,message_reference, realMsgId, is_wakeup,seq_index,mctx,noref);
            st->addSend();
            addmsglog(response,index,pname,text,now_us,type,openid,st,true,recallSec, mctx.isReply);
            return response;
        }
        if(!mode && m_info->markdown_pd_mb || mode && sendType==2) //模板
        {
            st->mark();
            if (!imgProc(newtext,1)) return pluginErr;//处理图片 + 回复
            st->addMedia();
            QString textA = forbidden->filterText(newtext);
            //response = send_messages_mb(type, openid, textA, prompt_keyboard,keyboard,message_reference, realMsgId, is_wakeup);
            response = R"({"message":"暂时不支持模板方式"})";
        }else if(!mode && m_info->markdown_pd || mode && sendType==1) //原生
        {
            st->mark();
            if (!imgProc(newtext,1)) return pluginErr;//处理图片 + 回复
            st->addMedia();
            QString textA = forbidden->filterText(newtext);//违禁词过滤
            response = send_messages_markdown(type, openid, textA, prompt_keyboard,keyboard,message_reference, realMsgId, is_wakeup,seq_index,mctx,noref);
            st->addSend();
        }else {
            st->mark();
            if (!imgProc(newtext,2)) return pluginErr;//处理图片 + 回复
            st->addMedia();
            QString textA = forbidden->filterText(newtext);//违禁词过滤
            QString url = get_url(type, openid, "messages");
            response = send_messages_pd(url,realMsgId,textA,fileinfo,message_reference,seq_index,mctx,noref);
            st->addSend();
        }
        addmsglog(response,index,pname,newtext,now_us,type,openid,st,true,recallSec, mctx.isReply);
        return response;
    }
    if(!mbise)
    {
        st->mark();
        if (!imgProc(newtext,1)) return pluginErr;//处理图片 + 回复
        st->addMedia();
        QString textA = forbidden->filterText(newtext);
        response = send_messages_mb(type, openid, textA, prompt_keyboard,keyboard,message_reference, realMsgId, is_wakeup,seq_index,mctx,noref);
        st->addSend();
    }
    if(!mode && m_info->markdown || mode && sendType==1)
    {
        st->mark();
        if (!imgProc(newtext,1)) return pluginErr;//处理图片 + 回复
        st->addMedia();
        QString textA = forbidden->filterText(newtext);
        response = send_messages_markdown(type, openid, textA, prompt_keyboard,keyboard,message_reference, realMsgId, is_wakeup,seq_index,mctx,noref);
        st->addSend();
    }else{

        st->mark();
        if (!imgProc(newtext,0)) return pluginErr;//处理图片 + 回复
        st->addMedia();
        QString textA = forbidden->filterText(newtext);
        response = send_messages(type, openid, textA,fileinfo,prompt_keyboard, message_reference, realMsgId, is_wakeup,seq_index,mctx,noref);
        st->addSend();
    }
    addmsglog(response,index,pname,newtext,now_us,type,openid,st);
    return response;


}

// send_messagesAsync / send_messagesAsync2 的**公共实现**（派发逻辑只此一份）。
//   两者真正的差别只有两处，全部用参数表达，不再各写一遍 200 行：
//     ① preParsed：Async2 的 mb / 按钮 / 小尾巴是 send_msgAsync 在**取 api 之前**就解析好的
//        （[get url] 分支：按钮必须先解析，正文要等 api 回来才是最终版），这里不能重复 bianl；
//     ② 媒体：Async2 原先调**同步** sendOneMedia（会把主线程堵在转码/上传里），现在两者都走异步链。
//   seq_index 两者完全一致：命中序号 → 1；否则随机 2..99（原先 Async2 写死 2，已统一）。
// ⚠ 回调契约：**每条路径都必须把 ctx.cb 触发恰好一次** —— send_messages* 是唯一会触发它的地方，
//   所以凡是不派发 send_messages* 就返回的路径（纯媒体 / noref / 模板不支持），都在下面手工补一次。
QString QQBotClient::sendMessagesAsyncCore(int type, const QString &openid, const QString &pname, QString text,
                                          const QString &msgid, int is_wakeup, bool mode, int sendType,
                                          bool noref, Callback cb, bool preParsed,
                                          const QString &mbIn, const QJsonArray &promptKbIn,
                                          const QJsonValue &kbIn, int recallSec)
{

    if(openid.isEmpty()) return QStringLiteral("欲发送的对象为空(群id 或 私聊id为空) openid");
    if(text.isEmpty()) return QStringLiteral("发送内容为空");

    CosPutPendingGuard _cosPutPoolGuard;   // 发送完成后（含异常路径）把本次用过的 put 链接立即回池
    // 耗时统计账本（开关关掉时全程空转）：挂到 ctx 上（见下面的 ctxT），由 addmsglog 收尾结算。
    auto st = std::make_shared<MsgTimeStat>();

    QString newtext = text;
    if(!preParsed && text.contains(QStringLiteral("#python")))
    {
        MessageEvent ev;
        ev.appid = m_info->appid_int;
        ev.groupId = openid;
        ev.msgId=msgid;
        ev.type = type;
        newtext =python_code(text,ev);
    }

    // 处理耗时基准（[插件名|%1ms] 的 %1）—— 同上，不归 g_msg_time_stat 管
    auto now = std::chrono::steady_clock::now();
    qint64 now_us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
    MessageLogContext ctx;
    ctx.index = 0;
    ctx.pname = pname;                     // 拷贝
    ctx.jsonString = text;
    ctx.now_us = now_us;
    ctx.type = type;
    ctx.openid = openid;
    ctx.cb =cb;
    // 自动撤回秒数跟着 ctx 走：所有 ctx 拷贝（含媒体链 ctxNoCb / ctxT）都带着它，
    // 最终由 addmsglog 统一登记。多段媒体 = 多条独立消息 → 每段各登记各的，不会只撤正文。
    ctx.recallSec = recallSec;
    // 主动消息（msgid 为空）不自动撤回；被动回复才撤。
    ctx.isReply = !msgid.isEmpty();
    auto [index, realMsgId] = splitWrappedMsgId(msgid, type);
    ctx.index = index;
    QJsonValue keyboard = kbIn;
    QJsonArray prompt_keyboard = promptKbIn;
    QString message_reference,mb = mbIn;
    QString textB;
    if (preParsed) {
        // 换行归一化 + bianl 都已由调用方做过（send_msgAsync），这里照搬原文，重复解析会把
        // 同一场合的按钮/小尾巴再拆一遍（按钮会叠加、小尾巴会重复追加）
        textB = newtext;
    } else {
        textB = normalizeNewlinesToCR(newtext); //处理换行
        bianl(type,index,textB,keyboard,prompt_keyboard,openid,mb,pname);//挂载按钮解析 小尾巴
    }



    // ── 媒体标签：异步（回调版）；正文与媒体**并行**，谁也不等谁 ──
    // 原先是同步 sendOneMedia —— 带媒体的异步发送会把**调用线程**（Python 那条共享 asyncio 线程、
    // 插件页线程、以及 Async2 走的主线程）堵在 ffmpeg 转码 / 上传网络等待里。改成回调版后立刻返回 "{}"。
    // 2026-10-31 再改一层：以前正文是挂在媒体链的完成回调上的（链走完才发正文），音频要转码/切段/逐段
    //   上传，正文就被拖到最后一秒。现在媒体链丢进异步链自己跑，正文**当场**用「静态摘掉全部媒体标签」
    //   的纯文本发出去，两边都只是派发 POST，回包各自进日志 —— 函数立刻返回 "{}"。（见本函数末尾）
    const QString msgIdCopy = realMsgId;   // structured binding 不能被 lambda 捕获（C++17），先拷贝
    const int indexCopy = index;
    const QString mbCopy = mb;


    auto sendTextPart = [this, type, openid, prompt_keyboard, keyboard, msgIdCopy, indexCopy, mbCopy,
                         is_wakeup, mode, sendType, noref, ctx, st](const QString &textB, const QString &mediaResp,
                                                                     bool batchPart) {
        // 账本跟着 ctx 往下走：send_messages* 收尾（addmsglog）时把「图/返/总」拼进 pname 方括号。
        // 开关关掉时 ctxT 就是 ctx 的副本，cb 原样，零额外开销。
        MessageLogContext ctxT = ctx;
        ctxT.tstat = st;
        // 正文被媒体标签吃光：媒体那步已经在 sendOneMediaAsync 里发完了，但下面**所有**分支都以
        // send_messages* 结尾，ctx.cb 只在那些函数里被触发 —— 直接 return 的话调用方的回调
        // 永远不会来（插件按 _ASYNC_TIMEOUT 干等 60s，Python 的 await 同理）。
        // 这里把媒体那次的响应原样交出去；mediaResp 为空 = 压根没有媒体（消息本来就是空的）→ 回 {} 当作"已处理"。
        if (textB.isEmpty()) {
            if (ctxT.cb) ctxT.cb(mediaResp.isEmpty() ? QStringLiteral("{}") : mediaResp,
                                 QNetworkReply::NoError);
            return;
        }

        bool mbise= mbCopy.isEmpty();
        // plugin: 缓存键只在「正文还压在调用线程手里」（还没把媒体派发出去、也没进别的回调）时才认：
        //   batchPart=true = 这条正文是媒体已经先发出去之后补的，停不下来、返回值也无处可交 → 不认。
        const bool allowPlugin = !batchPart;
        int seq_index=0;
        bool ok=false;
        if(indexCopy>0){

              g_logdb[type+1]->setBuffer_250(indexCopy,ok);
        }
        if(ok)
            seq_index = 1;
        else if(noref && !batchPart) {
            // 与上面纯媒体同理：这条路径不派发 send_messages*，ctx.cb 不会被触发 → 调用方干等超时
            if (ctxT.cb) ctxT.cb(QStringLiteral("{}"), QNetworkReply::NoError);
            return;
        }
        else seq_index = 2;//2是可以的

        QString fileinfo;
        if(type==1 || type ==3)
        {
            if(!mbise)
            {
                st->mark();   // 图片耗时起点（回调里 addMedia 收口）
                processImageTagsAsync(mbCopy,1,type,openid,
                    [this, type, openid, prompt_keyboard, keyboard, msgIdCopy, is_wakeup, seq_index, ctxT, st, noref]
                    (const QString &tb, const QString &, const QString &mr, const QString &err) {
                        if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                            if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                            return;
                        }
                        st->addMedia();
                        QString textA = forbidden->filterText(tb);
                        send_messages_mb(type, openid, textA, prompt_keyboard,keyboard,mr, msgIdCopy, is_wakeup,seq_index,ctxT,noref);
                    }, allowPlugin);
                return;
            }
            if(!mode && m_info->markdown_pd_mb || mode && sendType==2) //模板
            {
                // 与同步版一致：模板方式暂不支持（同步版这里返回 {"message":"暂时不支持模板方式"}，
                // 异步版无返回值，记一条日志）。这里也**不再**预处理图片 —— 反正不发，
                // processImageTags 只会白跑一遍图片下载/处理。
                AppendEventLog(QStringLiteral("异步发送：模板方式（markdown_pd_mb / sendType==2）暂不支持，已跳过正文发送"));
                // 没有派发 send_messages*，必须自己把本次的「响应」交出去（与同步版返回值对齐）
                if (ctxT.cb) ctxT.cb(QStringLiteral(R"({"message":"暂时不支持模板方式"})"),
                                     QNetworkReply::NoError);
            }else if(!mode && m_info->markdown_pd || mode && sendType==1) //原生
            {
                st->mark();
                processImageTagsAsync(textB,1,type,openid,
                    [this, type, openid, prompt_keyboard, keyboard, msgIdCopy, is_wakeup, seq_index, ctxT, st, noref]
                    (const QString &tb, const QString &, const QString &mr, const QString &err) {
                        if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                            if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                            return;
                        }
                        st->addMedia();
                        QString textA = forbidden->filterText(tb);//违禁词过滤
                        send_messages_markdown(type, openid, textA, prompt_keyboard,keyboard,mr, msgIdCopy, is_wakeup,seq_index,ctxT, noref);
                    }, allowPlugin);
            }else {
                st->mark();
                processImageTagsAsync(textB,2,type,openid,
                    [this, type, openid, msgIdCopy, seq_index, ctxT, st, noref]
                    (const QString &tb, const QString &fi, const QString &mr, const QString &err) {
                        if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                            if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                            return;
                        }
                        st->addMedia();
                        QString textA = forbidden->filterText(tb);//违禁词过滤
                        QString url = get_url(type, openid, "messages");
                        send_messages_pd(url,msgIdCopy,textA,fi,mr,seq_index,ctxT,noref);
                    });
            }
            return;
        }

        if(!mbise) //模板 一般用不到
        {
            st->mark();
            processImageTagsAsync(textB,1,type,openid,
                [this, type, openid, prompt_keyboard, keyboard, msgIdCopy, is_wakeup, seq_index, ctxT, st, noref]
                (const QString &tb, const QString &, const QString &mr, const QString &err) {
                    if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                        if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                        return;
                    }
                    st->addMedia();
                    QString textA = forbidden->filterText(tb);
                    send_messages_mb(type, openid, textA, prompt_keyboard,keyboard,mr, msgIdCopy, is_wakeup,seq_index,ctxT, noref);
                }, allowPlugin);
        }
        if(!mode && m_info->markdown || mode && sendType==1)
        {
            st->mark();
            processImageTagsAsync(textB,1,type,openid,
                [this, type, openid, prompt_keyboard, keyboard, msgIdCopy, is_wakeup, seq_index, ctxT, st, noref]
                (const QString &tb, const QString &, const QString &mr, const QString &err) {
                    if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                        if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                        return;
                    }
                    st->addMedia();
                    QString textA = forbidden->filterText(tb);//违禁词过滤
                    send_messages_markdown(type, openid, textA, prompt_keyboard,keyboard,mr, msgIdCopy, is_wakeup,seq_index,ctxT, noref);
                }, allowPlugin);
        }else{
            st->mark();
            processImageTagsAsync(textB,0,type,openid,
                [this, type, openid, prompt_keyboard, msgIdCopy, is_wakeup, seq_index, ctxT, st, noref]
                (const QString &tb, const QString &fi, const QString &mr, const QString &err) {
                    if (!err.isEmpty()) {          // plugin: 键不可用 → 本条不发，JSON 当发送结果
                        if (ctxT.cb) ctxT.cb(err, QNetworkReply::NoError);
                        return;
                    }
                    st->addMedia();
                    QString textA = forbidden->filterText(tb);//违禁词过滤
                    send_messages(type, openid, textA,fi,prompt_keyboard, mr, msgIdCopy, is_wakeup,seq_index,ctxT, noref);
                }, allowPlugin);
        }
    };

    // ── 媒体与正文并行派发：谁都不等谁，函数立刻返回 "{}" ──
    //   有媒体时先做一件纯本地的事：把**全部**媒体标签静态摘掉，得到「这条消息真正的正文」。
    //   （链内是逐条异步摘的，等不到；这里必须一次算好才能立刻发正文。）
    //   正则与 sendOneMediaAsync / sendOneMedia 内部**同一份**（改一处必须改三处）。
    QString textOnly = textB;
    bool hasMedia = false;
    {
        static QRegularExpression mediaRe(R"(\[(f(?:ile)?|a(?:udio)?|v(?:ideo)?|flie)\s*,\s*([^\]]+)\])",
                                          QRegularExpression::CaseInsensitiveOption);
        QList<QPair<int, int>> rgs;
        QRegularExpressionMatchIterator it = mediaRe.globalMatch(textOnly);
        while (it.hasNext()) {
            const QRegularExpressionMatch mm = it.next();
            rgs.append(qMakePair(static_cast<int>(mm.capturedStart()), static_cast<int>(mm.capturedLength())));
        }
        for (int i = rgs.size() - 1; i >= 0; --i)      // 从后往前摘，前面的下标不会被挪动
            textOnly.remove(rgs[i].first, rgs[i].second);
        hasMedia = !rgs.isEmpty();
    }
    const bool textAlive = !textOnly.trimmed().isEmpty();

    if (!hasMedia) {

        // 没有媒体标签：老路径（sendOneMediaAsync 也是当场回调），行为完全不变
        sendTextPart(textB, QString(), /*batchPart=*/false);
        return "{}";
    }

    // 有媒体 → 先把媒体链**派发**出去（只是 postToMedia，立刻返回），不等它转码/上传/发送；
    //   有正文：链里一条媒体都不带回调（cb 归正文，见 MediaSendChain::hasText），收尾也用不上
    //   纯媒体：ctx 原样下去，cb 仍由**最后一段** send_Media 的回包里触发（契约「恰好一次」）
    sendOneMediaAsync(type, openid, pname, textB, now_us, msgid, is_wakeup, mode, sendType, noref,
                      textAlive ? ctxNoCb(ctx) : ctx,
                      [](const QString &, const QString &) {});   // 收尾不再驱动正文 → 空回调
    if (textAlive)
        sendTextPart(textOnly, QString(), /*batchPart=*/true);       // 正文立刻发，不等媒体
    return "{}";
}
// ── 两个公开入口：都只是「预处理差异」的描述，派发逻辑全在 sendMessagesAsyncCore ──
QString QQBotClient::send_messagesAsync(int type, const QString &openid,const QString &pname, QString &text,
                                   const QString &msgid,int is_wakeup,bool mode,int sendType,bool noref,Callback cb,int recallSec)
{

    return sendMessagesAsyncCore(type, openid, pname, text, msgid, is_wakeup, mode, sendType, noref, cb,
                                 /*preParsed=*/false, QString(), QJsonArray(), QJsonValue(), recallSec);
}

QString QQBotClient::send_messagesAsync2(int type, const QString &openid, const QString &pname, QString &text,
                                         const QString &msgid, int is_wakeup, bool mode, int sendType, bool noref, const QString &mb2,
                                         const QJsonArray &prompt_keyboard, const QJsonValue  &keyboard, Callback cb, int recallSec)
{
    // 与 send_messagesAsync 共用 sendMessagesAsyncCore，差别只在预处理：
    //   mb / 按钮 / 小尾巴 已由 send_msgAsync 在**取 api 之前**解析好（[get url] 分支：按钮必须先
    //   解析，而正文要等 api 异步回来才是最终版本）→ preParsed=true，不再 bianl，
    //   也不重复跑 #python 和 normalizeNewlinesToCR（那两件在 send_msgAsync 里已经做完了）。
    // 顺带修掉两个老问题：媒体改走异步链（原来同步 sendOneMedia 会把主线程堵在转码/上传里），
    // 且不会再出现「纯媒体时 send_Media 先触发一次 ctx.cb、正文再触发一次」的双回调。
    return sendMessagesAsyncCore(type, openid, pname, text, msgid, is_wakeup, mode, sendType, noref, cb,
                                 /*preParsed=*/true, mb2, prompt_keyboard, keyboard, recallSec);
}

