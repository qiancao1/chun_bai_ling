#include "groupannouncedialog.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextBrowser>
#include <QScrollArea>
#include <QScrollBar>
#include <QMessageBox>
#include <QFileDialog>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QDesktopServices>
#include <QUrl>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QJsonParseError>
#include <QDateTime>
#include <QNetworkReply>
#include <QMetaObject>
#include <QApplication>

#include "qqbotclient.h"
#include "netmanager.h"
#include "themecolors.h"

static const int kViewerMaxBytes = 32 * 1024 * 1024;   // 单张图上限

// Get() 失败时会把网络错误拼在响应末尾，解析前先切掉
static QString stripNetworkTail(const QString &rsp)
{
    QString body = rsp;
    const int nlPos = body.indexOf("\n[Network Error");
    if (nlPos >= 0) body = body.left(nlPos);
    return body;
}

static QString htmlEscape(const QString &s)
{
    QString t = s;
    t.replace('&', "&amp;");   // 必须最先换，否则会把后面生成的实体再转一遍
    t.replace('<', "&lt;");
    t.replace('>', "&gt;");
    return t;
}

// ============================================================
// 单条公告 → HTML 片段
// 字段：type(announcement 公告 / instruction 入群须知) content publish_time pinned
//       publisher_openid publisher_name read_count images[]（[]string，每项一张图的 URL）
// imgIdxs = 这条公告的图片在 m_images 里的下标；这里只渲染成可点文字，不下载
// ============================================================
static QString buildAnnounceBlock(int idx, const QJsonObject &a, bool first,
                                  const QVector<int> &imgIdxs)
{
    const QString sub  = ThemeColors::value("text_sub").name();
    const QString sub2 = ThemeColors::value("text_sub2").name();
    const QString acc  = ThemeColors::value("accent").name();

    QString type = a.value("type").toString();
    if (type.isEmpty()) type = a.value("announces_type").toString();   // 兼容另一种字段名
    const bool instruction = (type == "instruction");
    const bool pinned      = a.value("pinned").toBool(false);

    QString content = a.value("content").toString();
    if (content.trimmed().isEmpty()) content = "(无正文)";
    content = htmlEscape(content);
    content.replace('\n', "<br>");

    // 头行：类型 + 置顶
    QStringList head;
    head << QString("<span style=\"color:%1;font-weight:bold\">%2</span>")
                .arg(instruction ? sub2 : acc, instruction ? "入群须知" : "公告");
    if (pinned)
        head << QString("<span style=\"color:%1\">[置顶]</span>").arg(acc);

    // 次行：时间 · 发布者 · 阅读数
    QStringList meta;
    const QString pt = a.value("publish_time").toString();
    const QDateTime dt = QDateTime::fromString(pt, Qt::ISODate);
    if (dt.isValid())            meta << dt.toLocalTime().toString("yyyy-MM-dd HH:mm");
    else if (!pt.isEmpty())      meta << htmlEscape(pt);

    const QString pubName = a.value("publisher_name").toString();
    const QString pubId   = a.value("publisher_openid").toString();
    if (!pubName.isEmpty())      meta << htmlEscape(pubName);
    else if (!pubId.isEmpty())   meta << htmlEscape(pubId);   // 没名字就退化成 openid

    // 入群须知的 read_count 恒为 0，显示没意义
    if (!instruction && a.contains("read_count"))
        meta << QString("阅读 %1").arg(a.value("read_count").toInt());

    // 图片行：只给可点文字，点了才去下载（不预加载）
    QString imgHtml;
    if (!imgIdxs.isEmpty()) {
        QStringList cells;
        int seq = 0;
        for (int gi : imgIdxs) {
            ++seq;
            cells << QString("<a href=\"qiancao-img:%1\">[图片 %2]</a>")
                         .arg(QString::number(gi), QString::number(seq));
        }
        imgHtml = QString("<p style=\"margin-top:3px;margin-bottom:2px\"><span style=\"font-size:11px;color:%1\">附图（点开查看）：</span>&nbsp;%2</p>")
                      .arg(sub, cells.join("&nbsp;&nbsp;"));
    }

    QString html;
    if (!first)
        html += QString("<hr style=\"color:%1\">").arg(ThemeColors::value("border").name());
    html += QString("<div>");
    html += QString("<p style=\"margin-top:2px;margin-bottom:3px\">%1&nbsp;&nbsp;<span style=\"font-size:11px;color:%2\">#%3</span></p>")
                .arg(head.join("&nbsp;&nbsp;"), sub, QString::number(idx));
    html += QString("<p style=\"margin-top:0;margin-bottom:7px\"><span style=\"font-size:11px;color:%1\">%2</span></p>")
                .arg(sub, meta.join(" &nbsp;·&nbsp; "));
    html += QString("<p style=\"margin-top:0;margin-bottom:4px\">%1</p>").arg(content);
    html += imgHtml;
    html += QString("</div>");
    return html;
}

