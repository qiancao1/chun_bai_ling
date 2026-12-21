#ifndef APPWINDOW_H
#define APPWINDOW_H

#include <QWidget>
#include <QImage>          // savePastedImage(const QImage&) 要完整类型
#include <QLabel>
#include <QListWidget>
#include <QTreeWidget>
#include <QSet>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QPushButton>
#include <qcheckbox.h>
#include <qjsonarray.h>
#include <qjsonobject.h>
#include <qnetworkreply.h>
#include <qpainter.h>
#include <QComboBox>
#include <QSyntaxHighlighter>
#include <qplaintextedit.h>
#include <QThread>            // m_execThread 需要完整类型（QThread::create/start）
#include <QQueue>            // m_qqOut（每条消息自带发送目标）

class FlowLayout;
class QSplitter;
class QLineEdit;        // 左栏 QQ 转发的 appid / openid 输入框（成员是指针，前向声明够）


class PythonHighlighter : public QSyntaxHighlighter
{
    Q_OBJECT
public:
    PythonHighlighter(QTextDocument *parent = nullptr) : QSyntaxHighlighter(parent)
    {
        HighlightingRule rule;

        QStringList keywords = {
            "and", "as", "assert", "async", "await", "break", "class", "continue",
            "def", "del", "elif", "else", "except", "False", "finally", "for",
            "from", "global", "if", "import", "in", "is", "lambda", "None",
            "nonlocal", "not", "or", "pass", "raise", "return", "True", "try",
            "while", "with", "yield"
        };
        rule.pattern = QRegularExpression("\\b(" + keywords.join("|") + ")\\b");
        rule.format.setForeground(QColor(0xFF7F32));
        rule.format.setFontWeight(QFont::Bold);
        highlightingRules.append(rule);

        rule.pattern = QRegularExpression("\\b([a-zA-Z_][a-zA-Z0-9_]*)\\s*(?=\\()");
        rule.format.setForeground(QColor(0x6A5ACD));
        highlightingRules.append(rule);

        rule.pattern = QRegularExpression("(\".*?\"|'.*?')");
        rule.format.setForeground(QColor(0xD2691E));
        highlightingRules.append(rule);

        rule.pattern = QRegularExpression("#[^\n]*");
        rule.format.setForeground(QColor(0x8A8A8A));
        rule.format.setFontItalic(true);
        highlightingRules.append(rule);

        rule.pattern = QRegularExpression("\\b[0-9]+\\b");
        rule.format.setForeground(QColor(0xB8860B));
        highlightingRules.append(rule);
    }

protected:
    void highlightBlock(const QString &text) override
    {
        for (const HighlightingRule &rule : std::as_const(highlightingRules)) {
            QRegularExpressionMatchIterator matchIterator = rule.pattern.globalMatch(text);
            while (matchIterator.hasNext()) {
                QRegularExpressionMatch match = matchIterator.next();
                setFormat(match.capturedStart(), match.capturedLength(), rule.format);
            }
        }
    }

private:
    struct HighlightingRule {
        QRegularExpression pattern;
        QTextCharFormat format;
    };
    QVector<HighlightingRule> highlightingRules;
};

// 自定义代码编辑器，支持行号
class CodeEditor : public QPlainTextEdit
{
    Q_OBJECT
public:
    explicit CodeEditor(QWidget *parent = nullptr);
    void lineNumberAreaPaintEvent(QPaintEvent *event);
    int lineNumberAreaWidth();

protected:
    void resizeEvent(QResizeEvent *event) override;


private slots:
    void updateLineNumberAreaWidth(int newBlockCount = 0);
    void updateLineNumberArea(const QRect &rect, int dy);
    void highlightCurrentLine();

private:
    QWidget *lineNumberArea;
};

class LineNumberArea : public QWidget
{
public:
    LineNumberArea(CodeEditor *editor) : QWidget(editor), codeEditor(editor)
    {
        setContentsMargins(0,0,0,0);
    }

    QSize sizeHint() const override
    {
        return QSize(codeEditor->lineNumberAreaWidth(), 0);
    }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        codeEditor->lineNumberAreaPaintEvent(event);
    }

private:
    CodeEditor *codeEditor;
};
class AppWindow : public QWidget
{
    Q_OBJECT
public:
    explicit AppWindow(const QString &path=QString(),QWidget *parent = nullptr);
    ~AppWindow();
    QString Ai_post(const QString &url, const QString &key, QString &err);
    QString Ai_posts(const QString &model) ;

