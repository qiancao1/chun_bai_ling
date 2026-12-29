#include "scheduleconfigwidget.h"
#include "global.h"  // extern QList<AccountInfo*> m_accounts;

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QFrame>
#include <QLabel>
#include <QHeaderView>
#include <QMessageBox>
#include <QClipboard>
#include <QApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QFile>
#include <QThreadPool>
#include <QDebug>
#include <utility>


// ---------- ScheduleConfigWidget ----------
ScheduleConfigWidget::ScheduleConfigWidget(QWidget *parent)
    : QWidget(parent)
{

    setupUI();
    initTable();

    loadAllTasksFromFile();
}

ScheduleConfigWidget::~ScheduleConfigWidget()
{
}

void ScheduleConfigWidget::setupUI()
{
    mainSplitter = new QSplitter(Qt::Horizontal, this);

    // ---------- 左侧：定时任务表格 ----------
    QWidget *middleWidget = new QWidget;
    middleWidget->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *middleLayout = new QVBoxLayout(middleWidget);
    middleLayout->setContentsMargins(0, 0, 0, 0);

    taskTable = new QTableWidget;
    taskTable->setAlternatingRowColors(true);
    taskTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    taskTable->setSelectionMode(QAbstractItemView::SingleSelection);
    taskTable->setStyleSheet(
        "QTableWidget::item:selected { background-color: #cce8cf; color: #1e3c2c; }"
        );
    middleLayout->addWidget(taskTable);

    // ---------- 右侧：详细信息面板 ----------
    detailPanel = new QWidget;
    detailPanel->setContentsMargins(0, 0, 0, 0);
    QVBoxLayout *detailLayout = new QVBoxLayout(detailPanel);
    detailLayout->setContentsMargins(0, 0, 0, 0);

    // 右侧面板不再套 QGroupBox（标题「定时详细信息」已按用户要求去掉）：
    // QGroupBox 自带 margin-top:14 + padding-top:18 + 标题行，凭空吃掉三十多像素，
    // 面板顶部就是一大片空白。换成 QFrame —— 全局样式表里 `QFrame` 本来就是
    // 白底 + 圆角 5，视觉上和原来的分组框一致，只是没有标题、没有那块留白。
    QFrame *detailGroup = new QFrame;
    QVBoxLayout *groupLayout = new QVBoxLayout(detailGroup);
    groupLayout->setContentsMargins(12, 10, 12, 10);
    groupLayout->setSpacing(6);

    // ---------- 1. 创建所有控件 ----------
    scheduleTimeEdit = new QLineEdit;
    scheduleTimeEdit->setPlaceholderText("规则 年,月,日,时,分|分割 如:8,10|-3,10 -3代表 每隔3小时发一次 -4 -5同理");

    executeCountSpin = new QSpinBox;
    executeCountSpin->setRange(-1, 2147483000);
    executeCountSpin->setSpecialValueText("无限次");
    executeCountSpin->setValue(-1);

    executeTypeCombo = new QComboBox;
    executeTypeCombo->addItems({"每个群执行一次", "只执行一次"});

    triggerTypeCombo = new QComboBox;
    triggerTypeCombo->addItems({"开发者", "管理员", "所有人"});

    executedCountLabel = new QLabel("0");

    replyContentEdit = new QTextEdit;
    replyContentEdit->setPlaceholderText(R"(#python 不带这行就是普通信息 注意这里只有appid有值
api.outlog(f"收到来自 {msg.appid} 的消息")
__result__ = f"收到来自 {msg.appid} 的消息"

#msg.msg #你添加到数据库的 内容 使用|||分割 注意 触发类型必须是"每个群执行一次" 这个保留才他值
#msg.groupid #注意 触发类型必须是"每个群执行一次" 这个保留才他值
#![#100px #100px](路径) #100px是设置高宽可不传 路径可以是链接
#[audio,path=路径] [video,path=路径] [file,path=路径]
#蓝字：蓝字请使用 []() 如 [测试](你点击了蓝字)
#同时也是支持 [链接](https://example.com)
#按钮挂载：#b:#按钮json#b:# "#b:#"包起来即可
)");
    replyContentEdit->setMinimumHeight(200);

    addSubscribeEdit = new QLineEdit;
    addSubscribeEdit->setPlaceholderText("订阅测试");
    cancelSubscribeEdit = new QLineEdit;
    cancelSubscribeEdit->setPlaceholderText("取消订阅测试");

    addSubscribeReplyEdit = new QTextEdit;
    addSubscribeReplyEdit->setPlaceholderText(R"(只支持python代码下面例子
__result__="添加订阅成功 在特定时间将会推送 订阅内容 记得打开主动功能"
__ok__="1"#返回1代表成功
__data__="要添加到数据库内容" #使用|||分割添加多个
)");
    cancelSubscribeReplyEdit = new QTextEdit;
    cancelSubscribeReplyEdit->setPlaceholderText(R"(只支持python代码下面例子
__result__="取消订阅成功"
__ok__="1" #返回1代表成功
__data__="要从数据库删除的内容" #使用|||分割删除多个
#__ok__ 为1时 __data__="" 返回空将清空所有数据
)");

    updateTaskBtn = new QPushButton("更新当前任务");

    // ---------- 2. 组装布局到右侧面板 ----------

    // 第一行：定时时间
    QHBoxLayout *rowTimeLayout = new QHBoxLayout;
    rowTimeLayout->addWidget(new QLabel("定时时间:"));
    rowTimeLayout->addWidget(scheduleTimeEdit);
    groupLayout->addLayout(rowTimeLayout);

    // 【核心修改 1】：将红框三行整合进一个 QGridLayout
    QGridLayout *gridLayout = new QGridLayout;
    gridLayout->setContentsMargins(0, 0, 0, 0);
    gridLayout->setVerticalSpacing(6); // 行间距
    gridLayout->setHorizontalSpacing(10); // 列间距

    // 第 1 行：执行次数
    gridLayout->addWidget(new QLabel("执行次数:"), 0, 0, 1, 1, Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(executeCountSpin, 0, 1);
    QLabel *la = new QLabel("已执行次数:");
    la->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(la, 0, 2);
    gridLayout->addWidget(executedCountLabel, 0, 3, 1, 1, Qt::AlignLeft | Qt::AlignVCenter);

    // 第 2 行：执行类型 + 触发类型
    gridLayout->addWidget(new QLabel("执行类型:"), 1, 0, 1, 1, Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(executeTypeCombo, 1, 1);
    QLabel *la2 = new QLabel("触发类型:");
    la2->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(la2, 1, 2);
    gridLayout->addWidget(triggerTypeCombo, 1, 3);

    // 第 3 行：添加/取消订阅指令
    gridLayout->addWidget(new QLabel("添加订阅指令:"), 2, 0, 1, 1, Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(addSubscribeEdit, 2, 1);
    gridLayout->addWidget(new QLabel("取消订阅指令:"), 2, 2, 1, 1, Qt::AlignRight | Qt::AlignVCenter);
    gridLayout->addWidget(cancelSubscribeEdit, 2, 3);

    // 重要：设置列伸缩，让第1列和第3列的输入框自动平分填满宽度
    gridLayout->setColumnStretch(0, 0);
    gridLayout->setColumnStretch(1, 1);
    gridLayout->setColumnStretch(2, 0);
    gridLayout->setColumnStretch(3, 1);

    // 把这个网格布局加进主垂直布局中
    groupLayout->addLayout(gridLayout);


    // 第五行：订阅指令回复框 (两个并排)
    QWidget *subscribeWidget2 = new QWidget;
    QHBoxLayout *subscribeLayout2 = new QHBoxLayout(subscribeWidget2);
    subscribeLayout2->setContentsMargins(0, 0, 0, 0);
    subscribeLayout2->addWidget(addSubscribeReplyEdit);
    subscribeLayout2->addWidget(cancelSubscribeReplyEdit);
    groupLayout->addWidget(subscribeWidget2);

    // 第六行：定时回复内容
    QVBoxLayout *replyWrapLayout = new QVBoxLayout;
    replyWrapLayout->addWidget(replyContentEdit);
    groupLayout->addLayout(replyWrapLayout);

    // 「更新当前任务」只放在底部按钮行（下面 bottomLayout）。
    // 原来这里也 addWidget 过一次，同一个控件被塞进两个布局：会被 reparent 到底部，
    // 但这个槽位仍然占着高度，面板底部就多出一块空白。
    detailLayout->addWidget(detailGroup);

    // ---------- 3. 添加到分割器和底部按钮 ----------
    mainSplitter->addWidget(middleWidget);
    mainSplitter->addWidget(detailPanel);
    mainSplitter->setStretchFactor(0, 1);
    mainSplitter->setStretchFactor(1, 2);

    QHBoxLayout *bottomLayout = new QHBoxLayout;
    addBtn = new QPushButton("添加");
    deleteBtn = new QPushButton("删除");
    copyRowBtn = new QPushButton("复制");
    copyAllBtn = new QPushButton("复制全部");
    pasteBtn = new QPushButton("粘贴");
    saveBtn = new QPushButton("保存配置");

    bottomLayout->addWidget(addBtn);
    bottomLayout->addWidget(deleteBtn);
    bottomLayout->addWidget(copyRowBtn);
    bottomLayout->addWidget(copyAllBtn);
    bottomLayout->addWidget(pasteBtn);
    bottomLayout->addStretch();
    bottomLayout->addWidget(updateTaskBtn);
    bottomLayout->addWidget(saveBtn);

    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(mainSplitter);
    mainLayout->addLayout(bottomLayout);
    setLayout(mainLayout);

    // ---------- 4. 信号槽连接 ----------
    // 如果需要恢复监听选中行，解开下面这行注释：
     connect(taskTable, &QTableWidget::currentCellChanged, this, [this](int row, int, int, int) {
         onTableRowSelected(row);
     });
    connect(taskTable, &QTableWidget::itemChanged, this, &ScheduleConfigWidget::onTableItemChanged);


    connect(addBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onAddRow);
    connect(deleteBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onDeleteRow);
    connect(copyRowBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onCopyRow);
    connect(copyAllBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onCopyAllRows);
    connect(pasteBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onPasteFromClipboard);
    connect(updateTaskBtn, &QPushButton::clicked, this, &ScheduleConfigWidget::onUpdateTask);
}
void ScheduleConfigWidget::onTableItemChanged(QTableWidgetItem *item)
{
    if (!item || g_appid == 0 || !tasksMap.contains(g_appid))
        return;

    int row = item->row();
    int col = item->column();
    if (row < 0 || row >= taskTable->rowCount() || col != COL_ENABLED_REMARK)
        return;

    QList<ScheduleTask> &tasks = tasksMap [g_appid];
    if (row >= tasks.size())
        return;

    ScheduleTask &task = tasks[row];
    task.enabled = (item->checkState() == Qt::Checked);
    task.remark = item->text();

    // 立即写入数据库
    if (dsdb) {
        QString key = QString("task_%1_%2").arg(g_appid).arg(task.mark);
        QByteArray jsonData = QJsonDocument(task.toJson()).toJson(QJsonDocument::Indented);
        if (!dsdb->put(key, jsonData)) {
            //qWarning() << "Failed to update task" << key << "to LMDB";
        }
    }
}
void ScheduleConfigWidget::initTable()
{
    // 只有一列：启用+备注
    QStringList headers = {"启用 / 备注"};
    taskTable->setColumnCount(1);
    taskTable->setHorizontalHeaderLabels(headers);
    taskTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    taskTable->verticalHeader()->setVisible(true);
}



void ScheduleConfigWidget::列表行被单击()
{


    if (g_appid!=0) {

        loadTasksForRobot(g_appid);
    } else {

        taskTable->setRowCount(0);
        clearDetailPanel();
    }
}

void ScheduleConfigWidget::clearDetailPanel()
{
    scheduleTimeEdit->clear();
    executeCountSpin->setValue(-1);
    executeTypeCombo->setCurrentIndex(0);
    replyContentEdit->clear();
    addSubscribeEdit->clear();
    cancelSubscribeEdit->clear();
}


void ScheduleConfigWidget::loadTasksForRobot(int appid)
{

    bool wasBlocked = taskTable->blockSignals(true);
    const QList<ScheduleTask> &tasks = tasksMap[appid];

    taskTable->setRowCount(tasks.size());
    for (int i = 0; i < tasks.size(); ++i) {
        setTaskToRow(i, tasks[i]);
    }
    taskTable->blockSignals(wasBlocked);

    // 选中第一行
    if (taskTable->rowCount() > 0) {
        taskTable->selectRow(0);
        onTableRowSelected(0);
    } else {
        clearDetailPanel();
    }
}

void ScheduleConfigWidget::setTaskToRow(int row, const ScheduleTask &task)
{
    while (row >= taskTable->rowCount())
        taskTable->insertRow(taskTable->rowCount());

    QTableWidgetItem *item = taskTable->item(row, COL_ENABLED_REMARK);
    if (!item) {
        item = new QTableWidgetItem;
        taskTable->setItem(row, COL_ENABLED_REMARK, item);
    }
    item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
    item->setCheckState(task.enabled ? Qt::Checked : Qt::Unchecked);
    item->setText(task.remark);
}

const ScheduleTask& ScheduleConfigWidget::getTaskFromRow(int row) const
{

    if (g_appid != 0 && tasksMap.contains(g_appid)) {
        const auto &tasks = tasksMap[g_appid];
        if (row < tasks.size()) {
            return tasks[row];
        }
    }
    static const ScheduleTask EMPTY; // 返回一个静态空对象
    return EMPTY;
}

void ScheduleConfigWidget::addRowFromTask(const ScheduleTask &task)
{
    int row = taskTable->rowCount();
    taskTable->insertRow(row);
    setTaskToRow(row, task);
    if (g_appid != 0) {
        if (!tasksMap.contains(g_appid))
            tasksMap[g_appid] = QList<ScheduleTask>();
        tasksMap[g_appid].append(task);
    }
    taskTable->selectRow(row);
}

void ScheduleConfigWidget::onTableRowSelected(int row)
{
    if (row < 0 || g_appid == 0) {
        clearDetailPanel();
        return;
    }

    updateDetailPanelFromTask(getTaskFromRow(row));
}

void ScheduleConfigWidget::updateDetailPanelFromTask(const ScheduleTask &task)
{

    scheduleTimeEdit->setText(task.TimetoString());
    executeCountSpin->setValue(task.executeCount);
    int idx = executeTypeCombo->findText(task.executeType==0 ? "每个群执行一次":"只执行一次");
    if (idx < 0) idx = 0;
    executeTypeCombo->setCurrentIndex(idx);
    replyContentEdit->setPlainText(task.replyContent);
    addSubscribeEdit->setText(task.addSubscribeCmd);
    cancelSubscribeEdit->setText(task.cancelSubscribeCmd);
    addSubscribeReplyEdit->setText(task.addSubscribe_text);
    cancelSubscribeReplyEdit->setText(task.cancelSubscribe_text);
    triggerTypeCombo->setCurrentIndex(task.role);
    executedCountLabel->setText(QString::number(task.jis));
    if (task.executeCount != -1 && task.jis + 10 >= task.executeCount) {
        executedCountLabel->setStyleSheet("color: red;");
    } else {
        executedCountLabel->setStyleSheet("");
    }
}

void ScheduleConfigWidget::applyDetailPanelToTask(ScheduleTask &task)
{
    QString time = scheduleTimeEdit->text();
    task.scheduleTime.clear();
    task.StringToTime(time);
    task.executeCount = executeCountSpin->value();
    task.executeType = executeTypeCombo->currentIndex();
    task.replyContent = replyContentEdit->toPlainText();
    task.addSubscribeCmd = addSubscribeEdit->text();
    task.cancelSubscribeCmd = cancelSubscribeEdit->text();
    task.addSubscribe_text = addSubscribeReplyEdit->toPlainText();
    task.cancelSubscribe_text = cancelSubscribeReplyEdit->toPlainText();
    task.role = triggerTypeCombo->currentIndex();
}

void ScheduleConfigWidget::onUpdateTask()
{
    int row = taskTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "提示", "请先选中要更新的任务行");
        return;
    }
    if (g_appid == 0 || !tasksMap.contains(g_appid)) return;
    QList<ScheduleTask> &tasks = tasksMap[g_appid];
    if (row >= tasks.size()) return;

    // 更新完整任务
    applyDetailPanelToTask(tasks[row]);
    // 同步表格中的启用和备注（可能被修改过，但此处以面板为准？我们保持面板更新不改变启用备注，但用户可能在表格中直接修改）
    // 为了安全，我们将表格中的启用和备注也同步，但面板中没有这两个字段，所以保留表格现有值。
    // 因此我们只更新除启用备注外的其他字段。
    // 但更好的做法是：先保存表格的启用备注，然后重新设置行。
    bool wasBlocked = taskTable->blockSignals(true);
    setTaskToRow(row, tasks[row]); // 刷新显示

    QString key = QString("task_%1_%2").arg(g_appid).arg(tasks[row].mark);
    QByteArray jsonData = QJsonDocument(tasks[row].toJson()).toJson(QJsonDocument::Indented);
    dsdb->put(key, jsonData);

    taskTable->blockSignals(wasBlocked);
    taskTable->selectRow(row);
    //QMessageBox::information(this, "提示", "任务已更新");
}

void ScheduleConfigWidget::onAddRow()
{
    if(g_appid==0) return ;
    ScheduleTask newTask;
    newTask.enabled = true;
    newTask.remark = "新定时任务";
    int mark = 0;
    QSet<int> usedMarks;
    if (tasksMap.contains(g_appid)) {
        for (const ScheduleTask &t : tasksMap[g_appid]) {
            usedMarks.insert(t.mark);
        }
    }
    // 最多尝试 100 次
    for (int i = 0; i < 100; ++i) {
        quint64 now = QDateTime::currentMSecsSinceEpoch();
        int candidate = static_cast<int>(now & 0x7FFFFFFF) + (rand() % 10000);
        if (!usedMarks.contains(candidate)) {
            mark = candidate;
            break;
        }
        // 如果冲突，等待 1ms 再试（避免连续碰撞）
        QThread::msleep(1);
    }
    if (mark == 0) {
        // 极端情况：仍然冲突，用时间戳+循环递增
        quint64 base = QDateTime::currentMSecsSinceEpoch();
        for (int offset = 0; offset < 1000; ++offset) {
            int candidate = static_cast<int>((base + offset) & 0x7FFFFFFF);
            if (!usedMarks.contains(candidate)) {
                mark = candidate;
                break;
            }
        }
    }
    newTask.mark=mark;
    if(newTask.mark<=0)
    {
        QMessageBox::warning(this,"添加失败","没有找到选中的机器人 请刷新列表重新选择机器人");
        return;
    }
    newTask.scheduleTime.clear();
    newTask.executeCount = -1;
    newTask.executeType = 1;
    newTask.addSubscribeCmd = "";
    newTask.cancelSubscribeCmd = "";
    newTask.replyContent = R"(#python 不带这行就是普通信息 注意这里只有appid有值
#api.outlog(f"收到来自 {msg.appid} 的消息")
__result__ = f"收到来自 {msg.appid} 的消息"

#msg.msg #你添加到数据库的 内容 使用|||分割 注意 触发类型必须是"每个群执行一次" 这个保留才他值
#msg.groupid #注意 触发类型必须是"每个群执行一次" 这个保留才他值
#![#100px #100px](路径) #100px是设置高宽可不传 路径可以是链接
#[audio,path=路径] [video,path=路径] [file,path=路径]
#蓝字：蓝字请使用 []() 如 [测试](你点击了蓝字)
#同时也是支持 [链接](https://example.com)
#按钮挂载：#b:#按钮json#b:# "#b:#"包起来即可)";


    newTask.addSubscribe_text=R"(#只支持python代码下面例子
__result__="添加订阅成功 在特定时间将会推送 订阅内容 记得打开主动功能"
__ok__="1"  #返回1代表成功
#__data__="要添加到数据库内容" #使用|||分割添加多个
)";
    newTask.cancelSubscribe_text= R"(#只支持python代码下面例子
__result__="取消订阅成功"
__ok__="1"  #返回1代表成功
#__data__="要从数据库删除的内容"  #使用|||分割删除多个
#__ok__ 为1时 __data__="" 返回空将清空所有数据
)";


    if (!tasksMap.contains(g_appid))
        tasksMap[g_appid] = QList<ScheduleTask>();

    tasksMap[g_appid].append(newTask);

    QString key = QString("task_%1_%2").arg(g_appid).arg(newTask.mark);
    QByteArray jsonData = QJsonDocument(newTask.toJson()).toJson(QJsonDocument::Indented);
    dsdb->put(key, jsonData);
    loadTasksForRobot(g_appid);
}

