// forbiddenwordpage.cpp


#include "forbiddenwordpage.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QFileDialog>
#include <QFileInfo>
#include <QTextStream>
#include <QMessageBox>
#include <QStandardPaths>
#include <QDir>
#include <QDialog>
#include <QLineEdit>
#include <QShortcut>
#include <QTextDocument>


// ---------- 默认存储路径 ----------
QString ForbiddenWordPage::defaultFilePath() {

    return  "data/forbidden_words.txt";
}

void ForbiddenWordPage::loadFromDefaultFile() {
    QString path = defaultFilePath();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {

        refreshWordsEdit();
        buildAutomaton();
        saveToDefaultFile();   // 保存示例到文件
        return;
    }
    // 词库文件一律 UTF-8；老 GBK 文件由 decodeForbiddenWordsText() 兼容读入
    const QByteArray raw = file.readAll();
    const bool wasUtf8 = !QString::fromUtf8(raw).contains(QChar(0xFFFD));
    const QString text = decodeForbiddenWordsText(raw);
    file.close();

    QStringList words;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();   // 顺带去掉 Windows 的 \r
        if (!line.isEmpty())
            words << line;
    }
    if (!words.isEmpty())
        m_forbiddenWords = words;
    m_forbiddenWords.removeDuplicates();   // Qt 内置方法，原地去重

    refreshWordsEdit();
    buildAutomaton();

    // 读进来的是老 GBK 词库 → 顺手转存成 UTF-8，之后 WebUI / 别的工具直接读都不会乱码
    if (!wasUtf8)
        saveToDefaultFile();
}

void ForbiddenWordPage::saveToDefaultFile() {
    QStringList nonEmpty;
    for (const QString &w : std::as_const(m_forbiddenWords)) {
        if (!w.trimmed().isEmpty())
            nonEmpty << w.trimmed();
    }
    QString path = defaultFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {

        return;
    }
    // 明确写 UTF-8：QTextStream 在 Qt5 默认走系统码页（GBK），WebUI 那边按 UTF-8 读会乱码
    QByteArray body = nonEmpty.join(QLatin1Char('\n')).toUtf8();
    if (!body.isEmpty())
        body.append('\n');
    file.write(body);
    file.close();
}

// ---------- 构造与UI ----------
ForbiddenWordPage::ForbiddenWordPage(QWidget *parent)
    : QWidget(parent), m_ac(nullptr), m_updating(false) {
    setupUI();
    loadFromDefaultFile();   // 运行时加载已有数据
}

ForbiddenWordPage::~ForbiddenWordPage() {
    delete m_ac;
}

