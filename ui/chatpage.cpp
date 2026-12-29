#include "chatpage.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QFrame>
#include <QFileDialog>
#include <QMessageBox>
#include <QScrollBar>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QFileInfo>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QMenu>
#include <QAction>
#include <QClipboard>
#include <QMimeData>
#include <QApplication>
#include <QToolTip>
#include <QGroupBox>
#include <QGraphicsDropShadowEffect>
#include <QSet>
#include <QPair>
#include "global.h"
#include "themecolors.h"   // 页面自带样式表也要跟着主题走
#include <QCache>
#include <qpainterpath.h>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QFile>
#include <QDir>
#include <QRunnable>
#include <QPointer>
#include <QMetaObject>
#include <QDateTime>
#include <QInputDialog>
#include <QDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QDesktopServices>
#include <QUrl>
#include <QThreadPool>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonParseError>
#include <QDataStream>
#include <QRegularExpression>
#include <QMutex>
#include <memory>
#include <QSignalBlocker>
#include <QScrollArea>
#include <QImageReader>
#include <QBuffer>
#include <algorithm>
#include "groupannouncedialog.h"   // 「查看群公告」独立窗口

// ---------- 会话列表左侧那排模式按钮的图标（纯代码画，不依赖图片资源） ----------
// kind: 0 全量 / 1 群聊 / 2 私聊 / 3 频道 / 4 频道私聊 / 5 最近 / 6 新建聊天
static QPixmap chatModePixmap(int kind, const QColor &color)
{
    QPixmap pm(40, 40);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(2.0, 2.0);                 // 以 20x20 为设计坐标

    QPen pen(color);
    pen.setWidthF(1.6);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    switch (kind) {
    case 0:                            // 全量：四宫格
        p.drawRoundedRect(QRectF(3.0, 3.0, 5.6, 5.6), 1.6, 1.6);
        p.drawRoundedRect(QRectF(11.4, 3.0, 5.6, 5.6), 1.6, 1.6);
        p.drawRoundedRect(QRectF(3.0, 11.4, 5.6, 5.6), 1.6, 1.6);
        p.drawRoundedRect(QRectF(11.4, 11.4, 5.6, 5.6), 1.6, 1.6);
        break;
    case 1:                            // 群聊：三个人
        p.drawEllipse(QPointF(10.0, 9.0), 3.4, 3.4);
        p.drawEllipse(QPointF(4.6, 10.4), 2.1, 2.1);
        p.drawEllipse(QPointF(15.4, 10.4), 2.1, 2.1);
        break;
    case 2:                            // 私聊：一个人
        p.drawEllipse(QPointF(10.0, 7.6), 3.4, 3.4);
        p.drawArc(QRectF(4.0, 12.4, 12.0, 11.0), 0, 180 * 16);
        break;
    case 3: {                          // 频道：喇叭
        QPainterPath horn;
        horn.moveTo(4.2, 7.6);
        horn.lineTo(8.2, 7.6);
        horn.lineTo(13.6, 4.4);
        horn.lineTo(13.6, 15.6);
        horn.lineTo(8.2, 12.4);
        horn.lineTo(4.2, 12.4);
        horn.closeSubpath();
        p.drawPath(horn);
        break;
    }
    case 4: {                          // 频道私聊：小喇叭 + 人
        QPainterPath horn;
        horn.moveTo(3.4, 6.4);
        horn.lineTo(6.6, 6.4);
        horn.lineTo(11.0, 3.8);
        horn.lineTo(11.0, 12.6);
        horn.lineTo(6.6, 10.0);
        horn.lineTo(3.4, 10.0);
        horn.closeSubpath();
        p.drawPath(horn);
        p.drawEllipse(QPointF(14.6, 12.6), 2.0, 2.0);
        break;
    }
    case 6: {                          // 新建聊天：圈 + 加号
        p.drawEllipse(QPointF(10.0, 10.0), 6.6, 6.6);
        p.drawLine(QPointF(6.8, 10.0), QPointF(13.2, 10.0));
        p.drawLine(QPointF(10.0, 6.8), QPointF(10.0, 13.2));
        break;
    }
    default:                           // 最近：时钟
        p.drawEllipse(QPointF(10.0, 10.0), 6.6, 6.6);
        p.drawLine(QPointF(10.0, 10.0), QPointF(10.0, 6.4));
        p.drawLine(QPointF(10.0, 10.0), QPointF(13.2, 12.0));
        break;
    }

    p.end();
    return pm;
}

static QIcon chatModeIcon(int kind, const QColor &color)
{
    return QIcon(chatModePixmap(kind, color));
}

static QCache<QString, QPixmap> avatarCache;
static QCache<QString, QStringList> s_wrapCache; //行数缓存
static const int WRAP_CACHE_SIZE = 500;

// 图片缓存改成按「解码后的字节数」计费（QCache 的 cost 是 int，这里用 KB 当单位）。
// 现在图会先缩到 128px 再进缓存（单张约 64KB），600 张也就 39MB —— 它不是内存大头；
// 但按字节算更稳：以后若放宽缩放尺寸、或有人贴超大图，也不会像按张数那样突然顶到几百 MB。
static const int IMAGE_CACHE_MAX_KB = 128 * 1024;
static inline int pixCostKB(const QPixmap &pix)
{
    if (pix.isNull()) return 1;
    return qMax(1, pix.width() * pix.height() * 4 / 1024);
}
int 聊天发送模式=0;


// ---------- 正文里的艾特标签：<@openid> → @昵称 ----------
// QQ 群消息里的艾特写成 `<@32位hex openid>`（个别还有 `<@!openid>` 写法）。
// 显示时换成 `@昵称` 更好读；昵称按下面顺序找：
//   ① 上下文：同一条消息/同一会话里该 openid 发过言，Message.name 里就带昵称（"昵称(序号)"）；
//   ② BotDB：openid→昵称的持久缓存（名字同样是收消息时回填的），只读查一次；
//   ③ 都查不到 → 保持 `<@openid>` 原文显示，绝不瞎猜。
// ⚠ 只在 GUI 线程动这些表（模型填充 / prepareMessageData 都是 UI 线程）。
// ⚠ key 带 appid：同一个用户在不同机器人下 openid 不同，不能混用。
static QHash<QString, QString> s_atNickCache;    // "appid|openid(小写)" → 昵称
static QSet<QString>           s_atNickMissed;   // 查过但没昵称的 key（挡住重复查库）
static int                     s_atNickRev = 0;  // 昵称表有新增/变更就 +1 → 排版缓存 key 跟着失效

static inline QString atNickKey(int appid, const QString &openid)
{
    return QString::number(appid) + QLatin1Char('|') + openid.toLower();
}

// 聊天室的发送人显示名是 "昵称(序号)"（core/qqbotclient.cpp: mes.name 就是这么拼的）。
// 艾特只要昵称本身：剥掉末尾的 "(数字)"；剥完为空（入群事件昵称本来就空，只剩 "(1759)"）＝没昵称。
static QString nickFromDisplayName(const QString &displayName)
{
    QString n = displayName.trimmed();
    if (n.isEmpty()) return QString();
    const int lp = n.lastIndexOf(QLatin1Char('('));
    if (lp >= 0 && n.endsWith(QLatin1Char(')'))) {
        const QString mid = n.mid(lp + 1, n.size() - lp - 2);
        bool allDigits = !mid.isEmpty();
        for (const QChar &c : mid) {
            if (!c.isDigit()) { allDigits = false; break; }
        }
        if (allDigits) n = n.left(lp).trimmed();   // "(1759)" → 空串 = 没昵称
    }
    return n;
}

static void rememberAtNick(int appid, const QString &openid, const QString &nick)
{
    if (openid.size() != 32 || nick.isEmpty()) return;
    const QString key = atNickKey(appid, openid);
    s_atNickMissed.remove(key);
    if (s_atNickCache.value(key) != nick) {
        s_atNickCache.insert(key, nick);
        ++s_atNickRev;
    }
}

// 把上下文里见过的「openid → 发送人显示名」记下来（正文里出现的 <@openid> 也带去库里补查一次）
static void noteMessageNicks(const Message &msg, int appid)
{
    if (msg.user.size() == 32) {
        const QString nick = nickFromDisplayName(msg.name);
        // "未命名" 是 sanitizeText 对空 name 的兜底，不是真昵称
        if (!nick.isEmpty() && nick != QStringLiteral("未命名"))
            rememberAtNick(appid, msg.user, nick);
    }

    const QString &text = msg.isSelf ? msg.direction : msg.msg;
    if (text.isEmpty() || !text.contains(QLatin1String("<@"))) return;
    static const QRegularExpression reAt(QStringLiteral("<@!?([0-9A-Fa-f]{32})>"));
    auto it = reAt.globalMatch(text);
    BotDB *db = nullptr;
    while (it.hasNext()) {
        const QString openid = it.next().captured(1);
        const QString key = atNickKey(appid, openid);
        if (s_atNickCache.contains(key) || s_atNickMissed.contains(key)) continue;
        if (!db) db = g_botdb.value(appid, nullptr);
        if (!db) return;
        // name 传空串 = 纯读：只从缓存/库里回填昵称，不改库、不发请求
        QString nick, review;
        db->getOrUpdateUser(openid, nick, review);
        if (nick.isEmpty()) nick = review;
        if (nick.isEmpty()) { s_atNickMissed.insert(key); continue; }
        s_atNickCache.insert(key, nick);
        ++s_atNickRev;
    }
}

// 显示用：把 <@openid> 换成 @昵称；查不到昵称的原样留着
static QString simplifyAtTags(const QString &content, int appid)
{
    if (content.isEmpty() || !content.contains(QLatin1String("<@"))) return content;
    static const QRegularExpression reAt(QStringLiteral("<@!?([0-9A-Fa-f]{32})>"));
    auto it = reAt.globalMatch(content);
    QString out;
    int last = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString nick = s_atNickCache.value(atNickKey(appid, m.captured(1)));
        if (nick.isEmpty()) continue;          // 查不到 → 保留原文
        out += content.mid(last, m.capturedStart() - last);
        out += QLatin1Char('@');
        out += nick;
        last = m.capturedEnd();
    }
    if (last == 0) return content;
    out += content.mid(last);
    return out;
}

static QNetworkAccessManager *getNetworkManager() {
    static QNetworkAccessManager *nam = new QNetworkAccessManager();
    return nam;
}

#include <QTemporaryFile>
#include <QDir>

#include <QTimer>

// 记录正在下载的媒体 URL 和对应的临时文件路径
static QMap<QString, QString> mediaDownloadingMap; // url -> tempFilePath
static QSet<QString> mediaDownloadingSet; // 避免重复下载

struct MdImageSpan {
    int start;   // 片段起点（含前面的 '!'）
    int end;     // 片段终点（含 ')'）
    QString url;
};

// 找「紧跟着 [ 的同一个 ]」：必须紧贴 '('，中间不能夹换行或未转义的 '['。
// ⚠ 旧写法用 s.indexOf("](", lb + 1) 随便往后找 —— 当正文先有一个普通方括号
//   （如 QQ 昵称 / 坏掉的艾特链接 `[@龍\.]`，它的 ']' 后面没有 '('），
//   lb 会跨行配对到后面 `![头像 #70px #70px](https://…)` 的 `](`：
//   alt 里混进了 `#70px` → sized=true → 把两段合成一张图，还会和真正的图片 span 重叠；
//   随后逆序 remove 时前一段删掉后后一段索引失效，直接删穿后面的文字和图片语法。
static int findBracketLinkClose(const QString &s, int lb, int &outRb, int &outRp)
{
    const int rb = s.indexOf(QLatin1Char(']'), lb + 1);
    if (rb < 0 || rb + 1 >= s.size() || s.at(rb + 1) != QLatin1Char('(')) return -1;
    // alt 里再出现 '['（含 '![...'）说明 lb 这个 '[' 根本不是这组语法的起点
    if (s.mid(lb + 1, rb - lb - 1).contains(QLatin1Char('['))) return -1;
    const int rp = s.indexOf(QLatin1Char(')'), rb + 2);
    if (rp < 0) return -1;
    outRb = rb;
    outRp = rp;
    return 0;
}

static QList<MdImageSpan> findMarkdownImages(const QString &s)
{
    QList<MdImageSpan> out;
    int from = 0;
    while (from < s.size()) {
        const int lb = s.indexOf(QLatin1Char('['), from);
        if (lb < 0) break;
        // 转义的 \[ 不当语法起点
        if (lb > 0 && s.at(lb - 1) == QLatin1Char('\\')) { from = lb + 1; continue; }

        int rb = -1, rp = -1;
        if (findBracketLinkClose(s, lb, rb, rp) != 0) { from = lb + 1; continue; }

        const QString alt  = s.mid(lb + 1, rb - lb - 1);
        const QString link = s.mid(rb + 2, rp - rb - 2).trimmed();
        const bool bang  = (lb > 0 && s.at(lb - 1) == QLatin1Char('!'));
        const bool sized = alt.contains(QLatin1Char('#')) && alt.contains(QLatin1String("px"));
        const bool named = alt.startsWith(QLatin1String("Img"));
        const bool http  = link.startsWith(QLatin1String("http://"))
                        || link.startsWith(QLatin1String("https://"));
        const bool noNewline = !link.contains(QLatin1Char('\n')) && !link.contains(QLatin1Char('\r'));

        if (http && noNewline && (bang || sized || named)) {
            MdImageSpan sp;
            sp.start = bang ? lb - 1 : lb;
            sp.end   = rp;
            sp.url   = link;
            out.append(sp);
            from = rp + 1;   // 已整段消费，跳过内部，保证 span 互不重叠
        } else {
            from = lb + 1;
        }
    }
    return out;
}

// 不能显示的 Markdown 图片（非 http(s) 地址，如 QQ 的 qqbot-media://image/v1/…）：
// 聊天室拉不到这种链接 → 整段 ![alt](url) 替换成 [图片]（只影响显示层，原始消息不变）
static QString replaceUnsupportedMdImages(const QString &content)
{
    if (!content.contains(QLatin1String("!["))) return content;
    static const QRegularExpression re(QStringLiteral("!\\[([^\\]]*)\\]\\(([^)]*)\\)"));
    QString out;
    int last = 0;
    auto it = re.globalMatch(content);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += content.mid(last, m.capturedStart() - last);
        out += QStringLiteral("[图片]");
        last = m.capturedEnd();
    }
    if (last == 0) return content;
    out += content.mid(last);
    return out;
}

// `[官网](mqqapi://aio/inlinecmd?command=%E5%AE%98%E7%BD%91&enter=false&reply=true)` → `[官网](官网)`
// 这类 mqqapi:// / qagent:// 是 QQ 的内联指令按钮，URL 又长又乱（还带百分号编码），
// 一条消息里几十个直接刷屏 —— 把 URL 换成按钮文字本身即可，形状还是 [文字](文字)。
static QString simplifyCommandLinks(const QString &content)
{
    QString out = content;
    int from = 0;
    while (from < out.size()) {
        const int lb = out.indexOf(QLatin1Char('['), from);
        if (lb < 0) break;
        if (lb > 0 && out.at(lb - 1) == QLatin1Char('\\')) { from = lb + 1; continue; }
        int rb = -1, rp = -1;
        if (findBracketLinkClose(out, lb, rb, rp) != 0) { from = lb + 1; continue; }

        const QString text = out.mid(lb + 1, rb - lb - 1);
        const QString link = out.mid(rb + 2, rp - rb - 2).trimmed();
        const bool cmd = link.startsWith(QLatin1String("mqqapi://"), Qt::CaseInsensitive)
                      || link.startsWith(QLatin1String("qagent://"), Qt::CaseInsensitive);

        if (cmd && !text.isEmpty()) {
            out.replace(lb, rp - lb + 1, QString("[%1](%1)").arg(text));
            from = lb + text.size() * 2 + 4;   // 跳过刚换好的 [文字](文字)
        } else {
            from = lb + 1;
        }
    }
    return out;
}

// 去掉图片标签本体：[image,…] [img,…]
// 标签内容长这样（直接显示就是一坨 URL 文本）：
//   [image,height=980,width=862,name=x.jpg,type=image/jpeg,text=,size=83207,url=https://…&spec=0]
// 图片本身另有渲染/双击逻辑，正文里不该再留标签。
// 注意：视频/语音/文件标签按要求不动，原样留在正文里。
static QString stripImageTags(const QString &content)
{
    QString out = content;

    // ① 完整标签里最靠谱的形态：…url=https://…]（以 url 结尾）。
    //    放在最前面是因为标签里 name / text 万一带了 ']'，「遇到 ] 就停」的切法会在那里断掉，
    //    剩下的 `size=490700,url=…]` 就整段漏进正文（截图里那一坨 URL 就是它）。
    static const QRegularExpression reUrlTag(
        QStringLiteral("\\[(?:image|img),.*?url=(?:https?|ftp)://[^\\s\\]]*\\]"),
        QRegularExpression::DotMatchesEverythingOption);
    out.remove(reUrlTag);

    // ② 其它形态：本地文件 [image,path=…,] 等
    static const QRegularExpression reTag(
        QStringLiteral("\\[(?:image|img),[^\\[\\]]*\\]"),
        QRegularExpression::DotMatchesEverythingOption);
    out.remove(reTag);

    // ③ 残缺片段：前缀被上游吃掉，只剩属性串「size=123,url=https://…]」——也清掉。
    //    结尾那个 ']' 是必需的（不然用户手打的 url=https://… 会被误删）；
    //    前面只认行首 / 空白 / '['，故意不认 ','，否则会把 [audio,name=…] 这种
    //    视频/语音/文件标签从中间劈开，留下半截 "[audio,"
    static const QRegularExpression reOrphan(
        QStringLiteral("(?:^|(?<=[\\s\\[]))(?:[A-Za-z_]+=[^,\\]\\n]*,)*url=(?:https?|ftp)://[^\\s\\]]*\\]"),
        QRegularExpression::DotMatchesEverythingOption | QRegularExpression::MultilineOption);
    out.remove(reOrphan);

    // ④ 连 ']' 都没了的半截标签（日志被截断时会出现）：从标签头删到行尾
    static const QRegularExpression reHalf(
        QStringLiteral("\\[(?:image|img),[^\\n]*$"),
        QRegularExpression::MultilineOption);
    out.remove(reHalf);

    // 纯图消息删完就是空串；顺手把删标签留下的首尾空行/空格剪掉，
    // 免得 prepareMessageData 里 split('\n') 多出一行空白
    while (out.startsWith(QLatin1Char('\n')) ||
           out.startsWith(QLatin1Char('\r')) ||
           out.startsWith(QLatin1Char(' ')) ||
           out.startsWith(QLatin1Char('\t')))
        out.remove(0, 1);
    while (!out.isEmpty()) {
        const QChar c = out.at(out.size() - 1);
        if (c == QLatin1Char('\n') || c == QLatin1Char('\r')
                || c == QLatin1Char(' ') || c == QLatin1Char('\t'))
            out.chop(1);
        else
            break;
    }
    return out;
}

// QQ 表情标签：`<faceType=3,faceId="498",ext="eyJ0ZXh0Ijoi…">`
// ext 是 base64 的 JSON（`{"text":"…"}`），text 才是这个表情的说明，整串直接显示没法看
// → 换成 `<表情:说明>`；解不出来就退化成 `<表情>`。
static QString simplifyFaceTags(const QString &content)
{
    static const QString kOpen = QStringLiteral("<faceType=");
    QString out = content;
    int from = 0;
    while (from < out.size()) {
        const int lt = out.indexOf(kOpen, from);
        if (lt < 0) break;
        const int gt = out.indexOf(QLatin1Char('>'), lt);
        if (gt < 0) break;

        QString desc;
        const int ext = out.indexOf(QLatin1String("ext=\""), lt);
        if (ext > 0 && ext < gt) {
            const int es = ext + 5;
            const int ee = out.indexOf(QLatin1Char('"'), es);
            if (ee > es && ee < gt) {
                const QString json =
                    QString::fromUtf8(QByteArray::fromBase64(out.mid(es, ee - es).toLatin1()));
                const int tp = json.indexOf(QLatin1String("\"text\":\""));
                if (tp >= 0) {
                    const int ts = tp + 8;
                    const int te = json.indexOf(QLatin1Char('"'), ts);
                    if (te > ts) desc = json.mid(ts, te - ts);
                }
            }
        }

        const QString repl = desc.isEmpty() ? QStringLiteral("<表情>")
                                            : QStringLiteral("<表情:%1>").arg(desc);
        out.replace(lt, gt - lt + 1, repl);
        from = lt + repl.size();
    }
    return out;
}

static bool extractImageInfo(const QString &content, bool &isLocalPath, QString &source) {
    // 先认 Markdown 图片语法（![alt](url) / [Img #Wpx #Hpx](url)）——
    // 第三方机器人发的 QQ 官方 markdown 图走的就是这条
    {
        const QList<MdImageSpan> imgs = findMarkdownImages(content);
        if (!imgs.isEmpty() && !imgs.first().url.isEmpty()) {
            isLocalPath = false;
            source = imgs.first().url;
            return true;
        }
    }
    if(!content.contains("[image,")) return false;
    QString tag = extractBetween(content, "path=", ",");
    QString tag2 = extractBetween(content, "path=", "]");
    if(tag.size()>tag2.size() && tag2.size()>10)
        tag=tag2;
    if (!tag.isEmpty()) {
        isLocalPath = true;
        source = tag;
        return true;
    }


    tag = extractBetween(content, "url=", ",");
    tag2 = extractBetween(content, "url=", "]");
    if(tag.isEmpty() && !tag2.isEmpty())
        tag=tag2;
    if (tag.isEmpty()) return false;

    isLocalPath = false;
    source = tag;
    return true;

}

// url → 图片文件名（标签里的 name= 字段）。
// QQ 图床的 name 默认是大写，实际就是图片内容的 MD5（同一个文件换 fileid 名字不变）；
// 所以缓存身份优先用 name（统一转小写比较），只有没有 name 时才回退到 fileid。
static QMutex s_imgNameLock;
static QHash<QString, QString> s_imgNameByUrl;

static void recordImageName(const QString &url, const QString &name)
{
    if (url.isEmpty() || name.isEmpty()) return;
    QMutexLocker locker(&s_imgNameLock);
    s_imgNameByUrl.insert(url, name.trimmed());
}

static QString imageNameForUrl(const QString &url)
{
    QMutexLocker locker(&s_imgNameLock);
    return s_imgNameByUrl.value(url);
}