void ScheduleConfigWidget::onDeleteRow()
{
    int row = taskTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "提示", "请先选中要删除的行");
        return;
    }
    if (g_appid == 0 || !tasksMap.contains(g_appid)) return;

    if(tasksMap[g_appid].size()!=taskTable->rowCount())//在下面必定弹窗前增加
    {
        loadTasksForRobot(g_appid);
        QMessageBox::warning(this,"失败","检查到 ui变量 和 内存变量数据不一致 请重新刷新列表"
                                           "\n为什么会这样子 因为内部定时自动删除类变量 在定时任务完成时 被删除了"
                                           "\n目前来说强制删除会删错误数据或者报错\n现在为你重新加载列表 如果你还找得到就可以删");
        return;
    }
    if(QMessageBox::warning(this,"确认删除","确认删除吗？ 删除将清空订阅的使用群数据",QMessageBox::Yes | QMessageBox::No)!=QMessageBox::Yes) return;

    if(tasksMap[g_appid].size()!=taskTable->rowCount())//在下面必定弹窗前增加
    {
        loadTasksForRobot(g_appid);
        QMessageBox::warning(this,"失败","检查到 ui变量 和 内存变量数据不一致 请重新刷新列表"
                                           "\n为什么会这样子 因为内部定时自动删除类变量 在定时任务完成时 被删除了"
                                           "\n目前来说强制删除会删错误数据或者报错\n现在为你重新加载列表 如果你还找得到就可以删");
        return;
    }



    QList<ScheduleTask> &t = tasksMap [g_appid];
    if(!g_botdb.contains(g_appid))
    {
        // 目录命名必须与 CardWidget::initbotdb 完全一致（都用字符串 appid）。
        // 否则会对同一账号产生第二个 BotDB / 第二个 LMDB env，
        // 两个 env 互相看不到对方提交的数据 → 读不到用户记录 → 重复分配 ID。
        QString appidStr;
        for (const auto &acc : std::as_const(m_accounts)) {
            if (acc && acc->appid_int == g_appid) { appidStr = acc->appid; break; }
        }
        if (appidStr.isEmpty()) appidStr = QString::number(g_appid);

        BotDB *client = new BotDB(QString("botdb/%1_db").arg(appidStr));
        if (client->open()) {
            g_botdb[g_appid] = client;
        } else {
            qWarning() << "scheduleconfigwidget: BotDB 打开失败，跳过删除订阅" << appidStr;
            delete client;
            return;
        }
    }

    int mark = tasksMap[g_appid][row].mark;
    auto *db = g_botdb.value(g_appid, nullptr);
    if (!db) return;
    db->clearSubscriptionsByMark(QString("t_%1_%2").arg(g_appid).arg(t[row].mark));
    taskTable->removeRow(row);
    tasksMap[g_appid].removeAt(row);


    QString key = QString("task_%1_%2").arg(g_appid).arg(mark);
    dsdb->remove(key);

    if (taskTable->rowCount() > 0) {
        int newRow = qMin(row, taskTable->rowCount() - 1);
        taskTable->selectRow(newRow);
        onTableRowSelected(newRow);
    } else {
        clearDetailPanel();
    }
}

