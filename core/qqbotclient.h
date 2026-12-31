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

#ifndef QQBOTCLIENT_H
#define QQBOTCLIENT_H

#include <QObject>
#include <QWebSocket>
#include <QNetworkAccessManager>
#include <QTimer>
#include <QVector>
#include <QList>
#include <QMutex>
#include <QSet>
#include <atomic>
#include "accountinfo.h"
#include <QColor>
#include <future>
#include <memory>
#include <qnetworkreply.h>
#include <chrono>
#include "cnbuploader.h"   // ImgUploadCtx / ImgUploadResult（图片上传链的上下文与出参）
using Callback = std::function<void(const QString&, QNetworkReply::NetworkError)>;

// is_wakeup 文本 → 整数（发送管线 is_wakeup 参数已统一为 int）：
//   空 / "false" → 0（false）；"true" → 1（true）；其他（如 32 位目标用户 openid）→ 2
inline int wakeupToInt(const QString &v)
{
    if (v.isEmpty() || v == QLatin1String("false") || v == QLatin1String("0")) return 0;
    if (v == QLatin1String("true")) return 1;
    return 2;
}

// 「上传富媒体」异步链的统一回调（同步版靠出参 ok / expireTime / md5 / outurl 回值，异步版改走这里）
//   result     ：成功 = file_info；失败 = 平台错误文本（原样发给用户即可）
//   expireTime ：链接过期时间（秒）；URL 直传那条没有 raw_url，恒为 0
//   md5        ：本地文件上传的真实 md5；URL 直传为空
//   ok         ：成败
//   outurl     ：加过时间戳的 raw_url（只有走 prepare/finish/files 的本地文件才有）
using MediaUploadDone = std::function<void(const QString &result, qint64 expireTime,
                                           const QString &md5, bool ok, const QString &outurl)>;

// 「上传图片素材」一条龙（prepare → PUT COS → complete）的回调。
//   ok    ：成败
//   info  ：成功时 = complete 的返回体（image_id / url / ttl / preview_url）；
//           失败时可能带平台原始返回（便于界面展示），也可能为空
//   error ：失败原因，已翻译成一句人话（可直接弹给用户）；成功时为空
// ⚠ 回调在 NetManager 的线程池线程执行，UI 侧必须 QMetaObject::invokeMethod 投回主线程。
using MediaImageDone = std::function<void(bool ok, const QJsonObject &info, const QString &error)>;
struct logdb
{
    QString groupId;     // 群id / 子频道id / 私聊对方的id
    QString user;       // 发送人id (用户openid或member_openid) hex32字节
    QString msgId;      // 消息id
    QString msg;        // 消息内容 (已去除@前缀等)
    QString nickname;       // 发送人昵称
    QString replyTo;        // 引用回复的消息id (message_scene字段)
    int member_role=-1;     //0群主 1管理 2群成员
};


struct MessageEvent
{
    QString groupId;        // 群id / 子频道id / 私聊对方的id
    QString user;       // 发送人id (用户openid或member_openid)
    QString msgId;          // 消息id
    QString msg;        // 消息内容 (已去除@前缀等)
    QString user2;   //事件可能用到
    QString nickname;       // 发送人昵称
    QString nickname2;       // 安全昵称 经过审核的昵称 可能是空
    QString groupname;       // 群昵称
    QString guildId;        // 频道id (仅频道消息有效)
    QString msgType;        // 原始事件类型字符串 (如 "GROUP_AT_MESSAGE_CREATE")
    QString extra;          // 附加信息 (图片等资源，可扩展)
    QString raw;        // 原始JSON (d对象)
    QString callbackId;     // 回调事件id (用于INTERACTION_CREATE)
    QString replyTo;        // 引用回复的消息id (message_scene字段)
    uint32_t qid[20];
    uint64_t log=0;
    qint64 seq = 0;         // 消息序号 (用于去重/过滤)
    int appid = 0;
    int user_int=0;
    int type = 0;           // 0群 1频道 2私聊 3频道私聊
    int subType=0;          //ai整的没啥用
    int callbackType = 0;   // 回调回应来源: 0群 1频道 2私聊 3频道私聊
    int member_role=0;     //1超管 2机器人管理 3群主 4管理 5代管 6群成员

    int bitmap=0;//群相关配置
    bool fullType = false;  // 全量标识 这条信息来自全量
    bool at_you=false;
    bool bot=false;         //true时 为机器人
    bool bot_admin = false; //true时 机器人是管理员 不是就不要多管闲事了
    bool op=false; //本条消息是否被处理


};
// ── 发送耗时统计账本（总开关 g_msg_time_stat，默认关）──
// send_messages / sendMessagesAsyncCore 在关键节点 mark()，最后 addmsglog 收尾时把结果拼到
// 「[插件名|%1ms]」那个方括号的末尾，例如：
//     [测试插件|0.12ms|0.00ms|400.35ms]测试文本
//     处理 = 收消息 → 进发送函数；图片上传 = 图片下载/处理/上传；发送 = 调发送接口 → 响应回来
// 开关关掉时所有方法直接 return，一个 steady_clock::now() 都不取；addmsglog 只拼 [插件名]。
extern bool g_msg_time_stat;   // 定义在 core/global.cpp

struct MsgTimeStat
{
    bool   on      = false;
    double mediaMs = 0.0;      // 图片下载 / 处理 / 上传
    double sendAcc = 0.0;      // 已结算的「发送返回」耗时
    std::chrono::steady_clock::time_point t0{}, tMark{};