// 一条消息可能带多张图：QQ 把多图拆成多个 attachments，每个都写成
//   [image,height=…,width=…,name=…,type=…,text=…,size=…,url=…]
// 所以这里要「全部」取出来，而不是像 extractImageInfo 那样只认第一张。
// 返回 (是否本地文件, 来源)。
static QList<QPair<bool, QString>> extractImageInfos(const QString &content)
{
    QList<QPair<bool, QString>> out;
    if (content.isEmpty()) return out;

    // 标签里的某个字段值：从 key 之后取到下一个 ','（没有就取到结尾）
    auto fieldOf = [](const QString &body, const char *key) -> QString {
        const int p = body.indexOf(QLatin1String(key));
        if (p < 0) return QString();
        const int s = p + int(qstrlen(key));
        int e = body.indexOf(QLatin1Char(','), s);
        if (e < 0) e = body.size();
        return body.mid(s, e - s).trimmed();
    };

    static const QRegularExpression reTag(
        QStringLiteral("\\[(?:image|img),(.*?)\\]"),
        QRegularExpression::DotMatchesEverythingOption);
    auto it = reTag.globalMatch(content);
    while (it.hasNext()) {
        const QString body = it.next().captured(1);
        QString v = fieldOf(body, "path=");     // 本机文件优先
        const bool local = !v.isEmpty();
        if (v.isEmpty()) v = fieldOf(body, "url=");
        if (!v.isEmpty()) {
            recordImageName(v, fieldOf(body, "name="));
            out.append(qMakePair(local, v));
        }
    }

    // Markdown 图片（![alt](url) / [Img #Wpx #Hpx](url)）可能有多张
    const QList<MdImageSpan> mds = findMarkdownImages(content);
    for (const MdImageSpan &sp : mds) {
        if (!sp.url.isEmpty()) out.append(qMakePair(false, sp.url));
    }
    return out;
}

// 异步下载媒体文件，下载完成后调用打开函数
static void downloadMediaAndOpen(const QString &url, QObject *receiver, const QString &slotName) {
    if (url.isEmpty()) return;
    if (mediaDownloadingSet.contains(url)) return;

    // 生成临时文件名（保留原始扩展名）
    QUrl u(url);
    QString fileName = u.fileName();
    QString suffix = QFileInfo(fileName).suffix();
    if (suffix.isEmpty()) suffix = "mp4"; // 默认

    QTemporaryFile tempFile(QDir::tempPath() + "/XXXXXX." + suffix);
    tempFile.setAutoRemove(false); // 手动管理删除
    if (!tempFile.open()) {
        qDebug() << "Failed to create temp file";
        return;
    }
    QString tempFilePath = tempFile.fileName();
    tempFile.close();

    mediaDownloadingSet.insert(url);
    mediaDownloadingMap[url] = tempFilePath;

    QNetworkReply *reply = getNetworkManager()->get(QNetworkRequest(QUrl(url)));
    QObject::connect(reply, &QNetworkReply::finished, [reply, url, tempFilePath, receiver, slotName]() {
        if (reply->error() == QNetworkReply::NoError) {
            QByteArray data = reply->readAll();
            QFile file(tempFilePath);
            if (file.open(QIODevice::WriteOnly)) {
                file.write(data);
                file.close();
                qDebug() << "Media saved to:" << tempFilePath;

                // 通知调用者打开文件
                QMetaObject::invokeMethod(receiver, slotName.toUtf8().constData(),
                                          Qt::QueuedConnection,
                                          Q_ARG(QString, tempFilePath));
            }
        } else {
            qDebug() << "Download failed:" << url << reply->errorString();
        }
        mediaDownloadingSet.remove(url);
        mediaDownloadingMap.remove(url);
        reply->deleteLater();
    });
}
static bool extractMediaInfo(const QString &content, QString &url, int &mediaType) {
    // 视频
    QString tag;
    tag = extractBetween(content, "url=", ",");
    if(tag.isEmpty())
        tag = extractBetween(content, "url=", "]");
    if(tag.isEmpty())
        tag = extractBetween(content, "path=", ",");
    if(tag.isEmpty())
        tag = extractBetween(content, "path=", "]");
    // 视频 / 音频：必须有 url= / path=，没有就跳过（下面还会接着试图片）
    if(!tag.isEmpty()){
        if(content.contains("[video,")){
            url = tag;
            mediaType = 1;
            return true;
        }
        if(content.contains("[audio,")){
            url = tag;
            mediaType = 2;
            return true;
        }
    }

    // 图片：含 Markdown 语法（![alt](url) / [Img #Wpx #Hpx](url)）——
    // 它没有 url= / path=，所以不能跟上面共用那个「tag 为空就 return」的提前返回
    bool isLocal;
    if (extractImageInfo(content, isLocal, url)) {
        mediaType = 3;
        return true;
    }
    return false;
}

// 记录正在下载的 URL，避免重复
static QSet<QString> &downloadingSet() {
    static QSet<QString> set;
    return set;
}

// ---------- QQ 图床链接的 rkey（签名，实测约 30~60 分钟过期）----------
// `https://multimedia.nt.qq.com.cn/download?appid=…&fileid=…&rkey=…&spec=0`
// 里的 rkey 是签名，过期后原链接 400 → 聊天室永远停在「图片加载中…」。
// rkey 全机器人通用：哪条消息里的 rkey 新，就拿它给所有指向图床的旧链接换上。
// ⚠ 有效期：用户 2026-12-27 实测至少 30 分钟、通常 1 小时左右才过期；
//   这里按 1 小时作为保守上限 —— 超过 1 小时的缓存签名当已失效，不再拿去替换链接，
//   免得拿过期签名把本来还能用的原链接盖死。
// ⚠ 只认「消息时间最新」的那条：某个不活跃会话的最新消息可能是几天前的（rkey 早废了），
//   不能拿到就用，否则会把新 rkey 反向盖成过期的。
static QString   s_qqRkey;          // 当前缓存的最新 rkey
static QDateTime s_qqRkeyStamp;     // 它来自的那条消息的时间（越新越可靠）
static QMutex    s_qqRkeyLock;      // addContact 可能在收消息线程调用，读写都加锁
static const qint64 kQqRkeyMaxAgeSec = 60 * 60;   // 保守上限：1 小时后不再使用缓存的签名

static bool isQqMultimediaUrl(const QString &url)
{
    return url.contains(QLatin1String("//multimedia.nt.qq.com.cn/"), Qt::CaseInsensitive);
}

// 一条消息正文里所有 QQ 图床链接的 rkey（正文里可能有多张图）
static QStringList rkeysInContent(const QString &content)
{
    QStringList out;
    if (content.isEmpty() || !content.contains(QLatin1String("rkey="))
        || !content.contains(QLatin1String("multimedia.nt.qq.com.cn")))
        return out;
    static const QRegularExpression re(
        QStringLiteral("multimedia\\.nt\\.qq\\.com\\.cn/[^\\s\\[\\]\"']*?[?&]rkey=([^&\\s\\[\\]\"'\\),]+)"),
        QRegularExpression::CaseInsensitiveOption);
    auto it = re.globalMatch(content);
    while (it.hasNext()) out.append(it.next().captured(1));
    return out;
}

static void rememberQqRkey(const QString &rkey, const QDateTime &msgTime)
{
    if (rkey.isEmpty()) return;
    QMutexLocker locker(&s_qqRkeyLock);
    const bool newer = !msgTime.isValid() || !s_qqRkeyStamp.isValid() || msgTime >= s_qqRkeyStamp;
    if (s_qqRkey == rkey) {
        if (newer) s_qqRkeyStamp = msgTime;
        return;
    }
    if (s_qqRkey.isEmpty() || newer) {
        s_qqRkey = rkey;
        s_qqRkeyStamp = msgTime;
    }
}

// 扫一条消息缓存 rkey。时间取消息自己的时间戳；时间不明的（老格式/机器人自己发的）不参与比较
static void rememberQqRkeyFromMessage(const Message &msg)
{
    if (msg.msg.isEmpty() || !msg.msg.contains(QLatin1String("rkey="))) return;
    const QStringList keys = rkeysInContent(msg.msg);
    if (keys.isEmpty()) return;
    const QDateTime t = QDateTime::fromString(msg.timestamp, QStringLiteral("yyyy-MM-dd hh:mm:ss"));
    if (!t.isValid()) return;
    for (const QString &k : keys) rememberQqRkey(k, t);
}

// 取当前可用的缓存 rkey：没有或超过 1 小时（保守上限）都返回空
static QString currentQqRkey()
{
    QMutexLocker locker(&s_qqRkeyLock);
    if (s_qqRkey.isEmpty() || !s_qqRkeyStamp.isValid()) return QString();
    if (s_qqRkeyStamp.secsTo(QDateTime::currentDateTime()) > kQqRkeyMaxAgeSec)
        return QString();
    return s_qqRkey;
}

// 给 QQ 图床链接换上缓存里的新 rkey（其余参数原样不动）；没缓存或链接自带没 rkey 就原样返回
static QString freshQqMediaUrl(const QString &url)
{
    if (!isQqMultimediaUrl(url) || !url.contains(QLatin1String("rkey=")))
        return url;
    const QString rkey = currentQqRkey();
    if (rkey.isEmpty()) return url;
    static const QRegularExpression re(QStringLiteral("([?&]rkey=)([^&#]*)"));
    const QRegularExpressionMatch m = re.match(url);
    if (!m.hasMatch()) return url;
    QString out = url;
    out.replace(m.capturedStart(2), m.capturedLength(2), rkey);
    return out;
}

// 图片缓存的稳定身份：QQ 图床链接优先用 name（同一张图换个 fileid/rkey 名字不变 →
// 不会重复下载）；没 name 再退回 fileid；其它链接（本地路径 / 普通 URL）仍用原串。
static QString imageStableKey(const QString &url)
{
    if (!isQqMultimediaUrl(url)) return url;
    const QString name = imageNameForUrl(url);
    if (!name.isEmpty())
        return QStringLiteral("qqname:") + name.toLower();
    static const QRegularExpression re(QStringLiteral("[?&]fileid=([^&#]*)"));
    const QRegularExpressionMatch m = re.match(url);
    if (m.hasMatch() && !m.captured(1).isEmpty())
        return QStringLiteral("qqfileid:") + m.captured(1);
    return url;
}

// 头像缓存文件：磁盘上存的是「正方形原图」，不预裁 —— 圆形 / 圆角 / 大小全部交给绘制处。
// 后缀 _sq（square）用来和旧缓存区分：老版本存的是裁好的圆形 PNG（avatars/<id>.png），
// 只改裁剪方式不换文件名的话，旧图永远不会刷新。想清理可以直接删 avatars 下不带 _sq 的 png。
static QString avatarCachePath(const QString &id)
{
    return QString("./avatars/%1_sq.png").arg(id);
}

// 异步下载头像（如果本地不存在）
static void downloadAvatarIfNeeded(int appid, const QString &openid) {
    if (openid.isEmpty()) return;
    const QString avatarPath = avatarCachePath(openid);

    // 本地已经存了正方形原图，直接用
    if (QFile::exists(avatarPath)) return;

    QString url = QString("https://thirdqq.qlogo.cn/qqapp/%1/%2/100")
                      .arg(appid)
                      .arg(openid);
    if (downloadingSet().contains(url)) return; // 已经在下载中

    downloadingSet().insert(url);
    QNetworkReply *reply = getNetworkManager()->get(QNetworkRequest(QUrl(url)));
    QObject::connect(reply, &QNetworkReply::finished, [reply, avatarPath, url]() {
        if (reply->error() == QNetworkReply::NoError) {
            QByteArray data = reply->readAll();
            QPixmap original;
            if (original.loadFromData(data)) {
                // 存 64×64 正方形（列表画 34px、气泡画 40px，留点余量给高 DPI）
                const int kSrc = 64;
                QPixmap scaled = original.scaled(kSrc, kSrc, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
                const int x = (scaled.width() - kSrc) / 2;
                const int y = (scaled.height() - kSrc) / 2;

                QPixmap square(kSrc, kSrc);
                square.fill(Qt::transparent);
                {
                    QPainter p(&square);
                    p.drawPixmap(0, 0, scaled.copy(x, y, kSrc, kSrc));
                }

                QFile file(avatarPath);
                if (file.open(QIODevice::WriteOnly)) {
                    square.save(&file, "PNG");
                    file.close();
                    qDebug() << "Avatar saved (square 64):" << avatarPath;
                }
            }
        }
        downloadingSet().remove(url);
        reply->deleteLater();
    });
}


// ---------- 构造：把缓存容量抬上去 ----------
// QCache 默认 maxCost = 100。聊天记录几百条时，排版缓存会被反复挤爆，
// 滚动时每帧都要重算换行 —— 这是「滚动卡」的元凶之一。
BubbleDelegate::BubbleDelegate(QObject *parent)
    : QStyledItemDelegate(parent)
{
    m_cache.setMaxCost(4000);       // 单条消息的排版结果
    // ⚠ 图片缓存改成按字节计费（单位 KB），不再按「张数」：图会先缩到 128px，
    //   单张约 64KB，600 张≈39MB，本来就不是大头；但按字节算以后放宽缩放尺寸也不会突然爆。
    m_imageCache.setMaxCost(IMAGE_CACHE_MAX_KB);
    m_avatarCache.setMaxCost(600);  // 头像（32x32 缩略图，按张数算没压力）
}

// 只查内存/磁盘，绝不发请求 —— 专供 prepareMessageData 使用
QString BubbleDelegate::resolveImageFile(const QString &url) const
{
    if (url.isEmpty()) return QString();
    const QString key = imageStableKey(url);
    QString md5 = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex();
    QString filePath = QString("tmp/聊天图片/%1.png").arg(md5);
    return QFileInfo::exists(filePath) ? filePath : QString();
}

// 取像素：内存缓存优先（key 统一用稳定 identity），其次磁盘文件
QPixmap BubbleDelegate::imagePixmapFor(const QString &url, const QString &localFile) const
{
    const QString key = imageStableKey(url);
    if (QPixmap *p = m_imageCache[key]) {
        if (!p->isNull()) return *p;
    }
    if (localFile.isEmpty() || !QFile::exists(localFile)) return QPixmap();

    QPixmap pix(localFile);
    if (pix.isNull()) return QPixmap();
    if (pix.width() > 128 || pix.height() > 128)
        pix = pix.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_imageCache.insert(key, new QPixmap(pix), pixCostKB(pix));
    return pix;
}

// 真正的下载，只由 prefetchImages 调用
void BubbleDelegate::startImageDownload(const QString &url)
{
    if (url.isEmpty()) return;
    const QString key = imageStableKey(url);   // QQ 图床按 fileid 认图，换 rkey 不算新图
    if (m_imageCache.contains(key)) return;
    if (downloadingSet().contains(key)) return;

    QString md5 = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex();
    QString filePath = QString("tmp/聊天图片/%1.png").arg(md5);
    if (QFileInfo::exists(filePath)) return;   // 已落盘，交给 imagePixmapFor 去读

    QDir dir(QFileInfo(filePath).absolutePath());
    if (!dir.exists()) dir.mkpath(".");

    downloadingSet().insert(key);
    // 下载的是「换上新 rkey」的链接（缓存/落盘仍按 fileid）
    const QString fetchUrl = freshQqMediaUrl(url);
    // 腾讯的图床（multimedia.nt.qq.com.cn / qqbot.ugcimg.cn）对裸请求会拒，
    // 表现就是永远停在「图片加载中…」——带个浏览器 UA 更稳
    QNetworkRequest imgReq((QUrl(fetchUrl)));
    imgReq.setHeader(QNetworkRequest::UserAgentHeader,
                     QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36"));
    QNetworkReply *reply = getNetworkManager()->get(imgReq);
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, key, filePath]() {
        if (reply->error() == QNetworkReply::NoError) {
            QByteArray data = reply->readAll();
            QPixmap pix;
            if (pix.loadFromData(data)) {
                // 内存只留 128px 缩略图（列表绘制够用）；磁盘存原图字节，
                // 这样双击查看器能看全尺寸（以前存缩放后的图，查看器只能看到糊图）
                const QByteArray rawData = data;
                QPixmap thumb = pix;
                if (thumb.width() > 128 || thumb.height() > 128)
                    thumb = thumb.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                m_imageCache.insert(key, new QPixmap(thumb), pixCostKB(thumb));
                QFile f(filePath);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    f.write(rawData);
                    f.close();
                }
            }
        }
        downloadingSet().remove(key);
        reply->deleteLater();

        // 图片真实高度到手 → 旧的排版高度作废，通知视图重排
        m_cache.clear();
        emit imageLoaded();
    });
}

// 预取：在模型填充时调用，把该消息里的图片先拉起来（paint 时只读内存）
void BubbleDelegate::prefetchImages(const QString &rawContent)
{
    // 一条消息可能有多张图 —— 全部预取，不能只取第一张
    const QList<QPair<bool, QString>> srcs = extractImageInfos(rawContent);
    bool loadedLocal = false;
    for (const auto &p : srcs) {
        const bool isLocal = p.first;
        const QString src = p.second;
        if (src.isEmpty()) continue;
        const QString key = imageStableKey(src);
        if (m_imageCache.contains(key)) continue;

        if (isLocal) {
            if (!QFile::exists(src)) continue;
            QPixmap pix(src);
            if (pix.isNull()) continue;
            if (pix.width() > 128 || pix.height() > 128)
                pix = pix.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            m_imageCache.insert(key, new QPixmap(pix), pixCostKB(pix));
            loadedLocal = true;
        } else {
            startImageDownload(src);   // 下载完成时自己会清缓存 + emit
        }
    }

    // 只有真的新读到了本地图才重排（绝大多数消息没图，别白刷一次）
    if (loadedLocal) {
        m_cache.clear();
        emit imageLoaded();
    }
}


// ==================== MessageListModel ====================
MessageListModel::MessageListModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

// 聊天文本清洗：去掉会把排版/光标/换行搞乱的隐形控制符、双向控制符和孤立代理项。
// 注意：只修「显示异常」，不把正常的中文、emoji（含 ZWJ 序列）或 % 文本改坏。
// keepNewlines=false 时把换行压成空格（用于单行昵称 / 行内拼接）。
static QString cleanChatDisplayText(const QString &input, bool keepNewlines = true)
{
    QString out;
    out.reserve(input.size());
    for (int i = 0; i < input.size(); ++i) {
        const QChar ch = input.at(i);
        const ushort u = ch.unicode();

        // 成对代理项（emoji、生僻字）整对保留；落单的半个代理项换成 U+FFFD，避免 Qt 布局错乱
        if (ch.isHighSurrogate()) {
            if (i + 1 < input.size() && input.at(i + 1).isLowSurrogate()) {
                out.append(ch);
                out.append(input.at(++i));
            } else {
                out.append(QChar(QChar::ReplacementCharacter));
            }
            continue;
        }
        if (ch.isLowSurrogate()) {
            out.append(QChar(QChar::ReplacementCharacter));
            continue;
        }

        // Unicode noncharacter（U+FFFE/U+FFFF/U+FDD0..FDEF 及各平面末尾 FFFE/FFFF）
        if ((u >= 0xFDD0 && u <= 0xFDEF) || (u & 0xFFFE) == 0xFFFE) {
            out.append(QChar(QChar::ReplacementCharacter));
            continue;
        }

        if (u == '\n') {
            out.append(keepNewlines ? QChar(QLatin1Char('\n')) : QChar(QLatin1Char(' ')));
            continue;
        }
        // Tab 的 QFontMetrics 量测宽度与绘制展开宽度不一致，统一换成普通空格
        if (u == '\t') {
            out.append(QLatin1Char(' '));
            continue;
        }
        // C0 / DEL / C1 控制符（乱码最常见来源，含 NEL U+0085）、U+2028 行分隔、U+2029 段分隔：
        // 换成普通空格 —— 既不产生看不见的换行，也不会把 Markdown 链接 / 图片语法从中间劈开
        if (u < 0x20 || (u >= 0x7F && u <= 0x9F) || u == 0x2028 || u == 0x2029) {
            out.append(QLatin1Char(' '));
            continue;
        }
        // 格式控制符：剥掉双向重排（U+202A~E、U+2066~9 等）、软连字符、零宽空格、BOM 等；
        // 保留 emoji 组合必需的 ZWJ(U+200D) / ZWNJ(U+200C)
        if (ch.category() == QChar::Other_Format) {
            if (u == 0x200C || u == 0x200D) out.append(ch);
            continue;
        }
        // U+FFFC 是富文本图片对象占位符，纯文本里残留会让光标位置与字宽对不上
        if (u == 0xFFFC) continue;

        out.append(ch);
    }
    return out;
}

// 只解码「连续 %XX 序列拼起来恰好是合法 UTF-8」的片段。
// 直接 QUrl::fromPercentEncoding 会把 %C1%FA 这类非 UTF-8 编码（GBK 昵称等）解成一堆 U+FFFD 乱码。
static QString decodePercentUtf8Safe(const QString &text)
{
    if (!text.contains(QLatin1Char('%'))) return text;
    auto hexVal = [](QChar c) -> int {
        if (c >= QLatin1Char('0') && c <= QLatin1Char('9')) return c.unicode() - '0';
        if (c >= QLatin1Char('a') && c <= QLatin1Char('f')) return c.unicode() - 'a' + 10;
        if (c >= QLatin1Char('A') && c <= QLatin1Char('F')) return c.unicode() - 'A' + 10;
        return -1;
    };
    QString out;
    out.reserve(text.size());
    int i = 0;
    while (i < text.size()) {
        if (text.at(i) == QLatin1Char('%') && i + 2 < text.size()
                && hexVal(text.at(i + 1)) >= 0 && hexVal(text.at(i + 2)) >= 0) {
            const int start = i;
            QByteArray bytes;
            while (i + 2 < text.size() && text.at(i) == QLatin1Char('%')) {
                const int hi = hexVal(text.at(i + 1));
                const int lo = hexVal(text.at(i + 2));
                if (hi < 0 || lo < 0) break;
                bytes.append(char((hi << 4) | lo));
                i += 3;
            }
            const QString run = text.mid(start, i - start);
            // 合法 UTF-8 经 fromUtf8→toUtf8 往返后字节不变；非法序列会变成 U+FFFD 导致不相等
            if (!bytes.isEmpty() && QString::fromUtf8(bytes.constData(), bytes.size()).toUtf8() == bytes)
                out += QUrl::fromPercentEncoding(run.toLatin1());
            else
                out += run;   // 不是合法 UTF-8（如 GBK 百分号编码）→ 原样保留 %XX，不制造乱码
        } else {
            out.append(text.at(i++));
        }
    }
    return out;
}

// 放在全局工具类或 MessageListModel 中
static QString sanitizeText(const QString &input, const QString &defaultValue = "?") {
    if (input.isEmpty()) return defaultValue;
    const QString output = cleanChatDisplayText(input, false);
    if (output.trimmed().isEmpty()) {
        return defaultValue;
    }
    return output;
}
void MessageListModel::setMessages(QList<Message> &&msgs)
{
    beginResetModel();
    m_messages = std::move(msgs);
    for (Message &msg : m_messages) {

        msg.name = sanitizeText(msg.name, "未命名");

    }

    endResetModel();

    // 艾特标签的昵称表：先把这批消息里的「发送人」和正文 <@openid> 记下来
    {
        const int appid = chatPage ? chatPage->m_appid : 0;
        s_atNickMissed.clear();   // 新开一次会话：没查到的 openid 允许再问一次库
        for (const Message &msg : std::as_const(m_messages))
            noteMessageNicks(msg, appid);
    }

    for (const Message &msg : std::as_const(m_messages)) {
        if(msg.user.length()!=32) continue;
        if (!msg.isSelf && !msg.user.isEmpty()) {
            downloadAvatarIfNeeded(chatPage->m_appid,msg.user);
        }
    }
}

