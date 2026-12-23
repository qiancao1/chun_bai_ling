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

#ifndef GLOBAL_H
#define GLOBAL_H

#include "accountpage.h"
#include "aiwidget.h"
#include "blacklistpage.h"
#include "homepage.h"
#include "keywordpunishconfigwidget.h"
#include "materialwidget.h"
#include "nickreviewwidget.h"
#include "pluginpage.h"
#include "scheduleconfigwidget.h"
#include "screenshotsyncclient.h"

#ifdef _WIN32
#include "sharedmemorybridge.h"
#endif

#include <QRunnable>
#include <QMessageBox>
#include <QComboBox>
#include "cardwidget.h"
#include "chatpage.h"
#include "forbiddenwordpage.h"
#include "htmltoimagewidget.h"
#include "keywordmatchconfigwidget.h"
#include "logdb.h"
#include "logpage.h"
#include <QJsonObject>
#include <qapplication.h>
#include <qjsondocument.h>

#include "node_plugin_manager.h"
#include "node_process.h"
#include "qqbotclient.h"
#include "botdb.h"
#include "lmdbkv.h"
#include "memkv.h"
#include <QPointer>
#include <functional>        // g_aiQqRouter（AI 工作台 QQ 对话模式的路由回调）
#include <atomic>            // aiQqOwnSet/aiQqOwnMatch 内部用（工作台接管了谁的私聊）

#include "set.h"
#include "websocketserver.h"
#include "pluginmarketwindow.h"
class Global
{
public:
    Global();
};
enum BitMask {
    BIT_Ainiren = 1 << 0, //ai 拟人
    BIT_ruqun = 1 << 1, //入群提示 和 入群验证冲突
    BIT_tuiqun = 1 << 2,// 退群提示
    BIT_AI_BAI = 1 << 3,  //是ai白名单成员
    BIT_SHUA_P = 1<<4,  //刷屏检查
    BIT_AUTO_JOJN_KG = 1<<5,  //有人申请加群提示
    BIT_AUTO_JOJN = 1<<6,  //自动同意加群
    BIT_ADMIN= 1<<7,  //机器人是否管理员
    BIT_PUNISH = 1<<8, //违禁词检测
    BIT_RUQUN_YZ = 1<<9,  //入群验证
    BIT_AUTO_RECALL = 1<<10,  //本群开启自动撤回（配合账号设置里的「自动撤回(秒)」，addmsglog 查这一位）
    BIT_AUTO_RECALL_LV = 1<<11 //自动撤回挡位的第 2 位（和 BIT_AUTO_RECALL 组合成 0~3，见 recallLevelFromBitmap）
};

// 群「自动撤回」挡位 = BIT_AUTO_RECALL(低位) + BIT_AUTO_RECALL_LV(高位) 两位组合：
//   0 = 群没设置     → 回落到账号设置里的「概率撤回(%)」
//   1 = 撤回全部 100%
//   2 = 撤回 75%
//   3 = 撤回 50%
// ⚠ 不是自然编码（3 不是 100+75），是历史兼容：BIT_AUTO_RECALL 单独开 = 以前的行为 = 全撤。
// 另：每个群还能单独设**任意百分比**（1~99），存在 bitmap 的 bits 16~22（7 位，0=没设自定义）。
//   优先级：自定义百分比 > 挡位（2/3）> 挡位 1（有账号概率就用账号 1~99，否则 100%）> 账号 recall_prob。
inline int recallLevelFromBitmap(int bitmap)
{
    return ((bitmap & BIT_AUTO_RECALL) ? 1 : 0) | ((bitmap & BIT_AUTO_RECALL_LV) ? 2 : 0);
}

// 挡位 → 撤回概率百分比（0 = 不撤）
inline int recallLevelPercent(int level)
{
    switch (level) {
    case 1:  return 100;
    case 2:  return 75;
    case 3:  return 50;
    default: return 0;
    }
}

