#ifndef PLTS_H
#define PLTS_H

#include <QWidget>

namespace Ui {
class plts;
}

class plts : public QWidget
{
    Q_OBJECT

public:
    explicit plts(QWidget *parent = nullptr);
    ~plts();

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
    void extracted(QList<int> &pendingFriends);
    void extracted(QList<QString> &pendingGroups);
    bool 保存();
    void 加载();
    Ui::plts *ui;
    QTimer *m_saveTimer; // 定时保存定时器
};

#endif // PLTS_H