void ScheduleConfigWidget::onCopyRow()
{
    int row = taskTable->currentRow();
    if (row < 0) {
        QMessageBox::information(this, "提示", "请先选中要复制的行");
        return;
    }
    const ScheduleTask task = getTaskFromRow(row);
    // TSV格式：启用(1/0), 备注, 定时时间, 执行次数, 执行类型, 回复内容(可能含换行，用转义), 添加订阅, 取消订阅
    // 对于多行内容，我们用\n转义，或者用Base64？为简单，用特殊分隔符，但这里推荐使用JSON格式复制，但用户习惯TSV，我们用制表符分隔，但回复内容可能包含制表符和换行，所以建议用JSON或者Base64。
    // 为了简单，我们采用JSON单行格式，但之前代码用TSV，我们保持TSV，但将回复内容中的换行替换为\\n，制表符替换为\\t，防止破坏格式。
    QString escapedReply = task.replyContent;
    escapedReply.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t");

    QString line = QString("%1\t%2\t%3\t%4\t%5\t%6\t%7\t%8\t%9\t&10")
                       .arg(task.enabled ? "1" : "0",task.remark,task.TimetoString())
                       .arg(task.executeCount)
                       .arg(task.executeType)
                       .arg(escapedReply,task.addSubscribeCmd,task.cancelSubscribeCmd,task.addSubscribe_text,task.cancelSubscribe_text);

    QApplication::clipboard()->setText(line);
    QMessageBox::information(this, "提示", "已复制当前任务到剪贴板");
}

void ScheduleConfigWidget::onCopyAllRows()
{
    if (g_appid == 0 || !tasksMap.contains(g_appid)) {
        QMessageBox::information(this, "提示", "没有可复制的内容");
        return;
    }
    const auto &tasks = tasksMap[g_appid];
    QStringList lines;
    for (const ScheduleTask &task : tasks) {
        QString escapedReply = task.replyContent;
        escapedReply.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t");

        lines << QString("%1\t%2\t%3\t%4\t%5\t%6\t%7\t%8\t%9\t&10")
                     .arg(task.enabled ? "1" : "0",task.remark,task.TimetoString())
                     .arg(task.executeCount)
                     .arg(task.executeType)
                     .arg(escapedReply,task.addSubscribeCmd,task.cancelSubscribeCmd,task.addSubscribe_text,task.cancelSubscribe_text);

    }
    QApplication::clipboard()->setText(lines.join("\n"));
    QMessageBox::information(this, "提示", QString("已复制 %1 个任务").arg(lines.size()));
}

void ScheduleConfigWidget::onPasteFromClipboard()
{
    QString text = QApplication::clipboard()->text();
    if (text.isEmpty()) {
        QMessageBox::information(this, "提示", "剪贴板为空");
        return;
    }
    addRowsFromTSV(text);
}
QString python_code(const QString &py_code,const MessageEvent &msg);
int accinfo(int appid);
// 全局互斥锁，保护 schedule->tasksMap 的访问
QMutex scheduleMutex;

// ── 定时推送的发送结果判定 ──
// 判定标准和 addmsglog（core/api2.cpp）保持一致：平台回执里有 id 才算真发出去。
//   0 = 成功（有 id / 安全审核通过）
//   1 = 结果不明（空串、"{}" 占位响应）—— 不能当失败，否则会误删群
//   2 = 失败（响应里有内容但没有 id）
static int scheduleSendState(const QString &resp)
{
    if (resp.isEmpty() || resp.trimmed() == QLatin1String("{}")) return 1;

    const QJsonObject obj = QJsonDocument::fromJson(resp.toUtf8()).object();
    if (!obj["id"].toString().isEmpty()) return 0;
    if (obj["message"].toString() == QStringLiteral("消息提交安全审核成功")) return 0;
    return 2;
}

// 一次性扫库，拿「该 appid 下所有会话还能用来被动回复的 msgid」
//   isGroup=true → 群（最近 1 小时）；false → 好友/单聊（最近 1 小时）
// 拿不到就是空表 → 调用方传空 msgid 走主动推送。
// ⚠ 批量任务不要每个 target 都调一次（每次都要扫最近日志），一个 appid 一次触发扫一次即可。
static QHash<QString, QStringList> loadReplyMsgIds(int appid, bool isGroup)
{
    LogDB *ldb = g_logdb[mapTypeToTabIndex(isGroup ? 0 : 2)].get();
    if (!ldb) return QHash<QString, QStringList>();
    return ldb->getRecentMsgIdMap(QString::number(appid), isGroup);
}

