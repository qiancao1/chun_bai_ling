#ifndef SCHEDULECONFIGWIDGET_H
#define SCHEDULECONFIGWIDGET_H

#include "qqbotclient.h"
#include <QWidget>
#include <QListWidget>
#include <QTableWidget>
#include <QTextEdit>
#include <QLineEdit>
#include <QSpinBox>
#include <QComboBox>
#include <QPushButton>
#include <QSplitter>
#include <QMap>
#include <qjsonarray.h>
#include <qjsonobject.h>
#include <QString>
#include <QStringList>
#include <QDateTime>
#include <QDate>
#include <QTime>
#include <qlabel.h>

#include "placeholderlineedit.h"
#include "placeholdertextedit.h"   // QTextEdit 替身：占位符自绘 + 强制纯文本粘贴

// 全局替换宏
#define QLineEdit PlaceholderLineEdit
#define QTextEdit PlaceholderTextEdit
struct TimeRule {
    int year = -1;    // 年，-1 不限
    int month = -1;   // 月，-1 不限
    int day = -1;     // 日：>0 指定号数，<0 表示间隔（如 -3 每3天），-1 表示不限（每天）
    int hour = -1;    // 时：>0 指定小时，<0 表示间隔（如 -4 每4小时），-1 表示不限（但一般会设为0）
    int minute = -1;  // 分：>=0 指定，一般不支持间隔

    bool isExpired(const QDateTime &now) const {
        QDate date = now.date();
        QTime time = now.time();

        // 按优先级从高到低检查
        // 年
        if (year > 0) {
            if (year < date.year()) return true;   // 已过该年
            if (year > date.year()) return false;  // 还没到该年
            // 相等则继续检查月
        } else if (year < 0) {
            // 不限 → 永远有效
            return false;
        }

        // 月
        if (month > 0) {
            if (month < date.month()) return true;
            if (month > date.month()) return false;
        } else if (month < 0) {
            return false;
        }

        // 日
        if (day > 0) {
            if (day < date.day()) return true;
            if (day > date.day()) return false;
        } else if (day < 0) {
            return false;
        }

        // 时
        if (hour > 0) {
            if (hour < time.hour()) return true;
            if (hour > time.hour()) return false;
        } else if (hour < 0) {
            return false;
        }

        // 分（注意 minute 可为 0，视为指定值）
        if (minute >= 0) {
            if (minute < time.minute()) return true;
            if (minute > time.minute()) return false;
        } else if (minute < 0) {
            return false;
        }

        // 所有字段均相等（或没有正数），未过期
        return false;
    }
    static TimeRule fromInputArray(const QString &input, bool &ok) {
        ok = true;
        TimeRule rule;
        rule.year = rule.month = rule.day = rule.hour = rule.minute = -1;
        QStringList parts = input.split(',', Qt::SkipEmptyParts);
        int len = parts.size();
        if (len == 0 || len > 5) { ok = false; return rule; }

        rule.minute = -1;
        rule.hour   = -1;
        rule.day    = -1;
        rule.month  = -1;
        rule.year   = -1;

        int index = len - 1;
        if (index >= 0) rule.minute = parts[index--].toInt();
        if (index >= 0) rule.hour   = parts[index--].toInt();
        if (index >= 0) rule.day    = parts[index--].toInt();
        if (index >= 0) rule.month  = parts[index--].toInt();
        if (index >= 0) rule.year   = parts[index--].toInt();

        return rule;
    }


