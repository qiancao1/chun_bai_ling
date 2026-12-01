#include "pluginmarketwindow.h"
#include "global.h"
#include "plugininstaller.h"   // 解压工具定位（平台差异只在这一处）
#include "themecolors.h"       // 本窗口自带样式表也要跟着主题走
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QGridLayout>
#include <QFrame>
#include <QMessageBox>
#include <QPixmap>
#include <QProgressDialog>
#include <QTimer>
#include <QApplication>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qjsonobject.h>
#include <qnetworkreply.h>
#include <qpainter.h>
#include <QSettings>
#include <QFontMetrics>   // ElidedLabel：按当前宽度算省略号
#include <QResizeEvent>   // ElidedLabel::resizeEvent 形参
#include <QEvent>         // ElidedLabel::changeEvent（字体变化后重算）
#include <QTextBoundaryFinder>   // 文字图标只取第一个字形（emoji 是代理对，不能 left(1) 硬切）

// ======================== 单行省略号标签 ========================
// QLabel 自己不做省略号：文本比可用宽度长时只会被**硬切**，而且换行 / 富文本会让它的
// sizeHint 和实际渲染不一致（卡片高度是按 setItemWidget 前取的一次 sizeHint 定死的）。
// 插件市场的「说明」要求「自动一行、放不下打省略号」，所以这里在 resize / 字体变化时
// 自己按当前宽度重算 elidedText。
class ElidedLabel : public QLabel
{
public:
    explicit ElidedLabel(const QString &text, QWidget *parent = nullptr)
        : QLabel(parent), m_full(text)
    {
        // 横向 Preferred（可伸可缩）、纵向 Fixed —— 绝不允许布局把它压扁成半行
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setText(text);
    }

    QSize sizeHint() const override
    {
        const QFontMetrics fm(font());
        // 给一个宽度上限：超长说明不应该把整张卡片撑宽（否则列表出横向滚动条）。
        // 真的比可用宽度长时，resizeEvent 会把它换成省略号版本。
        const int w = qMin(fm.horizontalAdvance(m_full) + 2, 420);
        return QSize(w, fm.height());
    }

    QSize minimumSizeHint() const override
    {
        // 高度是硬需求（就一行），宽度可以让
        return QSize(0, QFontMetrics(font()).height());
    }

protected:
    void resizeEvent(QResizeEvent *e) override
    {
        QLabel::resizeEvent(e);
        updateElide();
    }

    void changeEvent(QEvent *e) override
    {
        QLabel::changeEvent(e);
        // 样式表里的 font-size 是走 FontChange 生效的 → 字体一变就得按新字重算
        if (e->type() == QEvent::FontChange)
            updateElide();
    }

private:
    void updateElide()
    {
        QLabel::setText(QFontMetrics(font()).elidedText(m_full, Qt::ElideRight, qMax(0, width())));
    }

    QString m_full;   // 完整文本（当前显示的可能是省略版）
};

// ======================== 图标字段：图片 / emoji / 单个汉字 ========================
// 规则与 ui/pluginpage.cpp 里的同名函数完全一致（那边是插件列表页）：
//   · 先试 QPixmap，能加载就是图片；加载不出来再看是不是「短文本」→ 当文字图标；
//   · 文字只取第一个字形（QTextBoundaryFinder，不能 left(1)：emoji 是代理对，
//     硬切会出半个字符变方块；组合 emoji / 国旗也能整块取出）；
//   · 字号必须走 HTML 内联样式（全局 `QWidget{font-size:13px}` 的 QSS 会盖掉 setFont），
//     居中也要写在 HTML 里（富文本段落默认左对齐）。
static bool qcLooksLikeTextIcon(const QString &raw)
{
    const QString t = raw.trimmed();
    if (t.isEmpty() || t.size() > 32) return false;         // 路径 / URL 一定有分隔符，这层只是兜底
    if (t.contains(QLatin1Char('/')) || t.contains(QLatin1Char('\\'))
        || t.contains(QLatin1Char(':')) || t.contains(QLatin1Char('.')))
        return false;                                        // 协议 / 盘符 / 分隔符 / 扩展名
    return true;
}

static QString qcFirstGrapheme(const QString &s)
{
    const QString t = s.trimmed();
    if (t.isEmpty()) return QString();
    QTextBoundaryFinder bf(QTextBoundaryFinder::Grapheme, t);
    const int end = bf.toNextBoundary();
    return end > 0 ? t.left(end) : t.left(1);
}

// 画到 48px 的图标位：字号 ≈ 0.62×框高，边框沿用「无图标」时那套浅蓝圆角，视觉统一
static void qcApplyTextIcon(QLabel *lb, const QString &text, int boxPx)
{
    if (!lb) return;
    const QString ch = qcFirstGrapheme(text);
    if (ch.isEmpty()) { lb->clear(); return; }

    const int px = qMax(12, qRound(boxPx * 0.62));
    lb->setTextFormat(Qt::RichText);
    lb->setText(QStringLiteral("<div align=\"center\" style=\"font-size:%1px;\">%2</div>")
                    .arg(px)
                    .arg(ch.toHtmlEscaped()));
    lb->setAlignment(Qt::AlignCenter);
    lb->setStyleSheet("border: 2px solid #82B1FF; border-radius: 8px; background: transparent;");
}