void processAppidTasks(int appid) {
    QDateTime now = QDateTime::currentDateTime();
    const QTime time = now.time();
    const QDate date = now.date();

    // ---- 获取任务列表 ----
    QMutexLocker locker(&scheduleMutex);
    auto it = schedule->tasksMap.find(appid);
    if (it == schedule->tasksMap.end()) return;
    QList<ScheduleTask> &list = it.value();
    locker.unlock();

    // ---- 线程局部限速变量 ----
    // 分钟额度只对「主动发送」（不带 msgid）生效，且只有群有：群 50 条/分钟（官方 60，留 10 条保险）。
    // ⚠ 好友**没有**分钟限制 —— 「好友 30 条/分钟」是「未认证」机器人才有的限制，这里有认证，不卡。
    // 被动回复（带 msgid）不计入任何分钟额度，只受 paceMsgIdReply 的**本号** 60 条/秒限制
    // jiancha() 每分钟才跑一次本函数 → 群主动额度满了就 break，剩下的靠 t.groupOffset 下一分钟续传。
    const int GROUP_MIN_LIMIT = 50;
    int groupCount = 0;
    int groupLastMinute = now.toTime_t() / 60;

    const int PRIVATE_QPS = 8;
    const qint64 MIN_INTERVAL_MS = 1000 / PRIVATE_QPS;
    qint64 lastPrivateSendTime = 0;

    // ---- 被动回复 msgid：每个 appid 一次触发只扫一次库（懒加载）----
    //   群 / 好友都是 1 小时窗口（留 60 秒余量），每会话取最新一条；取不到就传空 msgid 走主动发送
    QHash<QString, QStringList> replyIdsG, replyIdsF;
    bool loadedG = false, loadedF = false;
    auto msgIdFor = [&](int type, const QString &openid) -> QString {
        if (openid.isEmpty()) return QString();
        if (type == 0) {
            if (!loadedG) { replyIdsG = loadReplyMsgIds(appid, true);  loadedG = true; }
            return replyIdsG.value(openid).value(0);
        }
        if (type == 2) {
            if (!loadedF) { replyIdsF = loadReplyMsgIds(appid, false); loadedF = true; }
            return replyIdsF.value(openid).value(0);
        }
        return QString();   // 频道(1/3)不掺和，继续走主动推送
    };

    // ---- 遍历任务 ----
    for (auto &t : list) {
        if (!t.enabled) continue;

        // ---- 判断是否有剩余数据（续传） ----
        bool hasRemaining = (t.privateOffset > 0 || t.groupOffset > 0);

        // ---- 如果没有剩余，才检查时间规则并触发 ----
        bool shouldTrigger = false;
        if (!hasRemaining) {
            // 检查是否有时间规则匹配当前时间
            for (const TimeRule &rule : std::as_const(t.scheduleTime)) {
                if (rule.matches(date, time)) {
                    shouldTrigger = true;
                    break;
                }
            }
            if (!shouldTrigger) continue;   // 时间不匹配且无剩余，跳过

            // 检查执行次数限制
            if (t.jis >= t.executeCount && t.executeCount != -1) {
                continue;   // 已达触发上限
            }
            t.jis++;   // 触发计数+1
        }

        // ---- 此时：有剩余 或 刚触发，进入发送逻辑 ----

        // ---- AI 特殊处理（原样保留） ----
        if (t.zdsc && t.replyContent.startsWith("code_ai|||")) {
            int index = accinfo(appid);
            if (index != -1) {
                QMetaObject::invokeMethod(ai_ui, [index, replyContent = t.replyContent]() {
                    MessageEvent ev;
                    QStringList list = replyContent.split("|||");
                    if (list.size() < 5) return;
                    AccountInfo *info = m_accounts[index].get();
                    ev.appid = info->appid_int;
                    ev.user = list[1];
                    ev.groupId = list[2];
                    ev.msg = list[3];
                    ev.type = list[4].toInt();
                    ai_ui->onNewMessage(info, ev, false, true);
                }, Qt::QueuedConnection);
            }
            continue;
        }

        // ---- 获取订阅列表 ----
        auto *db = g_botdb[appid];
        QStringList fullList = db->listSubscriptions(QString("t_%1_%2").arg(appid).arg(t.mark));
        if (fullList.isEmpty()) {
            t.privateOffset = 0;
            t.groupOffset = 0;
            continue;
        }

        // ---- 拆分为私聊和群聊 ----
        QStringList privateList, groupList;
        for (const QString &item : std::as_const(fullList)) {
            auto li = item.split('|');
            if (li.size() < 2) continue;
            int type = li[0].toInt();
            if (type == 2)
                privateList.append(item);
            else
                groupList.append(item);
        }

        // 执行类型（UI「执行类型」下拉）：
        //   0 = 每个群执行一次：每个订阅会话各跑一次 python，ev.msg 带该群/好友的订阅数据；
        //   1 = 只执行一次：本次触发只跑一次 python（ev 只有 appid），结果发给所有订阅会话。
        // 之前这里判断是反的：1（只执行一次）反而在每个订阅里各跑一次 → 重复执行；
        // 0 还会先全局跑一次，再拿结果当 python 代码二次执行。
        QString onceData;
        if (t.executeType == 1) {
            onceData = t.replyContent;
            if (onceData.startsWith("#python")) {
                MessageEvent onceEv{};
                onceEv.appid = appid;
                onceData = python_code(onceData, onceEv);
            }
        }
        auto buildTaskData = [&](int type, const QString &openid) -> QString {
            if (t.executeType == 1) return onceData;
            QString data = t.replyContent;
            if (!data.startsWith("#python")) return data;
            MessageEvent ev{};
            ev.appid = appid;
            ev.type = type;
            ev.groupId = openid;
            ev.msg = db->getSubscriptions(QString("t_%1_%2").arg(appid).arg(t.mark), type, openid);
            return python_code(data, ev);
        };

        // ---- 发送私聊（好友无分钟限制，只做秒级限速；被动回复不计） ----
        int start = t.privateOffset;
        if (start >= privateList.size()) {
            t.privateOffset = 0;
            start = 0;
        }
        for (int i = start; i < privateList.size(); ++i) {
            const QString &item = privateList[i];
            auto li = item.split('|');
            if (li.size() < 2) continue;
            int type = li[0].toInt();
            QString openid = li[1];

            // ---- 构建消息 ----
            QString text = "[订阅推送:" + t.remark + "]";
            QString data = buildTaskData(type, openid);
            QQBotClient *client = m_botClients[appid];

            bool is_wakeup = true;

            // 混合发送：优先用「对方最近发来的消息 msgid」走被动回复（好友窗口 1 小时）；
            // 取不到就传空走主动发送。好友没有分钟限制，所以只有秒级限速。
            QString msgid;
            if (!data.isEmpty()) msgid = msgIdFor(type, openid);

            // ---- 秒级限速（被动回复 60 条/秒；主动发送维持原来的 8 条/秒）----
            if (!msgid.isEmpty()) {
                paceMsgIdReply(60, QString::number(appid));
            } else {
                qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
                if (lastPrivateSendTime > 0) {
                    qint64 elapsed = nowMs - lastPrivateSendTime;
                    if (elapsed < MIN_INTERVAL_MS) {
                        QThread::msleep(MIN_INTERVAL_MS - elapsed);
                    }
                }
                lastPrivateSendTime = QDateTime::currentMSecsSinceEpoch();
            }

            if (!data.isEmpty()) {
                client->send_messagesAsync(type, openid, text, data, msgid);
            }

            t.privateOffset = i + 1;
        }
        if (t.privateOffset >= privateList.size()) {
            t.privateOffset = 0;
        }

        // ---- 发送群聊（主动 50 条/分钟；被动回复不计） ----
        start = t.groupOffset;
        if (start >= groupList.size()) {
            t.groupOffset = 0;
            start = 0;
        }
        for (int i = start; i < groupList.size(); ++i) {
            // 检查分钟重置
            int curMinute = QDateTime::currentSecsSinceEpoch() / 60;
            if (curMinute != groupLastMinute) {
                groupCount = 0;
                groupLastMinute = curMinute;
            }

            const QString &item = groupList[i];
            auto li = item.split('|');
            if (li.size() < 2) continue;
            int type = li[0].toInt();
            QString openid = li[1];

            // ---- 构建消息 ----
            QString text = "[订阅推送:" + t.remark + "]";
            QString data = buildTaskData(type, openid);
            QQBotClient *client = m_botClients[appid];


            // 混合发送：优先用「该群最近 1 小时内收到的消息 msgid」走被动回复；取不到就传空走主动发送
            QString msgid;
            if (!data.isEmpty()) msgid = msgIdFor(type, openid);

            // 只有主动发送才吃群 50 条/分钟：满额就 break（被动回复不受此限，能拿到的照样发）
            if (!data.isEmpty() && msgid.isEmpty() && groupCount >= GROUP_MIN_LIMIT) {
                break;   // 群主动发送额度已满，保留偏移下一分钟接着发
            }

            // 被动回复不算主动发送的分钟额度，只按本号 60 条/秒走
            if (!msgid.isEmpty()) paceMsgIdReply(60, QString::number(appid));

            if (!data.isEmpty()) {
                // 发完看回执：真失败（既不是限频，也不是空/占位响应）说明这个群已经发不了了
                // （被踢 / 群解散 / 机器人被禁言），把该群从这个订阅里删掉，
                // 否则每次定时都白发一遍、还白吃群 50 条/分钟的额度。
                // 判定见上面的 scheduleSendState()：有 id 才算真发出去。
                const int delAppid = appid;
                const int delMark = t.mark;
                const uint8_t delType = static_cast<uint8_t>(type);
                const QString delGid = openid;
                client->send_messagesAsync(type, openid, text, data, msgid, 0, false, 0, false,
                    [delAppid, delMark, delType, delGid](const QString &resp, auto){
                        if (scheduleSendState(resp) != 2) return;              // 成功 / 结果不明 → 不动
                        if (resp.contains(QStringLiteral("频率"))) return;     // 限频不是群的问题
                        if (BotDB *b = g_botdb.value(delAppid))                // 账号已删就自然跳过
                            b->removeSubscription(QString("t_%1_%2").arg(delAppid).arg(delMark),
                                                  delType, delGid, QStringList());
                    });
                if (msgid.isEmpty()) groupCount++;   // 只有主动发送才吃 50 条/分钟
            }

            t.groupOffset = i + 1;
        }
        if (t.groupOffset >= groupList.size()) {
            t.groupOffset = 0;
        }

    }
}

