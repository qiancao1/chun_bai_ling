#include "plts.h"
#include "global.h"
#include "ui_plts.h"
#include <QMessageBox>
#include <QThreadPool>
#include <QDateTime>
#include <QFileDialog>
#include <QFile>
#include <QDir>
#include <QPushButton>
#include <QStandardPaths>
#include <QSet>
#include <QMutex>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <atomic>

// 批量推送的成功/失败计数：改成异步发送后由回调线程累加，必须原子
// （多个请求同时在飞 → 回调可能并发，普通 int 的 ++ 会丢计数）
std::atomic<int> 成功数量g{0};
std::atomic<int> 成功数量f{0};
std::atomic<int> 失败数量f{0};
std::atomic<int> 失败数量g{0};
QList<int> ts_m_friendStatus;
QList<QString> ts_m_groupStatus;
QString ts_m_text= QString();
bool ts_m_stopPush = false;

// 批量推送的失败名单（2026-12-27）：
//   私聊/群推送都走 send_msgAsync 异步回调，回包里的成功/失败在这里统计。
//   失败按「能不能删」分两类：
//     dead = 已注销(11255/40011028) / 无好友关系(40054004) → 可安全从好友库删
//     net  = 网络错误(302/超时/空回包) 等临时失败           → 只计数，不删
struct PushFailItem {
    int     seq    = 0;       // 好友 seq（私聊）/ 下标（群）
    QString openid;           // 好友 openid / 群号
    QString kind;             // "dead"（确定可删） / "net"（临时失败）
    QString reason;           // 平台报错摘要（已压成单行）
};
QList<PushFailItem> ts_m_friendFails;
QList<PushFailItem> ts_m_groupFails;
QMutex ts_m_failMutex;        // 保护上面两个名单 + 名单文件追加
std::atomic<int> ts_m_pushGen{0};   // 批次号：重新生成推送文件后，上一批在飞的回调不再入账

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

// 重新生成推送文件时清掉旧批次统计/名单
void resetPushFailState(const QString &appid)
{
    QMutexLocker locker(&ts_m_failMutex);
    ts_m_friendFails.clear();
    ts_m_groupFails.clear();
    QFile::remove(pushFailFilePath(appid, true));
    QFile::remove(pushFailFilePath(appid, false));
}

} // namespace

                    // 应用ID，用于文件名
plts::plts(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::plts)
{

    ui->setupUi(this);

    m_saveTimer = new QTimer(this);
    connect(m_saveTimer, &QTimer::timeout, [this](){
        保存();
        if(!ts_m_stopPush) m_saveTimer->stop();
    });
}

plts::~plts()
{
    delete ui;
}

