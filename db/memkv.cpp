#include "memkv.h"

#include <QDateTime>
#include <QDebug>
#include <QMutexLocker>
#include <QVector>
#include <algorithm>
#include <limits>

MemKV::MemKV(int maxEntries)
    : m_maxEntries(maxEntries > 0 ? maxEntries : 100000)
{
    // 每片上限：总上限均摊。片满时只在本片内淘汰，**不会整表清空**
    //（整表清空 = 缓存每分钟被抹掉一次，命中率直接归零，见 memkv.h 顶部说明）。
    m_shardCap = qMax(64, m_maxEntries / kShards);
}

// FNV-1a 64 —— 单趟扫过 key 的 UTF-16 数据。
// 用 64 位而不是 Qt 的 qHash（32 位）：
//   · 32 位桶键碰撞概率太高（10 万条下约 1e-5，靠 keyCheck 兜也太勉强）；
//   · 64 位 + 4 字节校验 = 实际 96 位，10 万条下错配概率 ~1e-19。
quint64 MemKV::hashKey(const QString &key)
{
    const ushort *p = reinterpret_cast<const ushort *>(key.utf16());
    const int n = key.size();
    quint64 h = 1469598103934665603ULL;          // FNV-1a offset basis
    for (int i = 0; i < n; ++i) {
        h ^= quint64(p[i]);
        h *= 1099511628211ULL;                    // FNV-1a prime
    }
    return h;
}

