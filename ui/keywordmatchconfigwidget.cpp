#include "keywordmatchconfigwidget.h"
#include "global.h"  // 提供 extern QList<AccountInfo> m_accounts;
#include "multilinedelegate.h"   // 单元格多行编辑（回车换行）

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QHeaderView>
#include <QMessageBox>
#include <QClipboard>
#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QComboBox>
#include <QThread>

#include <QQueue>
#include <qevent.h>
std::string g_keyuuid;
char* g_keyuuid2 = nullptr;
// ---------- KeywordMatchRule 序列化 ----------
QJsonObject KeywordMatchRule::toJson() const {
    QJsonObject obj;
    obj["enabled"] = enabled;
    obj["keywords"] = keywords.join("|||");
    obj["matchType"] = matchType;
    obj["replyContent"] = replyContent;
    obj["forbiddenWords"] = forbiddenWords.join("|||");
    if(matchType==1)
    {
        obj["cans"]=cans;
        obj["err"]=err;
    }
    return obj;
}

KeywordMatchRule KeywordMatchRule::fromJson(const QJsonObject &obj) {
    KeywordMatchRule rule;
    rule.enabled = obj["enabled"].toBool(true);
    rule.keywords = obj["keywords"].toString("").split("|||", Qt::SkipEmptyParts);
    rule.matchType = obj["matchType"].toInt(0);
    rule.replyContent = obj["replyContent"].toString("");
    rule.forbiddenWords = obj["forbiddenWords"].toString("").split("|||", Qt::SkipEmptyParts);
    rule.cans = obj["cans"].toInt(0);
    rule.err = obj["err"].toString("");
    rule.keywordCount = rule.keywords.size();
    rule.primaryLen = rule.keywords.isEmpty() ? 0 : rule.keywords.first().length();
    return rule;
}

// ---------- MovableKeywordTable ----------
MovableKeywordTable::MovableKeywordTable(QWidget *parent) : QTableWidget(parent) {
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(true);
    setDragDropMode(QAbstractItemView::InternalMove);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::SingleSelection);
}

void MovableKeywordTable::startDrag(Qt::DropActions supportedActions) {
    QModelIndexList indexes = selectionModel()->selectedIndexes();
    if (!indexes.isEmpty()) dragStartRow = indexes.first().row();
    QTableWidget::startDrag(supportedActions);
}

void MovableKeywordTable::dropEvent(QDropEvent *event) {
    if (event->source() != this || dragStartRow == -1) {
        QTableWidget::dropEvent(event);
        return;
    }
    QPoint dropPos = event->pos();
    int targetRow = indexAt(dropPos).row();
    if (targetRow == -1) targetRow = rowCount();
    int fromRow = dragStartRow;
    int toRow = targetRow;
    if (fromRow == toRow) {
        dragStartRow = -1;
        event->accept();
        return;
    }
    if (fromRow < toRow) toRow--;
    emit rowsSwapped(fromRow, toRow);
    dragStartRow = -1;
    event->accept();
}

// ---------- Aho‑Corasick 实现 ----------
void AhoCorasick::insert(const QString &pattern, int patternIndex) {
    int node = 0;
    for (QChar ch : pattern) {
        if (!nodes[node].next.contains(ch)) {
            nodes[node].next[ch] = nodes.size();
            nodes.emplace_back();
        }
        node = nodes[node].next[ch];
    }
    nodes[node].output.append(patternIndex);
}

void AhoCorasick::build() {
    QQueue<int> q;
    for (auto it = nodes[0].next.begin(); it != nodes[0].next.end(); ++it) {
        int child = it.value();
        nodes[child].fail = 0;
        q.enqueue(child);
    }
    while (!q.isEmpty()) {
        int v = q.dequeue();
        for (auto it = nodes[v].next.begin(); it != nodes[v].next.end(); ++it) {
            QChar ch = it.key();
            int u = it.value();
            int f = nodes[v].fail;
            while (f != 0 && !nodes[f].next.contains(ch))
                f = nodes[f].fail;
            if (nodes[f].next.contains(ch))
                nodes[u].fail = nodes[f].next[ch];
            else
                nodes[u].fail = 0;
            nodes[u].output.append(nodes[nodes[u].fail].output);
            q.enqueue(u);
        }
    }
}

QSet<int> AhoCorasick::scan(const QString &text) const {
    QSet<int> matchedIndices;
    int state = 0;
    for (QChar ch : text) {
        while (state != 0 && !nodes[state].next.contains(ch))
            state = nodes[state].fail;
        if (nodes[state].next.contains(ch))
            state = nodes[state].next[ch];
        for (int idx : nodes[state].output)
            matchedIndices.insert(idx);
    }
    return matchedIndices;
}

// ---------- KeywordMatchConfigWidget 静态成员 ----------
QMap<int, AhoCorasick> KeywordMatchConfigWidget::s_acMatchers;
QMap<int, QList<KeywordMatchConfigWidget::RuleIndex>> KeywordMatchConfigWidget::s_rulesList;
QMap<int, QHash<QString, int>> KeywordMatchConfigWidget::s_exactMaps;
QMap<int, bool> KeywordMatchConfigWidget::s_matcherBuilt;

// ---------- KeywordMatchConfigWidget 实现 ----------
KeywordMatchConfigWidget::KeywordMatchConfigWidget(QWidget *parent) : QWidget(parent) {
    setupUI();
    initTable();

    loadAllRulesFromFile();
    connect(this, &KeywordMatchConfigWidget::needLoadRules,
            this, &KeywordMatchConfigWidget::loadRulesForRobot,
            Qt::QueuedConnection);
    connect(this, &KeywordMatchConfigWidget::needRefreshTable,
            this, &KeywordMatchConfigWidget::refreshTable,
            Qt::QueuedConnection);
}