void plts::extracted(QList<int> &pendingFriends) {
    for (int seq : std::as_const(ts_m_friendStatus)) {
        if (seq != 0)
            pendingFriends.append(seq);
    }
}
void plts::extracted(QList<QString> &pendingGroups) {
    for (const QString &gid : std::as_const(ts_m_groupStatus)) {
        if (!gid.isEmpty())
            pendingGroups.append(gid);
    }
}
bool plts::保存() {
    // 好友列表：只保存未完成的（seq != 0）
    QList<int> pendingFriends;
    extracted(pendingFriends);

    QFile fFile(QString("data/%1_f.bin").arg(g_appid));
    if (!fFile.open(QIODevice::WriteOnly))
        return false;
    QDataStream out(&fFile);
    out << pendingFriends; // 只写未完成的
    fFile.close();

    // 群列表：只保存未完成的（非空）
    QList<QString> pendingGroups;
    extracted(pendingGroups);

    QFile gFile(QString("data/%1_g.bin").arg(g_appid));
    if (!gFile.open(QIODevice::WriteOnly))
        return false;
    QDataStream out2(&gFile);
    out2 << pendingGroups;
    gFile.close();
    if (pendingGroups.size() == 0 && pendingFriends.size() == 0)
        ts_m_stopPush = false;

    int g_len = ts_m_groupStatus.size();
    int f_len = ts_m_friendStatus.size();
    ui->ts_ztbq->setText(QString("群：%1/%2 好友：%3/%4 ｜ 私聊 成功%5 失败%6 ｜ 群 成功%7 失败%8")
        .arg(g_len - pendingGroups.size()).arg(g_len)
        .arg(f_len - pendingFriends.size()).arg(f_len)
        .arg(成功数量f.load()).arg(失败数量f.load())
        .arg(成功数量g.load()).arg(失败数量g.load()));
    return true;
}
void plts::加载()
{
    ts_m_friendStatus.clear();
    ts_m_groupStatus.clear();

    QFile fFile(QString("data/%1_f.bin").arg(g_appid));
    if (fFile.open(QIODevice::ReadOnly)) {
        QDataStream in(&fFile);
        in >> ts_m_friendStatus;
        fFile.close();
    }
    QFile gFile(QString("data/%1_g.bin").arg(g_appid));
    if (gFile.open(QIODevice::ReadOnly)) {
        QDataStream in(&gFile);
        in >> ts_m_groupStatus;
        gFile.close();
    }
    // 失败名单从磁盘读回（重启后内存为空；失败计数以名单条数为准）
    const QString appidStr = QString::number(g_appid);
    loadPushFailFile(ts_m_friendFails, appidStr, true);
    loadPushFailFile(ts_m_groupFails, appidStr, false);
    失败数量f.store(ts_m_friendFails.size());
    失败数量g.store(ts_m_groupFails.size());
}
void plts::on_sctswj_2_clicked()
{
    if(ts_m_stopPush)
    {
        QMessageBox::warning(this,"已经在运行","已经在群发中 点击这个按钮无效");
        return;
    }
    if(!g_botdb.contains(g_appid))
    {
        QMessageBox::warning(this,"生成失败","请登录账号 自动打开数据库后再试试");
        return;
    }
    if(ui->checkBox_tsq->checkState() == false && ui->checkBox_tsq->checkState() == ui->checkBox_tssl->checkState()) //懒得优化就这样子吧
    {
        QMessageBox::warning(this,"生成失败","推送群 或推送好友必须打勾一个");
        return ;
    }
    auto *db = g_botdb[g_appid];
    ts_m_friendStatus.clear();
    ts_m_groupStatus.clear();
    // 新批次：清旧失败名单/统计，批次号 +1（上一批还在飞的回调不再入账）
    resetPushFailState(QString::number(g_appid));
    成功数量f.store(0);
    失败数量f.store(0);
    成功数量g.store(0);
    失败数量g.store(0);
    ts_m_pushGen.fetch_add(1, std::memory_order_relaxed);
    if(ui->checkBox_tsq->checkState())
    {
        QHash<QString,int> fullGroups;
        {
            // 先拷快照：避免遍历期间长期持锁
            QMutexLocker locker(&chatPage->m_GMutex);
            fullGroups = chatPage->全量群;
        }
        for (auto it = fullGroups.begin(); it != fullGroups.end(); ++it) {
            int appid =it.value();
            if (g_appid != appid) continue;
            ts_m_groupStatus.append(it.key());
        }
    }
    if(ui->checkBox_tssl->checkState())
        ts_m_friendStatus = db->getFriendList();
    if(ts_m_groupStatus.size()==0 && ts_m_friendStatus.size()==0)
    {
        QMessageBox::warning(this,"失败","要推送的群或好友为0 生成失败");
        return ;
    }

    if(保存()) QMessageBox::warning(this,"生成完成","点击开始推送进行推送吧 注意 群 只选了 全量群 其他群没主动能力也不行");
    else QMessageBox::warning(this,"生成失败","写出到文件失败");
}

