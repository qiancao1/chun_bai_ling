#ifndef PLTS_H
#define PLTS_H

#include <QWidget>
#include <QHash>
#include <QString>

class QTimer;
class QListWidget;
class QCheckBox;
class QDateTimeEdit;
class QTableWidget;
class QPushButton;

namespace Ui {
class plts;
}

class plts : public QWidget
{
    Q_OBJECT

public:
    explicit plts(QWidget *parent = nullptr);
    ~plts();

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void on_ksts_clicked(bool checked);

    void on_sctswj_clicked(bool checked);
    void on_tzts_clicked(bool checked);

    void on_sctswj_2_clicked();

    // 导入好友（CSV/TXT 的 union_openid 列 → 当前账号好友库）
    void on_drhy_clicked();

    // 删除失败好友：按失败名单把「已注销 / 无好友关系」的成员从好友库删掉
    void on_scsbshy_clicked();



private:
    // 刷新「推送账号」勾选列表（会保留已有勾选；首次全部勾在线账号）
    void refreshAccountList();
    // 当前勾选的账号 appid 列表
    QList<int> checkedAppids() const;
    // 表格当前选中行的账号（0 = 没选）
    int  selectedAppid() const;
    // 刷新任务表格（每秒调一次）
    void refreshTable();
    // 状态机：定时到点开推 / 线程退出后判完成或停止 / 维护 ts_m_stopPush
    void tickTasks();
    // 点表格某行 → 右边文本框载入该行推送文本
    void onTableClicked(int row, int col);
    // 右键菜单（任务表格）：针对右键点中的那一行
    void showActionMenu(const QPoint &globalPos);
    // 右键「强制开始推送」：忽略定时，立刻开始该行（仅对「等待定时」的行有效）
    void forceStartRow(int appid);
    // 底部「添加到推送列表」：把「推送账号」里勾选的账号做成任务行
    void onAddToPushList();
    // 底部「开始全部」：所有任务行各自按自己的文本 开始 / 定时等待
    void onStartAll();
    // 底部「停止全部」：停掉所有在跑 / 等定时的任务
    void onStopAll();
    // 开始/继续指定任务行（右键单行 / 开始全部 共用；每行用各自 st->text）
    void startTaskRows(const QList<int> &appids);
    // 给某账号生成一批待发数据（「添加到推送列表」/ 右键「重新生成推送文件」共用）
    // newText != nullptr：同时把该任务的推送文本固定成 *newText；为空则保留已有文本（没有才用右框文本）
    bool prepareAccountData(int appid, const QHash<QString,int> &fullGroups, QString *why,
                            const QString *newText = nullptr);
    // 启动某账号的发送线程（好友/群各一条）
    void startPushAccount(int appid);

    bool 保存();
    // 启动 / 重开面板：从 data/plts_tasks.json 恢复任务列表（含每行文本 / 状态 / 统计 / 定时）
    void restoreTasks();
    Ui::plts *ui;
    // 「推送账号 / 定时开始」这一行 + 任务表格：不改 .ui，构造函数里代码插入
    QListWidget *m_listAccounts = nullptr;
    QCheckBox   *m_dsks = nullptr;
    QDateTimeEdit *m_dsksTime = nullptr;
    QTableWidget *m_table = nullptr;
    QPushButton *m_btnAdd = nullptr;       // 添加到推送列表
    QPushButton *m_btnStartAll = nullptr;  // 开始全部
    QPushButton *m_btnStopAll = nullptr;   // 停止全部
    QTimer *m_uiTimer = nullptr;   // 1 秒：状态机 + 表格刷新（每 3 秒顺便写盘）
    int     m_tickCounter = 0;
    bool    m_loadingText = false; // 程序回填文本框时忽略 textChanged
};

#endif // PLTS_H