void MessageListModel::addMessage(const Message &msg)
{
    Message cleaned = msg;
    cleaned.name = sanitizeText(cleaned.name, "未命名");
    noteMessageNicks(cleaned, chatPage ? chatPage->m_appid : 0);
    rememberQqRkeyFromMessage(cleaned);   // 新消息带的 rkey 最新
    // 上限放到 1000：往上翻加载的历史不能被一条新消息立刻顶掉（原来 200）
    if (m_messages.size() >= 1000) {
        beginRemoveRows(QModelIndex(), 0, 0);
        m_messages.removeFirst();
        endRemoveRows();
    }
    beginInsertRows(QModelIndex(), m_messages.size(), m_messages.size());
    m_messages.append(cleaned);
    endInsertRows();
    if (!cleaned.isSelf && !cleaned.user.isEmpty()) {
        if(cleaned.user.length()!=32) return;
        downloadAvatarIfNeeded(chatPage->m_appid,cleaned.user);
    }
}
// 往上翻加载更早的记录：插到最前面（保持原有顺序）
void MessageListModel::prependMessages(const QList<Message> &msgs)
{
    if (msgs.isEmpty()) return;

    QList<Message> cleaned;
    cleaned.reserve(msgs.size());
    const int appid = chatPage ? chatPage->m_appid : 0;
    for (Message m : msgs) {
        m.name = sanitizeText(m.name, "未命名");
        noteMessageNicks(m, appid);
        cleaned.append(m);
    }

    beginInsertRows(QModelIndex(), 0, cleaned.size() - 1);
    m_messages = cleaned + m_messages;
    endInsertRows();
}

// 当前最早一条的 seq（列表为空返回 0）——「往上滚动加载更多」的游标
int MessageListModel::oldestSeq() const
{
    return m_messages.isEmpty() ? 0 : m_messages.first().seq;
}

int MessageListModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_messages.size();
}

QVariant MessageListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_messages.size())
        return QVariant();
    const Message &msg = m_messages[index.row()];
    switch (role) {
    case SenderRole: return msg.user;
    case ContentRole:
        if(msg.isSelf)
        {
            return msg.direction;
        }
        return msg.msg;
    case IsSelfRole: return msg.isSelf;
    case TimestampRole: return msg.timestamp;
    case name : return msg.name.isEmpty() ? msg.user : msg.name;
    case hf : return msg.hf;
    case ch :
        if(msg.isSelf)
        {
            return msg.plugin_ch;
        }
        return msg.ch;
    default: return QVariant();
    }
}
void MessageListModel::set_ch(const QModelIndex &index)
{
    if (!index.isValid() || index.row() >= m_messages.size())
        return ;
    Message &msg = m_messages[index.row()];
    msg.msg = "[已撤回]"+msg.msg;
    msg.ch="";
}
void MessageListModel::set_sh(const QModelIndex &index)
{
    if (!index.isValid() || index.row() >= m_messages.size())
        return ;
    Message &msg = m_messages[index.row()];
    msg.msg = "[已删除]";
    msg.ch="";
}

void MessageListModel::clear()
{
    beginResetModel();
    m_messages.clear();
    endResetModel();
}
QString replaceFileTag();


void BubbleDelegate::drawDefaultAvatar(QPainter* painter, const QRect& rect, const QString& text, bool isSelf) const
{
    QColor color = isSelf ? QColor(255,190,104) : QColor(228,238,214);
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(color);
    painter->drawRoundedRect(rect, 11, 11);       // 圆角方块，与真实头像保持一致
    painter->setPen(Qt::white);
    //painter->setFont(QFont("Microsoft YaHei", 14, QFont::Bold));
    painter->drawText(rect, Qt::AlignCenter, text);
    painter->setRenderHint(QPainter::Antialiasing, false);
}

// 相邻消息之间的垂直间距（px）——sizeHint 用它撑开，paint 不画它
static const int kItemGap = 12;

// ---------- 系统事件识别（纯文本判断，日志里没有单独的事件类型字段） ----------
// 这些是机器人/群管理回调写进日志的「事件」文本（见 core/qqbotclient.cpp）：
//   入群/退群、机器人被踢/被删好友/被邀请/被加好友、权限变更、戳一戳、主动消息被拒/同意 等。
// 事件行在聊天室里画成居中的细胶囊（头像 + 昵称 + 正文 + 时间），不占普通气泡的大块头。
static bool isEventContent(const QString &raw)
{
    const QString s = raw.trimmed();
    if (s.isEmpty()) return false;

    // 申请加群：正文可能带群名/用户/问题答案（超过 80 字），只认开头
    if (s.startsWith(QStringLiteral("【申请加群】"))) return true;
    if (s.size() > 80) return false;   // 正常长消息里偶然出现关键词不算事件

    static const QStringList keys = {
        QStringLiteral("该成员加入本群"),
        QStringLiteral("群成员退群"),
        QStringLiteral("机器人被删除好友"),
        QStringLiteral("机器人被移除出群聊"),
        QStringLiteral("机器人被添加好友"),
        QStringLiteral("机器人被邀请加群"),
        QStringLiteral("机器人被设置为管理"),
        QStringLiteral("机器人被取消管理"),
        QStringLiteral("该用户被设置为管理员"),
        QStringLiteral("该用户被取消管理"),
        QStringLiteral("权限调整"),       // 含「机器人 群管权限调整」「机器人权限调整」
        QStringLiteral("群主动消息被拒绝"),
        QStringLiteral("群主动消息被同意"),
        QStringLiteral("私聊主动消息被拒绝"),
        QStringLiteral("私聊主动消息被同意"),
        QStringLiteral("广告完成通知"),
        QStringLiteral("戳了戳你"),
    };
    for (const QString &k : keys) {
        if (s.contains(k)) return true;
    }
    return false;
}

// 单条消息排版缓存的 key。事件胶囊的宽度跟「昵称 + 时间」也有关，
// 所以事件多带 name/timestamp，普通消息保持原来的 key（不扩大缓存占用）。
static QString bubbleCacheKey(const QString &content, const QString &name,
                              const QString &timestamp, bool isSelf)
{
    // 艾特昵称表变了（s_atNickRev）→ 换 key，旧排版自然作废
    const QString rev = QLatin1Char('|') + QString::number(s_atNickRev);
    if (!isSelf && isEventContent(content))
        return content + QLatin1Char('|') + name + QLatin1Char('|') + timestamp + QStringLiteral("_ev") + rev;
    return content + (isSelf ? QStringLiteral("_self") : QStringLiteral("_other")) + rev;
}