KeywordMatchConfigWidget::~KeywordMatchConfigWidget() {}
void KeywordMatchConfigWidget::refreshTable()
{
    if (g_appid == 0) return;
    if (!rulesMap.contains(g_appid))
    {
        ruleTable->setRowCount(0);
        return;
    }
    bool wasBlocked = ruleTable->blockSignals(true);
    const QList<KeywordMatchRule> &rules = rulesMap[g_appid];
    ruleTable->setRowCount(rules.size());
    for (int i = 0; i < rules.size(); ++i)
        setRuleItemToRow(i, rules[i]);
    ruleTable->blockSignals(wasBlocked);
}
void KeywordMatchConfigWidget::setupUI() {
    mainSplitter = new QSplitter(Qt::Horizontal, this);


    QWidget *rightWidget = new QWidget;
    QVBoxLayout *rightLayout = new QVBoxLayout(rightWidget);
    QLabel *ruleLabel = new QLabel("关键词匹配规则表 (可拖拽行首移动) 注意 只有精确 允许多key 也就是|||分割 其他代表这个关键词必须存在(参数数量仅限于类型1)");
    ruleTable = new MovableKeywordTable;
    ruleTable->setAlternatingRowColors(true);
    ruleTable->setStyleSheet(
        "QTableWidget::item:selected { background-color: #cce8cf; color: #1e3c2c; }"
        "QTableWidget::item:selected:focus { background-color: #a8d5aa; }"
        );

    QHBoxLayout *btnLayout = new QHBoxLayout;
    saveBtn = new QPushButton("保存");
    addBtn = new QPushButton("添加行");
    deleteBtn = new QPushButton("删除行");
    copyRowBtn = new QPushButton("复制一行");
    copyAllBtn = new QPushButton("复制全部");
    pasteBtn = new QPushButton("从剪贴板添加");
    moveUpBtn = new QPushButton("上移行");
    moveDownBtn = new QPushButton("下移行");
    btnLayout->addWidget(saveBtn);
    btnLayout->addWidget(addBtn);
    btnLayout->addWidget(deleteBtn);
    btnLayout->addWidget(copyRowBtn);
    btnLayout->addWidget(copyAllBtn);
    btnLayout->addWidget(pasteBtn);
    btnLayout->addWidget(moveUpBtn);
    btnLayout->addWidget(moveDownBtn);
    btnLayout->addStretch();

    rightLayout->addWidget(ruleLabel);
    rightLayout->addWidget(ruleTable);
    rightLayout->addLayout(btnLayout);


    mainSplitter->addWidget(rightWidget);
    mainSplitter->setStretchFactor(0, 1);
    mainSplitter->setStretchFactor(1, 3);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(mainSplitter);
    setLayout(mainLayout);

    // 信号连接

    connect(addBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onAddRow);
    connect(deleteBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onDeleteRow);
    connect(copyRowBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onCopyRow);
    connect(copyAllBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onCopyAllRows);
    connect(pasteBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onPasteFromClipboard);
    connect(moveUpBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onMoveRowUp);
    connect(moveDownBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onMoveRowDown);
    connect(saveBtn, &QPushButton::clicked, this, &KeywordMatchConfigWidget::onSaveToFile);
    connect(ruleTable, &MovableKeywordTable::rowsSwapped, this, &KeywordMatchConfigWidget::onRowsSwapped);
    connect(ruleTable, &QTableWidget::itemChanged, this, &KeywordMatchConfigWidget::onTableDataChanged);
}

void KeywordMatchConfigWidget::initTable() {
    QStringList headers = {"关键词 (|||分隔多个)", "匹配类型", "回复内容", "禁止词 (|||分隔多个)","参数数量(类型1可用)","参数不满足回复(类型1可用)"};
    ruleTable->setColumnCount(headers.size());
    ruleTable->setHorizontalHeaderLabels(headers);
    //ruleTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    // 启用列固定宽度30，其他列自动拉伸
    ruleTable->horizontalHeader()->setSectionResizeMode(COL_ENABLED, QHeaderView::Fixed);
    ruleTable->setColumnWidth(0, 200);
    ruleTable->setColumnWidth(1, 200);
    ruleTable->setColumnWidth(2, 200);
    ruleTable->setColumnWidth(3, 200);
    ruleTable->setColumnWidth(4, 200);
    ruleTable->setColumnWidth(5, 200);
    ruleTable->verticalHeader()->setVisible(true);

    // 关键词 / 回复内容 / 禁止词 / 参数不满足回复 → 多行编辑器（回车换行，Ctrl+回车确认）；
    // 匹配类型（下拉）和参数数量（纯数字）保持默认单行。
    auto *mlDelegate = new MultiLineDelegate(ruleTable);
    for (int c = 0; c < headers.size(); ++c) {
        if (c == COL_MATCH_TYPE || c == 4) continue;    // 4 = 参数数量
        ruleTable->setItemDelegateForColumn(c, mlDelegate);
    }
    // 单元格里只显示一行（delegate 折叠 + 省略号），行高不再被多行内容撑开；
    // 完整内容看 tooltip，点一下选中、再点一下（或双击）才弹出大编辑器。
    ruleTable->setWordWrap(true);
    ruleTable->verticalHeader()->setMinimumSectionSize(30);          // 单行的行别再被压矮
    ruleTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    ruleTable->setEditTriggers(QAbstractItemView::DoubleClicked
                               | QAbstractItemView::EditKeyPressed
                               | QAbstractItemView::AnyKeyPressed
                               | QAbstractItemView::SelectedClicked);
}



void KeywordMatchConfigWidget::列表行被单击() {

    if (g_appid!=0) {

        emit needLoadRules(g_appid);
    } else {

        ruleTable->setRowCount(0);
    }
}

void KeywordMatchConfigWidget::saveCurrentRulesToMap() {
    if (g_appid == 0) return;
    QList<KeywordMatchRule> rules;
    for (int row = 0; row < ruleTable->rowCount(); ++row)
        rules.append(getRuleItemFromRow(row));
    rulesMap[g_appid] = rules;
}

