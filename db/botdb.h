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

#ifndef BOTDB_H
#define BOTDB_H

#include "qqbotclient.h"
#include <QString>
#include <QByteArray>
#include <QMutex>
#include <QWaitCondition>
#include <QList>
#include <lmdb.h>

struct UserRecord {
    uint32_t seq_id;
    uint32_t bitmap;
    uint32_t record_time;
    uint32_t invited_group_count; //邀请请群数
    char nickname[64];
    char name[64];
};

struct GroupRecord {
    uint32_t create_time=0; //加群时间
    uint32_t inviter_seq_id=0; //邀请人id
    uint32_t bitmap=0;
    qint64 xychy_time=0;
    qint64 tq_CD=0;
    qint64 ncgx=0;   //昵称获取时间 一个月刷新一次
    char name[64];
    uint32_t qid[20];
    char autoref[128];
};


struct GroupRecord2 {
    uint32_t bitmap=0;
    uint32_t create_time=0; //加群时间
    uint32_t inviter_seq_id=0; //邀请人id
    qint64 ncgx=0;   //昵称获取时间 一个月刷新一次
    qint64 xychy_time=0;
    qint64 tq_CD=0;

    QString name;
    QString autoref;
    uint32_t qid[20];
    QList<int> jojnyz;//入群验证 id
    QList<int> jojntime;
};


#include <QHash>
#include <cstring>
#include <QDataStream>
// 1. 定义 BinKey 结构体
struct BinKey {
    unsigned char data[16];

    // 必须实现 operator==，QHash 需要用它来比较键
    inline bool operator==(const BinKey& other) const {
        return memcmp(data, other.data, 16) == 0;
    }
};

// 2. 为 BinKey 提供 qHash 重载（放在全局命名空间，与 BinKey 同一作用域）
inline uint qHash(const BinKey& key, uint seed = 0) {
    // 直接使用 Qt 提供的 qHashBits 来哈希 16 字节内存
    return qHashBits(key.data, sizeof(key.data), seed);
}


// 为 QDataStream 提供序列化支持
inline QDataStream &operator<<(QDataStream &out, const BinKey &key) {
    out.writeRawData(reinterpret_cast<const char*>(key.data), sizeof(key.data));
    return out;
}

inline QDataStream &operator>>(QDataStream &in, BinKey &key) {
    in.readRawData(reinterpret_cast<char*>(key.data), sizeof(key.data));
    return in;
}



struct SignRecord {
    quint32 day    = 0; //  上次签到的**本地日期**（QDate::toJulianDay()），跨天判定只看它
    quint32 total  = 0; //  总签到次数
    quint32 streak = 0; //  当前连续签到次数（昨天签过 → +1；断签 → 扣 3 天，扣没了才从 1 重算，不清零）
};

class BotDB : public QObject {
    Q_OBJECT
public:
    // 增加 initialMapSizeMB 参数，默认 64MB，用户可自行调整
    explicit BotDB(const QString& path, size_t initialMapSizeMB = 8);
    ~BotDB();

    // mapSizeOverride：0 = 用构造时的 m_initialMapSize；非 0 = 按指定 mapsize 打开
    //   （每日重载走这个，把当前大小传回去，见 reload()）
    bool open(size_t mapSizeOverride = 0);
    void close();

    // 每日 05:00 由 main.cpp 的定时器调用（见 main.cpp reloadBotDBs）。
    // 做的事就是 close() + open()：LMDB 是**整文件 mmap**，MDB_WRITEMAP 又把脏页直接算进
    // 工作集，跑一天后任务管理器里的 200~400MB 有相当一部分就是这块映射；mdb_env_close()
    // 会 UnmapViewOfFile，是真正「还回去」，比 SetProcessWorkingSetSize 那种只挪进 standby 干净。
    // ⚠ 两个必须保住的东西：
    //   1. 群缓存里 jojnyz / jojntime（待入群验证名单）是纯内存、不入库，close() 会整份清掉
    //      → 本函数先快照再回填；
    //   2. m_saveTimer 被 close() stop 掉，open() 不会重启 → 不拉起来「当日消息计数」再也不落盘。
    // ⚠ 不要在工作线程调（内部会 m_saveTimer->start()）；本函数设计成主线程调用。
    bool reload();