void cleanupAppidTasks(int appid) {
    QDateTime now = QDateTime::currentDateTime();

    QMutexLocker locker(&scheduleMutex);
    auto it = schedule->tasksMap.find(appid);
    if (it == schedule->tasksMap.end()) return;
    QList<ScheduleTask> &list = it.value();

    for (auto it2 = list.begin(); it2 != list.end(); ) {
        auto &s = *it2;
        bool ok = true;
        if (s.zdsc) {
            for (auto &time : s.scheduleTime) {
                if (!time.isExpired(now)) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                dsdb->remove(QString("task_%1_%2").arg(appid).arg(it2->mark));
                it2 = list.erase(it2);
                continue;
            }
        }

        if (s.executeCount == -1) {
            ++it2;
            continue;
        }
        if (s.executeCount > s.jis) {
            ++it2;
            continue;
        }
        if (s.zdsc) {
            dsdb->remove(QString("task_%1_%2").arg(appid).arg(it2->mark));
            it2 = list.erase(it2);
        } else {
            s.enabled = false;
            ++it2;
        }
    }
    // 如果列表为空，可考虑删除整个键（可选）
    if (list.isEmpty()) {
        it = schedule->tasksMap.erase(it);
    }
}
class AppidTaskRunnable : public QRunnable {
public:
    AppidTaskRunnable(int appid, bool cleanupFirst = false)
        : m_appid(appid), m_cleanupFirst(cleanupFirst) {}

    void run() override {
        if (m_cleanupFirst) {
            cleanupAppidTasks(m_appid);
        }
        processAppidTasks(m_appid);
    }

private:
    int m_appid;
    bool m_cleanupFirst;
};


void ScheduleConfigWidget::jiancha() {
    QDateTime now = QDateTime::currentDateTime();
    const QTime time = now.time();
    int dqsj = time.minute();

    if (定时检查变量 == dqsj) return;
    定时检查变量 = dqsj;

    // 收集所有 appid
    QList<int> appids;
    {
        QMutexLocker locker(&scheduleMutex);
        appids = schedule->tasksMap.keys();
    }

    // 为每个 appid 提交一个任务（清理 + 执行）
    for (int appid : std::as_const(appids)) {
        AppidTaskRunnable *task = new AppidTaskRunnable(appid, true);
        QThreadPool::globalInstance()->start(task);
    }
}

QString ScheduleConfigWidget::add_byAi(const QString &remark, int appid, const QString &时间, int 执行次数, const QString &python_code)
{
    // 1. 解析定时时间
    ScheduleTask newTask;
    newTask.StringToTime(时间);
    if (newTask.scheduleTime.isEmpty())
        return "定时时间解析失败，请确认格式正确（年,月,日,时,分|||...）";
    if (python_code.isEmpty())
        return "定时参数 定时内容 不能为空";
    if (remark.isEmpty())
        return "备注不能为空";
    int mark = 0;
    QSet<int> usedMarks;
    if (tasksMap.contains(appid)) {
        for (const ScheduleTask &t : tasksMap[appid]) {
            usedMarks.insert(t.mark);
        }
    }
    for (int i = 0; i < 100; ++i) {
        quint64 now = QDateTime::currentMSecsSinceEpoch();
        int candidate = static_cast<int>(now & 0x7FFFFFFF) + (rand() % 10000);
        if (!usedMarks.contains(candidate)) {
            mark = candidate;
            break;
        }
        QThread::msleep(1);
    }
    if (mark == 0) {
        quint64 base = QDateTime::currentMSecsSinceEpoch();
        for (int offset = 0; offset < 1000; ++offset) {
            int candidate = static_cast<int>((base + offset) & 0x7FFFFFFF);
            if (!usedMarks.contains(candidate)) {
                mark = candidate;
                break;
            }
        }
    }
    if (mark == 0) {
        return "生成唯一 mark 失败，请稍后重试";
    }
    newTask.enabled = true;
    newTask.remark = remark;
    newTask.mark = mark;
    newTask.executeCount = (执行次数 <= 0) ? 1 : 执行次数;
    newTask.executeType = 0;
    newTask.zdsc = true;
    newTask.replyContent = python_code;

    // 归属插件：进插件代码前打的标记（见 global.h 的 AiPluginScope）。
    // 以前这里不填，run_timer 只能靠「代码/备注里出没出现插件名」猜，标准写法一律猜不中。
    newTask.owner = aiRunningPlugin();

    // 4. 添加到内存 tasksMap
    if (!tasksMap.contains(appid))
        tasksMap[appid] = QList<ScheduleTask>();
    tasksMap[appid].append(newTask);

    // 5. 立即写入数据库（单条存储）
    if (dsdb) {
        QString key = QString("task_%1_%2").arg(appid).arg(mark);
        QByteArray jsonData = QJsonDocument(newTask.toJson()).toJson(QJsonDocument::Indented);
        if (!dsdb->put(key, jsonData)) {
            //qWarning() << "Failed to save task" << key << "to LMDB";
            // 可以回滚内存添加，但为了简单，只记录日志
        }
    }

    if (appid == g_appid) {
        QMetaObject::invokeMethod(this, [this, newTask]() {
            int row = taskTable->rowCount();
            taskTable->insertRow(row);
            setTaskToRow(row, newTask);
            taskTable->selectRow(row);
            onTableRowSelected(row);
        }, Qt::QueuedConnection);
    }

    return "添加成功";
}
QString ScheduleConfigWidget::get_aids_list(int appid,const QString &openid)
{
    if(!tasksMap.contains(appid)) return "暂时没有对该用户定时信息";
    const auto &tasks = tasksMap[appid];
    QString tab= QString("[code_ai]%1").arg((openid));
    QString res;
    for (const auto &t : tasks)
    {
        if(t.replyContent.startsWith(tab))
        {
            res+=QString("mark:%1 备注：%2\n").arg(t.mark).arg(t.remark);
        }
    }
    return res;
}

void ScheduleConfigWidget::refreshTaskTable()
{
    loadTasksForRobot(g_appid);
}

QString ScheduleConfigWidget::remov_ds_byai(int appid, int mark)
{
    if (!tasksMap.contains(appid)) {
        return "删除失败：该机器人没有定时任务";
    }

    QList<ScheduleTask> &tasks = tasksMap[appid];
    int removeIndex = -1;
    for (int i = 0; i < tasks.size(); ++i) {
        if (tasks[i].mark == mark) {
            removeIndex = i;
            break;
        }
    }

    if (removeIndex == -1) {
        return "删除失败：未找到 mark=" + QString::number(mark) + " 的任务";
    }

    // 保存一份副本（用于可能的回滚，但此处直接删除）
    ScheduleTask removedTask = tasks[removeIndex];
    tasks.removeAt(removeIndex);

    // 从数据库删除
    if (dsdb) {
        QString key = QString("task_%1_%2").arg(appid).arg(mark);
        if (!dsdb->remove(key)) {
            // 删除失败，回滚内存并返回错误
            tasks.insert(removeIndex, removedTask);
            qWarning() << "Failed to remove task key" << key << "from LMDB";
            return "删除失败：数据库删除操作出错";
        }
    }

    // 如果当前界面显示的是该机器人，则更新表格（必须在主线程）
    if (appid == g_appid) {
        QMetaObject::invokeMethod(this, [this, removeIndex]() {
            if (removeIndex < taskTable->rowCount()) {
                taskTable->removeRow(removeIndex);
                // 调整选中行
                if (taskTable->rowCount() > 0) {
                    int newRow = qMin(removeIndex, taskTable->rowCount() - 1);
                    taskTable->selectRow(newRow);
                    onTableRowSelected(newRow);
                } else {
                    clearDetailPanel();
                }
            }
        }, Qt::QueuedConnection);
    }

    return "删除定时成功";
}

// ──────────────────────────────────────────────────────────────────────────
// AI 工作台 manage_timer 工具：按 appid 管理定时/订阅任务
// 语义键兼容中英文，fields 是 JSON 对象字符串（add 全量、update 只填要改的字段）
// ──────────────────────────────────────────────────────────────────────────
static QString schedFieldsStr(const QJsonObject &f, const QStringList &keys)
{
    for (const QString &k : keys) {
        if (!f.contains(k)) continue;
        const QJsonValue v = f.value(k);
        if (v.isNull() || v.isUndefined()) return QString();
        if (v.isBool()) return v.toBool() ? QStringLiteral("1") : QStringLiteral("0");
        if (v.isArray()) {
            QStringList parts;
            for (const QJsonValue &it : v.toArray()) {
                const QString s = it.toVariant().toString().trimmed();
                if (!s.isEmpty()) parts << s;
            }
            return parts.join(QStringLiteral("|||"));
        }
        return v.toVariant().toString();
    }
    return QString();
}

static int schedParseCount(const QJsonValue &v, int def)
{
    if (v.isDouble()) return v.toInt();
    const QString s = v.toVariant().toString().trimmed();
    if (s.isEmpty()) return def;
    if (s.contains(QStringLiteral("无限")) || s.contains(QStringLiteral("永久"))
        || s.compare(QStringLiteral("infinite"), Qt::CaseInsensitive) == 0)
        return -1;
    bool ok = false;
    const int n = s.toInt(&ok);
    return ok ? n : def;
}

static int schedParseExecType(const QJsonValue &v)
{
    if (v.isDouble()) return v.toInt() == 1 ? 1 : 0;
    const QString s = v.toVariant().toString().trimmed();
    if (s == QLatin1String("1")) return 1;
    if (s == QLatin1String("0")) return 0;
    if (s.contains(QStringLiteral("每个群")) || s.contains(QStringLiteral("每群"))
        || s.contains(QStringLiteral("群")))
        return 0;
    if (s.contains(QStringLiteral("只执行")) || s.contains(QStringLiteral("只一次"))
        || s.contains(QStringLiteral("一次性")) || s.contains(QStringLiteral("once"), Qt::CaseInsensitive)
        || s.contains(QStringLiteral("single"), Qt::CaseInsensitive))
        return 1;
    return 0;
}