void KeywordMatchConfigWidget::loadRulesForRobot(int robotId) {
    static bool isLoading = false;
    if (isLoading) return;
    isLoading = true;

    // 直接调用 refreshTable（或使用异步信号）
    refreshTable();

    isLoading = false;
    buildMatcherForRobot(robotId);
}

void KeywordMatchConfigWidget::setRuleItemToRow(int row, const KeywordMatchRule &rule) {
    while (row >= ruleTable->rowCount()) ruleTable->insertRow(ruleTable->rowCount());

    auto ensureItem = [this, row](int col) -> QTableWidgetItem* {
        QTableWidgetItem *it = ruleTable->item(row, col);
        if (!it) {
            it = new QTableWidgetItem;
            ruleTable->setItem(row, col, it);
        }
        return it;
    };

    QTableWidgetItem *checkItem = ensureItem(COL_ENABLED);
    //checkItem->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    checkItem->setCheckState(rule.enabled ? Qt::Checked : Qt::Unchecked);

    ensureItem(COL_KEYWORDS)->setText(rule.keywords.join("|||"));
    ensureItem(COL_REPLY)->setText(rule.replyContent);
    ensureItem(COL_FORBIDDEN)->setText(rule.forbiddenWords.join("|||"));
    if(rule.matchType==1)
    {
        ensureItem(4)->setText(QString::number(rule.cans));
        ensureItem(5)->setText(rule.err);
    }
    QComboBox *combo = new QComboBox(ruleTable);
    combo->addItem("0精确", 0);
    combo->addItem("1指令头(首个为头,其余必含)", 1);
    combo->addItem("2包含(全部须出现)", 2);
    combo->setCurrentIndex(combo->findData(rule.matchType));
    combo->setStyleSheet("QComboBox { border: none; background: transparent; }");
    ruleTable->setCellWidget(row, COL_MATCH_TYPE, combo);
    delete ruleTable->takeItem(row, COL_MATCH_TYPE);
}

KeywordMatchRule KeywordMatchConfigWidget::getRuleItemFromRow(int row) const {
    KeywordMatchRule rule;
    if (row < 0 || row >= ruleTable->rowCount()) return rule;

    QTableWidgetItem *checkItem = ruleTable->item(row, COL_ENABLED);
    rule.enabled = checkItem && (checkItem->checkState() == Qt::Checked);

    auto text = [this, row](int col) -> QString {
        QTableWidgetItem *it = ruleTable->item(row, col);
        return it ? it->text() : "";
    };
    rule.keywords = text(COL_KEYWORDS).split("|||", Qt::SkipEmptyParts);
    rule.replyContent = text(COL_REPLY);
    rule.forbiddenWords = text(COL_FORBIDDEN).split("|||", Qt::SkipEmptyParts);
    rule.cans = text(4).toInt();
    rule.err = text(5);
    QWidget *widget = ruleTable->cellWidget(row, COL_MATCH_TYPE);
    if (auto *combo = qobject_cast<QComboBox*>(widget))
        rule.matchType = combo->currentData().toInt();
    else
        rule.matchType = text(COL_MATCH_TYPE).toInt();
    rule.keywordCount = rule.keywords.size();
    rule.primaryLen = rule.keywords.isEmpty() ? 0 : rule.keywords.first().length();
    return rule;
}

void KeywordMatchConfigWidget::addRowFromRuleItem(const KeywordMatchRule &rule) {
    int row = ruleTable->rowCount();
    ruleTable->insertRow(row);
    setRuleItemToRow(row, rule);
    ruleTable->selectRow(row);
}

void KeywordMatchConfigWidget::onAddRow() {
    KeywordMatchRule newRule;
    newRule.enabled = true;
    newRule.keywords << "新关键词";
    newRule.matchType = 2;
    newRule.replyContent = R"(#python 不带这行就是普通信息
api.outlog(f"收到来自 {msg.appid} 的消息")
__result__ = f"收到来自 {msg.appid} 的消息"
)";
    newRule.forbiddenWords.clear();

    // 添加到数据
    if (g_appid != 0) {
        rulesMap[g_appid].append(newRule);
        // 断开信号，刷新表格
        disconnect(ruleTable, &QTableWidget::itemChanged,
                   this, &KeywordMatchConfigWidget::onTableDataChanged);
        emit needRefreshTable();
        ruleTable->selectRow(rulesMap[g_appid].size() - 1);
    }
}

void KeywordMatchConfigWidget::onDeleteRow() {
    int row = ruleTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "提示", "请先选中要删除的行");
        return;
    }
    if (g_appid == 0 || !rulesMap.contains(g_appid)) return;

    QList<KeywordMatchRule> &rules = rulesMap[g_appid];
    if (row >= rules.size()) return;

    rules.removeAt(row);
    disconnect(ruleTable, &QTableWidget::itemChanged,
               this, &KeywordMatchConfigWidget::onTableDataChanged);
    emit needRefreshTable();

    if (row < rules.size()) {
        ruleTable->selectRow(row);
    } else if (rules.size() > 0) {
        ruleTable->selectRow(rules.size() - 1);
    }
}
void KeywordMatchConfigWidget::onCopyRow() {
    int row = ruleTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "提示", "请先选中要复制的行");
        return;
    }
    KeywordMatchRule rule = getRuleItemFromRow(row);
    QString line = QString("%1\t%2\t%3\t%4\t%5\t%6\t%7")
                       .arg(rule.enabled ? "1" : "0",rule.keywords.join("|||"))
                       .arg(rule.matchType)
                       .arg(rule.replyContent, rule.forbiddenWords.join("|||"))
                       .arg(rule.cans).arg(rule.err);
    QApplication::clipboard()->setText(line);
    QMessageBox::information(this, "提示", "已复制当前行到剪贴板");
}