// ==================== 导入好友（CSV/TXT 的 union_openid 列）====================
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

    // ---- 找 union_openid 列：先按表头找，没有表头就从右往左猜一个十六进制列 ----
    int col = -1;
    int startLine = 0;
    for (int i = 0; i < qMin(lines.size(), 5) && col < 0; ++i) {
        const QStringList fields = splitCsvLine(lines.at(i));
        for (int c = 0; c < fields.size(); ++c) {
            if (fields.at(c).trimmed().toLower() == "union_openid") {
                col = c;
                startLine = i + 1;   // 表头下面才是数据
                break;
            }
        }
    }
    if (col < 0) {
        // 没有表头：取第一个非空行里**最靠右**的十六进制列
        // （openid,union_openid 两列内容一样时优先拿 union_openid 那一列）
        for (int i = 0; i < lines.size(); ++i) {
            if (lines.at(i).trimmed().isEmpty()) continue;
            const QStringList fields = splitCsvLine(lines.at(i));
            for (int c = fields.size() - 1; c >= 0; --c) {
                if (isOpenidHex(fields.at(c).trimmed())) { col = c; break; }
            }
            if (col >= 0) { startLine = i; break; }
        }
    }
    if (col < 0) {
        QMessageBox::warning(this,"导入失败","没找到 union_openid 列（文件里没有任何 32 位十六进制的 ID）");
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
            QString("没有一条有效 union_openid\n（共 %1 行数据，全部无效或为空）").arg(dataRows));
        return;
    }

    // ---- 二次确认：账号 + 数量 + 不可撤销提示，默认按钮是「取消」----
    QString info = QString("%1\n%2\n\n"
                           "文件：%3\n"
                           "有效 union_openid：%4 条（原始 %5 行，重复 %6 行）")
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
    done += "\n\n下一步：勾选「推送私聊」→ 点「生成推送文件」→ 再点「开始推送」。";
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

    // 以磁盘上的失败名单为准（重启后内存是空的）
    loadPushFailFile(ts_m_friendFails, appidStr, true);

    QList<PushFailItem> dead;
    {
        QMutexLocker locker(&ts_m_failMutex);
        for (const PushFailItem &it : std::as_const(ts_m_friendFails)) {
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
        for (const PushFailItem &it : std::as_const(ts_m_friendFails)) {
            if (removedSeqs.contains(it.seq)) continue;   // 删成功的不再留在名单里
            remain.append(it);
        }
        ts_m_friendFails = remain;
        remainCount = remain.size();
        rewritePushFailFile(appidStr, true, ts_m_friendFails);
    }

    QMessageBox::information(this, "删除完成",
        QString("已从好友库删除：%1 个\n删除失败（保留在名单里）：%2 个\n名单剩余：%3 条")
            .arg(removedSeqs.size()).arg(failed).arg(remainCount));
}

void plts::on_sctswj_clicked(bool checked)
{
    if(ts_m_stopPush)
    {
        QMessageBox::warning(this,"已经在运行","已经在群发中 点击这个按钮无效");
        return;
    }

    QFile::remove(QString("data/%1_f.bin").arg(g_appid));
    QFile::remove(QString("data/%1_g.bin").arg(g_appid));

}
void plts::on_tzts_clicked(bool checked)
{
    ts_m_stopPush = false;
    m_saveTimer->stop();
    保存();

}



class ___tsnr_f : public QRunnable {
public:
    // 通过构造函数把需要的数据传进来（如果有的话）
    ___tsnr_f() {}