// 按 QFontMetrics 折行 —— 必须量「整段前缀」的宽度，不能逐字符 horizontalAdvance 相加：
// 单个字符的 advance 各自取整（还有 kerning / 字距调整），几十个纯 ASCII 字符累加起来
// 会比整串实际绘制宽度小一大截 → 气泡按算出来的宽度画、文字却按整串画，纯字母数字就会溢出气泡。
// 用二分找「能放下的最长前缀」，与 drawText 的整串测量口径一致。
static QStringList wrapTextByMetrics(const QFontMetrics &fm, const QString &text, int maxWidth)
{
    QStringList out;
    const QStringList paragraphs = text.split(QLatin1Char('\n'));
    for (const QString &para : paragraphs) {
        if (para.isEmpty()) continue;
        QString remaining = para;
        while (!remaining.isEmpty()) {
            if (remaining.size() <= 1 || fm.horizontalAdvance(remaining) <= maxWidth) {
                out.append(remaining);
                break;
            }
            int lo = 1, hi = remaining.size() - 1, best = 1;
            while (lo <= hi) {
                int mid = (lo + hi) / 2;
                if (fm.horizontalAdvance(remaining.left(mid)) <= maxWidth) {
                    best = mid;
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
            // 不能在 UTF-16 代理对（emoji / 补充平面汉字）中间切行，否则两半都会变成乱码方块
            if (best < remaining.size()
                    && remaining.at(best - 1).isHighSurrogate()
                    && remaining.at(best).isLowSurrogate()) {
                --best;
                if (best == 0) best = qMin(2, remaining.size());
            }
            out.append(remaining.left(best));
            remaining = remaining.mid(best);
        }
    }
    return out;
}

// 文件大小显示（1024 进制），与 core/global.cpp 的 formatFileSize 同口径
static QString fileCardSizeText(qint64 bytes)
{
    if (bytes < 1024) return QStringLiteral("%1B").arg(bytes);
    if (bytes < 1024 * 1024) return QStringLiteral("%1KB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024 * 1024 * 1024) return QStringLiteral("%1MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    return QStringLiteral("%1GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

// 卡片高度：普通文件/视频/语音 56；带转文字（text=）的语音多一行，画得高一点
static int fileCardHeight(const BubbleFileCard &card)
{
    return card.text.isEmpty() ? 56 : 76;
}

// QQ 文件类标签 [file/video/audio,name=…,type=…,size=…,url=…]（字段顺序不固定）
// → 提取成卡片数据，并从「显示文本」里删掉标签本体。只在 prepareMessageData 里用：
// 模型里的原始消息不动，所以右键复制 / 双击等仍然拿到原始内容。
static QString stripFileCardTags(const QString &content, QList<BubbleFileCard> &filesOut)
{
    if (!content.contains(QLatin1String("[file,"), Qt::CaseInsensitive)
        && !content.contains(QLatin1String("[video,"), Qt::CaseInsensitive)
        && !content.contains(QLatin1String("[audio,"), Qt::CaseInsensitive))
        return content;
    static const QRegularExpression tagRe(QStringLiteral("\\[(?:file|video|audio),([^\\]]*)\\]"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression nameRe(QStringLiteral("(?:^|,)\\s*name=([^,]*)"));
    static const QRegularExpression sizeRe(QStringLiteral("(?:^|,)\\s*size=(\\d+)"));
    static const QRegularExpression pathRe(QStringLiteral("(?:^|,)\\s*path=([^,]*)"));
    static const QRegularExpression urlRe(QStringLiteral("(?:^|,)\\s*url=([^,]*)"));
    // text= 是语音转文字内容，里面可能带逗号 → 就近匹配到下一个已知字段（name/type/size/url/path/…）或标签末尾
    static const QRegularExpression textRe(QStringLiteral("(?:^|,)\\s*text=([\\s\\S]*?)(?=,(?:name|type|size|url|path|height|width|appid)=|$)"));
    QString out;
    int last = 0;
    auto it = tagRe.globalMatch(content);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        out += content.mid(last, m.capturedStart() - last);
        last = m.capturedEnd();

        const QString body = m.captured(1);
        BubbleFileCard card;
        const auto nm = nameRe.match(body);
        if (nm.hasMatch()) card.name = nm.captured(1).trimmed();
        QString localPath;
        const auto pm = pathRe.match(body);
        if (pm.hasMatch()) localPath = pm.captured(1).trimmed();
        QString url;
        const auto um = urlRe.match(body);
        if (um.hasMatch()) url = um.captured(1).trimmed();

        if (card.name.isEmpty() && !localPath.isEmpty())
            card.name = QFileInfo(localPath).fileName();
        if (card.name.isEmpty() && !url.isEmpty())
            card.name = QUrl(url).fileName();
        if (card.name.isEmpty()) card.name = QStringLiteral("文件");
        card.name.replace(QLatin1String("%5D"), QLatin1String("]"), Qt::CaseInsensitive);

        bool sizeOk = false;
        qint64 sizeBytes = 0;
        const auto sm = sizeRe.match(body);
        if (sm.hasMatch()) sizeBytes = sm.captured(1).toLongLong(&sizeOk);
        if (!sizeOk && !localPath.isEmpty() && QFileInfo::exists(localPath))
            sizeBytes = QFileInfo(localPath).size();
        if (sizeOk || sizeBytes > 0)
            card.sizeText = fileCardSizeText(sizeBytes);

        const auto tm = textRe.match(body);
        if (tm.hasMatch()) card.text = tm.captured(1).trimmed();
        filesOut.append(card);
    }
    if (last == 0) return content;
    out += content.mid(last);
    return out;
}

BubbleDelegate::CachedData BubbleDelegate::prepareMessageData(const QString &rawContent, bool isSelf, const QString &timestamp, const QString &senderName) const
{
    CachedData data;
    QString content = rawContent;

    // 0. 统一换行符 —— 这类消息常拿 \r 当换行（有的还混着 \r\n），
    //    只 split('\n') 的话整条会被挤成一行
    content.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    content.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    content = cleanChatDisplayText(content, true);

    // 1. 提取图片信息（可能有多张）——这里只做解析，绝不下载、不发请求
    const QList<QPair<bool, QString>> imgSrcs = extractImageInfos(content);
    data.images.clear();
    for (const auto &p : imgSrcs) {
        BubbleImage bi;
        bi.isLocal   = p.first;
        bi.source    = p.second;
        bi.localFile = bi.isLocal ? bi.source : resolveImageFile(bi.source);
        data.images.append(bi);
    }
    data.hasImage = !data.images.isEmpty();
    // 2. 去掉图片标签本体（[image,…] / [img,…]），只留纯文本
    //    视频/语音/文件的标签不处理，仍按原样留在正文里
     content = stripImageTags(content);

    // Markdown 图片：图已单独取出来渲染，正文里不该再留 alt / 尺寸 / url
    {
        const QList<MdImageSpan> imgs = findMarkdownImages(content);
        for (int i = imgs.size() - 1; i >= 0; --i)
            content.remove(imgs.at(i).start, imgs.at(i).end - imgs.at(i).start + 1);
    }

    // 剩下的 Markdown 图片就是拉不到的（qqbot-media:// 等）→ 显示成 [图片]
    content = replaceUnsupportedMdImages(content);

    // QQ 文件/视频/语音消息 [file|video|audio,name=…,type=…,size=…,url=…]：
    // 显示成卡片，正文里删掉标签本体（只影响显示层；模型/右键复制/双击仍用原始内容）
    content = stripFileCardTags(content, data.files);

    // 内联指令按钮 [官网](mqqapi://…)：URL 又长又乱，换成按钮文字本身 [官网](官网)
    content = simplifyCommandLinks(content);

    // QQ 表情标签 <faceType=…,ext="base64"> → <表情:说明>
    content = simplifyFaceTags(content);

    // 剩下文本里的百分号编码转回可读文字（%E5%AE%98%E7%BD%91 → 官网）；
    // 非 UTF-8 的 %XX（如 GBK 字节）不强行解，避免变成 U+FFFD 乱码
    content = decodePercentUtf8Safe(content);
    content = cleanChatDisplayText(content, true);

    // <@openid> 艾特标签 → @昵称（上下文/库里查不到昵称就保留 <@openid> 原文）
    content = simplifyAtTags(content, chatPage ? chatPage->m_appid : 0);

    data.displayText = content;

    // 3. 文本换行计算（与原 paint 完全一致）
    if (!m_textFm) {


        m_textFont = QFont();
        m_quoteFont = QFont();
        m_nameFont = QFont();
        m_timeFont = QFont();
        m_textFont.setPointSize(11); // 约等于 14px
        m_quoteFont.setPointSize(10); // 引用行比正文小一号
        m_nameFont.setPointSize(9); // 约等于 14px
        m_timeFont.setPointSize(8); // 约等于 14px

        const_cast<BubbleDelegate*>(this)->m_textFm = new QFontMetrics(m_textFont);
        const_cast<BubbleDelegate*>(this)->m_quoteFm = new QFontMetrics(m_quoteFont);
        const_cast<BubbleDelegate*>(this)->m_nameFm = new QFontMetrics(m_nameFont);
        const_cast<BubbleDelegate*>(this)->m_timeFm = new QFontMetrics(m_timeFont);
    }

    // ===== 系统事件：居中的细胶囊（头像 + 昵称 + 正文 + 时间），不走普通气泡 =====
    const int maxBubbleWidth = 460;
    if (!isSelf && isEventContent(rawContent)) {
        data.isEvent = true;
        const QString evText = content.simplified();   // 事件正文压成单行
        QString evName = senderName.trimmed();
        if (evName.isEmpty()) evName = QStringLiteral("系统");

        const int avatarSize = 22;
        const int padL = 8, padR = 10, padV = 5;
        const int gapAvatar = 6, gapName = 6, gapTime = 8;
        const int lineH = m_nameFm->height();
        const int nameW = m_nameFm->horizontalAdvance(evName);
        const int timeW = m_timeFm->horizontalAdvance(timestamp);
        const int maxTextW = qMax(120, maxBubbleWidth - nameW - timeW - 70);

        // 正文按事件字号换行（事件一般很短，多数一行就结束）
        QStringList evLines;
        if (evText.isEmpty())
            evLines.append(QString());
        else
            evLines = wrapTextByMetrics(*m_nameFm, evText, maxTextW);
        int textW = 0;
        for (const QString &l : std::as_const(evLines))
            textW = qMax(textW, m_nameFm->horizontalAdvance(l));
        const int linesH = evLines.size() * lineH;
        const int innerH = qMax(avatarSize, linesH);

        data.displayText = evText;
        data.wrappedLines = evLines;
        data.textWidth = textW;
        data.textHeight = linesH;
        data.bubbleHeight = innerH + padV * 2;
        data.bubbleWidth = padL + avatarSize + gapAvatar + nameW + gapName
                         + textW + gapTime + timeW + padR;
        data.totalHeight = data.bubbleHeight + kItemGap;
        return data;
    }

    // 简单 Markdown 适配：按行拆开，行首 `>` 的引用行去掉 `>`，换成灰色 + 小一号字体；
    // 其余行原样。quotedLines 与 wrappedLines 对齐，paint 按行取字体/颜色。
    QStringList lines;
    QList<bool> quoted;
    int textWidth = 0;
    int textHeightSum = 0;
    {
        const QStringList paras = content.split(QLatin1Char('\n'));
        for (QString para : paras) {
            const QString trimmedPara = para.trimmed();
            const bool isQuote = trimmedPara.startsWith(QLatin1Char('>'));
            if (isQuote) {
                para = trimmedPara.mid(1);          // 去掉行首 '>'
                if (para.startsWith(QLatin1Char(' '))) para.remove(0, 1);
                para = para.trimmed();
            }
            const QFontMetrics &fm = isQuote ? *m_quoteFm : *m_textFm;
            const QStringList wrapped = wrapTextByMetrics(fm, para, maxBubbleWidth);
            for (const QString &l : wrapped) {
                lines.append(l);
                quoted.append(isQuote);
                textWidth = qMax(textWidth, fm.horizontalAdvance(l));
                textHeightSum += fm.height();
            }
        }
    }
    data.wrappedLines = lines;
    data.quotedLines = quoted;
    data.textWidth = qMin(qMax(textWidth, 48), maxBubbleWidth);
    data.textHeight = textHeightSum + 4;

    // 只有媒体、没有正文的消息：别让空文本再占一行高度（否则图片上方会多出一条空白带）
    if (content.trimmed().isEmpty()) {
        data.displayText.clear();
        data.wrappedLines.clear();
        data.quotedLines.clear();
        data.textWidth = 0;
        data.textHeight = 0;
    }

    // 5. 图片排版（网格：从左往右排，一行放不下就换行；用缩略图真实尺寸）
    const int imgGap = 6;
    int imagesW = 0, imagesH = 0;
    {
        int x = 0, rowH = 0;
        for (BubbleImage &bi : data.images) {
            const QPixmap pix = imagePixmapFor(bi.source, bi.localFile);
            // 还没加载出来 → 先按 128 的占位尺寸排版，下载完成时 emit imageLoaded 触发重排
            const int w = pix.isNull() ? 128 : pix.width();
            const int h = pix.isNull() ? 128 : pix.height();
            if (x > 0 && x + w > maxBubbleWidth) {   // 换行
                imagesH += rowH + imgGap;
                x = 0;
                rowH = 0;
            }
            bi.relRect = QRect(x, imagesH, w, h);
            x += w + imgGap;
            imagesW = qMax(imagesW, x - imgGap);
            rowH = qMax(rowH, h);
        }
        if (!data.images.isEmpty())
            imagesH += rowH + 8;   // 最后一行 + 与时间戳的间距（沿用原来的 +8）
    }
    data.imagesHeight = imagesH;

    // 5b. 文件卡片排版：普通卡高 56、带转文字的语音卡高 76，间距 6；末尾 +8 与时间戳留空（和图片区一致）
    const int fileCardGap = 6;
    int filesW = 0;
    if (!data.files.isEmpty()) {
        int maxNameW = 0, filesH = 0;
        for (const BubbleFileCard &f : std::as_const(data.files)) {
            maxNameW = qMax(maxNameW, m_textFm->horizontalAdvance(f.name));
            if (!f.text.isEmpty())
                maxNameW = qMax(maxNameW, m_quoteFm->horizontalAdvance(f.text));
            filesH += fileCardHeight(f);
        }
        // 左侧 12 + 方框 34 + 间距 12 + 右侧 12 = 70；宽度自适应，限制在 [220, 360]
        filesW = qBound(220, maxNameW + 70, 360);
        data.filesWidth = filesW;
        data.filesHeight = filesH + (data.files.size() - 1) * fileCardGap + 8;
    }

    // 6. 计算高度 —— sizeHint 与 paint 共用这一份，保证两者永远一致
    int nameHeight = isSelf ? 0 : m_nameFm->height() + 4;
    int timeHeight = m_timeFm->height();

    // 图片区相对气泡内容区顶点的偏移 = 名字高 + 文本行高 + 4，与 paint 里的 yOffset 完全对齐
    // 每行可能是正文/引用两种字号，行高总和 = data.textHeight - 4（末尾多的 4 是文本与图片的间距）
    const int linesHeight = qMax(0, data.textHeight - 4);
    data.imagesTop = nameHeight + linesHeight + 4;

    data.bubbleHeight = qMax(nameHeight + data.textHeight + data.imagesHeight + data.filesHeight + timeHeight + 8, 30);
    // 每条消息在气泡下方统一留出间距，否则相邻气泡会紧贴在一起
    // （sizeHint 与 paint 共用这一份：item 高 = 气泡高 + 间隙，paint 只画气泡高）
    data.totalHeight = data.bubbleHeight + kItemGap;

    // 7. 气泡宽度 —— 原来是 paint 里现算的，挪进来让 paint 与双击命中共用同一份
    int bubbleWidth = qMin(data.textWidth + 28, maxBubbleWidth);
    if (imagesW > 0) bubbleWidth = qMax(bubbleWidth, imagesW + 24);
    if (filesW > 0) bubbleWidth = qMax(bubbleWidth, filesW + 24);
    data.bubbleWidth = qMax(bubbleWidth, 130) + 24;

    return data;
}

// 气泡矩形 —— paint 与双击命中共用这一份几何，改一处两边同时生效
QRect BubbleDelegate::bubbleRectFor(const QRect &itemRect, bool isSelf,
                                    int bubbleWidth, int bubbleHeight, bool isEvent) const
{
    const int avatarSize = 40;
    const int margin = 20;
    if (isEvent)
        return QRect(itemRect.left() + (itemRect.width() - bubbleWidth) / 2,
                     itemRect.top(), bubbleWidth, bubbleHeight);
    if (isSelf)
        return QRect(itemRect.right() - bubbleWidth - avatarSize - margin * 2,
                     itemRect.top(), bubbleWidth, bubbleHeight);
    return QRect(itemRect.left() + avatarSize + margin * 2,
                 itemRect.top(), bubbleWidth, bubbleHeight);
}

// 取 40px 圆角方块头像（磁盘上是正方形原图；缓存 key = 头像文件路径）
QPixmap BubbleDelegate::loadAvatarPixmap(const QString &sender, bool isSelf) const
{
    const int avatarSize = 40;
    const int avatarRadius = 11;             // 40px 头像 → 圆角 11，约 28%
    const QString avatarPath = avatarCachePath(isSelf ? QString::number(chatPage->m_appid) : sender);
    if (m_avatarCache.contains(avatarPath))
        return *m_avatarCache[avatarPath];
    if (!QFile::exists(avatarPath))
        return QPixmap();

    QPixmap original(avatarPath);
    if (original.isNull())
        return QPixmap();
    QPixmap scaled = original.scaled(avatarSize, avatarSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    int x = (scaled.width() - avatarSize) / 2;
    int y = (scaled.height() - avatarSize) / 2;
    QPixmap cropped = scaled.copy(x, y, avatarSize, avatarSize);
    QPixmap rounded(avatarSize, avatarSize);
    rounded.fill(Qt::transparent);
    QPainter p(&rounded);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPainterPath path;
    path.addRoundedRect(QRectF(0, 0, avatarSize, avatarSize), avatarRadius, avatarRadius);
    p.setClipPath(path);
    p.drawPixmap(0, 0, cropped);
    p.end();
    m_avatarCache.insert(avatarPath, new QPixmap(rounded));
    return rounded;
}

// 双击命中：pos 用视图坐标（不是 item 内坐标），itemRect = msgListView->visualRect(index)
int BubbleDelegate::imageIndexAt(const QModelIndex &index, const QRect &itemRect, const QPoint &pos) const
{
    if (!index.isValid() || !itemRect.isValid() || !itemRect.contains(pos)) return -1;

    const QString content = index.data(MessageListModel::ContentRole).toString();
    const bool isSelf = index.data(MessageListModel::IsSelfRole).toBool();
    if (!isSelf && isEventContent(content)) return -1;   // 事件胶囊没有图片
    const QString cacheKey = bubbleCacheKey(content,
                                            index.data(MessageListModel::name).toString(),
                                            index.data(MessageListModel::TimestampRole).toString(),
                                            isSelf);

    CachedData *cached = m_cache[cacheKey];
    CachedData local;
    if (!cached) {
        local = prepareMessageData(content, isSelf,
                                   index.data(MessageListModel::TimestampRole).toString(),
                                   index.data(MessageListModel::name).toString());
        cached = &local;
    }
    if (cached->images.isEmpty()) return -1;

    const QRect bubble = bubbleRectFor(itemRect, isSelf, cached->bubbleWidth, cached->bubbleHeight,
                                       cached->isEvent);
    // 与 paint 里一致：内容区左上角 = 气泡左上角 + (12, 6)，图片区再往下 imagesTop
    const QPoint origin = bubble.topLeft() + QPoint(12, 6) + QPoint(0, cached->imagesTop);

    for (int i = 0; i < cached->images.size(); ++i) {
        if (cached->images.at(i).relRect.translated(origin).contains(pos))
            return i;
    }
    return -1;
}

// ---------- paint 实现 ----------
void BubbleDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{

    // 1. 确保字体度量已初始化
    if (!m_textFm) {
        m_textFont = QFont();
        m_quoteFont = QFont();
        m_nameFont = QFont();
        m_timeFont = QFont();
        m_textFont.setPointSize(11); // 约等于 14px
        m_quoteFont.setPointSize(10); // 引用行比正文小一号
        m_nameFont.setPointSize(9); // 约等于 14px
        m_timeFont.setPointSize(8); // 约等于 14px
        m_textFm = new QFontMetrics(m_textFont);
        m_quoteFm = new QFontMetrics(m_quoteFont);
        m_nameFm = new QFontMetrics(m_nameFont);
        m_timeFm = new QFontMetrics(m_timeFont);
    }
    QElapsedTimer timer;
    timer.start();

    QString sender = index.data(MessageListModel::SenderRole).toString();
    QString name = index.data(MessageListModel::name).toString();
    QString content = index.data(MessageListModel::ContentRole).toString();
    bool isSelf = index.data(MessageListModel::IsSelfRole).toBool();
    QString timestamp = index.data(MessageListModel::TimestampRole).toString();

    // 3. 生成缓存 key，获取或创建缓存数据
    QString cacheKey = bubbleCacheKey(content, name, timestamp, isSelf);
    // 缓存命中就直接用；没命中算一份，插得进去就用缓存里的，插不进去就用这份局部的
    // （原来的写法在 insert 失败时会拿到指向块内临时对象的悬空指针）
    CachedData localData;
    CachedData *cached = m_cache[cacheKey];
    if (!cached) {
        localData = prepareMessageData(content, isSelf, timestamp, name);
        if (m_cache.insert(cacheKey, new CachedData(localData)))
            cached = m_cache[cacheKey];
        if (!cached) cached = &localData;
    }

    QRect rect = option.rect;

    // ---------- 系统事件：居中的细胶囊（头像 + 昵称 + 正文 + 时间） ----------
    if (cached->isEvent) {
        const QRect pill = bubbleRectFor(rect, false, cached->bubbleWidth, cached->bubbleHeight, true);
        const int avatarSize = 22;
        const int avatarRadius = 7;
        const int padL = 8, gapAvatar = 6, gapName = 6;

        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(243, 238, 231));
        painter->drawRoundedRect(pill, pill.height() / 2.0, pill.height() / 2.0);

        // 头像（40px 缓存图，画到 22px）
        const QRect avatarRect(pill.left() + padL,
                               pill.center().y() - avatarSize / 2 + 1,
                               avatarSize, avatarSize);
        const QPixmap avatarPixmap = loadAvatarPixmap(sender, false);
        if (!avatarPixmap.isNull()) {
            painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter->drawPixmap(avatarRect, avatarPixmap, QRect(0, 0, avatarPixmap.width(), avatarPixmap.height()));
            painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
        } else {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(214, 205, 192));
            painter->drawRoundedRect(avatarRect, avatarRadius, avatarRadius);
            painter->setFont(m_nameFont);
            painter->setPen(Qt::white);
            painter->drawText(avatarRect, Qt::AlignCenter, name.left(1));
        }
        painter->setRenderHint(QPainter::Antialiasing, false);

        // 昵称 + 正文 + 时间：一行排开，垂直居中（正文多行时整体居中）
        const int nameW = m_nameFm->horizontalAdvance(name);
        const int timeW = m_timeFm->horizontalAdvance(timestamp);
        const int textLeft = avatarRect.right() + 1 + gapAvatar;
        const int linesH = cached->wrappedLines.size() * m_nameFm->height();
        const int textTop = pill.center().y() - linesH / 2;

        painter->setFont(m_nameFont);
        painter->setPen(QColor(140, 129, 117));
        const int nameBase = pill.center().y() + (m_nameFm->ascent() - m_nameFm->descent()) / 2;
        painter->drawText(textLeft, nameBase, name);

        painter->setPen(QColor(74, 66, 58));
        int y = textTop;
        for (const QString &line : cached->wrappedLines) {
            painter->drawText(textLeft + nameW + gapName, y + m_nameFm->ascent(), line);
            y += m_nameFm->height();
        }

        painter->setFont(m_timeFont);
        painter->setPen(QColor(179, 169, 156));
        const int timeBase = pill.center().y() + (m_timeFm->ascent() - m_timeFm->descent()) / 2;
        painter->drawText(pill.right() - 10 - timeW, timeBase, timestamp);
        return;
    }

    // 4. 从缓存数据中取出绘制所需字段
    const QStringList &lines = cached->wrappedLines;
    //painter->setRenderHint(QPainter::TextAntialiasing);
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->setRenderHint(QPainter::TextAntialiasing, false);
    const int avatarSize = 40;
    const int margin = 20;

    // 气泡宽高直接用缓存里那一份（与 sizeHint、双击命中共源，保证不会「跳过某条」）
    const int bubbleHeight = cached->bubbleHeight;
    const int bubbleWidth  = cached->bubbleWidth;

    QRect avatarRect;
    const int avatarTopMargin = 4;
    if (isSelf) {
        avatarRect = QRect(rect.right() - avatarSize - margin, rect.top() + avatarTopMargin, avatarSize, avatarSize);
    } else {
        avatarRect = QRect(rect.left() + margin, rect.top() + avatarTopMargin, avatarSize, avatarSize);
    }
    const QRect bubbleRect = bubbleRectFor(rect, isSelf, bubbleWidth, bubbleHeight);

    // ---------- 绘制头像（使用缓存） ----------
    // 磁盘上存的是正方形原图，这里裁成圆角方块（老版本存的是圆形，见 avatarCachePath 注释）
    const int avatarRadius = 11;             // 40px 头像 → 圆角 11，约 28%
    const QPixmap avatarPixmap = loadAvatarPixmap(sender, isSelf);

    if (!avatarPixmap.isNull()) {
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->drawPixmap(avatarRect, avatarPixmap);
        painter->setPen(QPen(QColor(200,200,200), 1));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(avatarRect, avatarRadius, avatarRadius);
        painter->setRenderHint(QPainter::Antialiasing, false);
    } else {
        // 默认头像
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        QColor avatarColor = isSelf ? QColor(255,190,104) : QColor(228,238,214);
        painter->setBrush(avatarColor);
        painter->drawRoundedRect(avatarRect, avatarRadius, avatarRadius);
        painter->setPen(Qt::white);
        //painter->setFont(QFont("Microsoft YaHei", 14, QFont::Bold));
        painter->drawText(avatarRect, Qt::AlignCenter, isSelf ? "我" : name.left(1));
        painter->setRenderHint(QPainter::Antialiasing, false);
    }

    // ---------- 绘制气泡背景 ----------

    // 圆角气泡（半径 10）。抗锯齿只在这几行开 —— 整个 paint 里为了性能是关着的
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(isSelf ? QColor(210,244,184) : QColor(238,232,226));
    painter->drawRoundedRect(bubbleRect, 10, 10);
    painter->setRenderHint(QPainter::Antialiasing, false);
    // ---------- 绘制内容 ----------
    painter->save();
    painter->translate(bubbleRect.topLeft() + QPoint(12, 6));

    int yOffset = 0;
    if (!isSelf) {
        const int nameHeight = m_nameFm->height() + 4;   // 与 prepareMessageData 保持一致
        painter->setFont(m_nameFont);
        painter->setPen(QColor(136,136,136));
        painter->drawText(0, yOffset + m_nameFm->ascent()-2, name);
        yOffset += nameHeight;
    }

    // 绘制文本（引用行用灰色 + 小一号字体，其余正常）
    for (int i = 0; i < lines.size(); ++i) {
        const bool isQuote = i < cached->quotedLines.size() && cached->quotedLines.at(i);
        const QFont &lineFont = isQuote ? m_quoteFont : m_textFont;
        const QFontMetrics &lineFm = isQuote ? *m_quoteFm : *m_textFm;
        painter->setFont(lineFont);
        painter->setPen(isQuote ? QColor(140, 140, 140) : QColor(Qt::black));
        painter->drawText(0, yOffset + lineFm.ascent(), lines.at(i));
        yOffset += lineFm.height();
    }
    painter->setFont(m_textFont);
    painter->setPen(Qt::black);
    yOffset += 4;

    // 绘制图片（可能多张：按排版时算好的相对矩形逐张画）
    if (!cached->images.isEmpty()) {
        for (const BubbleImage &bi : cached->images) {
            const QPixmap pix = imagePixmapFor(bi.source, bi.localFile);
            const QRect r(bi.relRect.left(), yOffset + bi.relRect.top(),
                          bi.relRect.width(), bi.relRect.height());
            if (!pix.isNull()) {
                painter->drawPixmap(r.topLeft(), pix);
            } else {
                painter->setPen(QColor(190, 190, 190));
                painter->setBrush(Qt::NoBrush);
                painter->drawRect(r.adjusted(0, 0, -1, -1));
                painter->setPen(QColor(150, 150, 150));
                painter->drawText(r.adjusted(6, 6, 0, 0), Qt::AlignLeft | Qt::AlignTop,
                                  "图片加载中...");
                painter->setPen(Qt::black);
            }
        }
        yOffset += cached->imagesHeight;   // 与预留高度一致，时间戳不会错位
    }

    // 绘制文件卡片（[file,…] 消息）：方形线框 + 问号当图标，右侧文件名 + 大小
    if (!cached->files.isEmpty()) {
        const int cardGap = 6, iconSize = 34;
        for (int i = 0; i < cached->files.size(); ++i) {
            const BubbleFileCard &f = cached->files.at(i);
            const int cardH = fileCardHeight(f);
            const QRect cardRect(0, yOffset, cached->filesWidth, cardH);
            painter->setRenderHint(QPainter::Antialiasing, true);
            painter->setPen(QPen(isSelf ? QColor(185, 214, 166) : QColor(214, 204, 191), 1));
            painter->setBrush(isSelf ? QColor(248, 254, 242) : QColor(255, 252, 247));
            painter->drawRoundedRect(cardRect, 8, 8);

            // 图标：正方形线条 + 问号
            const QRect iconRect(cardRect.left() + 12,
                                 cardRect.center().y() - iconSize / 2,
                                 iconSize, iconSize);
            painter->setPen(QPen(QColor(128, 122, 114), 1.5));
            painter->setBrush(Qt::NoBrush);
            painter->drawRect(iconRect);
            QFont qMarkFont = m_textFont;
            qMarkFont.setBold(true);
            qMarkFont.setPointSize(14);
            painter->setFont(qMarkFont);
            painter->setPen(QColor(128, 122, 114));
            painter->drawText(iconRect, Qt::AlignCenter, QStringLiteral("?"));

            // 文件名（过长中间省略）+ 语音转文字（有才画）+ 大小
            const int textX = iconRect.right() + 12;
            const int textW = qMax(40, cardRect.right() - 12 - textX);
            const QString shownName = m_textFm->elidedText(f.name, Qt::ElideMiddle, textW);
            const bool hasText = !f.text.isEmpty();
            painter->setFont(m_textFont);
            painter->setPen(QColor(50, 46, 42));
            painter->drawText(QPoint(textX, cardRect.top() + (hasText ? 22 : 24)), shownName);
            if (hasText) {
                painter->setFont(m_quoteFont);
                painter->setPen(QColor(70, 66, 60));
                painter->drawText(QPoint(textX, cardRect.top() + 43),
                                  m_quoteFm->elidedText(f.text, Qt::ElideRight, textW));
            }
            painter->setFont(m_nameFont);
            painter->setPen(QColor(140, 132, 122));
            painter->drawText(QPoint(textX, cardRect.top() + (hasText ? 63 : 44)), f.sizeText);
            painter->setRenderHint(QPainter::Antialiasing, false);

            yOffset += cardH + (i + 1 < cached->files.size() ? cardGap : 0);
        }
        yOffset += 8;   // 与 cached->filesHeight 里的末尾 +8 对齐
    }

    // 时间
    painter->setFont(m_timeFont);
    painter->setPen(QColor(170,170,170));
    int timeWidth = m_timeFm->horizontalAdvance(timestamp);
    painter->drawText(bubbleWidth - 8 - timeWidth, yOffset + m_timeFm->ascent()-2, timestamp);

    painter->restore();

}

// ---------- sizeHint 实现 ----------
QSize BubbleDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{

    // 确保字体度量初始化
    if (!m_textFm) {
        m_textFont = QFont();
        m_quoteFont = QFont();
        m_nameFont = QFont();
        m_timeFont = QFont();
        m_textFont.setPointSize(11); // 约等于 14px
        m_quoteFont.setPointSize(10); // 引用行比正文小一号
        m_nameFont.setPointSize(9); // 约等于 14px
        m_timeFont.setPointSize(8); // 约等于 14px
        m_textFm = new QFontMetrics(m_textFont);
        m_quoteFm = new QFontMetrics(m_quoteFont);
        m_nameFm = new QFontMetrics(m_nameFont);
        m_timeFm = new QFontMetrics(m_timeFont);
    }

    QString content = index.data(MessageListModel::ContentRole).toString();
    bool isSelf = index.data(MessageListModel::IsSelfRole).toBool();
    QString timestamp = index.data(MessageListModel::TimestampRole).toString();
    QString name = index.data(MessageListModel::name).toString();

    QString cacheKey = bubbleCacheKey(content, name, timestamp, isSelf);
    CachedData *cached = m_cache[cacheKey];
    if (!cached) {
        CachedData data = prepareMessageData(content, isSelf, timestamp, name);
        m_cache.insert(cacheKey, new CachedData(data));
        cached = m_cache[cacheKey];
    }
    int height = cached ? cached->totalHeight : 80; // 保底高度
    return QSize(option.rect.width(), height);
}

#include <QStyledItemDelegate>
#include <QPainter>
#include <QPainterPath>

class ContactListDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    // 一项两行：名字 + 最新消息。40px 塞两行太挤，给到 54px。
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
        Q_UNUSED(option)
        Q_UNUSED(index)
        return QSize(-1, 54);
    }

    void paint (QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {

        if (!index.isValid()) return;

        // 1. 提取数据
        QString name = index.data(Qt::UserRole + 3).toString();
        QString lastMsg = index.data(Qt::UserRole + 4).toString();
        lastMsg.replace("\n", " "); // 原代码中的换行替换

        // 提取存进去的 Painted PIXMAP（如果在数据里就已经处理好了）
        QPixmap avatarPix = index.data(Qt::UserRole + 5).value<QPixmap>();
        QColor avatarColor = index.data(Qt::UserRole + 6).value<QColor>();
        QString avatarText = index.data(Qt::UserRole + 7).toString();

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        const bool selected = (option.state & QStyle::State_Selected) != 0;
        const bool hovered  = (option.state & QStyle::State_MouseOver) != 0;

        // 2. 背景：面板本身就是白的，这里只画选中/悬停的圆角块
        QRect itemRect = option.rect.adjusted(3, 1, -3, -1);
        if (selected || hovered) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? QColor(255, 240, 222) : QColor(255, 248, 239));
            painter->drawRoundedRect(itemRect, 9, 9);
        }

        // 3. 坐标
        const int margin   = 8;
        const int iconSize = 34;
        QRect iconRect(option.rect.x() + margin,
                       option.rect.y() + (option.rect.height() - iconSize) / 2,
                       iconSize, iconSize);

        const int textX     = iconRect.right() + 1 + 9;
        const int textWidth = option.rect.right() - margin - textX;

        // 4. 头像
        //    有真实头像 → 圆角方块（源图在 addContactItem 里已裁成 40px 圆角，这里按 34px 显示尺寸再 clip 一次）
        //    没有头像     → 圆角色块 + 首字（原来画正圆 + 16pt 大字，又花又挤，换成柔和的圆角块）
        if (!avatarPix.isNull()) {
            QPainterPath clip;
            clip.addRoundedRect(QRectF(iconRect), 9, 9);
            painter->save();
            painter->setClipPath(clip);
            painter->drawPixmap(iconRect, avatarPix);
            painter->restore();
        } else {
            painter->setPen(Qt::NoPen);
            painter->setBrush(avatarColor.isValid() ? avatarColor : QColor("#C3B7A8"));
            painter->drawRoundedRect(iconRect, 9, 9);

            QFont badgeFont = painter->font();
            badgeFont.setPixelSize(15);
            badgeFont.setBold(true);
            painter->setFont(badgeFont);
            painter->setPen(QColor(255, 255, 255));
            painter->drawText(iconRect, Qt::AlignCenter, avatarText.left(1));
        }

        if (textWidth < 12) { painter->restore(); return; }

        // 5. 名字
        QFont nameFont = painter->font();
        nameFont.setPixelSize(13);
        nameFont.setBold(true);
        painter->setFont(nameFont);
        painter->setPen(selected ? QColor("#E2681F") : QColor("#26313F"));
        QRect nameRect(textX, option.rect.y() + 9, textWidth, 18);
        QFontMetrics nameFm(nameFont);
        painter->drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                          nameFm.elidedText(name, Qt::ElideRight, textWidth));

        // 6. 最新消息
        QFont msgFont = painter->font();
        msgFont.setPixelSize(11);
        msgFont.setBold(false);
        painter->setFont(msgFont);
        painter->setPen(QColor("#98A1AF"));
        QRect msgRect(textX, option.rect.y() + 27, textWidth, 16);
        QFontMetrics msgFm(msgFont);
        painter->drawText(msgRect, Qt::AlignLeft | Qt::AlignVCenter,
                          msgFm.elidedText(lastMsg, Qt::ElideRight, textWidth));

        painter->restore();
    }
};

// ==================== ChatPage 实现 ====================
ChatPage::ChatPage(QWidget *parent)
    : QWidget(parent), isGroupMode(1)  // 默认群聊模式
{
    initUI();
    {
        QMutexLocker locker(&m_GMutex);
        QFile file("data/全量群.hash");
        if (file.open(QIODevice::ReadOnly)) {
            QDataStream in(&file);
            in.setVersion(QDataStream::Qt_5_15);
            in >> 全量群;
            file.close();
        }
    }

    QFile file3("data/最近对话.hash");
    if (file3.open(QIODevice::ReadOnly)) {
        QDataStream in(&file3);
        in.setVersion(QDataStream::Qt_5_15);
        in >> 最近对话;
        file3.close();
    }
}

ChatPage::~ChatPage() {}
QStandardItemModel *m_model=nullptr;
void ChatPage::initUI()
{
    setObjectName("chatPage");
    // 走 ThemeColors::applyTo：颜色仍是下面写死的默认色，但用户换配色时会自动重套
    ThemeColors::applyTo(this, QString::fromUtf8(R"(
        QWidget#chatPage {
            background: #FFF8EF;
        }
        QWidget#sessionPanel, QWidget#rightPanel {
            background: #FFFFFF;
            border: none;
            border-radius: 10px;
        }
        QWidget#inputContainer {
            background: #FFFFFF;
            border: 1px solid #F1ECE6;
            border-radius: 10px;
        }
        QLabel#chatTitle {
            color: #17202A;
            font-size: 20px;
            font-weight: 800;
            background: transparent;
        }
        QLabel#chatSubTitle, QLabel#chatMuted {
            color: #8A94A6;
            font-size: 12px;
            background: transparent;
        }
        QLabel#chatAvatar {
            background: #F4F8EA;
            border-radius: 10px;
            font-size: 20px;
        }
        QWidget#modeColumn {
            background: #FBF6EF;
            border-radius: 10px;
        }
        QPushButton#modeIconButton {
            background: transparent;
            border: none;
            border-radius: 8px;
        }
        QPushButton#modeIconButton:hover {
            background: #FFF0DE;
        }
        QPushButton#modeIconButton:checked {
            background: #FFE7CB;
        }
        QPushButton#modeButton {
            background: transparent;
            color: #8A94A6;
            border-radius: 10px;
            min-height: 24px;
            font-weight: 600;
        }
        QPushButton#modeButton:checked {
            background: #FFF0DE;
            color: #FF7F32;
        }
        QPushButton#roundToolButton {
            background: #F6F7F9;
            border: none;
            border-radius: 8px;
            min-width: 24px;
            min-height: 24px;
            color: #8A94A6;
            font-weight: bold;
        }
        QPushButton#roundToolButton:hover {
            background: #FFF0DE;
            color: #FF7F32;
        }
        QListWidget#contactList {
            border: none;
            background: transparent;
            outline: none;
        }
        QListWidget#contactList::item {
            height: 64px;
            border: none;
            margin: 2px 0px;
            border-radius: 10px;
            background: transparent;
        }
        QListWidget#contactList::item:selected {
            background: #FFF0DE;
        }
        QListWidget#contactList::item:hover {
            background: #FFF8EF;
        }
        QListView#messageList {
            background: transparent;
            border: none;
            outline: none;
        }
        QTextEdit#chatInput {
            border: none;
            background: transparent;
            padding: 8px 10px;
            font-size: 14px;
            color: #17202A;
        }
        QPushButton#sendButton {
            background: #FF7F32;
            color: white;
            border: none;
            border-radius: 10px;
            padding: 5px 12px;
            font-weight: 800;
            font-size: 12px;
        }
        QPushButton#sendButton:hover {
            background: #FF7F32;
        }
        QComboBox#sendTypeCombo {
            border: none;
            background: transparent;
            color: #8A94A6;
            border-radius: 8px;
            padding: 4px 8px;
        }
        QComboBox#sendTypeCombo:hover {
            background: #FFF0DE;
            color: #FF7F32;
        }
    )"));

    QHBoxLayout *mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(4, 4, 4, 4);
    mainLayout->setSpacing(4);

    // ========== 左侧会话面板 ==========
    QWidget *leftPanel = new QWidget;
    leftPanel->setObjectName("sessionPanel");
    leftPanel->setFixedWidth(252);   // 让出 40px 给左侧模式按钮列，会话列表宽度基本没变
    leftPanel->setAttribute(Qt::WA_StyledBackground, true);
    auto leftShadow = new QGraphicsDropShadowEffect(leftPanel);
    leftShadow->setOffset(0, 2);
    leftShadow->setColor(QColor(0, 0, 0, 15));
    leftShadow->setBlurRadius(10);
    leftPanel->setGraphicsEffect(leftShadow);
    QHBoxLayout *leftLayout = new QHBoxLayout(leftPanel);   // 左：模式按钮列；右：会话列表
    leftLayout->setContentsMargins(2, 2, 2, 2);
    leftLayout->setSpacing(4);

    // ========== 模式按钮：左侧竖排一列，只显示图标，名字放 tooltip ==========
    QWidget *modeColumn = new QWidget;
    modeColumn->setObjectName("modeColumn");
    modeColumn->setAttribute(Qt::WA_StyledBackground, true);
    modeColumn->setFixedWidth(40);              // 一列 34px 图标
    QVBoxLayout *modeColLayout = new QVBoxLayout(modeColumn);
    modeColLayout->setContentsMargins(3, 4, 3, 4);
    modeColLayout->setSpacing(4);
    modeColLayout->setAlignment(Qt::AlignTop);

    auto createModeButton = [](const QString &tip) {
        QPushButton *b = new QPushButton;
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setFixedSize(34, 34);
        b->setIconSize(QSize(18, 18));
        b->setObjectName("modeIconButton");
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        return b;
    };
    // 选中换橙色图标：QPushButton 的 On/Off 图标状态在部分风格下不刷新，直接挂 toggled 最稳
    auto bindModeIcon = [this](QPushButton *b, int kind) {
        const QIcon off = chatModeIcon(kind, QColor("#8A94A6"));
        const QIcon on  = chatModeIcon(kind, QColor("#FF7F32"));
        b->setIcon(off);
        QObject::connect(b, &QPushButton::toggled, b, [b, off, on](bool checked) {
            b->setIcon(checked ? on : off);
        });
    };

    // 顺序与图标编号一一对应：全量 / 群聊 / 私聊 / 频道 / 频道私聊 / 最近
    btnChat           = createModeButton("全量：所有会话");
    btnGroupChat      = createModeButton("群聊");
    btnPrivateChat    = createModeButton("私聊");
    btnChannelChat    = createModeButton("频道");
    btnChannelPrivate = createModeButton("频道私聊");
    btnRecentChat     = createModeButton("最近");

    bindModeIcon(btnChat,           0);
    bindModeIcon(btnGroupChat,      1);
    bindModeIcon(btnPrivateChat,    2);
    bindModeIcon(btnChannelChat,    3);
    bindModeIcon(btnChannelPrivate, 4);
    bindModeIcon(btnRecentChat,     5);

    // 一列竖排：全量 / 群聊 / 私聊 / 频道 / 频道私聊 / 最近
    modeColLayout->addWidget(btnChat);
    modeColLayout->addWidget(btnGroupChat);
    modeColLayout->addWidget(btnPrivateChat);
    modeColLayout->addWidget(btnChannelChat);
    modeColLayout->addWidget(btnChannelPrivate);
    modeColLayout->addWidget(btnRecentChat);
    // 「最近」下面的加号 → 新建聊天（非 checkable，不参与模式切换）
    btnNewChat = new QPushButton;
    btnNewChat->setCursor(Qt::PointingHandCursor);
    btnNewChat->setFixedSize(34, 34);
    btnNewChat->setIconSize(QSize(18, 18));
    btnNewChat->setObjectName("modeIconButton");
    btnNewChat->setFocusPolicy(Qt::NoFocus);
    btnNewChat->setToolTip("新建聊天");
    btnNewChat->setIcon(chatModeIcon(6, QColor("#8A94A6")));
    modeColLayout->addWidget(btnNewChat);
    modeColLayout->addStretch();                // 底部留白，图标贴着顶部

    leftLayout->addWidget(modeColumn);


    m_model  = new QStandardItemModel(this);
    contactList = new QListView(this);
    contactList->setModel(m_model); // 现在可以调用了！
    contactList->setItemDelegate(new ContactListDelegate(this));
    contactList->setSelectionMode(QAbstractItemView::SingleSelection); // 确保支持选择
    contactList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel); // 滚动丝滑
    contactList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // 隐藏横向滚动条
    contactList->setContextMenuPolicy(Qt::CustomContextMenu);
    // 悬停高亮由 ContactListDelegate 自绘，这里要保证 view 真的发 MouseOver 状态
    contactList->setMouseTracking(true);
    contactList->viewport()->setAttribute(Qt::WA_Hover, true);
    contactList->setSpacing(2);              // 项与项之间留口气
    contactList->setUniformItemSizes(true);  // 高度固定 54，省掉逐项测量
    contactList->setStyleSheet("QListView#contactList { border: none; background: transparent; outline: none; }");


    leftLayout->addWidget(contactList, 1);

    mainLayout->addWidget(leftPanel);

    // ========== 右侧聊天区域 ==========
    QWidget *rightPanel = new QWidget;
    rightPanel->setObjectName("rightPanel");
    rightPanel->setAttribute(Qt::WA_StyledBackground, true);
    auto rightShadow = new QGraphicsDropShadowEffect(rightPanel);
    rightShadow->setOffset(0, 2);
    rightShadow->setColor(QColor(0, 0, 0, 15));
    rightShadow->setBlurRadius(10);
    rightPanel->setGraphicsEffect(rightShadow);
    QVBoxLayout *rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);



    titleLabel = new QLabel("未选择会话");
    titleLabel->setObjectName("chatTitle");



    rightLayout->addWidget(titleLabel);

    // 消息列表视图
    msgModel = new MessageListModel(this);

    msgListView = new QListView;
    msgListView->setObjectName("messageList");
    msgListView->setModel(msgModel);
    m_bubbleDelegate = new BubbleDelegate(this);
    msgListView->setItemDelegate(m_bubbleDelegate);
    // ScrollPerItem 会让滚轮一格「跳过整条消息」（长消息尤其明显），且 singleStep 失效
    msgListView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    msgListView->verticalScrollBar()->setSingleStep(30);
    // 滚到最顶 → 自动往前加载更早的聊天记录（一次 50 条，滚动位置保持不动）
    connect(msgListView->verticalScrollBar(), &QScrollBar::valueChanged,
            this, &ChatPage::onMessageScrollChanged);
    // 图片就绪后需要重排一次（多次就绪合并成一次，避免抖动）
    connect(m_bubbleDelegate, &BubbleDelegate::imageLoaded, this, [this]() {
        if (m_relayoutPending) return;
        m_relayoutPending = true;
        QTimer::singleShot(0, this, [this]() {
            m_relayoutPending = false;
            if (!msgListView) return;
            msgListView->doItemsLayout();
            msgListView->viewport()->update();
        });
    });

    // ================================================================

    msgListView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(msgListView, &QListView::customContextMenuRequested, this, &ChatPage::showMessageContextMenu);
    // 双击信号只带 index、不带坐标 —— 多图消息要靠 viewport 上的双击事件记住鼠标位置
    msgListView->viewport()->installEventFilter(this);
    connect(msgListView, &QListView::doubleClicked, this, &ChatPage::onMessageDoubleClicked);
    rightLayout->addWidget(msgListView, 1);

    // 输入区域
    QWidget *inputOuter = new QWidget;
    QVBoxLayout *inputOuterLayout = new QVBoxLayout(inputOuter);
    inputOuterLayout->setContentsMargins(4, 0, 4, 0);
    inputOuterLayout->setSpacing(0);
    QWidget *inputContainer = new QWidget;
    inputContainer->setObjectName("inputContainer");
    inputContainer->setAttribute(Qt::WA_StyledBackground, true);
    QVBoxLayout *containerLayout = new QVBoxLayout(inputContainer);
    containerLayout->setContentsMargins(2, 2, 2, 2);
    containerLayout->setSpacing(2);

    inputEdit = new QTextEdit;
    inputEdit->setObjectName("chatInput");
    inputEdit->setPlaceholderText("输入消息(ctrl+回车键)发送...");
    // 输入框只按纯文本处理：乱码 / <faceType…> / <@…> 等带 '<' 的文本一旦触发富文本解析，
    // QTextEdit 会把片段当标签吞掉、把链接变成锚点，粘贴和 setText 后显示就会异常。
    // 本地插图仍由 insertHtml(<img…>) 程序化插入（不受 acceptRichText 影响）。
    inputEdit->setAcceptRichText(false);
    inputEdit->setLineWrapMode(QTextEdit::WidgetWidth);
    inputEdit->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    inputEdit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    inputEdit->setMaximumHeight(90);
    inputEdit->installEventFilter(this);
    containerLayout->addWidget(inputEdit);

    // 底部工具栏
    QHBoxLayout *toolLayout = new QHBoxLayout;
    toolLayout->setSpacing(2);

    auto createNavButton = [](const QIcon &icon, const QString &tooltip = "") {
        QPushButton *btn = new QPushButton();
        btn->setIcon(icon);
        btn->setIconSize(QSize(20, 20));
        btn->setCheckable(true);
        btn->setMinimumHeight(20);
        btn->setToolTip(tooltip);
        ThemeColors::applyTo(btn,
            "QPushButton { background-color: white; border: none; margin: 0px; padding: 2px; }"
            "QPushButton:hover { background-color: #e0e0e0; }"
            "QPushButton:pressed { background-color: #c0c0c0; }"
            );
        return btn;
    };

    // 请确保图标资源存在，否则可暂时注释或替换为文字按钮
    btnSendImage = createNavButton(QIcon(":/icons/image.png"), "发送图片");
    btnSendAudio = createNavButton(QIcon(":/icons/audio.png"), "发送音频");
    btnSendVideo = createNavButton(QIcon(":/icons/video.png"), "发送视频");
    btnSendFile  = createNavButton(QIcon(":/icons/file.png"), "发送文件");

    comboSendType = new QComboBox;
    comboSendType->setObjectName("sendTypeCombo");
    comboSendType->addItems({"普通文本", "MarkDown"});
    聊天发送模式=g_config["SendType"].toInt();
    comboSendType->setCurrentIndex(聊天发送模式);
    btnSend = new QPushButton("发送");
    btnSend->setObjectName("sendButton");
    btnSend->setFixedHeight(28);

    toolLayout->addWidget(btnSendImage);
    toolLayout->addWidget(btnSendAudio);
    toolLayout->addWidget(btnSendVideo);
    toolLayout->addWidget(btnSendFile);
    toolLayout->addWidget(comboSendType);
    toolLayout->addStretch();
    toolLayout->addWidget(btnSend);
    containerLayout->addLayout(toolLayout);
    inputOuterLayout->addWidget(inputContainer);
    rightLayout->addWidget(inputOuter);
    mainLayout->addWidget(rightPanel, 1);

    // 信号连接
    connect(btnGroupChat, &QPushButton::clicked, this, &ChatPage::onGroupChatClicked);
    connect(btnPrivateChat, &QPushButton::clicked, this, &ChatPage::onPrivateChatClicked);
    connect(btnChat, &QPushButton::clicked, this, &ChatPage::onChatClicked);

    connect(btnChannelChat, &QPushButton::clicked, this, &ChatPage::onChannelChatClicked);
    connect(btnChannelPrivate, &QPushButton::clicked, this, &ChatPage::onChannelPrivateClicked);
    connect(btnRecentChat, &QPushButton::clicked, [this](){
        isGroupMode = 5;
        btnsetChecked();
        btnRecentChat->setChecked(true);
    });
    connect(btnNewChat, &QPushButton::clicked, this, &ChatPage::showNewChatDialog);

    // 将原来的 &QListWidget::itemClicked 改为 QAbstractItemView::clicked
    connect(contactList, &QAbstractItemView::clicked, this, &ChatPage::onContactItemClicked);

    // customContextMenuRequested 是 QWidget 的信号，QListView 直接继承，不需要改类名
    connect(contactList, &QWidget::customContextMenuRequested, this, &ChatPage::showContactListContextMenu);
    connect(btnSend, &QPushButton::clicked, this, &ChatPage::onSendClicked);
    connect(btnSendImage, &QPushButton::clicked, this, &ChatPage::onSendImage);
    connect(btnSendAudio, &QPushButton::clicked, this, &ChatPage::onSendAudio);
    connect(btnSendVideo, &QPushButton::clicked, this, &ChatPage::onSendVideo);
    connect(btnSendFile, &QPushButton::clicked, this, &ChatPage::onSendFile);
    connect(comboSendType, QOverload<int>::of(&QComboBox::currentIndexChanged),
            [=](int index){
                聊天发送模式=index;
                g_config["SendType"] = index;
                saveConfig();
            });
}