void KeywordMatchConfigWidget::onCopyAllRows() {
    QStringList tsv = getTableAsTSV();
    if (tsv.isEmpty()) {
        QMessageBox::information(this, "提示", "没有可复制的内容");
        return;
    }
    QApplication::clipboard()->setText(tsv.join("\n"));
    QMessageBox::information(this, "提示", QString("已复制 %1 行").arg(tsv.size()));
}

void KeywordMatchConfigWidget::onPasteFromClipboard() {
    QString text = QApplication::clipboard()->text();
    if (text.isEmpty()) {
        QMessageBox::information(this, "提示", "剪贴板为空");
        return;
    }
    addRowsFromTSV(text);
    onTableDataChanged();
}

void KeywordMatchConfigWidget::onMoveRowUp() {
    int row = ruleTable->currentRow();
    if (row <= 0) {
        QMessageBox::information(this, "提示", "无法上移");
        return;
    }
    saveCurrentRulesToMap();
    if (!rulesMap.contains(g_appid)) return;
    QList<KeywordMatchRule> &rules = rulesMap[g_appid];
    if (row >= rules.size()) return;
    qSwap(rules[row], rules[row-1]);
    loadRulesForRobot(g_appid);
    ruleTable->selectRow(row-1);
}

void KeywordMatchConfigWidget::onMoveRowDown() {
    int row = ruleTable->currentRow();
    if (row < 0 || row >= ruleTable->rowCount() - 1) {
        QMessageBox::information(this, "提示", "无法下移");
        return;
    }
    saveCurrentRulesToMap();
    if (!rulesMap.contains(g_appid)) return;
    QList<KeywordMatchRule> &rules = rulesMap[g_appid];
    if (row+1 >= rules.size()) return;
    qSwap(rules[row], rules[row+1]);
    loadRulesForRobot(g_appid);
    ruleTable->selectRow(row+1);
}

void KeywordMatchConfigWidget::onRowsSwapped(int fromRow, int toRow) {
    if (g_appid == 0) return;
    if (!rulesMap.contains(g_appid)) return;

    QList<KeywordMatchRule> &rules = rulesMap[g_appid];
    if (fromRow < 0 || fromRow >= rules.size() || toRow < 0 || toRow >= rules.size())
        return;

    // 交换数据
    KeywordMatchRule moving = rules.takeAt(fromRow);
    int insertPos = toRow;
    if (toRow >= fromRow && insertPos < rules.size()) insertPos++;
    rules.insert(insertPos, moving);

    // 断开 itemChanged 信号，防止刷新时触发
    disconnect(ruleTable, &QTableWidget::itemChanged,
               this, &KeywordMatchConfigWidget::onTableDataChanged);

    // 异步刷新表格
    emit needRefreshTable();

    // 选中目标行
    ruleTable->selectRow(toRow);
}

void KeywordMatchConfigWidget::onTableDataChanged() {
    if (g_appid == 0) return;
    saveCurrentRulesToMap();
    buildMatcherForRobot(g_appid);
}

void KeywordMatchConfigWidget::onSaveToFile() {
    if (g_appid == 0) return;
    saveCurrentRulesToMap();
    if (!saveAllRulesToFile()) {
        QMessageBox::warning(this, "保存失败", "关键词匹配规则写入 keyword_match_rules.json 失败");
        return;
    }
    buildMatcherForRobot(g_appid);
    QMessageBox::information(this, "保存成功", "关键词匹配规则已保存到 keyword_match_rules.json");
}

QStringList KeywordMatchConfigWidget::getTableAsTSV() const {
    QStringList lines;
    for (int row = 0; row < ruleTable->rowCount(); ++row) {
        KeywordMatchRule rule = getRuleItemFromRow(row);
        QStringList fields;
        fields << (rule.enabled ? "1" : "0");
        fields << rule.keywords.join("|||");
        fields << QString::number(rule.matchType);
        fields << rule.replyContent;
        fields << rule.forbiddenWords.join("|||");
        fields << QString::number(rule.cans);
        fields << rule.err;
        lines << fields.join("\t");
    }
    return lines;
}

void KeywordMatchConfigWidget::addRowsFromTSV(const QString &tsv) {
    const QStringList lines = tsv.split("\n", Qt::SkipEmptyParts);
    int added = 0;
    for (const QString &line : lines) {
        QStringList parts = line.split("\t");
        if (parts.size() >= 7) {
            KeywordMatchRule rule;
            rule.enabled = (parts[0] == "1");
            rule.keywords = parts[1].split("|||", Qt::SkipEmptyParts);
            rule.matchType = parts[2].toInt();
            rule.replyContent = parts[3];
            rule.forbiddenWords = parts[4].split("|||", Qt::SkipEmptyParts);
            rule.cans = parts[5].toInt();
            rule.err = parts[6];
            addRowFromRuleItem(rule);
            added++;
        } else if (parts.size() >= 1 && !line.trimmed().isEmpty()) {
            KeywordMatchRule rule;
            rule.keywords << line.trimmed();
            addRowFromRuleItem(rule);
            added++;
        }
    }
    if (added > 0) {
        onTableDataChanged();
        QMessageBox::information(this, "提示", QString("成功添加 %1 行").arg(added));
    } else {
        QMessageBox::warning(this, "警告", "剪贴板中没有有效数据");
    }
}

bool KeywordMatchConfigWidget::saveAllRulesToFile(const QString &filePath) {
    QJsonObject root;
    for (auto it = rulesMap.begin(); it != rulesMap.end(); ++it) {
        QJsonArray arr;
        for (const KeywordMatchRule &rule : it.value())
            arr.append(rule.toJson());
        root[QString::number(it.key())] = arr;
    }
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        qWarning() << "Cannot save keyword match rules to" << filePath;
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    file.close();
    return true;
}