    MsgTimeStat()
    {
        on = g_msg_time_stat;
        if (on) { t0 = std::chrono::steady_clock::now(); tMark = t0; }
    }
    void mark()
    {
        if (!on) return;
        tMark = std::chrono::steady_clock::now();
    }
    void addMedia()
    {
        if (!on) return;
        const auto n = std::chrono::steady_clock::now();
        mediaMs += std::chrono::duration<double, std::milli>(n - tMark).count();
        tMark = n;
    }
    void addSend()
    {
        if (!on) return;
        const auto n = std::chrono::steady_clock::now();
        sendAcc += std::chrono::duration<double, std::milli>(n - tMark).count();
        tMark = n;
    }
    // 返回耗时：已结算部分 + 上次 mark 到现在（异步路径不调 addSend，收尾时现算）
    double sendMs() const
    {
        if (!on) return 0.0;
        return sendAcc + std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - tMark).count();
    }
    double totalMs() const
    {
        if (!on) return 0.0;
        return std::chrono::duration<double, std::milli>(
                   std::chrono::steady_clock::now() - t0).count();
    }
    // 方括号里追加的那一截："|0.12ms|0.00ms|400.35ms"
    //   （处理|图片上传|发送），开关关掉时返回空串。
    QString suffix(double handleMs) const
    {
        if (!on) return QString();
        return QStringLiteral("|%1ms|%2ms|%3ms")
                   .arg(handleMs, 0, 'f', 2)
                   .arg(mediaMs, 0, 'f', 2)
                   .arg(sendMs(), 0, 'f', 2);
    }
};
struct MessageLogContext {
    QString openid;
    QString pname;
    QString jsonString;
    Callback cb;
    qint64 now_us;
    int index;
    int type;
    // 发送后自动撤回秒数（0 = 不撤）。来源 = 插件 API 的第 8 参数 `_8`，随 ctx 一路下沉到
    // 真正发 HTTP 的那几个函数，最后交给 addmsglog（**唯一的登记点**）。
    // ⚠ 只用拷贝传递（ctxNoCb / ctxT / lambda 捕获都是拷贝）→ 值会一路跟着走，不用额外参数。
    int recallSec = 0;
    // 是否被动回复：入参 msgid 非空 = 在回某条消息；空 = 主动消息（主动推送 / 定时播报 / 进群欢迎）。
    // 主动消息**不参与自动撤回** —— 那种消息撤了自己就没了，没人会指望它消失。
    // 默认 true：老路径 / 漏设置的地方行为不变（照旧按 recallSec 撤）。
    bool isReply = true;
    // 发送耗时账本（addmsglog 收尾时把统计拼进 pname 方括号）。用 shared_ptr：异步回调和账本
    // 得一起活着，ctx 被拷进 PostAsync 的 lambda 后原 lambda 早就没了。
    std::shared_ptr<MsgTimeStat> tstat;


};
// CosPutPoolEntry（cos put 链接池条目）与回池/取池函数已挪到 core/cospool.h，
// 便于 cnbuploader.cpp 的图片上传链在「发完消息回池」这条时序上与发送端共用一份声明。
using Callback2 = std::function<void()>;

Q_DECLARE_METATYPE(MessageEvent)   // 这行必须加在结构体定义之后
// 简化按钮写法（#b:# 里那套：[显示文字,数据,类型,...]，一行一排）→ QQ keyboard JSON（{"rows":[...]}）。
// 实现见 core/api.cpp；插件 manifest 的 buttons 字段也复用它（ui/pluginpage.cpp）。
QJsonObject parseLabelsToKeyboard(const QString &labelsText);
class QQBotClient : public QObject
{
    Q_OBJECT
public:

    explicit QQBotClient(AccountInfo *info, QObject *parent = nullptr);
    ~QQBotClient();

    // 连接控制
    void start();       // 启动连接（如果已 online 则无效）
    void stop();        // 停止连接并清理

    bool isOnline() const { return m_info->online; }
    AccountInfo *m_info;                // 指向外部原始 AccountInfo
    int m_reconnectAttempts;
    QString onTextMessage(const QString &message);
    QString onTextMessage(const QByteArray &message);

    bool handleSignIn(const MessageEvent &ev, int aggToken = 0);

    // ── 签到聚合（2026-11-17）──
    // 背景：用户发一句「签到」，好几个插件各回各的（签到成功+100 / 领到鱼饵x3 …），一串消息刷屏。
    // 做法：
    //   1) 收到「签到」时 signAggBegin() 领一个 token，把**交给插件的 msgid** 打成 "|S<token>|<真实msgid>"；
    //   2) 插件照着把 msgid 回传时，发送入口 send_msgAsync 用 signAggTokenFromMsgId() 认出 token
    //      → signAggIntercept() 把正文**扣下来**、当发送成功返回（不 POST、不写日志、一个字都不出）；
    //   3) 等到点（最后一条回执再往后 kSignAggWaitMs，总上限 10 秒）由主线程定时器拼成一条发出去：
    //        #签到结果
    //        **插件名**
    //        >插件返回内容
    //     （有几条回执就几个 "**插件名** + >正文" 块）
    //   3.5) **预期数学习**（2026-11-30）：每轮结算时记下「本轮有几个插件回了话」（m_signAggExpect），
    //     下一轮开始就知道该等几个 —— 收齐这几个插件的回执就**立刻发**，不用干等超时；
    //     没收齐（插件出错/在冷却）才退回到点结算，并按本轮实测值修正预期（自愈）。
    //     只认插件 uuid 去重：同一个插件多说几句算同一个，不提前触发。
    // 只收**插件发的**（pname 是裸 uuid）；框架自己的回复 pname 一律以 '[' 开头（如 "[签到]"），
    // 照常立刻发，不参与聚合。token 过期/已结算 → 拦截返回 false，消息照常发出（绝不吞消息）。
    int  signAggBegin(int type, const QString &openid, const QString &msgId);
    bool signAggIntercept(int token, const QString &fromUuid, const QString &text);  // 任意线程可调
    static int signAggTokenFromMsgId(const QString &msgid);   // "|S12|…" → 12（不是本机制 = 0）
    // 内置签到那条（"签到成功：+1000 …"）也并进同一条「#签到结果」：token 有效 → 塞进去返回 true
    // （调用方**别再自己发**）；token 失效/已结算 → 返回 false（调用方照常自己发）。
    bool signAggAppendBuiltin(int token, const QString &text);
    // 抽奖六指令（内置功能 → 抽奖）：#参与抽奖<ID> / #我的抽奖 / #领取抽奖<ID> /
    // #抽奖帮助（可点按钮）/ #历史抽奖 / #抽奖名单<ID>（领取凭证就是抽奖 ID，按 openid 认人）。
    // 返回 true = 这条消息就是抽奖指令（已处理并回过消息），调用方直接 return；
    // false = 不是抽奖指令，继续往下走（插件 / 关键词那些）。
    bool handleLottery(const MessageEvent &ev);
    // 发送消息接口