    void run() override {
        auto *db = g_botdb[g_appid];
        QQBotClient *bot = m_botClients[g_appid];
        // 一次扫库拿到所有好友可用的被动回复 msgid（窗口 1 小时），下面每 60 秒再补扫一次
        // （好友多、队列长时跑过 1 小时，老 msgid 就作废了 → 必须换新的，不能一直用开局那份）
        LogDB *ldbF = g_logdb[mapTypeToTabIndex(2)].get();
        QHash<QString, QStringList> replyIds;
        if (ldbF) replyIds = ldbF->getRecentMsgIdMap(QString::number(g_appid), false);
        QElapsedTimer replyIdsTimerF;
        replyIdsTimerF.start();

        QString pname = "[批量推送]";
        int len = ts_m_friendStatus.size();

        // 好友**没有**分钟限制（「30 条/分钟」只是「未认证」机器人才有的，这里都是有认证的）→
        // 只做秒级限速：被动回复走**本号** 60 条/秒（paceMsgIdReply 按 appid 分桶）；
        // 主动发送维持原来的 8 条/秒。
        const int maxPerSec = 8;
        const int minIntervalMs = 1000 / maxPerSec;   // 125ms
        QElapsedTimer timer;
        timer.start();
        const QString appidStr = QString::number(g_appid);
        const int gen = ts_m_pushGen.load(std::memory_order_relaxed);

        for (int i = 0; i < len; ++i) {
            if (i >= len) return;
            if (!ts_m_stopPush) return;
            if (ts_m_friendStatus[i] == 0) continue;

            // 每 60 秒换一份 msgid：老的可能已经超过 1 小时窗口，再拿去发会被平台拒（消息就丢了）
            if (ldbF && replyIdsTimerF.elapsed() > 60 * 1000) {
                replyIds = ldbF->getRecentMsgIdMap(QString::number(g_appid), false);
                replyIdsTimerF.restart();
            }

            const int seqId = ts_m_friendStatus[i];
            QString user;
            db->getOpenIdBySeqId(seqId, user);

            if (user.isEmpty()) {
                // 取不到 openid：send_msgAsync 会直接返回、不触发回调（也发不出去）
                // 记一条临时失败（不删好友），别让这个人在统计里凭空消失
                失败数量f.fetch_add(1, std::memory_order_relaxed);
                PushFailItem it;
                it.seq    = seqId;
                it.kind   = QStringLiteral("net");
                it.reason = QStringLiteral("取不到 openid，未发送");
                recordPushFail(ts_m_friendFails, appidStr, true, it);
                ts_m_friendStatus[i] = 0;
                continue;
            }

            // 混合发送：有 msgid 就走被动回复（好友窗口 1 小时），没有就走主动发送
            QString msgid = replyIds.value(user).value(0);

            // ⚠ text 必须传**局部副本**：send_msgAsync 会原地改写正文（摘 #^/#$、改插件指令名、追小尾巴）
            QString text = ts_m_text;

            // 异步发送 + 回调统计：成功/失败按平台真实回包算
            // （以前没回调：失败回包直接丢，成员还被当成已发清零，事后无从删除）
            bot->send_msgAsync(2, user, pname, text, msgid, 0, false, 0, false,
                               [seqId, user, appidStr, gen](const QString &resp, QNetworkReply::NetworkError err) {
                                   if (ts_m_pushGen.load(std::memory_order_relaxed) != gen) return;
                                   if (isPushSendSuccess(resp)) {
                                       成功数量f.fetch_add(1, std::memory_order_relaxed);
                                   } else {
                                       失败数量f.fetch_add(1, std::memory_order_relaxed);
                                       PushFailItem it;
                                       it.seq    = seqId;
                                       it.openid = user;
                                       it.kind   = isPermanentPushFail(resp) ? QStringLiteral("dead") : QStringLiteral("net");
                                       it.reason = pushErrorSummary(resp, err);
                                       recordPushFail(ts_m_friendFails, appidStr, true, it);
                                   }
                               });
            ts_m_friendStatus[i] = 0;

            if (!msgid.isEmpty()) {
                paceMsgIdReply(60, QString::number(g_appid));   // 被动回复：本号 60 条/秒
            } else {
                qint64 elapsed = timer.elapsed();
                if (elapsed < minIntervalMs) {
                    QThread::msleep(minIntervalMs - elapsed);
                }
                timer.restart();      // 重置计时器，准备下一次间隔计算
            }
        }
    }

private:

};
class ___tsnr_g : public QRunnable {
public:
    // 通过构造函数把需要的数据传进来（如果有的话）
    ___tsnr_g() {}