    void setModels();

signals:

    void modelChanged(const QString &modelName);    // 模型选择改变时触发

protected:
    void resizeEvent(QResizeEvent *e) override;    // 路径太长时按宽度省略中间
    void closeEvent(QCloseEvent *e) override;      // 关窗/被 delete 前补一次落盘

private slots:
    void openFolder();
    void onSendMessage(const QString &text);
    void onNewSession();                                    // 左栏「＋ 新建」（输文件夹名建插件）
    void newChat();                                         // 左栏「＋ 新对话」：同插件目录开一条新会话，旧记录留着
    void onHistoryClicked(QTreeWidgetItem *item, int column);  // 左栏「历史」：目录行=展开/收起，会话行=打开

private:
    enum class MessageType {
        User,
        AI,
        Tool,
        sk
    };
    void addMessage(const QString &text, MessageType type);
    void addMessage2(const QString &text, MessageType type, const QString &toolname = QString());
    void Folder();
    void init_system(const QString &text);
    void 内置函数(const QString &Nmae,const QString &remark,const QStringList &params);
    void 内置函数();
    // 图片滑动窗口：默认只在超过 kImgKeep 张时剥最老的；forceAll=true 全剥（请求因图失败的兜底）
    void removeimg(bool forceAll = false);
    // 上下文压缩：估算 token 总量，超过 g_config["ai_ctx_budget"]（默认 300000）时
    // 优先删最老的整组工具调用，其次删最早的普通消息；system 与最近几条永不动。
    // 未超预算时一个字都不改（保住 prompt 前缀缓存）。
    // forceBudget > 0：忽略配置阈值，按指定值压（服务端已经报超限时用）。
    // 返回是否真的删了东西。
    bool maybeCompressContext(int forceBudget = 0);
    QJsonObject climg(const QString &text);
    // 输入框插图：insertImageIntoInput 只认本地真实路径（要写进会话的 ![img](路径)）；
    // 剪贴板里的位图没有路径 → savePastedImage 先落成 tmp/ai_paste/*.png 再插。
    void insertImageIntoInput(const QString &path);
    QString savePastedImage(const QImage &img);
    QString tools_fun(const QString &tool_name, const QString &args, const QString &model);
    // p3 = 尺寸，可空；接受 1024x1024 / 16:9 / 竖图 这类写法
    // p4 = 参考图，可空；逗号分隔多张（相对插件目录 / 绝对路径 / http 链接），给了就是图生图改图
    // p5 = 一次要几张（1-4，默认 1）；返回多张时文件名自动加 _2 _3…
    QString drawImageTool(const QString &prompt, const QString &fileName,
                          const QString &size = QString(),
                          const QString &refImage = QString(),
                          int count = 1);   // draw_image 工具实现
    // 工作笔记（AI笔记.md）：清空上下文后靠它接上进度
    QString readNoteForPrompt(int maxChars) const;   // 系统提示里带的那段（太长只带尾部）
    QString buildSystemPrompt();                     // g_system + 文件目录 + 笔记
    QJsonArray m_fun;
    QLabel *pathLabel = nullptr;
    QString m_dir;
    QCheckBox *nosh = nullptr;      // 不审核（ai_confirm_mode = off）
    QCheckBox *autosh = nullptr;    // 自动审核（ai_confirm_mode = auto，只放行安全的）
    QJsonObject sxw;
    int model_index=0;
    bool m_run=false;
    bool qxzd=false;
    bool m_drawing = false;        // 正在等画图接口：此时「发送」按钮临时当「中断」用
    bool m_drawCancel = false;     // 用户取消画图（只影响这一次等待，不动 qxzd）
    void clearChat();
    QThread* m_execThread = nullptr;
    QTextEdit *messageInput = nullptr;
    bool       m_inputHasImage = false;      // 输入框里插过图片：没有就不用 toHtml() 序列化整篇

    // 流式节流：深度思考一次能吐几万字，每个 chunk 都 setText 会让 QLabel 整段重排
    QString  m_liveText;                     // 这个块已收到的完整文本
    QString  m_livePending;                  // 还没刷到界面的增量
    QTimer  *m_liveTimer = nullptr;
    void appendLiveChunk(const QString &chunk);
    void flushLiveChunk();
    QPushButton *sendimg = nullptr, *sendBtn = nullptr;
    QPushButton *clearBtn = nullptr;
    QComboBox *modelCombo = nullptr;   // 对话模型（左栏底部）
    QComboBox *drawModelCombo = nullptr;   // 画图模型（左栏底部，draw_image 工具用）
    QComboBox *reviewModelCombo = nullptr; // 审核模型（执行 cmd/py 时「AI检查」用；空=同对话）
    QString addmsg;
    QString liu_text;