// ======================== PluginCard 实现 ========================
PluginCard::PluginCard(const PluginInfo2 &info, QWidget *parent)
    : QWidget(parent), m_info(info) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

    QHBoxLayout *layout = new QHBoxLayout(this);
    layout->setContentsMargins(5, 5, 5, 5);
    layout->setSpacing(5);

    // 图标
    m_iconLabel = new QLabel;
    m_iconLabel->setFixedSize(48, 48);
    m_iconLabel->setScaledContents(true);
    QPixmap pix(info.iconPath);

    if (pix.isNull() && qcLooksLikeTextIcon(info.iconPath)) {
        // 市场 JSON 里 icon 写的就是一个 emoji / 单个汉字 → 直接画文字
        qcApplyTextIcon(m_iconLabel, info.iconPath, 48);
    } else if (pix.isNull()) {
        QPixmap fallback(48, 48);
        fallback.fill(Qt::transparent); // 填充透明（如果需要白底可以改为 Qt::white）

        QPainter painter(&fallback);
        painter.setRenderHint(QPainter::Antialiasing); // 开启抗锯齿，让圆角平滑

        // 设置边框画笔：浅蓝色，线宽2像素
        QPen pen(QColor("#82B1FF")); // 这里的颜色你可以用取色器吸取图片的颜色
        pen.setWidth(2);
        painter.setPen(pen);

        // 设置内部不填充
        painter.setBrush(Qt::NoBrush);

        // 绘制圆角矩形。注意：rect要往里缩1像素，防止2px的边框被边缘裁剪
        QRect rect = fallback.rect().adjusted(1, 1, -1, -1);
        painter.drawRoundedRect(rect, 8, 8); // 8 是圆角的半径，可自行调整

        m_iconLabel->setPixmap(fallback);
    } else {
        m_iconLabel->setPixmap(pix);
    }

    QVBoxLayout *infoLayout = new QVBoxLayout;
    infoLayout->setSpacing(2);

    // 名称行
    QString nameText = info.name;
    if (info.isInstalled) {
        nameText += " [已安装]";
    }
    m_nameLabel = new QLabel(nameText);
    m_nameLabel->setStyleSheet("background: transparent; font-weight: bold; font-size: 14px; color: black;");

    // 备注行（说明）
    // ⚠ 市场 JSON 的 remark 是作者手写的，**里面可能带换行**（手动折行）。
    //   QLabel 会把 '\n' 当换行渲染成多行，但卡片高度是按 `item->setSizeHint(card->sizeHint())`
    //   取的一次值定死的 —— 多出来的行会把「名称 / 标签」挤到一起（就是"说明一换行就显示异常"）。
    //   这里统一压成**单行**：所有连续空白（含 \r \n \t）压成一个空格，再去掉首尾空白。
    //   （QString::simplified() 正好干这件事，中文不受影响。）
    const QString remarkOneLine = info.remark.simplified();
    m_remarkLabel = new ElidedLabel(remarkOneLine);
    // 万一 remark 里有 '<' '&' 之类，别让 QLabel 按富文本解析（那会再引入一次"渲染 ≠ sizeHint"）
    m_remarkLabel->setTextFormat(Qt::PlainText);
    // ⚠ 样式表必须带 #objectName：不带选择器的声明块等价于「本控件 + 所有后代」，
    //   而下面 setToolTip 会让 QTipLabel 成为它的子窗口 → 继承 `background: transparent`，
    //   tooltip 就露出发黑的原生底色（表现：只有「说明」这一行的悬停提示是黑框）。
    m_remarkLabel->setObjectName("qcMarketRemark");
    m_remarkLabel->setStyleSheet("#qcMarketRemark { background: transparent; color: #666; font-size: 12px; }");
    // 被省略掉的部分挂 tooltip 里，信息不丢
    if (!info.remark.trimmed().isEmpty())
        m_remarkLabel->setToolTip(info.remark.trimmed());

    // ----- 标签 + 版本信息 同一行（水平布局）-----
    QHBoxLayout *tagVersionLayout = new QHBoxLayout;
    tagVersionLayout->setSpacing(3);

    // 标签（tags）
    m_tagLabel = new QLabel(info.tags.join(" · "));
    m_tagLabel->setStyleSheet("background: transparent; color: #1E90FF; font-size: 11px;");

    // 版本信息
    QString versionText;

    // 入口文件只有原生库（DLL / DLL32）才显示：JSON 的 index 按当前平台补后缀
    // （纯白世界 → 纯白世界.dll / 纯白世界.so）。Python / JS 没有 index 字段，
    // 入口由包内的 main.py / main.js 决定，这里不显示这一项。
    QString entryText;
    if (PluginMarketMeta::isNativeType(info.type)) {
        const QString entry = PluginMarketMeta::entryFileName(
            info.index.isEmpty() ? info.name : info.index);
        if (!entry.isEmpty()) entryText = QString("入口: %1").arg(entry);
    }

    if (info.isInstalled) {
        versionText = QString("已安装: %1").arg(info.installedVersionName.isEmpty() ? "未知" : info.installedVersionName);
        if (!info.versionName.isEmpty()) {
            versionText += QString(" | 最新: %1").arg(info.versionName);
        }
        if (info.hasUpdate) {
            versionText += " ⚡ 有更新";
        }
    } else {
        if (!info.versionName.isEmpty()) {
            versionText = QString("最新: %1").arg(info.versionName);
        }
    }
    if (!entryText.isEmpty()) {
        versionText += versionText.isEmpty() ? entryText : " | " + entryText;
    }
    m_versionLabel = new QLabel(versionText);
    m_versionLabel->setStyleSheet("background: transparent; color: #888; font-size: 11px;");
    if (info.hasUpdate && info.isInstalled) {
        m_versionLabel->setStyleSheet("background: transparent; color: #FF6B00; font-size: 11px; font-weight: bold;");
    }

    // 将标签和版本信息加入水平布局，版本信息靠右（添加伸缩）

    QString color;
    if (info.type == "Python") color = "#2EE89F";
    else if (info.type == "DLL") color = "#FFA500";
    else if (info.type == "DLL32") color = "#FF6347";
    else if (info.type == "JS") color = "#97CEEB";
    else color = "#CCCCCC"; // 默认灰色

    QLabel *bq_type = new QLabel(" " + info.type + " ");
    bq_type->setStyleSheet(QString("background-color: %1;").arg(color));




    QLabel *author = new QLabel(" " + info.author + " ");
    author->setStyleSheet("background-color: #DFA9F1;");




    // 本平台可用性徽标：原生库缺当前平台的包时标出来，安装按钮同时置灰（见 updateStatus）
    if (!PluginMarketMeta::availableOnThisPlatform(info)) {
        QLabel *bq_plat = new QLabel(" 本平台暂无 ");
        bq_plat->setStyleSheet("background-color: #DDDDDD; color: #666666;");
        tagVersionLayout->addWidget(bq_plat);
    }



    tagVersionLayout->addWidget(m_tagLabel);
    tagVersionLayout->addWidget(m_versionLabel);

    tagVersionLayout->addStretch();
    // 将各行加入 infoLayout


    QHBoxLayout *tagVersionLayout2 = new QHBoxLayout;
    tagVersionLayout2->setContentsMargins(0, 0, 0, 0);
    tagVersionLayout2->setSpacing(3);
    tagVersionLayout2->addWidget(m_nameLabel);
    tagVersionLayout2->addWidget(bq_type);
    tagVersionLayout2->addWidget(author);
    tagVersionLayout2->addStretch();
    infoLayout->addLayout(tagVersionLayout2);
    infoLayout->addWidget(m_remarkLabel);
    infoLayout->addLayout(tagVersionLayout);   // 这里替换原来的单独标签行

    // 操作按钮（右侧）
    QVBoxLayout *btnLayout = new QVBoxLayout;
    m_actionBtn = new QPushButton;
    m_actionBtn->setObjectName("qcMarketActionBtn");   // 下面 setStyleSheet 必须带 #id，见 updateStatus 注释
    m_actionBtn->setFixedSize(80, 28);
    updateStatus(info.isInstalled);

    m_detailBtn = new QPushButton("详情");



    btnLayout->addWidget(m_actionBtn);
    btnLayout->addWidget(m_detailBtn);
    btnLayout->setSpacing(6);

    layout->addWidget(m_iconLabel);
    layout->addLayout(infoLayout);
    layout->addStretch();
    layout->addLayout(btnLayout);

    connect(m_actionBtn, &QPushButton::clicked, this, &PluginCard::onActionBtn);
    connect(m_detailBtn, &QPushButton::clicked, this, &PluginCard::onDetailBtn);
}
void PluginCard::updateStatus(bool installed) {
    m_info.isInstalled = installed;

    if (!PluginMarketMeta::availableOnThisPlatform(m_info)) {
        m_actionBtn->setText("无本平台版本");
        m_actionBtn->setToolTip(QStringLiteral("市场里没有 %1 版本的数据"
                                               "（downloadUrl_linux 为空）")
                                    .arg(PluginMarketMeta::platformName()));
        m_actionBtn->setEnabled(false);
    } else if (installed) {
        // 已经装了 → 这个按钮是"重新下载 + 热重载"（会先卸载旧实例再覆盖，不会再报"已载入"）。
        // 文案两字是为了适配 80px 的固定宽度。有新版时突出显示。
        const bool hasNew = m_info.hasUpdate;
        m_actionBtn->setText(hasNew ? "更新" : "重装");
        m_actionBtn->setToolTip(hasNew
                                    ? QStringLiteral("已安装 %1，市场最新 %2 —— 点击下载并热重载")
                                          .arg(m_info.installedVersionName.isEmpty() ? QStringLiteral("未知")
                                                                                     : m_info.installedVersionName,
                                               m_info.versionName)
                                    : QStringLiteral("重新下载并热重载该插件"));
        // ⚠ 必须带 #objectName：不带选择器的声明块会**向下传给所有子控件**，
        //   而 tooltip（QTipLabel）就是这个按钮的子窗口 → 文字被染成橙色。
        m_actionBtn->setStyleSheet(hasNew ? "#qcMarketActionBtn { color: #FF6B00; font-weight: bold; }"
                                          : QString());
        m_actionBtn->setEnabled(true);
    } else {
        m_actionBtn->setText("安装");
        m_actionBtn->setStyleSheet(QString());
        m_actionBtn->setEnabled(true);
    }
}

