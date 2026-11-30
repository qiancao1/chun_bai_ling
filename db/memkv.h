#ifndef MEMKV_H
#define MEMKV_H

#include <QByteArray>
#include <QHash>
#include <QMutex>
#include <QString>
#include <atomic>

// ============================================================================
// MemKV —— 纯内存 KV 缓存（2026-11-13，2026-11-29 两轮收紧内存）
//
// 为什么不用数据库：cache_db 存的**只有上传缓存**（COS 链接 / file_info / 文件指纹），
// 值里自带过期时间，过了就没人要了。
//   · 条目可枚举上限：用户预计不超过 10 万条
//   · 重启丢失可接受：代价只是「同一个文件重新上传一次」
//   · 磁盘持久化带来的是纯负担：WAL 追加、commit、页缓存 miss、全局 m_mutex 串行
//
// 之前的实现（SQLite 单连接 + KvDB::m_mutex）：命中一条也要
//   拿全局锁 → reset → bind → step(B-tree) → 拷贝 → 解锁
// 实测 0.7ms/次，其中真正干活约 2μs，其余全是排队 —— 多线程全卡在这把锁上。
//
// 本类：64 个分片，每片一把 QMutex（Windows 上是 CRITICAL_SECTION，无竞争约 20ns）。
//   读：hash 定片 → 加锁 → QHash 查 → 判过期 → 返回（约 100ns，冲突概率 1/64）
//
// ---------------------------------------------------------------------------
// ★ key 只存哈希，不存原串（2026-11-29 第一轮）
//   调用方的 key 是 "appid:imageB_<完整绝对路径>"，85 字符 × UTF-16 = **170 字节**，
//   而 QHash 必须把 key 完整存一份 —— 单这一项就占了整条缓存的 54%。
//   这里改成 QHash<quint64, Entry>：
//     · 桶键 = FNV-1a 64（单趟扫过 key，本来就为算哈希扫一遍，不算额外成本）
//     · Entry 里另存 4 字节 keyCheck，命中后比对 —— 挡住哈希碰撞
//     · 两级都撞才会出错：2^-64（桶）× 2^-32（校验）≈ 2^-96
//       且图片缓存调用方还有 file_ver(size|mtime) 兜底
//
// ★ 值也结构体化，不再存拼接字符串（2026-11-29 第二轮）
//   原来一条值是 "<过期秒>||||ver=<size>|<mtime>||||<payload>" —— 里面的过期秒、
//   文件大小、文件修改时间**全是数字**，却按 UTF-16 文本存（每字符 2 字节）：
//       10 位过期秒 = 20B + "||||" 8B       = 28B
//       "ver=" + size|mtime                = 40B
//       富媒体的 "R<池id>|<t>"（仅旧版，现已改整数）= 30B
//   现在各自变成真正的整数字段（8B / 8+8 / 4+8），一条省 46~76 字节。
//   真正压不掉的是 payload 本身（URL / file_info），哈希表必须留、且必须能比较。
//
// ⚠ 不要在这里再塞「原始 key」做二次确认 —— 那就等于把省下的 170 字节又加回来了。
//   真要更高保证，请让调用方在**值**里存指纹（现在 imageB_ 就是这么做的）。
// ============================================================================
class MemKV
{
public:
    // ------------------------------------------------------------------
    // 结构化条目：调用方直接给字段、直接拿字段，不用再从字符串里解析。
    //
    //   body    载荷主体。普通条目 = URL / file_info 列表；富媒体条目为空。
    //   expireAt 绝对过期秒（0 = 永不过期）
    //   verA/verB 文件版本两段（imageB_ 用 size / mtime），0/0 = 无版本
    //   richId  富媒体：put 链接池编号（0 = 非富媒体）；富媒体的 base 串只在池里存一份
    //   richT   富媒体：指向 QQ CDN 那张图的时间戳 —— **必须原样存回，绝不能重算**
    //           （池条目的 cos 内容会被后续 put 覆盖，重算 t = 新链接 = 回源 = 串图）
    // ------------------------------------------------------------------
    struct MemEntry {
        QString body;
        qint64  expireAt = 0;
        qint64  verA = 0;
        qint64  verB = 0;
        quint32 richId = 0;
        qint64  richT = 0;
    };

    // maxEntries：条目总数上限。**不再整表清空**（2026-11-13）：
    //   按片均摊成「每片上限」，某片满了就在**该片内**按过期时间淘汰最老的一批。
    //   原来超限就整表清空，等于缓存每分钟被抹掉一次 —— 图片上传会变成每条消息都重传
    //   （实测：跑几十分钟后图片耗时从 1ms 涨到 700+ms）。
    explicit MemKV(int maxEntries = 100000);
    ~MemKV() = default;

    // 结构化读写（2026-11-29 第二轮起的主接口，api.cpp 全部走这两个）
    bool putEx(const QString &key, const MemEntry &e);
    bool getEx(const QString &key, MemEntry &out) const;   // 内部判过期，过期/不存在 = false

    // 兼容接口（值形如 "<过期秒>||||<body>"）：内部拆成字段存，读时原样拼回。
    // 保留是为了「万一还有别的调用点」也能继续工作，语义与旧版一致。
    bool put(const QString &key, const QString &value);
    QString get(const QString &key) const;

    bool remove(const QString &key);
    bool contains(const QString &key) const;

    void clear();
    // main.cpp 退出流程会调 close()（原来是清 KV 库的句柄），这里语义 = 释放内存
    void close() { clear(); }
    bool isOpen() const { return true; }

    // 条目总数（含已过期但还没被 sweepExpired 清掉的）
    int size() const { return m_count.load(std::memory_order_relaxed); }
    int maxEntries() const { return m_maxEntries; }
    int shardCap() const { return m_shardCap; }

    // 定时清理：删掉所有已过期的条目（**不再整表清空**，超限淘汰在 put 里按片做）
    // nowSec <= 0 表示取当前时间
    void sweepExpired(qint64 nowSec = 0);

private:
    struct Entry {
        QString body;
        qint64  expireAt = 0;
        qint64  verA = 0;
        qint64  verB = 0;
        qint64  richT = 0;
        quint32 richId = 0;
        quint32 keyCheck = 0;   // 完整 key 的 32 位校验，挡哈希碰撞
    };

    static const int kShards = 64;          // 必须是 2 的幂（shardOf 用位与）
    struct Shard {
        mutable QMutex lock;
        QHash<quint64, Entry> map;          // 桶键 = hashKey(key)
    };

    // FNV-1a 64：单趟扫过 UTF-16 数据
    static quint64 hashKey(const QString &key);
    static int     shardOf(quint64 h) { return int((h >> 58) & (kShards - 1)); }
    static quint32 checkOf(quint64 h) { return quint32(h) ^ quint32(h >> 32); }

    // 调用方必须已持 s.lock。把该片降到 3/4 容量：优先删**过期时间最早**的
    // （同一 TTL 下 expireAt 最小 = 写入最早），expireAt==0（永不过期）排最后才删。
    void evictLocked(Shard &s);

    Shard m_shards[kShards];
    int   m_maxEntries;
    int   m_shardCap;                       // = maxEntries / kShards（至少 64）
    std::atomic<int> m_count{0};
};

#endif // MEMKV_H