    QString send_msgAsync(int type, const QString &openid, const QString &pname, QString &text,
                          const QString &msgid, int is_wakeup=0, bool mode=false, int sendType=0, bool noref=false, Callback cb=Callback(), int recallSec=0);

    QString send_messages(int type, const QString &openid, const QString &pname, QString &text, const QString &msgid=QString(),
                          int is_wakeup=0, bool mode=false, int sendType= 0, bool noref=false, int recallSec=0);
    QString send_messagesAsync(int type, const QString &openid,const QString &pname, QString &text,
                                            const QString &msgid,int is_wakeup=0,bool mode=false,int sendType=0,bool noref=false,Callback cb=Callback(), int recallSec=0);

    QString send_messagesAsync2(int type, const QString &openid, const QString &pname, QString &text,
                                const QString &msgid, int is_wakeup, bool mode, int sendType, bool noref, const QString &mb2,
                                const QJsonArray &prompt_keyboard, const QJsonValue &keyboard,Callback cb=Callback(), int recallSec=0);

    // ── 发送后自动撤回（插件 API 的第 8 参数 `_8`，单位秒）──
    // msgid = 平台「发消息」回执里的 "id"（不是被回复那条的 id）。空 = 没真发出去，直接忽略。
    // sec <= 0 不登记；sec > kRecallMaxSec 一律按 kRecallMaxSec 算。
    // 线程安全：任意线程都能直接调，写路径全程无锁（原子游标 + 原子块指针）。
    void scheduleAutoRecall(int type, const QString &openid, const QString &msgid, int sec);
    static constexpr int kRecallMaxSec = 110;   // 上限 110 秒（超出按 110 算）；槽 120 个 → 留 10 个间隔，到期槽永不等于当前槽

    QString send_messages(int type, const QString &openid, const QString &text, const QString &info,
                          const QJsonArray &prompt_keyboard,
                          const QString &message_reference, const QString &msgid,
                          int is_wakeup, int seq_index, const MessageLogContext ctx, bool noref);

    QString send_messages_ark(int type, const QString &openid, const QString &pname, const QJsonObject &ark,
                              const QString &msgid, int is_wakeup=0, int seq_index=0, const MessageLogContext ctx = MessageLogContext());



    QString send_messages_markdown(int type, const QString &openid, const QString &markdown, const QJsonArray &prompt_keyboard,
                                   const QJsonValue &keyboard, const QString &message_reference,
                                   const QString &msgid, int is_wakeup=0, int seq_index=0, const MessageLogContext ctx = MessageLogContext(), bool noref=false);


    QString send_messages_mb(int type, const QString &openid, const QString &markdown, const QJsonArray &prompt_keyboard,
                             const QJsonValue &keyboard, const QString &message_reference,
                             const QString &msgid, int is_wakeup , int seq_index, const MessageLogContext ctx, bool noref);


    QString send_messages_pd(const QString &url, const QString &msgId, const QString &content, const QString &imagePath,
                             const QString &message_reference, int seq_index, const MessageLogContext ctx, bool noref);
    //上传富媒体(分片)
    QString uploadRichMediaA(int targetType, const QString& groupId,int fileType, const QString& filePath, bool &ok);
    QString uploadRichMediaB(int targetType, const QString& openid,int fileType, const QByteArray& data,const QString &filename, bool &ok);
    QString del_members (const QString& group, const QString &user_list, bool add_blacklist = false, Callback callbacks=Callback());

    //获取黑名单
    QString get_member_blacklist (const QString& group, const QString &cursor, Callback callbacks=Callback());
    QString member_blacklist (const QString& group,const QString &user_list,bool op,Callback callbacks=Callback()) ;
    //撤回
    QString delete_messages(int type, const QString &openid, const QString &msgid,Callback callbacks=Callback());
    //获取邀请链接
    QString get_members_list(const QString& group, const QString &cursor, Callback callbacks=Callback());
    QString get_groups_members(const QString& group,const QString& user,Callback callbacks=Callback());
    QString generate_share_link(const QString& callback_data,Callback callbacks=Callback());
    QString get_groups_list(const QString &cursor, Callback callbacks=Callback());

    QString get_users_list(const QString &cursor, Callback callbacks=Callback());
    // 获取用户基本信息：GET /v2/users/{user_openid}/info（10 QPS），返回 username / avatar 等
    QString get_user_info(const QString &userOpenid, Callback callbacks=Callback());
    //回应回调
    QString respond_interaction(const QString &interaction_id, int code, const QString &data = QString(), Callback callbacks = Callback());
    QString get_groups_info(const QString& group,Callback callbacks=Callback());
    QString get_groups_bot_state(const QString& group,Callback callbacks=Callback());
    QString set_mute(const QString& group, const QString &user, qint64 mute_seconds);
    void onRefreshReplyFinished();




    QString getjoin_request_list(const QString& group, int limit=20, const QString &cursor=QString(),Callback callbacks=Callback());
    QString getGroupRestrictChatSetting(const QString& group,Callback callbacks=Callback());
    // 查询群公告列表（分页）：GET /v2/groups/{group_openid}/announces?cursor=&limit=
    // limit 默认 10、最大 50；返回 announces[]（type=announcement 公告 / instruction 入群须知）+ next_cursor
    QString get_group_announces(const QString& group, const QString &cursor=QString(), int limit=10, Callback callbacks=Callback());

    //支持异步api


    QString setGroupRestrictChatSetting(const QString& groupOpenId,const QString& memberOpenId,int muteSeconds, Callback callbacks = Callback());
    QString setGroupRestrictChatSetting(const QString& group, const QJsonArray &membersJson, Callback callbacks = Callback());
    QString approveGroupJoinRequest(const QString& group, const QString& user,bool op, const QString& joinRequestId,
                                    const QString& rejectReason=QString(), bool addToBlacklist=false, Callback callbacks = Callback());