    // ---- m_env 生命周期租约（内部用）----
    // 读线程进来先 `BotDBEnvLease lease(this); if (!lease) 直接返回;`
    // close() / open() / 扩容换 env 时先把「新租约」关掉，再等已存在的租约全部退出，
    // 避免把已经 mdb_env_close() 或者还没 mdb_env_open() 的 MDB_env 交给 mdb_txn_begin
    // —— 那样会崩在 mdb_env_pick_meta 读 metas[0]->mm_txnid（就是 winDbg 里的 [+0x80] 空指针）。
    bool leaseEnv() const;
    void releaseEnv() const;
    void beginEnvChange();          // 进入「换环境」临界区（可重入）
    void endEnvChange();            // 退出「换环境」临界区
    void updateUserCache(const QByteArray &openidBin, const UserRecord &record);
    void updateGroupCache(const QByteArray &groupIdBin, const GroupRecord2 &record);
    // ==================== 订阅（2026-11-12 起存在 SQLite：db/subdb.*）====================
    // 这几个方法签名**一个字都没改**，但内部已经改成转发到全局 g_subdb；
    // 只有订阅库打不开（g_subdb == nullptr）时才退回下面 private 里的 *Legacy*（原 LMDB 实现）。
    // 为什么搬走：订阅是只增不减的业务数据，几百万条时 LMDB 的文件只涨不缩、整文件 mmap
    // 一路把工作集顶上去；SQLite 这边 cache_size 是硬上限，库再大常驻也就 2MB。
    // 订阅（添加）：标记 + 群ID
    bool addSubscription(const QString &mark, uint8_t param, const QString &groupId, const QList<QString> &data);
    //获取单个配置信息
    QString getSubscriptions(const QString &mark, uint8_t param, const QString &groupId) const;
    // 取消订阅（删除）：标记 + 群ID
    bool removeSubscription(const QString &mark, uint8_t param, const QString &groupId, const QList<QString> &data);
    bool clearSubscriptionsByMark(const QString &mark);
    // 获取某个标记下的所有群ID列表
    QStringList listSubscriptions(const QString &mark);
    static uint32_t nowMinutes();
    QList<QString> getAllGroupIds();
    uint32_t getOrUpdateUser(QQBotClient *qqbot, MessageEvent &ev, bool hc=false);
    uint32_t getOrUpdateUser(const QString &openid, QString &name);//不能删
    // 同上，额外带出审核后的昵称 review_name（可能为空，没审核过就是空串）
    uint32_t getOrUpdateUser(const QString &openid, QString &name, QString &review_name);
    bool getUserBySeqId(uint32_t seq_id, UserRecord &outRecord);

    bool updateUserBySeqId(uint32_t seq_id, const UserRecord &newRecord);
    bool updateUserBySeqId(uint32_t seq_id, std::function<void(UserRecord&)> updater);
    bool addGroup(const QString &groupIdHex, uint32_t createTimeMinutes, uint32_t inviterSeqId, uint32_t bitmap, const QString &name);
    bool addGroup(const QString &groupIdHex,const GroupRecord2 &record);
    // 原子读-改-写群记录：updater 在写事务 + m_mutex 内作用于**库里最新记录**，
    // 避免「先 getGroupInfo 拿旧快照、改完再 addGroup 整份写回」把并发改过的 bitmap（如自动撤回）冲掉。
    // 群在库里不存在时以全 0 GroupRecord2 传给 updater 并新建记录；写库失败返回 false。
    bool updateGroup(const QString &groupIdHex, const std::function<void(GroupRecord2 &)> &updater);
    bool getUsersByPage(bool onlyNameEmpty, int offset, int limit,
                        QList<UserRecord>& outUsers, int& totalCount);
    bool getGroupInfo(const QString &groupIdHex, GroupRecord2 &outRecord);
    template<typename Func>
    void withGroupInfo(const BinKey& key, Func&& func);
    bool getTodayDiff(uint32_t appid, const AccountStats &currentStats, AccountStats &diff);
    bool saveAccountStats(uint32_t appid, uint32_t minuteIndex, const AccountStats &stats);
    bool getAccountStats(uint32_t appid, uint32_t minuteIndex, AccountStats &outStats);
    bool deleteGroup(const QString &groupIdHex);
    bool getOpenIdBySeqId(uint32_t seqId, QString &outOpenidHex);
    bool addFriend(uint32_t userSeqId, uint32_t addTimeMinutes);
    bool removeFriend(uint32_t userSeqId);
    bool isFriend(uint32_t userSeqId);
    QList<int> getFriendList();
    // ==================== 批量导入好友（CSV 导入 union_openid 用）====================
    // 入参是 openid 的 **32 位十六进制字符串**（QQ 的 union_openid / member_openid 就是这个形态）。
    // 流程：users 子库里没有这个 openid → 分配一个新 seq_id 建档（users + seq_to_openid），
    //       再写 friends 子库。整批**一个写事务**（1054 条也就毫秒级，不留半截数据）。
    // 已经是好友的**不覆盖**原来的 add_time。
    //   outNew     = 本次新加进好友表的人数（含新建档的）
    //   outAlready = 本来就是好友、这次跳过的人数
    //   outInvalid = 无效行（不是 32 位十六进制）
    // 返回实际新增的好友数；返回 -1 表示整批失败（事务回滚）。
    int batchImportFriends(const QStringList &openidHexList, uint32_t addTimeMinutes,
                           int *outNew = nullptr, int *outAlready = nullptr,
                           QStringList *outInvalid = nullptr);