static int schedParseRole(const QJsonValue &v)
{
    if (v.isDouble()) {
        const int r = v.toInt();
        return (r >= 0 && r <= 2) ? r : 2;
    }
    const QString s = v.toVariant().toString().trimmed();
    if (s == QLatin1String("0")) return 0;
    if (s == QLatin1String("1")) return 1;
    if (s == QLatin1String("2")) return 2;
    if (s.contains(QStringLiteral("开发")) || s.compare(QStringLiteral("dev"), Qt::CaseInsensitive) == 0
        || s.compare(QStringLiteral("developer"), Qt::CaseInsensitive) == 0)
        return 0;
    if (s.contains(QStringLiteral("管理")) || s.compare(QStringLiteral("admin"), Qt::CaseInsensitive) == 0)
        return 1;
    return 2;
}

static bool schedParseBool(const QJsonValue &v, bool def)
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

// 任务定位：先按 mark 精确匹配，再按 1 起的列表序号（#1 / 1 都认）
static int schedIndexOfTask(const QList<ScheduleTask> &tasks, const QString &key)
{
    QString k = key.trimmed();
    if (k.startsWith(QLatin1Char('#'))) k = k.mid(1).trimmed();
    if (k.startsWith(QStringLiteral("mark="), Qt::CaseInsensitive)) k = k.mid(5).trimmed();
    if (k.isEmpty()) return -1;
    bool ok = false;
    const qlonglong num = k.toLongLong(&ok);
    if (!ok) return -1;
    for (int i = 0; i < tasks.size(); ++i) {
        if (tasks.at(i).mark == num) return i;
    }
    if (num >= 1 && num <= tasks.size()) return int(num - 1);
    return -1;
}

static QString schedClipOneLine(const QString &s, int maxLen)
{
    QString t = s;
    t.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
    t = t.simplified();
    return t.size() > maxLen ? t.left(maxLen) + QStringLiteral("…") : t;
}

static int schedGenMark(const QList<ScheduleTask> &tasks)
{
    QSet<int> used;
    for (const ScheduleTask &t : tasks) used.insert(t.mark);
    for (int i = 0; i < 100; ++i) {
        const quint64 now = quint64(QDateTime::currentMSecsSinceEpoch());
        const quint64 cand = (now & 0x7FFFFFFFULL) + quint64(rand() % 10000);
        if (cand > 0 && cand <= 0x7FFFFFFFULL && !used.contains(int(cand)))
            return int(cand);
        QThread::msleep(1);
    }
    const quint64 base = quint64(QDateTime::currentMSecsSinceEpoch());
    for (int offset = 0; offset < 1000; ++offset) {
        const quint64 cand = (base + quint64(offset)) & 0x7FFFFFFFULL;
        if (cand > 0 && !used.contains(int(cand))) return int(cand);
    }
    return 0;
}