    QString getMenu(Callback callbacks);
    QString updateMenu(const QJsonObject& menuData, Callback callbacks);


    // ==================== 指令面板接口 ====================
    QString createPanel(const QJsonObject& panelData, Callback callbacks);
    QString listPanels(const QString& scope, int limit, const QString& cursor, Callback callbacks);
    QString getPanel(const QString& panelId, Callback callbacks);
    QString updatePanel(const QString& panelId, const QJsonObject& panelData, Callback callbacks);
    QString deletePanel(const QString& panelId, Callback callbacks);
    QString updatePanelTarget(const QString& panelId, const QJsonObject& targetData, Callback callbacks);


    QString getAdData(const QString& startDate, const QString& endDate, Callback callbacks = Callback());

    // ==================== 素材管理（Markdown 图片素材） ====================
    // 文档：https://bot.q.qq.com/wiki/develop/api-v2/server-inter/message/material-management.html
    // 素材**按机器人隔离**：每个 appid 用自己的 access_token 调用，配额（默认 100 张）、
    // 有效期（滑动 90 天）、qqbot-media:// 引用链接都不互通 —— 所以这些都挂在 QQBotClient 上，
    // 天然跟着「当前账号」走，调用方不用额外传 appid。
    // 平台限制：单张 ≤ 10MB；只认 png/jpeg/gif/webp，且扩展名必须与 content_type 一致。
    QString mediaImagePrepare(const QString &fileName, const QString &contentType, qint64 fileSize,
                              const QString &md5, const QString &sha1, Callback callbacks = Callback());
    QString mediaImagePut(const QString &presignedUrl, const QByteArray &data, const QString &contentType,
                          int timeoutMs = 120000, Callback callbacks = Callback());
    QString mediaImageComplete(const QString &uploadId, const QString &md5, Callback callbacks = Callback());
    QString listMediaImages(const QString &cursor, Callback callbacks = Callback());
    QString deleteMediaImage(const QString &imageId, Callback callbacks = Callback());
    // 一条龙：本地文件 → prepare → PUT → complete。
    // 注意这里 md5/sha1 是**平台强制要求**的（unlike 富媒体上传，那边有 g_upload_calc_hash 开关可省），
    // 所以内部一律现算；文件超 10MB / 格式不认 / 打不开时直接回调失败，不发请求。
    void uploadMediaImage(const QString &filePath, MediaImageDone onDone);
void parseMessageEvent(QJsonObject &payload,const QString &text);



public slots:
    void onTextMessageReceived(const QString &message);

signals:
    void loginSuccess();

    void disconnected();
    void messageReceived(const QJsonObject &payload);
    void avatarDownloaded();


private slots:
    void onConnected();
    void onDisconnected();

    void onError(QAbstractSocket::SocketError error);
    void onHeartbeatTimeout();


private:
    // 网关和 token

    void fetchGatewayUrl(Callback calls);
    // token 刷新已改由主线程定时任务 onRefreshReplyFinished() 统一处理
    void initjgt(int type, QJsonObject &json, const QJsonArray &prompt_keyboard, const QString &message_reference, const QString &msgid, int is_wakeup , int logindex, int index);
    // info = 平台给的**裸 file_info**（上传函数直接返回它，不再有 "[类型,path=…]" 包装）
    // fileType：1图片/2视频/3音频/4文件，**只用于日志** —— 写回日志时还原成
    //   "[<类型>,path=…,]" 形态，UI(chatpage) 靠它认媒体标签并把整段从气泡正文里剥掉；0 = 不包装
    // multiPart：本次是「同一轮回复的多段媒体」的其中一段（true 时不受 noref 去重影响，
    //   否则第 2 段起会被当成"重复发送"直接吞掉 → 4 段音频只发出 1 段）
    QString send_Media(int type, const QString &openid, const QString &pname, const QString &info, qint64 now_us,
                       const QString &msgid, int is_wakeup , bool noref, MessageLogContext ctx, int fileType = 0,
                       bool multiPart = false);
    // ctx 只读：函数内部仅取 ctx.openid / ctx.cb，并按值转发给 send_Media。
    // 必须是 const 引用 —— 否则调用方传临时对象（如 send_messages 传 MessageLogContext()）
    // 在 GCC/Clang 下报 “cannot bind non-const lvalue reference to an rvalue”，
    // MSVC 把这个当语言扩展放过了，所以 Windows 能过、Linux 不能。
    QString sendOneMedia(int type, const QString &openid, const QString &pname, QString &text, qint64 now_us, const QString &msgid,int is_wakeup , bool mode, int, bool noref, const MessageLogContext &ctx);
    // sendOneMedia 的**纯回调版**：整条链没有任何阻塞点，也不新建线程（给 send_messagesAsync 用）。
    //   无 [file|audio|video,...] 媒体标签 → 直接同步回调（绝大多数发送走这条）；
    //   有媒体标签 → md5/缓存 → ffmpeg 探测/转码/切段（QProcess 异步，进程退出才回调）
    //     → 上传（PostAsync / 回调式 put）→ send_Media，逐条标签推进，最后才回调 onDone。
    // ⚠ 只做「发媒体」这一件事：文本摘除后的正文发送仍由调用方在 onDone 里继续（见 send_messagesAsync）。
    // onDone(textOut, mediaResp)：textOut = 摘掉媒体标签后的文本；mediaResp = 本条链最后一次 send_Media 的返回
    //   （纯媒体、正文被吃光时非空；否则为空串）。text 按值传入，链内改动不影响调用方。
    // ⚠ onDone **只在「摘完标签还剩正文」时触发**（MediaSendChain::hasText）——正文和媒体按约定不该混发，
    //   真出现就都发：媒体一律不带 ctx.cb，回调只报**正文**那次 send_messages* 的结果，媒体成败不影响。
    //   纯媒体（没有正文）onDone 不触发，ctx.cb 由最后一段媒体的 send_Media 自己触发（真发出去才回）。
    //   两条路径都保证 ctx.cb 触发**恰好一次**（踩过的坑：send_Media 的 PostAsync 已经触发过一次，
    //   这里再回调就是两次 → 插件/Python 当成两轮 → 循环重发）。
    void sendOneMediaAsync(int type, const QString &openid, const QString &pname, QString text, qint64 now_us,
                           const QString &msgid, int is_wakeup , bool mode, int sendType, bool noref,
                           const MessageLogContext &ctx,
                           std::function<void(const QString &, const QString &)> onDone);