void ForbiddenWordPage::setupUI() {
    // ---------- 左：违禁词文本框（纯文本，一行一个词） ----------
    QGroupBox *wordsGroup = new QGroupBox("违禁词（一行一个）", this);
    m_wordsEdit = new QTextEdit(wordsGroup);
    m_wordsEdit->setPlaceholderText("每行输入一个违禁词");

    m_saveBtn = new QPushButton("导出到文件", wordsGroup);
    m_importBtn = new QPushButton("批量导入", wordsGroup);
    m_findBtn = new QPushButton("查找", wordsGroup);
    m_countLabel = new QLabel(wordsGroup);

    QHBoxLayout *btnLayout = new QHBoxLayout;
    btnLayout->addWidget(m_saveBtn);
    btnLayout->addWidget(m_importBtn);
    btnLayout->addWidget(m_findBtn);
    btnLayout->addStretch();
    btnLayout->addWidget(m_countLabel);

    QVBoxLayout *wordsLayout = new QVBoxLayout(wordsGroup);
    wordsLayout->addWidget(m_wordsEdit, 1);
    wordsLayout->addLayout(btnLayout);

    // ---------- 右：过滤测试 ----------
    QGroupBox *testGroup = new QGroupBox("过滤测试", this);
    QLabel *inputLabel = new QLabel("输入文本:", testGroup);
    m_testInputEdit = new QTextEdit(testGroup);
    QPushButton *testBtn = new QPushButton("过滤", testGroup);
    QLabel *resultLabel = new QLabel("过滤结果:", testGroup);
    m_testResultLabel = new QLabel(testGroup);
    m_testResultLabel->setWordWrap(true);
    m_testResultLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_testResultLabel->setFrameStyle(QFrame::Box | QFrame::Sunken);
    m_testResultLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    QVBoxLayout *testLayout = new QVBoxLayout(testGroup);
    testLayout->addWidget(inputLabel);
    testLayout->addWidget(m_testInputEdit, 1);
    testLayout->addWidget(testBtn);
    testLayout->addWidget(resultLabel);
    testLayout->addWidget(m_testResultLabel, 1);

    // ---------- 左右布局 ----------
    QHBoxLayout *mainLayout = new QHBoxLayout(this);
    mainLayout->addWidget(wordsGroup, 1);
    mainLayout->addWidget(testGroup, 1);

    // 输入停顿后再重建自动机并落盘，避免每敲一个字都重建 AC
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(400);
    connect(m_saveTimer, &QTimer::timeout, this, &ForbiddenWordPage::flushPendingWords);

    connect(m_saveBtn, &QPushButton::clicked, this, &ForbiddenWordPage::onSave);
    connect(m_importBtn, &QPushButton::clicked, this, &ForbiddenWordPage::onBatchImport);
    connect(testBtn, &QPushButton::clicked, this, &ForbiddenWordPage::onTestFilter);
    connect(m_wordsEdit, &QTextEdit::textChanged, this, &ForbiddenWordPage::onWordsTextChanged);
    connect(m_findBtn, &QPushButton::clicked, this, &ForbiddenWordPage::showFindDialog);

    // 文本框里按 Ctrl+F 弹查找对话框
    QShortcut *findShortcut = new QShortcut(QKeySequence::Find, m_wordsEdit);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, &ForbiddenWordPage::showFindDialog);
}

void ForbiddenWordPage::showFindDialog() {
    if (!m_findDialog) {
        m_findDialog = new QDialog(this);
        m_findDialog->setWindowTitle("查找违禁词");
        m_findDialog->setModal(false);
        m_findEdit = new QLineEdit(m_findDialog);
        m_findEdit->setPlaceholderText("输入要查找的词");
        m_findEdit->setMinimumWidth(200);
        QPushButton *prevBtn = new QPushButton("查找上一个", m_findDialog);
        QPushButton *nextBtn = new QPushButton("查找下一个", m_findDialog);
        nextBtn->setDefault(true);
        QPushButton *closeBtn = new QPushButton("关闭", m_findDialog);
        m_findStatusLabel = new QLabel(m_findDialog);

        QHBoxLayout *row = new QHBoxLayout;
        row->addWidget(prevBtn);
        row->addWidget(nextBtn);
        row->addWidget(closeBtn);
        row->addStretch();

        QVBoxLayout *lay = new QVBoxLayout(m_findDialog);
        lay->addWidget(m_findEdit);
        lay->addLayout(row);
        lay->addWidget(m_findStatusLabel);

        connect(nextBtn, &QPushButton::clicked, this, [this]() {
            findInWords(m_findEdit->text().trimmed(), false);
        });
        connect(prevBtn, &QPushButton::clicked, this, [this]() {
            findInWords(m_findEdit->text().trimmed(), true);
        });
        connect(m_findEdit, &QLineEdit::returnPressed, this, [this]() {
            findInWords(m_findEdit->text().trimmed(), false);
        });
        connect(m_findEdit, &QLineEdit::textChanged, this, [this]() {
            if (m_findStatusLabel) m_findStatusLabel->clear();
        });
        connect(closeBtn, &QPushButton::clicked, m_findDialog, &QDialog::hide);
    }

    // 文本框里选中了单行文字则预填，省得再敲
    const QString sel = m_wordsEdit->textCursor().selectedText().trimmed();
    if (!sel.isEmpty() && !sel.contains(QChar(0x2029)) && !sel.contains(QLatin1Char('\n')))
        m_findEdit->setText(sel);

    m_findDialog->show();
    m_findDialog->raise();
    m_findDialog->activateWindow();
    m_findEdit->setFocus();
    m_findEdit->selectAll();
}

