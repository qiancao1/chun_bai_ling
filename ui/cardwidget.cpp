#include "cardwidget.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPixmap>
#include <QFile>
#include <QRandomGenerator>
#include <QTimer>
#include <QDateTime>
#include <QMouseEvent>
#include <QSizePolicy>
#include <QMessageBox>
#include <QDebug>
#include "global.h"
#include "qqbotclient.h"

CardWidget::CardWidget(AccountInfo *info, QWidget *parent): QWidget(parent), m_info(info) {
    setupUI();
    refreshDisplay();
}

CardWidget::~CardWidget() {

}

// 列表式单行卡片： [头像] 昵称+类型 / 时长 / 统计 .... [登录] [删除]
void CardWidget::setupUI() {
    setAttribute(Qt::WA_StyledBackground, true);
    setFixedHeight(74);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);

    QHBoxLayout *mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(6, 6, 6, 6);
    mainLayout->setSpacing(6);

    // 头像
    m_avatarLabel = new QLabel;
    m_avatarLabel->setFixedSize(42, 42);
    m_avatarLabel->setScaledContents(true);
    m_avatarLabel->setStyleSheet("border-radius: 9px; background-color: #E5DED5;");
    mainLayout->addWidget(m_avatarLabel, 0, Qt::AlignVCenter);

    // 中间信息区（同样只对自身声明，别用不带选择器的写法 —— 会传给后代控件）
    QWidget *infoWidget = new QWidget;
    infoWidget->setObjectName("cardInfoWidget");
    infoWidget->setStyleSheet("#cardInfoWidget { background: transparent; }");
    QVBoxLayout *infoLayout = new QVBoxLayout(infoWidget);
    infoLayout->setContentsMargins(0, 0, 0, 0);
    infoLayout->setSpacing(1);

    // 第一行：昵称 + 类型标签
    QHBoxLayout *nameLayout = new QHBoxLayout;
    nameLayout->setSpacing(5);
    m_nicknameLabel = new QLabel;
    // ⚠ 样式表必须带选择器（限定到自身 objectName）：Qt 里不带选择器的声明块等价于
    // `* { ... }`，会级联到该控件弹出的 QToolTip（Qt 把被悬停控件当作 tooltip 的
    // 样式表父节点，且「越近的样式表优先级越高」压过 MainWindow/qApp 的 QToolTip 规则），
    // 把 tooltip 的 background 也变成 transparent → 露出原生窗口的黑底（昵称悬停黑框）。
    m_nicknameLabel->setObjectName("cardNicknameLabel");
    m_nicknameLabel->setStyleSheet("QLabel#cardNicknameLabel { background: transparent; color: #17202A; font-weight: 800; font-size: 13px; }");
    // ⚠ 必须给一个显式最小宽度：QLabel 没有 wordWrap 时 minimumSizeHint 就是整段文本宽度，
    // 昵称一长就把卡片的最小宽度顶到超过滚动区可视宽 → 右侧「登录/删除」被裁到框外、
    // 下面那行「+ 添加账号」跟着一起溢出。
    // 设成 1 之后布局可以把标签压窄（文字被裁一点点），而不是把整张卡片撑宽。
    // 注意别改成 QSizePolicy::Ignored —— 那会让标签去抢横向空间，把类型徽章挤到屏幕中间。
    m_nicknameLabel->setMinimumWidth(1);

    m_typeLabel = new QLabel;
    m_typeLabel->setStyleSheet("color: #000; font-size: 10px; background-color: #FF9E90; padding: 1px 7px; border-radius: 8px;");


    m_appidLabel = new QLabel;
    m_appidLabel->setStyleSheet("background: transparent; color: #8A94A6; font-size: 10px;");
    m_appidLabel->hide();
    nameLayout->addWidget(m_nicknameLabel);
    nameLayout->addWidget(m_typeLabel);
    nameLayout->addWidget(m_appidLabel);
    nameLayout->addStretch();
    infoLayout->addLayout(nameLayout);

    // 第二行：在线时长
    m_durationLabel = new QLabel;
    m_durationLabel->setStyleSheet("background: transparent; color: #596579; font-size: 11px;");
    m_durationLabel->setMinimumWidth(1);   // 同上：允许被压窄，别撑宽卡片
    infoLayout->addWidget(m_durationLabel);

    // 第三行：收/发统计
    QHBoxLayout *statsLayout = new QHBoxLayout;
    statsLayout->setSpacing(6);
    m_receivedLabel = new QLabel;
    m_sentLabel = new QLabel;
    m_receivedLabel->setStyleSheet("background: transparent; color: #596579; font-size: 11px;");
    m_sentLabel->setStyleSheet("background: transparent; color: #596579; font-size: 11px;");
    // 统计数字会一直长（累计/收发），同样不许它撑宽卡片
    m_receivedLabel->setMinimumWidth(1);
    m_sentLabel->setMinimumWidth(1);
    statsLayout->addWidget(m_receivedLabel);
    statsLayout->addWidget(m_sentLabel);
    statsLayout->addStretch();
    infoLayout->addLayout(statsLayout);

    mainLayout->addWidget(infoWidget, 1, Qt::AlignVCenter);

    // 右侧按钮区：登录 / 删除
    // 外观一律走主窗口的全局 QPushButton 样式（浅橙底 + 细描边 + 深字），
    // 这里只做两件小事：把内距收窄（66×28 装不下全局的 6px 12px，字会被切掉），
    // 以及给「删除」留红色文字做危险语义（只覆盖 color，底/边/圆角仍继承全局规则）。
    const QString kBtnTweak = "QPushButton { padding: 2px 6px; font-size: 12px; }";

    m_loginBtn = new QPushButton(m_info->online ? "登出" : "登录");
    m_loginBtn->setStyleSheet(kBtnTweak);
    m_loginBtn->setFixedSize(66, 28);
    m_loginBtn->setCursor(Qt::PointingHandCursor);
    m_loginBtn->setToolTip("登录 / 登出该机器人账号");

    m_deleteBtn = new QPushButton("删除");
    m_deleteBtn->setStyleSheet(kBtnTweak + "QPushButton { color: #D9534F; }");
    m_deleteBtn->setFixedSize(66, 28);
    m_deleteBtn->setCursor(Qt::PointingHandCursor);
    m_deleteBtn->setToolTip("从框架中删除该账号");

    // 右侧按钮区：登录在上、删除在下（竖向排列）
    // ⚠ 不能写 setStyleSheet("background: transparent;")：不带选择器的声明块在 Qt 里
    // 等价于 `* { ... }`，会向下传给两个按钮，把全局的 #FFF0DE 底色覆盖成透明
    // —— 按钮就变成只剩一圈字。要限定到控件自身，必须带 #objectName。
    QWidget *btnColumn = new QWidget;
    btnColumn->setObjectName("cardBtnColumn");
    btnColumn->setStyleSheet("#cardBtnColumn { background: transparent; }");
    QVBoxLayout *btnColumnLayout = new QVBoxLayout(btnColumn);
    btnColumnLayout->setContentsMargins(0, 0, 0, 0);
    btnColumnLayout->setSpacing(4);
    btnColumnLayout->addWidget(m_loginBtn);
    btnColumnLayout->addWidget(m_deleteBtn);

    mainLayout->addWidget(btnColumn, 0, Qt::AlignVCenter);

    connect(m_loginBtn, &QPushButton::clicked, this, &CardWidget::onLoginButtonA);
    connect(m_deleteBtn, &QPushButton::clicked, this, &CardWidget::onDeleteButton);
    updateBorder();
}