void PluginCard::onActionBtn() {
    emit installClicked(m_info.id);
}

void PluginCard::onDetailBtn() {
    emit detailClicked(m_info.detailUrl);
}

// ======================== PluginMarketWindow 实现 ========================
PluginMarketWindow::PluginMarketWindow(QWidget *parent)
    : QDialog(parent), m_currentTabIndex(0) {
    setWindowTitle("插件市场");
    resize(950, 650);
    setMinimumSize(850, 500);
    setupUI();
    refreshList();
    applyStyleSheet();
}

PluginMarketWindow::~PluginMarketWindow() {}

void PluginMarketWindow::setupUI() {
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(8);
    setWindowFlags(Qt::Window | Qt::WindowCloseButtonHint | Qt::WindowMinMaxButtonsHint);
    // ----- 顶部工具栏 -----
    QFrame *toolBar = new QFrame;
    toolBar->setFrameShape(QFrame::StyledPanel);
    toolBar->setFixedHeight(50);
    QHBoxLayout *toolLayout = new QHBoxLayout(toolBar);

    m_searchEdit = new QLineEdit;
    m_searchEdit->setPlaceholderText("搜索插件...");
    m_searchEdit->setFixedWidth(200);

    m_categoryCombo = new QComboBox;
    m_categoryCombo->addItem("全部");
    m_categoryCombo->addItem("官方");
    m_categoryCombo->addItem("社区");
    m_categoryCombo->addItem("工具");
    m_categoryCombo->addItem("娱乐");

    m_categoryCombo->addItem("视频");
    m_categoryCombo->addItem("音频");
    m_categoryCombo->addItem("图片");

    m_categoryCombo->addItem("游戏");
    m_categoryCombo->addItem("小游戏");

    // 平台标签（市场加载时会按包地址自动补进 tags：windows / linux）
    m_categoryCombo->addItem("Windows");
    m_categoryCombo->addItem("Linux");

    m_categoryCombo->setFixedWidth(120);




    m_plugin_type = new QComboBox;
    m_plugin_type->addItem("全部");
    m_plugin_type->addItem("Python");
    m_plugin_type->addItem("DLL");
    m_plugin_type->addItem("DLL32");
    m_plugin_type->addItem("JS");
    m_plugin_type->setFixedWidth(120);



    m_refreshBtn = new QPushButton("刷新");
    m_refreshBtn->setFixedWidth(80);

    // 一键更新：把「可更新」里所有本平台有包的插件依次更新（串行，见 updateNextInQueue 注释）
    m_updateAllBtn = new QPushButton("一键更新");
    m_updateAllBtn->setFixedWidth(100);
    m_updateAllBtn->setToolTip("依次更新所有可更新插件（一个一个装，不会并发装依赖）");

    QPushButton *closeBtn = new QPushButton("关闭");
    closeBtn->setFixedWidth(80);

    toolLayout->addWidget(m_searchEdit);
    toolLayout->addWidget(m_categoryCombo);
    toolLayout->addWidget(m_plugin_type);
    toolLayout->addWidget(m_refreshBtn);
    toolLayout->addStretch();
    toolLayout->addWidget(m_updateAllBtn);
    toolLayout->addWidget(closeBtn);

    mainLayout->addWidget(toolBar);

    // ----- Tab切换 -----
    // ⚠ 顺序必须与头文件里的 MarketTab 枚举一致（TabAvailable / TabNotInstalled / TabInstalled / TabHasUpdate）
    QTabBar *tabBar = new QTabBar;
    tabBar->addTab("可用插件");
    tabBar->addTab("未安装");
    tabBar->addTab("已安装");
    tabBar->addTab("可更新");
    tabBar->setExpanding(false);
    tabBar->setDrawBase(false);
    mainLayout->addWidget(tabBar);
    connect(tabBar, &QTabBar::currentChanged, this, &PluginMarketWindow::onTabChanged);

    // ----- 列表区域 -----
    m_listWidget = new QListWidget;
    m_listWidget->setSpacing(4);
    mainLayout->addWidget(m_listWidget);

    // ----- 底部状态栏 -----
    m_statusLabel = new QLabel("就绪");
    m_statusLabel->setStyleSheet("color: #888; padding: 4px;");
    mainLayout->addWidget(m_statusLabel);

    // 连接信号
    connect(m_searchEdit, &QLineEdit::textChanged, this, &PluginMarketWindow::onSearchChanged);
    connect(m_categoryCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PluginMarketWindow::onCategoryChanged);
    connect(m_plugin_type, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &PluginMarketWindow::onCategoryChanged2);
   // connect(m_tabWidget, &QTabWidget::currentChanged, this, &PluginMarketWindow::onTabChanged);
    connect(m_refreshBtn, &QPushButton::clicked, this, &PluginMarketWindow::refreshList);
    connect(m_updateAllBtn, &QPushButton::clicked, this, &PluginMarketWindow::onUpdateAllClicked);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    m_networkManager = new QNetworkAccessManager(this);

    // 连接 finished 信号到处理槽函数
    connect(m_networkManager, &QNetworkAccessManager::finished,
            this, &PluginMarketWindow::onReplyFinished);
    fetchPluginsFromGitee();
}



void PluginMarketWindow::refreshList() {
    // 实际可重新从网络拉取
    filterAndDisplay();
}

void PluginMarketWindow::onSearchChanged(const QString &text) {
    m_currentKeyword = text;
    filterAndDisplay();
}

