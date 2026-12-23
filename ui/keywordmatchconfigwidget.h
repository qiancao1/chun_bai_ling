#ifndef KEYWORDMATCHCONFIGWIDGET_H
#define KEYWORDMATCHCONFIGWIDGET_H

#include <QWidget>
#include <QListWidget>
#include <QTableWidget>
#include <QPushButton>
#include <QSplitter>
#include <QJsonObject>
#include <QJsonArray>
#include <QHash>
#include <QSet>
#include <QStringList>

// 前置声明
class AhoCorasick;

// 关键词匹配规则结构体
struct KeywordMatchRule {

    QStringList keywords;       // 多个关键词，存储时用 ||| 连接
    QString err;//参数不满足时回复
    QString replyContent;
    QStringList forbiddenWords; // 禁止词列表，任一出现则失败
    qint16 cans = 0;//参数数量
    qint16 matchType = 0;          // 0=精确 1=指令头(首个为头,其余必须在剩余部分出现) 2=包含
    qint16 keywordCount=0;
    qint16 primaryLen=0;
    bool enabled = true;

    QJsonObject toJson() const;
    static KeywordMatchRule fromJson(const QJsonObject &obj);
};

// 可拖拽行移动的表格
class MovableKeywordTable : public QTableWidget {
    Q_OBJECT
public:
    explicit MovableKeywordTable(QWidget *parent = nullptr);
protected:
    void startDrag(Qt::DropActions supportedActions) override;
    void dropEvent(QDropEvent *event) override;
signals:
    void rowsSwapped(int fromRow, int toRow);
private:
    int dragStartRow = -1;
};

class KeywordMatchConfigWidget : public QWidget {
    Q_OBJECT
public:
    explicit KeywordMatchConfigWidget(QWidget *parent = nullptr);
    ~KeywordMatchConfigWidget();

    // 对外提供的静态匹配接口
    QString match(int appid, const QString &msg);

    // 重新构建某个机器人的匹配器（规则改变后调用）
    void buildMatcherForRobot(int appid);
    void 列表行被单击();
    // 将当前机器人规则应用到全局 m_accounts（可选）
    void oninitbot();

    // 从 data/keyword_match_rules.json 重新读取并重建匹配器。
    // 给 WebUI 用：网页上改完规则文件后调用，立刻生效。
    void webuiReload() { loadAllRulesFromFile(); }

    // AI 工作台 manage_qa 工具：按 appid 读/增/改/启用/停用/删关键词匹配规则。
    // action = list/get/add/update/enable/disable/delete；key = 1 起的规则序号（或关键词）；
    // fieldsJson = JSON 对象字符串（add/update 的字段）。可在任意线程调用（内部会转回 GUI 线程）。
    QString aiManageRules(const QString &action, int appid, const QString &key, const QString &fieldsJson);

signals:
    void needLoadRules(int robotId);
    void needRefreshTable();  // 新增：异步刷新信号

private slots:
    void refreshTable();  // 新增：刷新表格函数

    void onAddRow();
    void onDeleteRow();
    void onCopyRow();
    void onCopyAllRows();
    void onPasteFromClipboard();
    void onMoveRowUp();
    void onMoveRowDown();
    void onRowsSwapped(int fromRow, int toRow);
    void onTableDataChanged();
    void onSaveToFile();
    void loadRulesForRobot(int robotId);

private:
    void setupUI();
    void initTable();
    void saveCurrentRulesToMap();
    void setRuleItemToRow(int row, const KeywordMatchRule &rule);
    KeywordMatchRule getRuleItemFromRow(int row) const;
    void addRowFromRuleItem(const KeywordMatchRule &rule);
    QStringList getTableAsTSV() const;
    void addRowsFromTSV(const QString &tsv);
    bool saveAllRulesToFile(const QString &filePath = "data/keyword_match_rules.json");
    void loadAllRulesFromFile(const QString &filePath = "data/keyword_match_rules.json");

    enum Column {
        COL_ENABLED = 0,
        COL_KEYWORDS=0,
        COL_MATCH_TYPE=1,
        COL_REPLY=2,
        COL_FORBIDDEN=3,
        COL_COUNT=4
    };

    QList<KeywordMatchRule> m_currentRules;  // 新增：当前显示的数据副本（可选，或者直接用 rulesMap[g_appid]）

    // UI 组件
    QSplitter *mainSplitter = nullptr;

    MovableKeywordTable *ruleTable = nullptr;
    QPushButton *saveBtn = nullptr;
    QPushButton *addBtn = nullptr;
    QPushButton *deleteBtn = nullptr;
    QPushButton *copyRowBtn = nullptr;
    QPushButton *copyAllBtn = nullptr;
    QPushButton *pasteBtn = nullptr;
    QPushButton *moveUpBtn = nullptr;
    QPushButton *moveDownBtn = nullptr;


    QMap<int, QList<KeywordMatchRule>> rulesMap;   // 原始规则存储

    // 高性能匹配相关（静态成员，所有实例共享）
    struct RuleIndex {
        qint16 ruleIdx = -1;
        qint8 isExactMode = 0; //匹配模式
        qint8 cans = 0; //参数数量
        qint16 keywordCount;    // 缓存 keywords.size()
        qint16 primaryLen;      // 缓存 keywords[0].length()

        QStringList keywords; //关键词
        QStringList forbiddenWords;//禁止词
        QString reply; //回复
        QString err;
    };
    static QMap<int, AhoCorasick> s_acMatchers;
    static QMap<int, QList<RuleIndex>> s_rulesList;
    static QMap<int, QHash<QString, int>> s_exactMaps;
    static QMap<int, bool> s_matcherBuilt;
};

// ==================== Aho‑Corasick 自动机 ====================
struct ACNode {
    QMap<QChar, int> next;
    int fail = 0;
    QList<int> output;
    ACNode() = default;
};

class AhoCorasick {
public:
    void insert(const QString &pattern, int patternIndex);
    void build();
    QSet<int> scan(const QString &text) const;
private:
    std::vector<ACNode> nodes{1};
};

#endif // KEYWORDMATCHCONFIGWIDGET_H