    // ==================== 积分（商店货币）系统 ====================
    // 每个用户一个 **8 字节有符号整数**（qint64）余额，独立存 LMDB 子库 "points"：
    //   key   = 用户 openid 的 16 字节二进制（与 users 子库同一套 key，别塞十六进制字符串）
    //   value = qint64 原始 8 字节（本机字节序，与工程里其它 record 一致）
    // 用途：插件商店扣费（见 pluginpage 的「铃铛商店」）；以后接广告系统加积分也走这里。
    // ⚠ 没有记录 = 0 分（不预写，省空间）。
    qint64 getPoints(const QByteArray &openidBin);
    bool   setPoints(const QByteArray &openidBin, qint64 points);
    // 加减（delta 可为负；减到 0 就停在 0，不会出现负分）。返回加完后的余额，失败返回 0。
    qint64 addPoints(const QByteArray &openidBin, qint64 delta, bool *ok = nullptr);
    // 扣费：**原子**（读-改-写同一个写事务 + 一把锁，多线程并发也不会双花）。
    //   余额不足 → false（余额不变），*balanceAfter = 当前余额；
    //   成功     → true，*balanceAfter = 扣完后的余额。
    bool   spendPoints(const QByteArray &openidBin, qint64 cost, qint64 *balanceAfter = nullptr);

    // ==================== 签到系统 ====================
    // 子库 "signs"：key = openid 16 字节（与 points 同一套 key），value = SignRecord（12 字节）。
    // ⚠ 没有记录 = 从来没签过（day=0/total=0/streak=0，不预写）。
    bool getSignRecord(const QByteArray &openidBin, SignRecord &out);
    bool putSignRecord(const QByteArray &openidBin, const SignRecord &rec);

    quint64 getUserTodayMsgCount(const QByteArray &openidBin);
    quint64 getGroupTodayMsgCount(const QByteArray &groupIdBin);
    bool batchAddGroups(const QList<QString>& groupIdHexList, uint32_t createTimeMinutes);
    bool batchAddFriends(const QList<uint32_t>& userSeqIds, uint32_t addTimeMinutes);
    void cleanExpiredJojiyzCache(int expireMinutes = 5, int appid=0);
    // 手动「重置用户 / 群缓存」（设置页诊断按钮用）：清掉两份内存缓存，
    // 下次访问按需从 LMDB 重新加载。群缓存里带「待入群验证名单」的那几条**保留**
    // （jojnyz/jojntime 是纯内存、不入库，清掉就把正在验证的人丢了）。
    void clearAllCaches();
    bool addJojiyzRecord(const QString &groupIdHex, int userId);


    QHash<BinKey, UserRecord> m_userCache;
    QHash<BinKey, GroupRecord2> m_groupCache;
    QHash<BinKey, quint64> m_userDailyMsg;   // 用户今日消息数
    QHash<BinKey, quint64> m_groupDailyMsg;  // 群今日消息数
    QMutex m_msgMutex;
private:
    // ---- 订阅的 LMDB 兜底实现：只有 g_subdb == nullptr（订阅库打不开）时才走 ----
    // 保留原实现是为了「订阅库挂了功能也不能丢」，正常路径永远走 SQLite。
    bool addSubscriptionLegacy(const QString &mark, uint8_t param, const QString &groupId, const QList<QString> &dataList);
    QString getSubscriptionsLegacy(const QString &mark, uint8_t param, const QString &groupId) const;
    bool removeSubscriptionLegacy(const QString &mark, uint8_t param, const QString &groupId, const QList<QString> &dataList);
    bool clearSubscriptionsByMarkLegacy(const QString &mark);
    QStringList listSubscriptionsLegacy(const QString &mark);
    // 把旧 LMDB subscriptions 子库搬进 SQLite。每个账号库只搬一次（subdb 的 meta 表打标记）。
    // ⚠ 只读不删：搬完旧数据仍留在 data.mdb 里当离线备份。
    void migrateSubscriptions();