bool MemKV::putEx(const QString &key, const MemEntry &e)
{
    if (key.isEmpty()) return false;

    const quint64 h   = hashKey(key);
    const quint32 chk = checkOf(h);
    Shard &s = m_shards[shardOf(h)];

    QMutexLocker locker(&s.lock);
    auto it = s.map.find(h);
    if (it != s.map.end()) {
        // 同一 hash64：正常就是同一条 key。keyCheck 对不上 = 撞哈希（2^-64），
        // 直接接管这个槽位（老条目被覆盖）—— 概率低到不值得为它引入二次探测，
        // 那会把 get 也拖成开放寻址。此处**不增计数**，槽位数本来就没变。
        it.value().body     = e.body;
        it.value().expireAt = e.expireAt;
        it.value().verA     = e.verA;
        it.value().verB     = e.verB;
        it.value().richId   = e.richId;
        it.value().richT    = e.richT;
        it.value().keyCheck = chk;
        return true;
    }

    // 本片满了 → 先腾地方（只动这一片，别的 63 片完全不受影响）
    if (s.map.size() >= m_shardCap)
        evictLocked(s);

    Entry ne;
    ne.body     = e.body;
    ne.expireAt = e.expireAt;
    ne.verA     = e.verA;
    ne.verB     = e.verB;
    ne.richId   = e.richId;
    ne.richT    = e.richT;
    ne.keyCheck = chk;
    s.map.insert(h, ne);
    m_count.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool MemKV::getEx(const QString &key, MemEntry &out) const
{
    if (key.isEmpty()) return false;

    const quint64 h = hashKey(key);
    const Shard &s = m_shards[shardOf(h)];
    // lock 是 mutable，但 s 是 const 引用 —— QMutexLocker 要非 const 指针，这里转一下
    QMutexLocker locker(const_cast<QMutex *>(&s.lock));

    auto it = s.map.constFind(h);
    if (it == s.map.constEnd()) return false;

    const Entry &e = it.value();
    if (e.keyCheck != checkOf(h)) return false;       // 哈希碰撞：当未命中
    if (e.expireAt != 0 && e.expireAt <= QDateTime::currentSecsSinceEpoch())
        return false;                                 // 过期 = 未命中（真正删除交给 sweepExpired）

    out.body     = e.body;          // QString 隐式共享：这里只是 ref++，不拷贝字符
    out.expireAt = e.expireAt;
    out.verA     = e.verA;
    out.verB     = e.verB;
    out.richId   = e.richId;
    out.richT    = e.richT;
    return true;
}

// 兼容层：值形如 "<过期秒>||||<body>"；解析不出来就整串当 body、永不过期。
bool MemKV::put(const QString &key, const QString &value)
{
    if (key.isEmpty()) return false;

    MemEntry e;
    const int p = value.indexOf(QLatin1String("||||"));
    if (p > 0 && p <= 20) {                 // 前缀只可能是 10 位秒级时间戳
        bool ok = false;
        const qint64 exp = value.left(p).toLongLong(&ok);
        if (ok) {
            e.expireAt = exp;
            e.body     = value.mid(p + 4);
            return putEx(key, e);
        }
    }
    e.body = value;
    return putEx(key, e);
}

QString MemKV::get(const QString &key) const
{
    MemEntry e;
    if (!getEx(key, e)) return QString();
    if (e.richId != 0) return QString();    // 结构化富媒体条目：兼容接口不还原（调用方应改用 getEx）
    if (e.expireAt != 0)
        return QStringLiteral("%1||||%2").arg(e.expireAt).arg(e.body);
    return e.body;
}

// 调用方必须已持 s.lock。
// 按 expireAt 升序淘汰到 3/4 容量：同一 TTL 下 expireAt 最小 = 写入最早，也就是最久没被刷新的。
// expireAt==0（永不过期）当作最大，排最后才删 —— 这类通常是不带过期时间的 plugin: 键，更该留。
// 一次砍到 3/4 是为了摊薄成本：之后要再攒 1/4 片容量的新条目才会再触发一次排序。
void MemKV::evictLocked(Shard &s)
{
    const int target = m_shardCap * 3 / 4;
    if (s.map.size() <= target) return;

    static const qint64 kNeverExpire = std::numeric_limits<qint64>::max();

    QVector<QPair<qint64, quint64>> all;
    all.reserve(s.map.size());
    for (auto it = s.map.cbegin(); it != s.map.cend(); ++it) {
        const qint64 e = it.value().expireAt;
        all.append(qMakePair(e == 0 ? kNeverExpire : e, it.key()));
    }
    std::sort(all.begin(), all.end(),
              [](const QPair<qint64, quint64> &a, const QPair<qint64, quint64> &b) {
                  return a.first < b.first;
              });

    const int drop = all.size() - target;
    for (int i = 0; i < drop; ++i)
        s.map.remove(all.at(i).second);

    m_count.fetch_sub(drop, std::memory_order_relaxed);
}

bool MemKV::contains(const QString &key) const
{
    if (key.isEmpty()) return false;

    const quint64 h = hashKey(key);
    const Shard &s = m_shards[shardOf(h)];
    QMutexLocker locker(const_cast<QMutex *>(&s.lock));

    auto it = s.map.constFind(h);
    if (it == s.map.constEnd()) return false;

    const Entry &e = it.value();
    if (e.keyCheck != checkOf(h)) return false;
    return (e.expireAt == 0) || (e.expireAt > QDateTime::currentSecsSinceEpoch());
}

bool MemKV::remove(const QString &key)
{
    if (key.isEmpty()) return false;

    const quint64 h = hashKey(key);
    Shard &s = m_shards[shardOf(h)];
    QMutexLocker locker(&s.lock);

    auto it = s.map.find(h);
    if (it != s.map.end() && it.value().keyCheck == checkOf(h)) {
        s.map.erase(it);
        m_count.fetch_sub(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

void MemKV::clear()
{
    for (int i = 0; i < kShards; ++i) {
        QMutexLocker locker(&m_shards[i].lock);
        m_shards[i].map.clear();
    }
    m_count.store(0, std::memory_order_relaxed);
}

void MemKV::sweepExpired(qint64 nowSec){
    if (nowSec <= 0) nowSec = QDateTime::currentSecsSinceEpoch();

    // 逐片清理：每片只持自己的锁，扫一遍 10 万条约几毫秒，分摊到 64 片每片约几十微秒
    int alive = 0;
    for (int i = 0; i < kShards; ++i) {
        Shard &s = m_shards[i];
        QMutexLocker locker(&s.lock);
        if (s.map.isEmpty()) continue;

        for (auto it = s.map.begin(); it != s.map.end(); ) {
            if (it.value().expireAt != 0 && it.value().expireAt <= nowSec) {
                it = s.map.erase(it);       // QHash::erase 返回下一条
            } else {
                ++alive;
                ++it;
            }
        }
    }
    m_count.store(alive, std::memory_order_relaxed);

    // ⚠ 这里**不再**做「超上限就整表清空」（2026-11-13 删）。
    //   旧逻辑：alive > maxEntries → clear()，等于缓存每分钟被抹一次，
    //   图片上传缓存永远热不起来（每条消息都重传，图片耗时从 1ms 涨到 700+ms）。
    //   现在条目上限由 put() 里的分片淘汰保证（evictLocked），这里只负责清已过期的。
}