    // ── 新版界面（左：模板+历史；右：动作标签流） ──
    QScrollArea *m_scroll = nullptr;        // 右栏滚动区
    QTimer      *m_scrollTimer = nullptr;   // 延后贴底（刚插进去的块还没参与布局，立刻滚不到底）

    // ── 落盘 ──
    // 一个任务能跑几十分钟，只在全部结束才 saveSession 一次的话，崩了 / 直接关窗就全丢。
    // 所以：每轮 AI 回复（assistant 消息落地，含工具轮）都存一次；内容没变不重复写盘。
    QString      m_saveSign;                // 上次落盘时的内容签名
    bool         m_savingNow = false;       // 防重入
    void saveSessionNow();                  // 立刻落盘（收尾 / 退出时用）

    // ── QQ 转发：把工作台搬到手机 QQ 私聊里用 ──────────────────────────
    // 设置项（g_config）：ai_qq_forward 开关 / ai_qq_appid 机器人号 / ai_qq_openid 对方 id /
    //                    ai_qq_mode 对话模式（用户在 QQ 里发「切换对话模式」开或关，重启保留）/
    //                    ai_qq_show_think、ai_qq_show_tools 转发内容开关（默认 true，#屏蔽思考/#屏蔽工具 改）。
    // 绑定：谁打开这个开关，谁就接管（全局唯一，后开的顶掉先开的）；关掉或关窗就交还。
    // 收取：私聊 + appid 对 + id 对 + 对话模式开着 → 这条消息整条交给工作台，
    //       不走内置指令 / 插件（钩子在 core/global.cpp 的 Messages 里）。
    // 回发：只有「这一串请求是 QQ 发起」时才发（m_qqFromQq），UI 里发的回复不上 QQ。
    QCheckBox   *qqChk = nullptr;           // 「转发到 QQ」
    QLineEdit   *qqAppidEdit = nullptr;     // 机器人号
    QLineEdit   *qqOpenidEdit = nullptr;    // 对方 openid
    QLabel      *qqStateLabel = nullptr;    // 状态小字：对话模式开/关、目标 id
    int          m_qqAppid = 0;             // 绑定的机器人号（打开开关时落定）
    QString      m_qqOpenid;                // 绑定的用户（union_openid 或私聊 author.id，任一都认）
    QString      m_qqSendId;                // 这一轮的发送目标（群=group_openid，私聊=user openid）
    int          m_qqSendType = 2;          // 跟着消息来源走：0=群 2=私聊（哪来的回哪去）
    // 群转发（2026-12-14）：本质上只是把「发送场景」从私聊扩成私聊/群二选一，
    // **触发身份仍然只有上面那个 m_qqOpenid**（群里/私聊 ev.user 都是 union_openid，是同一个值）。
    // 所以在群里 @机器人 发 [#设置会话群] → 只是记下「回哪个群」，不换人。
    // 之后在**这个群**里 @机器人 说话才转工作台；别的群、别人 @ 一律 return false 交回原逻辑。
    QString      m_qqGroupId;               // 会话群的 group_openid（空 = 只用私聊）
    // 群里主动消息每月每群只有 4 条额度 → 优先用「被动回复」：带最近一条消息的 msgid。
    // 官方限制同一条消息最多回 5 次，所以数着用，用完退回主动消息。
    QString      m_qqLastMsgId;             // 最近一条消息的真实 msgid
    qint64       m_qqLastMsgMs = 0;         // 上面那条的到达时刻（毫秒时间戳）
    int          m_qqPassiveLeft = 0;       // 这个 msgid 还能被动回复几次
    bool         m_qqFromQq = false;        // 这一串请求是 QQ 发起的 → 回复要发回 QQ
    bool         m_qqQueued = false;        // 排着队的那条来自 QQ
    // QQ 那边没有人在电脑前点「确定」，所以它调 openSession 时不弹框：
    // 置位后出问题只把原因写进 m_qqNoDialogErr，由调用方发回 QQ。
    bool         m_qqNoDialog = false;
    QString      m_qqNoDialogErr;
    QStringList  m_qqTools;                 // 本轮工具摘要（"✏ 改 ui.py +18 −15"）
    QStringList  m_qqPendingFiles;          // QQ 发来的文件（本地绝对路径），攒到下一次真提问时带进正文
    QStringList  m_qqCode;                  // 本轮执行类工具跑的内容（run_python/exec_cmd，已拼成代码块消息）
    QStringList  m_qqImages;                // 本轮画成功的图（要发回 QQ）
    // QQ 发送串行队列：一条发完再发下一条。
    // 不能连着调 send_msgAsync —— 两条几乎同时发出去时，QQ 那边谁先到全看网络/服务端，
    // 会出现「审核卡片先到、🧠 思考后到」这种倒序（正文越大越容易后到）。
    // ⚠ 每条都**在入队时**就把「发到哪」定死：泵是 300ms 后才取，中途切了群/私聊
    //   不能再拿最新的 qqTargetId()，否则前面排着的正文会跑到新会话里去。
    struct QqOutMsg {
        QString text;
        int     type = 2;          // 0=群 2=私聊
        QString target;            // 群=group_openid，私聊=user openid
    };
    QQueue<QqOutMsg> m_qqOut;
    QTimer      *m_qqOutTimer = nullptr;
    void qqPumpOut();
    void qqBindRouter();                                        // 按设置把自己挂到 g_aiQqRouter
    void qqSyncOwn();                                           // 告诉框架「现在接管的是哪个号 + 哪个人」
    void qqUpdateState();                                       // 刷新左栏那行状态文字
    void qqSendText(const QString &text, bool split = true);    // 发一条（长了自动按行分段）
    // 分两段发：qqFlushSay 在**执行工具之前**（否则画图几十秒，思考/正文拖到画完才到）；
    // qqFlushTools 在工具跑完之后（摘要要等 diff/图片出来）。
    void qqFlushSay(const QString &reason, const QString &content);    // 思考 + 正文
    void qqFlushTools();                                              // 工具摘要 + 画好的图
    void qqFlushTurn(const QString &reason, const QString &content);   // = Say + Tools（无工具的收尾轮）
    QString qqTargetId() const;                                 // 这一轮的发送目标（群/私聊各自的目标）
    bool qqOnIncoming(int appid, int type, const QString &user,
                      const QString &sendId, const QString &text,
                      const QString &msgid);                     // 收到 QQ 消息（线程安全）
    // 审核（要执行命令前的确认框）转到 QQ：只有 QQ 发起的任务才接管，返回 true = 已处理
    bool qqAskForCommand(const QString &title, const QString &body, bool *ok);
    // 下面两个是 QQ 指令用的「不弹框」版本：onNewSession / openFolder 共用同一段核心逻辑
    bool newPluginNamed(const QString &name, QString *err = nullptr);
    bool switchDirTo(const QString &nameOrPath, QString *err = nullptr);
    QWidget     *m_streamHost = nullptr;    // 事件流宿主（放在 m_scroll 里）
    QVBoxLayout *m_streamLayout = nullptr;  // 事件流的垂直布局
    QWidget     *m_chipRow = nullptr;       // 当前这一行 chip 容器（自动换行）
    FlowLayout  *m_chipFlow = nullptr;      // 上面那行的流式布局
    QLabel      *m_liveLabel = nullptr;     // 流式输出时正在增长的正文标签
    QString      m_liveKind;                // "reason" / "content" / "tool"
    QTreeWidget *m_histList = nullptr;      // 左栏「历史」：按插件目录分组的会话树
    QSet<QString> m_histExpanded;           // 用户手动展开的目录组（重建树时保持，不然一点就收缩）
    bool          m_histInited = false;     // 展开状态是否已有用户意图（false = 还没建过，用默认策略）
    QLabel      *m_statusLabel = nullptr;   // 底部状态（tokens）
    QString      m_sessionId;               // 当前会话 id（历史文件名，不含扩展名）
    QString      m_sessionTitle;
    void buildLeftPanel(QSplitter *splitter);
    void buildRightPanel(QSplitter *splitter);
    void applyStyle();
    void updatePathLabel();                                      // 路径按可用宽度省略中间
    void updateTokenStatus();                                    // 底部「输入/补全/缓存」常显（启动、切会话、跑完都刷）
    void updateSendBtn();                                        // 发送按钮文字随状态变：跑着且输入框空 = 中断
    // ── 代码备份（内置快照：data/ai_backups/，插件目录里一个字都不加）──
    void showBackupDialog();                                     // 备份 / 对比 / 回滚面板
    void makeBackup(const QString &reason, bool autoSnap);       // 打一个快照（autoSnap 时内容没变就跳过）
    static QString backupsRoot(const QString &dir);              // 这个插件目录的备份根
    static QString backupSigOf(const QString &dir);              // 目录内容签名（去重用）
    void renderMessages();                                       // sxw["messages"] → 动作流