    void run() override {
        QQBotClient *bot = m_botClients[g_appid];
        // 群日志库（type=0 → tabIndex=1）
        LogDB *ldb = g_logdb[mapTypeToTabIndex(0)].get();
        // 群的被动回复窗口 1 小时（旧口径 5 分钟），整批推送可能跑很久 → 先扫一次，之后每 60 秒重扫
        // （既换掉快过期的，也补上这一分钟内新收到的）
        QHash<QString, QStringList> replyIds;
        if (ldb) replyIds = ldb->getRecentMsgIdMap(QString::number(g_appid), true);
        QElapsedTimer replyIdsTimer;
        replyIdsTimer.start();

        QString pname="[批量推送]";
        int len = ts_m_groupStatus.size();

        // 群硬限：只有「主动发送」（不带 msgid）才吃 50 条/分钟（官方 60，留 10 条保险）；
        // 被动回复不占这个额度（只受 paceMsgIdReply 的**本号** 60 条/秒限制）。
        // 主动额度满 50 条就睡到下一个整分钟再继续，期间支持中途停止（ts_m_stopPush）。
        const int GROUP_MIN_LIMIT = 50;
        int sentThisMinute = 0;                      // 本分钟内「主动发送」条数
        qint64 minuteStart = QDateTime::currentMSecsSinceEpoch();
        const QString appidStr = QString::number(g_appid);
        const int gen = ts_m_pushGen.load(std::memory_order_relaxed);

        for(int i=0;i<len;i++)
        {

            if(!ts_m_stopPush) return;
            if(i>=len) return;
            if(ts_m_groupStatus[i].isEmpty()) continue;

            if (ldb && replyIdsTimer.elapsed() > 60 * 1000) {
                replyIds = ldb->getRecentMsgIdMap(QString::number(g_appid), true);
                replyIdsTimer.restart();
            }

            // 混合发送：有 msgid 就走被动回复（群窗口 1 小时），没有就走主动发送
            QString msgid = replyIds.value(ts_m_groupStatus[i]).value(0);

            if (msgid.isEmpty()) {
                // 主动发送才受 50 条/分钟限制；满了就等到下一个整分钟
                qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
                if (nowMs - minuteStart >= 60000) { sentThisMinute = 0; minuteStart = nowMs; }
                if (sentThisMinute >= GROUP_MIN_LIMIT) {
                    qint64 waitMs = 60000 - (nowMs - minuteStart);
                    while (waitMs > 0) {
                        if (!ts_m_stopPush) return;
                        QThread::msleep(qMin<qint64>(waitMs, 200));
                        waitMs = 60000 - (QDateTime::currentMSecsSinceEpoch() - minuteStart);
                    }
                    sentThisMinute = 0;
                    minuteStart = QDateTime::currentMSecsSinceEpoch();
                }
            }

            // 异步发送：立刻返回，不再把调用线程钉在 RTT 上。
            //   原来走 send_messages（同步版）→ 每条都要等 30~100ms 的回包，8 个号的线程全堵在网络上，
            //   实际吞吐被「线程数 ÷ RTT」卡死（8/0.05 ≈ 160 条/秒），限速器提到多少都没用。
            //   改成带回调版后，线程只负责投递 + 睡 16ms 的时间片，真正的等待由网络线程管。
            // 成功计数放进回调：ctx.cb 收到的是**真实回包**（api2.cpp 里 ctx.cb(resp, err)），
            //   和同步版返回值同源，所以 contains("ROBOT") 的判定不变。
            // ⚠ text 必须传**局部副本**：send_msgAsync 会原地改写正文（摘 #^/#$ 前缀、改插件指令名），
            //   直接传成员 ts_m_text 会把上一轮的改写结果带进下一轮。
            // 成功/失败都按平台真实回包统计（成功 = 带 id/ROBOT 或安全审核成功；其余算失败并记名单）
            const QString gid = ts_m_groupStatus[i];
            const int gIdx = i;
            QString text = ts_m_text;
            bot->send_msgAsync(0, gid, pname, text, msgid, 0, false, 0, false,
                               [gid, gIdx, appidStr, gen](const QString &resp, QNetworkReply::NetworkError err) {
                                   if (ts_m_pushGen.load(std::memory_order_relaxed) != gen) return;
                                   if (isPushSendSuccess(resp)) {
                                       成功数量g.fetch_add(1, std::memory_order_relaxed);
                                   } else {
                                       失败数量g.fetch_add(1, std::memory_order_relaxed);
                                       PushFailItem it;
                                       it.seq    = gIdx;
                                       it.openid = gid;
                                       it.kind   = isPermanentPushFail(resp) ? QStringLiteral("dead") : QStringLiteral("net");
                                       it.reason = pushErrorSummary(resp, err);
                                       recordPushFail(ts_m_groupFails, appidStr, false, it);
                                   }
                               });
            ts_m_groupStatus[i]=QString();

            // 带上 msgid 就是被动回复，可以走本号 60 条/秒；主动发送才吃 50 条/分钟
            if(!msgid.isEmpty()) paceMsgIdReply(60, QString::number(g_appid));
            else ++sentThisMinute;
        }
    }

private:

};

void plts::on_ksts_clicked(bool checked)
{
    if(ts_m_stopPush)
    {
        QMessageBox::warning(this,"已经在运行","还点启动呢 都快发完了");
        return;
    }
    if(!m_botClients.contains(g_appid))
    {
        QMessageBox::warning(this,"开始失败","指定appid 机器人没登录");
        return;
    }
    if(!m_botClients[g_appid]->isOnline())
    {
        QMessageBox::warning(this,"开始失败","指定appid 机器人没登录");
        return;
    }
    ts_m_text = ui->textEdit->toPlainText();
    if(ts_m_text.isEmpty())
    {
        QMessageBox::warning(this,"开始失败","要推送内容为空");
        return;
    }
    ts_m_stopPush = true;
    加载();

    auto *task = new ___tsnr_f();
    QThreadPool::globalInstance()->start(task);

    auto *task2 = new ___tsnr_g();
    QThreadPool::globalInstance()->start(task2);

    m_saveTimer->setInterval(3000); // 3秒
    m_saveTimer->start();
}




