#ifndef GROUPANNOUNCEDIALOG_H
#define GROUPANNOUNCEDIALOG_H

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QVector>

class QQBotClient;
class QTextBrowser;
class QPushButton;
class QLabel;

// 公告里的一张图（接口 images 是 []string，直接给的图片 URL）
struct AnnImageItem {
    QString url;
    int     annIdx  = 0;   // 属于第几条公告（从 1 开始）
    QString caption;       // 公告正文前若干字，看图窗口标题用
};

// 「查看群公告」窗口
// 数据源：QQBotClient::get_group_announces（core/api2.cpp）
//         GET /v2/groups/{group_openid}/announces?cursor=&limit=
// 每页最多 50 条；返回 next_cursor 非空时底部「加载更多」可继续翻页。
// ⚠ 该接口仅对白名单机器人开放，其它机器人会拿到 code=11253。
//
// 图片：列表里**不预下载**任何图（images[] 是 https://gdynamic.qpic.cn/... 直链），
//      每条公告只渲染「[图片 1] [图片 2]」可点文字；点击后才新建看图窗口去下载。
class GroupAnnounceDialog : public QDialog
{
    Q_OBJECT
public:
    GroupAnnounceDialog(QQBotClient *client, const QString &groupId,
                        const QString &groupName, QWidget *parent = nullptr);

    // 非模态弹出（关闭即自删）。client 失效或 groupId 为空时只弹提示，不建窗口。
    static void showFor(QQBotClient *client, const QString &groupId,
                        const QString &groupName, QWidget *parent);

private:
    void request(bool more);          // more=true 用 m_cursor 续页
    void onRsp(const QString &rsp);   // GUI 线程：解析 + 追加
    void render();                    // 把 m_html 塞给 QTextBrowser（保留滚动位置）
    void setBusy(bool busy);
    void setStatus(const QString &text);
    void openImageViewer(int imgIdx); // 点击 [图片 N] → 建看图窗口（按需下载）

    QPointer<QQBotClient> m_client;
    QString m_groupId;
    QString m_groupName;

    QString m_cursor;        // next_cursor；空 = 没有更多
    bool    m_hasMore  = false;
    bool    m_loading  = false;
    bool    m_loaded   = false;   // 成功加载过至少一页
    int     m_total    = 0;       // 已渲染条数
    QString m_html;               // 累积的公告 HTML

    QVector<AnnImageItem> m_images;   // 跨页累积的图片地址；刷新时清空

    QTextBrowser *m_view        = nullptr;
    QPushButton  *m_refreshBtn  = nullptr;
    QPushButton  *m_moreBtn     = nullptr;
    QLabel       *m_status      = nullptr;
};

#endif // GROUPANNOUNCEDIALOG_H