    void clearStream();                                          // 清空右栏
    QWidget *newEventBox(const QString &headText);               // 起一个「标题+正文」块，m_liveLabel 指向正文
    void addTextEvent(MessageType type, const QString &text);     // 正文/思考/用户
    void beginChipRow();                                         // 起一行新的 chip
    void addToolChip(const QString &name, const QString &args, const QString &result);
    // 每轮请求的用量小标签：消耗-缓存 = prompt_tokens − 缓存命中（这轮未命中缓存、按全价算的部分）
    void addUsageChip(int promptTok, int cachedTok, int completionTok);
    static QString chipTextFor(const QString &name, const QString &args);   // 工具名+参数 → chip 文案
    // images：要一并显示在弹窗顶部的本地图片（loadimg / draw_image 用，最多 4 张）
    void showDetailDialog(const QString &title, const QString &html,
                          const QStringList &images = QStringList());
    void addToolImage(const QStringList &images);     // 工具产出的图片直接贴进对话流（点图放大）
    QSet<QString> m_shownImgPaths;                    // 已经贴过的图（draw_image 画完 + loadimg 再看别贴两遍）

    // 这一轮工具调用产生的行级改动：tools_fun 里填好，addToolChip 取走后清空
    QString m_diffHtml;
    QString m_diffStat;
    static void buildLineDiff(const QString &oldText, const QString &newText,
                              QString *html, QString *stat);
    void scrollToBottom();
    void snapToBottom();                                         // 真正把滚动条推到底（不排延迟）