void CardWidget::setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    updateBorder();
}

// 账号已经下线、进入「1 秒后删除」的等待期：把按钮锁住并给出文字反馈
void CardWidget::setDeletePending(bool pending) {
    m_deletePending = pending;

    if (m_loginBtn) {
        m_loginBtn->setText(pending ? "下线中…" : (m_info->online ? "登出" : "登录"));
        m_loginBtn->setEnabled(!pending);
    }
    if (m_deleteBtn) {
        m_deleteBtn->setText(pending ? "删除中…" : "删除");
        m_deleteBtn->setEnabled(!pending);
    }
}

void CardWidget::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        emit clicked(m_info ? m_info->appid_int : 0);
    }
    QWidget::mousePressEvent(event);
}

void CardWidget::updateBorder() {

    QString borderColor = m_info->online ? "#A8D89B" : "#F0C7B8";
    QString bgColor = m_info->online ? "#F7FFF2" : "#FFF7F0";

    if (m_selected) {
        borderColor = "#FF914D";
        bgColor = "#A7CFEA";
    }
    QString style = QString(
                        "CardWidget {"
                        "  background-color: %1;"
                        "  border: 2px solid %2;"
                        "  border-radius: 10px;"
                        "}"
                        "CardWidget:hover {"
                        "  border: 2px solid #FFB066;"
                        "}"
                        "CardWidget QLabel { background: transparent; }"
                        ).arg(bgColor, borderColor);
    setStyleSheet(style);
}