namespace {

// ============================================================
// 看图窗口：一条公告的所有图片，左右切换 / 适应窗口 / 另存
// 图片在这一步才真正下载（列表里不预加载）
// 不用 Q_OBJECT（全部用 lambda 连，省一次 moc）
// ============================================================
class AnnImageViewer : public QDialog
{
public:
    AnnImageViewer(const QString &groupName, const QVector<AnnImageItem> &items,
                   int pos, QWidget *parent)
        : QDialog(parent), m_groupName(groupName), m_items(items), m_pos(pos)
    {
        setWindowTitle("公告图片");
        resize(880, 680);
        setMinimumSize(420, 320);
        setAttribute(Qt::WA_DeleteOnClose, true);

        ThemeColors::applyTo(this, QString::fromUtf8(R"(
            QDialog {
                background: #F7EFE5;
            }
            QLabel {
                background: transparent;
                color: #344054;
            }
            QLabel#annImgCanvas {
                background: #FFFCF8;
                border: 1px solid #EEDCCA;
                border-radius: 8px;
                color: #8A94A6;
            }
            QScrollArea {
                border: none;
                background: transparent;
            }
            QPushButton {
                background: #FFF9F2;
                color: #344054;
                border: 1px solid #E6D4C0;
                border-radius: 8px;
                padding: 6px 14px;
            }
            QPushButton:hover {
                background: #FFF0DE;
            }
            QPushButton:disabled {
                color: #A6A296;
            }
        )"));

        QVBoxLayout *root = new QVBoxLayout(this);
        root->setContentsMargins(14, 12, 14, 10);
        root->setSpacing(8);

        m_title = new QLabel(this);
        m_title->setWordWrap(true);
        root->addWidget(m_title);

        m_scroll = new QScrollArea(this);
        m_scroll->setWidgetResizable(true);
        m_scroll->setAlignment(Qt::AlignCenter);
        m_canvas = new QLabel(this);
        m_canvas->setObjectName("annImgCanvas");
        m_canvas->setAlignment(Qt::AlignCenter);
        m_canvas->setText("加载中…");
        m_scroll->setWidget(m_canvas);
        root->addWidget(m_scroll, 1);

        QHBoxLayout *bar = new QHBoxLayout;
        bar->setContentsMargins(0, 0, 0, 0);
        m_prevBtn = new QPushButton("上一张", this);
        m_nextBtn = new QPushButton("下一张", this);
        m_fitBtn  = new QPushButton("原始大小", this);
        QPushButton *saveBtn  = new QPushButton("另存为…", this);
        QPushButton *closeBtn = new QPushButton("关闭", this);
        bar->addWidget(m_prevBtn);
        bar->addWidget(m_nextBtn);
        bar->addWidget(m_fitBtn);
        bar->addStretch(1);
        bar->addWidget(saveBtn);
        bar->addWidget(closeBtn);
        root->addLayout(bar);

        connect(m_prevBtn, &QPushButton::clicked, this, [this]() { step(-1); });
        connect(m_nextBtn, &QPushButton::clicked, this, [this]() { step(1);  });
        connect(m_fitBtn,  &QPushButton::clicked, this, [this]() {
            m_fit = !m_fit;
            applyPixmap();
            updateChrome();
        });
        connect(saveBtn,  &QPushButton::clicked, this, [this]() { saveCurrent(); });
        connect(closeBtn, &QPushButton::clicked, this, [this]() { close(); });

        updateChrome();
        loadCurrent();
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QDialog::resizeEvent(e);
        if (m_fit) applyPixmap();   // 适应模式下跟着窗口缩放
    }

private:
    void updateChrome()
    {
        m_prevBtn->setEnabled(m_pos > 0);
        m_nextBtn->setEnabled(m_pos + 1 < m_items.size());
        m_fitBtn->setText(m_fit ? "原始大小" : "适应窗口");

        const QString group = m_groupName.isEmpty() ? QString("群公告") : m_groupName;
        QString title = QString("%1 · 第 %2 条公告 · 图 %3/%4")
                            .arg(group)
                            .arg(m_items.value(m_pos).annIdx)
                            .arg(m_pos + 1)
                            .arg(m_items.size());
        const QString cap = m_items.value(m_pos).caption;
        if (!cap.isEmpty())
            title += QString("\n%1").arg(cap);
        m_title->setText(title);
    }