    void reloadHistory();                                        // 重新扫历史会话列表
    void selectSessionInTree(const QString &id);                 // 只改选中项，不重建树（点会话不闪）
    void onHistContextMenu(const QPoint &pos);                   // 左栏会话树右键菜单
    void deleteSessionFiles(const QStringList &files);           // 会话移到 _trash（不物理删，可回退）
    void renameSessionFile(const QString &file);                 // 改会话标题
    void saveSession(bool quiet = false);                        // 把 sxw 落到 data/ai_sessions/<id>.json
    void openSession(const QString &file);                       // 载入某个历史会话
    static QString sessionsDir();
    void rememberSessionId(const QString &dir, const QString &id);   // 记住「这个插件上次写到哪个会话文件」
    QString sessionIdForDir(const QString &dir);                     // 取回来（重启后接着写同一份，别新建副本）

    QString mdToHtml(const QString &md) const;                   // 极简 markdown → 富文本
    QString inlineImages(const QString &html) const;             // ![alt](路径) → 真的 <img>
    QString inlineChips(const QString &html) const;              // [文字]() → 可点的指令芯片
    void insertToChatInput(const QString &text);                 // 把文字填进底部输入框
    // 图片交互：双击放大、点图放大、右键菜单（打开图片目录 / 插件目录）
    void attachRichLabel(QLabel *l);                             // 给消息标签挂链接/双击/右键
    void showImagePreview(const QString &src);                   // 弹窗看大图（可切适应/实际大小）
    static QStringList imgHrefsIn(const QString &html);          // 从富文本里抠出 img: 链接
    // 在 GUI 线程里做同步 POST，但**不冻结界面**（后台线程 + 局部事件循环）。
    // 用户中断时立刻返回空，请求丢到后台跑完，不卡着窗口。
    QByteArray postWaitUi(const QString &url, const QString &key,
                          const QJsonObject &body, int timeoutMs);