// 打开本地媒体文件（用系统默认播放器）
void ChatPage::openDownloadedMedia(const QString &filePath) {
    if (QFile::exists(filePath)) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
        // 可选：设定一个定时器，30分钟后删除临时文件
        QTimer::singleShot(30 * 60 * 1000, [filePath]() {
            QFile::remove(filePath);
        });
    }
}

// ---------- 聊天图片查看器（双击图片弹出）----------
// 不用 Q_OBJECT（全部 lambda 连接，省一次 moc）。支持：同条消息多图切换、
// 适应窗口/原始大小、浏览器打开原链接、另存为。本地文件直接读盘，网络图按需下载。
class ChatImageViewer : public QDialog
{
public:
    ChatImageViewer(const QList<QPair<bool, QString>> &items, int pos, QWidget *parent)
        : QDialog(parent), m_items(items), m_pos(qBound(0, pos, qMax(0, items.size() - 1)))
    {
        setWindowTitle(QStringLiteral("查看图片"));
        resize(880, 680);
        setMinimumSize(420, 320);
        setAttribute(Qt::WA_DeleteOnClose, true);

        QVBoxLayout *root = new QVBoxLayout(this);
        root->setContentsMargins(12, 10, 12, 10);
        root->setSpacing(8);

        m_scroll = new QScrollArea(this);
        m_scroll->setWidgetResizable(true);
        m_scroll->setAlignment(Qt::AlignCenter);
        m_canvas = new QLabel(this);
        m_canvas->setAlignment(Qt::AlignCenter);
        m_canvas->setText(QStringLiteral("加载中…"));
        m_scroll->setWidget(m_canvas);
        root->addWidget(m_scroll, 1);

        QHBoxLayout *bar = new QHBoxLayout;
        m_prevBtn = new QPushButton(QStringLiteral("上一张"), this);
        m_nextBtn = new QPushButton(QStringLiteral("下一张"), this);
        m_fitBtn  = new QPushButton(QStringLiteral("原始大小"), this);
        m_origBtn = new QPushButton(QStringLiteral("查看原图"), this);
        QPushButton *openBtn = new QPushButton(QStringLiteral("浏览器打开"), this);
        QPushButton *saveBtn = new QPushButton(QStringLiteral("另存为…"), this);
        QPushButton *closeBtn = new QPushButton(QStringLiteral("关闭"), this);
        bar->addWidget(m_prevBtn);
        bar->addWidget(m_nextBtn);
        bar->addWidget(m_fitBtn);
        bar->addWidget(m_origBtn);
        bar->addStretch(1);
        bar->addWidget(openBtn);
        bar->addWidget(saveBtn);
        bar->addWidget(closeBtn);
        root->addLayout(bar);

        connect(m_prevBtn, &QPushButton::clicked, this, [this]() { step(-1); });
        connect(m_nextBtn, &QPushButton::clicked, this, [this]() { step(1); });
        connect(m_fitBtn, &QPushButton::clicked, this, [this]() {
            m_fit = !m_fit;
            applyPixmap();
        });
        connect(m_origBtn, &QPushButton::clicked, this, [this]() { loadOriginal(); });
        connect(openBtn, &QPushButton::clicked, this, [this]() { openExternal(); });
        connect(saveBtn, &QPushButton::clicked, this, [this]() { saveCurrent(); });
        connect(closeBtn, &QPushButton::clicked, this, [this]() { close(); });

        updateChrome();
        loadCurrent();
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QDialog::resizeEvent(e);
        if (m_fit) applyPixmap();
    }

private:
    static QString cachePathFor(const QString &source)
    {
        const QString key = imageStableKey(source);
        return QStringLiteral("tmp/聊天图片/%1.png").arg(
                    QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex()));
    }

    void updateChrome()
    {
        m_prevBtn->setEnabled(m_pos > 0);
        m_nextBtn->setEnabled(m_pos + 1 < m_items.size());
        m_fitBtn->setText(m_fit ? QStringLiteral("原始大小") : QStringLiteral("适应窗口"));
        const bool remote = (m_pos >= 0 && m_pos < m_items.size() && !m_items.at(m_pos).first);
        m_origBtn->setEnabled(remote && !m_loadingOrig && !m_showingOrig);
        m_origBtn->setText(m_loadingOrig ? QStringLiteral("加载原图…") : QStringLiteral("查看原图"));
    }

    void step(int delta)
    {
        const int np = m_pos + delta;
        if (np < 0 || np >= m_items.size()) return;
        m_pos = np;
        loadCurrent();
    }

    void loadCurrent()
    {
        ++m_seq;
        m_raw.clear();
        m_pm = QPixmap();
        m_showingOrig = false;
        m_loadingOrig = false;
        m_canvas->setPixmap(QPixmap());
        m_canvas->setText(QStringLiteral("加载中…"));
        updateChrome();
        if (m_pos < 0 || m_pos >= m_items.size()) return;

        const bool isLocal = m_items.at(m_pos).first;
        const QString source = m_items.at(m_pos).second;
        if (source.isEmpty()) { m_canvas->setText(QStringLiteral("没有图片地址")); return; }

        const int seq = m_seq;
        if (isLocal) {
            QFile f(source);
            if (!f.open(QIODevice::ReadOnly)) {
                m_canvas->setText(QStringLiteral("本地文件不存在或无法读取"));
                return;
            }
            if (f.size() > kMaxBytes) {
                m_canvas->setText(QStringLiteral("图片太大（超过 32MB），未加载"));
                return;
            }
            onData(seq, f.readAll(), false);
            return;
        }

        // 远端：先看列表已落盘的缓存（按 fileid 认图），有就直接显示 ——
        // 原链接可能早已过期（rkey 失效），缓存还能看，不该报「链接已过期」；
        // 缓存常是旧版 128px 缩略图，想看清就点「查看原图」拼新 rkey 重新下。
        {
            QFile cf(cachePathFor(source));
            if (cf.exists() && cf.open(QIODevice::ReadOnly)) {
                const QByteArray cached = cf.readAll();
                cf.close();
                if (!cached.isEmpty()) {
                    onData(seq, cached, false);
                    updateChrome();
                    return;
                }
            }
        }

        // 没有缓存 → 直接按新 rkey 下原图
        loadOriginal();
    }

    // 用缓存里最新的 rkey 拼链接重新下全尺寸原图；失败时保留当前画面并提示
    void loadOriginal()
    {
        if (m_pos < 0 || m_pos >= m_items.size()) return;
        if (m_items.at(m_pos).first) return;          // 本地文件本身就是原图
        if (m_loadingOrig || m_showingOrig) return;
        const QString source = m_items.at(m_pos).second;
        if (source.isEmpty()) return;

        const int seq = m_seq;
        m_loadingOrig = true;
        updateChrome();

        QNetworkRequest req((QUrl(freshQqMediaUrl(source))));
        req.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36"));
        req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
        QNetworkReply *reply = getNetworkManager()->get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, seq, source]() {
            const bool ok = (reply->error() == QNetworkReply::NoError);
            QByteArray data;
            if (ok) data = reply->readAll();
            reply->deleteLater();
            if (seq != m_seq) return;                 // 已切到别的图，丢弃

            m_loadingOrig = false;
            if (!ok || data.isEmpty() || data.size() > kMaxBytes) {
                updateChrome();
                if (m_pm.isNull()) m_canvas->setText(QStringLiteral("原图加载失败，链接可能已过期"));
                else QMessageBox::information(this, QStringLiteral("查看原图"),
                                              QStringLiteral("原图加载失败，链接可能已过期"));
                return;
            }
            QPixmap pm;
            if (!pm.loadFromData(data)) {
                updateChrome();
                if (m_pm.isNull()) m_canvas->setText(QStringLiteral("图片解码失败（格式不支持）"));
                else QMessageBox::information(this, QStringLiteral("查看原图"),
                                              QStringLiteral("图片解码失败（格式不支持）"));
                return;
            }
            m_raw = data;
            m_pm = pm;
            m_showingOrig = true;

            // 全尺寸原图写回缓存，下次直接打开就是原图
            const QString cachePath = cachePathFor(source);
            QDir dir(QFileInfo(cachePath).absolutePath());
            if (!dir.exists()) dir.mkpath(".");
            QFile cf(cachePath);
            if (cf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                cf.write(data);
                cf.close();
            }
            updateChrome();
            applyPixmap();
        });
    }

    void onData(int seq, const QByteArray &data, bool tooBig)
    {
        if (seq != m_seq) return;
        if (tooBig) { m_canvas->setText(QStringLiteral("图片太大（超过 32MB），未加载")); return; }
        if (data.isEmpty()) {
            m_canvas->setText(QStringLiteral("图片加载失败，链接可能已过期"));
            return;
        }
        m_raw = data;
        QPixmap pm;
        if (!pm.loadFromData(data)) {
            m_canvas->setText(QStringLiteral("图片解码失败（格式不支持）"));
            return;
        }
        m_pm = pm;
        applyPixmap();
    }

    void applyPixmap()
    {
        if (m_pm.isNull()) return;
        if (m_fit) {
            QSize area = m_scroll->viewport()->size() - QSize(6, 6);
            if (area.width() < 80 || area.height() < 80) area = QSize(640, 480);
            m_canvas->setPixmap(m_pm.scaled(area, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        } else {
            m_canvas->setPixmap(m_pm);
        }
        setWindowTitle(QStringLiteral("查看图片 - %1 × %2%3")
                       .arg(m_pm.width()).arg(m_pm.height())
                       .arg(m_fit ? QStringLiteral("（适应窗口）") : QStringLiteral("（原始大小）")));
    }

    // 用浏览器（或系统默认程序）打开当前这张的原图 / 本地文件
    void openExternal()
    {
        if (m_pos < 0 || m_pos >= m_items.size()) return;
        const bool isLocal = m_items.at(m_pos).first;
        const QString src = m_items.at(m_pos).second;
        if (isLocal)
            QDesktopServices::openUrl(QUrl::fromLocalFile(src));
        else
            QDesktopServices::openUrl(QUrl(freshQqMediaUrl(src)));
    }

    void saveCurrent()
    {
        if (m_pm.isNull()) {
            QMessageBox::information(this, QStringLiteral("另存为"), QStringLiteral("图片还没加载完"));
            return;
        }
        QString suffix = QStringLiteral("png");
        if (!m_raw.isEmpty()) {
            QBuffer buf(&m_raw);
            buf.open(QIODevice::ReadOnly);
            QImageReader reader(&buf);
            const QByteArray fmt = reader.format();
            if (!fmt.isEmpty())
                suffix = (fmt == "jpeg") ? QStringLiteral("jpg") : QString::fromLatin1(fmt);
        }
        const QString def = QDir::homePath() + QStringLiteral("/聊天图片_%1.%2").arg(m_pos + 1).arg(suffix);
        const QString path = QFileDialog::getSaveFileName(
                    this, QStringLiteral("另存为"), def,
                    QStringLiteral("图片 (*.%1);;所有文件 (*.*)").arg(suffix));
        if (path.isEmpty()) return;
        bool ok = false;
        if (!m_raw.isEmpty() && path.endsWith(QLatin1Char('.') + suffix, Qt::CaseInsensitive)) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                ok = (f.write(m_raw) == m_raw.size());
                f.close();
            }
        } else {
            ok = m_pm.save(path);
        }
        if (!ok) QMessageBox::warning(this, QStringLiteral("另存为"), QStringLiteral("保存失败，检查目录权限"));
    }

    static constexpr qint64 kMaxBytes = 32 * 1024 * 1024;

    QList<QPair<bool, QString>> m_items;
    int        m_pos = 0;
    int        m_seq = 0;
    bool       m_fit = true;
    bool       m_loadingOrig = false;   // 正在下载全尺寸原图
    bool       m_showingOrig = false;   // 当前显示的已是重新下到的原图
    QByteArray m_raw;
    QPixmap    m_pm;
    QLabel      *m_canvas = nullptr;
    QScrollArea *m_scroll = nullptr;
    QPushButton *m_prevBtn = nullptr;
    QPushButton *m_nextBtn = nullptr;
    QPushButton *m_fitBtn  = nullptr;
    QPushButton *m_origBtn = nullptr;
};