// 群级自定义撤回百分比（0 = 没设，用挡位/账号兜底）；存在 bitmap 高位 bits 16~22
static constexpr int kRecallPctShift = 16;
static constexpr unsigned kRecallPctMask = 0x7Fu << kRecallPctShift;
inline int recallCustomPercent(unsigned bitmap)
{
    return int((bitmap & kRecallPctMask) >> kRecallPctShift);
}
inline unsigned recallSetCustomPercent(unsigned bitmap, int pct)
{
    bitmap &= ~kRecallPctMask;
    if (pct > 0) bitmap |= (unsigned(qBound(1, pct, 100)) << kRecallPctShift);
    return bitmap;
}

struct dblog
{
    int time=0;//除以60存
    int appid=0;
    int type=0;
    QByteArray user;//固定长度16字节
    QByteArray groupId; //固定长度16字节
    QString msg;        // 日志消息内容

};

struct cos_data{
    bool e=false;
    int errcs=0;
    QString secretId;
    QString secretKey;
    QString host;      // 完整域名
    QString baseUrl;   // https://bucket.cos.ap-guangzhou.myqcloud.com
};


extern NickReviewWidget *m_nickReviewWidget;
// 「内置功能 → 素材」页：管理当前机器人的 Markdown 图片素材（平台 /v2/media-images）
extern MaterialWidget *material_ui;
extern QString g_admin;
extern QString g_ip;
extern AiWidget *ai_ui;
extern ScreenshotSyncClient *ScreenA;
extern HomePage *homePage;
extern AccountPage *accountPage;
extern LogPage *logPage;
extern PluginPage *pluginPage;
extern ChatPage *chatPage;

extern KeywordMatchConfigWidget *keyword;
extern KeywordPunishConfigWidget *keyword_Punish;
extern set *setA;
extern QStackedWidget *stackedWidget;
extern ForbiddenWordPage *forbidden;
extern int m_currentBotIndex;
extern QString g_neiw;

extern QString g_currency_name;

extern qint64 g_points_per_ad;
extern int g_EventLogs_index;
extern int g_channelLogs_index_index;
extern int g_privateLogs_index;
extern int g_channel_privateLogs_index;
extern int g_groupLogs_index;
extern int g_appid;
extern int Color_0;//默认
extern int Color_1;//默认
extern ScheduleConfigWidget *schedule;
// 卸载插件时把它登记过的定时任务一起清掉（按 owner=插件名 精确匹配，返回删掉几条）。
// 实现在 ui/scheduleconfigwidget.cpp：那边能直接摸 tasksMap + dsdb，不用在别处 include 那个头
// （scheduleconfigwidget.h 里有 QTextEdit/QLineEdit 的宏替换，谁 include 谁倒霉）。
int removeScheduleTasksByOwner(const QString &owner);
extern int miaomiao32;
extern int miaomiao;
// 上传缓存：纯内存（db/memkv.h）。原来挂的是缓存 KV 库（SQLite），
// 命中一条也要拿全局 m_mutex + 过一遍 B-tree，实测 0.7ms → 多线程全卡在这把锁上。
// 存的内容只有「上传后的 COS 链接 / file_info」，值里自带 1430 分钟过期，重启丢失只是重传一次。
extern MemKV *cache_db;
// 上传富媒体（语音 / 视频 / 文件）时，是否计算整文件 md5 / sha1 / md5_10m —— 即
// upload_prepare 请求里的那三个参数。
//   · false（默认）：**这三个参数不传也能正常上传**（平台只拿它们做秒传/去重提示），
//     省掉 2~3 遍整文件扫描（大文件几百 MB，这几遍纯烧 CPU，还占着发起上传的线程）。
//   · 腾讯并不校验/采信我们传上去的 md5（它自己算），所以视频 ≤80M 的快传路径同样不用算 ——
//     part_finish 那个 md5 字段在开关关着时也直接省掉，不会失败。
//   · 想整体恢复老行为：把 global.cpp 里的默认值改成 true 即可，算与传两处都跟着它走。
extern bool g_upload_calc_hash;
// 发送耗时统计总开关（诊断用，默认关，详见 global.cpp 里的说明）。
//   on  → addmsglog 拼成「[插件名|处理ms|图片上传ms|发送ms]内容」（各保留 2 位小数）；
//   off → 只拼「[插件名]内容」，一个时钟都不取。
extern bool g_msg_time_stat;
extern LmdbKV *aidb;
extern LmdbKV *dsdb;
extern LmdbKV *accdb;
extern quint16 g_ws_port;
extern QString ws_token;
extern cos_data g_cos;
extern std::array<std::unique_ptr<LogDB>, 5> g_logdb;
// 发送错误独立库（botdb/logdb_err）：**只** 记「发不出去」的消息。
//   由 addmsglog（core/api2.cpp）在「平台没回 id = 失败」时额外写一条，原来的
//   「把响应拼进对应日志的 direction」逻辑一字不动（两份并存，互不影响）。
//   日志页第 6 个 tab「发送错误」读它。库没打开时为 nullptr，所有写入点都要判空。
extern std::unique_ptr<LogDB> g_errlogdb;
extern WebSocketServer *ws_server;
// 黑名单已改成按账号隔离，入口见 blacklistpage.h 的 Blacklist:: 命名空间
#ifdef _WIN32
extern SharedMemoryBridge *bridge;
#endif
extern QJsonObject g_config;
extern QList<PluginInfo> m_pluginList;
extern QList<std::shared_ptr<AccountInfo>> m_accounts;
extern QHash<int, QQBotClient*> m_botClients;
extern QHash<int, BotDB*> g_botdb;
extern QHash<int, CardWidget*> g_CW;
extern QString g_sandboxuuid;