    // ── send_messagesAsync / send_messagesAsync2 的**唯一实现**（两个公开入口只剩预处理差异）──
    //   preParsed=false：自己做 #python 替换 / 换行归一化 / bianl（按钮+小尾巴）—— send_messagesAsync
    //   preParsed=true ：mb / prompt_kb / keyboard 由调用方**已经解析好**，这里直接用、不再 bianl
    //                    —— send_messagesAsync2（send_msgAsync 的 [get url] 分支：按钮必须先解析，
    //                    而正文要等 api 异步回来才是最终版本，没法等回来再解析）
    //   seq_index 两条路径一致：命中序号 → 1；否则随机 2..99（noref 直接回 {} 不发）。
    QString sendMessagesAsyncCore(int type, const QString &openid, const QString &pname, QString text,
                                  const QString &msgid, int is_wakeup , bool mode, int sendType,
                                  bool noref, Callback cb, bool preParsed,
                                  const QString &mbIn, const QJsonArray &promptKbIn,
                                  const QJsonValue &kbIn, int recallSec = 0);

    // ── 上传的异步回调版（与同名同步函数逐段对应；把 PostSync / put 换成 PostAsync / 回调式 put）──
    // 递归一律写成「成员函数 + shared_ptr 状态」，**不用**自引用的 std::function（那会形成引用环永不释放）。
    void uploadRichMedia_urlAsync(int targetType, const QString &openid, int fileType,
                                  const QString &fileurl, MediaUploadDone onDone);
    void uploadSmallVideoAsync(int targetType, const QString &openid, const QByteArray &data,
                               const QString &filename, const QString &md5, const QString &sha1,
                               const QString &md5_10m, MediaUploadDone onDone);
    void uploadRichMediaAsync(int targetType, const QString &openid, int fileType,
                              const QByteArray &data, const QString &filename, MediaUploadDone onDone);
    // uploadRichMediaPoolA 的异步版：URL → 注册链接；本地文件 → 读进内存后交给上面的异步上传器。
    // 出参与同步版**对齐**且与底层上传器一致：成功时 result 就是**裸 file_info**（不再包一层
    //   "[<类型>,path=…]"）；失败时原样透传平台报错文本。成功时 expireTime/md5 也从回调里带出来
    //   —— 上传缓存要的过期时间就在这儿，不用再写进返回串。
    void uploadRichMediaPoolAAsync(int targetType, const QString &openid, int fileType,
                                   const QString &filePath, bool usePool, MediaUploadDone onDone);

    // 状态结构体的定义在 api.cpp，这里只前向声明
    struct FilesRegJob;      // 通用「POST /files 直到拿到 file_info」重试器
    struct RichUploadJob;    // 本地文件多分片上传
    struct SmallVideoJob;    // ≤80M 视频快传
    // 通用 /files 注册重试器（同步版里那几处「重试 10 次」的循环全归它）
    void filesRegStep(std::shared_ptr<FilesRegJob> job);
    void richUploadReport(std::shared_ptr<RichUploadJob> job, const QString &result,
                          qint64 expireTime, bool ok, const QString &outurl);
    void richUploadPrepareDone(std::shared_ptr<RichUploadJob> job, const QString &response);
    void richUploadPutNext(std::shared_ptr<RichUploadJob> job);
    void richUploadFinishAll(std::shared_ptr<RichUploadJob> job);
    // 分片 finish 的**串行**推进（平台要求上一片确认返回后才能提交下一片，不能一次全投出去）
    void richUploadFinishNext(std::shared_ptr<RichUploadJob> job);
    void richUploadFinishAllFiles(std::shared_ptr<RichUploadJob> job);
    void smallVideoReport(std::shared_ptr<SmallVideoJob> job, const QString &result,
                          qint64 expireTime, bool ok, const QString &outurl);
    void smallVideoPrepareDone(std::shared_ptr<SmallVideoJob> job, const QString &response);
    void smallVideoSubmit(std::shared_ptr<SmallVideoJob> job);

    // ── 媒体标签异步链（三个状态结构体的定义在 api.cpp，这里只前向声明，实现细节不外露）──
    struct MediaSendChain;
    struct MediaTagCtx;
    struct MediaSegJob;
    void mediaChainStep(std::shared_ptr<MediaSendChain> st);
    void mediaChainFinishTag(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc);
    void mediaChainUploadAndSend(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc);
    void mediaChainSegLoop(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc,
                           std::shared_ptr<MediaSegJob> job);
    void mediaRemoteAudioFallback(std::shared_ptr<MediaSendChain> st, std::shared_ptr<MediaTagCtx> tc,
                                  const QString &url, const QString &errInfo);