void ForbiddenWordPage::findInWords(const QString &text, bool backward) {
    if (text.isEmpty()) {
        if (m_findStatusLabel) m_findStatusLabel->setText("请输入要查找的内容");
        return;
    }

    QTextDocument::FindFlags flags;
    if (backward) flags |= QTextDocument::FindBackward;

    bool found = m_wordsEdit->find(text, flags);
    if (!found) {
        // 到头了就从另一端绕回去再找一次（循环查找）
        QTextCursor c = m_wordsEdit->textCursor();
        c.movePosition(backward ? QTextCursor::End : QTextCursor::Start);
        m_wordsEdit->setTextCursor(c);
        found = m_wordsEdit->find(text, flags);
    }

    if (found) {
        // find() 已经把光标移到匹配处并选中，这里只保证滚到可见位置
        m_wordsEdit->ensureCursorVisible();
        if (m_findStatusLabel) m_findStatusLabel->clear();
    } else if (m_findStatusLabel) {
        m_findStatusLabel->setText(QString("未找到「%1」").arg(text));
    }
}

void ForbiddenWordPage::refreshWordsEdit() {
    m_updating = true;
    m_wordsEdit->blockSignals(true);
    m_wordsEdit->setPlainText(m_forbiddenWords.join(QLatin1Char('\n')));
    m_wordsEdit->blockSignals(false);
    m_updating = false;
    updateCountLabel();
}

void ForbiddenWordPage::updateCountLabel() {
    if (m_countLabel)
        m_countLabel->setText(QString("共 %1 个").arg(m_forbiddenWords.size()));
}

void ForbiddenWordPage::flushPendingWords() {
    if (m_saveTimer && m_saveTimer->isActive())
        m_saveTimer->stop();
    buildAutomaton();
    saveToDefaultFile();
}

void ForbiddenWordPage::onWordsTextChanged() {
    if (m_updating) return;
    QStringList newList;
    const QStringList lines = m_wordsEdit->toPlainText().split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();   // 顺带去掉 \r
        if (!line.isEmpty())
            newList << line;
    }
    newList.removeDuplicates();
    if (newList == m_forbiddenWords) return;

    m_forbiddenWords = newList;
    updateCountLabel();
    m_saveTimer->start();   // 稍后重建自动机 + 保存
}

void ForbiddenWordPage::onSave() {
    QStringList nonEmpty;
    for (const QString &w : std::as_const(m_forbiddenWords)) {
        if (!w.trimmed().isEmpty())
            nonEmpty << w.trimmed();
    }
    if (nonEmpty.isEmpty()) {
        QMessageBox::warning(this, "警告", "没有可保存的违禁词");
        return;
    }
    QString fileName = QFileDialog::getSaveFileName(this, "导出违禁词列表",
                                                    "forbidden_words.txt",
                                                    "文本文件 (*.txt)");
    if (fileName.isEmpty()) return;
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::critical(this, "错误", "无法保存文件");
        return;
    }
    // 导出同样写 UTF-8（WPS / 记事本 / 别的工具打开都不会乱码）
    QByteArray body = nonEmpty.join(QLatin1Char('\n')).toUtf8();
    if (!body.isEmpty())
        body.append('\n');
    file.write(body);
    file.close();
    QMessageBox::information(this, "成功", QString("已导出 %1 个违禁词").arg(nonEmpty.size()));
}