void ChatPage::onMessageDoubleClicked(const QModelIndex &index) {
    if (!index.isValid()) return;

    QString content = index.data(MessageListModel::ContentRole).toString();

    // 1. 多图消息：先判断双击落在哪一张图上（每张图都能单独打开）
    const QList<QPair<bool, QString>> imgs = extractImageInfos(content);
    if (!imgs.isEmpty() && m_bubbleDelegate && m_lastMsgPosValid) {
        const QRect itemRect = msgListView->visualRect(index);
        const int hit = m_bubbleDelegate->imageIndexAt(index, itemRect, m_lastMsgPos);
        if (hit >= 0 && hit < imgs.size()) {
            // 弹内置图片查看器（多图可左右切换；里面还有「浏览器打开」「另存为」）
            ChatImageViewer *viewer = new ChatImageViewer(imgs, hit, this);
            viewer->show();
            viewer->raise();
            viewer->activateWindow();
            return;
        }
    }

    // 2. 没点到图片（或不是图片消息）→ 走原来的逻辑
    QString mediaUrl;
    int mediaType = -1;
    if (extractMediaInfo(content, mediaUrl, mediaType)) {
        if (mediaType == 3) { // 图片
            QList<QPair<bool, QString>> one;
            one.append(qMakePair(QUrl(mediaUrl).isLocalFile() || QFile::exists(mediaUrl), mediaUrl));
            ChatImageViewer *viewer = new ChatImageViewer(one, 0, this);
            viewer->show();
            viewer->raise();
            viewer->activateWindow();
        } else {
            // 视频 / 语音：不下载，直接交给浏览器/系统播放器
            if (QFile::exists(mediaUrl))
                QDesktopServices::openUrl(QUrl::fromLocalFile(mediaUrl));
            else
                QDesktopServices::openUrl(QUrl(freshQqMediaUrl(mediaUrl)));
        }
        return;
    }

    // 处理文件卡片消息：有 url 直接浏览器打开（不下载），只有本地 path 才开本地文件
    if (content.contains("[file,") || content.contains("[f,")) {
        static const QRegularExpression fileTagRe(
            QStringLiteral("\\[(?:file|f),([^\\]]*)\\]"),
            QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch tm = fileTagRe.match(content);
        if (tm.hasMatch()) {
            const QString body = tm.captured(1);
            static const QRegularExpression urlRe(QStringLiteral("(?:^|,)\\s*url=([^,\\]]*)"));
            static const QRegularExpression pathRe(QStringLiteral("(?:^|,)\\s*path=([^,\\]]*)"));
            QString fileUrl;
            const auto um = urlRe.match(body);
            if (um.hasMatch()) fileUrl = um.captured(1).trimmed();
            if (!fileUrl.isEmpty()) {
                QDesktopServices::openUrl(QUrl(freshQqMediaUrl(fileUrl)));
                return;
            }
            QString filePath;
            const auto pm = pathRe.match(body);
            if (pm.hasMatch()) filePath = pm.captured(1).trimmed();
            if (!filePath.isEmpty() && QFile::exists(filePath)) {
                QDesktopServices::openUrl(QUrl::fromLocalFile(filePath));
                return;
            }
        }
    }


}
// 聊天输入框 Ctrl+V 粘图片：默认 QTextEdit 会把位图插成文档内嵌资源（pasted.png 这类假名），
// 发送时 onSendClicked 从 toHtml() 抠 <img src> 当路径用，假名发不出去。
// 所以先把剪贴板里的图落到真实文件，再按「加图片」按钮同一格式插 <img>。
static bool pasteClipboardImageInto(PlaceholderTextEdit *edit)
{
    if (!edit) return false;
    const QClipboard *cb = QApplication::clipboard();
    if (!cb) return false;
    const QMimeData *md = cb->mimeData();
    if (!md) return false;

    QStringList paths;
    // ① 复制的本地图片文件（资源管理器 / 图片查看器里 Ctrl+C）
    if (md->hasUrls()) {
        static const QStringList kImgExts = {
            "png", "jpg", "jpeg", "bmp", "webp", "gif", "ico", "jxr"
        };
        const QList<QUrl> urls = md->urls();
        for (const QUrl &u : urls) {
            if (!u.isLocalFile()) continue;
            const QString p = u.toLocalFile();
            if (!QFileInfo(p).isFile()) continue;
            const QString ext = QFileInfo(p).suffix().toLower();
            if (kImgExts.contains(ext)) paths << p;
        }
    }
    // ② 剪贴板位图（QQ/微信截图、系统截图）：只在没带文本时接管，
    //    免得把一段带图富文本整个变成一张图
    if (paths.isEmpty() && md->hasImage()
        && (!md->hasText() || md->text().trimmed().isEmpty())) {
        QImage img = qvariant_cast<QImage>(md->imageData());
        if (img.isNull()) img = cb->image();
        if (!img.isNull()) {
            QByteArray png;
            QBuffer buf(&png);
            buf.open(QIODevice::WriteOnly);
            if (img.save(&buf, "PNG")) {
                const QString md5 = QString::fromLatin1(
                            QCryptographicHash::hash(png, QCryptographicHash::Md5).toHex());
                const QString dirPath = QStringLiteral("tmp/聊天室粘贴");
                QDir().mkpath(dirPath);
                const QString filePath = dirPath + QLatin1Char('/') + md5 + QStringLiteral(".png");
                if (!QFile::exists(filePath)) {
                    QFile f(filePath);
                    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        f.write(png);
                        f.close();
                    }
                }
                if (QFile::exists(filePath))
                    paths << QFileInfo(filePath).absoluteFilePath();
            }
        }
    }

    if (paths.isEmpty()) return false;
    for (const QString &p : std::as_const(paths)) {
        QTextCursor cursor = edit->textCursor();
        cursor.insertHtml(QStringLiteral("<img src=\"%1\" width=\"64\" alt=\"本地图片\" />")
                          .arg(QDir::toNativeSeparators(p)));
    }
    return true;
}

bool ChatPage::eventFilter(QObject *obj, QEvent *event) {
    // 消息列表：记住双击位置（QListView::doubleClicked 不带坐标）
    if (msgListView && obj == msgListView->viewport()) {
        if (event->type() == QEvent::MouseButtonDblClick) {
            m_lastMsgPos = static_cast<QMouseEvent *>(event)->pos();
            m_lastMsgPosValid = true;
        }
        return QWidget::eventFilter(obj, event);
    }

    if (obj == inputEdit && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent*>(event);
        // Ctrl+V：剪贴板是图片 → 落盘后按「加图片」格式插入（否则插成假资源名发不出去）
        if (keyEvent->key() == Qt::Key_V
            && (keyEvent->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier) {
            if (pasteClipboardImageInto(inputEdit)) return true;
            // 纯文本粘贴：清掉孤立代理项 / 双向控制符 / C1 乱码控制符，统一换行后按纯文本插入
            const QMimeData *md = QApplication::clipboard()->mimeData();
            if (md && md->hasText()) {
                QString t = md->text();
                t.replace(QLatin1String("\r\n"), QLatin1String("\n"));
                t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
                t.replace(QChar(0x2028), QLatin1Char('\n'));
                t.replace(QChar(0x2029), QLatin1Char('\n'));
                t.replace(QChar(0x0085), QLatin1Char('\n'));
                inputEdit->insertPlainText(cleanChatDisplayText(t, true));
                return true;
            }
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (keyEvent->modifiers() == Qt::ControlModifier) {
                onSendClicked();
                return true;
            } else {
                return false;
            }
        }
    }

    return QWidget::eventFilter(obj, event);
}
// ---------- 「查看群信息」弹窗用：把两个接口的响应整成可读文本 ----------

// Get() 失败时会把网络错误拼在响应末尾，弹窗前先切掉
static QString trimNetworkErrorTail(const QString &rsp)
{
    QString body = rsp;
    const int nlPos = body.indexOf("\n[Network Error");
    if (nlPos >= 0) body = body.left(nlPos);
    return body;
}

// get_groups_info（api2.cpp:1094，GET /v2/groups/{group_openid}/info）
// 返回：{"group_openid","group_name","group_finger_memo","group_class_text","group_tags":[…],
//        "group_member_num","owner_openid","owner_union_openid"}
// ⚠ owner_openid 是群主在本机器人下的 openid（不同机器人对同一个人取值不同）；
//    owner_union_openid 跨应用稳定。
static QString formatGroupInfoRsp(const QString &rsp)
{
    const QString body = trimNetworkErrorTail(rsp);
    QJsonParseError pe{};
    QJsonDocument doc = QJsonDocument::fromJson(body.trimmed().toUtf8(), &pe);
    if (!doc.isObject())
        return QString("群资料：接口返回（非JSON）\n%1").arg(body.trimmed());

    const QJsonObject o = doc.object();
    const int code = o.value("code").toInt(0);   // 成功一般没有 code 字段
    if (code != 0)
        return QString("群资料：接口返回错误 code=%1 %2")
                .arg(code).arg(o.value("message").toString());
    if (!o.contains("group_name") && !o.contains("group_member_num"))
        return QString("群资料：接口返回\n%1")
                .arg(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)).trimmed());

    QStringList tags;
    const QJsonArray arr = o.value("group_tags").toArray();
    for (const QJsonValue &v : arr) {
        const QString tag = v.toString().trimmed();
        if (!tag.isEmpty() && !tags.contains(tag)) tags << tag;
    }

    const QString name = o.value("group_name").toString();
    const QString memo = o.value("group_finger_memo").toString();
    const QString cls  = o.value("group_class_text").toString();
    const int     num  = o.value("group_member_num").toInt(0);
    const QString owner   = o.value("owner_openid").toString();
    const QString ownerUn = o.value("owner_union_openid").toString();

    QString t = "群资料：\n";
    t += QString("　　群名称：%1\n").arg(name.isEmpty() ? QString("未知") : name);
    t += QString("　　群人数：%1\n").arg(num > 0 ? QString::number(num) : QString("未知"));
    t += QString("　　群分类：%1\n").arg(cls.isEmpty()  ? QString("无") : cls);
    t += QString("　　群简介：%1\n").arg(memo.isEmpty() ? QString("无") : memo);
    t += QString("　　群标签：%1\n").arg(tags.isEmpty()  ? QString("无") : tags.join("、"));
    t += QString("　　群主 OpenID：%1\n").arg(owner.isEmpty()   ? QString("未知") : owner);
    t += QString("　　群主 UnionOpenID：%1").arg(ownerUn.isEmpty() ? QString("未知") : ownerUn);
    return t;
}

// get_groups_bot_state（api2.cpp:1098，GET /v2/groups/{group_openid}/bot_state）
static QString formatGroupBotStateRsp(const QString &rsp)
{
    const QString body = trimNetworkErrorTail(rsp);
    QJsonParseError pe{};
    QJsonDocument doc = QJsonDocument::fromJson(body.trimmed().toUtf8(), &pe);
    if (!doc.isObject())
        return QString("机器人状态：接口返回（非JSON）\n%1").arg(body.trimmed());

    const QJsonObject obj = doc.object();
    const int code = obj.value("code").toInt(0);
    if (code != 0)
        return QString("机器人状态：接口返回错误 code=%1 %2")
                .arg(code).arg(obj.value("message").toString());

    const bool hasKnown = obj.contains("member_openid") || obj.contains("joined_at")
            || obj.contains("member_role") || obj.contains("recv_msg_setting")
            || obj.contains("allow_proactive_msg");
    if (!hasKnown)
        return QString("机器人状态：接口返回\n%1")
                .arg(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Indented)).trimmed());

    QString openid   = obj.value("member_openid").toString();
    QString joinedAt = obj.value("joined_at").toString();
    QString role     = obj.value("member_role").toString();
    QString recv     = obj.value("recv_msg_setting").toString();

    if (role == "owner")        role = "群主";
    else if (role == "admin")   role = "管理员";
    else if (role == "member")  role = "普通成员";
    else if (role.isEmpty())    role = "未知";

    if (recv == "all")                       recv = "全部消息";
    else if (recv == "only_mention")         recv = "仅被艾特时";
    else if (recv == "mention_and_context")  recv = "被艾特及上下文";
    else if (recv.isEmpty())                 recv = "未知";

    const QString proactive = obj.contains("allow_proactive_msg")
            ? (obj.value("allow_proactive_msg").toBool() ? QString("允许") : QString("不允许"))
            : QString("未知");

    return QString("机器人状态：\n"
                   "　　机器人 OpenID：%1\n　　入群时间：%2\n"
                   "　　机器人身份：%3\n　　主动推送：%4\n　　接收消息：%5")
            .arg(openid.isEmpty()   ? QString("未知") : openid,
                 joinedAt.isEmpty() ? QString("未知") : joinedAt,
                 role, proactive, recv);
}

// 本地群开关：数据源与群里发「本群状态」完全一样（g_botdb → GroupRecord2.bitmap）。
// ⚠ 位语义不统一：入群提示 / 退群提示 / AI拟人 是 0=开（见 global.cpp 的开关指令），
//    所以统一翻成「开/关」措辞，别按位直接显示，容易看反。
static QString formatGroupStateSwitches(int appid, const QString &groupId)
{
    auto git = g_botdb.find(appid);
    GroupRecord2 gr;
    if (git == g_botdb.end() || !git.value() || !git.value()->getGroupInfo(groupId, gr))
        return "群状态开关：本地没有该群记录（机器人可能刚进群、还没收到过消息）";

    const uint32_t bm = gr.bitmap;
    auto sw = [](bool on) {
        return on ? QStringLiteral("✅ 开") : QStringLiteral("❌ 关");
    };
    int tuoguan = 0;   // 代管人数：qid[20] 里非 0 的槽位
    for (int i = 0; i < 20; ++i)
        if (gr.qid[i]) ++tuoguan;

    QString t = QString("群状态开关（bitmap=%1）：\n")
                    .arg(QString::number(bm, 16).toUpper().rightJustified(4, QLatin1Char('0')));
    t += QString("　　入群提示：%1\n").arg(sw(!(bm & BIT_ruqun)));
    t += QString("　　退群提示：%1\n").arg(sw(!(bm & BIT_tuiqun)));
    t += QString("　　刷屏检测：%1\n").arg(sw(bm & BIT_SHUA_P));
    t += QString("　　AI 拟人：%1\n").arg(sw(!(bm & BIT_Ainiren)));
    t += QString("　　AI 白名单：%1\n")
             .arg((bm & BIT_AI_BAI) ? QStringLiteral("✅ 在白名单")
                                    : QStringLiteral("❌ 不在白名单"));
    t += QString("　　入群验证：%1\n").arg(sw(bm & BIT_RUQUN_YZ));
    t += QString("　　入群申请提示：%1\n").arg(sw(bm & BIT_AUTO_JOJN_KG));
    t += QString("　　自动同意加群：%1（代管 %2/20）\n")
             .arg(sw(bm & BIT_AUTO_JOJN)).arg(tuoguan);
    t += QString("　　违禁词检测：%1\n").arg(sw(bm & BIT_PUNISH));
    // 自动撤回：每群自定义百分比优先；否则两位挡位（0=未设 1=全部 2=75% 3=50%）
    const int rcPct = recallCustomPercent(bm);
    const int reclv = recallLevelFromBitmap(bm);
    const int rcShow = rcPct > 0 ? qMin(rcPct, 100)
                                 : (reclv > 0 ? recallLevelPercent(reclv) : 0);
    t += QString("　　自动撤回：%1").arg(
             rcShow > 0 ? QString("✅ %1%").arg(rcShow)
                        : QStringLiteral("❌ 关"));
    return t;
}

void ChatPage::showContactListContextMenu(const QPoint &pos)
{
    if(isGroupMode!=0 && isGroupMode!=1) return;
    QPoint globalPos = contactList->mapToGlobal(pos);
    QMenu menu;
    QModelIndex index = contactList->indexAt(pos);
    if (index.isValid()) {

        // 列表项里存的数据：UserRole = appid，UserRole+1 = 群id，UserRole+3 = 显示名
        const QString id    = index.data(Qt::UserRole + 1).toString();
        const int     appid = index.data(Qt::UserRole).toInt();
        QString groupName   = index.data(Qt::UserRole + 3).toString();
        if (groupName.isEmpty()) groupName = id;

        QAction *sztx = menu.addAction("设置群头像");
        QAction *qkxx = menu.addAction("查看群信息");
        QAction *qkgg = menu.addAction("查看群公告");

        // 「从全量群删除」只在群里确实存在全量群记录时才给（普通群列表里的群也可能同时在）
        bool inAllGroups = false;
        {
            QMutexLocker locker(&m_GMutex);
            inAllGroups = 全量群.contains(id);
        }
        QAction *delAll = nullptr;
        if (inAllGroups) {
            menu.addSeparator();
            delAll = menu.addAction("从全量群删除");
        }

        // --- 查看群信息：群资料（get_groups_info）+ 机器人状态（get_groups_bot_state）并行取，凑齐再弹一个窗 ---
        connect(qkxx, &QAction::triggered, this, [this, id, appid, groupName]() {
            if (id.isEmpty()) {
                QMessageBox::warning(this, "错误", "未获取到群ID");
                return;
            }
            QQBotClient *client = m_botClients.value(appid, nullptr);
            if (!client) {
                QMessageBox::warning(this, "错误",
                                     QString("未找到 appid=%1 对应的机器人，无法查询群信息").arg(appid));
                return;
            }

            // 本地群开关（LMDB 读很快）在主线程先取好，回调线程不去碰库
            const QString stateText = formatGroupStateSwitches(appid, id);

            struct Collect {
                QMutex  mu;
                QString info;      // 群资料那段
                QString bot;       // 机器人状态那段
                int     pending = 2;
            };
            auto col = std::make_shared<Collect>();

            // 两个回调都在线程池 → 用 mu 判「谁是最后一个到的」，后到的负责弹窗
            auto store = [col](int which, const QString &v) -> bool {
                QMutexLocker lk(&col->mu);
                if (which == 0) col->info = v;
                else            col->bot  = v;
                return --col->pending == 0;
            };
            auto show = [col, id, appid, groupName, stateText]() {
                QString info, bot;
                {
                    QMutexLocker lk(&col->mu);
                    info = col->info;
                    bot  = col->bot;
                }
                const QString text =
                        QString("群名称：%1\n群ID：%2\n机器人：%3\n\n%4\n\n%5\n\n%6")
                            .arg(groupName, id, QString::number(appid), info, bot, stateText);

                QMetaObject::invokeMethod(qApp, [text]() {
                    QMessageBox box(QApplication::activeWindow());
                    box.setWindowTitle("群信息");
                    box.setIcon(QMessageBox::Information);
                    box.setTextFormat(Qt::PlainText);
                    box.setText(text);
                    // 群主 OpenID 是长串，允许选中复制
                    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
                    box.exec();
                });
            };

            client->get_groups_info(id, [store, show]
                                    (const QString &rsp, QNetworkReply::NetworkError) {
                if (store(0, formatGroupInfoRsp(rsp))) show();
            });
            client->get_groups_bot_state(id, [store, show]
                                         (const QString &rsp, QNetworkReply::NetworkError) {
                if (store(1, formatGroupBotStateRsp(rsp))) show();
            });
        });

        // --- 查看群公告：独立窗口，翻页/加载更多都在窗口里自己管
        //     接口 GET /v2/groups/{group_openid}/announces（仅白名单机器人，否则 code=11253） ---
        connect(qkgg, &QAction::triggered, this, [this, id, appid, groupName]() {
            if (id.isEmpty()) {
                QMessageBox::warning(this, "错误", "未获取到群ID");
                return;
            }
            QQBotClient *client = m_botClients.value(appid, nullptr);
            if (!client) {
                QMessageBox::warning(this, "错误",
                                     QString("未找到 appid=%1 对应的机器人，无法查询群公告").arg(appid));
                return;
            }
            GroupAnnounceDialog::showFor(client, id, groupName, this);
        });

        // --- 从全量群删除（只删本地记录，不会退群） ---
        if (delAll) {
            connect(delAll, &QAction::triggered, this, [this, id, groupName]() {
                if (id.isEmpty()) return;
                if (QMessageBox::question(this, "从全量群删除",
                                          QString("确定要把 %1 从「全量群」列表里删除吗？\n\n"
                                                  "只删除本地记录，不会让机器人退群。").arg(groupName),
                                          QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::No) != QMessageBox::Yes)
                    return;

                {
                    QMutexLocker locker(&m_GMutex);   // 写文件必须和哈希在同一把锁内
                    if (!全量群.contains(id)) return;
                    全量群.remove(id);
                    QFile file("data/全量群.hash");
                    if (file.open(QIODevice::WriteOnly)) {
                        QDataStream out(&file);
                        out.setVersion(QDataStream::Qt_5_15);
                        out << 全量群;   // 直接序列化整个 QHash
                        file.close();
                    }
                }

                // 正在看的就是这个群 → 顺手清空右侧会话
                if (currentContactId == id) {
                    currentContactId.clear();
                    msgModel->clear();
                }
                updateAllContactLists(isGroupMode);   // 刷新列表（模式不变）
            });
        }

        // --- 设置群头像逻辑 ---
        connect(sztx, &QAction::triggered, this, [this, id]() {
            if (id.isEmpty()) {
                QMessageBox::warning(this, "错误", "未获取到群ID");
                return;
            }

            QString fileName = QFileDialog::getOpenFileName(
                this, "选择群头像", "", "图片 (*.png *.jpg *.jpeg *.bmp *.gif)");
            if (fileName.isEmpty()) return;

            QPixmap pixmap(fileName);
            if (pixmap.isNull()) {
                QMessageBox::warning(this, "错误", "无法加载所选图片");
                return;
            }
            QPixmap scaled = pixmap.scaled(128, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation);

            QDir dir("avatars");
            if (!dir.exists()) {
                if (!dir.mkpath(".")) {
                    QMessageBox::warning(this, "错误", "无法创建 avatars 目录");
                    return;
                }
            }

            const QString avatarPath = avatarCachePath(id);
            if (!scaled.save(avatarPath, "PNG")) {
                QMessageBox::warning(this, "错误", "保存头像失败，请检查目录权限");
                return;
            }
            QMessageBox::information(this, "成功", "群头像已更新");


        });


    }
    menu.exec(globalPos);
}