void PluginMarketWindow::onCategoryChanged(int index) {
    m_currentCategory = (index == 0) ? "" : m_categoryCombo->currentText();
    filterAndDisplay();
}
void PluginMarketWindow::onCategoryChanged2(int index) {

    m_plugin_type_str = (index == 0) ? "" : m_plugin_type->currentText();
    filterAndDisplay();
}
void PluginMarketWindow::onTabChanged(int index) {
    m_currentTabIndex = index;
    filterAndDisplay();
}
void PluginMarketWindow::filterAndDisplay() {
    m_listWidget->clear();
    int count = 0;
    int unavailable = 0;   // 当前平台上没有可用包的插件数（按钮会置灰）

    // 1. 先计算已安装总数（从 m_pluginList 读取）
    int installedTotal = m_pluginList.size(); // 如果 m_pluginList 就是已安装列表的话

    for (PluginInfo2 &info : m_allPlugins) {

        // 标签筛选（大小写不敏感：市场自动补的 windows / linux 与下拉框的 Windows / Linux 要能对上）
        if (!m_currentCategory.isEmpty()) {
            bool tagHit = false;
            for (const QString &t : std::as_const(info.tags)) {
                if (t.compare(m_currentCategory, Qt::CaseInsensitive) == 0) { tagHit = true; break; }
            }
            if (!tagHit) continue;
        }
        if(m_plugin_type_str !="全部" && !m_plugin_type_str.isEmpty())
        {
            if(m_plugin_type_str != info.type) continue;
        }
        if (!m_currentKeyword.isEmpty() && !info.name.contains(m_currentKeyword, Qt::CaseInsensitive))
            continue;

        // 从 m_pluginList 中匹配是否已安装
        bool isInstalled = false;
        int installedVer = 0;
        for (const auto &p : std::as_const(m_pluginList)) {
            if (info.id == p.id) {
                isInstalled = true;
                installedVer = p.version_int; // 假设你的已安装列表有这个字段
                info.installedVersionName =p.version;
                break;
            }
        }
        info.isInstalled = isInstalled;
        if (isInstalled) {
            info.hasUpdate = (info.versionCode > installedVer);
        } else {
            info.hasUpdate = false;
        }

        // Tab 过滤
        if (m_currentTabIndex == TabNotInstalled && info.isInstalled)  continue;
        if (m_currentTabIndex == TabInstalled    && !info.isInstalled) continue;
        if (m_currentTabIndex == TabHasUpdate    && !info.hasUpdate)   continue;

        if (!PluginMarketMeta::availableOnThisPlatform(info)) ++unavailable;

        // 创建卡片
        PluginCard *card = new PluginCard(info);
        QListWidgetItem *item = new QListWidgetItem(m_listWidget);
        // ⚠ 先 ensurePolished()：卡片里的字号是**样式表**给的（name 14px / remark 12px / 标签 11px），
        //   样式表字体要等 polish 才落到控件上。不先 polish 就取 sizeHint，拿到的是默认字体算的高度
        //   （偏小），而 setItemWidget 之后就按这个高度定死了 —— 渲染时字更高 → 行与行挤在一起重叠。
        //   QWidget::ensurePolished() 会**递归**处理子控件，所以调卡片一次就够。
        card->ensurePolished();
        item->setSizeHint(card->sizeHint());
        m_listWidget->setItemWidget(item, card);

        connect(card, &PluginCard::installClicked, this, &PluginMarketWindow::onInstallRequested);
        connect(card, &PluginCard::detailClicked, this, &PluginMarketWindow::onOpenDetail);

        count++;
    }

    // 2. 更新状态栏
    m_statusLabel->setText(QString("共 %1 个插件 (已安装 %2%3)")
                               .arg(count)
                               .arg(installedTotal)
                               .arg(unavailable > 0
                                        ? QString("，本平台暂无 %1").arg(unavailable)
                                        : QString()));
}


// 市场 JSON 的 type → 内部插件类型（0=Python / 1=x64 原生库 / 2=DLL32 / 3=JS，-1=认不出）。
// ⚠ 安装类型必须**跟着这次安装自己的 info** 走，不能再用窗口成员 Installed_type：
//   那个成员是「谁最后点了安装就是谁」的共享状态，一键更新 / 并发安装时，
//   后面的 Python 安装会把前面 DLL 安装的类型覆盖掉 → 解压完按错误的入口去加载。
static int marketTypeCode(const QString &type)
{
    if (type.compare(QLatin1String("DLL32"), Qt::CaseInsensitive) == 0) return 2;
    if (PluginMarketMeta::isNativeType(type))                           return 1;
    if (type.compare(QLatin1String("Python"), Qt::CaseInsensitive) == 0) return 0;
    if (type.compare(QLatin1String("JS"), Qt::CaseInsensitive) == 0)     return 3;
    return -1;
}

void PluginMarketWindow::onInstallRequested(const QString &id)
{
    installPluginById(id);   // 单卡按钮：失败时下面自己已经弹过框了，这里不用管返回值
}

bool PluginMarketWindow::installPluginById(const QString &id) {
    // 查找插件
    PluginInfo2 *targetInfo = nullptr;
    for (auto &info : m_allPlugins) {
        if (info.id == id) {
            targetInfo = &info;
            break;
        }
    }
    if (!targetInfo) {
        QMessageBox::warning(this, "错误", "未找到插件信息");
        return false;
    }

    // 检查下载链接：按当前平台挑包（原生库 = downloadUrl / downloadUrl_linux，Python / JS = 通用 downloadUrl）
    const QString dlUrl = PluginMarketMeta::activeDownloadUrl(*targetInfo);
    if (dlUrl.isEmpty()) {
        QMessageBox::warning(this, "无法安装",
                             QString("「%1」暂无 %2 版本的包，无法在当前平台安装。\n\n"
                                     "（市场里该插件的 %3 为空；"
                                     "Python / JS 插件会默认复用通用包，原生库必须各自提供对应平台的包）")
                                 .arg(targetInfo->name,
                                      PluginMarketMeta::platformName(),
                                      PluginMarketMeta::downloadUrlFieldName(targetInfo->type)));
        return false;
    }

    // 解压工具预检查
    // 平台差异统一在 plugin/plugininstaller.h 里的 resolveSevenZip()，
    // 这条预检查以前只认 7zz/7z，在只装了 7za 的 Linux 上会误拦（下面 finishInstall 却认得 7za）。
    {
        QString zipErr;
        if (PluginInstaller::resolveSevenZip(&zipErr).isEmpty()) {
            QMessageBox::warning(this, "错误", zipErr);
            return false;
        }
    }
    // 类型映射：0=Python / 1=x64 原生库 / 2=DLL32（走 32 位桥接）/ 3=JS
    // 原生库用 PluginMarketMeta::isNativeType 判定（大小写不敏感），与 index / 平台包的
    // 判断口径保持一致；认不出的类型保持 -1，走"未知类型，已解压"提示，不当原生库硬加载。
    // ⚠ 这里**不再**往窗口成员里存类型：解压完成时要按「这次安装自己的 info」重新算
    //   （marketTypeCode()），否则一键更新 / 并发安装会被后一个安装覆盖。
    // 准备临时文件路径
    QString tempZipPath = "tmp/market" + targetInfo->id + ".zip";
    QFile *tempFile = new QFile(tempZipPath, this);
    if (tempFile->exists()) {
        tempFile->remove();
    }
    if (!tempFile->open(QIODevice::WriteOnly)) {
        QMessageBox::warning(this, "错误", "无法创建临时文件");
        delete tempFile;
        return false;
    }
    tempFile->close(); // 先关闭，等下载完成再打开写入
    startDownload(targetInfo, QUrl(dlUrl), 0);
    return true;       // 已进入下载流程（成败由 finishOneUpdateStep 收口）
}