void ForbiddenWordPage::onBatchImport() {
    QString fileName = QFileDialog::getOpenFileName(this, "导入违禁词列表", "",
                                                    "文本文件 (*.txt)");
    if (fileName.isEmpty()) return;

    // 先把文本框里还没落盘的改动同步掉，避免后续 append 被定时器覆盖
    if (m_saveTimer && m_saveTimer->isActive()) {
        m_saveTimer->stop();
        buildAutomaton();
        saveToDefaultFile();
    }

    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::critical(this, "错误", "无法打开文件");
        return;
    }

    // 导入的文件可能是 UTF-8 也可能是 GBK（别处导出/旧版本文档），统一兼容
    const QString text = decodeForbiddenWordsText(file.readAll());
    file.close();

    QStringList newWords;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (!line.isEmpty())
            newWords << line;
    }

    if (newWords.isEmpty()) {
        QMessageBox::information(this, "提示", "文件中没有有效违禁词");
        return;
    }

    // ========== 第一步：清理已有列表中的重复项 ==========
    m_forbiddenWords.removeDuplicates();   // Qt 内置方法，原地去重

    // ========== 第二步：构建现有词的快速查找集合 ==========
    QSet<QString> existingSet;
    for (const QString &word : std::as_const(m_forbiddenWords)) {
        existingSet.insert(word);
    }

    // ========== 第三步：过滤新词（同时处理文件内部重复） ==========
    QStringList filteredWords;
    int duplicateCount = 0;
    for (const QString &word : newWords) {
        if (!existingSet.contains(word)) {
            filteredWords << word;
            existingSet.insert(word);   // 防止本次导入内部重复
        } else {
            duplicateCount++;
        }
    }

    if (filteredWords.isEmpty()) {
        QMessageBox::information(this, "提示", "所有词都已存在，无新词导入");
        return;
    }

    // ========== 第四步：追加过滤后的新词并更新 ==========
    m_forbiddenWords.append(filteredWords);
    refreshWordsEdit();
    buildAutomaton();
    saveToDefaultFile();

    // 反馈信息
    QString msg = QString("已导入 %1 个违禁词").arg(filteredWords.size());
    if (duplicateCount > 0) {
        msg += QString("，跳过 %1 个重复词").arg(duplicateCount);
    }
    QMessageBox::information(this, "成功", msg);
}

void ForbiddenWordPage::onTestFilter() {
    // 输入框里刚改的词还没重建自动机时先补上（否则老自动机 + 新词表索引对不上）
    if (m_saveTimer && m_saveTimer->isActive())
        flushPendingWords();
    QString input = m_testInputEdit->toPlainText();
    QString filtered = filterText(input);
    m_testResultLabel->setText(filtered);
}

// ---------- AC 自动机与过滤核心 ----------
void ForbiddenWordPage::buildAutomaton() {
    if (m_ac) delete m_ac;
    m_ac = new ForbiddenWordAhoCorasick;
    for (int i = 0; i < m_forbiddenWords.size(); ++i) {
        QString word = m_forbiddenWords[i].trimmed();
        if (!word.isEmpty())
            m_ac->insert(word, i);
    }
    m_ac->build();
}

QVector<QPair<int,int>> ForbiddenWordPage::getMatchIntervals(const QString &text) const {
    if (!m_ac) return {};
    QVector<QPair<int,int>> intervals;
    int state = 0;
    for (int pos = 0; pos < text.length(); ++pos) {
        QChar ch = text[pos];
        while (state != 0 && !m_ac->nodes[state].next.contains(ch))
            state = m_ac->nodes[state].fail;
        if (m_ac->nodes[state].next.contains(ch))
            state = m_ac->nodes[state].next[ch];
        for (int idx : std::as_const(m_ac->nodes[state].output)) {
            QString pattern = m_forbiddenWords[idx].trimmed();
            if (pattern.isEmpty()) continue;
            int len = pattern.length();
            intervals.append({pos - len + 1, pos + 1});
        }
    }
    std::sort(intervals.begin(), intervals.end());
    QVector<QPair<int,int>> merged;
    for (const auto &inv : intervals) {
        if (merged.isEmpty() || inv.first > merged.last().second)
            merged.append(inv);
        else
            merged.last().second = qMax(merged.last().second, inv.second);
    }
    return merged;
}