void ChatPage::btnsetChecked()
{
    btnRecentChat->setChecked(false);
    btnChat->setChecked(false);
    btnGroupChat->setChecked(false);
    btnPrivateChat->setChecked(false);
    btnChannelChat->setChecked(false);
    btnChannelPrivate->setChecked(false);
    msgModel->clear();
    currentContactId.clear();
    resetHistoryCursor();   // 会话没了，往上翻的游标也一起清掉
    int mode=isGroupMode;
    isGroupMode=-1; //重置模式 防止其他代码动这个
    updateAllContactLists(mode);
    isGroupMode = mode;
}
QString getBotName(int appid);

void ChatPage::updateAllContactLists(int index)
{
    int bufferIdx=0;
    m_model->clear();
    seen.clear(); //过滤器
    s_wrapCache.clear(); //聊天记录缓存
    avatarCache.clear(); //头像缓存

    switch (index) {
    case 0: { // 全量群
        contactList->setUpdatesEnabled(false);
        QHash<QString,int> fullGroups;   // 先拷快照：循环里有 DB 读，避免长期持锁
        {
            QMutexLocker locker(&m_GMutex);
            fullGroups = 全量群;
        }

        // 按 appid 分组：同一个账号只查一次库。
        //   （以前是「每个群一条 SQL + 一次只读事务」，几千个群就是几千次 prepare/step/finalize，
        //     而且事务开着期间 flushCacheToDBUnlocked 直接 return，日志这段时间一条都不落盘。）
        QHash<int, QStringList> groupsByAppid;
        for (auto it = fullGroups.begin(); it != fullGroups.end(); ++it) {
            const int appid = it.value();
            if (m_currentBotIndex != -1) {
                if (appid != m_accounts[m_currentBotIndex]->appid_int) continue;
            }
            groupsByAppid[appid].append(it.key());
        }

        // 收集完再统一排序：QHash 遍历顺序是随机的，直接 append 会乱；
        // 全量列表应按「最新消息时间」倒序（无消息记录的排最后）。
        struct FullRow {
            int appid = 0;
            Contact c;
            QString time;      // 最新消息的 timestamp（yyyy-MM-dd hh:mm:ss，可直接字典序比）
        };
        QList<FullRow> fullRows;

        for (auto git = groupsByAppid.begin(); git != groupsByAppid.end(); ++git) {
            const int appid = git.key();
            const QString appidStr = QString::number(appid);

            // 一步拿全该账号下每个群的最新 seq（idx_logs_conv 覆盖索引，只读索引不读表）
            const auto perConv = g_logdb[1]->getLatestSeqPerConv(appidStr);
            QHash<QString, quint64> latestSeq;
            latestSeq.reserve(perConv.size());
            for (const auto &p : perConv) latestSeq.insert(p.first, p.second);

            // 只取「全量群列表里这些群」的 blob（该账号下可能还有别的会话，不去读它们）
            QList<LogDB::LogRef> refs;
            refs.reserve(git.value().size());
            for (const QString &gid : git.value()) {
                const quint64 s = latestSeq.value(gid, 0);
                if (s > 0) refs.append(LogDB::LogRef{appidStr, gid, s});
            }
            const QHash<quint64, Message> msgs = g_logdb[1]->getMessagesBySeqs(refs);

            // 顺手缓存最新消息里的 QQ 图床 rkey（签名过期图片就加载不了，见上面 rkey 注释）
            for (const Message &m : msgs) rememberQqRkeyFromMessage(m);

            for (const QString &gid : git.value()) {
                Contact c;
                c.id = gid;                                                  // 群id
                const Message msg = msgs.value(latestSeq.value(gid, 0));      // 没记录 = 默认空消息

                // 群名：优先用日志里的 Gname；机器人自己发的消息（core/api2.cpp 那条路径）
                //   Gname 是空的 —— 这时回落到 BotDB 的群记录，也就是 getOrUpdateUser
                //   回填 ev.groupname 用的同一份（有 1 个月刷新机制）。
                //   ⚠ 别改成「没了就往前扫日志」：旧 getLatestLog 就是这么扫满 5000 条的。
                QString gname = msg.Gname;
                if (gname.isEmpty() && g_botdb.contains(appid)) {
                    GroupRecord2 rec;
                    if (g_botdb[appid]->getGroupInfo(gid, rec)) gname = rec.name;
                }

                if (gname.isEmpty()) {
                    if (m_currentBotIndex == -1)
                        c.name = getBotName(appid) + ":" + gid;
                    else
                        c.name = gid;
                } else {
                    if (m_currentBotIndex == -1)
                        c.name = getBotName(appid) + ":" + gname;
                    else
                        c.name = gname;     // c 的和 msg无关
                }

                if (msg.name.isEmpty())
                    c.lastMsgTime = "无信息";      // 忽略
                else
                    c.lastMsgTime = msg.name + ":" + msg.msg;      // 忽略

                FullRow row;
                row.appid = appid;
                row.c = c;
                row.time = msg.timestamp;
                fullRows.append(row);
            }
        }

        // 同一 appid 内按最新消息时间倒序；多机器人时先按 appid 分组（与 sortModelByAppid 一致）。
        // 时间相同/无消息时按群 id 兜底，保证每次刷新顺序稳定（别让 QHash 顺序抖动）。
        std::sort(fullRows.begin(), fullRows.end(), [](const FullRow &a, const FullRow &b) {
            if (a.appid != b.appid) return a.appid < b.appid;
            if (a.time != b.time) {
                if (a.time.isEmpty()) return false;
                if (b.time.isEmpty()) return true;
                return a.time > b.time;      // 新的在前
            }
            return a.c.id < b.c.id;
        });
        for (const FullRow &row : std::as_const(fullRows))
            addDataToModel(row.appid, row.c, 0);

        sortModelByAppid();          // 全部机器人时按 appid 分组，别混着排
        contactList->setUpdatesEnabled(true);
        return;
    }
    case 1: bufferIdx=1;break;// 普通群
    case 2: bufferIdx=2;break;// 私聊
    case 3: bufferIdx=3;break;// 频道
    case 4: bufferIdx=4;break;// 频道私聊
    case 5:

        contactList->setUpdatesEnabled(false);
        for (auto it = 最近对话.begin(); it != 最近对话.end(); ++it) {
            int appid=0,type=0;
            parseFromId(it.value(),appid,type);

            if (m_currentBotIndex != -1) {
                if (appid != m_accounts[m_currentBotIndex]->appid_int) continue;
            }
            Contact c;
            c.id = it.key();
            if(type==2 || type==0){
                if(m_botClients.contains(appid)){
                    MessageEvent ev;
                    ev.appid = appid;
                    ev.type = type;

                    ev.groupId =c.id;
                    ev.user = c.id;

                    g_botdb[appid]->getOrUpdateUser(m_botClients[appid],ev,true);

                    if(type==0)
                        c.name = ev.groupname;       // 没有 name，就用 key
                    else
                        c.name = ev.nickname;

                }
            }

            if(c.name.isEmpty()) c.name=c.id;
            if (m_currentBotIndex == -1)
                c.name =getBotName(appid)+":"+ c.name;

            c.lastMsgTime = "无信息";      // 忽略
            addDataToModel(appid, c,type);

        }
        sortModelByAppid();          // 最近会话同样按 appid 分组
        contactList->setUpdatesEnabled(true);

        return;
    default:
        return;
    }
    int type=0;

    const QStringList list = g_logdb[bufferIdx]->getLatestKeys(10000);
    QSet<QPair<int, QString>> seen;
    QMap<int, QSet<QString>> appidGroups;   // appid -> 去重后的群ID集合
    contactList->setUpdatesEnabled(false);

    // 先纯内存解析 + 每个会话只留最新一条，再一次性批量取 blob。
    //   以前是「每个会话一条 SQL」还套着只读事务；现在总共 2 条 SQL，
    //   而且不开事务 → flushCacheToDBUnlocked 不会被挡住，日志照常落盘。
    QList<LogDB::LogRef> refs;
    refs.reserve(list.size());
    QHash<quint64, QPair<int, QString>> refMeta;   // seq -> (appid, conv)，组装 Contact 时用
    for (const QString &keyStr : list) {

        QStringList parts = keyStr.split(':');
        if (parts.size() != 3) continue;

        bool ok;
        int appid = parts[1].toInt(&ok);
        if (!ok) continue;

        QString groupId = parts[2];

        uint64_t seq = parts[0].toULongLong(&ok);
        if (!ok) continue;

        if (m_currentBotIndex != -1) {
            if (appid != m_accounts[m_currentBotIndex]->appid_int) continue;
        }

        QPair<int, QString> key(appid, groupId);
        if (seen.contains(key)) continue;  // 每个群组只取最新一条

        seen.insert(key);
        if(bufferIdx==1)
            appidGroups[appid].insert(groupId);   // 自动去重

        refs.append(LogDB::LogRef{QString::number(appid), groupId, seq});
        refMeta.insert(seq, key);
    }

    const QHash<quint64, Message> msgs = g_logdb[bufferIdx]->getMessagesBySeqs(refs);

    // 每次加载聊天记录都缓存一下最新的 QQ 图床 rkey（签名 10 分钟过期，见上面 rkey 注释）
    for (const Message &m : msgs) rememberQqRkeyFromMessage(m);

    for (const auto &r : refs) {
        const int appid = refMeta.value(r.seq).first;
        const QString &groupId = r.conv;
        const Message msg = msgs.value(r.seq);

        Contact c;
        c.id = groupId;

        if (bufferIdx == 3 || bufferIdx == 4) {
            c.name = msg.name;           // 发送人昵称
            if (!c.id.isEmpty()) {
                downloadAvatarIfNeeded(appid, c.id);
            }
            c.lastMsgTime = msg.msg;     // 最新消息内容
        } else {
            // 群名：日志里的 Gname 为空时回落到 BotDB 群记录（机器人自己发的消息 Gname 是空的）
            QString gname = msg.Gname;
            if (gname.isEmpty() && bufferIdx == 1 && g_botdb.contains(appid)) {
                GroupRecord2 rec;
                if (g_botdb[appid]->getGroupInfo(groupId, rec)) gname = rec.name;
            }
            c.name = gname;
            if(msg.msg.isEmpty())
                c.lastMsgTime =  "BOT: " + msg.direction;
            else
                c.lastMsgTime = msg.name + ": " + msg.msg;
        }

        if (c.name.isEmpty()) {
            c.name = c.id;
        }
        if (m_currentBotIndex == -1)
            c.name = getBotName(appid)+":"+c.name;

        addDataToModel(appid, c, bufferIdx - 1);

    }

    sortModelByAppid();              // 普通群/私聊/频道：按 appid 分组
    contactList->setUpdatesEnabled(true);




    if(bufferIdx==1){
        uint32_t nowMin = BotDB::nowMinutes();   // 获取当前分钟数
        for (auto it = appidGroups.begin(); it != appidGroups.end(); ++it) {
            int appid = it.key();
            const QSet<QString>& groupSet = it.value();
            if (groupSet.isEmpty()) continue;

            // 转换为 QList
            QList<QString> groupIdList = groupSet.values();

            // 检查是否有对应的 BotDB 实例
            if (g_botdb.contains(appid)) {
                g_botdb[appid]->batchAddGroups(groupIdList, nowMin);
            } else {
                qWarning() << "未找到 appid" << appid << "对应的 BotDB 实例，跳过群组批量添加";
            }
        }
    }
}

void ChatPage::addDataToModel(int appid, const Contact& c, int type)
{
    QStandardItem *item = new QStandardItem();

    // 存储基础数据
    item->setData(appid, Qt::UserRole);
    item->setData(c.id, Qt::UserRole + 1);
    item->setData(type, Qt::UserRole + 2);
    item->setData(c.name, Qt::UserRole + 3);
    item->setData(c.lastMsgTime, Qt::UserRole + 4);

    // --- 预先生成并缓存头像（把原来 Widget 里的逻辑挪过来！） ---
    QPixmap avatarPix;
    const QString avatarPath = avatarCachePath(c.id);
    if (QFile::exists(avatarPath)) {
        QPixmap original(avatarPath);
        if (!original.isNull()) {
            // 40px 源（列表里画到 34px），高 DPI 下比原来 32px 干净
            const int kAvatarPx = 40;
            const int kAvatarRadius = 11;        // 圆角方块，不再是正圆
            QPixmap rounded(kAvatarPx, kAvatarPx);
            rounded.fill(Qt::transparent);
            QPainter p(&rounded);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath path;
            path.addRoundedRect(QRectF(0, 0, kAvatarPx, kAvatarPx), kAvatarRadius, kAvatarRadius);
            p.setClipPath(path);
            QPixmap scaled = original.scaled(kAvatarPx, kAvatarPx, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            int x = (scaled.width() - kAvatarPx) / 2;
            int y = (scaled.height() - kAvatarPx) / 2;
            QPixmap cropped = scaled.copy(x, y, kAvatarPx, kAvatarPx);
            p.drawPixmap(0, 0, cropped);
            p.end();
            avatarPix = rounded;
        }
    }

    // 回退备用信息（没有头像图时，委托里画圆角色块 + 首字）
    // 原来用 fromHsl(hash%360, 200, 150)：饱和度拉满，红黄绿紫一片刺眼。
    // 换成一组低饱和的莫兰迪色，跟米色主题合得来。
    static const QColor kFallbackPalette[] = {
        QColor(0xE0A276), QColor(0xC99AA6), QColor("#8FB4A6"),
        QColor("#9AA9CB"), QColor("#7FA6BE"), QColor("#C3B183"),
        QColor("#AE93B6"), QColor("#8CA787"),
    };
    const int paletteCount = int(sizeof(kFallbackPalette) / sizeof(kFallbackPalette[0]));
    QColor fallbackColor = kFallbackPalette[int(qHash(c.name) % uint(paletteCount))];
    QString fallbackText = c.name.isEmpty() ? "?" : c.name.left(1);

    // 保存图片、颜色和备用文字到 Model
    item->setData(avatarPix, Qt::UserRole + 5);
    item->setData(fallbackColor, Qt::UserRole + 6);
    item->setData(fallbackText, Qt::UserRole + 7);


    m_model->appendRow(item);
}

void ChatPage::sortModelByAppid()
{
    if (m_model->rowCount() < 2) return;

    m_model->setSortRole(Qt::UserRole);     // 按 appid（存的就是 Qt::UserRole）
    const QSignalBlocker blocker(contactList);
    m_model->sort(0, Qt::AscendingOrder);   // Qt 内部是稳定排序，同 appid 相对次序不变
}

void ChatPage::addContact(int type, const MessageEvent &ev,const QString &name)
{
    // 新收到的消息带的 rkey 最新：rkey 全机器人通用，不管哪个群收到的都存一下，
    // 这样别的群的历史图片链接下载时也能换上新签名（⚠ 本函数在收消息线程被调用，内部有锁）
    if (ev.msg.contains(QLatin1String("rkey="))) {
        Message rm;
        rm.msg = ev.msg;
        rm.timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss");
        rememberQqRkeyFromMessage(rm);
    }

    if (isGroupMode == type || type==0) {
        if (m_currentBotIndex != -1) {
            if (m_appid != ev.appid) return;
        }
        if(ev.groupId==currentContactId)
        {
            m_msgid = ev.msgId;
            if(存在)
            {
                QMetaObject::invokeMethod(this, [=]() {
                    addMessage(Message(ev.user,ev.msg,false, QDateTime::currentDateTime().toString("hh:mm:ss"),name.isEmpty() ? ev.user : name,ev.replyTo,ev.msgId));
                });
            }

        }
        if(type==0)
        {
            // 写文件必须和哈希在同一把锁内，否则并发插入会把旧内容覆盖回去
            QMutexLocker locker(&m_GMutex);
            if(全量群.contains(ev.groupId)) return;
            全量群.insert(ev.groupId,ev.appid);
            QFile file("data/全量群.hash");
            if (file.open(QIODevice::WriteOnly)) {
                QDataStream out(&file);
                out.setVersion(QDataStream::Qt_5_15);
                out << 全量群;   // 直接序列化整个 QHash
                file.close();
            }
        }else{
            QPair<int, QString> key(ev.appid, ev.groupId);
            if (seen.contains(key)) return;  // 已存在，不重复添加
            seen.insert(key);
        }
        if(!存在)  return;

        Contact c;
        c.id = ev.groupId;                     // 这个 id 将用作头像文件名和 URL 中的 openid


        if(ev.nickname.isEmpty())
            c.lastMsgTime = ev.msg;
        else
            c.lastMsgTime = ev.nickname+": "+ev.msg;
        if(type==3){
            c.name = ev.nickname.isEmpty() ? ev.user : ev.nickname;
            if (!c.id.isEmpty()) {
                downloadAvatarIfNeeded(ev.appid,c.id);
            }
        }else
        {
            c.name = ev.groupname;
        }
        if(c.name.isEmpty())
        {
            c.name=c.id;
        }
        if(type!=0)type--;
        QMetaObject::invokeMethod(this, [=]() {
            addDataToModel(ev.appid,c,type);
        });


    }
}

void ChatPage::showMessageContextMenu(const QPoint &pos)
{
    QModelIndex index = msgListView->indexAt(pos);
    if (!index.isValid()) return;

    QMenu menu(this);
    QAction *at = menu.addAction("艾特他");
    QAction *hf = menu.addAction("回复");
    QAction *ch = menu.addAction("撤回");
    QAction *jy = menu.addAction("禁言");
    QAction *sc = menu.addAction("删除信息");
    QAction *copyTextAction = menu.addAction("复制文本");
    QAction *copyAllAction = menu.addAction("复制全部内容");
    menu.addSeparator();
    QAction *tc = menu.addAction("踢出");

    QAction *selectedAction = menu.exec(msgListView->viewport()->mapToGlobal(pos));
    if (selectedAction == copyTextAction) {
        QString content = index.data(MessageListModel::ContentRole).toString();
        QApplication::clipboard()->setText(content);
        QToolTip::showText(QCursor::pos(), "已复制文本", this);
    } else if (selectedAction == copyAllAction) {
        QString sender = index.data(MessageListModel::SenderRole).toString();
        QDateTime ts = index.data(MessageListModel::TimestampRole).toDateTime();
        QString content = index.data(MessageListModel::ContentRole).toString();
        QString fullMsg = QString("%1 %2: %3").arg(ts.toString("hh:mm"),sender,content);
        QApplication::clipboard()->setText(fullMsg);
        QToolTip::showText(QCursor::pos(), "已复制完整消息", this);
   } else if (selectedAction == at) {
        QString content = index.data(MessageListModel::SenderRole).toString();
        QString text = inputEdit->toPlainText().trimmed();
        inputEdit->setPlainText("<@"+content+">"+text);

   } else if (selectedAction == hf) {
        QString content = index.data(MessageListModel::hf).toString();
        QString text = inputEdit->toPlainText().trimmed();
        inputEdit->setPlainText(cleanChatDisplayText(content, true)+text);


   } else if (selectedAction == ch) {
       if (m_botClients.contains(m_appid)) {
            QString ch = index.data(MessageListModel::ch).toString();
            if(ch.isEmpty())
            {
                QMessageBox::warning(this,"撤回失败","撤回失败，撤回id为空 请确定是机器人发送的 或已经撤回过了");
                return;
            }
            QQBotClient *c= m_botClients[m_appid];
            QString res = c->delete_messages(m_type,currentContactId,ch);
            if(!res.contains("mes"))
                msgModel->set_ch(index);
            else
                QMessageBox::warning(this,"撤回失败",res);
       }
   } else if (selectedAction == sc) {
       msgModel->set_sh(index);
   }else if (selectedAction == tc) {
       QString content = index.data(MessageListModel::SenderRole).toString();
       if (content.isEmpty()) {
           QMessageBox::warning(this, "移出失败", "被移出人id为空");
           return;
       }

       if (m_botClients.contains(m_appid)) {
           bool ok = false;
           int seconds = QInputDialog::getInt(this,
                                              "确认踢出",
                                              "确认踢出 输入1 确认",
                                              1,    // 默认值
                                              0,     // 最小值
                                              86400, // 最大值（可调整）
                                              1,     // 步长
                                              &ok);
           if (!ok || seconds!=1) {
               return;
           }
           QQBotClient* c = m_botClients[m_appid];
           c->del_members(currentContactId, content, false,
                                          [](const QString& rsp, auto) {

                                           QMetaObject::invokeMethod(qApp,[rsp](){
                                                if (rsp.contains("success"))
                                                   QMessageBox::warning(nullptr, "移出成功", "移出成功");
                                                else
                                                   QMessageBox::warning(nullptr, "移出失败", "移出失败 返回:" + rsp);
                                           }) ;

                                        });
       }
   }else if (selectedAction == jy) {
       QString content = index.data(MessageListModel::SenderRole).toString();
       if (content.isEmpty()) {
           QMessageBox::warning(this, "禁言失败", "被禁言人id为空");
           return;
       }

       if (m_botClients.contains(m_appid)) {

           bool ok = false;
           int seconds = QInputDialog::getInt(this,
                                              "禁言设置",
                                              "请输入禁言秒数（0表示解除禁言）：",
                                              60,    // 默认值
                                              0,     // 最小值
                                              86400, // 最大值（可调整）
                                              1,     // 步长
                                              &ok);
           if (!ok) {
               return;
           }

           QQBotClient* c = m_botClients[m_appid];
           c->setGroupRestrictChatSetting(currentContactId, content, seconds,
                                          [](const QString& rsp, auto) {
                                            QMetaObject::invokeMethod(qApp,[rsp](){
                                              if (rsp == "{}")
                                                  QMessageBox::warning(nullptr, "禁言结果", "禁言成功");
                                              else
                                                  QMessageBox::warning(nullptr, "禁言结果", "禁言失败 返回:" + rsp);
                                            }) ;
                                          });
       }
   }
}


void ChatPage::onChatClicked()
{
    isGroupMode = 0;
    btnsetChecked();
    btnChat->setChecked(true);
}

void ChatPage::onGroupChatClicked()
{
    isGroupMode = 1;
    btnsetChecked();
    btnGroupChat->setChecked(true);
}

void ChatPage::onPrivateChatClicked()
{
    isGroupMode = 3;
    btnsetChecked();
    btnPrivateChat->setChecked(true);
}

void ChatPage::onChannelChatClicked()
{
    isGroupMode = 2;
    btnsetChecked();
    btnChannelChat->setChecked(true);
}

void ChatPage::onChannelPrivateClicked()
{
    isGroupMode = 4;
    btnsetChecked();
    btnChannelPrivate->setChecked(true);
}

// ===================== 新建聊天 =====================
// 左边那列「最近」下面的加号：手填 机器人 / 类型 / id，
// 创建后写进 data/最近对话.hash → 切到「最近」→ 列表里选中并打开这个会话。
// 类型编号 == 发送接口 get_url() 的 type（也是最近列表里存的那份）：
//   0 群聊 / 1 频道 / 2 私聊 / 3 频道私聊
void ChatPage::showNewChatDialog()
{
    if (m_accounts.isEmpty()) {
        QMessageBox::information(this, "新建聊天", "还没有可用的机器人账号，请先登录一个机器人。");
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle("新建聊天");
    dlg.setModal(true);
    dlg.setMinimumWidth(400);

    ThemeColors::applyTo(&dlg, QString::fromUtf8(R"(
        QDialog {
            background: #F7EFE5;
        }
        QLabel {
            background: transparent;
            color: #344054;
            font-size: 13px;
        }
        QLabel#newChatHint {
            color: #8A94A6;
            font-size: 12px;
        }
        QComboBox, QLineEdit {
            background: #FFFCF8;
            border: 1px solid #E6D4C0;
            border-radius: 8px;
            padding: 6px 9px;
            min-height: 20px;
            color: #17202A;
        }
        QComboBox:focus, QLineEdit:focus {
            border: 1px solid #FFB066;
            background: #FFFFFF;
        }
        QComboBox::drop-down {
            border: none;
            width: 18px;
        }
        QComboBox QAbstractItemView {
            background: #FFFFFF;
            border: 1px solid #E6D4C0;
            outline: none;
            selection-background-color: #FFF0DE;
            selection-color: #17202A;
        }
        QPushButton#newChatOk {
            background: #FF7F32;
            color: #FFFFFF;
            border: none;
            border-radius: 8px;
            padding: 7px 20px;
            font-weight: 700;
        }
        QPushButton#newChatOk:hover {
            background: #FF9552;
        }
        QPushButton#newChatCancel {
            background: #FFF9F2;
            color: #344054;
            border: 1px solid #E6D4C0;
            border-radius: 8px;
            padding: 7px 20px;
        }
        QPushButton#newChatCancel:hover {
            background: #FFF0DE;
        }
    )"));

    QVBoxLayout *lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(18, 16, 18, 14);
    lay->setSpacing(12);

    QFormLayout *form = new QFormLayout;
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(10);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);

    // 机器人：把已登录的账号都列出来；当前若按某个机器人筛选，默认就选它
    QComboBox *comboBot = new QComboBox(&dlg);
    for (const auto &acc : std::as_const(m_accounts)) {
        if (!acc) continue;
        const QString nick = acc->nickname.isEmpty() ? acc->appid : acc->nickname;
        comboBot->addItem(QString("%1 (%2)").arg(nick).arg(acc->appid_int), acc->appid_int);
        if (m_currentBotIndex >= 0 && m_currentBotIndex < m_accounts.size()
            && m_accounts[m_currentBotIndex] == acc) {
            comboBot->setCurrentIndex(comboBot->count() - 1);
        }
    }

    QComboBox *comboType = new QComboBox(&dlg);
    comboType->addItem("群聊", 0);
    comboType->addItem("频道", 1);
    comboType->addItem("私聊", 2);
    comboType->addItem("频道私聊", 3);

    QLabel *labelId = new QLabel("群 id", &dlg);
    QLineEdit *editId = new QLineEdit(&dlg);

    form->addRow("机器人", comboBot);
    form->addRow("类型", comboType);
    form->addRow(labelId, editId);
    lay->addLayout(form);

    // id 的提示跟着类型走
    auto syncIdHint = [editId, labelId](int idx) {
        switch (idx) {
        case 0:  labelId->setText("群 id");        editId->setPlaceholderText("群 openid");        break;
        case 1:  labelId->setText("频道 id");      editId->setPlaceholderText("频道 id");          break;
        case 2:  labelId->setText("好友 id");      editId->setPlaceholderText("好友 openid");      break;
        default: labelId->setText("频道私聊 id");  editId->setPlaceholderText("频道私聊 openid");  break;
        }
    };
    connect(comboType, QOverload<int>::of(&QComboBox::currentIndexChanged), &dlg, syncIdHint);
    syncIdHint(comboType->currentIndex());

    QLabel *hint = new QLabel("创建后会自动跳到「最近」并打开这个会话。", &dlg);
    hint->setObjectName("newChatHint");
    lay->addWidget(hint);

    QPushButton *btnCancel = new QPushButton("取消", &dlg);
    btnCancel->setObjectName("newChatCancel");
    QPushButton *btnOk = new QPushButton("创建", &dlg);
    btnOk->setObjectName("newChatOk");
    btnOk->setDefault(true);

    QHBoxLayout *btnRow = new QHBoxLayout;
    btnRow->addStretch();
    btnRow->addWidget(btnCancel);
    btnRow->addWidget(btnOk);
    lay->addLayout(btnRow);

    int pickedAppid = 0;
    int pickedType  = 0;
    QString pickedId;
    bool created = false;

    connect(btnCancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(btnOk, &QPushButton::clicked, &dlg, [&]() {
        const QString id = editId->text().trimmed();
        if (id.isEmpty()) {
            QMessageBox::warning(&dlg, "新建聊天", "请填写会话 id");
            editId->setFocus();
            return;
        }
        if (comboBot->currentIndex() < 0) {
            QMessageBox::warning(&dlg, "新建聊天", "请选择机器人");
            return;
        }
        pickedAppid = comboBot->currentData().toInt();
        pickedType  = comboType->currentData().toInt();
        pickedId    = id;
        created     = true;
        dlg.accept();
    });

    if (dlg.exec() != QDialog::Accepted || !created) return;

    // 1) 写进「最近」（值 = appid << 32 | 类型，和列表/发送用的是同一份编码）
    {
        最近对话.insert(pickedId, mergeToId(pickedAppid, pickedType));
        QFile file("data/最近对话.hash");
        if (file.open(QIODevice::WriteOnly)) {
            QDataStream out(&file);
            out.setVersion(QDataStream::Qt_5_15);
            out << 最近对话;
            file.close();
        }
    }

    // 2) 跳到「最近」并重建列表
    isGroupMode = 5;
    btnsetChecked();
    btnRecentChat->setChecked(true);

    // 3) 在列表里把这条选中（列表按 appid 分组排过序，所以按 appid + id 找）
    for (int r = 0; r < m_model->rowCount(); ++r) {
        const QModelIndex idx = m_model->index(r, 0);
        if (idx.data(Qt::UserRole).toInt() == pickedAppid
            && idx.data(Qt::UserRole + 1).toString() == pickedId) {
            contactList->setCurrentIndex(idx);
            contactList->scrollTo(idx);
            break;
        }
    }

    // 4) 打开这个会话（「最近」模式下 loadChatHistory 用 type+1 当下标，和点击列表项一致）
    //    m_msgid 交给 loadChatHistory 自己从历史里取（最近一条收到的消息），不要手填 ——
    //    新会话根本没有可被动回复的消息，填错反而让整条发送被平台判为非法 msg_id
    onContactItemClicked2(pickedAppid, pickedId, pickedType);

    // 5) 当前按别的机器人筛选时，这条会被列表过滤掉 → 提一句，免得以为没创建成功
    if (m_currentBotIndex >= 0 && m_currentBotIndex < m_accounts.size()
        && m_accounts[m_currentBotIndex]
        && m_accounts[m_currentBotIndex]->appid_int != pickedAppid) {
        QMessageBox::information(this, "新建聊天",
            "会话已加入「最近」，但当前列表按机器人筛选，切换到对应机器人才能看到它。");
    }
}