QString ScheduleConfigWidget::aiManageTasks(const QString &action, int appid, const QString &key, const QString &fieldsJson)
{
    // 工具可能在 AI 工作线程里调用：转到本控件所在（GUI）线程执行，动表格/UI 才安全
    if (QThread::currentThread() != this->thread()) {
        QString ret;
        QMetaObject::invokeMethod(this, [&]() {
            ret = aiManageTasks(action, appid, key, fieldsJson);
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
        QStringList lines;
        {
            QMutexLocker locker(&scheduleMutex);
            const QList<ScheduleTask> tasks = tasksMap.value(appid);
            if (tasks.isEmpty()) {
                return QStringLiteral("appid=%1 下没有定时/订阅任务。").arg(appid);
            }
            for (int i = 0; i < tasks.size(); ++i) {
                const ScheduleTask &t = tasks.at(i);
                if (!kw.isEmpty() && !t.remark.contains(kw, Qt::CaseInsensitive)
                    && !t.replyContent.contains(kw, Qt::CaseInsensitive)
                    && !QString::number(t.mark).contains(kw))
                    continue;
                QString line = QStringLiteral("%1. mark=%2 %3 备注「%4」 时间=%5 执行=%6/%7 类型=%8 触发=%9")
                    .arg(i + 1)
                    .arg(t.mark)
                    .arg(t.enabled ? QStringLiteral("[启用]") : QStringLiteral("[停用]"))
                    .arg(t.remark.isEmpty() ? QStringLiteral("(无)") : t.remark)
                    .arg(t.TimetoString().isEmpty() ? QStringLiteral("(空)") : t.TimetoString())
                    .arg(t.jis)
                    .arg(t.executeCount < 0 ? QStringLiteral("无限") : QString::number(t.executeCount))
                    .arg(t.executeType == 0 ? QStringLiteral("每个群执行一次") : QStringLiteral("只执行一次"))
                    .arg(t.role == 0 ? QStringLiteral("开发者")
                                     : (t.role == 1 ? QStringLiteral("管理员") : QStringLiteral("所有人")));
                if (!t.addSubscribeCmd.isEmpty()) line += QStringLiteral(" 添加指令=%1").arg(t.addSubscribeCmd);
                if (!t.cancelSubscribeCmd.isEmpty()) line += QStringLiteral(" 取消指令=%1").arg(t.cancelSubscribeCmd);
                line += QStringLiteral(" 内容=%1").arg(schedClipOneLine(t.replyContent, 80));
                lines << line;
            }
        }
        if (lines.isEmpty())
            return QStringLiteral("appid=%1 下没有匹配「%2」的定时任务。").arg(appid).arg(kw);
        return QStringLiteral("appid=%1 共 %2 条定时/订阅任务（p3 可传序号或 mark；p1=get 看完整内容）：\n%3")
            .arg(appid).arg(lines.size()).arg(lines.join(QLatin1Char('\n')));
    }

    if (act == QStringLiteral("get")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：get 需要在 p3 指定任务 mark 或列表序号（可先 p1=list 查看）");
        QJsonObject o;
        int idx = -1;
        {
            QMutexLocker locker(&scheduleMutex);
            const QList<ScheduleTask> tasks = tasksMap.value(appid);
            idx = schedIndexOfTask(tasks, key);
            if (idx < 0)
                return QStringLiteral("错误：appid=%1 下找不到任务「%2」（共 %3 条，可先 p1=list 查看）")
                    .arg(appid).arg(key.trimmed()).arg(tasks.size());
            o = tasks.at(idx).toJson();
        }
        o[QStringLiteral("appid")] = appid;
        o[QStringLiteral("index")] = idx + 1;
        return QStringLiteral("appid=%1 第 %2 条任务完整数据：\n%3").arg(appid).arg(idx + 1)
            .arg(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented)));
    }

    if (!dsdb)
        return QStringLiteral("错误：数据库还没就绪，无法保存定时任务");

    // 字段别名（中英文都认）
    const QStringList kRemark  = QStringList() << QStringLiteral("remark") << QStringLiteral("name")
                                               << QStringLiteral("title") << QStringLiteral("备注");
    const QStringList kTime    = QStringList() << QStringLiteral("time") << QStringLiteral("scheduleTime")
                                               << QStringLiteral("timeRule") << QStringLiteral("rule")
                                               << QStringLiteral("定时时间") << QStringLiteral("时间");
    const QStringList kReply   = QStringList() << QStringLiteral("reply") << QStringLiteral("replyContent")
                                               << QStringLiteral("content") << QStringLiteral("code")
                                               << QStringLiteral("python") << QStringLiteral("text")
                                               << QStringLiteral("回复内容") << QStringLiteral("内容");
    const QStringList kCnt     = QStringList() << QStringLiteral("executeCount") << QStringLiteral("count")
                                               << QStringLiteral("执行次数") << QStringLiteral("次数");
    const QStringList kExecT   = QStringList() << QStringLiteral("executeType") << QStringLiteral("execType")
                                               << QStringLiteral("执行类型");
    const QStringList kRole    = QStringList() << QStringLiteral("role") << QStringLiteral("trigger")
                                               << QStringLiteral("触发类型") << QStringLiteral("权限");
    const QStringList kEnabled = QStringList() << QStringLiteral("enabled") << QStringLiteral("启用");
    const QStringList kAddCmd  = QStringList() << QStringLiteral("addCmd") << QStringLiteral("addSubscribeCmd")
                                               << QStringLiteral("add_cmd") << QStringLiteral("text0")
                                               << QStringLiteral("添加订阅指令");
    const QStringList kCanCmd  = QStringList() << QStringLiteral("cancelCmd") << QStringLiteral("cancelSubscribeCmd")
                                               << QStringLiteral("cancel_cmd") << QStringLiteral("text1")
                                               << QStringLiteral("取消订阅指令");
    const QStringList kAddRep  = QStringList() << QStringLiteral("addReply") << QStringLiteral("addSubscribe_text")
                                               << QStringLiteral("add_reply") << QStringLiteral("text2")
                                               << QStringLiteral("添加订阅回复");
    const QStringList kCanRep  = QStringList() << QStringLiteral("cancelReply") << QStringLiteral("cancelSubscribe_text")
                                               << QStringLiteral("cancel_reply") << QStringLiteral("text3")
                                               << QStringLiteral("取消订阅回复");

    QJsonObject f;
    if (act == QStringLiteral("add") || act == QStringLiteral("update")) {
        QJsonParseError pe;
        const QJsonDocument fd = QJsonDocument::fromJson(fieldsJson.trimmed().toUtf8(), &pe);
        if (fieldsJson.trimmed().isEmpty() || pe.error != QJsonParseError::NoError || !fd.isObject())
            return QStringLiteral("错误：p4 需要是 JSON 对象，例如 {\"remark\":\"测试\",\"time\":\"8,10\",\"reply\":\"内容\"}");
        f = fd.object();
    }
    const auto hasField = [&f](const QStringList &ks) {
        for (const QString &k : ks) if (f.contains(k)) return true;
        return false;
    };
    const auto fieldVal = [&f](const QStringList &ks) -> QJsonValue {
        for (const QString &k : ks) if (f.contains(k)) return f.value(k);
        return QJsonValue();
    };

    if (act == QStringLiteral("add")) {
        ScheduleTask t;
        t.enabled = true;
        t.remark = schedFieldsStr(f, kRemark).trimmed();
        if (t.remark.isEmpty()) t.remark = QStringLiteral("定时任务");
        const QString timeStr = schedFieldsStr(f, kTime).trimmed();
        if (timeStr.isEmpty())
            return QStringLiteral("错误：缺少 time 定时时间（如 \"8,10\"=每天8:10；多条用 | 分隔；格式 年,月,日,时,分，-3=每隔3小时）");
        t.StringToTime(timeStr);
        if (t.scheduleTime.isEmpty())
            return QStringLiteral("错误：定时时间解析失败：%1（格式 年,月,日,时,分，可省略高位，如 \"8,10\"；多条用 | 分隔）")
                .arg(timeStr);
        t.replyContent = schedFieldsStr(f, kReply);
        if (t.replyContent.trimmed().isEmpty())
            return QStringLiteral("错误：缺少 reply 回复内容（普通文本，或以 #python 开头的 Python 代码）");
        t.executeCount = hasField(kCnt) ? schedParseCount(fieldVal(kCnt), -1) : -1;
        if (t.executeCount < 0) t.executeCount = -1;
        else if (t.executeCount == 0) t.executeCount = 1;
        t.executeType = hasField(kExecT) ? schedParseExecType(fieldVal(kExecT)) : 0;
        t.role = hasField(kRole) ? schedParseRole(fieldVal(kRole)) : 2;
        if (hasField(kEnabled)) t.enabled = schedParseBool(fieldVal(kEnabled), true);
        t.addSubscribeCmd = schedFieldsStr(f, kAddCmd);
        t.cancelSubscribeCmd = schedFieldsStr(f, kCanCmd);
        t.addSubscribe_text = schedFieldsStr(f, kAddRep);
        t.cancelSubscribe_text = schedFieldsStr(f, kCanRep);
        // 配了订阅指令但没写回复脚本时，给一份能用的默认脚本（和界面「添加」的模板一致），否则订阅成功没回执
        if (!t.addSubscribeCmd.isEmpty() && t.addSubscribe_text.trimmed().isEmpty())
            t.addSubscribe_text = QStringLiteral("__result__=\"添加订阅成功 在特定时间将会推送 订阅内容 记得打开主动功能\"\n"
                                                 "__ok__=\"1\"\n"
                                                 "#__data__=\"要添加到数据库内容\" #使用|||分割添加多个\n");
        if (!t.cancelSubscribeCmd.isEmpty() && t.cancelSubscribe_text.trimmed().isEmpty())
            t.cancelSubscribe_text = QStringLiteral("__result__=\"取消订阅成功\"\n"
                                                    "__ok__=\"1\"\n"
                                                    "#__data__=\"要从数据库删除的内容\" #使用|||分割删除多个\n"
                                                    "#__ok__ 为1时 __data__=\"\" 返回空将清空所有数据\n");

        int mark = 0;
        {
            QMutexLocker locker(&scheduleMutex);
            QList<ScheduleTask> &tasks = tasksMap[appid];
            mark = schedGenMark(tasks);
            if (mark <= 0)
                return QStringLiteral("错误：生成唯一 mark 失败，请重试");
            t.mark = mark;
            t.zdsc = true;   // 和插件 add_byAi 一致：到期/次数用完自动清理
            tasks.append(t);
            const QString dbKey = QStringLiteral("task_%1_%2").arg(appid).arg(mark);
            const QByteArray jsonData = QJsonDocument(t.toJson()).toJson(QJsonDocument::Indented);
            if (!dsdb->put(dbKey, jsonData)) {
                tasks.removeLast();
                return QStringLiteral("错误：写入数据库失败，任务未添加");
            }
        }
        if (appid == g_appid) loadTasksForRobot(appid);
        return QStringLiteral("添加成功：appid=%1 mark=%2 备注「%3」 时间=%4 执行=%5")
            .arg(appid).arg(mark).arg(t.remark, t.TimetoString())
            .arg(t.executeCount < 0 ? QStringLiteral("无限") : QString::number(t.executeCount));
    }

    if (act == QStringLiteral("update")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：update 需要在 p3 指定任务 mark 或列表序号（可先 p1=list 查看）");
        int idx = -1;
        int mark = 0;
        {
            QMutexLocker locker(&scheduleMutex);
            QList<ScheduleTask> &tasks = tasksMap[appid];
            idx = schedIndexOfTask(tasks, key);
            if (idx < 0)
                return QStringLiteral("错误：appid=%1 下找不到任务「%2」（可先 p1=list 查看）")
                    .arg(appid).arg(key.trimmed());
            ScheduleTask &t = tasks[idx];
            const ScheduleTask old = t;
            if (hasField(kRemark)) {
                const QString r = schedFieldsStr(f, kRemark).trimmed();
                if (!r.isEmpty()) t.remark = r;
            }
            if (hasField(kTime)) {
                const QString ts = schedFieldsStr(f, kTime).trimmed();
                if (!ts.isEmpty()) {
                    ScheduleTask probe;
                    probe.StringToTime(ts);
                    if (probe.scheduleTime.isEmpty()) {
                        t = old;
                        return QStringLiteral("错误：定时时间解析失败：%1（格式 年,月,日,时,分，可省略高位，如 \"8,10\"；多条用 | 分隔）")
                            .arg(ts);
                    }
                    t.scheduleTime = probe.scheduleTime;
                }
            }
            if (hasField(kReply)) {
                const QString rp = schedFieldsStr(f, kReply);
                if (rp.trimmed().isEmpty()) {
                    t = old;
                    return QStringLiteral("错误：reply 回复内容不能改成空");
                }
                t.replyContent = rp;
            }
            if (hasField(kCnt)) {
                t.executeCount = schedParseCount(fieldVal(kCnt), t.executeCount);
                if (t.executeCount < 0) t.executeCount = -1;
                else if (t.executeCount == 0) t.executeCount = 1;
            }
            if (hasField(kExecT)) t.executeType = schedParseExecType(fieldVal(kExecT));
            if (hasField(kRole)) t.role = schedParseRole(fieldVal(kRole));
            if (hasField(kEnabled)) t.enabled = schedParseBool(fieldVal(kEnabled), t.enabled);
            if (hasField(kAddCmd)) t.addSubscribeCmd = schedFieldsStr(f, kAddCmd);
            if (hasField(kCanCmd)) t.cancelSubscribeCmd = schedFieldsStr(f, kCanCmd);
            if (hasField(kAddRep)) t.addSubscribe_text = schedFieldsStr(f, kAddRep);
            if (hasField(kCanRep)) t.cancelSubscribe_text = schedFieldsStr(f, kCanRep);
            mark = t.mark;
            const QString dbKey = QStringLiteral("task_%1_%2").arg(appid).arg(mark);
            const QByteArray jsonData = QJsonDocument(t.toJson()).toJson(QJsonDocument::Indented);
            if (!dsdb->put(dbKey, jsonData)) {
                t = old;
                return QStringLiteral("错误：写入数据库失败，任务未修改");
            }
        }
        if (appid == g_appid) loadTasksForRobot(appid);
        return QStringLiteral("更新成功：appid=%1 mark=%2（第 %3 条）").arg(appid).arg(mark).arg(idx + 1);
    }

    if (act == QStringLiteral("enable") || act == QStringLiteral("disable")) {
        if (key.trimmed().isEmpty())
            return QStringLiteral("错误：%1 需要在 p3 指定任务 mark 或列表序号（可先 p1=list 查看）").arg(act);
        const bool on = (act == QStringLiteral("enable"));
        int idx = -1;
        int mark = 0;
        {
            QMutexLocker locker(&scheduleMutex);
            QList<ScheduleTask> &tasks = tasksMap[appid];
            idx = schedIndexOfTask(tasks, key);
            if (idx < 0)
                return QStringLiteral("错误：appid=%1 下找不到任务「%2」（可先 p1=list 查看）")
                    .arg(appid).arg(key.trimmed());
            ScheduleTask &t = tasks[idx];
            const bool oldEnabled = t.enabled;
            t.enabled = on;
            mark = t.mark;
            const QString dbKey = QStringLiteral("task_%1_%2").arg(appid).arg(mark);
            const QByteArray jsonData = QJsonDocument(t.toJson()).toJson(QJsonDocument::Indented);
            if (!dsdb->put(dbKey, jsonData)) {
                t.enabled = oldEnabled;
                return QStringLiteral("错误：写入数据库失败，状态未修改");
            }
        }
        if (appid == g_appid) loadTasksForRobot(appid);
        return QStringLiteral("%1成功：appid=%2 mark=%3（第 %4 条）")
            .arg(on ? QStringLiteral("启用") : QStringLiteral("停用")).arg(appid).arg(mark).arg(idx + 1);
    }

    // delete
    if (key.trimmed().isEmpty())
        return QStringLiteral("错误：delete 需要在 p3 指定任务 mark 或列表序号（可先 p1=list 查看）");
    int idx = -1;
    int mark = 0;
    {
        QMutexLocker locker(&scheduleMutex);
        QList<ScheduleTask> &tasks = tasksMap[appid];
        idx = schedIndexOfTask(tasks, key);
        if (idx < 0)
            return QStringLiteral("错误：appid=%1 下找不到任务「%2」（可先 p1=list 查看）")
                .arg(appid).arg(key.trimmed());
        mark = tasks.at(idx).mark;
        const QString dbKey = QStringLiteral("task_%1_%2").arg(appid).arg(mark);
        if (!dsdb->remove(dbKey))
            return QStringLiteral("错误：数据库删除失败，任务未删除");
        tasks.removeAt(idx);
        if (BotDB *db = g_botdb.value(appid, nullptr))
            db->clearSubscriptionsByMark(QStringLiteral("t_%1_%2").arg(appid).arg(mark));
    }
    if (appid == g_appid) loadTasksForRobot(appid);
    return QStringLiteral("删除成功：appid=%1 mark=%2（原第 %3 条）").arg(appid).arg(mark).arg(idx + 1);
}