// ---------------------------------------------------------------------------
// 一键更新
// ---------------------------------------------------------------------------
// 「可更新」里所有本平台有包的插件排成队列，**一个装完再装下一个**。
// 为什么必须串行：Python 插件的 pip install 都写同一个 site-packages，
// 装到一半又去解压另一个包也会互相踩；而且每个安装都会弹自己的进度框，并发起来没法看。
void PluginMarketWindow::onUpdateAllClicked()
{
    // 再点一次 = 停：清空队列（**当前正在装的那个不打断**，等它自己收口）
    if (m_batchUpdating) {
        m_updateQueue.clear();
        m_batchUpdating = false;
        if (m_updateAllBtn) m_updateAllBtn->setText("一键更新");
        m_statusLabel->setText("已取消剩下的更新（当前这个装完就停）");
        return;
    }

    QStringList ids;
    for (const PluginInfo2 &p : std::as_const(m_allPlugins)) {
        if (!p.isInstalled || !p.hasUpdate) continue;                 // 没装 / 已是最新
        if (!PluginMarketMeta::availableOnThisPlatform(p)) continue;  // 本平台没包，装了也白装
        ids << p.id;
    }
    if (ids.isEmpty()) {
        QMessageBox::information(this, "一键更新", "当前没有需要更新的插件。");
        return;
    }

    m_updateQueue = ids;
    m_batchUpdating = true;
    if (m_updateAllBtn) m_updateAllBtn->setText("取消更新");
    updateNextInQueue();
}

void PluginMarketWindow::updateNextInQueue()
{
    if (!m_batchUpdating) return;

    while (!m_updateQueue.isEmpty()) {
        const QString id = m_updateQueue.takeFirst();

        QString name = id;
        for (const PluginInfo2 &p : std::as_const(m_allPlugins)) {
            if (p.id == id) { name = p.name; break; }
        }
        m_statusLabel->setText(QString("正在更新 %1（还剩 %2 个）…")
                                   .arg(name).arg(m_updateQueue.size()));

        // 起不来的（缺链接 / 找不到解压工具 / 找不到插件）会返回 false，
        // 这里直接跳过接着下一个，别把整个队列卡死在这一个上。
        if (installPluginById(id)) return;   // 已进入下载流程 → 等 finishOneUpdateStep 收口
    }

    m_batchUpdating = false;
    if (m_updateAllBtn) m_updateAllBtn->setText("一键更新");
    m_statusLabel->setText("一键更新结束");
}

// 一次安装的终态统一收口：成功 / 下载失败 / 解压失败 / 取消 / 重定向超限都会走到这里。
void PluginMarketWindow::finishOneUpdateStep()
{
    // 刷新列表：刚装完的那个会从「未安装」/「可更新」里挪走
    // （isInstalled / hasUpdate 是 filterAndDisplay 每次按 m_pluginList 重算的）
    filterAndDisplay();

    if (!m_batchUpdating) return;
    // 排到事件循环里再开下一个：这里是 7z / 下载回调内部，直接递归会一直压栈、
    // 而且当前的回调还没收尾就弹下一个进度框。
    QTimer::singleShot(0, this, &PluginMarketWindow::updateNextInQueue);
}

void PluginMarketWindow::startDownload(PluginInfo2 *info, const QUrl &url, int redirectDepth) {
    // 防止无限重定向
    const int MAX_REDIRECT = 5;
    if (redirectDepth > MAX_REDIRECT) {
        QMessageBox::warning(this, "错误", "下载重定向次数过多，请检查链接");
        finishOneUpdateStep();     // 批量更新时这一步算失败，接着装下一个
        return;
    }

    // 创建临时文件路径
    QString tempZipPath = "tmp/market" + info->id + ".zip";
    QFile tempFile(tempZipPath);
    if (tempFile.exists()) {
        tempFile.remove();
    }

    // 创建进度对话框
    QProgressDialog *progress = new QProgressDialog("正在下载 " + info->name + " ...", "取消", 0, 100, this);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(0);
    progress->show();

    // 网络管理器
    QNetworkAccessManager *manager = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "Qt Plugin Market/1.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);

    QPointer<QNetworkReply> reply = manager->get(request);

    // 下载进度
    connect(reply, &QNetworkReply::downloadProgress, this, [progress](qint64 received, qint64 total) {
        if (!progress) return;
        if (total > 0) {
            progress->setValue(static_cast<int>((received * 100) / total));
        } else {
            progress->setValue(0);
        }
        QApplication::processEvents();
    });

    // 下载完成
    connect(reply, &QNetworkReply::finished, this, [=]() mutable {
        if (reply.isNull()) {
            progress->deleteLater();
            manager->deleteLater();
            finishOneUpdateStep();
            return;
        }

        // 处理 HTTP 重定向
        QVariant redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute);
        if (!redirect.isNull()) {
            QUrl newUrl = reply->url().resolved(redirect.toUrl());
            reply->deleteLater();
            manager->deleteLater();
            progress->deleteLater();
            // 递归重试
            startDownload(info, newUrl, redirectDepth + 1);
            return;
        }

        // 检查是否有错误
        if (reply->error() != QNetworkReply::NoError) {
            QMessageBox::warning(this, "下载失败", QString("下载出错：%1").arg(reply->errorString()));
            reply->deleteLater();
            manager->deleteLater();
            progress->deleteLater();
            finishOneUpdateStep();
            return;
        }

        // 读取数据
        QByteArray data = reply->readAll();
        reply->deleteLater();
        manager->deleteLater();

        // 检查是否为 HTML 重定向页面（Gitee 常见）
        QString content = QString::fromUtf8(data);
        if (content.contains("redirected") && content.contains("<a href=")) {
            QRegularExpression rx("<a\\s+href\\s*=\\s*\"([^\"]+)\"");
            QRegularExpressionMatch match = rx.match(content);
            if (match.hasMatch()) {
                QString newUrl = match.captured(1);
                progress->deleteLater();
                // 递归重试
                startDownload(info, QUrl(newUrl), redirectDepth + 1);
                return;
            }
        }

        // 如果用户取消了下载
        if (progress->wasCanceled()) {
            progress->deleteLater();
            finishOneUpdateStep();
            return;
        }

        // 写入文件
        QFile outFile(tempZipPath);
        if (!outFile.open(QIODevice::WriteOnly)) {
            QMessageBox::warning(this, "错误", "无法写入临时文件");
            progress->deleteLater();
            finishOneUpdateStep();
            return;
        }
        outFile.write(data);
        outFile.close();

        // 下载成功，进入解压阶段
        finishInstall(info, tempZipPath, progress);
    });

    // 取消下载
    connect(progress, &QProgressDialog::canceled, this, [=]() {
        if (!reply.isNull() && reply->isRunning()) {
            reply->abort();
        }
        // 清理会在 finished 中处理
    });
}