    // ── 素材上传链（状态结构体定义在 api2.cpp；三步串行推进，每步都是回调，不阻塞调用线程）──
    struct MediaImageJob;
    void mediaImageStepPrepare(std::shared_ptr<MediaImageJob> job);
    void mediaImageStepPut(std::shared_ptr<MediaImageJob> job);
    void mediaImageStepComplete(std::shared_ptr<MediaImageJob> job);
    QString uploadRichMedia(int targetType, const QString& groupId, int fileType, const QString& filePath, qint64& expireTime, QString &md5, bool &ok, QString &outurl);
    QString uploadRichMedia(int targetType, const QString& openid,int fileType, const QByteArray& data,const QString &filename,
                            qint64& expireTime,QString &md5, bool &ok, QString &outurl);
    QString uploadRichMedia_url(int targetType, const QString& openid,int fileType, const QString& fileurl,qint64& expireTime,bool &ok);
    //小视频(≤80M)快速上传：prepare 固定申请 1K → 整段写入 put 链接 → 按真实数据提交 →
    //files 注册（视频处理可能「富媒体文件上传超时」，循环重试 10 次）
    QString uploadSmallVideo(int targetType, const QString& openid, const QByteArray& data, const QString& filename,
                             qint64& expireTime, const QString& md5, const QString& sha1, const QString& md5_10m,
                             bool& ok, QString& outurl);
    //复用 cos put 链接的快速上传（put 链接池，55 分钟超时 / 发送完成即回池无 CD / raw_url 加时间戳防缓存）
    //⚠ 参数别搞混：targetType = **消息来源类型**（0 群聊 / 1 判断 / 2 私聊 / 3 频道私聊）；
    //              fileType   = 1 图片 / 2 视频 / 3 音频 / 4 文件。
    //只有 usePool=true **且 fileType==1（图片）** 才入池复用；音视频/文件一律回退原始分片上传
    //（复用池链接服务端报「文件格式不对」，且异步 put 重试会互相覆盖）
    QString uploadRichMediaPool(int targetType, const QString& openid,int fileType, const QByteArray& data,const QString &filename,
                                qint64& expireTime,QString &md5, bool &ok, QString &outurl, bool usePool=true);
    //uploadRichMediaA 的池子版：入参与 A 一致；返回**裸 file_info**（成功）/ 平台报错文本（失败）
    //⚠ expireTime、md5 走引用出参带出去 —— 上传缓存要用过期时间写 "<过期秒>||||…"，包装去掉后没别的通道了
    QString uploadRichMediaPoolA(int targetType, const QString& openid,int fileType, const QString& filePath,
                                 qint64& expireTime, QString &md5, bool &ok, bool usePool=true);
    //uploadRichMediaPool 的纯回调版：prepare → put → finish → files 全链路异步（零线程零阻塞），图片热路径专用
    //onDone 在 NetManager 线程池线程触发（不可在里面阻塞），成败都会回调；出参语义与阻塞版一致：
    //result=返回串（成功=file_info，失败=错误信息/空）、ok 标记成败、outurl=加时间戳的 raw_url
    void uploadRichMediaPoolAsync(int targetType, const QString& openid, int fileType,
                                  const QByteArray& data, const QString& filename, bool usePool,
                                  std::function<void(const QString &result, qint64 expireTime,
                                                     const QString &md5, bool ok, const QString &outurl)> onDone);
    // 图片上传渠道链（实现见 core/cnbuploader.cpp）：3 号渠道就是上面的 uploadRichMediaPoolAsync，
    // 它是私有的，所以把渠道链用到的几个自由函数提成友元 —— 渠道链因此能直接复用富媒体上传 + put 链接池。
    friend void doRichMediaUpload(const QByteArray &fileData, const ImgUploadCtx &up, ImgUploadDone onDone);
    friend void uploadimgCb(const QString &filePath, const ImgUploadCtx &up, ImgUploadDone onDone);
    friend std::future<ImgUploadResult> uploadimg(const QString &filePath, const ImgUploadCtx &up);
    // pname 传值：插件侧直接把**发起方 uuid**当 pname 传（不带 '['）→ 内部先用 pluginPnameText()
    // 还原成展示标签 "[插件名|%1ms]" 再显示；带 '[' 的普通标签原样用。
    // tstat：发送耗时账本（可为空）。非空且总开关打开时，addmsglog 会把「处理/图片上传/发送」三段拼进 pname 的方括号。
    // recordErr：这次失败要不要额外写进「发送错误」独立库（g_errlogdb）。默认 true；
    //   只有「媒体上传失败时补记的那条 [image,path=…]」传 false —— 那一条本身就只是说明，真正的
    //   报错紧接着还会走一次 send_*，避免同一次失败在错误库里留两条。
    // recallSec：发送后 N 秒自动撤回（0 = 不撤）。**自动撤回的唯一登记点就在这里** ——
    //   所有发送路径最后都要过 addmsglog，发送函数只负责把这个秒数带进来，不用自己判断。
    //   回执里没有 "id"（没真发出去）时自然不登记。
    // isReply：这次是不是被动回复（入参 msgid 非空）。主动消息传 false → **不登记撤回**
    //   （连插件显式传的 recallSec 也不撤：主动消息撤掉等于自己删自己的播报）。
    void addmsglog(const QString &response, int index, QString pname, const QString &text, qint64 now_us, int type, const QString &openid,
                   std::shared_ptr<MsgTimeStat> tstat = nullptr, bool recordErr = true, int recallSec = 0,
                   bool isReply = true);
    // pname：发送方（插件侧传裸 uuid / 框架传 "[标签]"）—— 用来查该插件的默认按钮兜底。
    void bianl(int type, int log, QString &text, QJsonValue &keyboard, QJsonArray &prompt_keyboard, const QString &openid, QString &mb, const QString &pname = QString());
    // WebSocket 协议
    void sendIdentify();
    void sendHeartbeat();
    void startHeartbeatTimer(int intervalSec);
    void stopHeartbeatTimer();

    // 重连
    void scheduleReconnect(int delaySec = 3);
    void resetReconnectAttempts();
    // 重连定时器到点后的入口（不是直接连 start）：先解开可能卡住的 m_isConnecting 再重试，
    // 否则 start() 第一行 return 之后就没有人再排下一次了，自动重连会永久停摆。
    void onReconnectTimerFired();
    // 握手看门狗：open() 之后迟迟等不到 connected/disconnected 时兜底（见 .cpp）
    void onHandshakeTimeout();
    // 丢掉当前 socket，并且不触发 onDisconnected 里的重连排期（由调用方自己排）
    void closeSocketSilently();
    // 明确不可恢复的错误（appid/secret 无效、机器人下架/封禁）→ 停掉自动重连。
    // 只清"本次运行的用户意图"，不动持久化的 autoConnect：用户改好配置后点一次登录还能再试。
    void stopAutoReconnect(const QString &why);
    // 401=「IP 不在白名单」时探一次本机公网 IP（每个 client 只探一次，失败了也不重试）
    void probePublicIpOnce();
    void fetchSelfInfo();   // 获取机器人自身信息
    void downloadAvatar(const QString &url, const QString &savePath);