void KeywordMatchConfigWidget::loadAllRulesFromFile(const QString &filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) return;
    QByteArray data = file.readAll();
    QJsonDocument doc = QJsonDocument::fromJson(data);
    if (!doc.isObject()) return;
    QJsonObject root = doc.object();
    rulesMap.clear();
    for (auto it = root.begin(); it != root.end(); ++it) {
        int robotId = it.key().toInt();
        const QJsonArray arr = it.value().toArray();
        QList<KeywordMatchRule> rules;
        for (const QJsonValue &val : arr) {
            if (val.isObject())
                rules.append(KeywordMatchRule::fromJson(val.toObject()));
        }
        rulesMap[robotId] = rules;
        buildMatcherForRobot(robotId);
    }
}
void KeywordMatchConfigWidget::buildMatcherForRobot(int appid) {
    if (!rulesMap.contains(appid)) return;
    const auto &rules = rulesMap [appid];


    QHash<QString, int> exactMap;
    AhoCorasick ac;


    exactMap.reserve(rules.size() * 2);

    for (int i = 0; i < rules.size(); ++i) {
        auto &rule = rules[i];
        if (!rule.enabled) continue;

        if (rule.matchType == 0) {
            for (const QString &kw : rule.keywords) {   // 引用，不拷贝
                if (!exactMap.contains(kw)) {
                    exactMap[kw] = i;
                }
            }
            continue;
        }

        for (const QString &kw : rule.keywords) {
            ac.insert(kw, i);   // AC 内部可能拷贝，但无法避免
        }

    }

    ac.build();
    s_acMatchers[appid] = ac;

    s_exactMaps[appid] = exactMap;
    s_matcherBuilt[appid] = true;
}

QString KeywordMatchConfigWidget::match(int appid, const QString &msg) {
    if (!s_matcherBuilt.value(appid, false)) return QString();
    const auto &ac = s_acMatchers[appid];
    const auto &ruleList = rulesMap[appid];
    const auto &exactMap = s_exactMaps[appid];

    auto it = exactMap.constFind(msg);
    if (it != exactMap.end()) {
        int idx = it.value();
        const auto &ri = ruleList[idx];
        bool forbidden = false;
        for (const QString &fw : ri.forbiddenWords) {
            if (msg.contains(fw)) { forbidden = true; break; }
        }
        if (!forbidden) return ri.replyContent;
    }

    QSet<int> candidateSet = ac.scan(msg);
    QList<int> candidates = candidateSet.values();

    std::sort(candidates.begin(), candidates.end(), [&](int a, int b) {
        const auto &ruleA = ruleList[a];
        const auto &ruleB = ruleList[b];


        if (ruleA.keywordCount != ruleB.keywordCount) {
            return ruleA.keywordCount > ruleB.keywordCount;
        }

        if (ruleA.primaryLen != ruleB.primaryLen) {
            return ruleA.primaryLen > ruleB.primaryLen;
        }

        return a < b;
    });

    for (int idx : std::as_const(candidates)) {
        const auto &ri = ruleList[idx];
        if (ri.matchType == 0) continue;

        bool forbidden = false;
        for (const QString &fw : ri.forbiddenWords) {
            if (msg.contains(fw)) { forbidden = true; break; }
        }
        if (forbidden) continue;

        if (ri.matchType == 2) {
            bool allHit = true;
            for (const QString &kw : ri.keywords) {
                if (!msg.contains(kw)) { allHit = false; break; }
            }
            if (allHit) return ri.replyContent;
        } else if(ri.matchType == 1) { // 指令头模式
            if (ri.keywords.isEmpty()) continue;
            QString header = ri.keywords.first();
            if (!msg.startsWith(header)) continue;
            QString remaining = msg.mid(header.length());
            bool allSubHit = true;
            for (int i = 1; i < ri.keywords.size(); ++i) {
                if (!remaining.contains(ri.keywords[i])) { allSubHit = false; break; }
            }
            if (allSubHit){
                if(ri.replyContent.contains(QStringLiteral("[参数1]")))
                {
                    QString reply=ri.replyContent;
                    QStringList list = remaining.split(QStringLiteral(" "));
                    if(ri.cans>list.size()) return ri.err;
                    int i=0;
                    for(const auto & text :std::as_const(list))
                    {
                        i++;
                        reply.replace(QStringLiteral("[参数%1]").arg(i),text);
                    }
                    return reply;
                }

                return ri.replyContent;
            }
        }else{
            if (ri.keywords.isEmpty()) continue;
            if(ri.keywords[0] == msg) return ri.replyContent;
        }
    }
    return QString();
}

// ──────────────────────────────────────────────────────────────────────────
// AI 工作台 manage_qa 工具：按 appid 管理问答（关键词匹配规则）
// ──────────────────────────────────────────────────────────────────────────
static QStringList kwFieldList(const QJsonObject &f, const QStringList &keys, bool *found)
{
    *found = false;
    for (const QString &k : keys) {
        if (!f.contains(k)) continue;
        *found = true;
        const QJsonValue v = f.value(k);
        QStringList out;
        if (v.isArray()) {
            for (const QJsonValue &it : v.toArray()) {
                const QString s = it.toVariant().toString().trimmed();
                if (!s.isEmpty()) out << s;
            }
        } else {
            const QString s = v.toVariant().toString();
            for (const QString &p : s.split(QStringLiteral("|||"), Qt::SkipEmptyParts)) {
                const QString t = p.trimmed();
                if (!t.isEmpty()) out << t;
            }
        }
        return out;
    }
    return QStringList();
}

static QString kwFieldStr(const QJsonObject &f, const QStringList &keys, bool *found)
{
    *found = false;
    for (const QString &k : keys) {
        if (!f.contains(k)) continue;
        *found = true;
        const QJsonValue v = f.value(k);
        if (v.isNull() || v.isUndefined()) return QString();
        return v.toVariant().toString();
    }
    return QString();
}