    // 内部辅助函数（原有）
    uint32_t getNextSeqId(MDB_txn *txn);
    int putRecord(MDB_txn *txn, MDB_dbi dbi, const QByteArray &keyData, const void *data, size_t size);
    // outRc 可选：回传 mdb_get 的原始错误码，便于调用方区分「未找到」与「读取失败」
    bool getRecord(MDB_txn *txn, MDB_dbi dbi, const QByteArray &keyData, void *outData, size_t size, int *outRc = nullptr);
    int delRecord(MDB_txn *txn, MDB_dbi dbi, const QByteArray &keyData);
    bool saveSeqToOpenId(MDB_txn *txn, uint32_t seqId, const QByteArray &openidBin);
    bool getOpenIdBySeq(MDB_txn *txn, uint32_t seqId, QByteArray &outOpenidBin);
    static uint64_t makeFriendKey(uint32_t a, uint32_t b);

    // 新增：自动扩容相关
    bool increaseMapSize();                      // 翻倍 mapsize，返回是否成功
    bool reopenEnvironment();                    // 重新打开环境（扩容后调用）
    bool ensureSparseFile();                     // Windows 下设置稀疏文件

    // 泛型写入重试器：执行一个 lambda（接受 MDB_txn*，返回 int），若返回 MDB_MAP_FULL 则自动扩容重试
    // onCommitted：commit 成功后、**m_mutex 尚未释放时**回调（用来更新内存缓存），
    // 杜绝「A 先提交、B 后提交先刷缓存、A 最后刷缓存把旧快照盖回去」的乱序覆盖。
    // 回调里只允许拿 m_cacheMutex（锁序 m_mutex → m_cacheMutex，与 close() 一致），不得再写库。
    template<typename Func>
    bool retryWrite(Func writeFunc, int maxRetries = 3, std::function<void()> onCommitted = nullptr);

    QString m_path;
    size_t m_initialMapSize;    // 用户指定的初始大小（字节）
    size_t m_currentMapSize;    // 当前生效的 mapsize（字节）
    MDB_env* m_env = nullptr;
    MDB_dbi  m_dbi_users = 0;
    MDB_dbi  m_dbi_seq_idx = 0;
    MDB_dbi  m_dbi_groups = 0;
    MDB_dbi  m_dbi_friends = 0;
    MDB_dbi m_dbi_subscriptions = 0;  // 订阅数据库

    QMutex   m_mutex{QMutex::Recursive};   // Recursive：retryWrite 持锁时遇 MAP_FULL 会重入 close()/reopenEnvironment()
    QMutex m_cacheMutex;  // 如果多线程调用，需要加锁

    // ---- m_env 租约状态 ----
    // m_envUsers        = 正在使用 m_env 的读操作数（配额内不加 m_mutex，性能敏感）
    // m_envChangeDepth  > 0 表示正在关/换环境，此时一律拒绝新租约
    mutable QMutex         m_envLeaseMutex;
    mutable QWaitCondition m_envIdleCond;
    mutable int            m_envUsers = 0;
    int                    m_envChangeDepth = 0;

    MDB_dbi m_dbi_account_stats = 0;

    // 积分（商店货币）子库：key = openid 16 字节，value = qint64 余额
    MDB_dbi m_dbi_points = 0;

    // 签到记录子库：key = openid 16 字节，value = SignRecord（12 字节）
    MDB_dbi m_dbi_signs = 0;

    QString m_todayDate;                     // 当前日期字符串，用于判断日期切换
    QTimer *m_saveTimer;                     // 定时保存（例如每60秒）
    QTimer *m_cacheTimer;


    static GroupRecord toGroupRecord(const GroupRecord2& src);
    static GroupRecord2 toGroupRecord2(const GroupRecord& src);


    void loadDailyStats();                   // 加载当日统计文件
    void saveDailyStats();                   // 保存当日统计文件
    void checkDayChange();                   // 检查是否跨天，跨天则重置并加载新一天;


    void cleanUserCache();
    void cleanGroupCache();

    void checkCleanup();
};

// 环境租约（RAII）：构造 = 锁定当前 m_env 不被换掉，析构 = 归还。
// 用法：函数开头 `BotDBEnvLease lease(this); if (!lease) return ...;` 之后就可以随便用 m_env。
class BotDBEnvLease {
public:
    explicit BotDBEnvLease(const BotDB *db) : m_db(db) { m_ok = db && db->leaseEnv(); }
    ~BotDBEnvLease() { if (m_ok) m_db->releaseEnv(); }

    BotDBEnvLease(const BotDBEnvLease &) = delete;
    BotDBEnvLease &operator=(const BotDBEnvLease &) = delete;

    operator bool() const { return m_ok; }

private:
    const BotDB *m_db = nullptr;
    bool m_ok = false;
};

#endif // BOTDB_H