    bool neizev(const QJsonObject &d, MessageEvent &ev);



    QString Post(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs, Callback finalCallback=Callback());
    QString Get(const QString &url,const QString &contentType, int timeoutMs,Callback finalCallback=Callback());


    void GetAsync(const QString &url, const QString &contentType, int timeoutMs, Callback callbacks=Callback()) ;
    QString GetSync(const QString &url, const QString &contentType, int timeoutMs);
    QString PatchSync(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs) ;
    QString put2(const QString &url, const QByteArray &data, const QString &contentType, int timeoutMs, Callback callbacks) ;
    QString put(const QString &url, const QByteArray &data, const QString &contentType, int timeoutMs);
    std::future<QByteArray> put2(const QString &url, const QByteArray &data, const QString &contentType, int timeoutMs);

    QString Delete(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs, Callback callbacks);
    QString DeleteSync(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs=30000);
    void DeleteAsync(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs=30000, Callback callbacks=Callback());
    // pluginErr（只对 type==1 生效）：非空 = 「plugin: 键有不可用的」→ 调用方**一个字都别发**，
    //   直接把它当接口返回值交回插件（JSON 数组，如 ["plugin:a","plugin:b"]）。
    QString processImageTags(QString &text, int type, QString &info, int targetType, const QString &openid, QString &message_reference, QString *pluginErr = nullptr);
    //processImageTags 纯回调版（堵塞版不受影响）：type==1 热路径零线程——
    //阶段1（同步微秒级）解析+缓存判断+读文件 → 待上传项走 uploadimgCb 回调链（不占线程）
    //→ 原子计数聚合 → 最后回调所在线程替换文本并回调 onDone(text, info, message_reference)。
    //仅 type==0/2 的阻塞型上传还保留单线程包装；type==1 全程零线程（渠道 3 富媒体用异步版）。
    //onDone 里可直接接着违禁词过滤+发消息（备用线程 park 的池条目会在收尾时 re-park 到
    //onDone 线程，发送走带 ctx 的 PostAsync，回池由发送回调负责）。
    // allowPluginKey：是否支持「plugin:名字」缓存键（见 api.cpp 的说明）。
    //   ⚠ 只在**原地同步**（阶段0/阶段1，同一个调用线程）里做：一旦媒体早已派发到别的线程
    //   （batchPart 那一趟正文），传 false —— 那种情况停不下来，也拿不到地方交返回值。
    // onDone 第 4 参 errJson 非空 = 「plugin: 键有不可用的」→ 本条消息**一个字都不发**，
    //   直接把不可用 key 的 JSON 数组当发送结果交回调用方（插件自己处理后重发）。
    void processImageTagsAsync(const QString &text, int type, int targetType, const QString &openid,
                               std::function<void(const QString &text, const QString &info,
                                                  const QString &message_reference,
                                                  const QString &errJson)> onDone,
                               bool allowPluginKey = false);


    QString PostSync(const QString &url, const QByteArray &jsonData, const QString &contentType, int timeoutMs);
    QString PostSync(const QString &url, const QJsonObject &jsonData, const QString &contentType, int timeoutMs);
    // 异步 POST，自动处理 token 过期刷新和去重重试（递归实现）
    void PostAsync(const QString& url, const QJsonObject& json,
                   const QString& contentType, int timeoutMs,
                   Callback finalCallback);
    void doPost(const QString& url, const QJsonObject& json,
                         const QString& contentType, int timeoutMs,
                Callback finalCallback, int retryCount);
    void postRawAsync(const QString &url, const QByteArray &data,
                               const QHash<QString, QString> &headers, int timeoutMs,
                      Callback callback);
private:


    QWebSocket m_webSocket;
    QNetworkAccessManager m_nam;
    QTimer m_heartbeatTimer; //心跳
    QTimer m_reconnectTimer; //重连
    QTimer m_handshakeTimer; //握手看门狗（单次 15 秒）

    // ── 自动撤回的环形缓冲：m_recallSlot[120][10]，每槽固定 10 条 ──
    //   定位：槽 = 到期时刻的秒数 % 120。扫描时只扫「上次扫到的那一秒」到「此刻-1 秒」
    //         之间的槽 —— 正常每跳 1 个槽，不遍历全部待撤消息。
    //   不用判到期时间：撤回上限 110 < 120 槽，而且扫描扫的是**上一秒**的槽（见 recallTickSelf），
    //         跟添加侧（[1,110] 秒后到期）永远差至少一个槽 —— 两边绝不会碰同一个槽。
    //   容量就是**每秒 10 条**（撤回接口的实际上限），不再自动扩容：满了这一秒多登记的
    //         直接丢掉。槽内是定长数组，写入只写自己那一格，没有分配、没有搬移。
    //   跨线程：登记可能来自插件工作线程、扫描在主线程 → 一把锁保护「槽内容 + 当前条数」，
    //         锁里只做字符串拷贝，真正的撤回请求（delete_messages）放到锁外发。
    // ⚠ 定时器**不在每个机器人身上**：几十个机器人各挂一个 1 秒定时器纯属浪费，
    //   改成全进程**一个**全局定时器，每秒遍历所有机器人各扫自己的槽（见 recallTickAll）。
    struct RecallItem {
        int     type = 0;       // 发送时的 type —— 撤回必须用同一个
        QString openid;
        QString msgid;          // 平台回执里的 "id"；空 = 该位空闲
    };
    static constexpr int kRecallSlots   = 120;
    static constexpr int kRecallPerSlot = 10;   // 每秒最多撤 10 条（平台上限），不做自动扩容
    QMutex            m_recallMutex;                      // 保护下面两个数组（写入可在任意线程）
    RecallItem        m_recallSlot[kRecallSlots][kRecallPerSlot]{};
    int               m_recallUsed[kRecallSlots]{};       // 各槽已登记条数（≤ kRecallPerSlot）
    std::atomic<int>  m_recallPending{0};                 // 本机器人待撤条数
    // 上次处理到的那一秒（时间戳）。下一跳只扫 now-1 .. last+1 之间的槽 ——
    // 跨度 1 就扫 1 个，卡了几秒就补几个，但只在安全窗内补（见 recallTickSelf）。
    qint64 m_recallLastSec = 0;