void PluginMarketWindow::finishInstall(PluginInfo2 *info, const QString &zipPath, QProgressDialog *progress)
{

    // 解压工具定位：平台差异统一在 plugin/plugininstaller.h（Windows 用程序目录的
    // 7za.exe；Linux/macOS 按 7zz → 7z → 7za 顺序查 PATH 再兜底固定路径）
    QString zipLocateErr;
    const QString sevenZipPath = PluginInstaller::resolveSevenZip(&zipLocateErr);
    if (sevenZipPath.isEmpty()) {
        QMessageBox::warning(this, "错误", zipLocateErr);
        progress->deleteLater();
        finishOneUpdateStep();
        return;
    }
    // 2. 其余逻辑与原代码完全一致
    progress->setLabelText("正在解压 " + info->name + " ...");
    progress->setValue(0);

    // 落地目录名走 PluginInstaller::installDirName()：会过滤文件系统非法字符
    // （插件名里带 * ? : 之类时 mkpath 会直接失败），并与 #安装插件 / WebUI 的落地目录保持一致，
    // 避免同名插件被装进两个不同的目录。
    QString targetDir = QCoreApplication::applicationDirPath() + "/plugins/"
                        + PluginInstaller::installDirName(*info) + "/";
    QDir().mkpath(targetDir);

    // ==================== 重新安装：覆盖前先卸载旧实例 ====================
    // 7z 的 `-aoa` 是"全部覆盖"，但 Windows 上**被占用的文件覆盖会失败**：
    //   · 原生库插件：主库虽然被复制到 p_tmp 再加载，**同目录的依赖 DLL 却是从原目录 LoadLibrary 的**；
    //   · Python 插件：包里的 .pyd 被 CPython import 之后不会释放。
    // 这两种情况下 7z 会报"无法打开输出文件" → 解压整体失败 → 重装永远做不成。
    // 所以覆盖之前把已载入的旧插件先卸掉。
    // ⚠ 必须用 uninstall_PluginForReinstall(index)：它不弹确认框（区别于 uninstall_Plugin(int)），
    //   而且会先把旧插件的**启用态**记下来 —— 覆盖完重新加载时 LoadPlugin 会还原，
    //   否则 Python / JS 走 doLoadPythonPlugin / doLoadPlugin（内部 enabled=false），
    //   更新完插件在列表里就变成「禁用」了。
    const int oldIndex = pluginPage
                             ? pluginPage->findPluginIndexByIdentity(info->id, info->name)
                             : -1;
    const bool unloadedOld = (oldIndex >= 0);
    if (unloadedOld) pluginPage->uninstall_PluginForReinstall(oldIndex);

    QStringList args;
    args << "x" << zipPath << "-o" + targetDir << "-y" << "-aoa";

    QProcess *process = new QProcess(this);
    process->setProgram(sevenZipPath);
    process->setArguments(args);
    process->start();

    // 进度读取（与原代码相同）
    connect(process, &QProcess::readyReadStandardOutput, this, [progress, this]() {
        if (!progress) return;
        QProcess *p = qobject_cast<QProcess*>(sender());
        if (!p) return;
        QString log = QString::fromLocal8Bit(p->readAllStandardOutput());
        QRegularExpression rx("(\\d+)%");
        QRegularExpressionMatch match = rx.match(log);
        if (match.hasMatch()) {
            int percent = match.captured(1).toInt();
            progress->setValue(percent);
            QApplication::processEvents();
        }
    });

    // 完成处理（与原代码基本相同，仅需注意 progress 可能为空）
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [=](int exitCode, QProcess::ExitStatus status) {
                process->deleteLater();

                if (progress->wasCanceled()) {
                    QDir targetDirObj(targetDir);
                    targetDirObj.removeRecursively();
                    QFile::remove(zipPath);
                    progress->deleteLater();
                    // 旧插件是在覆盖前卸载的，取消后不会自动回来 —— 得告诉用户一声
                    if (unloadedOld)
                        QMessageBox::information(this, "已取消安装",
                                                 "已取消。原插件在覆盖之前已被卸载，如需继续使用请重新点击安装。");
                    finishOneUpdateStep();
                    return;
                }

                if (exitCode != 0 || status != QProcess::NormalExit) {
                    QByteArray err = process->readAllStandardError();
                    QString errMsg = QString::fromLocal8Bit(err);
                    if (unloadedOld)
                        errMsg += "\n\n（原插件已在覆盖前卸载，请重新点击安装；"
                                  "若反复失败，通常是插件目录里的 dll / pyd 仍被占用）";
                    QMessageBox::warning(this, "解压失败", QString("7z 解压出错：%1").arg(errMsg));
                    QDir targetDirObj(targetDir);
                    targetDirObj.removeRecursively();
                    QFile::remove(zipPath);
                    progress->deleteLater();
                    finishOneUpdateStep();
                    return;
                }

                // 后续安装逻辑
                // Python / JS 必须走会补依赖的入口（pip install / npm install），
                // 裸 LoadPlugin 不补依赖，带 requirements.txt / package.json 的插件会因缺包加载失败。
                // 传绝对目录 targetDir：这两个函数内部用 QFile::exists(dir + "/main.py") 和
                // setWorkingDirectory(dir)，相对路径会依赖进程的当前工作目录，不可靠。
                QString uiTitle, uiMsg;
                bool uiOk = true;

                // 类型按**这次安装自己的 info** 算（不能用窗口成员，一键更新时会被覆盖）
                const int ptype = marketTypeCode(info->type);
                // pip / npm 的完成是**异步**的：要等 onLog 的 isFinal 才算这一步结束，
                // 否则会立刻接着装下一个，两个 pip 同时往同一个 site-packages 里写。
                // 只有真的存在依赖清单时才走异步等待（没有清单那两个函数是同步加载的）。
                bool waitDepInstall = false;
                QPointer<PluginMarketWindow> self(this);
                auto continueAfterLoad = [self]() {
                    if (!self) return;
                    // singleShot(0)：排到 doLoadPythonPlugin / doLoadPlugin 之后再走下一步
                    QTimer::singleShot(0, self.data(), [self]() {
                        if (self) self->finishOneUpdateStep();
                    });
                };

                if (ptype == 0) {
                    if (QFile::exists(targetDir + "requirements.txt")) {
                        waitDepInstall = true;
                        pluginPage->LoadPlugin_Python_pip(targetDir,
                            [continueAfterLoad](const QString &, bool, bool isFinal) {
                                if (isFinal) continueAfterLoad();
                            });
                    } else {
                        pluginPage->LoadPlugin_Python_pip(targetDir);
                    }
                } else if (ptype == 3) {
                    if (QFile::exists(targetDir + "package.json")) {
                        waitDepInstall = true;
                        pluginPage->npmJSpk(targetDir,
                            [continueAfterLoad](const QString &, bool, bool isFinal) {
                                if (isFinal) continueAfterLoad();
                            });
                    } else {
                        pluginPage->npmJSpk(targetDir);
                    }
                } else if (ptype == 1 || ptype == 2) {

                    QString entry;
                    const QString loadErr = installNativePlugin(info, targetDir, &entry);
                    if (loadErr.isEmpty()) {
                        uiTitle = "安装完成";
                        uiMsg = QString("%1 已安装并加载").arg(info->name);
                        if (!entry.isEmpty()) uiMsg += "\n入口：" + entry;
                    } else {
                        uiOk = false;
                        uiTitle = "已解压，但加载失败";
                        uiMsg = QString("%1\n\n目录：%2\n%3").arg(info->name, targetDir, loadErr);
                    }
                } else {
                    uiTitle = "下载完成";
                    uiMsg = QString("%1\n未知插件类型（%2），已解压到：\n%3")
                                .arg(info->name, info->type, targetDir);
                }

                progress->close();
                progress->deleteLater();
                if (!uiTitle.isEmpty()) {
                    // 一键更新时**不弹每一条成功提示**（几十个弹窗没法用），失败照样报
                    if (uiOk) { if (!m_batchUpdating) QMessageBox::information(this, uiTitle, uiMsg); }
                    else      QMessageBox::warning(this, uiTitle, uiMsg);
                }

                // 同步路径（原生库 / 无依赖清单的 Py、JS）在这里就收口；
                // 有依赖的那两条等 onLog(isFinal) → continueAfterLoad()
                if (!waitDepInstall) finishOneUpdateStep();
            });

    // 取消响应（不变）
    connect(progress, &QProgressDialog::canceled, this, [=]() {
        if (process->state() == QProcess::Running) {
            process->kill();
        }
    });
}