    void step(int delta)
    {
        const int np = m_pos + delta;
        if (np < 0 || np >= m_items.size()) return;
        m_pos = np;
        updateChrome();
        loadCurrent();
    }

    void loadCurrent()
    {
        ++m_seq;                       // 让还在路上的旧响应作废
        m_raw.clear();
        m_pm = QPixmap();
        m_canvas->setPixmap(QPixmap());
        m_canvas->setText("加载中…");
        if (m_pos < 0 || m_pos >= m_items.size()) return;

        const QString url = m_items.at(m_pos).url;
        if (url.isEmpty()) { m_canvas->setText("这条公告没有图片地址"); return; }

        const int seq = m_seq;
        QPointer<AnnImageViewer> self(this);
        NetManager::instance()->downloadAsync(url, kViewerMaxBytes, 30000,
            [self, seq](const QByteArray &data, bool tooBig, QNetworkReply::NetworkError err) {
                if (!self) return;
                QMetaObject::invokeMethod(self.data(), [self, seq, data, tooBig, err]() {
                    if (self) self->onData(seq, data, tooBig, err);
                }, Qt::QueuedConnection);
            });
    }

    void onData(int seq, const QByteArray &data, bool tooBig,
                QNetworkReply::NetworkError err)
    {
        if (seq != m_seq) return;      // 已经切到别的图了
        if (tooBig)                    { m_canvas->setText("图片太大（超过 32MB），未加载"); return; }
        if (err != QNetworkReply::NoError || data.isEmpty()) {
            m_canvas->setText("图片下载失败，链接可能已过期");
            return;
        }
        m_raw = data;
        QPixmap pm;
        if (!pm.loadFromData(data)) { m_canvas->setText("图片解码失败（格式不支持）"); return; }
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
        setWindowTitle(QString("公告图片 - %1 × %2%3")
                       .arg(m_pm.width()).arg(m_pm.height())
                       .arg(m_fit ? "（适应窗口）" : "（原始大小）"));
    }