QString python_code2(const QString &py_code,const MessageEvent &msg,QString &data,bool &ok)
{
    py::gil_scoped_acquire gil;
    try {
        py::module_ qiancao = py::module_::import("qiancao_sdk");
        py::object api = qiancao.attr("QQApi")(g_keyuuid);

        // 每次全新命名空间（`py::dict(模块.__dict__)` 是同一对象引用、不拷贝，等于把模块本体当 globals）
        py::dict exec_globals;
        exec_globals.attr("update")(py::module_::import("qq_api").attr("__dict__"));
        exec_globals["__builtins__"] = py::module_::import("builtins");
        exec_globals["msg"] = py::cast(msg);
        exec_globals["api"] = api;               // 注入 api 对象

        // 4. 执行用户代码
        py::exec(py_code.toStdString(), exec_globals);

        // 5. 读取返回值
        QString ret;
        if (exec_globals.contains("__result__"))
            ret = QString::fromStdString(py::str(exec_globals["__result__"]));
        if (exec_globals.contains("__data__"))
            data = QString::fromStdString(py::str(exec_globals["__data__"]));
        if (exec_globals.contains("__ok__"))
            ok = QString::fromStdString(py::str(exec_globals["__ok__"]))=="1";
        return ret;
    } catch (const py::error_already_set &e) {
        AppendEventLog("[Python] Execute code error: " + QString::fromUtf8(e.what()) ,0xff);
    } catch (const std::exception &e) {
        AppendEventLog("[Python] Execute code error: " + QString::fromUtf8(e.what()) ,0xff);
    }
    return QString();
}

QString ScheduleConfigWidget::ppzl(const MessageEvent &ev,QString &订阅名,AccountInfo *info)
{
    if(!tasksMap.contains(ev.appid)) return QString();
    const auto &tasks = tasksMap[ev.appid];
    for (auto &t : tasks)
    {
        if(!t.enabled) continue;


        if(!t.addSubscribeCmd.isEmpty() && ev.msg.startsWith(t.addSubscribeCmd))
        {
            if(t.role==0 && ev.member_role<=2 ) {}
            else if(t.role ==1 && ev.member_role<=5){}
            else if(t.role==2){} else
            {
                return QStringLiteral("订阅失败 订阅该功能 需要 %1 才能触发").arg(t.role==0?QStringLiteral("机器人管理|后台管理"):QStringLiteral("群主|管理员|代管"));
            }
            if(!g_botdb.contains(ev.appid)) return QStringLiteral("机器人数据库不存在 请反馈开发者后试试");
            //auto *c = m_botClients[ev.appid];
            // QString text = "这是一条主动信息用于检查是否有推送能力";
            // c->send_msgAsync(ev.type,ev.groupId,"[主动测试]",text,QString(),"false",false,0,false,[c,t,ev](const QString &resp,auto){
            //     if(!c) return;
            //     if(resp.contains("无权限")) {
            //         QString ret = "订阅失败 请先打开允许机器人发送主动信息后再试";
            //         c->send_msgAsync(ev.type,ev.groupId,QString("[添加订阅：%1]").arg(t.remark),ret,ev.msgId);
            //         return;
            //     }
                // QString data;
                // bool ok=false;
                // QString ret = python_code2(t.addSubscribe_text,ev,data,ok);
                // if(!ok){
                //     c->send_msgAsync(ev.type,ev.groupId,QString("[添加订阅：%1]").arg(t.remark),ret,ev.msgId);
                //     return;
                // }
                // BotDB *bot = g_botdb[ev.appid];
                // if(!bot->addSubscription(QString("t_%1_%2").arg(ev.appid).arg(t.mark),ev.type,ev.groupId,data.split("|||")))
                //     ret = "添加订阅|定时失败 添加数据库返回失败 可能已经添加了不是吗？";
                // c->send_msgAsync(ev.type,ev.groupId,QString("[添加订阅：%1]").arg(t.remark),ret,ev.msgId);
            //});
            订阅名 = QStringLiteral("[添加订阅：%1]").arg(t.remark);
            QString data;
            bool ok=false;
            QString ret = python_code2(t.addSubscribe_text,ev,data,ok);
            if(!ok) return ret;
            if(!g_botdb[ev.appid]->addSubscription(QStringLiteral("t_%1_%2").arg(ev.appid).arg(t.mark),ev.type,ev.groupId,data.split(QStringLiteral("|||"))))
                ret = QStringLiteral("添加订阅|定时失败 添加数据库返回失败 可能已经添加了不是吗？");
            return ret;


        }else if(!t.cancelSubscribeCmd.isEmpty() && ev.msg.startsWith(t.cancelSubscribeCmd))
        {
            if(t.role==0 && ev.member_role<=2 ) {}
            else if(t.role ==1 &&ev.member_role<=5){}
            else if(t.role==2){} else
            {
                return QStringLiteral("取消订阅失败 取消订阅该功能 需要 %1 才能触发").arg(t.role==0?QStringLiteral("机器人管理|后台管理"):QStringLiteral("群主|管理员|代管"));
            }
            if(!g_botdb.contains(ev.appid)) return QStringLiteral("机器人数据库不存在 请反馈开发者后试试");
            订阅名 = QStringLiteral("[删除订阅：") + t.remark + QStringLiteral("|%1ms]");
            QString data;
            bool ok=false;
            QString ret = python_code2(t.cancelSubscribe_text,ev,data,ok);
            if(!ok) return ret;
            BotDB *bot = g_botdb[ev.appid];
            if(bot->removeSubscription(QStringLiteral("t_%1_%2").arg(ev.appid).arg(t.mark),ev.type,ev.groupId,data.split(QStringLiteral("|||")))){
                return ret;
            }
            return QStringLiteral("取消订阅|定时失败 添加数据库返回失败 可能已经取消了不是吗？");
        }
    }
    return QString();
}

void ScheduleConfigWidget::addRowsFromTSV(const QString &tsv)
{
    QStringList lines = tsv.split("\n", Qt::SkipEmptyParts);
    int added = 0;
    for (const QString &line : std::as_const(lines)) {
        QStringList parts = line.split("\t");
        if (parts.size() >= 8) {
            ScheduleTask task;
            task.enabled = (parts[0] == "1");
            task.remark = parts[1];
            task.StringToTime(parts[2]);
            task.executeCount = parts[3].toInt();
            task.executeType = parts[4].toInt(0);
            // 反转义
            QString reply = parts[5];
            reply.replace("\\t", "\t").replace("\\n", "\n").replace("\\\\", "\\");
            task.replyContent = reply;
            task.addSubscribeCmd = parts[6];
            task.cancelSubscribeCmd = parts[7];
            task.addSubscribe_text = parts[8];
            task.cancelSubscribe_text = parts[9];
            addRowFromTask(task);
            added++;
        } else if (parts.size() >= 2) {
            // 最少有启用和备注，其余默认
            ScheduleTask task;
            task.enabled = (parts[0] == "1");
            task.remark = parts[1];
            addRowFromTask(task);
            added++;
        }
    }
    if (added > 0) {
        QMessageBox::information(this, "提示", QString("成功添加 %1 个任务").arg(added));
    } else {
        QMessageBox::warning(this, "警告", "剪贴板中没有有效数据");
    }
}





void ScheduleConfigWidget::loadAllTasksFromFile()
{
    if (!dsdb) {
        qWarning() << "LMDB database not initialized, cannot load tasks.";
        return;
    }

    tasksMap.clear();
    const QList<QByteArray> allKeys = dsdb->getAllKeysByteArray();
    const QString prefix = "task_";
    for (const QByteArray &keyBA : allKeys) {
        QString key = QString::fromUtf8(keyBA);
        if (!key.startsWith(prefix))
            continue;
        QByteArray value = dsdb->get(keyBA);
        if (value.isEmpty())
            continue;

        QJsonDocument doc = QJsonDocument::fromJson(value);
        if (!doc.isObject())
            continue;

        ScheduleTask task = ScheduleTask::fromJson(doc.object());
        int appid = key.mid(prefix.size()).split('_').first().toInt();
        tasksMap[appid].append(task);

    }

}
// ── 卸载插件时清掉它登记过的定时任务 ──
// 背景：任务落在 dsdb 的 kv 表里（task_{appid}_{mark}），uninstall_Plugin 不会动它。
// 插件自己漏写 on_unload 的话，重载一次就多一条，跑几次后一堆孤儿任务还在发消息。
// 这里按 owner 精确匹配（owner = 插件名，见 add_byAi），老任务（owner 为空）不动 ——
// 那部分只能靠插件自己的 on_unload，或者用 run_timer 认领。
int removeScheduleTasksByOwner(const QString &owner)
{
    const QString tag = owner.trimmed();
    if (!schedule || tag.isEmpty()) return 0;

    int removed = 0;
    const QList<int> appids = schedule->tasksMap.keys();
    for (int appid : appids) {
        QList<int> marks;
        for (const ScheduleTask &t : schedule->tasksMap.value(appid)) {
            if (t.owner == tag) marks << t.mark;
        }
        for (int mark : marks) {
            if (schedule->remov_ds_byai(appid, mark).startsWith(QStringLiteral("删除定时成功")))
                ++removed;
        }
    }

    // remov_ds_byai 对「当前机器人」是排队 removeRow 的，连删多条会把行删错位；
    // 删完统一重刷一次表（排在那些 removeRow 之后执行，结果是准的）。
    if (removed > 0) {
        QMetaObject::invokeMethod(schedule, [s = schedule]() { s->refreshTaskTable(); },
                                  Qt::QueuedConnection);
    }
    return removed;
}