void CardWidget::refreshDisplay() {
    // 头像
    int appid = m_info ->appid_int;
    if(accinfo(appid)==-1) return;
    QPixmap pix;
    if (!m_info->avatarPath.isEmpty() && QFile::exists(m_info->avatarPath)) {
        pix.load(m_info->avatarPath);
    } else {
        pix = QPixmap(42, 42);
        pix.fill(Qt::transparent);
    }
    m_avatarLabel->setPixmap(pix.scaled(42, 42, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));

    // 昵称太长会把卡片撑变形（类型标签、右侧按钮被挤出可视区）：
    // 最多显示 10 个字符，超出用 … 收尾，完整昵称放 tooltip 里
    const QString fullNick = m_info->nickname.isEmpty() ? QStringLiteral("未命名") : m_info->nickname;
    const int kNickMaxChars = 10;
    QString showNick = fullNick;
    if (showNick.length() > kNickMaxChars)
        showNick = showNick.left(kNickMaxChars - 1) + QStringLiteral("…");
    m_nicknameLabel->setText(showNick);
    m_nicknameLabel->setToolTip(showNick == fullNick ? QString() : fullNick);

    if(m_info->type == 0 && m_info->sandbox){
        m_typeLabel->setText("沙箱模式");
        m_typeLabel->setStyleSheet("color: #000; font-size: 10px; background-color: #C4F650; padding: 1px 7px; border-radius: 8px;");
    }else
    {
        m_typeLabel->setText(m_info->type == 0 ? "ws" : "webhook");
        m_typeLabel->setStyleSheet(QString("color: #000; font-size: 10px; background-color: %1; padding: 1px 7px; border-radius: 8px;").arg(m_info->type == 0 ? "#FD9D92" : "#FFA500"));
    }


    onTimeRefresh();  // 刷新时长
    m_loginBtn->setText(m_deletePending ? "下线中…" : (m_info->online ? "登出" : "登录"));
    updateBorder();
}


void CardWidget::onTimeRefresh() {
    if (m_info->online && m_info->startup_time > 0) {
        qint64 now = QDateTime::currentSecsSinceEpoch();
        qint64 elapsed = now - m_info->startup_time;
        m_durationLabel->setText("在线:" + formatDuration(elapsed));
        m_receivedLabel->setText(QString("累计:%1,%2").arg(m_info->message_received).arg(m_info->message_sent ));
        m_sentLabel->setText(QString("收发:%1,%2").arg(m_info->received).arg(m_info->sent));
    } else {
        m_durationLabel->setText("离线");
        m_receivedLabel->setText(QString("累计:%1,%2").arg(m_info->message_received).arg(m_info->message_sent ));
        m_sentLabel->setText("");
    }
}

QString CardWidget::formatDuration(qint64 seconds) const {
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
QQBotClient* CardWidget::getOrCreateClient(AccountInfo *info)
{
    int appid = info->appid_int;
    if (m_botClients.contains(appid))
        return m_botClients[appid];

    QQBotClient *client = new QQBotClient(info, this);
    connect(client, &QQBotClient::loginSuccess, this, &CardWidget::onBotLoginSuccess);
    connect(client, &QQBotClient::avatarDownloaded, this, &CardWidget::refreshDisplay);
    connect(client, &QQBotClient::disconnected, this, &CardWidget::onBotDisconnected);

    m_botClients[appid] = client;

    return client;
}
bool is_server();
void CardWidget::initbotdb(AccountInfo *info)
{
    int appid = info->appid_int;
    if (g_botdb.contains(appid))
        return ;
    BotDB *client = new BotDB(QString("botdb/%1_db").arg(info->appid));
    if (!client->open()) {
        // 打开失败时不要放进 g_botdb：否则后续 getOrUpdateUser 会因为 m_env 为空
        // 而始终读不到记录，把老用户当成新用户，重复分配 ID
        qWarning() << "initbotdb: BotDB 打开失败" << info->appid;
        delete client;
        return ;
    }
    g_botdb[appid] = client;
    return ;
}
void CardWidget::onLoginButtonA() {
    QQBotClient *client = getOrCreateClient(m_info);
    client->m_reconnectAttempts=0; //重置登录次数
    m_info->startup_time= QDateTime::currentSecsSinceEpoch();
    onLoginButton();
    if(m_info->type==1)
    {
        if(!is_server()){
            QMessageBox::warning(this,"","请在高级设置 运行webhook服务器后再次尝试 登录webhook账号");
        }
    }
    QTimer::singleShot(1500, this, [=]() {


        if(!m_info->err.isEmpty())
        {
            QMessageBox::warning(this,"疑似登录失败","错误内容："+m_info->err);
        }
    });
    accountPage->saveAccounts(m_info);
}
void CardWidget::onLoginButton() {
    QQBotClient *client = getOrCreateClient(m_info);
    initbotdb(m_info);

    if (m_info->online) {
        client->stop();
        refreshDisplay();
    } else {

        client->start();
    }



}

void CardWidget::triggerLogin() {
    if (!m_info->online) {
        if(m_info->startup_time==0)
            m_info->startup_time= QDateTime::currentSecsSinceEpoch();
        onLoginButton();
    }
}
//登录成功
void CardWidget::onBotLoginSuccess()
{
    refreshDisplay();

    accountPage->saveAccounts(m_info);
    AppendEventLog((m_info->nickname.isEmpty() ? m_info->appid : m_info->nickname) + "->登录成功", 0xF83834);
}

//断开
void CardWidget::onBotDisconnected()
{
    refreshDisplay();
}

void CardWidget::onDeleteButton() {
    const QString name = m_info->nickname.isEmpty() ? m_info->appid : m_info->nickname;
    if (QMessageBox::question(this, "删除账号",
                              QString("确定删除账号 %1（AppID %2）吗？\n该操作会删除本地账号配置，且不可恢复。")
                                  .arg(name, m_info->appid),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) {
        return;
    }
    emit deleteClicked(m_info->appid_int);
}