QString ForbiddenWordPage::filterText(const QString &input) const
{
    if (m_forbiddenWords.isEmpty()) return input;

    auto intervals = getMatchIntervals(input);
    if (intervals.isEmpty()) return input;

    // 辅助：从 start 开始查找匹配的 ']'，考虑转义，返回索引，找不到返回 -1
    auto findMatchingBracket = [&](int start) -> int {
        for (int j = start; j < input.size(); ++j) {
            if (input.at(j) == QLatin1Char('\\')) { ++j; continue; }
            if (input.at(j) == QLatin1Char(']')) return j;
        }
        return -1;
    };

    // 辅助：从 start 开始查找匹配的 ')'，start 是 '(' 后面的位置，考虑嵌套和转义
    auto findMatchingParen = [&](int start) -> int {
        int depth = 0;
        for (int j = start; j < input.size(); ++j) {
            if (input.at(j) == QLatin1Char('\\')) { ++j; continue; }
            if (input.at(j) == QLatin1Char('(')) {
                ++depth;
            } else if (input.at(j) == QLatin1Char(')')) {
                if (depth == 0) return j;
                --depth;
            }
        }
        return -1;
    };

    // 收集所有需要跳过的区间（半开区间 [first, second)）
    QVector<QPair<int, int>> skipIntervals;

    for (int i = 0; i < input.size(); ++i) {
        // 1. 图片语法 ![alt](url) —— 整个区间跳过
        if (i + 1 < input.size() && input.at(i) == QLatin1Char('!') && input.at(i + 1) == QLatin1Char('[')) {
            int closeBracket = findMatchingBracket(i + 2);
            if (closeBracket != -1 && closeBracket + 1 < input.size() && input.at(closeBracket + 1) == QLatin1Char('(')) {
                int closeParen = findMatchingParen(closeBracket + 2);
                if (closeParen != -1) {
                    skipIntervals.append(qMakePair(i, closeParen + 1));
                    i = closeParen; // 跳过整个图片
                    continue;
                }
            }
        }

        // 2. 链接语法 [text](url) —— 只跳过括号内的 URL，[] 内的文字保留
        if (input.at(i) == QLatin1Char('[') && (i == 0 || input.at(i - 1) != QLatin1Char('!'))) {
            int closeBracket = findMatchingBracket(i + 1);
            if (closeBracket != -1 && closeBracket + 1 < input.size() && input.at(closeBracket + 1) == QLatin1Char('(')) {
                int closeParen = findMatchingParen(closeBracket + 2);
                if (closeParen != -1) {
                    // 只跳过 ( 到 ) 的部分
                    skipIntervals.append(qMakePair(closeBracket + 1, closeParen + 1));
                    i = closeParen; // 跳过括号部分
                    continue;
                }
            }
        }

        // 3. <qqbot-at-user id="xx" /> —— 整个标签跳过
        if (input.mid(i, 14) == QLatin1String("<qqbot-at-user")) {
            int end = input.indexOf(QLatin1String("/>"), i);
            if (end != -1) {
                skipIntervals.append(qMakePair(i, end + 2));
                i = end + 1;
                continue;
            }
        }
    }

    // 过滤掉落在跳过区间内的敏感词匹配
    QVector<QPair<int, int>> filtered;
    filtered.reserve(intervals.size());

    for (const auto &iv : std::as_const(intervals)) {
        bool skip = false;
        for (const auto &sr : skipIntervals) {
            // 有重叠则跳过该敏感词匹配
            if (iv.first < sr.second && iv.second > sr.first) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            filtered.append(iv);
        }
    }

    if (filtered.isEmpty()) return input;

    // 执行替换（原逻辑）
    QString result;
    int lastEnd = input.length();

    for (int i = filtered.size() - 1; i >= 0; --i) {
        const int start = filtered[i].first;
        const int end = filtered[i].second;

        result.prepend(input.mid(end, lastEnd - end));
        result.prepend("....");
        lastEnd = start;
    }
    result.prepend(input.left(lastEnd));
    return result;
}