// ── AI 工作台「QQ 对话模式」路由 ──────────────────────────────────────
// ui/appwindow.cpp 在设置里填了 appid + openid 并打开开关时，把回调挂到这里。
// Messages()（core/global.cpp）在**内置指令之前**先问它一句：返回 true = 这条消息
// 归工作台处理，调用方直接 return —— 内置指令 / 关键词 / 插件 / AI 兜底全都不碰。
// 参数：appid、事件类型（私聊=2）、user(union_openid)、sendId(私聊可直接发送的目标)、正文、msgid。
// 空 = 没有工作台接管（默认）。回调内部自己判 appid/openid/对话模式，不匹配就 return false。
extern std::function<bool(int appid, int type, const QString &user,
                          const QString &sendId, const QString &text,
                          const QString &msgid)> g_aiQqRouter;

// 工作台正在接管**哪个号 + 哪个私聊对象**（AppWindow 写，botnomsg 只读）。
// ⚠ 必须按人判，不能用一个全局 bool：早期版本就是 bool，结果工作台一进对话模式，
// **所有人的私聊**都不再触发「未命中兜底」（别人问一句就彻底没回应）。
// ids 里放两种写法（union_openid / author.id），events 里这两个字段都可能是配置值。
void aiQqOwnSet(int appid, const QStringList &ids, bool owned);   // owned=false 或 ids 空 = 交还
bool aiQqOwnMatch(int appid, int type, const QString &openid);    // 这条私聊是不是工作台在管

extern bool 强制审核昵称;
extern double totalMemMB;
extern qint64 g_totalRuntime;
extern std::string g_keyuuid;
extern char* g_keyuuid2;
extern QString ffmpegdiv;
extern BlacklistPage *Black;
extern int 聊天发送模式;
extern int 定时检查变量;
extern bool 框架退出;
// 「快速重启」请求：restartFramework() 置 true 后退出事件循环，main() 尾部做完唯一那份清理，
// 再据此拉起新进程。它只表示「要不要重启」，不参与清理逻辑。
extern bool g_restartRequested;


extern QList<PluginInfo2> m_allPlugins;
extern MessageEvent *g_cqev;

void showAutoCloseMessageBox(const QString &title, const QString &text, int timeoutMs = 5000);
void AppendEventLog(const QString &msg, int color=Color_0);