    bool matches(const QDate &date, const QTime &time) const {
        if (year == -1) {
        } else if (year > 0 && date.year() != year) {
            return false;
        }else if(year <-1)
        {
            if (qAbs(date.year()) % (-year) != 0) return false;
        }
        if (month == -1) {

        } else if (month > 0 && date.month() != month) {
            return false;
        }else if(month <-1)
        {
            if (qAbs(date.month()) % (-month) != 0) return false;
        }
        if (day == -1) {
        } else if (day > 0) {
            if (date.day() != day) return false;
        } else if (day < -1) {
            const QDate base(2020, 1, 1);
            int daysDiff = base.daysTo(date);
            if (qAbs(daysDiff) % (-day) != 0) return false;
        }
        if (hour == -1) {
        } else if (hour > 0) {
            if (time.hour() != hour) return false;
        } else if (hour < -1) {
            if (time.minute() != 0 || time.second() != 0) return false;
            if (time.hour() % (-hour) != 0) return false;
        }


        if (minute == -1) {
            // 不限制，跳过
        } else if (minute >= 0 && time.minute() != minute) {
            return false;
        }

        return true;
    }

};

struct ScheduleTask {
    bool enabled = true;
    bool zdsc=false; //ai的
    QString remark; //备注
    QList<TimeRule> scheduleTime;
    int sendOffset = 0;
    int executeCount = -1;          // -1表示无限次
    int jis =0;                       //已经执行次数
    int executeType = 0;
    int mark=0;
    int role=2;
    int privateOffset = 0;   // 私聊订阅列表已发送索引
    int groupOffset = 0;     // 群聊订阅列表已发送索引
    QString replyContent;           // 回复内容（可含Python代码）
    QString addSubscribeCmd;        // 添加订阅指令
    QString cancelSubscribeCmd;     // 取消订阅指令
    QString addSubscribe_text;      //订阅成功回复
    QString cancelSubscribe_text;    //取消成功回复
    QString groupId;                // 关联的群号（原“数据库标记”）
    QString owner;                  // 归属插件（uuid 优先，否则插件名）—— 只给 AI 的 run_timer 认领用


    QJsonObject toJson() const {
        QJsonObject obj;
        obj["enabled"] = enabled;
        obj["remark"] = remark;
        obj["scheduleTime"] = TimetoString();
        obj["executeCount"] = executeCount;
        obj["executeType"] = executeType;
        obj["replyContent"] = replyContent;
        obj["text0"] = addSubscribeCmd;
        obj["text1"] = cancelSubscribeCmd;
        obj["text2"] = addSubscribe_text;
        obj["text3"] = cancelSubscribe_text;
        obj["groupId"] = groupId;
        obj["owner"] = owner;
        obj["jis"] = jis;
        obj["mark"] = mark;
        obj["zdsc"] = zdsc;
        obj["role"] = role;
        return obj;
    }
    static ScheduleTask fromJson(const QJsonObject &obj) {
        ScheduleTask task;
        task.enabled = obj["enabled"].toBool(true);
        task.remark = obj["remark"].toString();
        task.owner = obj["owner"].toString();
        task.role= obj["role"].toInt();
        task.zdsc= obj["zdsc"].toBool();

        QString Str_time =obj["scheduleTime"].toString();
        QStringList list = Str_time.split("|");
        if(list.size()>0)
        {
            for (QString &t : list)
            {
                bool ok=false;
                TimeRule t2= TimeRule::fromInputArray(t,ok);
                if(ok) task.scheduleTime.append(t2);
            }
        }else task.scheduleTime.append(TimeRule());

        task.executeCount = obj["executeCount"].toInt(-1);
        task.executeType = obj["executeType"].toInt(0);
        task.replyContent = obj["replyContent"].toString();
        task.addSubscribeCmd = obj["text0"].toString();
        task.cancelSubscribeCmd = obj["text1"].toString();
        task.addSubscribe_text = obj["text2"].toString();
        task.cancelSubscribe_text = obj["text3"].toString();
        task.groupId = obj["groupId"].toString();
        task.jis = obj["jis"].toInt();
        task.mark = obj["mark"].toInt();
        return task;
    }
    QString TimetoString() const
    {
        QString time;
        for(auto &t : scheduleTime)
        {
            if(t.year!=-1) time+=QString("%1,%2,%3,%4,%5|").arg(t.year).arg(t.month).arg(t.day).arg(t.hour).arg(t.minute);
            else if(t.month!=-1) time+=QString("%1,%2,%3,%4|").arg(t.month).arg(t.day).arg(t.hour).arg(t.minute);
            else if(t.day!=-1) time+=QString("%1,%2,%3|").arg(t.day).arg(t.hour).arg(t.minute);
            else if(t.hour!=-1) time+=QString("%1,%2|").arg(t.hour).arg(t.minute);
            else time+=QString("%1|").arg(t.minute);
        }
        return time;
    }