static int kwParseMatchType(const QJsonValue &v)
{
    if (v.isDouble()) {
        const int m = v.toInt();
        return (m >= 0 && m <= 2) ? m : 0;
    }
    const QString s = v.toVariant().toString().trimmed();
    if (s == QLatin1String("0")) return 0;
    if (s == QLatin1String("1")) return 1;
    if (s == QLatin1String("2")) return 2;
    if (s.contains(QStringLiteral("精确")) || s.contains(QStringLiteral("完全"))
        || s.contains(QStringLiteral("exact"), Qt::CaseInsensitive))
        return 0;
    if (s.contains(QStringLiteral("指令头")) || s.contains(QStringLiteral("开头"))
        || s.contains(QStringLiteral("前缀")) || s.contains(QStringLiteral("head"), Qt::CaseInsensitive)
        || s.contains(QStringLiteral("prefix"), Qt::CaseInsensitive))
        return 1;
    if (s.contains(QStringLiteral("包含")) || s.contains(QStringLiteral("全部"))
        || s.contains(QStringLiteral("contains"), Qt::CaseInsensitive)
        || s.contains(QStringLiteral("include"), Qt::CaseInsensitive))
        return 2;
    return 0;
}

static bool kwParseBool(const QJsonValue &v, bool def)
{
    if (v.isBool()) return v.toBool();
    if (v.isDouble()) return v.toInt() != 0;
    const QString s = v.toVariant().toString().trimmed().toLower();
    if (s.isEmpty()) return def;
    if (s == QLatin1String("0") || s == QLatin1String("false") || s == QLatin1String("off")
        || s == QLatin1String("no") || s.contains(QStringLiteral("停用")) || s.contains(QStringLiteral("禁用"))
        || s.contains(QStringLiteral("关闭")) || s == QStringLiteral("否"))
        return false;
    if (s == QLatin1String("1") || s == QLatin1String("true") || s == QLatin1String("on")
        || s == QLatin1String("yes") || s.contains(QStringLiteral("启用")) || s.contains(QStringLiteral("开启"))
        || s == QStringLiteral("是"))
        return true;
    return def;
}

// 规则定位：1 起的序号（#2 / 2 都认）；不是数字则按关键词精确匹配第一条
static int kwIndexOfRule(const QList<KeywordMatchRule> &rules, const QString &key)
{
    QString k = key.trimmed();
    if (k.isEmpty()) return -1;
    QString numStr = k;
    if (numStr.startsWith(QLatin1Char('#'))) numStr = numStr.mid(1).trimmed();
    bool ok = false;
    const int num = numStr.toInt(&ok);
    if (ok) {
        if (num >= 1 && num <= rules.size()) return num - 1;
        return -1;
    }
    for (int i = 0; i < rules.size(); ++i) {
        if (rules.at(i).keywords.contains(k)) return i;
    }
    return -1;
}

static QString kwClipOneLine(const QString &s, int maxLen)
{
    QString t = s;
    t.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
    t = t.simplified();
    return t.size() > maxLen ? t.left(maxLen) + QStringLiteral("…") : t;
}

static QString kwTypeName(int matchType)
{
    if (matchType == 0) return QStringLiteral("0精确");
    if (matchType == 1) return QStringLiteral("1指令头(首个为头,其余必含)");
    return QStringLiteral("2包含(全部须出现)");
}