// ================= AI 工作台：插件运行时日志（read_log 工具的数据源）=================
// 为什么要有：GUI 进程没有控制台，插件的 print() 和没被 AppendEventLog 记下的 traceback
// 全都直接掉进虚空 —— AI 只能猜「点开始游戏没反应」是为什么。
// 做法：Python 侧把 sys.stdout / sys.stderr 套一层 Tee（原样透传 + 存一份到这里），
// 规则处理函数的异常也先抄一份 traceback 过来。只在内存里留最近 3000 行，不落盘。
//   aiLogPush   追加（可只给半行，内部按 '\n' 切）
//   aiLogTail   取最近 maxLines 行；keyword 非空时只留含它的行（不区分大小写），
//               totalOut 回填「命中了多少行」（不受 maxLines 限制）
void aiLogPush(const QString &text);
QString aiLogTail(const QString &keyword, int maxLines, int *totalOut = nullptr);

// ================= 定时任务归属（run_timer 认领用）=================
// 插件里 api.add_timer(...) 只给了 appid/备注/时间/代码，没给「我是谁」，
// 于是一个插件注册的定时任务在调度器里怎么都认不回自己的主人（run_timer 永远「没找到」）。
// 做法：进插件代码前把「当前插件」标上（uuid 优先，否则插件名），api.add_timer 时抄进
// ScheduleTask::owner；run_timer 按 owner 精确认领，老任务仍按「代码/备注里含名字」兜底。
// 用 thread_local：多线程各算各的，进了插件再出来自动恢复（AiPluginScope 负责）。
void    aiSetRunningPlugin(const QString &tag);
QString aiRunningPlugin();

class AiPluginScope
{
public:
    explicit AiPluginScope(const QString &tag, bool guardEmpty = true)
        : m_old(aiRunningPlugin())
    {
        if (!tag.isEmpty() || !guardEmpty) aiSetRunningPlugin(tag);
    }
    ~AiPluginScope() { aiSetRunningPlugin(m_old); }
    AiPluginScope(const AiPluginScope &) = delete;
    AiPluginScope &operator=(const AiPluginScope &) = delete;

private:
    QString m_old;
};
QString upload(const QString &path);
QString upload(const QByteArray &data);
int mapTypeToTabIndex(int type);
void loadconfig();
void saveConfig();
// 重启整个框架：停机器人 → 关各个库 → 卸载插件 → 拉起新进程 → 退出当前进程。
// 指令「#确认重启框架」和标题栏的「快速重启」按钮共用这一份，别各写一套（顺序错了会让新进程打不开同名 LMDB 环境）。
void restartFramework();
QString extractBetween(const QString &source, const QString &left, const QString &right);//文本取中间
QStringList takeAllTextMiddle(const QString &original, const QString &leftMarker,const QString &rightMarker,bool includeSides);//文本取中间 批量
QString replaceBetweenAll(const QString &original,const QString &left,const QString &right,const QString &replacement,int maxReplacements = -1);
QString replaceFileTag(const QString &content, const QString &format = "[文件]%1(%2)");
QString joinIntListFast(const QList<int>& list, const QString& sep);//整数到文本数组
QString subTextReplace(const QString &source,const QString &find,const QString &replace,int replaceCount = -1,int startPos = 1); //子文本替换
QString normalizeNewlinesToCR(const QString &input);//处理换行符
// 写日志库/界面/WebUI 之前的脱敏副本：把文本里的内嵌 base64 图片负载压成
// "<base64 已省略 N 字符>"，避免几 MB 的 b64 正文塞进日志数据库（含发送错误库）把库撑爆、界面卡死。
// 只作用于日志副本，不改真正发送 / 解析用的文本。文本里没有 b64/base64 时原样返回（零成本）。
QString redactInlineBase64ForLog(const QString &text);
// 未命中兜底：累计到第 3 次仍没人处理这条消息 → 按 fallbackReply 回一句。
// 文案里可以写占位符 **[匹配指令]**，发送时替换成「跟用户输入最接近的几条指令」
// （框架自带指令 + 插件注册的生效命令词，模糊匹配取前 kHintMaxCount = 9，见 global.cpp 的 hint* 那组函数）。
// 用户输入直接从日志库按 msgid 里的 seq 读回（LogDB::readLog 先查内存缓存，等于零 I/O）。
void botnomsg(int appid, int type, const QString &openid, const QString &msgid, int addint=0);
// 被动回复（带 msgid 的发送）限速：**按 bucket 分桶**，每桶平均约 perSec 条/秒，会阻塞调用线程。
// 主动推送有频率限制，被动回复基本没有（官方是**每个群** 100 条/秒）→ 保险起见每桶默认按 60 条/秒发。
// bucket 传 appid：腾讯的额度是按机器人号算的，不同号之间不共享，
//   所以「10 个号 × 60 条/秒 = 600 条/秒」是合法的；合成一个全局桶反而把总量焊死在 60。
// bucket 传空 = 退回旧的「所有调用共用一个桶」行为（仅为兼容，别在新代码里用）。
// ⚠ 同一个桶里仍然串行 —— 这是故意的：单桶总量受限后，任何单个群也不可能超 100 条/秒。
// 只有「真的带上了 msgid」的发送才需要调它；msgid 为空（主动推送）不要调。
void paceMsgIdReply(int perSec = 60, const QString &bucket = QString());