    void saveCurrent()
    {
        if (m_pm.isNull()) {
            QMessageBox::information(this, "另存为", "图片还没加载完");
            return;
        }
        // 后缀按真实格式来（qpic 链接末尾可能没有扩展名）
        QString suffix = "png";
        if (!m_raw.isEmpty()) {
            QBuffer buf(&m_raw);
            buf.open(QIODevice::ReadOnly);
            QImageReader reader(&buf);
            const QByteArray fmt = reader.format();
            if (!fmt.isEmpty()) suffix = (fmt == "jpeg") ? QString("jpg") : QString::fromLatin1(fmt);
        }
        const QString base = QString("公告图_第%1条_%2")
                                 .arg(m_items.value(m_pos).annIdx)
                                 .arg(m_pos + 1);
        const QString def = QDir::homePath() + "/" + base + "." + suffix;
        const QString path = QFileDialog::getSaveFileName(
                    this, "另存为", def,
                    QString("图片 (*.%1);;所有文件 (*.*)").arg(suffix));
        if (path.isEmpty()) return;

        bool ok = false;
        if (!m_raw.isEmpty() && path.endsWith("." + suffix, Qt::CaseInsensitive)) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                ok = (f.write(m_raw) == m_raw.size());
                f.close();
            }
        } else {
            ok = m_pm.save(path);   // 换了格式就让 Qt 转码
        }
        if (!ok) QMessageBox::warning(this, "另存为", "保存失败，检查目录权限");
    }

    QString    m_groupName;        // 窗口标题里用
    QVector<AnnImageItem> m_items;
    int        m_pos = 0;
    int        m_seq = 0;
    bool       m_fit = true;
    QByteArray m_raw;
    QPixmap    m_pm;

    QLabel       *m_title   = nullptr;
    QScrollArea  *m_scroll  = nullptr;
    QLabel       *m_canvas  = nullptr;
    QPushButton  *m_prevBtn = nullptr;
    QPushButton  *m_nextBtn = nullptr;
    QPushButton  *m_fitBtn  = nullptr;
};

} // namespace

GroupAnnounceDialog::GroupAnnounceDialog(QQBotClient *client, const QString &groupId,
                                         const QString &groupName, QWidget *parent)
    : QDialog(parent)
    , m_client(client)
    , m_groupId(groupId)
    , m_groupName(groupName)
{
    setWindowTitle(QString("群公告 - %1").arg(groupName.isEmpty() ? groupId : groupName));
    resize(760, 660);
    setMinimumSize(520, 420);

    ThemeColors::applyTo(this, QString::fromUtf8(R"(
        QDialog {
            background: #F7EFE5;
        }
        QLabel {
            background: transparent;
        }
        QLabel#annTitle {
            color: #263241;
            font-size: 14px;
            font-weight: 700;
        }
        QLabel#annId {
            color: #8A94A6;
            font-size: 11px;
        }
        QLabel#annStatus {
            color: #687589;
            font-size: 12px;
        }
        QTextBrowser#annView {
            background: #FFFCF8;
            border: 1px solid #EEDCCA;
            border-radius: 8px;
            padding: 10px 12px;
            color: #17202A;
        }
        QPushButton#annRefresh {
            background: #FFF9F2;
            color: #344054;
            border: 1px solid #E6D4C0;
            border-radius: 8px;
            padding: 6px 16px;
        }
        QPushButton#annRefresh:hover {
            background: #FFF0DE;
        }
        QPushButton#annMore {
            background: #FF7F32;
            color: #FFFFFF;
            border: none;
            border-radius: 8px;
            padding: 6px 18px;
            font-weight: 700;
        }
        QPushButton#annMore:hover {
            background: #FF9552;
        }
        QPushButton#annRefresh:disabled, QPushButton#annMore:disabled {
            background: #EFE6DA;
            color: #A6A296;
            border: 1px solid #E6D4C0;
        }
    )"));

    QVBoxLayout *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 14, 16, 12);
    root->setSpacing(10);

    // 顶部：群名 + 群ID + 按钮
    QHBoxLayout *top = new QHBoxLayout;
    top->setContentsMargins(0, 0, 0, 0);
    top->setSpacing(10);

    QVBoxLayout *titleBox = new QVBoxLayout;
    titleBox->setContentsMargins(0, 0, 0, 0);
    titleBox->setSpacing(1);
    QLabel *title = new QLabel(m_groupName.isEmpty() ? QString("群公告") : m_groupName, this);
    title->setObjectName("annTitle");
    QLabel *gidLab = new QLabel(QString("群ID：%1").arg(m_groupId), this);
    gidLab->setObjectName("annId");
    gidLab->setTextInteractionFlags(Qt::TextSelectableByMouse);   // 方便复制
    titleBox->addWidget(title);
    titleBox->addWidget(gidLab);

    m_refreshBtn = new QPushButton("刷新", this);
    m_refreshBtn->setObjectName("annRefresh");
    m_moreBtn = new QPushButton("加载更多", this);
    m_moreBtn->setObjectName("annMore");
    m_moreBtn->setVisible(false);

    top->addLayout(titleBox, 1);
    top->addWidget(m_refreshBtn, 0, Qt::AlignVCenter);
    top->addWidget(m_moreBtn, 0, Qt::AlignVCenter);
    root->addLayout(top);

    m_status = new QLabel(this);
    m_status->setObjectName("annStatus");
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_view = new QTextBrowser(this);
    m_view->setObjectName("annView");
    // 链接全部自己处理：QTextBrowser 默认点击自定义 scheme 会 setSource()，
    // 那会把正文清成"加载失败"，所以 openLinks 必须关掉
    m_view->setOpenLinks(false);
    m_view->setOpenExternalLinks(false);
    root->addWidget(m_view, 1);

    connect(m_refreshBtn, &QPushButton::clicked, this, [this]() { request(false); });
    connect(m_moreBtn,    &QPushButton::clicked, this, [this]() { request(true);  });

    connect(m_view, &QTextBrowser::anchorClicked, this, [this](const QUrl &u) {
        const QString s = u.toString();
        if (s.startsWith(QStringLiteral("qiancao-img:"))) {
            openImageViewer(s.mid(QStringLiteral("qiancao-img:").size()).toInt());
        } else if (u.scheme() == QLatin1String("http") || u.scheme() == QLatin1String("https")) {
            QDesktopServices::openUrl(u);
        }
    });

    request(false);
}