// ---------------------------------------------------------------------------
// 原生库（DLL / DLL32）自动安装
// ---------------------------------------------------------------------------
// 入口文件由市场 JSON 的 index 决定（不带平台后缀的基名），这里按当前平台补后缀：
//     index "纯白世界" → Windows 纯白世界.dll / Linux 纯白世界.so / macOS 纯白世界.dylib
// 三级定位，尽量让老数据（没有 index、或包内套了一层子目录）也能装上：
//     1) <插件目录>/<index+后缀>           —— 标准包结构
//     2) 递归找同名库文件（bin/xxx.so）     —— 包内带子目录
//     3) 目录里第一个本平台原生库           —— 老数据兜底
// 找到后交给 pluginPage->LoadPlugin(库文件, 类型, 启用, 空黑名单)，
// 类型 1 加载失败会自动降级 32 位（LoadPlugin 内部已处理）。
// 返回空串 = 加载成功；entryOut 传出实际使用的入口文件绝对路径。
QString PluginMarketWindow::installNativePlugin(const PluginInfo2 *info, const QString &targetDir,
                                                QString *entryOut)
{
    if (!pluginPage) return QStringLiteral("插件页面尚未就绪");
    if (!info)       return QStringLiteral("插件信息为空");

    // index 是入口文件基名；老数据没写 index 时退回插件名当基名
    const QString indexName = info->index.trimmed().isEmpty() ? info->name : info->index;
    const QString entryName = PluginMarketMeta::entryFileName(indexName);
    if (entryName.isEmpty())
        return QStringLiteral("插件信息里没有 index，无法确定入口文件（市场 JSON 需要 index 字段）");

    // 1) 标准结构：直接拼路径
    QString entryAbs = QDir(targetDir).absoluteFilePath(entryName);
    if (!QFileInfo::exists(entryAbs)) entryAbs.clear();

    // 2) 包内带子目录：递归找同名库
    if (entryAbs.isEmpty()) {
        const QString base = QFileInfo(entryName).completeBaseName();
        QDirIterator it(targetDir, nativePluginFilters(), QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString p = it.next();
            if (QFileInfo(p).completeBaseName().compare(base, Qt::CaseInsensitive) == 0) {
                entryAbs = p;
                break;
            }
        }
    }

    // 3) 老数据兜底：目录里第一个本平台原生库
    if (entryAbs.isEmpty()) {
        QDir d(targetDir);
        const QStringList natives = d.entryList(nativePluginFilters(), QDir::Files, QDir::Name);
        if (!natives.isEmpty()) entryAbs = d.absoluteFilePath(natives.first());
    }

    if (entryAbs.isEmpty()) {
        return QString("解压后没找到入口文件 %1（目录里也没有本平台的原生库）").arg(entryName);
    }

    const int code = marketTypeCode(info->type);
    const int type = (code == 2) ? 2 : 1;   // 2=DLL32（走 32 位桥接），1=x64 原生库
    QList<int> noDisabledAccounts;                    // 新装的插件默认对所有账号启用
    const QString err = pluginPage->LoadPlugin(entryAbs, type, true, noDisabledAccounts);
    if (!err.isEmpty()) return err;

    pluginPage->savePlugins();
    if (entryOut) *entryOut = entryAbs;
    return QString();
}