// ================== AI 插件工具调用：发送拦截 ==================
// 背景：AI 把插件的某条指令当工具调时，Python（return 文本）/ 原生库（onMessagev3 返回值）
// 能直接拿到结果；但 JS / 32 位易语言 / 只调发送 API 的插件**没有返回值**，它们只会「把话发出去」。
// 做法：**在发送入口扣下，不真发出去** ——
//   1) 调插件前 toolGateBegin() 领一个 token，并把交给插件的 msgid 改写成
//         "|-<token>|<真实 msgid>"          （toolGateMsgId）
//      负数下标让 splitWrappedMsgId 返回 index<0 → 所有「按 index 改日志 / 并进入站那条」的分支
//      自动跳过，而真实 msgid 仍在第二个 '|' 之后（插件要用也不缺东西）。
//      ⚠ 收消息时的正常包装是 "<type>|<log>|<真实msgid>"（type = 消息来源）。这里的标记**第 1 段留空**
//        → 拆解时认不出 type、跳过「type 对不对」那道校验（见 splitWrappedMsgId 的 expectType）。
//   2) 插件调 API_ID_SEND_MESSAGES 时，工具侧先 toolGateTokenFromMsgId() 从 msgid 里认出 token，
//      命中全局表 → 正文塞进表里、**直接当发送成功返回**（一个字都不出这台机器，不 POST、不写日志）；
//      没命中（token 过期/不是这次调用）→ 照常发送。
//   3) AI 线程 toolGateWait() 阻塞在条件变量上，被唤醒就取（首条之后静默 quietMs 即认为说完）。
//      ⚠ 这条等待是**阻塞**的，上限 3 秒（AiWidget::runPluginTool 里 clamp）。
//   注：插件**主动推送**（msgid 传空）拦不到 —— 那种不管它，照常发。
int  toolGateBegin();                                    // 领一个 token（> 0）
void toolGateEnd(int token);                             // 收工（没收到也要调）
QString toolGateMsgId(int token, const QString &realMsgId); // 拼 "|-token|真实msgid"
int  toolGateTokenFromMsgId(const QString &msgid);       // 反解 token（不是本机制的 = 0）
bool toolGateIntercept(int token, const QString &text);  // 发送入口调；命中=true（别发了）
QStringList toolGateWait(int token, int waitMs, int quietMs); // 阻塞等被扣下的正文