    void StringToTime(const QString &Str_time)
    {
        scheduleTime.clear();
        QStringList list = Str_time.split("|");
        for (QString &t : list)
        {
            bool ok=false;
            TimeRule t2= TimeRule::fromInputArray(t,ok);
            if(ok)
                scheduleTime.append(t2);
        }
    }


};

class ScheduleConfigWidget : public QWidget
{
    Q_OBJECT
public:
    explicit ScheduleConfigWidget(QWidget *parent = nullptr);
    ~ScheduleConfigWidget();
    QString ppzl(const MessageEvent &ev, QString &订阅名, AccountInfo *info);
    void 列表行被单击();
    void jiancha();
    QString add_byAi(const QString &remark,int appid,const QString &时间,int 执行次数 ,const QString &python_code);
    QString get_aids_list(int appid,const QString &openid);
    QString remov_ds_byai(int appid,int mark);
    // AI 工作台 manage_timer 工具：按 appid 读/增/改/启用/停用/删定时(订阅)任务。
    // action = list/get/add/update/enable/disable/delete；key = 任务 mark 或 1 起的序号（list 时为关键字）；
    // fieldsJson = JSON 对象字符串（add/update 的字段）。可在任意线程调用（内部会转回 GUI 线程）。
    QString aiManageTasks(const QString &action, int appid, const QString &key, const QString &fieldsJson);
    // 把界面上「当前机器人」的任务表整个重刷一遍（删完多条之后用，避免连续 removeRow 错位）
    void refreshTaskTable();
    // 数据

    QMap<int, QList<ScheduleTask>> tasksMap;
        QTableWidget *taskTable;            // 中间表格：只有一列，包含复选框+备注


private slots:

    void onTableItemChanged(QTableWidgetItem *item);
    void onTableRowSelected(int row);
    void onAddRow();
    void onDeleteRow();
    void onCopyRow();
    void onCopyAllRows();
    void onPasteFromClipboard();

    void onUpdateTask();                // 从右侧面板更新当前任务

private:
    void setupUI();
    void initTable();
    void loadTasksForRobot(int appid);

    void setTaskToRow(int row, const ScheduleTask &task);
    const ScheduleTask &getTaskFromRow(int row) const;
    void addRowFromTask(const ScheduleTask &task);
    QStringList getTableAsTSV() const;
    void addRowsFromTSV(const QString &tsv);

    void loadAllTasksFromFile();
    void updateDetailPanelFromTask(const ScheduleTask &task);
    void applyDetailPanelToTask(ScheduleTask &task);
    void clearDetailPanel();
    // UI组件
    QSplitter *mainSplitter;




    QWidget *detailPanel;
    QLineEdit *scheduleTimeEdit;
    QSpinBox *executeCountSpin;
    QLabel *executedCountLabel;
    QComboBox *executeTypeCombo,*triggerTypeCombo;
    QTextEdit *replyContentEdit,*addSubscribeReplyEdit,*cancelSubscribeReplyEdit;        // 多行回复框
    QLineEdit *addSubscribeEdit;
    QLineEdit *cancelSubscribeEdit;
    QPushButton *updateTaskBtn;

    QPushButton *addBtn;
    QPushButton *deleteBtn;
    QPushButton *copyRowBtn;
    QPushButton *copyAllBtn;
    QPushButton *pasteBtn;
    QPushButton *saveBtn;

    QMap<int, int> g_sendCount;    // appid -> 当前分钟已发数
    QMap<int, int> g_lastMinute;   // appid -> 上次记录分钟数


    // 表格列索引（只有一列）
    enum Column {
        COL_ENABLED_REMARK = 0
    };
};

#endif // SCHEDULECONFIGWIDGET_H