void ChatPage::onContactItemClicked(const QModelIndex &index)
{
    if (!index.isValid()) {
        return;
    }
    m_appid = index.data(Qt::UserRole).toInt();
    QString id = index.data(Qt::UserRole+1).toString();
    m_type = index.data(Qt::UserRole+2).toInt();
    if (!id.isEmpty()) {
        currentContactId = id;
        loadChatHistory(m_appid,currentContactId,m_type);
    }
}
void ChatPage::onContactItemClicked2(int appid,const QString &id,int type)
{
    m_appid = appid;
    m_type = type;
    if (!id.isEmpty()) {
        currentContactId = id;
        loadChatHistory(m_appid,currentContactId,m_type);
    }
}

// 「日志」页右键 → 转到聊天室。
// type 直接就是 isGroupMode（日志页的 tab 索引和它同一套编号：1群 / 2频道 / 3私聊 / 4频道私聊），
// 而 isGroupMode 又等于 g_logdb 的下标 —— 所以不用再做映射。
void ChatPage::openConversationFromLog(int appid, const QString &id, int type)
{
    if (type < 1 || type > 4 || id.isEmpty()) return;

    isGroupMode = type;
    btnsetChecked();          // 清空消息区 + 按 mode 重建联系人列表（内部会暂存/还原 isGroupMode）
    // btnsetChecked() 刚把所有分类按钮置成了未选中，这里补上对应那个
    switch (type) {
    case 1: btnGroupChat->setChecked(true);       break;   // 群聊
    case 2: btnChannelChat->setChecked(true);     break;   // 频道
    case 3: btnPrivateChat->setChecked(true);     break;   // 私聊
    case 4: btnChannelPrivate->setChecked(true);  break;   // 频道私聊
    default: break;
    }
    onContactItemClicked2(appid, id, type-1);   // 打开这个会话并加载聊天记录
}
//加载聊天记录
void ChatPage::loadChatHistory(int appid2,const QString &contactId,int type)
{
    int bufferIdx=0;

    switch (isGroupMode) {
    case 0:bufferIdx=1;break; // 全量群
    case 1: bufferIdx=1;break;// 普通群
    case 2: bufferIdx=2;break;// 私聊
    case 3: bufferIdx=3;break;// 频道
    case 4: bufferIdx=4;break;// 频道私聊
    case 5:
        bufferIdx=type+1;
        break;
    default:
        return;
    }
    QString lastMsgId;
    QList<Message> msg = g_logdb[bufferIdx]->getRecentLogs(QString::number(appid2),contactId,2147483636,100);
    m_msgid.clear();  // 默认清空

    // 加载聊天记录时顺便缓存最新的 QQ 图床 rkey（签名过期图片就加载不了）
    for (const Message &m : msg) rememberQqRkeyFromMessage(m);


    QString name;
    if (msg.size()!=0) {
        for (int i = msg.size()-1; i > 0; --i) {
            if (!msg[i].isSelf) {
                m_msgid = msg[i].ch;
                break;
            }
        }
        name= msg[0].Gname;
        // 「往上翻」的游标 = 这批里最早一条的 seq；装满 100 条说明可能还有更早的
        m_histBufferIdx = bufferIdx;
        m_histAppid     = appid2;
        m_histContactId = contactId;
        m_histOldestSeq = msg.first().seq;
        m_histHasMore   = (msg.size() >= 100);
        m_histLoading   = false;
        // 先把这 100 条里的图片拉起来，paint 时只读内存，滚动才不会卡
        if (m_bubbleDelegate) {
            for (const Message &m : std::as_const(msg))
                m_bubbleDelegate->prefetchImages(m.msg);
        }
        msgModel->setMessages(std::move(msg));


    } else {
        msgModel->clear();
        resetHistoryCursor();
    }
    msgListView->scrollToBottom();

    titleLabel->setText(name.isEmpty() ? contactId:name);
}

// ===================== 往上翻加载更早的聊天记录 =====================
// 参考 webui 的 handleGetRecentMessages：getRecentLogs(appid, groupId, seq, N) 里的 seq 是
// 「起点（不含）」，返回比它更早的最多 N 条、按 seq 升序。所以游标就用「当前最早一条的 seq」。
void ChatPage::resetHistoryCursor()
{
    m_histBufferIdx = 0;
    m_histAppid     = 0;
    m_histContactId.clear();
    m_histOldestSeq = 0;
    m_histHasMore   = false;
    m_histLoading   = false;
}

void ChatPage::onMessageScrollChanged(int value)
{
    if (value != 0) return;                        // 只关心「滚到最顶」
    if (m_histLoading || !m_histHasMore) return;
    if (m_histOldestSeq <= 0) return;
    // 推到事件循环下一轮：避开布局/滚动条自身调整过程中的瞬时 value=0
    QTimer::singleShot(0, this, [this]() { loadOlderHistory(); });
}

void ChatPage::loadOlderHistory()
{
    if (m_histLoading) return;
    if (!m_histHasMore || m_histOldestSeq <= 0 || m_histContactId.isEmpty()) return;
    if (m_histBufferIdx <= 0 || m_histBufferIdx >= int(g_logdb.size())) return;
    if (!g_logdb[m_histBufferIdx]) return;

    m_histLoading = true;   // 挡住 doItemsLayout / setValue 期间的 valueChanged 重入

    const int kPage = 50;
    // 游标优先用「当前列表里最早那条」——万一列表头部被 1000 条上限顶掉过，
    // 用它才能把那几条重新捞回来（用旧的 m_histOldestSeq 会跳过它们）
    const int cursor = msgModel->oldestSeq() > 0 ? msgModel->oldestSeq() : m_histOldestSeq;
    QList<Message> older = g_logdb[m_histBufferIdx]->getRecentLogs(
        QString::number(m_histAppid), m_histContactId, cursor, kPage);

    if (older.isEmpty()) {
        m_histHasMore = false;
        m_histLoading = false;
        return;
    }

    if (older.first().seq > 0) m_histOldestSeq = older.first().seq;   // 游标往前推
    m_histHasMore = (older.size() >= kPage);                          // 没装满 = 到头了

    if (m_bubbleDelegate) {
        for (const Message &m : std::as_const(older))
            m_bubbleDelegate->prefetchImages(m.msg);
    }

    QScrollBar *sb = msgListView->verticalScrollBar();
    const int oldValue = sb->value();
    const int oldMax   = sb->maximum();

    msgModel->prependMessages(older);

    // 前面插进来的内容把总高度撑高了 → 把滚动位置补上同样的差值，视觉上停在原处
    msgListView->doItemsLayout();
    sb->setValue(oldValue + (sb->maximum() - oldMax));

    m_histLoading = false;
}

void ChatPage::addMessage(const Message &msg)
{
        if (m_bubbleDelegate) m_bubbleDelegate->prefetchImages(msg.msg);

        // 用户正往上翻历史时别把他拽回底部——只有原本就贴着底部才自动跟随
        QScrollBar *sb = msgListView->verticalScrollBar();
        const bool atBottom = (sb->maximum() - sb->value()) <= 4;

        msgModel->addMessage(msg);
        if (atBottom) msgListView->scrollToBottom();
}

void ChatPage::onSendmsg(QString &text)
{
    if (text.isEmpty()) return;

    int appid = m_appid;
    if (isGroupMode == 0) {
        QMutexLocker locker(&m_GMutex);
        appid = 全量群.value(currentContactId, m_appid);
    }
    int msgType=0;

    if(最近对话.contains(currentContactId)) //有点懵逼真的 写这个
    {
        if(isGroupMode==5)
            parseFromId(最近对话.value(currentContactId),appid,msgType);
        else
            msgType=m_type;
    } else{
        最近对话.insert(currentContactId,mergeToId(appid,m_type));
        QFile file("data/最近对话.hash");
        if (file.open(QIODevice::WriteOnly)) {
            QDataStream out(&file);
            out.setVersion(QDataStream::Qt_5_15);
            out << 最近对话;
            file.close();
        }
        msgType=m_type;
    }

    if (!m_botClients.contains(appid)) {
        if(g_CW.contains(appid))
        {
            CardWidget *cw=g_CW[appid];
            QMessageBox::warning(this, "提示", QString("群来源机器人未在线 appid:%1 昵称：%2 请登录机器人后再试试").arg(appid).arg(cw->m_info->nickname));
            return;
        }

        QMessageBox::warning(this, "提示", "群来源机器人未在线 appid" + QString::number(appid)+" 请登录机器人后再试试");
        return;
    }

    QQBotClient *client = m_botClients[appid];
    if(!client->m_info->online)
    {
        QMessageBox::warning(this, "提示", QString("群来源机器人未在线 appid:%1 昵称：%2 请登录机器人后再试试").arg(appid).arg(client->m_info->nickname));
        return;
    }
    chatPage->inputEdit->setPlainText("正在发送...请勿输入内容会被清空");


    QString resp = client->send_msgAsync(msgType,currentContactId,"[聊天室]", text, m_msgid,0,true ,聊天发送模式,false,[this,client,msgType,text](const QString &resp,auto){
        if(resp.contains("\"id\""))
        {
            QMetaObject::invokeMethod(qApp, []() {
                chatPage->inputEdit->clear();   // 假设 inputEdit 是公有成员
            });
            return ;
        }
        QString t2=text;
        client->send_msgAsync(msgType,currentContactId,"[聊天室]", t2, "",0,true ,聊天发送模式,false,[this,client,msgType,text](const QString &resp,auto){
            if(resp.contains("\"id\""))
            {
                QMetaObject::invokeMethod(qApp, []() {
                    chatPage->inputEdit->clear();   // 假设 inputEdit 是公有成员
                });
                return ;
            }
            if(msgType==2){
                QString t2=text;
                client->send_msgAsync(msgType,currentContactId,"[聊天室]", t2, m_msgid,1,true ,聊天发送模式,false,[](const QString &resp,auto){
                    QMetaObject::invokeMethod(qApp, []() {
                        chatPage->inputEdit->clear();   // 假设 inputEdit 是公有成员
                    });
                });
            }else {
                QMetaObject::invokeMethod(qApp, []() {
                    chatPage->inputEdit->clear();   // 假设 inputEdit 是公有成员
                });
            }
        });
    });
    if(resp=="{}" || resp.isEmpty() ) return;
    QMessageBox::warning(this,"发送错误",resp);
    chatPage->inputEdit->clear();


}

void ChatPage::onSendClicked()
{
    if (currentContactId.isEmpty()) {
        QMessageBox::warning(this, "提示", "请先选择一个聊天对象");
        return;
    }
    QString text = inputEdit->toHtml();
    QString t2= inputEdit->toPlainText();
    //qDebug() <<t2;
    const QStringList list = takeAllTextMiddle(text,"<img src=\"","\" alt=\"本地图片\" width=\"64\" />",false);
    for(const auto &t : list)
    {

        t2 = subTextReplace(t2,"￼","![img]("+t+")",1);
    }
    onSendmsg(t2);

}
void ChatPage::onSendImage()
{
    if (currentContactId.isEmpty()) return;
    QString path = QFileDialog::getOpenFileName(this, "选择图片", "", "图片 (*.png *.jpg *.jpeg *.bmp *.webp *.ico *.gif *.jxr);;所有文件 (*.*)");
    if (!path.isEmpty()) {

        //<img src="C:/Users/Airuan/Pictures/AI绘画/下载.png" alt="本地图片" />
        QString text = QString("<img src=\"%1\" width=\"64\" alt=\"本地图片\" />").arg(path);
        QTextCursor cursor = inputEdit->textCursor();
        cursor.insertHtml(text);
    }
}
void ChatPage::onSendAudio()
{
    if (currentContactId.isEmpty()) return;
    // 补全常见音频格式：mp3, wav, flac, m4a, ogg, aac, wma, amr, ape
    QString path = QFileDialog::getOpenFileName(this, "选择音频", "",
                                                "音频文件 (*.mp3 *.wav *.flac *.m4a *.ogg *.aac *.wma *.amr *.ape *.opus);;所有文件 (*.*)");
    if (path.isEmpty()) return;
    QString text = QString("[audio,path=%1]").arg(path);
    onSendmsg(text);
}

void ChatPage::onSendVideo()
{
    if (currentContactId.isEmpty()) return;
    // 补全常见视频格式：mp4, avi, mkv, mov, wmv, flv, webm, m4v, 3gp
    QString path = QFileDialog::getOpenFileName(this, "选择视频", "",
                                                "视频文件 (*.mp4 *.avi *.mkv *.mov *.wmv *.flv *.webm *.m4v *.3gp);;所有文件 (*.*)");
    if (path.isEmpty()) return;
    QString text = QString("[video,path=%1]").arg(path);
    onSendmsg(text);
}

void ChatPage::onSendFile()
{
    if (currentContactId.isEmpty()) return;
    QString path = QFileDialog::getOpenFileName(this, "选择文件", "", "所有文件 (*.*)");
    if(path.isEmpty()) return ;
    QString text = QString("[file,path=%1]").arg(path);
    onSendmsg(text);
}

// ==================== 内存诊断：手动丢缓存 ====================
// 设置页「重载数据库」按钮会调这两个（见 ui/set.cpp）。
// 只清「纯缓存」，任何数据（消息、全量群、最近对话、BotDB 记录）都不动。

void BubbleDelegate::clearCaches()
{
    m_cache.clear();        // 单条消息的排版结果（字符串 + 行高）
    m_imageCache.clear();   // 图片（key = URL）；清掉后 paint 时先从 tmp/聊天图片 读盘
    m_avatarCache.clear();  // 32x32 圆角头像
}

void ChatPage::resetRuntimeCaches()
{
    avatarCache.clear();    // 会话列表头像（本文件 static QCache）
    s_wrapCache.clear();    // 换行结果（本文件 static QCache）
    m_avatarCache.clear();  // 本页绘制用的头像

    if (m_bubbleDelegate) m_bubbleDelegate->clearCaches();

    // Qt 全局图片缓存：按钮/图标/主题色块都挂在里面
    QPixmapCache::clear();
}