// ================== 插件测试（插件页「测试插件」按钮）：发送拦截 ==================
// 目的：把某个插件的**每一条指令**都「假跑」一遍，看它会不会把用户输入原样复读回来。
// 与上面那套 toolGate 是**互相独立**的两套（可以同时在跑，互不干扰）：
//   1) 测试开始 pluginTestBegin(插件 uuid) —— 只拦**这个插件**发出的消息（别的插件照常发）；
//   2) 每条指令测试前 pluginTestSetSeq(i)，交给插件的 msgid 用 pluginTestMsgId(i, 真实id)
//      打成 "|T<i>|<真实 msgid>"：splitWrappedMsgId 解析出 index < 0 → 所有「按 index 改日志 /
//      并进入站那条」的分支自动跳过，而真实 msgid 仍在第二个 '|' 之后（插件要用也不缺）。
//   3) 插件调 API_ID_SEND_MESSAGES / _ARK 时，api.cpp 里调 pluginTestIntercept()：
//      按 msgid 里的序号归属（插件没回传 msgid → 退化成「当前正在测的序号」），
//      正文塞进收集表、**直接当发送成功返回**（不 POST、不写日志、一个字都不出这台机器）；
//   4) UI 遍历完用 pluginTestTakeTexts(i) 取走每条拦到的正文 → 判「回复里有没有探测串」。
//   ⚠ 只扣「文本 + 卡片」两种；撤回 / 改名 / 加群这些非发送类 API 照常执行。
//   ⚠ 与 bot 是否在线无关：拦截放在「在线检查」之前，没登录也能测。
bool        pluginTestActive();                                   // 是否正在测试
void        pluginTestBegin(const QString &uuid);                 // 开始（只拦这个插件）
void        pluginTestEnd();                                      // 收工 + 清空收集表
void        pluginTestSetSeq(int seq);                            // 「当前正在测第几条」
int         pluginTestCurrentSeq();
QString     pluginTestMsgId(int seq, const QString &realMsgId);   // 拼 "|T<seq>|<真实msgid>"
bool        pluginTestIntercept(const QString &uuid, const QString &msgid, const QString &text);
QStringList pluginTestTakeTexts(int seq);                         // 取走该条拦到的正文（取完清空）
int         pluginTestInterceptedCount();                         // 本次一共拦下多少条

qint64 mergeToId(int appid, int type);
void parseFromId(qint64 id, int &appid, int &type);
void doWork(int totalDelay);//延迟 ms
bool downloadFile(const QString &url, const QString &savePath, QString &errorMsg);
QByteArray R_file(const QString &path);
bool W_file(const QString &path,const QByteArray &data);
int accinfo(int appid);
void processPendingEvents();
QString python_code(const QString &py_code);
QString python_code(const QString &py_code,const MessageEvent &msg);


qint64 python_sign_code(const QString &py_code, const MessageEvent &msg,
                        bool signedToday, int total, int streak, qint64 points,
                        QString *replyOut, bool *ok);




class JsApiTask : public QRunnable {
public:
    JsApiTask(NodePluginManager* mgr, const QString& uuid, int id,
              const QString& method, const QJsonArray& params,
              QPointer<NodeProcess> proc)
        : m_mgr(mgr), m_uuid(uuid), m_id(id), m_method(method), m_params(params), m_proc(proc)
    {
        setAutoDelete(true);
    }

    void run() override {
        // 在线程池线程中执行耗时的 API 调用
        // reqId 一定要带下去：异步 send_message（bridge 的 send_message_async）靠它把
        // "#js|<uuid>|<id>" 交给框架，发送完成后才能用**同一个 id** 把结果写回这个 Worker。
        QString result = m_mgr->processApiRequest(m_uuid, m_method, m_params, m_id);

        // 已经派发、回包稍后由 deliverApiResult 送 → 这里绝不能先回一个 "{}"：
        // bridge 的 pending 收到第一次回包就把这个 id 删了，真实结果到了也没人收。
        if (result == QLatin1String(QC_JS_ASYNC_SENTINEL))
            return;

        // 将响应发送回主线程（因为 QProcess::write 必须在主线程）
        // ⚠ 必须把 uuid 一起带回去：现在整个程序只有一个 node 宿主进程，
        //   宿主靠 uuid 才能把这个回包转给发起调用的那个插件 Worker。
        QMetaObject::invokeMethod(qApp, [weakProc = m_proc, id = m_id, uuid = m_uuid, result]() {
            NodeProcess* proc = weakProc.data();
            if (proc && proc->isRunning()) {  // 此时在主线程，安全
                proc->sendResponse(id, uuid, result);
            }
        }, Qt::QueuedConnection);
    }

private:
    NodePluginManager* m_mgr;
    QString m_uuid;
    int m_id;
    QString m_method;
    QJsonArray m_params;
    QPointer<NodeProcess> m_proc;
};