    struct StreamSession {
        QString model;
        std::function<void(const QString&)> callback;
        QMap<QString, std::function<QString(const QString&, const QString&)>> toolHandlers; // 工具名 -> 处理函数
        QNetworkReply *reply = nullptr;
        QByteArray buffer;
        QString accumulatedReasoning;   // 累积的思考文本
        // 整轮（含多个工具轮）的思考原文。accumulatedReasoning 会在「正文开始」和
        // 「开始调工具」这两处被清掉（那是给流式 UI 收尾用的），所以 QQ 转发不能读它
        // —— 否则正文一开头思考就没了，QQ 上永远看不到「🧠 思考」。
        QString allReasoning;
        QString accumulatedContent;     // 累积的正文文本
        QMap<int, QJsonObject> toolCallsMap; // index -> tool call 对象（**不含 arguments**）
        // 工具参数单独按字符串攒。以前每来一个增量就把整个 QJsonObject 拆开、改 arguments、
        // 再写回去 —— Qt5 的 QJsonObject 是 CBOR 容器，写一次就要 resize + memmove 整块，
        // 参数一大就是 O(n²)：几十 MB 的参数每块搬几遍，主线程直接烧到无响应（2026-12-12 实机抓到）。
        QHash<int, QString> toolArgs;   // index -> 累积的 arguments 文本
        QTextCursor uiCursor;           // 流式 UI 占位光标
        QString reasoningPlaceholderId; // 思考占位块的唯一 ID
        QString contentPlaceholderId;   // 正文占位块的唯一 ID
        int interfaceIndex = 0;
        int keyIndex = 0;
        int retryCount = 0;
        int aiReplyStartPos=0;
        QString currentUrl;
        QString currentKey;
        bool finished = false;
        bool userAborted = false;
        bool dyc=false;
        bool toolCallPending = false;
        bool imgStripped = false;       // 已经为「图片导致请求失败」剥过一轮图，别循环重试
        // 这一**次 HTTP 请求**的 usage（每次 startStreamRequest 清零，parseSSE 收到 usage 时覆盖）。
        // 用来在对话流里挂「⚡ 消耗-缓存 (N token)」小标签：N = prompt_tokens − cached_tokens。
        int roundPromptTokens = 0;
        int roundCachedTokens = 0;
        int roundCompletionTokens = 0;

    };
    int m_completion_tokens=0; //补全
    int m_prompt_tokens=0; //提示词
    int m_prompt_tokens_details=0; //命中缓存
    int m_completion_tokens2=0; //补全
    int m_prompt_tokens2=0; //提示词
    int m_prompt_tokens_details2=0; //命中缓存

    int m_completion_tokens3=0; //补全
    int m_prompt_tokens3=0; //提示词
    int m_prompt_tokens_details3=0; //命中缓存
    QString m_lastUsageRaw;      // 接口最近一次原样返回的 usage（状态条 tooltip 用，排查缓存字段名）
    // 上下文预算用：**单次**（不是累计）的 prompt/completion，以及那次请求发出时的消息条数。
    // 有了它就不用只靠字符估算了 —— 服务端算的 token 才是准的。
    int m_lastPromptTokens = 0;
    int m_lastCompletionTokens = 0;
    int m_lastSentMsgCount = 0;
    // 这个会话最后一次真正发请求的时间（毫秒时间戳，存进会话文件 last_chat）。
    // 隔太久服务商的前缀缓存已经过期，下一次请求本来就要整段重算 → 索性先压一压再发。
    qint64 m_lastChatMs = 0;
    void onScrollChanged(int value);
    bool m_programScroll= false;
    bool zdgd=true;
    bool m_ok=false;
    QString m_err;

    std::unique_ptr<StreamSession> m_stream; // 当前流式会话
    QMap<QString, std::function<QString(const QString&, const QString&)>> m_toolHandlers;
    void tryNextStreamEndpoint(StreamSession *s);
    void startStreamRequest(StreamSession *s, const QString &url, const QString &key);
    void onStreamReadyRead();
    void onStreamFinished();
    void parseSSE(StreamSession *s, const QByteArray &line);

    void startStreamUI(StreamSession *s,const QString &type);
    void appendReasoningChunk(StreamSession *s, const QString &chunk);
    void appendContentChunk(StreamSession *s, const QString &chunk);
    void appendToolCallChunk(StreamSession *s, const QString &info);
    void finalizeLiveBlock();                                    // 流式块收尾转富文本
    void collapseReasonBlock(QLabel *body, const QString &full);  // 思考收尾：折叠成一行标题条，点开再看

    void finishStreamSession(StreamSession *s, bool success, bool qqEndNote = true);
    void Ai_posts_stream(const QString &model,std::function<void(const QString&)> callback);
    void onSendMessage_stream(const QString &text);
};

#endif // APPWINDOW_H