void GroupAnnounceDialog::showFor(QQBotClient *client, const QString &groupId,
                                  const QString &groupName, QWidget *parent)
{
    if (!client) {
        QMessageBox::warning(parent, "群公告", "机器人未就绪，无法查询群公告");
        return;
    }
    if (groupId.isEmpty()) {
        QMessageBox::warning(parent, "群公告", "未获取到群ID");
        return;
    }
    GroupAnnounceDialog *dlg = new GroupAnnounceDialog(client, groupId, groupName, parent);
    dlg->setAttribute(Qt::WA_DeleteOnClose, true);
    dlg->show();
    dlg->raise();
    dlg->activateWindow();
}

void GroupAnnounceDialog::request(bool more)
{
    if (m_loading) return;
    if (!m_client) {
        setStatus("机器人已断开，无法查询群公告");
        return;
    }
    if (more && !m_hasMore) return;

    if (!more) {
        // 重新拉第一页：清空累积内容（记得连图片索引一起清）
        m_html.clear();
        m_total  = 0;
        m_cursor.clear();
        m_hasMore = false;
        m_loaded  = false;
        m_moreBtn->setVisible(false);
        m_images.clear();
    }

    setBusy(true);
    setStatus(more ? "正在加载更多…" : "正在加载群公告…");

    const QString cursor = more ? m_cursor : QString();
    QPointer<GroupAnnounceDialog> self(this);
    // 回调在线程池 → 用排队调用回 GUI 线程；self 是 QPointer，窗口关了就不再用
    m_client->get_group_announces(m_groupId, cursor, 50,
        [self](const QString &rsp, QNetworkReply::NetworkError) {
            if (!self) return;
            QMetaObject::invokeMethod(self.data(), [self, rsp]() {
                if (self) self->onRsp(rsp);
            }, Qt::QueuedConnection);
        });
}