enum CharCategory { CatUnknown, CatChinese, CatLetter, CatDigit, CatSymbol };

static CharCategory getCategory(const QChar &ch) {
    if (ch.isDigit()) return CatDigit;
    if (ch.isLetter() && ch.unicode() < 128) return CatLetter;
    if (ch.script() == QChar::Script_Han) return CatChinese;
    return CatSymbol;
}

template<typename... Args>
int extractParams(const QString &text, const QString &cmd, int filter, Args&... args) {
    // 1. 检查指令
    if (!text.startsWith(cmd)) return -1;

    // 2. 解析所有参数到 QList（自动按类型分割）
    QList<QString> params;
    int start = cmd.length();
    if (start < text.length()) {
        int paramStart = start, paramLen = 0;
        CharCategory currentType = CatUnknown;
        for (int i = start; i < text.length(); ++i) {
            QChar ch = text[i];
            CharCategory cat = getCategory(ch);
            CharCategory mergedCat = cat;
            if (mergedCat == CatLetter || mergedCat == CatDigit)
                mergedCat = CatLetter;   // 统一视为 CatLetter（或定义 CatAlnum）
            if (mergedCat != currentType) {
                if (paramLen > 0)
                    params.append(text.mid(paramStart, paramLen));
                paramStart = i;
                paramLen = 0;
                currentType = mergedCat;  // 存储合并后的类型
            }
            bool skip = false;
            switch (cat) {
            case CatChinese: skip = (filter & 4); break;
            case CatLetter:  skip = (filter & 1); break;
            case CatDigit:   skip = (filter & 2); break;
            case CatSymbol:  skip = !(filter & 8); break;
            default: break;
            }
            if (!skip) ++paramLen;
        }
        if (paramLen > 0)
            params.append(text.mid(paramStart, paramLen));
    }

    // 3. 将参数分配给变量（最后一个变量收尾）
    constexpr int varCount = sizeof...(Args);
    if (varCount == 0) return params.size();

    // 辅助递归函数：idx 为当前变量索引，varCount 为总变量数
    auto assignRecursive = [&](auto&& self, int idx, int varCnt, const QList<QString> &p, auto& first, auto&... rest) -> void {
        if (idx == varCnt - 1) {
            // 最后一个变量：将 p 从 idx 起的所有元素用空格连接
            QStringList remaining;
            for (int i = idx; i < p.size(); ++i)
                remaining << p[i];
            first = remaining.join(" ");
            return; // 没有后续变量了
        } else {

            if (idx < p.size())
                first = p[idx];

            if constexpr (sizeof...(rest) > 0) {
                self(self, idx + 1, varCnt, p, rest...);
            }
        }
    };

    // 启动递归
    assignRecursive(assignRecursive, 0, varCount, params, args...);

    return params.size(); // 返回实际提取的参数个数
}

// ---------------------------------------------------------------------------
// 原生插件动态库的平台差异（Windows .dll / macOS .dylib / Linux .so）
// 扫描插件目录、判断插件类型时统一走这两个函数，避免各处写死 "*.dll"。
// ---------------------------------------------------------------------------
inline QStringList nativePluginFilters()
{
#ifdef Q_OS_WIN
    return QStringList{ QStringLiteral("*.dll") };
#elif defined(Q_OS_MAC)
    return QStringList{ QStringLiteral("*.dylib"), QStringLiteral("*.so") };
#else
    return QStringList{ QStringLiteral("*.so") };
#endif
}

// 传入 info.suffix()（不含点），判断是否是当前平台的原生插件库文件
inline bool isNativePluginSuffix(const QString &suffix)
{
#ifdef Q_OS_WIN
    return suffix.compare(QLatin1String("dll"), Qt::CaseInsensitive) == 0;
#elif defined(Q_OS_MAC)
    return suffix.compare(QLatin1String("dylib"), Qt::CaseInsensitive) == 0
        || suffix.compare(QLatin1String("so"), Qt::CaseInsensitive) == 0;
#else
    return suffix.compare(QLatin1String("so"), Qt::CaseInsensitive) == 0;
#endif
}

#endif // GLOBAL_H