    // ── 全局撤回定时器（全进程唯一，所有 QQBotClient 共用）──
    //   recallEnsureTimer：登记消息后拉起全局定时器；任意线程可调，内部投递到主线程。
    //   recallTickAll    ：全局定时器每秒一跳，遍历 s_recallClients 让每个机器人各扫自己的槽；
    //                      全部机器人都没待撤消息时停表，一个都不闲着。
    static void recallEnsureTimer();
    static void recallTickAll();
    void recallTickSelf();       // 单个机器人的一次扫描（原 onRecallTick）
    static QList<QQBotClient *> s_recallClients;   // 只在主线程增删/遍历（构造、析构、定时器都在主线程）
    static QTimer *s_recallTimer;                  // 主线程创建，parent = qApp
    static std::atomic<bool> s_recallStarted;      // 定时器是否已启动（避免重复投递）
    static std::atomic<bool> s_recallPosted;       // 是否已投递过「去主线程启动」

    // ── 签到聚合（见上面 signAggBegin 的说明）──
    struct SignAggItem {
        QString name;      // 插件显示名（"纯白世界"），已去掉方括号
        QString text;      // 插件想发的那段正文（原样，未做 []() 重定向）
    };
    struct SignAgg {
        int     type   = 0;      // 发送用的 type（0 群 / 2 私聊 …）
        QString openid;
        QString msgId;           // **真实** msgid —— 被动回复要用它
        qint64  startMs = 0;     // 这轮签到的时刻
        qint64  dueMs   = 0;     // 结算时刻（新回执会往后推，但不超过 startMs + kSignAggMaxMs）
        int     expect  = 0;     // 本轮**预期**回话的插件数（开轮时按上一轮实测值取；0 = 还不知道，老实等超时）
        QStringList pluginUuids; // 本轮已经回过话的插件 uuid（去重；内置签到那块不算）
        QList<SignAggItem> items;
    };
    QMutex            m_signAggMutex;   // 回执可能来自插件的工作线程 → 表要加锁
    QHash<int, SignAgg> m_signAggs;
    int               m_signAggNext = 0;
    // 运行时学习：上一次结算时「实际回了话的插件数」+ 是否学过（0 也有意义：这账号没插件响应签到）
    int               m_signAggExpect  = 0;
    bool              m_signAggLearned = false;
    QTimer            m_signAggTimer;   // 主线程（构造里 connect），待结算期间 500ms 一跳
    // 把一块正文塞进聚合表（内置签到和插件回执共用的唯一落点）。命中 true = 已收下、别真发。
    // uuid 非空 = 插件回执（参与预期数计数/去重）；空 = 内置签到（只排队，不计数）。
    bool signAggPush(int token, const QString &name, const QString &text,
                     const QString &uuid = QString());
    void signAggArmTimer();             // 拉起定时器（跨线程会投递到主线程）
    bool signAggTake(int token, SignAgg &out);   // 锁内取出+删除，顺手更新「预期数」
    void signAggSettle(int token);               // 立刻结算（收齐了 → 不等超时）
    void onSignAggTimeout();            // 定时器到点：把到期的拼成一条发掉
    void sendSignAggOne(const SignAgg &a);
    static constexpr int kSignAggWaitMs = 1500;    // 起始等待
    static constexpr int kSignAggMaxMs  = 10000;   // 总上限（插件太慢就不再等了）
    static constexpr int kSignAggTickMs = 200;     // 定时器粒度

    QString m_accessToken,m_accessToken2;              // 运行时 token
    qint64 m_tokenExpireTime;           // 过期时间戳（秒）
    QString m_sessionId;
    qint64 m_seq;                       // 消息序号（用于心跳）
    bool m_isConnecting;

    int m_heartbeatIntervalSec;
    int m_invalidHeartbeatCount;
    bool m_suppressDisconnect = false;  // true = 这次 socket 断开是我们自己 abort 的，不排重连
    int m_gatewayFailStreak = 0;        // 连续几次拿不到 /gateway 地址（连续 3 次就作废本地 token）
    int m_reconnectOverflow = 0;        // 退避顶到 15 分钟后，每多试一次 +1 分钟的计数
    // 本次运行里用户是否明确要这个机器人在线（点过登录 / start 过）。
    // 有它才能同时满足两件事：手动点登录连上的账号被踢了也要自动重连；
    // 而用户点了「停止」之后不许再偷偷连回来（autoConnect 是持久化的设置，不能代替它）。
    bool m_userWantsOnline = false;
    // true = 撞上了「再试也没用」的错误（appid/secret 无效、机器人下架/封禁），已主动停止重试。
    // 只有再次 start()（用户点登录 / 自动登录）才清除 —— 避免 autoConnect 已是 true 的老账号
    // 在改错 secret 之后又被任何一条晚到的失败路径重新排上重连。
    bool m_autoReconnectBlocked = false;
    // 本次 WS 连上的时刻（秒）。断线时用它算「在线了多久」：
    //   30 分钟左右的断开是例行踢；几分钟就断、而且是 4030/40xx，那就是被拦/被踢。
    //   只看日志里那句写死的话永远分不清，加上时长才能一眼定性。
    qint64 m_connectedAtSec = 0;
    // 握手用的头有这两套：
    //   精简（默认，原来那套）——多数人正常；
    //   完整（浏览器风格：Origin/Accept/Accept-Language/Cache-Control…）——给「被网关
    //   安全策略判成攻击」的用户兜底，靠 4030 自动切换（见 onDisconnected）。
    bool m_wsFullHeaders = false;
    int  m_ws4030Streak = 0;   // 连续吃了几次 4030（每 3 次翻一套头，别在两个模式里死循环）
    bool m_ipProbeStarted = false;  // 探测公网 IP 只做一次（连上后复位，下个会话还能探）
};

#endif // QQBOTCLIENT_H