void GroupAnnounceDialog::onRsp(const QString &rsp)
{
    setBusy(false);

    const QString body = stripNetworkTail(rsp).trimmed();
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(body.toUtf8(), &pe);
    if (!doc.isObject()) {
        m_html += QString("<p style=\"color:#D64545\">接口返回（非 JSON）：</p><p>%1</p>")
                    .arg(htmlEscape(body));
        render();
        setStatus("接口返回无法解析");
        return;
    }

    const QJsonObject o = doc.object();
    const int code = o.value("code").toInt(0);        // 成功时通常没有 code 字段
    if (code != 0) {
        QString extra;
        if (code == 11253)
            extra = "（该接口仅对白名单机器人开放）";
        const QString msg = o.value("message").toString();
        m_html += QString("<p style=\"color:#D64545\">接口返回错误 code=%1%2</p><p>%3</p>")
                    .arg(QString::number(code), extra, htmlEscape(msg));
        render();
        setStatus(QString("加载失败：code=%1%2").arg(code).arg(extra));
        return;
    }

    const QJsonArray arr = o.value("announces").toArray();
    m_cursor  = o.value("next_cursor").toString();
    m_hasMore = !m_cursor.isEmpty();

    if (arr.isEmpty() && m_total == 0)
        m_html = "<p>这个群还没有公告。</p>";

    const bool wasFirst = (m_total == 0);
    for (const QJsonValue &v : arr) {
        const QJsonObject a = v.toObject();
        if (a.isEmpty()) continue;
        ++m_total;

        // 收集这条公告的图片（images 是 []string，每项一张图的 URL）；只记地址不下载
        QVector<int> imgIdxs;
        const QString capSrc = a.value("content").toString().simplified();
        const QJsonArray imgs = a.value("images").toArray();
        for (const QJsonValue &iv : imgs) {
            const QString u = iv.toString().trimmed();
            if (u.isEmpty()) continue;
            AnnImageItem item;
            item.url     = u;
            item.annIdx  = m_total;
            item.caption = capSrc.left(48);
            m_images.append(item);
            imgIdxs.append(m_images.size() - 1);
        }

        m_html += buildAnnounceBlock(m_total, a, wasFirst && m_total == 1, imgIdxs);
    }

    m_loaded = true;
    render();
    m_moreBtn->setVisible(m_hasMore);

    if (m_total == 0)
        setStatus("没有公告");
    else if (m_hasMore)
        setStatus(QString("已加载 %1 条，还有更多").arg(m_total));
    else
        setStatus(QString("已加载 %1 条，已到底").arg(m_total));
}

void GroupAnnounceDialog::openImageViewer(int imgIdx)
{
    if (imgIdx < 0 || imgIdx >= m_images.size()) return;
    // 只把「同一条公告」的图放进查看器，左右切换才有意义
    const int annIdx = m_images.at(imgIdx).annIdx;
    QVector<AnnImageItem> list;
    int pos = 0;
    for (int i = 0; i < m_images.size(); ++i) {
        if (m_images.at(i).annIdx != annIdx) continue;
        if (i == imgIdx) pos = list.size();
        list.append(m_images.at(i));
    }
    if (list.isEmpty()) return;

    AnnImageViewer *viewer = new AnnImageViewer(m_groupName, list, pos, this);
    viewer->show();
    viewer->raise();
    viewer->activateWindow();
}

void GroupAnnounceDialog::render()
{
    if (!m_view) return;
    const int pos = m_view->verticalScrollBar()->value();
    m_view->setHtml(m_html.isEmpty() ? QString("<p>暂无内容</p>") : m_html);
    m_view->verticalScrollBar()->setValue(pos);   // setHtml 会把滚动拉回顶部，这里还原
}

void GroupAnnounceDialog::setBusy(bool busy)
{
    m_loading = busy;
    if (m_refreshBtn) m_refreshBtn->setEnabled(!busy);
    if (m_moreBtn)    m_moreBtn->setEnabled(!busy);
}

void GroupAnnounceDialog::setStatus(const QString &text)
{
    if (m_status) m_status->setText(text);
}