void PluginMarketWindow::onOpenDetail(const QString &url) {
    if (!url.isEmpty()) {
        QDesktopServices::openUrl(QUrl(url));
    }
}
void PluginMarketWindow::fetchPluginsFromGitee()
{
    QUrl url("https://gitee.com/linglan2/pure-white-bell--plugin-sdk/raw/master/PluginList.json");
    QNetworkRequest request(url);


    request.setHeader(QNetworkRequest::UserAgentHeader,
                      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/91.0.4472.124 Safari/537.36");
    request.setRawHeader("Referer", "https://gitee.com/");
    request.setRawHeader("Accept", "application/json, text/plain, */*");
    request.setRawHeader("Accept-Language", "zh-CN,zh;q=0.9");

    m_isLoading = true;
    m_statusLabel->setText("正在加载插件列表...");
    m_listWidget->clear();

    m_networkManager->get(request);
}

void PluginMarketWindow::onReplyFinished(QNetworkReply *reply)
{
    m_isLoading = false;

    // 检查是否有重定向（状态码 301/302/307）
    QVariant redirect = reply->attribute(QNetworkRequest::RedirectionTargetAttribute);
    if (!redirect.isNull()) {
        QUrl newUrl = reply->url().resolved(redirect.toUrl());
        qDebug() << "Redirecting to:" << newUrl;

        QNetworkRequest newRequest(newUrl);
        // 同样设置请求头
        newRequest.setHeader(QNetworkRequest::UserAgentHeader,
                             "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/91.0.4472.124 Safari/537.36");
        newRequest.setRawHeader("Referer", "https://gitee.com/");
        newRequest.setRawHeader("Accept", "application/json, text/plain, */*");

        // 重新发起请求
        m_networkManager->get(newRequest);
        reply->deleteLater();
        return;
    }

    // 检查网络错误
    if (reply->error() != QNetworkReply::NoError) {
        QMessageBox::warning(this, "网络错误",
                             QString("获取插件列表失败：%1").arg(reply->errorString()));
        m_statusLabel->setText("加载失败，请检查网络");
        reply->deleteLater();
        return;
    }

    QByteArray data = reply->readAll();
    reply->deleteLater();

    // 移除 UTF-8 BOM
    if (data.size() >= 3 &&
        static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB &&
        static_cast<unsigned char>(data[2]) == 0xBF) {
        data.remove(0, 3);
    }


    QJsonParseError error;
    QJsonDocument doc = QJsonDocument::fromJson(data, &error);
    if (doc.isNull() || !doc.isObject()) {
        QString errMsg = QString("JSON 解析失败，偏移 %1：%2")
                             .arg(error.offset)
                             .arg(error.errorString());
        QMessageBox::warning(this, "数据错误", errMsg);
        // 打印错误附近的内容
        int start = qMax(0, error.offset - 30);
        int len = qMin(60, data.size() - start);
        qDebug() << "Error context:" << data.mid(start, len);
        m_statusLabel->setText("数据解析失败");
        return;
    }
    // 正常解析
    QJsonObject root = doc.object();
    int code = root["code"].toInt();
    if (code != 0) {
        QMessageBox::warning(this, "接口错误", root["message"].toString());
        m_statusLabel->setText("接口返回错误");
        return;
    }

    const QJsonArray list = root["data"].toObject()["list"].toArray();
    m_allPlugins.clear();

    for (const QJsonValue &val : list) {
        QJsonObject item = val.toObject();
        PluginInfo2 info;
        info.id = item["id"].toString();
        info.name = item["name"].toString();
        info.iconPath = item["icon"].toString();
        info.remark = item["remark"].toString();
        info.detailUrl = item["homepage"].toString();
        info.author = item["author"].toString();
        info.versionCode = item["versionCode"].toInt();
        info.versionName = item["versionName"].toString();
        info.downloadUrl = item["downloadUrl"].toString();                // 通用包 / Windows 包
        info.downloadUrlLinux = item["downloadUrl_linux"].toString();     // 仅原生库：Linux 包（可空）
        info.index = item["index"].toString().trimmed();                  // 仅原生库：入口文件基名（Python / JS 无此字段）
        info.type = item["type"].toString();
        if(info.id.isEmpty()) info.id=info.name;
        if(info.type.isEmpty()) info.type = "未知";
        // index 只对原生库（DLL / DLL32）有意义：老数据没写时退回插件名当入口基名
        // （按平台补后缀后仍可能命中，见 installNativePlugin）；Python / JS 保持空。
        if (info.index.isEmpty() && PluginMarketMeta::isNativeType(info.type))
            info.index = info.name;
        const QJsonArray tags = item["tags"].toArray();
        for (const QJsonValue &tag : tags) {
            info.tags << tag.toString();
        }
        // 按包地址自动补 windows / linux 标签（Python / JS 默认跨平台，两个都补）
        PluginMarketMeta::applyPlatformTags(info);
        m_allPlugins.append(info);
    }

    filterAndDisplay();
    m_statusLabel->setText(QString("加载成功，共 %1 个插件").arg(m_allPlugins.size()));
}
void PluginMarketWindow::applyStyleSheet()
{
    // 走 ThemeColors::applyTo：颜色仍是下面写死的默认色，但用户换配色时会自动重套
    ThemeColors::applyTo(this, QString::fromUtf8(R"(
        QMainWindow {
            background: transparent;
        }
        QWidget#centralRoot {
            background: #FFF8EF;
            border-radius: 10px;
        }
        QWidget {
            color: #263241;
            font-family: "Segoe UI", "Microsoft YaHei", sans-serif;
            font-size: 13px;
        }
        QWidget#titleBar {
            background: #FFF8EF;
            border: none;
            border-top-left-radius: 10px;
            border-top-right-radius: 10px;
        }
        QWidget#botStatusWidget {
            background: transparent;
            border: 1px solid #F2E8DE;
            border-radius: 10px;
        }
        QWidget#botStatusWidget:hover {
            background: #FFF7EA;
            border: 1px solid #FFCF9F;
        }
        QLabel#titleAvatar {
            background: #8A94A6;
            border-radius: 10px;
            color: white;
            font-size: 16px;
            font-weight: bold;
        }
        QLabel#titleUserName {
            color: #263241;
            font-weight: 700;
            font-size: 12px;
            background: transparent;
        }
        QLabel#titleOnline {
            color: #65B85A;
            font-size: 11px;
            background: transparent;
        }
        QWidget#contentWidget {
            background: #F7EFE5;
            border-bottom-left-radius: 10px;
            border-bottom-right-radius: 10px;
        }
        QWidget#sideBar {
            background: #FEFEFC;
            border-right: 1px solid #F4E8DA;
            border-top-right-radius: 10px;
            border-bottom-left-radius: 10px;
        }
        QLabel#brandLogoLabel {
            background: transparent;
            border: none;
        }
        QPushButton#navBtn {
            background: transparent;
            border: none;
            border-radius: 6px;
            color: #687589;
            font-size: 14px;
            font-weight: 600;
            padding: 0px 16px;
            text-align: left;
        }
        QPushButton#navBtn:hover {
            background: #FFF6EA;
            color: #FF914D;
        }
        QPushButton#navBtn:checked {
            background: #FFF0DE;
            color: #FF7F32;
        }
        QLabel#mascotImage {
            background: transparent;
            border: none;
        }
        QStackedWidget#contentStack {
            background: #F7EFE5;
            border: none;
            border-bottom-right-radius: 5px;
        }
        QFrame, QGroupBox {
            background: #FFFFFF;
            border: none; /* 移除残余硬边框 */
            border-radius: 5px;
        }
        QGroupBox {
            margin-top: 14px;
            padding-top: 18px;
            font-weight: 700;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            left: 14px;
            padding: 0 8px;
            color: #263241;
        }
        QListWidget, QListView, QScrollArea {
            background: #FFFFFF;
            border: 1px solid #e0e0e0;   /* 宽度1px，实线，黑色 */
            border-radius: 4px;
            outline: none;
        }
        QListWidget::item, QListView::item {
            border: none;
            color: #596579;
        }
        QListWidget::item:selected, QListView::item:selected {
            background: #FFF0DE;
            color: #FF7F32;
            border-radius: 4px;
        }
        QListWidget::item:hover, QListView::item:hover {
            background: #FFF7EA;
            border-radius: 6px;
            /*background: transparent;*/
        }
        QLineEdit, QTextEdit, QPlainTextEdit, QComboBox {
            background: #FeFeFe;

            border-radius: 4px;
            padding: 6px 10px;
            border: 1px solid #E0E0E0;   /* 宽度1px，实线，黑色 */
            selection-background-color: #FFB066;
            selection-color: #FFFFFF;
        }
        QLineEdit:focus, QTextEdit:focus, QPlainTextEdit:focus, QComboBox:focus {
            background: #FFFFFF;
            border: 1px solid #FFB066;
        }
        /* 新增 placeholder 颜色 */
        QLineEdit::placeholder, QTextEdit::placeholder, QPlainTextEdit::placeholder {
            color: #AfAfAf;
        }
        QPushButton {
            border: none;
            border-radius: 6px;
            padding: 6px 12px;
            background: #FFF0DE;
            color: #FF7F32;
            font-weight: 600;
        }
        QPushButton:hover {
            background: #FFE5C8;
        }
        QPushButton:pressed {
            background: #FFD7A8;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 8px;
            margin: 4px 2px 4px 2px;
        }
        QScrollBar::handle:vertical {
            background: #E7D9C8;
            border-radius: 4px;
            min-height: 40px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
        QComboBox {
            border: 1px solid #ccc;
            border-radius: 6px;
            padding: 5px 30px 5px 10px; /* 为按钮腾出右侧空间 */
            background: white;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            width: 25px;
            border-left: 1px solid #ccc;
            border-top-right-radius: 6px;
            border-bottom-right-radius: 6px;
            background: #f0f0f0;
        }
        QComboBox::down-arrow {
            image: url(:/arrow_down.png); /* 或自定义 */
            width: 12px;
            height: 12px;
        }
        /* 悬停效果 */
        QComboBox::drop-down:hover {
            background: #e0e0e0;
        }
#tagLabel {
    background: transparent !important;
    color: #1E90FF;
    font-size: 11px;
    padding: 0px;
    border: none;
}
        QTableWidget { border: 1px solid #AE8AB1; gridline-color: #d0d0d0; }
        QHeaderView::section { background-color: #f5f5f5; border: 1px solid #d0d0d0; }
    )"));
}