QString KeywordMatchConfigWidget::aiManageRules(const QString &action, int appid, const QString &key, const QString &fieldsJson)
{
    // 工具可能在 AI 工作线程里调用：转到本控件所在（GUI）线程执行，动表格/UI 才安全
    if (QThread::currentThread() != this->thread()) {
        QString ret;
        QMetaObject::invokeMethod(this, [&]() {
            ret = aiManageRules(action, appid, key, fieldsJson);
        }, Qt::BlockingQueuedConnection);
        return ret;
    }

    QString act = action.trimmed().toLower();
    if (act.isEmpty()) act = QStringLiteral("list");
    if (act == QStringLiteral("列出") || act == QStringLiteral("列表") || act == QStringLiteral("查看")
        || act == QStringLiteral("读取") || act == QStringLiteral("read") || act == QStringLiteral("ls")
        || act == QStringLiteral("show"))
        act = QStringLiteral("list");
    else if (act == QStringLiteral("详情") || act == QStringLiteral("查看详情") || act == QStringLiteral("查"))
        act = QStringLiteral("get");
    else if (act == QStringLiteral("添加") || act == QStringLiteral("新增") || act == QStringLiteral("新建")
             || act == QStringLiteral("create") || act == QStringLiteral("new"))
        act = QStringLiteral("add");
    else if (act == QStringLiteral("修改") || act == QStringLiteral("更新") || act == QStringLiteral("编辑")
             || act == QStringLiteral("edit") || act == QStringLiteral("modify") || act == QStringLiteral("set")
             || act == QStringLiteral("update"))
        act = QStringLiteral("update");
    else if (act == QStringLiteral("启用") || act == QStringLiteral("开启") || act == QStringLiteral("打开")
             || act == QStringLiteral("on") || act == QStringLiteral("enable"))
        act = QStringLiteral("enable");
    else if (act == QStringLiteral("停用") || act == QStringLiteral("禁用") || act == QStringLiteral("关闭")
             || act == QStringLiteral("off") || act == QStringLiteral("disable"))
        act = QStringLiteral("disable");
    else if (act == QStringLiteral("删除") || act == QStringLiteral("移除") || act == QStringLiteral("删")
             || act == QStringLiteral("del") || act == QStringLiteral("remove") || act == QStringLiteral("delete"))
        act = QStringLiteral("delete");

    if (act != QStringLiteral("list") && act != QStringLiteral("get") && act != QStringLiteral("add")
        && act != QStringLiteral("update") && act != QStringLiteral("enable")
        && act != QStringLiteral("disable") && act != QStringLiteral("delete"))
        return QStringLiteral("错误：未知操作「%1」，可用 list / get / add / update / enable / disable / delete")
            .arg(action);

    if (appid <= 0)
        return QStringLiteral("错误：需要在 p2 指定机器人 appid（正整数，如 10020001）");

    if (act == QStringLiteral("list")) {
        const QString kw = key.trimmed();
        const auto it = rulesMap.constFind(appid);
        if (it == rulesMap.constEnd() || it.value().isEmpty())
            return QStringLiteral("appid=%1 下没有问答规则。").arg(appid);
        const QList<KeywordMatchRule> &rules = it.value();
        QStringList lines;
        for (int i = 0; i < rules.size(); ++i) {
            const KeywordMatchRule &r = rules.at(i);
            if (!kw.isEmpty()) {
                bool hit = r.replyContent.contains(kw, Qt::CaseInsensitive);
                if (!hit) for (const QString &k : r.keywords) if (k.contains(kw, Qt::CaseInsensitive)) { hit = true; break; }
                if (!hit) for (const QString &k : r.forbiddenWords) if (k.contains(kw, Qt::CaseInsensitive)) { hit = true; break; }
                if (!hit) continue;
            }
            QString line = QStringLiteral("%1. %2 类型=%3 关键词=%4 禁止词=%5 回复=%6")
                .arg(i + 1)
                .arg(r.enabled ? QStringLiteral("[启用]") : QStringLiteral("[停用]"))
                .arg(kwTypeName(r.matchType))
                .arg(r.keywords.isEmpty() ? QStringLiteral("(无)") : r.keywords.join(QStringLiteral("|||")))
                .arg(r.forbiddenWords.isEmpty() ? QStringLiteral("(无)") : r.forbiddenWords.join(QStringLiteral("|||")))
                .arg(kwClipOneLine(r.replyContent, 80));
            if (r.matchType == 1)
                line += QStringLiteral(" 参数数量=%1 参数不足回复=%2").arg(r.cans).arg(kwClipOneLine(r.err, 30));
            lines << line;
        }
        if (lines.isEmpty())
            return QStringLiteral("appid=%1 下没有匹配「%2」的问答规则。").arg(appid).arg(kw);
        return QStringLiteral("appid=%1 共 %2 条问答规则（顺序即匹配优先级；p3 可传序号或关键词；p1=get 看完整内容）：\n%3")
            .arg(appid).arg(lines.size()).arg(lines.join(QLatin1Char('\n')));
    }

    if (act == QStringLiteral("get")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：get 需要在 p3 指定规则序号或关键词（可先 p1=list 查看）");
        const QList<KeywordMatchRule> rules = rulesMap.value(appid);
        const int idx = kwIndexOfRule(rules, key);
        if (idx < 0)
            return QStringLiteral("错误：appid=%1 下找不到规则「%2」（共 %3 条，可先 p1=list 查看）")
                .arg(appid).arg(key.trimmed()).arg(rules.size());
        QJsonObject o = rules.at(idx).toJson();
        o[QStringLiteral("appid")] = appid;
        o[QStringLiteral("index")] = idx + 1;
        return QStringLiteral("appid=%1 第 %2 条问答规则完整数据：\n%3").arg(appid).arg(idx + 1)
            .arg(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)));
    }

    // 字段别名（中英文都认）
    const QStringList kKeywords = QStringList() << QStringLiteral("keywords") << QStringLiteral("keyword")
                                                << QStringLiteral("关键词") << QStringLiteral("key");
    const QStringList kMatchT   = QStringList() << QStringLiteral("matchType") << QStringLiteral("match_type")
                                                << QStringLiteral("type") << QStringLiteral("匹配类型");
    const QStringList kReply    = QStringList() << QStringLiteral("reply") << QStringLiteral("replyContent")
                                                << QStringLiteral("content") << QStringLiteral("code")
                                                << QStringLiteral("python") << QStringLiteral("text")
                                                << QStringLiteral("回复内容") << QStringLiteral("回复")
                                                << QStringLiteral("内容");
    const QStringList kForbid   = QStringList() << QStringLiteral("forbidden") << QStringLiteral("forbiddenWords")
                                                << QStringLiteral("forbidden_words") << QStringLiteral("禁止词")
                                                << QStringLiteral("禁止");
    const QStringList kEnabled  = QStringList() << QStringLiteral("enabled") << QStringLiteral("启用");
    const QStringList kCans     = QStringList() << QStringLiteral("cans") << QStringLiteral("paramCount")
                                                << QStringLiteral("参数数量");
    const QStringList kErr      = QStringList() << QStringLiteral("err") << QStringLiteral("errorReply")
                                                << QStringLiteral("参数不满足回复") << QStringLiteral("报错回复");

    QJsonObject f;
    if (act == QStringLiteral("add") || act == QStringLiteral("update")) {
        QJsonParseError pe;
        const QJsonDocument fd = QJsonDocument::fromJson(fieldsJson.trimmed().toUtf8(), &pe);
        if (fieldsJson.trimmed().isEmpty() || pe.error != QJsonParseError::NoError || !fd.isObject())
            return QStringLiteral("错误：p4 需要是 JSON 对象，例如 {\"keywords\":\"气泡测试\",\"matchType\":2,\"reply\":\"回复内容\"}");
        f = fd.object();
    }
    const auto hasKey = [&f](const QStringList &ks) {
        for (const QString &k : ks) if (f.contains(k)) return true;
        return false;
    };
    const auto fieldVal = [&f](const QStringList &ks) -> QJsonValue {
        for (const QString &k : ks) if (f.contains(k)) return f.value(k);
        return QJsonValue();
    };

    const bool hadKey = rulesMap.contains(appid);
    const QList<KeywordMatchRule> oldRules = rulesMap.value(appid);
    const auto rollbackSave = [&]() {
        if (hadKey) rulesMap[appid] = oldRules;
        else rulesMap.remove(appid);
    };
    const auto commit = [&]() -> bool {
        if (!saveAllRulesToFile()) {
            rollbackSave();
            return false;
        }
        buildMatcherForRobot(appid);
        if (appid == g_appid) refreshTable();
        return true;
    };

    if (act == QStringLiteral("add")) {
        KeywordMatchRule r;
        bool okK = false;
        r.keywords = kwFieldList(f, kKeywords, &okK);
        if (r.keywords.isEmpty())
            return QStringLiteral("错误：缺少 keywords 关键词（字符串用 ||| 分隔多个，或 JSON 数组）");
        bool okR = false;
        r.replyContent = kwFieldStr(f, kReply, &okR);
        if (r.replyContent.trimmed().isEmpty())
            return QStringLiteral("错误：缺少 reply 回复内容（普通文本，或以 #python 开头的 Python 代码）");
        r.matchType = hasKey(kMatchT) ? kwParseMatchType(fieldVal(kMatchT)) : 2;
        if (r.matchType == 1) {
            bool okC = false;
            r.cans = qint16(kwFieldStr(f, kCans, &okC).toInt());
            bool okE = false;
            r.err = kwFieldStr(f, kErr, &okE);
        }
        bool okF = false;
        r.forbiddenWords = kwFieldList(f, kForbid, &okF);
        r.enabled = hasKey(kEnabled) ? kwParseBool(fieldVal(kEnabled), true) : true;
        r.keywordCount = r.keywords.size();
        r.primaryLen = r.keywords.first().length();
        rulesMap[appid].append(r);
        if (!commit())
            return QStringLiteral("错误：保存 data/keyword_match_rules.json 失败，规则未添加");
        return QStringLiteral("添加成功：appid=%1 第 %2 条 关键词=%3 类型=%4")
            .arg(appid).arg(rulesMap[appid].size()).arg(r.keywords.join(QStringLiteral("|||")), kwTypeName(r.matchType));
    }

    if (act == QStringLiteral("update")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：update 需要在 p3 指定规则序号或关键词（可先 p1=list 查看）");
        if (!rulesMap.contains(appid) || rulesMap.value(appid).isEmpty())
            return QStringLiteral("appid=%1 下没有问答规则。").arg(appid);
        QList<KeywordMatchRule> &rules = rulesMap[appid];
        const int idx = kwIndexOfRule(rules, key);
        if (idx < 0)
            return QStringLiteral("错误：appid=%1 下找不到规则「%2」（可先 p1=list 查看）")
                .arg(appid).arg(key.trimmed());
        KeywordMatchRule &r = rules[idx];
        if (hasKey(kKeywords)) {
            bool okK = false;
            const QStringList kws = kwFieldList(f, kKeywords, &okK);
            if (kws.isEmpty()) {
                rollbackSave();
                return QStringLiteral("错误：keywords 关键词不能改成空");
            }
            r.keywords = kws;
        }
        if (hasKey(kReply)) {
            bool okR = false;
            const QString rp = kwFieldStr(f, kReply, &okR);
            if (rp.trimmed().isEmpty()) {
                rollbackSave();
                return QStringLiteral("错误：reply 回复内容不能改成空");
            }
            r.replyContent = rp;
        }
        if (hasKey(kMatchT)) r.matchType = kwParseMatchType(fieldVal(kMatchT));
        if (hasKey(kForbid)) {
            bool okF = false;
            r.forbiddenWords = kwFieldList(f, kForbid, &okF);
        }
        if (hasKey(kEnabled)) r.enabled = kwParseBool(fieldVal(kEnabled), r.enabled);
        if (hasKey(kCans)) {
            bool okC = false;
            r.cans = qint16(kwFieldStr(f, kCans, &okC).toInt());
        }
        if (hasKey(kErr)) {
            bool okE = false;
            r.err = kwFieldStr(f, kErr, &okE);
        }
        r.keywordCount = r.keywords.size();
        r.primaryLen = r.keywords.isEmpty() ? 0 : r.keywords.first().length();
        if (!commit())
            return QStringLiteral("错误：保存 data/keyword_match_rules.json 失败，规则未修改");
        return QStringLiteral("更新成功：appid=%1 第 %2 条").arg(appid).arg(idx + 1);
    }

    if (act == QStringLiteral("enable") || act == QStringLiteral("disable")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：%1 需要在 p3 指定规则序号或关键词（可先 p1=list 查看）").arg(act);
        if (!rulesMap.contains(appid) || rulesMap.value(appid).isEmpty())
            return QStringLiteral("appid=%1 下没有问答规则。").arg(appid);
        QList<KeywordMatchRule> &rules = rulesMap[appid];
        const int idx = kwIndexOfRule(rules, key);
        if (idx < 0)
            return QStringLiteral("错误：appid=%1 下找不到规则「%2」（可先 p1=list 查看）")
                .arg(appid).arg(key.trimmed());
        const bool on = (act == QStringLiteral("enable"));
        rules[idx].enabled = on;
        if (!commit())
            return QStringLiteral("错误：保存 data/keyword_match_rules.json 失败，状态未修改");
        return QStringLiteral("%1成功：appid=%2 第 %3 条")
            .arg(on ? QStringLiteral("启用") : QStringLiteral("停用")).arg(appid).arg(idx + 1);
    }

    // delete
    if (key.trimmed().isEmpty())
        return QStringLiteral("错误：delete 需要在 p3 指定规则序号或关键词（可先 p1=list 查看）");
    if (!rulesMap.contains(appid) || rulesMap.value(appid).isEmpty())
        return QStringLiteral("appid=%1 下没有问答规则。").arg(appid);
    QList<KeywordMatchRule> &rules = rulesMap[appid];
    const int idx = kwIndexOfRule(rules, key);
    if (idx < 0)
        return QStringLiteral("错误：appid=%1 下找不到规则「%2」（可先 p1=list 查看）")
            .arg(appid).arg(key.trimmed());
    rules.removeAt(idx);
    if (!commit())
        return QStringLiteral("错误：保存 data/keyword_match_rules.json 失败，规则未删除");
    return QStringLiteral("删除成功：appid=%1 原第 %2 条").arg(appid).arg(idx + 1);
}